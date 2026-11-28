// Client for the Incus REST API (https://linuxcontainers.org/incus/docs/main/rest-api/).
#pragma once

#include "Net.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>
#include <functional>

struct Result {
    bool ok = false;
    int code = 0;
    QString error;
    QJsonValue data;        // "metadata" of the response (or the finished operation)
    QJsonObject operation;  // set when the server answered with a background operation
    HttpResponse http;

    QJsonObject obj() const { return data.toObject(); }
    QJsonArray arr() const { return data.toArray(); }
};
using Callback = std::function<void(const Result &)>;

struct TrackedOp {
    QString id, title, status, error;
    QJsonObject json;
    bool running = true;
};

class IncusClient : public QObject {
    Q_OBJECT
public:
    enum ToastLevel { Info, Success, Error };

    static IncusClient *instance();

    // ---- connection
    QList<Endpoint> remotes() const;
    static QString localSocketPath(bool *restricted = nullptr);
    void connectTo(const Endpoint &ep);
    const Endpoint &endpoint() const { return m_ep; }
    bool isConnected() const { return m_connected; }
    QString connectionError() const { return m_error; }
    QJsonObject server() const { return m_server; }
    QJsonObject env() const { return m_server.value("environment").toObject(); }
    bool hasExtension(const QString &name) const { return m_extensions.contains(name); }
    QString project() const { return m_project; }
    QStringList projects() const { return m_projects; }
    void setProject(const QString &project);
    void refreshProjects();

    // ---- requests. `ctx` guards the callback: if it is destroyed first, the
    // callback is dropped.
    QString url(const QString &path) const; // appends the current project
    void get(const QString &path, QObject *ctx, Callback cb);
    void send(const QByteArray &method, const QString &path, const QJsonValue &body, QObject *ctx, Callback cb);
    // Sends a change, waits for a resulting background operation, and reports
    // the outcome as a toast. `title` describes the action ("Start web1").
    void run(const QString &title, const QByteArray &method, const QString &path, const QJsonValue &body = {},
             QObject *ctx = nullptr, Callback cb = {});
    void waitOperation(const QString &title, const Result &started, QObject *ctx, Callback cb);
    HttpRequest *raw(const QByteArray &method, const QString &path);
    WebSocket *socket(const QString &path, QObject *parent);

    QList<TrackedOp> operations() const { return m_ops; }
    int runningOperations() const;
    void cancelOperation(const QString &id);
    void notify(const QString &message, ToastLevel level = Info) { Q_EMIT toast(message, level); }

Q_SIGNALS:
    void connectionChanged();
    void projectChanged();
    void projectsChanged();
    // A lifecycle event, e.g. action "instance-started", source "/1.0/instances/web1".
    void lifecycle(const QString &action, const QString &source);
    void operationsChanged();
    void toast(const QString &message, int level);

private:
    explicit IncusClient(QObject *parent = nullptr);
    void startEvents();
    void trackOp(const QJsonObject &op, const QString &title = {});
    static Result parse(const HttpResponse &r);

    Endpoint m_ep;
    bool m_connected = false;
    QString m_error;
    QJsonObject m_server;
    QStringList m_extensions;
    QString m_project;
    QStringList m_projects;
    QPointer<WebSocket> m_events;
    int m_generation = 0;
    QList<TrackedOp> m_ops;
};

inline IncusClient *incus() { return IncusClient::instance(); }
