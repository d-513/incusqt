// Administrator access through polkit.
//
// The GUI listens on a private socket and starts `pkexec incusqt-admin-helper`.
// Once the user has authenticated, the helper (root) connects back and from
// then on hands over file descriptors connected to the privileged Incus
// socket on request. The GUI itself never runs as root.
#pragma once

#include <QObject>
#include <QString>

class QProcess;
class QSocketNotifier;

class AdminBridge : public QObject {
    Q_OBJECT
public:
    static AdminBridge *instance();
    bool active() const { return m_ctrl >= 0; }
    bool busy() const { return m_proc != nullptr && m_ctrl < 0; }
    void unlock();
    void lock();
    // Returns a connected fd for the admin socket, or -1.
    int openFd(QString *error = nullptr);

Q_SIGNALS:
    void activeChanged(bool active);
    void failed(const QString &error);

private:
    explicit AdminBridge(QObject *parent = nullptr);
    ~AdminBridge() override;
    void cleanupListener();
    static QString helperPath();

    int m_listen = -1;
    int m_ctrl = -1;
    QString m_sockPath;
    QProcess *m_proc = nullptr;
    QSocketNotifier *m_notifier = nullptr;
};
