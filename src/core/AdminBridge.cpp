#include "AdminBridge.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRandomGenerator>
#include <QSocketNotifier>
#include <QStandardPaths>

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

AdminBridge *AdminBridge::instance()
{
    static auto *bridge = new AdminBridge(qApp);
    return bridge;
}

AdminBridge::AdminBridge(QObject *parent) : QObject(parent) {}

AdminBridge::~AdminBridge()
{
    cleanupListener();
    if (m_ctrl >= 0)
        ::close(m_ctrl); // the helper sees EOF and exits
    if (m_proc) {
        m_proc->disconnect(this);
        if (!m_proc->waitForFinished(1500))
            m_proc->kill();
        m_proc->waitForFinished(500);
    }
}

QString AdminBridge::helperPath()
{
    const QString name = QStringLiteral("incusqt-admin-helper");
    const QString dir = QCoreApplication::applicationDirPath();
    QString found;
    for (const QString &candidate : {dir + '/' + name, dir + "/../libexec/" + name,
                                     QStringLiteral(INCUSQT_LIBEXEC "/") + name}) {
        if (QFileInfo(candidate).isExecutable()) {
            found = QFileInfo(candidate).canonicalFilePath();
            break;
        }
    }
    // Inside an AppImage the helper lives on the image's FUSE mount, which root cannot
    // read, so pkexec could not start it. Run a copy from the user's runtime directory.
    if (!found.isEmpty() && qEnvironmentVariableIsSet("APPIMAGE")) {
        const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
        if (runtime.isEmpty())
            return {};
        const QString copy = runtime + '/' + name;
        QFile::remove(copy);
        if (!QFile::copy(found, copy))
            return {};
        QFile::setPermissions(copy, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        return copy;
    }
    return found;
}

void AdminBridge::cleanupListener()
{
    delete m_notifier;
    m_notifier = nullptr;
    if (m_listen >= 0) {
        ::close(m_listen);
        m_listen = -1;
    }
    if (!m_sockPath.isEmpty()) {
        ::unlink(m_sockPath.toLocal8Bit().constData());
        m_sockPath.clear();
    }
}

void AdminBridge::unlock()
{
    if (active() || busy())
        return;
    const QString helper = helperPath();
    if (helper.isEmpty()) {
        Q_EMIT failed(tr("The administrator helper (incusqt-admin-helper) was not found."));
        return;
    }
    const QString pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
    if (pkexec.isEmpty()) {
        Q_EMIT failed(tr("pkexec was not found. Install polkit to use administrator access."));
        return;
    }

    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    m_sockPath = QStringLiteral("%1/incusqt-admin-%2-%3.sock").arg(runtime)
                     .arg(QCoreApplication::applicationPid())
                     .arg(QRandomGenerator::global()->generate64(), 0, 16);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    const QByteArray p = m_sockPath.toLocal8Bit();
    if (size_t(p.size()) >= sizeof(addr.sun_path)) {
        m_sockPath.clear();
        Q_EMIT failed(tr("Runtime directory path is too long."));
        return;
    }
    memcpy(addr.sun_path, p.constData(), p.size() + 1);
    m_listen = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    const mode_t old = ::umask(0177);
    const bool bound = m_listen >= 0 && ::bind(m_listen, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0
                       && ::listen(m_listen, 1) == 0;
    ::umask(old);
    if (!bound) {
        const QString err = QString::fromLocal8Bit(strerror(errno));
        cleanupListener();
        Q_EMIT failed(tr("Cannot create control socket: %1").arg(err));
        return;
    }

    m_notifier = new QSocketNotifier(m_listen, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, [this] {
        const int fd = ::accept4(m_listen, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0)
            return;
        ucred cred{};
        socklen_t len = sizeof(cred);
        // Only root (the helper started by pkexec) may act as the bridge.
        if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) < 0 || cred.uid != 0) {
            ::close(fd);
            return;
        }
        cleanupListener();
        m_ctrl = fd;
        Q_EMIT activeChanged(true);
    });

    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        const QString output = QString::fromLocal8Bit(m_proc->readAll()).trimmed();
        m_proc->deleteLater();
        m_proc = nullptr;
        const bool wasActive = active();
        cleanupListener();
        if (m_ctrl >= 0) {
            ::close(m_ctrl);
            m_ctrl = -1;
        }
        if (wasActive) {
            Q_EMIT activeChanged(false);
        } else if (code == 126) {
            Q_EMIT failed(tr("Authorisation was dismissed."));
        } else if (code == 127) {
            Q_EMIT failed(tr("Not authorised, or no polkit authentication agent is running."));
        } else {
            Q_EMIT failed(output.isEmpty() ? tr("The administrator helper exited (code %1).").arg(code) : output);
        }
    });
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        m_proc->deleteLater();
        m_proc = nullptr;
        cleanupListener();
        Q_EMIT failed(tr("Could not start pkexec."));
    });
    m_proc->start(pkexec, {helper, m_sockPath});
}

void AdminBridge::lock()
{
    if (m_ctrl >= 0) {
        ::close(m_ctrl); // the helper sees EOF and exits
        m_ctrl = -1;
        Q_EMIT activeChanged(false);
    }
    if (m_proc && m_proc->state() != QProcess::NotRunning && !active())
        m_proc->kill();
    cleanupListener();
}

int AdminBridge::openFd(QString *error)
{
    auto fail = [&](const QString &msg) {
        if (error)
            *error = msg;
        return -1;
    };
    if (m_ctrl < 0)
        return fail(tr("Administrator access is locked"));
    char c = 'c';
    if (::send(m_ctrl, &c, 1, MSG_NOSIGNAL) != 1) {
        lock();
        return fail(tr("Administrator helper is gone"));
    }
    pollfd pfd{m_ctrl, POLLIN, 0};
    if (::poll(&pfd, 1, 5000) <= 0)
        return fail(tr("Administrator helper did not answer"));

    char status = 0;
    iovec iov{&status, 1};
    char buf[CMSG_SPACE(sizeof(int))];
    msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = buf;
    msg.msg_controllen = sizeof(buf);
    if (::recvmsg(m_ctrl, &msg, MSG_CMSG_CLOEXEC) != 1) {
        lock();
        return fail(tr("Administrator helper is gone"));
    }
    int fd = -1;
    for (cmsghdr *h = CMSG_FIRSTHDR(&msg); h; h = CMSG_NXTHDR(&msg, h)) {
        if (h->cmsg_level == SOL_SOCKET && h->cmsg_type == SCM_RIGHTS)
            memcpy(&fd, CMSG_DATA(h), sizeof(int));
    }
    if (status != 'k' || fd < 0)
        return fail(tr("The privileged Incus socket could not be opened"));
    return fd;
}
