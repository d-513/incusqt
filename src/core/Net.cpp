#include "Net.h"

#include "AdminBridge.h"

#include <QFile>
#include <QLocalSocket>
#include <QRandomGenerator>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QTimer>
#include <QtEndian>

QString Endpoint::describe() const
{
    switch (kind) {
    case Unix: return path;
    case Bridge: return QStringLiteral("local daemon (administrator)");
    case Tls: return QStringLiteral("https://%1:%2").arg(host).arg(port);
    }
    return {};
}

// ---------------------------------------------------------------- Conn

Conn::Conn(const Endpoint &ep, QObject *parent) : QObject(parent), m_ep(ep) {}

QByteArray Conn::hostHeader() const
{
    return m_ep.kind == Endpoint::Tls ? m_ep.host.toUtf8() : QByteArrayLiteral("incus");
}

void Conn::fail(const QString &e)
{
    if (m_done)
        return;
    m_done = true;
    Q_EMIT failed(e);
}

void Conn::open()
{
    if (m_ep.kind == Endpoint::Tls) {
        auto *s = new QSslSocket(this);
        m_dev = s;
        if (!m_ep.certFile.isEmpty()) {
            QFile cf(m_ep.certFile), kf(m_ep.keyFile);
            if (cf.open(QIODevice::ReadOnly) && kf.open(QIODevice::ReadOnly)) {
                s->setLocalCertificate(QSslCertificate(cf.readAll()));
                const QByteArray pem = kf.readAll();
                QSslKey key(pem, QSsl::Ec);
                if (key.isNull())
                    key = QSslKey(pem, QSsl::Rsa);
                s->setPrivateKey(key);
            }
        }
        // Incus servers normally use a self-signed certificate which the CLI
        // pins on `incus remote add`; honour that pin instead of the CA store.
        QSslCertificate pinned;
        QFile pf(m_ep.serverCertFile);
        if (!m_ep.serverCertFile.isEmpty() && pf.open(QIODevice::ReadOnly))
            pinned = QSslCertificate(pf.readAll());
        if (!pinned.isNull())
            s->setPeerVerifyMode(QSslSocket::VerifyNone);
        connect(s, &QSslSocket::encrypted, this, [this, s, pinned] {
            if (!pinned.isNull() && s->peerCertificate() != pinned) {
                fail(tr("Server certificate does not match the pinned certificate"));
                s->abort();
                return;
            }
            m_up = true;
            Q_EMIT connected();
        });
        connect(s, &QSslSocket::disconnected, this, [this] {
            if (m_up && !m_done) { m_done = true; Q_EMIT closed(); }
        });
        connect(s, &QSslSocket::errorOccurred, this, [this, s](QAbstractSocket::SocketError err) {
            if (m_up && err == QAbstractSocket::RemoteHostClosedError)
                return;
            fail(s->errorString());
        });
        s->connectToHostEncrypted(m_ep.host, m_ep.port);
        return;
    }

    auto *s = new QLocalSocket(this);
    m_dev = s;
    connect(s, &QLocalSocket::disconnected, this, [this] {
        if (m_up && !m_done) { m_done = true; Q_EMIT closed(); }
    });
    connect(s, &QLocalSocket::errorOccurred, this, [this, s](QLocalSocket::LocalSocketError err) {
        if (m_up && err == QLocalSocket::PeerClosedError)
            return;
        fail(s->errorString());
    });
    if (m_ep.kind == Endpoint::Bridge) {
        QString err;
        const int fd = AdminBridge::instance()->openFd(&err);
        if (fd < 0 || !s->setSocketDescriptor(fd)) {
            QTimer::singleShot(0, this, [this, err] {
                fail(err.isEmpty() ? tr("Administrator access is not available") : err);
            });
            return;
        }
        m_up = true;
        QTimer::singleShot(0, this, [this] { Q_EMIT connected(); });
        return;
    }
    connect(s, &QLocalSocket::connected, this, [this] {
        m_up = true;
        Q_EMIT connected();
    });
    s->connectToServer(m_ep.path);
}

