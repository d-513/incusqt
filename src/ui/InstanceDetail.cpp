#include "InstanceDetail.h"

#include "ConfigEditor.h"
#include "Pages.h"
#include "ResourcePage.h"
#include "SpiceWidget.h"
#include "TerminalWidget.h"
#include "Theme.h"
#include "Widgets.h"
#include "core/IncusClient.h"
#include "core/Util.h"
#include "core/Yaml.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

using Pages::S;
using Util::enc;

namespace {

QTreeWidget *makeTree(const QStringList &headers)
{
    auto *t = new QTreeWidget;
    t->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    t->setRootIsDecorated(false);
    t->setUniformRowHeights(true);
    t->setHeaderLabels(headers);
    t->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    t->setItemDelegate(new Ui::PillDelegate(t));
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setAllColumnsShowFocus(true);
    return t;
}

QVBoxLayout *tabLayout(QWidget *w)
{
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(0, 16, 0, 0);
    v->setSpacing(12);
    return v;
}

// Download `apiPath` to a local file, with toasts for the outcome.
void download(QWidget *parent, const QString &apiPath, const QString &suggested, const QString &what)
{
    const QString file = QFileDialog::getSaveFileName(parent, QObject::tr("Save %1").arg(what), suggested);
    if (file.isEmpty())
        return;
    auto *f = new QFile(file);
    if (!f->open(QIODevice::WriteOnly)) {
        incus()->notify(f->errorString(), IncusClient::Error);
        delete f;
        return;
    }
    HttpRequest *req = incus()->raw("GET", apiPath);
    f->setParent(req);
    req->setSink(f);
    incus()->notify(QObject::tr("Downloading %1…").arg(what));
    QObject::connect(req, &HttpRequest::finished, incus(), [what, file](const HttpResponse &r) {
        if (r.ok() && r.status == 200) {
            incus()->notify(QObject::tr("Saved %1 to %2").arg(what, file), IncusClient::Success);
        } else {
            QFile::remove(file);
            const QString err = r.ok() ? QJsonDocument::fromJson(r.body).object().value("error").toString() : r.error;
            incus()->notify(QObject::tr("Download of %1 failed: %2").arg(what, err), IncusClient::Error);
        }
    });
    req->start();
}

// ================================================================ Overview

class OverviewTab : public QWidget {
public:
    explicit OverviewTab(InstanceDetail *d) : m_d(d)
    {
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        outer->addWidget(scroll);
        auto *body = new QWidget;
        scroll->setWidget(body);
        auto *v = tabLayout(body);

        auto *graphs = new QGridLayout;
        graphs->setSpacing(14);
        const auto &k = Theme::c();
        m_cpu = new Ui::Sparkline(tr("CPU"), k.accent);
        m_cpu->setFormatter([](double x) { return QString::number(x, 'f', x < 10 ? 1 : 0) + " %"; });
        m_mem = new Ui::Sparkline(tr("Memory"), k.blue);
        m_mem->setFormatter([](double x) { return Util::bytes(x); });
        m_rx = new Ui::Sparkline(tr("Network received"), k.green);
        m_rx->setFormatter([](double x) { return Util::bytes(x) + "/s"; });
        m_tx = new Ui::Sparkline(tr("Network sent"), k.violet);
        m_tx->setFormatter([](double x) { return Util::bytes(x) + "/s"; });
        graphs->addWidget(m_cpu, 0, 0);
        graphs->addWidget(m_mem, 0, 1);
        graphs->addWidget(m_rx, 0, 2);
        graphs->addWidget(m_tx, 0, 3);
        v->addLayout(graphs);

        auto *cards = new QHBoxLayout;
        cards->setSpacing(14);
        m_info = new QGridLayout;
        m_net = new QGridLayout;
        cards->addWidget(Ui::card(m_info), 1);
        cards->addWidget(Ui::card(m_net), 1);
        v->addLayout(cards);
        v->addStretch();

        connect(d, &InstanceDetail::instanceChanged, this, [this] { rebuild(); });
        connect(d, &InstanceDetail::stateSampled, this, [this](const QJsonObject &s) { sample(s); });
    }

private:
    static void clear(QGridLayout *g)
    {
        while (QLayoutItem *item = g->takeAt(0)) {
            delete item->widget();
            delete item;
        }
    }

    static void addRows(QGridLayout *g, const QString &title, const QList<QPair<QString, QString>> &rows)
    {
        g->setHorizontalSpacing(18);
        g->setVerticalSpacing(7);
        g->addWidget(Ui::label(title, "sectionTitle"), 0, 0, 1, 2);
        int r = 1;
        for (const auto &row : rows) {
            if (row.second.isEmpty())
                continue;
            g->addWidget(Ui::label(row.first, "cardLabel"), r, 0, Qt::AlignTop);
            auto *val = Ui::label(row.second, "cardValue");
            val->setWordWrap(true);
            val->setTextInteractionFlags(Qt::TextSelectableByMouse);
            g->addWidget(val, r++, 1);
        }
        g->setColumnStretch(1, 1);
        g->setRowStretch(r, 1);
    }

    void rebuild()
    {
        const QJsonObject &o = m_d->instance();
        const QJsonObject cfg = o.value("expanded_config").toObject();
        const QJsonObject state = o.value("state").toObject();
        clear(m_info);
        QStringList profiles;
        for (const QJsonValue &p : o.value("profiles").toArray())
            profiles << p.toString();
        QString image = cfg.value("image.description").toString();
        if (image.isEmpty())
            image = (cfg.value("image.os").toString() + ' ' + cfg.value("image.release").toString()).trimmed();
        const QJsonObject root = state.value("disk").toObject().value("root").toObject();
        QString disk;
        if (root.value("usage").toDouble() > 0)
            disk = root.value("total").toDouble() > 0
                ? tr("%1 of %2").arg(Util::bytes(root.value("usage").toDouble()), Util::bytes(root.value("total").toDouble()))
                : Util::bytes(root.value("usage").toDouble());
        addRows(m_info, tr("Details"), {
            {tr("Description"), S(o, "description")},
            {tr("Type"), m_d->isVm() ? tr("Virtual machine") : tr("Container")},
            {tr("Image"), image},
            {tr("Architecture"), S(o, "architecture")},
            {tr("Profiles"), profiles.join(", ")},
            {tr("CPU limit"), cfg.value("limits.cpu").toString(tr("unlimited"))},
            {tr("Memory limit"), cfg.value("limits.memory").toString(tr("unlimited"))},
            {tr("Root disk"), disk},
            {tr("Processes"), state.value("processes").toInt() > 0 ? QString::number(state.value("processes").toInt()) : QString()},
            {tr("Autostart"), cfg.value("boot.autostart").toString(tr("last state"))},
            {tr("Created"), Util::date(S(o, "created_at"))},
            {tr("Last started"), Util::date(S(o, "last_used_at"))},
            {tr("Location"), S(o, "location") == "none" ? QString() : S(o, "location")},
        });

        clear(m_net);
        QList<QPair<QString, QString>> rows;
        const QJsonObject net = state.value("network").toObject();
        for (auto it = net.begin(); it != net.end(); ++it) {
            if (it.key() == "lo")
                continue;
            const QJsonObject n = it.value().toObject();
            QStringList lines;
            for (const QJsonValue &a : n.value("addresses").toArray()) {
                const QJsonObject ao = a.toObject();
                if (S(ao, "scope") == "global")
                    lines << S(ao, "address") + '/' + S(ao, "netmask");
            }
            lines << tr("MAC %1 · %2").arg(S(n, "hwaddr"), S(n, "state"));
            rows.append({it.key(), lines.join("\n")});
        }
        if (rows.isEmpty())
            rows.append({m_d->isRunning() ? (m_d->isVm() ? tr("No data: the guest agent is not running") : tr("No interfaces"))
                                          : tr("The instance is not running"), QStringLiteral(" ")});
        addRows(m_net, tr("Network"), rows);
        if (!m_d->isRunning()) {
            m_cpu->clear();
            m_mem->clear();
            m_rx->clear();
            m_tx->clear();
            m_haveLast = false;
        }
    }

