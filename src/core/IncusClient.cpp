#include "IncusClient.h"

#include "Yaml.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTimer>
#include <QUrl>
#include <unistd.h>

IncusClient *IncusClient::instance()
{
    static auto *client = new IncusClient(qApp);
    return client;
}

IncusClient::IncusClient(QObject *parent) : QObject(parent) {}

// Mirrors what the `incus` CLI does: prefer the full socket, fall back to the
// per-user one served by incus-user (restricted to a personal project).
QString IncusClient::localSocketPath(bool *restricted)
{
    if (restricted)
        *restricted = false;
    const QByteArray envSocket = qgetenv("INCUS_SOCKET");
    if (!envSocket.isEmpty())
        return QString::fromLocal8Bit(envSocket);
    QStringList dirs;
    if (qEnvironmentVariableIsSet("INCUS_DIR"))
        dirs << qEnvironmentVariable("INCUS_DIR");
    dirs << QStringLiteral("/var/lib/incus") << QStringLiteral("/run/incus");
    for (const QString &d : dirs) {
        const QString p = d + "/unix.socket";
        if (::access(p.toLocal8Bit().constData(), R_OK | W_OK) == 0)
            return p;
    }
    for (const QString &d : dirs) {
        const QString p = d + "/unix.socket.user";
        if (::access(p.toLocal8Bit().constData(), R_OK | W_OK) == 0) {
            if (restricted)
                *restricted = true;
            return p;
        }
    }
    return dirs.first() + "/unix.socket";
}

QList<Endpoint> IncusClient::remotes() const
{
    QList<Endpoint> list;
    QString confDir = qEnvironmentVariable("INCUS_CONF");
    if (confDir.isEmpty())
        confDir = QDir::homePath() + "/.config/incus";

    Endpoint local;
    local.name = QStringLiteral("local");
    local.kind = Endpoint::Unix;
    local.path = localSocketPath();

    QFile f(confDir + "/config.yml");
    QString defaultRemote = QStringLiteral("local");
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonObject conf = Yaml::parse(QString::fromUtf8(f.readAll())).toObject();
        defaultRemote = conf.value("default-remote").toString(defaultRemote);
        const QJsonObject remotes = conf.value("remotes").toObject();
        for (auto it = remotes.begin(); it != remotes.end(); ++it) {
            const QJsonObject r = it.value().toObject();
            const QString proto = r.value("protocol").toString();
            if (!proto.isEmpty() && proto != "incus")
                continue; // image servers etc.
            const QString addr = r.value("addr").toString();
            if (addr.startsWith("unix:")) {
                QString path = addr.mid(5);
                while (path.startsWith("//"))
                    path.remove(0, 1);
                if (it.key() == "local") {
                    if (path.size() > 1)
                        local.path = path;
                    local.project = r.value("project").toString();
                    continue;
                }
                Endpoint e;
                e.name = it.key();
                e.path = path.size() > 1 ? path : local.path;
                e.project = r.value("project").toString();
                list << e;
            } else if (addr.startsWith("https://")) {
                const QUrl u(addr);
                Endpoint e;
                e.kind = Endpoint::Tls;
                e.name = it.key();
                e.host = u.host();
                e.port = quint16(u.port(8443));
                e.certFile = confDir + "/client.crt";
                e.keyFile = confDir + "/client.key";
                e.serverCertFile = confDir + "/servercerts/" + it.key() + ".crt";
                e.project = r.value("project").toString();
                list << e;
            }
        }
    }
    list.prepend(local);
    // Put the CLI's default remote first so it is what we connect to on start.
    for (int i = 1; i < list.size(); ++i) {
        if (list[i].name == defaultRemote) {
            list.move(i, 0);
            break;
        }
    }
    return list;
}