void Conn::close()
{
    m_done = true;
    if (auto *l = qobject_cast<QLocalSocket *>(m_dev))
        l->abort();
    else if (auto *t = qobject_cast<QSslSocket *>(m_dev))
        t->abort();
}

// ---------------------------------------------------------------- HttpRequest

HttpRequest::HttpRequest(const Endpoint &ep, const QByteArray &method, const QString &target, QObject *parent)
    : QObject(parent), m_conn(new Conn(ep, this)), m_method(method), m_target(target)
{
    connect(m_conn, &Conn::connected, this, &HttpRequest::sendRequest);
    connect(m_conn, &Conn::failed, this, [this](const QString &e) { finish(e); });
    connect(m_conn, &Conn::closed, this, [this] {
        onData();
        if (m_state == Done)
            return;
        if (m_state == Body && m_mode == UntilClose)
            finish();
        else
            finish(tr("Connection closed unexpectedly"));
    });
}

void HttpRequest::setUpload(QIODevice *source, qint64 size)
{
    m_upload = source;
    m_uploadSize = size;
}

void HttpRequest::start() { m_conn->open(); }

void HttpRequest::abort() { finish(tr("Cancelled")); }

void HttpRequest::sendRequest()
{
    QIODevice *d = m_conn->dev();
    connect(d, &QIODevice::readyRead, this, &HttpRequest::onData);
    QByteArray head = m_method + ' ' + m_target.toUtf8() + " HTTP/1.1\r\n";
    head += "Host: " + m_conn->hostHeader() + "\r\n";
    head += "User-Agent: IncusQt/" INCUSQT_VERSION "\r\nConnection: close\r\n";
    for (auto it = m_reqHeaders.cbegin(); it != m_reqHeaders.cend(); ++it)
        head += it.key() + ": " + it.value() + "\r\n";
    if (m_upload)
        head += "Content-Length: " + QByteArray::number(m_uploadSize) + "\r\n";
    else if (!m_reqBody.isEmpty() || m_method == "POST" || m_method == "PUT" || m_method == "PATCH")
        head += "Content-Length: " + QByteArray::number(m_reqBody.size()) + "\r\n";
    head += "\r\n";
    d->write(head);
    if (m_upload) {
        connect(d, &QIODevice::bytesWritten, this, &HttpRequest::pumpUpload);
        pumpUpload();
    } else if (!m_reqBody.isEmpty()) {
        d->write(m_reqBody);
    }
}

void HttpRequest::pumpUpload()
{
    QIODevice *d = m_conn->dev();
    while (m_upload && m_uploaded < m_uploadSize && d->bytesToWrite() < (1 << 20)) {
        const QByteArray chunk = m_upload->read(qMin<qint64>(1 << 18, m_uploadSize - m_uploaded));
        if (chunk.isEmpty())
            break;
        m_uploaded += chunk.size();
        d->write(chunk);
    }
    Q_EMIT progress(m_uploaded - d->bytesToWrite(), m_uploadSize);
}

void HttpRequest::onData()
{
    if (m_state == Done || !m_conn->dev())
        return;
    m_buf += m_conn->dev()->readAll();

    while (m_state == Head) {
        const int end = m_buf.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        const QList<QByteArray> lines = m_buf.left(end).split('\n');
        m_buf.remove(0, end + 4);
        const QList<QByteArray> status = lines.value(0).trimmed().split(' ');
        m_resp.status = status.value(1).toInt();
        if (m_resp.status == 100)
            continue; // interim response, the real one follows
        for (int i = 1; i < lines.size(); ++i) {
            const int colon = lines[i].indexOf(':');
            if (colon > 0)
                m_resp.headers[lines[i].left(colon).trimmed().toLower()] = lines[i].mid(colon + 1).trimmed();
        }
        m_state = Body;
        if (m_method == "HEAD" || m_resp.status == 204 || m_resp.status == 304) {
            finish();
            return;
        }
        if (m_resp.headers.value("transfer-encoding").toLower().contains("chunked")) {
            m_mode = Chunked;
        } else if (m_resp.headers.contains("content-length")) {
            m_mode = Length;
            m_remaining = m_total = m_resp.headers.value("content-length").toLongLong();
        } else {
            m_mode = UntilClose;
        }
    }
    if (m_state == Body && consumeBody())
        finish();
}