    void sample(const QJsonObject &s)
    {
        const double cpu = s.value("cpu").toObject().value("usage").toDouble();
        const double mem = s.value("memory").toObject().value("usage").toDouble();
        const double memTotal = s.value("memory").toObject().value("total").toDouble();
        double rx = 0, tx = 0;
        const QJsonObject net = s.value("network").toObject();
        for (auto it = net.begin(); it != net.end(); ++it) {
            if (it.key() == "lo")
                continue;
            const QJsonObject c = it.value().toObject().value("counters").toObject();
            rx += c.value("bytes_received").toDouble();
            tx += c.value("bytes_sent").toDouble();
        }
        const double dt = m_clock.isValid() ? m_clock.restart() / 1000.0 : 0;
        if (!m_clock.isValid())
            m_clock.start();
        if (m_haveLast && dt > 0.2) {
            m_cpu->push(qMax(0.0, (cpu - m_lastCpu) / 1e9 / dt * 100.0));
            m_rx->push(qMax(0.0, (rx - m_lastRx) / dt));
            m_tx->push(qMax(0.0, (tx - m_lastTx) / dt));
        }
        m_mem->push(mem);
        if (memTotal > 0) {
            m_mem->setFixedMax(memTotal);
            m_mem->setDetail(tr("of %1").arg(Util::bytes(memTotal)));
        }
        m_lastCpu = cpu;
        m_lastRx = rx;
        m_lastTx = tx;
        m_haveLast = true;
    }