void IncusClient::connectTo(const Endpoint &ep)
{
    ++m_generation;
    m_ep = ep;
    m_connected = false;
    m_error.clear();
    m_server = {};
    m_ops.clear();
    if (m_events) {
        m_events->disconnect(this);
        m_events->close();
        m_events->deleteLater();
    }
    Q_EMIT operationsChanged();

    const int gen = m_generation;
    get(QStringLiteral("/1.0"), this, [this, gen](const Result &r) {
        if (gen != m_generation)
            return;
        if (!r.ok) {
            m_error = r.error;
            Q_EMIT connectionChanged();
            return;
        }
        m_server = r.obj();
        m_extensions.clear();
        for (const QJsonValue &v : m_server.value("api_extensions").toArray())
            m_extensions << v.toString();
        if (m_server.value("auth").toString() != "trusted") {
            m_error = tr("This client is not trusted by the server. Add it with `incus remote add` first.");
            Q_EMIT connectionChanged();
            return;
        }
        get(QStringLiteral("/1.0/projects?recursion=1"), this, [this, gen](const Result &pr) {
            if (gen != m_generation)
                return;
            m_projects.clear();
            for (const QJsonValue &v : pr.arr())
                m_projects << v.toObject().value("name").toString();
            if (m_projects.isEmpty())
                m_projects << QStringLiteral("default");
            QString want = m_ep.project;
            if (!m_projects.contains(want))
                want = m_projects.contains(m_project) ? m_project
                     : m_projects.contains("default") ? QStringLiteral("default") : m_projects.first();
            m_project = want;
            m_connected = true;
            startEvents();
            Q_EMIT projectsChanged();
            Q_EMIT connectionChanged();
            Q_EMIT projectChanged();
        });
    });
}

void IncusClient::refreshProjects()
{
    get(QStringLiteral("/1.0/projects?recursion=1"), this, [this](const Result &r) {
        if (!r.ok)
            return;
        QStringList names;
        for (const QJsonValue &v : r.arr())
            names << v.toObject().value("name").toString();
        if (names == m_projects)
            return;
        m_projects = names;
        Q_EMIT projectsChanged();
        if (!m_projects.contains(m_project) && !m_projects.isEmpty())
            setProject(m_projects.contains("default") ? QStringLiteral("default") : m_projects.first());
    });
}

void IncusClient::setProject(const QString &project)
{
    if (project == m_project || project.isEmpty())
        return;
    m_project = project;
    startEvents();
    Q_EMIT projectChanged();
}

void IncusClient::startEvents()
{
    if (m_events) {
        m_events->disconnect(this);
        m_events->close();
        m_events->deleteLater();
    }
    auto *ws = socket(QStringLiteral("/1.0/events?type=operation,lifecycle"), this);
    m_events = ws;
    connect(ws, &WebSocket::textMessage, this, [this](const QString &text) {
        const QJsonObject ev = QJsonDocument::fromJson(text.toUtf8()).object();
        const QJsonObject meta = ev.value("metadata").toObject();
        const QString type = ev.value("type").toString();
        if (type == "lifecycle") {
            const QString action = meta.value("action").toString();
            if (action.startsWith("project-"))
                refreshProjects();
            Q_EMIT lifecycle(action, meta.value("source").toString());
        } else if (type == "operation") {
            trackOp(meta);
        }
    });
    const int gen = m_generation;
    connect(ws, &WebSocket::closed, this, [this, ws, gen] {
        ws->deleteLater();
        if (gen != m_generation || m_events != ws)
            return;
        // The daemon restarted or the link dropped: retry, and re-probe the server.
        QTimer::singleShot(2000, this, [this, gen] {
            if (gen != m_generation)
                return;
            get(QStringLiteral("/1.0"), this, [this, gen](const Result &r) {
                if (gen != m_generation)
                    return;
                if (r.ok != m_connected) {
                    m_connected = r.ok;
                    m_error = r.ok ? QString() : r.error;
                    Q_EMIT connectionChanged();
                    if (r.ok)
                        Q_EMIT projectChanged(); // makes every page reload
                }
                startEvents();
            });
        });
    });
    ws->open();
}

QString IncusClient::url(const QString &path) const
{
    if (m_project.isEmpty() || path.contains("project=") || path.contains("all-projects"))
        return path;
    return path + (path.contains('?') ? '&' : '?') + "project=" + QString::fromUtf8(QUrl::toPercentEncoding(m_project));
}

Result IncusClient::parse(const HttpResponse &r)
{
    Result res;
    res.http = r;
    if (!r.ok()) {
        res.error = r.error;
        return res;
    }
    res.code = r.status;
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(r.body, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        res.ok = r.status / 100 == 2;
        if (!res.ok)
            res.error = QStringLiteral("HTTP %1").arg(r.status);
        return res;
    }
    const QJsonObject o = doc.object();
    const QString type = o.value("type").toString();
    if (type == "error") {
        res.code = o.value("error_code").toInt(r.status);
        res.error = o.value("error").toString();
        if (res.error.isEmpty())
            res.error = QStringLiteral("HTTP %1").arg(res.code);
        return res;
    }
    res.ok = true;
    res.data = o.value("metadata");
    if (type == "async")
        res.operation = res.data.toObject();
    return res;
}