// Returns true once the whole body has been received.
bool HttpRequest::consumeBody()
{
    auto deliver = [this](const QByteArray &data) {
        if (data.isEmpty())
            return;
        m_received += data.size();
        if (m_sink && m_resp.status / 100 == 2)
            m_sink->write(data);
        else
            m_resp.body += data;
        Q_EMIT progress(m_received, m_total);
    };

    if (m_mode == UntilClose) {
        deliver(m_buf);
        m_buf.clear();
        return false;
    }
    if (m_mode == Length) {
        const QByteArray part = m_buf.left(m_remaining);
        m_buf.remove(0, part.size());
        m_remaining -= part.size();
        deliver(part);
        return m_remaining == 0;
    }
    for (;;) { // chunked
        if (m_chunkHeader) {
            const int nl = m_buf.indexOf("\r\n");
            if (nl < 0)
                return false;
            const QByteArray line = m_buf.left(nl);
            m_buf.remove(0, nl + 2);
            if (line.isEmpty())
                continue; // CRLF that terminates the previous chunk
            m_remaining = line.split(';').first().trimmed().toLongLong(nullptr, 16);
            if (m_remaining == 0)
                return true;
            m_chunkHeader = false;
        }
        if (m_buf.isEmpty())
            return false;
        const QByteArray part = m_buf.left(m_remaining);
        m_buf.remove(0, part.size());
        m_remaining -= part.size();
        deliver(part);
        if (m_remaining == 0)
            m_chunkHeader = true;
    }
}

void HttpRequest::finish(const QString &error)
{
    if (m_state == Done)
        return;
    m_state = Done;
    m_resp.error = error;
    m_conn->close();
    Q_EMIT finished(m_resp);
    deleteLater();
}

// ---------------------------------------------------------------- WebSocket

WebSocket::WebSocket(const Endpoint &ep, const QString &target, QObject *parent)
    : QObject(parent), m_conn(new Conn(ep, this)), m_target(target)
{
    connect(m_conn, &Conn::connected, this, [this] {
        QIODevice *d = m_conn->dev();
        connect(d, &QIODevice::readyRead, this, &WebSocket::onData);
        QByteArray key(16, 0);
        for (char &c : key)
            c = char(QRandomGenerator::global()->bounded(256));
        d->write("GET " + m_target.toUtf8() + " HTTP/1.1\r\nHost: " + m_conn->hostHeader()
                 + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
                   "Sec-WebSocket-Key: " + key.toBase64() + "\r\nUser-Agent: IncusQt/" INCUSQT_VERSION "\r\n\r\n");
    });
    connect(m_conn, &Conn::failed, this, [this](const QString &e) {
        if (m_closed)
            return;
        m_closed = true;
        m_open = false;
        Q_EMIT failed(e);
        Q_EMIT closed();
    });
    connect(m_conn, &Conn::closed, this, [this] {
        if (m_closed)
            return;
        onData();
        if (m_closed)
            return;
        m_closed = true;
        const bool wasOpen = m_open;
        m_open = false;
        if (!wasOpen)
            Q_EMIT failed(tr("Connection closed during handshake"));
        Q_EMIT closed();
    });
}

void WebSocket::open() { m_conn->open(); }

void WebSocket::close()
{
    if (m_closed)
        return;
    if (m_open)
        sendFrame(0x8, QByteArray::fromHex("03e8"));
    m_closed = true;
    m_open = false;
    // Give the close frame a moment to flush before tearing the socket down.
    QTimer::singleShot(50, m_conn, [c = m_conn] { c->close(); });
    Q_EMIT closed();
}