    InstanceDetail *m_d;
    Ui::Sparkline *m_cpu, *m_mem, *m_rx, *m_tx;
    QGridLayout *m_info, *m_net;
    QElapsedTimer m_clock;
    double m_lastCpu = 0, m_lastRx = 0, m_lastTx = 0;
    bool m_haveLast = false;
};

// ================================================================ Snapshots & backups

ResourcePage *snapshotsTab(InstanceDetail *d)
{
    auto *p = new ResourcePage({});
    p->setEmbedded();
    p->setNoun("snapshot", "snapshots");
    p->setEmptyHint(QObject::tr("Snapshots capture the instance's disk so you can roll back later."));
    const QString name = d->instanceName();
    const QString base = QStringLiteral("/1.0/instances/%1/snapshots").arg(enc(name));
    p->setEndpoint(base + "?recursion=1");
    p->setEvents({"instance-snapshot-", "instance-restored"});
    auto snap = [](const QJsonObject &o) { return S(o, "name").section('/', -1); };
    auto path = [base, snap](const QJsonObject &o) { return base + '/' + enc(snap(o)); };
    p->setKey(snap);
    p->setColumns({
        {QObject::tr("Name"), snap},
        {QObject::tr("Created"), [](const QJsonObject &o) { return Util::date(S(o, "created_at")); }, 190, false,
            [](const QJsonObject &o) { return QVariant(S(o, "created_at")); }},
        {QObject::tr("Age"), [](const QJsonObject &o) { return Util::age(S(o, "created_at")); }, 110, false,
            [](const QJsonObject &o) { return QVariant(S(o, "created_at")); }},
        {QObject::tr("Expires"), [](const QJsonObject &o) { const QString e = Util::date(S(o, "expires_at")); return e.isEmpty() ? QStringLiteral("never") : e; }, 190},
        {QObject::tr("Stateful"), [](const QJsonObject &o) { return o.value("stateful").toBool() ? QStringLiteral("Yes") : QStringLiteral("No"); }, 100},
    });
    p->addHeaderButton(QObject::tr("Create snapshot"), "snapshot", "primary", [p, base, name, d] {
        FormDialog f(p, QObject::tr("Snapshot %1").arg(name), QObject::tr("Create snapshot"));
        f.addText("name", QObject::tr("Name"), {}, QObject::tr("automatic (snapN)"));
        f.addText("expiry", QObject::tr("Expires after"), {}, QObject::tr("never, or e.g. 7d, 4w, 3M"));
        if (d->isRunning())
            f.addCheck("stateful", QObject::tr("Include running state (requires migration.stateful)"));
        if (f.exec() != QDialog::Accepted)
            return;
        QJsonObject body{{"name", f.text("name").trimmed()}, {"stateful", f.checked("stateful")}};
        // Turn "7d" style durations into an absolute expiry time.
        const QString e = f.text("expiry").trimmed();
        if (!e.isEmpty()) {
            const qint64 n = e.left(e.size() - 1).toLongLong();
            const QChar unit = e.back();
            QDateTime t = QDateTime::currentDateTimeUtc();
            if (unit == 'm') t = t.addSecs(n * 60);
            else if (unit == 'H' || unit == 'h') t = t.addSecs(n * 3600);
            else if (unit == 'd') t = t.addDays(n);
            else if (unit == 'w') t = t.addDays(n * 7);
            else if (unit == 'M') t = t.addMonths(int(n));
            else if (unit == 'y') t = t.addYears(int(n));
            else {
                incus()->notify(QObject::tr("Unknown expiry \"%1\". Use e.g. 12h, 7d, 4w, 3M, 1y.").arg(e), IncusClient::Error);
                return;
            }
            body.insert("expires_at", t.toString(Qt::ISODate));
        }
        incus()->run(QObject::tr("Snapshot %1").arg(name), "POST", base, body);
    });
    p->addAction({QObject::tr("Restore"), "restore", [p, name, snap, d](const Rows &r) {
        if (!Ui::confirm(p, QObject::tr("Restore snapshot"),
                         QObject::tr("Roll <b>%1</b> back to snapshot <b>%2</b>? Changes made since then are lost.").arg(name, snap(r.first())),
                         QObject::tr("Restore")))
            return;
        incus()->run(QObject::tr("Restore %1 to %2").arg(name, snap(r.first())), "PUT", d->path(),
                     QJsonObject{{"restore", snap(r.first())}});
    }, nullptr, true, false, true});
    p->addAction({QObject::tr("Create instance from snapshot"), "copy", [p, name, snap](const Rows &r) {
        const QString target = Ui::prompt(p, QObject::tr("New instance from snapshot"), QObject::tr("Instance name"),
                                          name + '-' + snap(r.first()), QObject::tr("Create"));
        if (!target.isEmpty())
            incus()->run(QObject::tr("Create %1 from snapshot").arg(target), "POST", "/1.0/instances",
                         QJsonObject{{"name", target}, {"source", QJsonObject{{"type", "copy"}, {"source", name + '/' + snap(r.first())},
                                                                              {"project", incus()->project()}}}});
    }, nullptr, true});
    p->addAction({QObject::tr("Rename"), "rename", [p, path, snap](const Rows &r) {
        const QString n = Ui::prompt(p, QObject::tr("Rename snapshot"), QObject::tr("New name"), snap(r.first()), QObject::tr("Rename"));
        if (!n.isEmpty() && n != snap(r.first()))
            incus()->run(QObject::tr("Rename snapshot to %1").arg(n), "POST", path(r.first()), QJsonObject{{"name", n}});
    }, nullptr, true});
    RowAction del{QObject::tr("Delete"), "trash", [p, path, snap](const Rows &rows) {
        if (!Ui::confirm(p, QObject::tr("Delete snapshot"), QObject::tr("Delete %1 selected snapshot(s)?").arg(rows.size()), QObject::tr("Delete")))
            return;
        for (const QJsonObject &o : rows)
            incus()->run(QObject::tr("Delete snapshot %1").arg(snap(o)), "DELETE", path(o));
    }};
    del.danger = del.toolbar = del.separatorBefore = true;
    p->addAction(del);
    return p;
}

ResourcePage *backupsTab(InstanceDetail *d)
{
    auto *p = new ResourcePage({});
    p->setEmbedded();
    p->setNoun("backup", "backups");
    p->setEmptyHint(QObject::tr("Backups are tarballs kept on the server that you can download.\n“Export” creates one, downloads it and removes it again."));
    const QString name = d->instanceName();
    const QString base = QStringLiteral("/1.0/instances/%1/backups").arg(enc(name));
    p->setEndpoint(base + "?recursion=1");
    p->setEvents({"instance-backup-"});
    auto bname = [](const QJsonObject &o) { return S(o, "name").section('/', -1); };
    auto path = [base, bname](const QJsonObject &o) { return base + '/' + enc(bname(o)); };
    p->setKey(bname);
    p->setColumns({
        {QObject::tr("Name"), bname},
        {QObject::tr("Created"), [](const QJsonObject &o) { return Util::date(S(o, "created_at")); }, 190},
        {QObject::tr("Expires"), [](const QJsonObject &o) { const QString e = Util::date(S(o, "expires_at")); return e.isEmpty() ? QStringLiteral("never") : e; }, 190},
        {QObject::tr("Snapshots"), [](const QJsonObject &o) { return o.value("instance_only").toBool() ? QStringLiteral("Excluded") : QStringLiteral("Included"); }, 110},
        {QObject::tr("Format"), [](const QJsonObject &o) { return o.value("optimized_storage").toBool() ? QStringLiteral("Optimized") : QStringLiteral("Portable"); }, 110},
    });
    auto ask = [p, name](const QString &action, QJsonObject *body) {
        FormDialog f(p, QObject::tr("Back up %1").arg(name), action);
        f.addText("name", QObject::tr("Name"), "backup-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss"));
        f.addCombo("compression", QObject::tr("Compression"), {"gzip", "zstd", "xz", "bzip2", "none"});
        f.addCheck("only", QObject::tr("Exclude snapshots"), true);
        f.addCheck("optimized", QObject::tr("Storage-optimized format (same driver only)"));
        if (f.exec() != QDialog::Accepted || f.text("name").trimmed().isEmpty())
            return false;
        *body = QJsonObject{{"name", f.text("name").trimmed()}, {"compression_algorithm", f.text("compression")},
                            {"instance_only", f.checked("only")}, {"optimized_storage", f.checked("optimized")}};
        return true;
    };
    p->addHeaderButton(QObject::tr("Export…"), "download", {}, [p, base, name, ask] {
        QJsonObject body;
        if (!ask(QObject::tr("Export"), &body))
            return;
        const QString ext = S(body, "compression_algorithm") == "none" ? ".tar" : S(body, "compression_algorithm") == "gzip" ? ".tar.gz"
                          : ".tar." + S(body, "compression_algorithm").replace("zstd", "zst").replace("bzip2", "bz2");
        const QString file = QFileDialog::getSaveFileName(p, QObject::tr("Export %1").arg(name), name + ext);
        if (file.isEmpty())
            return;
        const QString bpath = base + '/' + enc(S(body, "name"));
        incus()->run({}, "POST", base, body, nullptr, [=](const Result &r) {
            if (!r.ok) {
                incus()->notify(QObject::tr("Export of %1 failed: %2").arg(name, r.error), IncusClient::Error);
                return;
            }
            auto *f = new QFile(file);
            if (!f->open(QIODevice::WriteOnly)) {
                incus()->notify(f->errorString(), IncusClient::Error);
                delete f;
                return;
            }
            HttpRequest *req = incus()->raw("GET", bpath + "/export");
            f->setParent(req);
            req->setSink(f);
            QObject::connect(req, &HttpRequest::finished, incus(), [=](const HttpResponse &resp) {
                if (resp.ok() && resp.status == 200)
                    incus()->notify(QObject::tr("Exported %1 to %2").arg(name, file), IncusClient::Success);
                else
                    incus()->notify(QObject::tr("Export of %1 failed while downloading").arg(name), IncusClient::Error);
                incus()->run({}, "DELETE", bpath);
            });
            req->start();
        });
        incus()->notify(QObject::tr("Exporting %1…").arg(name));
    });
    p->addHeaderButton(QObject::tr("Create backup"), "plus", "primary", [base, name, ask] {
        QJsonObject body;
        if (ask(QObject::tr("Create backup"), &body))
            incus()->run(QObject::tr("Back up %1").arg(name), "POST", base, body);
    });
    p->addAction({QObject::tr("Download"), "download", [p, path, bname, name](const Rows &r) {
        download(p, path(r.first()) + "/export", name + '-' + bname(r.first()) + ".tar.gz", QObject::tr("backup %1").arg(bname(r.first())));
    }, nullptr, true, false, true});
    RowAction del{QObject::tr("Delete"), "trash", [p, path, bname](const Rows &rows) {
        if (!Ui::confirm(p, QObject::tr("Delete backup"), QObject::tr("Delete %1 selected backup(s)?").arg(rows.size()), QObject::tr("Delete")))
            return;
        for (const QJsonObject &o : rows)
            incus()->run(QObject::tr("Delete backup %1").arg(bname(o)), "DELETE", path(o));
    }};
    del.danger = del.toolbar = true;
    p->addAction(del);
    return p;
}

// ================================================================ Files