HttpRequest *IncusClient::raw(const QByteArray &method, const QString &path)
{
    return new HttpRequest(m_ep, method, url(path), this);
}

WebSocket *IncusClient::socket(const QString &path, QObject *parent)
{
    return new WebSocket(m_ep, url(path), parent);
}

void IncusClient::get(const QString &path, QObject *ctx, Callback cb)
{
    send("GET", path, {}, ctx, std::move(cb));
}

void IncusClient::send(const QByteArray &method, const QString &path, const QJsonValue &body, QObject *ctx, Callback cb)
{
    HttpRequest *req = raw(method, path);
    if (!body.isNull() && !body.isUndefined()) {
        req->setHeader("Content-Type", "application/json");
        req->setBody(body.isArray() ? QJsonDocument(body.toArray()).toJson(QJsonDocument::Compact)
                                    : QJsonDocument(body.toObject()).toJson(QJsonDocument::Compact));
    }
    connect(req, &HttpRequest::finished, ctx ? ctx : this, [cb = std::move(cb)](const HttpResponse &r) {
        if (cb)
            cb(parse(r));
    });
    req->start();
}

void IncusClient::run(const QString &title, const QByteArray &method, const QString &path, const QJsonValue &body,
                      QObject *ctx, Callback cb)
{
    // The toast must appear even if the widget that started the action is gone.
    QPointer<QObject> guard(ctx);
    const bool guarded = ctx != nullptr;
    send(method, path, body, this, [=, this](const Result &r) {
        waitOperation(title, r, this, [=](const Result &done) {
            if (cb && (!guarded || guard))
                cb(done);
        });
    });
}

void IncusClient::waitOperation(const QString &title, const Result &started, QObject *ctx, Callback cb)
{
    if (!started.ok) {
        if (!title.isEmpty())
            notify(tr("%1 failed: %2").arg(title, started.error), Error);
        if (cb)
            cb(started);
        return;
    }
    if (started.operation.isEmpty()) {
        if (!title.isEmpty())
            notify(title, Success);
        if (cb)
            cb(started);
        return;
    }
    const QString id = started.operation.value("id").toString();
    trackOp(started.operation, title);
    get(QStringLiteral("/1.0/operations/%1/wait").arg(id), ctx ? ctx : this, [=, this](const Result &w) {
        Result res = w;
        const QJsonObject op = w.obj();
        if (w.ok) {
            trackOp(op, title);
            if (op.value("status_code").toInt() != 200) {
                res.ok = false;
                res.error = op.value("err").toString(op.value("status").toString());
            }
        }
        if (!title.isEmpty()) {
            if (res.ok)
                notify(title, Success);
            else
                notify(tr("%1 failed: %2").arg(title, res.error), Error);
        }
        if (cb)
            cb(res);
    });
}

void IncusClient::trackOp(const QJsonObject &op, const QString &title)
{
    const QString id = op.value("id").toString();
    if (id.isEmpty())
        return;
    // Console/exec sessions are long-lived websocket operations, not "tasks".
    if (op.value("class").toString() == "websocket")
        return;
    TrackedOp *t = nullptr;
    for (TrackedOp &o : m_ops)
        if (o.id == id)
            t = &o;
    if (!t) {
        m_ops.prepend(TrackedOp{id, {}, {}, {}, {}, true});
        t = &m_ops.first();
        while (m_ops.size() > 100)
            m_ops.removeLast();
    }
    if (!title.isEmpty())
        t->title = title;
    if (t->title.isEmpty())
        t->title = op.value("description").toString();
    const int code = op.value("status_code").toInt();
    // Events can arrive out of order; never move a finished operation back.
    if (!t->running && code < 200)
        return;
    t->json = op;
    t->status = op.value("status").toString();
    t->error = op.value("err").toString();
    t->running = code < 200;
    Q_EMIT operationsChanged();
}

int IncusClient::runningOperations() const
{
    int n = 0;
    for (const TrackedOp &o : m_ops)
        n += o.running;
    return n;
}

void IncusClient::cancelOperation(const QString &id)
{
    run(tr("Cancel operation"), "DELETE", "/1.0/operations/" + id);
}
