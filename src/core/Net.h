// Minimal HTTP/1.1 and WebSocket (RFC 6455) clients that work over any
// stream: a unix socket, a file descriptor handed over by the admin helper,
// or TLS. Qt's own network stack cannot speak WebSocket over unix sockets,
// which is what the Incus daemon listens on.
#pragma once

#include <QByteArray>
#include <QIODevice>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>

struct Endpoint {
    enum Kind { Unix, Tls, Bridge };
    Kind kind = Unix;
    QString name;       // remote name as in `incus remote list`
    QString path;       // unix socket path
    QString host;       // TLS host
    quint16 port = 8443;
    QString certFile, keyFile, serverCertFile;
    QString project;    // preferred project, may be empty

    QString describe() const;
};

// One connected byte stream to an endpoint.
class Conn : public QObject {
    Q_OBJECT
public:
    explicit Conn(const Endpoint &ep, QObject *parent = nullptr);
    void open();
    void close();
    QIODevice *dev() const { return m_dev; }
    QByteArray hostHeader() const;

Q_SIGNALS:
    void connected();
    void closed();
    void failed(const QString &error);

private:
    Endpoint m_ep;
    QIODevice *m_dev = nullptr;
    bool m_up = false;
    bool m_done = false;
    void fail(const QString &e);
};

struct HttpResponse {
    int status = 0;
    QMap<QByteArray, QByteArray> headers; // lower-cased names
    QByteArray body;
    QString error; // transport level error; empty when a response was received
    bool ok() const { return error.isEmpty(); }
};

// A single HTTP request on its own connection. Deletes itself when done.
class HttpRequest : public QObject {
    Q_OBJECT
public:
    HttpRequest(const Endpoint &ep, const QByteArray &method, const QString &target, QObject *parent = nullptr);
    void setHeader(const QByteArray &name, const QByteArray &value) { m_reqHeaders[name] = value; }
    void setBody(const QByteArray &body) { m_reqBody = body; }
    void setUpload(QIODevice *source, qint64 size); // streamed request body
    void setSink(QIODevice *sink) { m_sink = sink; } // streamed response body (2xx only)
    void start();
    void abort();

Q_SIGNALS:
    void finished(const HttpResponse &response);
    void progress(qint64 done, qint64 total);

private:
    void sendRequest();
    void pumpUpload();
    void onData();
    bool consumeBody();
    void finish(const QString &error = {});

    Conn *m_conn;
    QByteArray m_method;
    QString m_target;
    QMap<QByteArray, QByteArray> m_reqHeaders;
    QByteArray m_reqBody;
    QPointer<QIODevice> m_upload;
    qint64 m_uploadSize = 0, m_uploaded = 0;
    QPointer<QIODevice> m_sink;

    QByteArray m_buf;
    HttpResponse m_resp;
    enum { Head, Body, Done } m_state = Head;
    enum { Length, Chunked, UntilClose } m_mode = UntilClose;
    qint64 m_remaining = 0;  // bytes left (Length) or left in the current chunk
    qint64 m_received = 0, m_total = -1;
    bool m_chunkHeader = true;
};

class WebSocket : public QObject {
    Q_OBJECT
public:
    WebSocket(const Endpoint &ep, const QString &target, QObject *parent = nullptr);
    void open();
    void close();
    bool isOpen() const { return m_open; }
    void sendText(const QString &text) { sendFrame(0x1, text.toUtf8()); }
    void sendBinary(const QByteArray &data) { sendFrame(0x2, data); }

Q_SIGNALS:
    void opened();
    void textMessage(const QString &text);
    void binaryMessage(const QByteArray &data);
    void closed();
    void failed(const QString &error);

private:
    void sendFrame(quint8 opcode, const QByteArray &payload);
    void onData();

    Conn *m_conn;
    QString m_target;
    QByteArray m_buf, m_fragment;
    quint8 m_fragmentOp = 0;
    bool m_open = false, m_closed = false;
};