class FilesTab : public QWidget {
public:
    explicit FilesTab(InstanceDetail *d) : m_d(d)
    {
        auto *v = tabLayout(this);
        auto *bar = new QHBoxLayout;
        bar->setSpacing(8);
        auto *up = Ui::button({}, "up", "flat");
        up->setToolTip(tr("Parent folder"));
        m_path = new QLineEdit("/");
        m_path->setFont(Theme::mono());
        auto *reload = Ui::button({}, "refresh", "flat");
        auto *mkdir = Ui::button(tr("New folder"), "folder");
        auto *upload = Ui::button(tr("Upload"), "upload");
        m_download = Ui::button(tr("Download"), "download");
        m_delete = Ui::button(tr("Delete"), "trash", "danger");
        bar->addWidget(up);
        bar->addWidget(m_path, 1);
        bar->addWidget(reload);
        bar->addWidget(m_download);
        bar->addWidget(m_delete);
        bar->addWidget(mkdir);
        bar->addWidget(upload);
        v->addLayout(bar);

        m_stack = new QStackedWidget;
        m_tree = makeTree({tr("Name"), tr("Size"), tr("Mode"), tr("Owner")});
        m_tree->setColumnWidth(0, 420);
        m_tree->setColumnWidth(1, 110);
        m_tree->setColumnWidth(2, 90);
        m_tree->setSortingEnabled(true);
        m_tree->sortByColumn(0, Qt::AscendingOrder);
        m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
        m_stack->addWidget(m_tree);
        m_message = Ui::label({}, "muted");
        m_message->setAlignment(Qt::AlignCenter);
        m_message->setWordWrap(true);
        m_stack->addWidget(m_message);
        v->addWidget(m_stack, 1);

        connect(up, &QPushButton::clicked, this, [this] {
            QString p = m_cwd;
            if (p.size() > 1) {
                p = p.left(p.lastIndexOf('/'));
                go(p.isEmpty() ? "/" : p);
            }
        });
        connect(m_path, &QLineEdit::returnPressed, this, [this] { go(m_path->text()); });
        connect(reload, &QPushButton::clicked, this, [this] { go(m_cwd); });
        connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *it) {
            const QString full = child(it->data(0, Qt::UserRole).toString());
            const QString type = it->data(0, Qt::UserRole + 1).toString();
            if (type == "directory")
                go(full);
            else if (type == "file")
                openFile(full, it->data(1, Qt::UserRole).toLongLong());
        });
        connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] { updateButtons(); });
        connect(mkdir, &QPushButton::clicked, this, [this] {
            const QString name = Ui::prompt(this, tr("New folder"), tr("Folder name"), {}, tr("Create"));
            if (name.isEmpty())
                return;
            HttpRequest *req = request("POST", child(name));
            req->setHeader("X-Incus-type", "directory");
            finishWrite(req, tr("Create folder %1").arg(name));
        });
        connect(upload, &QPushButton::clicked, this, [this] {
            const QStringList files = QFileDialog::getOpenFileNames(this, tr("Upload to %1").arg(m_cwd));
            for (const QString &file : files) {
                auto *f = new QFile(file);
                if (!f->open(QIODevice::ReadOnly)) {
                    incus()->notify(f->errorString(), IncusClient::Error);
                    delete f;
                    continue;
                }
                HttpRequest *req = request("POST", child(QFileInfo(file).fileName()));
                f->setParent(req);
                req->setHeader("X-Incus-type", "file");
                req->setHeader("X-Incus-write", "overwrite");
                req->setHeader("Content-Type", "application/octet-stream");
                req->setHeader("X-Incus-mode", QByteArray::number(int(QFileInfo(file).permissions() & 0x7777) == 0 ? 644
                                   : (QFileInfo(file).isExecutable() ? 755 : 644)).rightJustified(4, '0'));
                req->setUpload(f, f->size());
                finishWrite(req, tr("Upload %1").arg(QFileInfo(file).fileName()));
            }
        });
        connect(m_download, &QPushButton::clicked, this, [this] {
            for (QTreeWidgetItem *it : m_tree->selectedItems())
                if (it->data(0, Qt::UserRole + 1).toString() == "file")
                    download(this, filesUrl(child(it->data(0, Qt::UserRole).toString())), it->data(0, Qt::UserRole).toString(),
                             it->data(0, Qt::UserRole).toString());
        });
        connect(m_delete, &QPushButton::clicked, this, [this] {
            const auto items = m_tree->selectedItems();
            if (items.isEmpty() || !Ui::confirm(this, tr("Delete files"),
                    tr("Delete %1 selected item(s) from <b>%2</b>? Folders are removed with their contents.").arg(items.size()).arg(m_cwd.toHtmlEscaped()),
                    tr("Delete")))
                return;
            for (QTreeWidgetItem *it : items) {
                HttpRequest *req = request("DELETE", child(it->data(0, Qt::UserRole).toString()));
                if (it->data(0, Qt::UserRole + 1).toString() == "directory")
                    req->setHeader("X-Incus-force", "true");
                finishWrite(req, tr("Delete %1").arg(it->data(0, Qt::UserRole).toString()));
            }
        });
        connect(d, &InstanceDetail::instanceChanged, this, [this] {
            const bool up = m_d->isRunning() || !m_d->isVm();
            if (up != m_wasAvailable && isVisible())
                go(m_cwd);
        });
        updateButtons();
    }

protected:
    void showEvent(QShowEvent *) override
    {
        if (!m_loaded)
            go(m_cwd);
    }