void WebSocket::sendFrame(quint8 opcode, const QByteArray &payload)
{
    if (!m_open || !m_conn->dev())
        return;
    QByteArray frame;
    frame.reserve(payload.size() + 14);
    frame += char(0x80 | opcode);
    const quint64 len = payload.size();
    if (len < 126) {
        frame += char(0x80 | len);
    } else if (len < 65536) {
        frame += char(0x80 | 126);
        const quint16 be = qToBigEndian<quint16>(len);
        frame.append(reinterpret_cast<const char *>(&be), 2);
    } else {
        frame += char(0x80 | 127);
        const quint64 be = qToBigEndian<quint64>(len);
        frame.append(reinterpret_cast<const char *>(&be), 8);
    }
    const quint32 maskWord = QRandomGenerator::global()->generate();
    const char *mask = reinterpret_cast<const char *>(&maskWord);
    frame.append(mask, 4);
    const int offset = frame.size();
    frame += payload;
    char *p = frame.data() + offset;
    for (qsizetype i = 0; i < payload.size(); ++i)
        p[i] ^= mask[i & 3];
    m_conn->dev()->write(frame);
}

void WebSocket::onData()
{
    if (m_closed || !m_conn->dev())
        return;
    m_buf += m_conn->dev()->readAll();

    if (!m_open) {
        const int end = m_buf.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        const QByteArray head = m_buf.left(end);
        m_buf.remove(0, end + 4);
        if (!head.startsWith("HTTP/1.1 101")) {
            m_closed = true;
            // Incus answers failed upgrades with its usual JSON error body.
            QString detail = QString::fromUtf8(head.left(head.indexOf('\r')));
            const int err = m_buf.indexOf("\"error\":\"");
            if (err >= 0)
                detail = QString::fromUtf8(m_buf.mid(err + 9, m_buf.indexOf('"', err + 9) - err - 9));
            m_conn->close();
            Q_EMIT failed(detail);
            Q_EMIT closed();
            return;
        }
        m_open = true;
        Q_EMIT opened();
    }

    while (m_open && m_buf.size() >= 2) {
        const auto *b = reinterpret_cast<const uchar *>(m_buf.constData());
        const bool fin = b[0] & 0x80;
        const quint8 opcode = b[0] & 0x0f;
        const bool masked = b[1] & 0x80;
        quint64 len = b[1] & 0x7f;
        int pos = 2;
        if (len == 126) {
            if (m_buf.size() < 4)
                return;
            len = qFromBigEndian<quint16>(b + 2);
            pos = 4;
        } else if (len == 127) {
            if (m_buf.size() < 10)
                return;
            len = qFromBigEndian<quint64>(b + 2);
            pos = 10;
        }
        if (masked)
            pos += 4;
        if (quint64(m_buf.size()) < pos + len)
            return;
        QByteArray payload = m_buf.mid(pos, len);
        if (masked) {
            const char *mask = m_buf.constData() + pos - 4;
            for (qsizetype i = 0; i < payload.size(); ++i)
                payload[i] = payload[i] ^ mask[i & 3];
        }
        m_buf.remove(0, pos + len);

        switch (opcode) {
        case 0x0:
        case 0x1:
        case 0x2:
            if (opcode != 0)
                m_fragmentOp = opcode;
            m_fragment += payload;
            if (fin) {
                const QByteArray msg = m_fragment;
                m_fragment.clear();
                if (m_fragmentOp == 0x1)
                    Q_EMIT textMessage(QString::fromUtf8(msg));
                else
                    Q_EMIT binaryMessage(msg);
            }
            break;
        case 0x8:
            sendFrame(0x8, payload.left(2));
            m_open = false;
            m_closed = true;
            m_conn->close();
            Q_EMIT closed();
            return;
        case 0x9:
            sendFrame(0xA, payload);
            break;
        default:
            break;
        }
    }
}