private:
    QString child(const QString &name) const { return (m_cwd.endsWith('/') ? m_cwd : m_cwd + '/') + name; }
    QString filesUrl(const QString &path) const
    {
        return QStringLiteral("/1.0/instances/%1/files?path=%2").arg(enc(m_d->instanceName()), enc(path));
    }
    HttpRequest *request(const QByteArray &method, const QString &path) { return incus()->raw(method, filesUrl(path)); }

    void updateButtons()
    {
        bool anyFile = false;
        for (QTreeWidgetItem *it : m_tree->selectedItems())
            anyFile |= it->data(0, Qt::UserRole + 1).toString() == "file";
        m_download->setEnabled(anyFile);
        m_delete->setEnabled(!m_tree->selectedItems().isEmpty());
    }

    static QString errorOf(const HttpResponse &r)
    {
        if (!r.ok())
            return r.error;
        if (r.status / 100 == 2)
            return {};
        const QString e = QJsonDocument::fromJson(r.body).object().value("error").toString();
        return e.isEmpty() ? QStringLiteral("HTTP %1").arg(r.status) : e;
    }

    void finishWrite(HttpRequest *req, const QString &what)
    {
        connect(req, &HttpRequest::finished, this, [this, what](const HttpResponse &r) {
            const QString err = errorOf(r);
            if (err.isEmpty())
                incus()->notify(what, IncusClient::Success);
            else
                incus()->notify(tr("%1 failed: %2").arg(what, err), IncusClient::Error);
            go(m_cwd);
        });
        req->start();
    }

    void showMessage(const QString &text)
    {
        m_message->setText(text);
        m_stack->setCurrentIndex(1);
    }

    void go(QString path)
    {
        m_loaded = true;
        path = path.trimmed();
        if (!path.startsWith('/'))
            path.prepend('/');
        while (path.size() > 1 && path.endsWith('/'))
            path.chop(1);
        m_wasAvailable = m_d->isRunning() || !m_d->isVm();
        if (m_d->isVm() && !m_d->isRunning()) {
            showMessage(tr("Files of a virtual machine are only reachable while it is running\n(they are served by the guest agent)."));
            return;
        }
        const int gen = ++m_generation;
        HttpRequest *req = request("GET", path);
        connect(req, &HttpRequest::finished, this, [this, path, gen](const HttpResponse &r) {
            if (gen != m_generation)
                return;
            const QString err = errorOf(r);
            if (!err.isEmpty()) {
                showMessage(tr("Could not open %1\n%2").arg(path, err));
                return;
            }
            if (r.headers.value("x-incus-type") != "directory") {
                openFile(path, r.body.size());
                return;
            }
            m_cwd = path;
            m_path->setText(path);
            m_tree->clear();
            m_stack->setCurrentIndex(0);
            const QJsonArray names = QJsonDocument::fromJson(r.body).object().value("metadata").toArray();
            if (names.isEmpty())
                showMessage(tr("This folder is empty."));
            for (const QJsonValue &n : names) {
                auto *it = new QTreeWidgetItem(m_tree, {n.toString()});
                it->setData(0, Qt::UserRole, n.toString());
                it->setIcon(0, Theme::icon("file", Theme::c().faint, 16));
                stat(it, gen);
            }
            updateButtons();
        });
        req->start();
    }

    // The directory listing only has names; HEAD each entry for its type and mode.
    void stat(QTreeWidgetItem *it, int gen)
    {
        const QString name = it->data(0, Qt::UserRole).toString();
        HttpRequest *req = request("HEAD", child(name));
        connect(req, &HttpRequest::finished, this, [this, name, gen](const HttpResponse &r) {
            if (gen != m_generation)
                return;
            QTreeWidgetItem *it = nullptr;
            for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
                if (m_tree->topLevelItem(i)->data(0, Qt::UserRole).toString() == name)
                    it = m_tree->topLevelItem(i);
            if (!it)
                return;
            const QString type = QString::fromLatin1(r.headers.value("x-incus-type"));
            it->setData(0, Qt::UserRole + 1, type);
            const bool dir = type == "directory";
            it->setIcon(0, Theme::icon(dir ? "folder" : type == "symlink" ? "link" : "file", dir ? Theme::c().amber : Theme::c().muted, 16));
            // Sort folders first.
            it->setText(0, name);
            const qint64 size = r.headers.value("content-length").toLongLong();
            it->setData(1, Qt::UserRole, size);
            it->setText(1, dir ? QString() : type == "file" ? Util::bytes(size) : type);
            it->setText(2, QString::fromLatin1(r.headers.value("x-incus-mode")));
            it->setText(3, QString::fromLatin1(r.headers.value("x-incus-uid") + ':' + r.headers.value("x-incus-gid")));
            updateButtons();
        });
        req->start();
    }

    void openFile(const QString &path, qint64 size)
    {
        if (size > 2 * 1024 * 1024) {
            download(this, filesUrl(path), path.section('/', -1), path.section('/', -1));
            return;
        }
        HttpRequest *req = request("GET", path);
        connect(req, &HttpRequest::finished, this, [this, path](const HttpResponse &r) {
            const QString err = errorOf(r);
            if (!err.isEmpty()) {
                incus()->notify(tr("Could not read %1: %2").arg(path, err), IncusClient::Error);
                return;
            }
            if (r.body.contains('\0')) {
                download(this, filesUrl(path), path.section('/', -1), path.section('/', -1));
                return;
            }
            editFile(path, r);
        });
        req->start();
    }

    void editFile(const QString &path, const HttpResponse &r)
    {
        auto *d = new QDialog(this);
        d->setAttribute(Qt::WA_DeleteOnClose);
        d->setWindowTitle(path);
        d->resize(860, 620);
        auto *v = new QVBoxLayout(d);
        v->setContentsMargins(18, 16, 18, 16);
        auto *t = Ui::label(path, "sectionTitle");
        t->setFont(Theme::mono());
        v->addWidget(t);
        auto *edit = new QPlainTextEdit(QString::fromUtf8(r.body));
        edit->setFont(Theme::mono());
        edit->setLineWrapMode(QPlainTextEdit::NoWrap);
        v->addWidget(edit, 1);
        auto *row = new QHBoxLayout;
        row->addStretch();
        auto *close = Ui::button(tr("Close"));
        auto *save = Ui::button(tr("Save"), {}, "primary");
        save->setEnabled(false);
        row->addWidget(close);
        row->addWidget(save);
        v->addLayout(row);
        connect(edit, &QPlainTextEdit::textChanged, save, [save] { save->setEnabled(true); });
        connect(close, &QPushButton::clicked, d, &QDialog::close);
        const QByteArray mode = r.headers.value("x-incus-mode"), uid = r.headers.value("x-incus-uid"), gid = r.headers.value("x-incus-gid");
        connect(save, &QPushButton::clicked, d, [=, this] {
            HttpRequest *req = request("POST", path);
            req->setHeader("X-Incus-type", "file");
            req->setHeader("X-Incus-write", "overwrite");
            req->setHeader("Content-Type", "application/octet-stream");
            if (!mode.isEmpty())
                req->setHeader("X-Incus-mode", mode);
            if (!uid.isEmpty())
                req->setHeader("X-Incus-uid", uid);
            if (!gid.isEmpty())
                req->setHeader("X-Incus-gid", gid);
            req->setBody(edit->toPlainText().toUtf8());
            connect(req, &HttpRequest::finished, d, [=](const HttpResponse &resp) {
                const QString err = errorOf(resp);
                if (err.isEmpty()) {
                    incus()->notify(tr("Saved %1").arg(path), IncusClient::Success);
                    save->setEnabled(false);
                } else {
                    incus()->notify(tr("Could not save %1: %2").arg(path, err), IncusClient::Error);
                }
            });
            req->start();
        });
        d->show();
    }

    InstanceDetail *m_d;
    QLineEdit *m_path;
    QTreeWidget *m_tree;
    QStackedWidget *m_stack;
    QLabel *m_message;
    QPushButton *m_download, *m_delete;
    QString m_cwd = QStringLiteral("/");
    int m_generation = 0;
    bool m_loaded = false, m_wasAvailable = false;
};

// ================================================================ Terminal / console sessions

// A TerminalWidget wired to an exec or console operation over websockets.
class TermSession : public QWidget {
public:
    enum Mode { Exec, Console };
    TermSession(InstanceDetail *d, Mode mode) : m_d(d), m_mode(mode)
    {
        auto *v = new QVBoxLayout(this);
        v->setContentsMargins(0, 0, 0, 0);
        m_term = new TerminalWidget;
        v->addWidget(m_term);
        setFocusProxy(m_term);
        connect(m_term, &TerminalWidget::input, this, [this](const QByteArray &data) {
            if (m_data && m_data->isOpen())
                m_data->sendBinary(data);
            else if (!m_starting && (data == "\r" || data == "\n"))
                start();
        });
        connect(m_term, &TerminalWidget::sizeChanged, this, [this] { sendSize(); });
    }
    ~TermSession() override { stop(); }

    void setCommand(const QStringList &command) { m_command = command; }
    bool active() const { return m_data && m_data->isOpen(); }

    void start()
    {
        stop();
        if (!m_d->isRunning()) {
            m_term->setOverlay(tr("The instance is not running"));
            return;
        }
        m_starting = true;
        m_term->reset();
        m_term->setOverlay(tr("Connecting…"));
        const int gen = ++m_generation;
        QJsonObject body;
        QString path = m_d->path();
        if (m_mode == Exec) {
            QJsonArray cmd;
            for (const QString &c : std::as_const(m_command))
                cmd.append(c);
            body = QJsonObject{{"command", cmd}, {"wait-for-websocket", true}, {"interactive", true},
                               {"environment", QJsonObject{{"TERM", "xterm-256color"}}},
                               {"width", m_term->columns()}, {"height", m_term->rows()}};
            path += "/exec";
        } else {
            body = QJsonObject{{"type", "console"}, {"width", m_term->columns()}, {"height", m_term->rows()}};
            path += "/console";
        }
        incus()->send("POST", path, body, this, [this, gen](const Result &r) {
            if (gen != m_generation)
                return;
            if (!r.ok) {
                m_starting = false;
                m_term->setOverlay(tr("Could not connect: %1\nPress Enter to retry").arg(r.error));
                return;
            }
            const QString id = S(r.operation, "id");
            const QJsonObject fds = r.operation.value("metadata").toObject().value("fds").toObject();
            const QString base = QStringLiteral("/1.0/operations/%1/websocket?secret=").arg(id);
            m_control = incus()->socket(base + S(fds, "control"), this);
            m_data = incus()->socket(base + S(fds, "0"), this);
            connect(m_data, &WebSocket::opened, this, [this] {
                m_starting = false;
                m_term->setOverlay({});
                sendSize();
                if (m_mode == Console)
                    m_data->sendBinary("\r"); // nudge a login prompt out of an idle console
            });
            connect(m_data, &WebSocket::binaryMessage, m_term, &TerminalWidget::feed);
            connect(m_data, &WebSocket::textMessage, m_term, [this](const QString &t) { m_term->feed(t.toUtf8()); });
            connect(m_data, &WebSocket::failed, this, [this](const QString &e) { m_error = e; });
            QPointer<WebSocket> data = m_data;
            connect(m_data, &WebSocket::closed, this, [this, data] {
                if (data != m_data)
                    return;
                m_starting = false;
                m_term->setOverlay(m_error.isEmpty() ? tr("Session ended · press Enter to reconnect")
                                                     : tr("Disconnected: %1\nPress Enter to reconnect").arg(m_error));
                m_error.clear();
                if (m_control)
                    m_control->close();
            });
            m_control->open();
            m_data->open();
        });
    }

    void stop()
    {
        ++m_generation;
        m_starting = false;
        for (QPointer<WebSocket> *ws : {&m_data, &m_control}) {
            if (*ws) {
                (*ws)->disconnect(this);
                (*ws)->disconnect(m_term);
                (*ws)->close();
                (*ws)->deleteLater();
                *ws = nullptr;
            }
        }
    }

    TerminalWidget *terminal() const { return m_term; }

private:
    void sendSize()
    {
        if (!m_control || !m_control->isOpen())
            return;
        const QJsonObject msg{{"command", "window-resize"},
                              {"args", QJsonObject{{"width", QString::number(m_term->columns())},
                                                   {"height", QString::number(m_term->rows())}}}};
        m_control->sendText(QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact)));
    }

    InstanceDetail *m_d;
    Mode m_mode;
    TerminalWidget *m_term;
    QStringList m_command{"su", "-l"};
    QPointer<WebSocket> m_data, m_control;
    QString m_error;
    int m_generation = 0;
    bool m_starting = false;
};

class TerminalTab : public QWidget {
public:
    explicit TerminalTab(InstanceDetail *d) : m_d(d)
    {
        auto *v = tabLayout(this);
        auto *bar = new QHBoxLayout;
        bar->addWidget(Ui::label(tr("Command"), "muted"));
        m_command = new QComboBox;
        m_command->setEditable(true);
        m_command->addItems({"su -l", "bash", "sh", "/bin/ash"});
        m_command->setMinimumWidth(220);
        bar->addWidget(m_command);
        auto *reconnect = Ui::button(tr("Reconnect"), "restart");
        bar->addWidget(reconnect);
        bar->addStretch();
        bar->addWidget(Ui::label(tr("Copy Ctrl+Shift+C · Paste Ctrl+Shift+V"), "muted"));
        v->addLayout(bar);
        m_session = new TermSession(d, TermSession::Exec);
        v->addWidget(m_session, 1);
        auto run = [this] {
            m_session->setCommand(m_command->currentText().split(' ', Qt::SkipEmptyParts));
            m_session->start();
            m_session->setFocus();
        };
        connect(reconnect, &QPushButton::clicked, this, run);
        connect(m_command, &QComboBox::activated, this, run);
        connect(d, &InstanceDetail::instanceChanged, this, [this] {
            // Connect as soon as the instance comes up while this tab is open.
            const bool running = m_d->isRunning();
            if (running != m_wasRunning && isVisible() && !m_session->active())
                m_session->start();
            m_wasRunning = running;
        });
    }

protected:
    void showEvent(QShowEvent *) override
    {
        if (!m_started || (!m_session->active() && m_d->isRunning() && !m_wasRunning)) {
            m_started = true;
            m_wasRunning = m_d->isRunning();
            // Start once the terminal has its real size.
            QTimer::singleShot(0, m_session, [this] { m_session->start(); m_session->setFocus(); });
        }
    }

private:
    InstanceDetail *m_d;
    QComboBox *m_command;
    TermSession *m_session;
    bool m_started = false, m_wasRunning = false;
};

class ConsoleTab : public QWidget {
public:
    explicit ConsoleTab(InstanceDetail *d) : m_d(d)
    {
        auto *v = tabLayout(this);
        auto *bar = new QHBoxLayout;
        bar->setSpacing(8);
        m_mode = new QComboBox;
        m_mode->addItems({tr("Graphical console"), tr("Text console")});
        bar->addWidget(m_mode);
        auto *reconnect = Ui::button(tr("Reconnect"), "restart");
        bar->addWidget(reconnect);
        m_cad = Ui::button(tr("Send Ctrl+Alt+Del"), "power");
        bar->addWidget(m_cad);
        m_status = Ui::label({}, "muted");
        bar->addWidget(m_status);
        bar->addStretch();
        m_hint = Ui::label({}, "muted");
        bar->addWidget(m_hint);
        v->addLayout(bar);

        m_stack = new QStackedWidget;
        m_spice = new SpiceWidget;
        m_text = new TermSession(d, TermSession::Console);
        m_stack->addWidget(m_spice);
        m_stack->addWidget(m_text);
        m_idle = Ui::label({}, "muted");
        m_idle->setAlignment(Qt::AlignCenter);
        m_stack->addWidget(m_idle);
        v->addWidget(m_stack, 1);

        connect(m_mode, &QComboBox::currentIndexChanged, this, [this] { restart(); });
        connect(reconnect, &QPushButton::clicked, this, [this] { restart(); });
        connect(m_cad, &QPushButton::clicked, m_spice, &SpiceWidget::sendCtrlAltDel);
        connect(m_spice, &SpiceWidget::statusChanged, m_status, &QLabel::setText);
        connect(d, &InstanceDetail::instanceChanged, this, [this] {
            const bool vm = m_d->isVm();
            m_mode->setVisible(vm);
            const bool running = m_d->isRunning();
            if (running != m_wasRunning || !m_configured) {
                m_wasRunning = running;
                m_configured = true;
                if (isVisible())
                    restart();
                else
                    m_pending = true;
            }
        });
    }

protected:
    void showEvent(QShowEvent *) override
    {
        if (m_pending || !m_startedOnce) {
            m_pending = false;
            QTimer::singleShot(0, this, [this] { restart(); });
        }
    }
    void hideEvent(QHideEvent *) override {}

private:
    void restart()
    {
        m_startedOnce = true;
        m_spice->stop();
        m_text->stop();
        m_status->clear();
        const bool graphical = m_d->isVm() && m_mode->currentIndex() == 0;
        m_cad->setVisible(graphical);
        if (!m_d->isRunning()) {
            m_idle->setText(tr("Start the instance to use its console."));
            m_stack->setCurrentWidget(m_idle);
            m_hint->clear();
            return;
        }
        if (graphical) {
            m_stack->setCurrentWidget(m_spice);
            m_hint->setText(tr("Click the screen to type into the guest"));
            m_spice->start(m_d->instanceName());
            m_spice->setFocus();
        } else {
            m_stack->setCurrentWidget(m_text);
            m_hint->setText(tr("Serial console · press Enter for a login prompt"));
            m_text->start();
            m_text->setFocus();
        }
    }

    InstanceDetail *m_d;
    QComboBox *m_mode;
    QPushButton *m_cad;
    QLabel *m_status, *m_hint, *m_idle;
    QStackedWidget *m_stack;
    SpiceWidget *m_spice;
    TermSession *m_text;
    bool m_wasRunning = false, m_configured = false, m_pending = false, m_startedOnce = false;
};

// ================================================================ Logs

class LogsTab : public QWidget {
public:
    explicit LogsTab(InstanceDetail *d) : m_d(d)
    {
        auto *v = tabLayout(this);
        auto *bar = new QHBoxLayout;
        bar->setSpacing(8);
        m_file = new QComboBox;
        m_file->setMinimumWidth(260);
        bar->addWidget(m_file);
        auto *reload = Ui::button(tr("Reload"), "refresh");
        bar->addWidget(reload);
        auto *save = Ui::button(tr("Save as…"), "download");
        bar->addWidget(save);
        bar->addStretch();
        v->addLayout(bar);
        m_view = new QPlainTextEdit;
        m_view->setReadOnly(true);
        m_view->setFont(Theme::mono(-1));
        m_view->setLineWrapMode(QPlainTextEdit::NoWrap);
        v->addWidget(m_view, 1);
        connect(m_file, &QComboBox::currentIndexChanged, this, [this] { show(); });
        connect(reload, &QPushButton::clicked, this, [this] { list(); });
        connect(save, &QPushButton::clicked, this, [this] {
            const QString file = QFileDialog::getSaveFileName(this, tr("Save log"), m_d->instanceName() + '-' + m_file->currentText().replace(' ', '-'));
            QFile f(file);
            if (!file.isEmpty() && f.open(QIODevice::WriteOnly))
                f.write(m_view->toPlainText().toUtf8());
        });
    }

protected:
    void showEvent(QShowEvent *) override { list(); }

private:
    void list()
    {
        incus()->get(m_d->path() + "/logs", this, [this](const Result &r) {
            const QString current = m_file->currentText();
            QSignalBlocker b(m_file);
            m_file->clear();
            m_file->addItem(tr("Console output"), QStringLiteral("console"));
            for (const QJsonValue &u : r.arr())
                m_file->addItem(Util::lastSegment(u.toString()), u.toString().section('?', 0, 0));
            const int idx = m_file->findText(current);
            m_file->setCurrentIndex(idx >= 0 ? idx : (m_file->count() > 1 ? 1 : 0));
            b.unblock();
            show();
        });
    }

    void show()
    {
        const QString target = m_file->currentData().toString();
        if (target.isEmpty())
            return;
        HttpRequest *req = incus()->raw("GET", target == "console" ? m_d->path() + "/console" : target);
        connect(req, &HttpRequest::finished, this, [this, target](const HttpResponse &r) {
            if (m_file->currentData().toString() != target)
                return;
            if (r.ok() && r.status == 200) {
                m_view->setPlainText(QString::fromUtf8(r.body));
            } else {
                const QString e = r.ok() ? QJsonDocument::fromJson(r.body).object().value("error").toString() : r.error;
                m_view->setPlainText(tr("Not available: %1").arg(e));
            }
            m_view->moveCursor(QTextCursor::End);
        });
        req->start();
    }

    InstanceDetail *m_d;
    QComboBox *m_file;
    QPlainTextEdit *m_view;
};

} // namespace

// ================================================================ InstanceDetail

InstanceDetail::InstanceDetail(const QString &name, QWidget *parent) : QWidget(parent), m_name(name)
{
    setObjectName("page");
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    auto *head = new QHBoxLayout;
    head->setContentsMargins(20, 16, 28, 10);
    head->setSpacing(10);
    auto *back = Ui::button({}, "back", "flat");
    back->setToolTip(tr("Back to instances (Alt+Left)"));
    back->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
    connect(back, &QPushButton::clicked, this, &InstanceDetail::closeRequested);
    head->addWidget(back);
    auto *titles = new QVBoxLayout;
    titles->setSpacing(1);
    auto *titleRow = new QHBoxLayout;
    titleRow->setSpacing(10);
    m_title = Ui::label(name, "pageTitle");
    m_status = new QLabel;
    titleRow->addWidget(m_title);
    titleRow->addWidget(m_status);
    titleRow->addStretch();
    titles->addLayout(titleRow);
    m_subtitle = Ui::label({}, "pageSubtitle");
    titles->addWidget(m_subtitle);
    head->addLayout(titles, 1);
    m_actions = new QHBoxLayout;
    m_actions->setSpacing(8);
    head->addLayout(m_actions);
    v->addLayout(head);

    // The tab strip and its rule run the full width of the page; the tab contents keep the page margins.
    m_tabs = new QTabWidget;
    m_tabs->setObjectName("pageTabs");
    auto addTab = [this](QWidget *content, const QString &title) {
        auto *pad = new QWidget;
        auto *l = new QVBoxLayout(pad);
        l->setContentsMargins(28, 14, 28, 22);
        l->addWidget(content);
        m_tabs->addTab(pad, title);
    };
    addTab(new OverviewTab(this), tr("Overview"));
    m_config = new ConfigEditor(ConfigEditor::Instance, path(), this);
    connect(this, &InstanceDetail::instanceChanged, m_config, [this] { m_config->setObject(m_inst); });
    connect(m_config, &ConfigEditor::saved, this, &InstanceDetail::reload);
    addTab(m_config, tr("Configuration"));
    addTab(snapshotsTab(this), tr("Snapshots"));
    addTab(backupsTab(this), tr("Backups"));
    addTab(new FilesTab(this), tr("Files"));
    addTab(new TerminalTab(this), tr("Terminal"));
    addTab(new ConsoleTab(this), tr("Console"));
    addTab(new LogsTab(this), tr("Logs"));
    v->addWidget(m_tabs, 1);

    m_poll = new QTimer(this);
    m_poll->setInterval(2000);
    connect(m_poll, &QTimer::timeout, this, &InstanceDetail::pollState);
    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(200);
    connect(m_debounce, &QTimer::timeout, this, &InstanceDetail::reload);

    connect(incus(), &IncusClient::lifecycle, this, [this](const QString &action, const QString &source) {
        if (!action.startsWith("instance-"))
            return;
        const QString mine = "/1.0/instances/" + m_name;
        const QString src = source.section('?', 0, 0);
        if (src != mine && !src.startsWith(mine + '/'))
            return;
        if (action == "instance-deleted" && src == mine) {
            Q_EMIT closeRequested();
            return;
        }
        if (action == "instance-renamed") {
            Q_EMIT closeRequested();
            return;
        }
        m_debounce->start();
    });
    reload();
}

QString InstanceDetail::path() const { return "/1.0/instances/" + enc(m_name); }

void InstanceDetail::openTab(const QString &tab)
{
    static const QStringList order = {"overview", "configuration", "snapshots", "backups", "files",
                                      "terminal", "console", "logs"};
    if (tab == "devices") {
        m_tabs->setCurrentIndex(1);
        m_config->openSection("dev:disk");
        return;
    }
    const int idx = order.indexOf(tab.section(':', 0, 0));
    if (tab.startsWith("configuration:"))
        m_config->openSection(tab.section(':', 1));
    if (idx >= 0)
        m_tabs->setCurrentIndex(idx);
}

void InstanceDetail::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    if (m_loaded)
        reload();
}

void InstanceDetail::reload()
{
    incus()->get(path() + "?recursion=1", this, [this](const Result &r) {
        if (!r.ok) {
            if (r.code == 404)
                Q_EMIT closeRequested();
            else
                m_subtitle->setText(tr("Could not load: %1").arg(r.error));
            return;
        }
        m_loaded = true;
        m_inst = r.obj();
        rebuildHeader();
        Q_EMIT instanceChanged();
        if (isRunning()) {
            if (!m_poll->isActive())
                m_poll->start();
            Q_EMIT stateSampled(m_inst.value("state").toObject());
        } else {
            m_poll->stop();
        }
    });
}

void InstanceDetail::pollState()
{
    if (!isVisible() || m_tabs->currentIndex() != 0)
        return;
    incus()->get(path() + "/state", this, [this](const Result &r) {
        if (!r.ok)
            return;
        m_inst.insert("state", r.obj());
        Q_EMIT stateSampled(r.obj());
    });
}

void InstanceDetail::update(const QString &title, std::function<void(QJsonObject &)> mutate, std::function<void(bool)> done)
{
    incus()->get(path(), this, [=, this](const Result &g) {
        if (!g.ok) {
            incus()->notify(tr("%1 failed: %2").arg(title, g.error), IncusClient::Error);
            if (done)
                done(false);
            return;
        }
        QJsonObject o = Ui::editable(g.obj());
        mutate(o);
        incus()->run(title, "PUT", path(), o, this, [this, done](const Result &r) {
            if (r.ok)
                reload();
            if (done)
                done(r.ok);
        });
    });
}

void InstanceDetail::rebuildHeader()
{
    const QString status = S(m_inst, "status");
    const QColor col = Theme::statusColor(status);
    m_status->setText(QStringLiteral("<span style='color:%1'>●</span> %2").arg(col.name(), status));
    m_status->setStyleSheet(QStringLiteral("background:%1; border-radius: 10px; padding: 2px 10px 2px 8px; font-weight: 600; color:%2;")
                                .arg(Theme::rgba(col, 0.15), Theme::c().dark ? col.lighter(125).name() : col.darker(125).name()));
    const QJsonObject cfg = m_inst.value("expanded_config").toObject();
    QStringList bits{isVm() ? tr("Virtual machine") : tr("Container")};
    const QString image = cfg.value("image.description").toString();
    if (!image.isEmpty())
        bits << image;
    const QString ip = Pages::instanceAddresses(m_inst, "inet");
    if (!ip.isEmpty())
        bits << ip;
    m_subtitle->setText(bits.join("  ·  "));

    while (QLayoutItem *item = m_actions->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    const QString name = m_name;
    auto add = [this](const QString &text, const QString &icon, const QString &kind, std::function<void()> fn) {
        auto *b = Ui::button(text, icon, kind);
        connect(b, &QPushButton::clicked, this, fn);
        m_actions->addWidget(b);
        return b;
    };
    if (status == "Stopped") {
        add(tr("Start"), "play", "primary", [name] { Pages::instanceAction(name, "start"); });
    } else if (status == "Frozen") {
        add(tr("Resume"), "play", "primary", [name] { Pages::instanceAction(name, "unfreeze"); });
        add(tr("Stop"), "stop", {}, [name] { Pages::instanceAction(name, "stop"); });
    } else {
        add(tr("Restart"), "restart", {}, [name] { Pages::instanceAction(name, "restart"); });
        add(tr("Pause"), "pause", {}, [name] { Pages::instanceAction(name, "freeze"); });
        add(tr("Stop"), "stop", {}, [name] { Pages::instanceAction(name, "stop"); });
    }
    auto *more = Ui::button(tr("More"), "chevron");
    more->setLayoutDirection(Qt::RightToLeft);
    auto *menu = new QMenu(more);
    if (status != "Stopped")
        menu->addAction(Theme::icon("power"), tr("Force stop"), this, [name] { Pages::instanceAction(name, "stop", true); });
    menu->addAction(Theme::icon("code"), tr("Edit YAML"), this, [this] { Ui::editResource(this, "instance " + m_name, path()); });
    QAction *rename = menu->addAction(Theme::icon("rename"), tr("Rename"), this, [this, name] {
        const QString n = Ui::prompt(this, tr("Rename instance"), tr("New name"), name, tr("Rename"));
        if (!n.isEmpty() && n != name)
            incus()->run(tr("Rename %1 to %2").arg(name, n), "POST", path(), QJsonObject{{"name", n}});
    });
    rename->setEnabled(status == "Stopped");
    menu->addAction(Theme::icon("images"), tr("Publish as image"), this, [this, name] {
        const QString alias = Ui::prompt(this, tr("Publish %1 as image").arg(name), tr("Image alias"), name + "-image", tr("Publish"));
        if (alias.isEmpty())
            return;
        incus()->run(tr("Publish %1 as image").arg(name), "POST", "/1.0/images",
                     QJsonObject{{"source", QJsonObject{{"type", "instance"}, {"name", name}}},
                                 {"aliases", QJsonArray{QJsonObject{{"name", alias}}}}});
    })->setEnabled(status == "Stopped");
    menu->addSeparator();
    menu->addAction(Theme::icon("trash", Theme::c().red), tr("Delete"), this, [this, name, status] {
        QString text = tr("This permanently deletes <b>%1</b> including all snapshots.").arg(name);
        if (status != "Stopped")
            text += tr("<br><br>The instance is running and will be force-stopped first.");
        if (Ui::confirm(this, tr("Delete instance"), text, tr("Delete")))
            Pages::deleteInstance(name, status != "Stopped");
    });
    more->setMenu(menu);
    m_actions->addWidget(more);
}
