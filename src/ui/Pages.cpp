#include "Pages.h"

#include "ConfigEditor.h"
#include "Theme.h"
#include "Widgets.h"
#include "core/IncusClient.h"
#include "core/Util.h"
#include "core/Yaml.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

using Util::enc;

namespace Pages {

QString S(const QJsonObject &o, const char *key) { return o.value(QLatin1String(key)).toString(); }

static QString conf(const QJsonObject &o, const char *key)
{
    return o.value("config").toObject().value(QLatin1String(key)).toString();
}

static QString count(const QJsonObject &o, const char *key)
{
    const int n = o.value(QLatin1String(key)).toArray().size();
    return n ? QString::number(n) : QStringLiteral("–");
}

static QVariant countKey(const QJsonObject &o, const char *key)
{
    return o.value(QLatin1String(key)).toArray().size();
}

QString describe(const Rows &rows)
{
    QStringList names;
    for (int i = 0; i < rows.size() && i < 3; ++i)
        names << QStringLiteral("<b>%1</b>").arg(S(rows[i], "name").toHtmlEscaped());
    QString s = names.join(", ");
    if (rows.size() > 3)
        s += QObject::tr(" and %1 more").arg(rows.size() - 3);
    return s;
}

bool confirmDelete(QWidget *parent, const QString &noun, const Rows &rows)
{
    return Ui::confirm(parent, QObject::tr("Delete %1").arg(noun),
                       QObject::tr("This permanently deletes %1. This cannot be undone.").arg(describe(rows)),
                       QObject::tr("Delete"));
}

QDialog *listDialog(QWidget *parent, const QString &title, ResourcePage *page)
{
    auto *d = new QDialog(parent);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(title);
    d->resize(900, 540);
    auto *v = new QVBoxLayout(d);
    v->setContentsMargins(0, 0, 0, 0);
    page->setTitle(title);
    v->addWidget(page);
    d->show();
    return d;
}

static Column nameColumn(int width = 0)
{
    return {QObject::tr("Name"), [](const QJsonObject &o) { return S(o, "name"); }, width};
}

static Column descriptionColumn(int width = 0)
{
    return {QObject::tr("Description"), [](const QJsonObject &o) { return S(o, "description"); }, width};
}

static Column usedByColumn()
{
    return {QObject::tr("Used by"), [](const QJsonObject &o) { return count(o, "used_by"); }, 90, false,
            [](const QJsonObject &o) { return countKey(o, "used_by"); }};
}

static Column ageColumn(const QString &title, const char *key, int width = 110)
{
    return {title, [key](const QJsonObject &o) { return Util::age(S(o, key)); }, width, false,
            [key](const QJsonObject &o) { return QVariant(S(o, key)); }};
}

static RowAction editAction(const QString &noun, std::function<QString(const QJsonObject &)> path, ResourcePage *page)
{
    return {QObject::tr("Edit YAML"), "code", [=](const Rows &r) {
        Ui::editResource(page, QStringLiteral("%1 %2").arg(noun, S(r.first(), "name")), path(r.first()));
    }, nullptr, true};
}

static RowAction deleteAction(const QString &noun, std::function<QString(const QJsonObject &)> path, ResourcePage *page)
{
    RowAction a{QObject::tr("Delete"), "trash", [=](const Rows &rows) {
        if (!confirmDelete(page, noun, rows))
            return;
        for (const QJsonObject &o : rows)
            incus()->run(QObject::tr("Delete %1 %2").arg(noun, S(o, "name")), "DELETE", path(o));
    }};
    a.danger = true;
    a.toolbar = true;
    a.separatorBefore = true;
    return a;
}

static RowAction renameAction(const QString &noun, std::function<QString(const QJsonObject &)> path, ResourcePage *page)
{
    return {QObject::tr("Rename"), "rename", [=](const Rows &r) {
        const QString old = S(r.first(), "name");
        const QString name = Ui::prompt(page, QObject::tr("Rename %1").arg(noun), QObject::tr("New name"), old,
                                        QObject::tr("Rename"));
        if (!name.isEmpty() && name != old)
            incus()->run(QObject::tr("Rename %1 to %2").arg(old, name), "POST", path(r.first()),
                         QJsonObject{{"name", name}});
    }, nullptr, true};
}

// ---------------------------------------------------------------- Instances

QString instanceAddresses(const QJsonObject &instance, const QString &family)
{
    QStringList out;
    const QJsonObject net = instance.value("state").toObject().value("network").toObject();
    for (auto it = net.begin(); it != net.end(); ++it) {
        if (it.key() == "lo")
            continue;
        for (const QJsonValue &a : it.value().toObject().value("addresses").toArray()) {
            const QJsonObject ao = a.toObject();
            if (S(ao, "family") == family && S(ao, "scope") == "global")
                out << S(ao, "address");
        }
    }
    return out.join(", ");
}

void instanceAction(const QString &name, const QString &action, bool force)
{
    static const QHash<QString, QString> verbs = {{"start", QObject::tr("Start")}, {"stop", QObject::tr("Stop")},
        {"restart", QObject::tr("Restart")}, {"freeze", QObject::tr("Pause")}, {"unfreeze", QObject::tr("Resume")}};
    QJsonObject body{{"action", action}, {"force", force}};
    if (!force && (action == "stop" || action == "restart"))
        body.insert("timeout", 60);
    QString title = QStringLiteral("%1 %2").arg(verbs.value(action, action), name);
    if (force)
        title = QObject::tr("Force %1 %2").arg(action, name);
    incus()->run(title, "PUT", QStringLiteral("/1.0/instances/%1/state").arg(enc(name)), body);
}

void deleteInstance(const QString &name, bool running, QObject *ctx, std::function<void()> done)
{
    const QString path = "/1.0/instances/" + enc(name);
    auto del = [=] {
        incus()->run(QObject::tr("Delete %1").arg(name), "DELETE", path, {}, ctx, [done](const Result &r) {
            if (r.ok && done)
                done();
        });
    };
    if (!running) {
        del();
        return;
    }
    incus()->run({}, "PUT", path + "/state", QJsonObject{{"action", "stop"}, {"force", true}}, nullptr,
                 [=](const Result &r) {
        if (r.ok)
            del();
        else
            incus()->notify(QObject::tr("Could not stop %1: %2").arg(name, r.error), IncusClient::Error);
    });
}

ResourcePage *instances(Nav nav)
{
    auto *p = new ResourcePage(QObject::tr("Instances"));
    p->setNoun("instance", "instances");
    p->setEmptyHint(QObject::tr("Create a container or virtual machine to get started."));
    p->setEndpoint("/1.0/instances?recursion=2");
    p->setEvents({"instance-"});
    p->setPolling(10000);

    auto status = [](const QJsonObject &o) { return S(o, "status"); };
    auto running = [status](const QJsonObject &o) { return status(o) == "Running"; };
    auto stopped = [status](const QJsonObject &o) { return status(o) == "Stopped"; };
    auto frozen = [status](const QJsonObject &o) { return status(o) == "Frozen"; };
    auto alive = [status](const QJsonObject &o) { return status(o) != "Stopped"; };

    p->setColumns({
        nameColumn(180),
        {QObject::tr("Status"), status, 112, true},
        {QObject::tr("Type"), [](const QJsonObject &o) {
            return S(o, "type") == "virtual-machine" ? QStringLiteral("VM") : QStringLiteral("Container"); }, 108, true},
        {QObject::tr("IPv4"), [](const QJsonObject &o) { return instanceAddresses(o, "inet"); }, 140, false, nullptr, true},
        {QObject::tr("Image"), [](const QJsonObject &o) {
            const QJsonObject c = o.value("config").toObject();
            QString d = c.value("image.description").toString();
            if (d.isEmpty() && c.contains("image.os"))
                d = c.value("image.os").toString() + ' ' + c.value("image.release").toString();
            return d; }},
        {QObject::tr("Memory"), [](const QJsonObject &o) {
            const double u = o.value("state").toObject().value("memory").toObject().value("usage").toDouble();
            return u > 0 ? Util::bytes(u) : QStringLiteral("–"); }, 84, false,
            [](const QJsonObject &o) { return o.value("state").toObject().value("memory").toObject().value("usage").toDouble(); }},
        {QObject::tr("Disk"), [](const QJsonObject &o) {
            const double u = o.value("state").toObject().value("disk").toObject().value("root").toObject().value("usage").toDouble();
            return u > 0 ? Util::bytes(u) : QStringLiteral("–"); }, 84, false,
            [](const QJsonObject &o) { return o.value("state").toObject().value("disk").toObject().value("root").toObject().value("usage").toDouble(); }},
        ageColumn(QObject::tr("Last used"), "last_used_at", 96),
    });

    p->addHeaderButton(QObject::tr("Create instance"), "plus", "primary", [p] { showCreateInstance(p); });
    p->setActivate([nav](const QJsonObject &o) { nav.openInstance(S(o, "name"), {}); });

    auto state = [](const QString &action, bool force = false) {
        return [=](const Rows &rows) {
            for (const QJsonObject &o : rows)
                instanceAction(S(o, "name"), action, force);
        };
    };
    RowAction a;
    a = {QObject::tr("Start"), "play", state("start"), stopped}; a.toolbar = true; p->addAction(a);
    a = {QObject::tr("Stop"), "stop", state("stop"), alive}; a.toolbar = true; p->addAction(a);
    a = {QObject::tr("Force stop"), "power", state("stop", true), alive}; p->addAction(a);
    a = {QObject::tr("Restart"), "restart", state("restart"), running}; a.toolbar = true; p->addAction(a);
    a = {QObject::tr("Pause"), "pause", state("freeze"), running}; p->addAction(a);
    a = {QObject::tr("Resume"), "play", state("unfreeze"), frozen}; a.toolbar = true; p->addAction(a);

    a = {QObject::tr("Open"), "instances", [nav](const Rows &r) { nav.openInstance(S(r.first(), "name"), {}); }, nullptr, true};
    a.separatorBefore = true;
    p->addAction(a);
    p->addAction({QObject::tr("Terminal"), "terminal",
                  [nav](const Rows &r) { nav.openInstance(S(r.first(), "name"), "terminal"); }, running, true});
    p->addAction({QObject::tr("Console"), "monitor",
                  [nav](const Rows &r) { nav.openInstance(S(r.first(), "name"), "console"); }, alive, true});

    a = {QObject::tr("Snapshot"), "snapshot", [p](const Rows &r) {
        const QString inst = S(r.first(), "name");
        FormDialog d(p, QObject::tr("Snapshot %1").arg(inst), QObject::tr("Create snapshot"));
        d.addText("name", QObject::tr("Name"), {}, QObject::tr("automatic (snapN)"));
        const bool vmRunning = S(r.first(), "status") == "Running";
        if (vmRunning)
            d.addCheck("stateful", QObject::tr("Include running state (requires migration.stateful)"));
        if (d.exec() != QDialog::Accepted)
            return;
        incus()->run(QObject::tr("Snapshot %1").arg(inst), "POST",
                     QStringLiteral("/1.0/instances/%1/snapshots").arg(enc(inst)),
                     QJsonObject{{"name", d.text("name").trimmed()}, {"stateful", d.checked("stateful")}});
    }, nullptr, true};
    a.separatorBefore = true;
    p->addAction(a);
    p->addAction({QObject::tr("Duplicate"), "copy", [p](const Rows &r) {
        const QString src = S(r.first(), "name");
        FormDialog d(p, QObject::tr("Duplicate %1").arg(src), QObject::tr("Duplicate"));
        d.addText("name", QObject::tr("New name"), src + "-copy");
        d.addCheck("only", QObject::tr("Copy without snapshots"), true);
        d.addCombo("project", QObject::tr("Target project"), incus()->projects(), incus()->project());
        if (d.exec() != QDialog::Accepted || d.text("name").trimmed().isEmpty())
            return;
        QJsonObject source{{"type", "copy"}, {"source", src}, {"project", incus()->project()},
                           {"instance_only", d.checked("only")}};
        incus()->run(QObject::tr("Duplicate %1 as %2").arg(src, d.text("name").trimmed()), "POST",
                     "/1.0/instances?project=" + enc(d.text("project")),
                     QJsonObject{{"name", d.text("name").trimmed()}, {"source", source}});
    }, nullptr, true});
    auto renameA = renameAction("instance", [](const QJsonObject &o) { return "/1.0/instances/" + enc(S(o, "name")); }, p);
    renameA.enabled = stopped;
    p->addAction(renameA);
    p->addAction(editAction("instance", [](const QJsonObject &o) { return "/1.0/instances/" + enc(S(o, "name")); }, p));

    RowAction del{QObject::tr("Delete"), "trash", [p](const Rows &rows) {
        bool anyRunning = false;
        for (const QJsonObject &o : rows)
            anyRunning |= S(o, "status") != "Stopped";
        QString text = QObject::tr("This permanently deletes %1 including all snapshots.").arg(describe(rows));
        if (anyRunning)
            text += QObject::tr("<br><br>Running instances will be force-stopped first.");
        if (!Ui::confirm(p, QObject::tr("Delete instance"), text, QObject::tr("Delete")))
            return;
        for (const QJsonObject &o : rows)
            deleteInstance(S(o, "name"), S(o, "status") != "Stopped");
    }};
    del.danger = true;
    del.toolbar = true;
    del.separatorBefore = true;
    p->addAction(del);
    return p;
}

// ---------------------------------------------------------------- Profiles

ResourcePage *profiles()
{
    auto *p = new ResourcePage(QObject::tr("Profiles"));
    p->setNoun("profile", "profiles");
    p->setEndpoint("/1.0/profiles?recursion=1");
    p->setEvents({"profile-"});
    auto path = [](const QJsonObject &o) { return "/1.0/profiles/" + enc(S(o, "name")); };
    p->setColumns({
        nameColumn(220),
        descriptionColumn(),
        {QObject::tr("Devices"), [](const QJsonObject &o) { return QStringList(o.value("devices").toObject().keys()).join(", "); }, 220},
        {QObject::tr("Config keys"), [](const QJsonObject &o) { return QString::number(o.value("config").toObject().size()); }, 100},
        usedByColumn(),
    });
    p->setActivate([p](const QJsonObject &o) { showProfileEditor(p, S(o, "name")); });
    p->addHeaderButton(QObject::tr("Create profile"), "plus", "primary", [p] {
        FormDialog d(p, QObject::tr("Create profile"));
        d.addText("name", QObject::tr("Name"));
        d.addText("description", QObject::tr("Description"));
        d.addNote(QObject::tr("The profile starts empty. Its options and devices open for editing right after."));
        d.setValidator([&d] { return d.text("name").trimmed().isEmpty() ? QObject::tr("A name is required.") : QString(); });
        if (d.exec() != QDialog::Accepted)
            return;
        const QString name = d.text("name").trimmed();
        incus()->run(QObject::tr("Create profile %1").arg(name), "POST", "/1.0/profiles",
                     QJsonObject{{"name", name}, {"description", d.text("description")},
                                 {"config", QJsonObject{}}, {"devices", QJsonObject{}}},
                     p, [p, name](const Result &r) {
            if (r.ok)
                showProfileEditor(p, name);
        });
    });
    p->addAction({QObject::tr("Edit"), "edit", [p](const Rows &r) { showProfileEditor(p, S(r.first(), "name")); }, nullptr, true, false, true});
    p->addAction(editAction("profile", path, p));
    p->addAction({QObject::tr("Duplicate"), "copy", [p, path](const Rows &r) {
        const QString name = Ui::prompt(p, QObject::tr("Duplicate profile"), QObject::tr("New name"),
                                        S(r.first(), "name") + "-copy", QObject::tr("Duplicate"));
        if (name.isEmpty())
            return;
        QJsonObject o = r.first();
        o.insert("name", name);
        o.remove("used_by");
        incus()->run(QObject::tr("Create profile %1").arg(name), "POST", "/1.0/profiles", o);
    }, nullptr, true});
    p->addAction(renameAction("profile", path, p));
    p->addAction(deleteAction("profile", path, p));
    return p;
}

// ---------------------------------------------------------------- Networks

static void showLeases(QWidget *parent, const QString &network)
{
    auto *p = new ResourcePage({});
    p->setNoun("lease", "leases");
    p->setEndpoint(QStringLiteral("/1.0/networks/%1/leases").arg(enc(network)));
    p->setKey([](const QJsonObject &o) { return S(o, "address") + S(o, "hwaddr"); });
    p->setColumns({
        {QObject::tr("Hostname"), [](const QJsonObject &o) { return S(o, "hostname"); }},
        {QObject::tr("Address"), [](const QJsonObject &o) { return S(o, "address"); }, 240, false, nullptr, true},
        {QObject::tr("MAC address"), [](const QJsonObject &o) { return S(o, "hwaddr"); }, 170, false, nullptr, true},
        {QObject::tr("Type"), [](const QJsonObject &o) { return S(o, "type"); }, 100},
    });
    listDialog(parent, QObject::tr("Leases on %1").arg(network), p);
}

static void showForwards(QWidget *parent, const QString &network)
{
    auto *p = new ResourcePage({});
    const QString base = QStringLiteral("/1.0/networks/%1/forwards").arg(enc(network));
    p->setNoun("forward", "forwards");
    p->setEndpoint(base + "?recursion=1");
    p->setEvents({"network-forward-"});
    p->setKey([](const QJsonObject &o) { return S(o, "listen_address"); });
    auto path = [base](const QJsonObject &o) { return base + '/' + enc(S(o, "listen_address")); };
    p->setColumns({
        {QObject::tr("Listen address"), [](const QJsonObject &o) { return S(o, "listen_address"); }, 220, false, nullptr, true},
        {QObject::tr("Default target"), [](const QJsonObject &o) { return conf(o, "target_address"); }, 200, false, nullptr, true},
        {QObject::tr("Port rules"), [](const QJsonObject &o) { return count(o, "ports"); }, 100},
        descriptionColumn(),
    });
    p->addHeaderButton(QObject::tr("Add forward"), "plus", "primary", [p, base] {
        Ui::createFromYaml(p, QObject::tr("Add network forward"), base,
            QJsonObject{{"listen_address", "192.0.2.10"}, {"description", ""},
                        {"config", QJsonObject{{"target_address", ""}}},
                        {"ports", QJsonArray{QJsonObject{{"protocol", "tcp"}, {"listen_port", "80"},
                                                         {"target_address", "10.0.0.2"}, {"target_port", "80"}}}}});
    });
    p->setActivate([p, path](const QJsonObject &o) { Ui::editResource(p, "forward " + S(o, "listen_address"), path(o)); });
    p->addAction({QObject::tr("Edit YAML"), "code", [p, path](const Rows &r) {
        Ui::editResource(p, "forward " + S(r.first(), "listen_address"), path(r.first())); }, nullptr, true});
    RowAction del{QObject::tr("Delete"), "trash", [p, path](const Rows &rows) {
        if (!Ui::confirm(p, QObject::tr("Delete forward"), QObject::tr("Delete the selected forwards?"), QObject::tr("Delete")))
            return;
        for (const QJsonObject &o : rows)
            incus()->run(QObject::tr("Delete forward %1").arg(S(o, "listen_address")), "DELETE", path(o));
    }};
    del.danger = del.toolbar = true;
    p->addAction(del);
    listDialog(parent, QObject::tr("Forwards on %1").arg(network), p);
}

ResourcePage *networks()
{
    auto *p = new ResourcePage(QObject::tr("Networks"));
    p->setNoun("network", "networks");
    p->setEndpoint("/1.0/networks?recursion=1");
    p->setEvents({"network-"});
    auto path = [](const QJsonObject &o) { return "/1.0/networks/" + enc(S(o, "name")); };
    auto managed = [](const QJsonObject &o) { return o.value("managed").toBool(); };
    p->setColumns({
        nameColumn(200),
        {QObject::tr("Type"), [](const QJsonObject &o) { return S(o, "type"); }, 100},
        {QObject::tr("Managed"), [](const QJsonObject &o) { return o.value("managed").toBool() ? QStringLiteral("Yes") : QStringLiteral("No"); }, 90},
        {QObject::tr("IPv4"), [](const QJsonObject &o) { return conf(o, "ipv4.address"); }, 140, false, nullptr, true},
        {QObject::tr("IPv6"), [](const QJsonObject &o) { return conf(o, "ipv6.address"); }, 180, false, nullptr, true},
        descriptionColumn(),
        usedByColumn(),
        {QObject::tr("State"), [](const QJsonObject &o) { return S(o, "status"); }, 110, true},
    });
    p->setActivate([p, path, managed](const QJsonObject &o) {
        if (managed(o))
            Ui::editResource(p, "network " + S(o, "name"), path(o));
        else
            incus()->get(path(o) + "/state", p, [p, o](const Result &r) {
                Ui::showText(p, QObject::tr("Network %1").arg(S(o, "name")), Yaml::dump(r.data));
            });
    });
    p->addHeaderButton(QObject::tr("Create network"), "plus", "primary", [p] {
        FormDialog d(p, QObject::tr("Create network"));
        d.addText("name", QObject::tr("Name"), {}, "incusbr1");
        d.addCombo("type", QObject::tr("Type"), {"bridge", "ovn", "macvlan", "sriov", "physical"});
        d.addText("description", QObject::tr("Description"));
        d.addText("ipv4", QObject::tr("IPv4 address"), "auto", QObject::tr("auto, none or CIDR e.g. 10.10.0.1/24"));
        d.addText("ipv6", QObject::tr("IPv6 address"), "auto", QObject::tr("auto, none or CIDR"));
        d.addText("parent", QObject::tr("Parent / uplink"), {}, QObject::tr("for macvlan, sriov, physical, ovn"));
        d.setValidator([&d] { return d.text("name").trimmed().isEmpty() ? QObject::tr("A name is required.") : QString(); });
        if (d.exec() != QDialog::Accepted)
            return;
        const QString type = d.text("type");
        QJsonObject cfg;
        if (type == "bridge" || type == "ovn") {
            if (!d.text("ipv4").trimmed().isEmpty())
                cfg.insert("ipv4.address", d.text("ipv4").trimmed());
            if (!d.text("ipv6").trimmed().isEmpty())
                cfg.insert("ipv6.address", d.text("ipv6").trimmed());
        }
        if (!d.text("parent").trimmed().isEmpty())
            cfg.insert(type == "ovn" ? "network" : "parent", d.text("parent").trimmed());
        incus()->run(QObject::tr("Create network %1").arg(d.text("name").trimmed()), "POST", "/1.0/networks",
                     QJsonObject{{"name", d.text("name").trimmed()}, {"type", type},
                                 {"description", d.text("description")}, {"config", cfg}});
    });
    auto edit = editAction("network", path, p);
    edit.enabled = managed;
    p->addAction(edit);
    p->addAction({QObject::tr("Show state"), "info", [p, path](const Rows &r) {
        const QString name = S(r.first(), "name");
        incus()->get(path(r.first()) + "/state", p, [p, name](const Result &res) {
            if (res.ok)
                Ui::showText(p, QObject::tr("State of %1").arg(name), Yaml::dump(res.data));
            else
                incus()->notify(res.error, IncusClient::Error);
        });
    }, nullptr, true});
    p->addAction({QObject::tr("DHCP leases"), "logs", [p](const Rows &r) { showLeases(p, S(r.first(), "name")); }, managed, true});
    p->addAction({QObject::tr("Forwards"), "switch", [p](const Rows &r) { showForwards(p, S(r.first(), "name")); }, managed, true});
    auto ren = renameAction("network", path, p);
    ren.enabled = managed;
    p->addAction(ren);
    auto del = deleteAction("network", path, p);
    del.enabled = managed;
    p->addAction(del);
    return p;
}

ResourcePage *networkAcls()
{
    auto *p = new ResourcePage(QObject::tr("Network ACLs"));
    p->setNoun("ACL", "ACLs");
    p->setEndpoint("/1.0/network-acls?recursion=1");
    p->setEvents({"network-acl-"});
    p->setEmptyHint(QObject::tr("ACLs are reusable sets of traffic rules applied to instance NICs and networks."));
    auto path = [](const QJsonObject &o) { return "/1.0/network-acls/" + enc(S(o, "name")); };
    p->setColumns({
        nameColumn(220),
        descriptionColumn(),
        {QObject::tr("Ingress rules"), [](const QJsonObject &o) { return count(o, "ingress"); }, 120},
        {QObject::tr("Egress rules"), [](const QJsonObject &o) { return count(o, "egress"); }, 120},
        usedByColumn(),
    });
    p->setActivate([p, path](const QJsonObject &o) { Ui::editResource(p, "ACL " + S(o, "name"), path(o)); });
    p->addHeaderButton(QObject::tr("Create ACL"), "plus", "primary", [p] {
        Ui::createFromYaml(p, QObject::tr("Create network ACL"), "/1.0/network-acls",
            QJsonObject{{"name", "web"}, {"description", ""}, {"config", QJsonObject{}},
                        {"ingress", QJsonArray{QJsonObject{{"action", "allow"}, {"state", "enabled"}, {"protocol", "tcp"},
                                                           {"destination_port", "80,443"}, {"description", "HTTP(S)"}}}},
                        {"egress", QJsonArray{}}});
    });
    p->addAction(editAction("ACL", path, p));
    p->addAction(renameAction("ACL", path, p));
    p->addAction(deleteAction("ACL", path, p));
    return p;
}

ResourcePage *networkZones()
{
    auto *p = new ResourcePage(QObject::tr("Network zones"));
    p->setNoun("zone", "zones");
    p->setEndpoint("/1.0/network-zones?recursion=1");
    p->setEvents({"network-zone-"});
    p->setEmptyHint(QObject::tr("Zones publish DNS records for instances on your networks."));
    auto path = [](const QJsonObject &o) { return "/1.0/network-zones/" + enc(S(o, "name")); };
    p->setColumns({nameColumn(280), descriptionColumn(), usedByColumn()});
    p->setActivate([p, path](const QJsonObject &o) { Ui::editResource(p, "zone " + S(o, "name"), path(o)); });
    p->addHeaderButton(QObject::tr("Create zone"), "plus", "primary", [p] {
        Ui::createFromYaml(p, QObject::tr("Create network zone"), "/1.0/network-zones",
                           QJsonObject{{"name", "incus.example.net"}, {"description", ""}, {"config", QJsonObject{}}});
    });
    p->addAction(editAction("zone", path, p));
    p->addAction({QObject::tr("Records"), "logs", [p, path](const Rows &r) {
        const QString base = path(r.first()) + "/records";
        auto *rp = new ResourcePage({});
        rp->setNoun("record", "records");
        rp->setEndpoint(base + "?recursion=1");
        rp->setEvents({"network-zone-record-"});
        auto rpath = [base](const QJsonObject &o) { return base + '/' + enc(S(o, "name")); };
        rp->setColumns({nameColumn(220), descriptionColumn(),
                        {QObject::tr("Entries"), [](const QJsonObject &o) {
                            QStringList e;
                            for (const QJsonValue &v : o.value("entries").toArray())
                                e << S(v.toObject(), "type") + ' ' + S(v.toObject(), "value");
                            return e.join(", "); }, 320}});
        rp->addHeaderButton(QObject::tr("Add record"), "plus", "primary", [rp, base] {
            Ui::createFromYaml(rp, QObject::tr("Add record"), base,
                QJsonObject{{"name", "www"}, {"description", ""}, {"config", QJsonObject{}},
                            {"entries", QJsonArray{QJsonObject{{"type", "A"}, {"value", "192.0.2.10"}}}}});
        });
        rp->addAction(editAction("record", rpath, rp));
        rp->addAction(deleteAction("record", rpath, rp));
        listDialog(p, QObject::tr("Records in %1").arg(S(r.first(), "name")), rp);
    }, nullptr, true});
    p->addAction(deleteAction("zone", path, p));
    return p;
}

// ---------------------------------------------------------------- Storage

ResourcePage *storagePools()
{
    auto *p = new ResourcePage(QObject::tr("Storage pools"));
    p->setNoun("pool", "pools");
    p->setEndpoint("/1.0/storage-pools?recursion=1");
    p->setEvents({"storage-pool-"});
    auto path = [](const QJsonObject &o) { return "/1.0/storage-pools/" + enc(S(o, "name")); };
    p->setColumns({
        nameColumn(200),
        {QObject::tr("Driver"), [](const QJsonObject &o) { return S(o, "driver"); }, 100},
        {QObject::tr("Source"), [](const QJsonObject &o) { return conf(o, "source"); }, 260, false, nullptr, true},
        {QObject::tr("Size"), [](const QJsonObject &o) { return conf(o, "size"); }, 100},
        descriptionColumn(),
        usedByColumn(),
        {QObject::tr("State"), [](const QJsonObject &o) { return S(o, "status"); }, 110, true},
    });
    p->setActivate([p, path](const QJsonObject &o) { Ui::editResource(p, "pool " + S(o, "name"), path(o)); });
    p->addHeaderButton(QObject::tr("Create pool"), "plus", "primary", [p] {
        QStringList drivers;
        for (const QJsonValue &v : incus()->env().value("storage_supported_drivers").toArray())
            drivers << S(v.toObject(), "Name");
        if (drivers.isEmpty())
            drivers = {"dir", "zfs", "btrfs", "lvm", "ceph"};
        FormDialog d(p, QObject::tr("Create storage pool"));
        d.addText("name", QObject::tr("Name"));
        d.addCombo("driver", QObject::tr("Driver"), drivers, drivers.contains("zfs") ? "zfs" : drivers.first());
        d.addText("description", QObject::tr("Description"));
        d.addText("source", QObject::tr("Source"), {}, QObject::tr("optional: device, path or existing pool"));
        d.addText("size", QObject::tr("Size"), {}, QObject::tr("optional, for loop-backed pools, e.g. 30GiB"));
        d.setValidator([&d] { return d.text("name").trimmed().isEmpty() ? QObject::tr("A name is required.") : QString(); });
        if (d.exec() != QDialog::Accepted)
            return;
        QJsonObject cfg;
        if (!d.text("source").trimmed().isEmpty())
            cfg.insert("source", d.text("source").trimmed());
        if (!d.text("size").trimmed().isEmpty())
            cfg.insert("size", d.text("size").trimmed());
        incus()->run(QObject::tr("Create pool %1").arg(d.text("name").trimmed()), "POST", "/1.0/storage-pools",
                     QJsonObject{{"name", d.text("name").trimmed()}, {"driver", d.text("driver")},
                                 {"description", d.text("description")}, {"config", cfg}});
    });
    p->addAction(editAction("pool", path, p));
    p->addAction({QObject::tr("Show usage"), "chart", [p, path](const Rows &r) {
        const QString name = S(r.first(), "name");
        incus()->get(path(r.first()) + "/resources", p, [p, name](const Result &res) {
            if (!res.ok) {
                incus()->notify(res.error, IncusClient::Error);
                return;
            }
            const QJsonObject space = res.obj().value("space").toObject();
            const QJsonObject inodes = res.obj().value("inodes").toObject();
            QString text = QObject::tr("Space used: %1 of %2").arg(Util::bytes(space.value("used").toDouble()),
                                                                 Util::bytes(space.value("total").toDouble()));
            if (inodes.value("total").toDouble() > 0)
                text += QObject::tr("<br>Inodes used: %1 of %2").arg(inodes.value("used").toDouble(), 0, 'f', 0)
                            .arg(inodes.value("total").toDouble(), 0, 'f', 0);
            Ui::confirm(p, QObject::tr("Usage of %1").arg(name), text, QObject::tr("OK"), false);
        });
    }, nullptr, true});
    p->addAction(deleteAction("pool", path, p));
    return p;
}

// A combo box listing storage pools; `changed` fires when the choice changes.
static QComboBox *poolCombo(ResourcePage *page)
{
    auto *combo = new QComboBox;
    combo->setMinimumWidth(150);
    combo->setToolTip(QObject::tr("Storage pool"));
    auto load = [combo, page] {
        incus()->get("/1.0/storage-pools?recursion=1", combo, [combo, page](const Result &r) {
            const QString current = combo->currentText();
            QSignalBlocker b(combo);
            combo->clear();
            for (const QJsonValue &v : r.arr())
                combo->addItem(S(v.toObject(), "name"));
            if (combo->findText(current) >= 0)
                combo->setCurrentText(current);
            b.unblock();
            page->refresh();
        });
    };
    QObject::connect(combo, &QComboBox::currentTextChanged, page, &ResourcePage::refresh);
    QObject::connect(incus(), &IncusClient::projectChanged, combo, load);
    QObject::connect(incus(), &IncusClient::lifecycle, combo, [load](const QString &action) {
        if (action.startsWith("storage-pool-"))
            load();
    });
    load();
    return combo;
}

static void showVolumeSnapshots(QWidget *parent, const QString &volumePath, const QString &name)
{
    auto *p = new ResourcePage({});
    const QString base = volumePath + "/snapshots";
    p->setNoun("snapshot", "snapshots");
    p->setEndpoint(base + "?recursion=1");
    p->setEvents({"storage-volume-snapshot-"});
    auto snap = [](const QJsonObject &o) { return S(o, "name").section('/', -1); };
    auto path = [base, snap](const QJsonObject &o) { return base + '/' + enc(snap(o)); };
    p->setColumns({
        {QObject::tr("Name"), snap},
        descriptionColumn(260),
        ageColumn(QObject::tr("Created"), "created_at", 130),
        {QObject::tr("Expires"), [](const QJsonObject &o) { return Util::date(S(o, "expires_at")); }, 170},
    });
    p->addHeaderButton(QObject::tr("Create snapshot"), "plus", "primary", [p, base, name] {
        bool ok = false;
        const QString s = Ui::prompt(p, QObject::tr("Snapshot %1").arg(name), QObject::tr("Name (empty for automatic)"),
                                     {}, QObject::tr("Create"), &ok);
        if (ok)
            incus()->run(QObject::tr("Snapshot volume %1").arg(name), "POST", base, QJsonObject{{"name", s}});
    });
    p->addAction({QObject::tr("Restore"), "restore", [p, volumePath, snap, name](const Rows &r) {
        if (Ui::confirm(p, QObject::tr("Restore snapshot"),
                        QObject::tr("Restore volume <b>%1</b> to snapshot <b>%2</b>? Current contents are lost.")
                            .arg(name, snap(r.first())), QObject::tr("Restore")))
            incus()->run(QObject::tr("Restore %1").arg(name), "PUT", volumePath, QJsonObject{{"restore", snap(r.first())}});
    }, nullptr, true});
    RowAction del{QObject::tr("Delete"), "trash", [p, path, snap](const Rows &rows) {
        if (!Ui::confirm(p, QObject::tr("Delete snapshot"), QObject::tr("Delete the selected snapshots?"), QObject::tr("Delete")))
            return;
        for (const QJsonObject &o : rows)
            incus()->run(QObject::tr("Delete snapshot %1").arg(snap(o)), "DELETE", path(o));
    }};
    del.danger = del.toolbar = true;
    p->addAction(del);
    listDialog(parent, QObject::tr("Snapshots of %1").arg(name), p);
}

ResourcePage *volumes()
{
    auto *p = new ResourcePage(QObject::tr("Storage volumes"));
    p->setNoun("volume", "volumes");
    auto *pool = poolCombo(p);
    p->addHeaderWidget(pool);
    p->setEndpoint([pool] {
        return pool->currentText().isEmpty() ? QStringLiteral("/1.0/storage-pools")
            : QStringLiteral("/1.0/storage-pools/%1/volumes?recursion=1").arg(enc(pool->currentText()));
    });
    p->setTransform([pool](const QJsonValue &v) {
        QJsonArray out;
        if (pool->currentText().isEmpty())
            return out;
        for (const QJsonValue &e : v.toArray())
            if (!S(e.toObject(), "name").contains('/')) // snapshots are shown per volume
                out.append(e);
        return out;
    });
    p->setKey([](const QJsonObject &o) { return S(o, "type") + '/' + S(o, "name"); });
    p->setEvents({"storage-volume-", "instance-created", "instance-deleted", "image-"});
    auto custom = [](const QJsonObject &o) { return S(o, "type") == "custom"; };
    auto path = [pool](const QJsonObject &o) {
        return QStringLiteral("/1.0/storage-pools/%1/volumes/%2/%3").arg(enc(pool->currentText()), S(o, "type"), enc(S(o, "name")));
    };
    p->setColumns({
        nameColumn(),
        {QObject::tr("Type"), [](const QJsonObject &o) { return S(o, "type"); }, 140},
        {QObject::tr("Content"), [](const QJsonObject &o) { return S(o, "content_type"); }, 110},
        {QObject::tr("Size"), [](const QJsonObject &o) { return conf(o, "size"); }, 100},
        descriptionColumn(220),
        usedByColumn(),
        ageColumn(QObject::tr("Created"), "created_at"),
    });
    p->setActivate([p, path](const QJsonObject &o) { Ui::editResource(p, "volume " + S(o, "name"), path(o)); });

    p->addHeaderButton(QObject::tr("Upload ISO"), "upload", {}, [p, pool] {
        const QString file = QFileDialog::getOpenFileName(p, QObject::tr("Upload ISO image"), {}, QObject::tr("ISO images (*.iso);;All files (*)"));
        if (file.isEmpty() || pool->currentText().isEmpty())
            return;
        const QString name = Ui::prompt(p, QObject::tr("Upload ISO"), QObject::tr("Volume name"),
                                        QFileInfo(file).completeBaseName(), QObject::tr("Upload"));
        if (name.isEmpty())
            return;
        auto *f = new QFile(file);
        if (!f->open(QIODevice::ReadOnly)) {
            incus()->notify(f->errorString(), IncusClient::Error);
            delete f;
            return;
        }
        HttpRequest *req = incus()->raw("POST", QStringLiteral("/1.0/storage-pools/%1/volumes/custom").arg(enc(pool->currentText())));
        f->setParent(req);
        req->setHeader("Content-Type", "application/octet-stream");
        req->setHeader("X-Incus-name", name.toUtf8());
        req->setHeader("X-Incus-type", "iso");
        req->setUpload(f, f->size());
        incus()->notify(QObject::tr("Uploading %1…").arg(QFileInfo(file).fileName()));
        QObject::connect(req, &HttpRequest::finished, incus(), [name](const HttpResponse &resp) {
            Result r;
            r.http = resp;
            const QJsonObject o = QJsonDocument::fromJson(resp.body).object();
            r.ok = resp.ok() && S(o, "type") != "error";
            r.error = resp.ok() ? S(o, "error") : resp.error;
            r.data = o.value("metadata");
            if (S(o, "type") == "async")
                r.operation = r.data.toObject();
            incus()->waitOperation(QObject::tr("Upload ISO %1").arg(name), r, nullptr, {});
        });
        req->start();
    });
    p->addHeaderButton(QObject::tr("Create volume"), "plus", "primary", [p, pool] {
        if (pool->currentText().isEmpty())
            return;
        FormDialog d(p, QObject::tr("Create volume in %1").arg(pool->currentText()));
        d.addText("name", QObject::tr("Name"));
        d.addCombo("content", QObject::tr("Content type"), {"filesystem", "block"});
        d.addText("size", QObject::tr("Size"), {}, QObject::tr("e.g. 10GiB (optional for filesystem)"));
        d.addText("description", QObject::tr("Description"));
        d.setValidator([&d] { return d.text("name").trimmed().isEmpty() ? QObject::tr("A name is required.") : QString(); });
        if (d.exec() != QDialog::Accepted)
            return;
        QJsonObject cfg;
        if (!d.text("size").trimmed().isEmpty())
            cfg.insert("size", d.text("size").trimmed());
        incus()->run(QObject::tr("Create volume %1").arg(d.text("name").trimmed()), "POST",
                     QStringLiteral("/1.0/storage-pools/%1/volumes/custom").arg(enc(pool->currentText())),
                     QJsonObject{{"name", d.text("name").trimmed()}, {"type", "custom"},
                                 {"content_type", d.text("content")}, {"description", d.text("description")},
                                 {"config", cfg}});
    });
    p->addAction(editAction("volume", path, p));
    p->addAction({QObject::tr("Snapshots"), "snapshot", [p, path](const Rows &r) {
        showVolumeSnapshots(p, path(r.first()), S(r.first(), "name")); }, custom, true});
    auto ren = renameAction("volume", path, p);
    ren.enabled = custom;
    p->addAction(ren);
    auto del = deleteAction("volume", path, p);
    del.enabled = custom;
    p->addAction(del);
    return p;
}

ResourcePage *buckets()
{
    auto *p = new ResourcePage(QObject::tr("Storage buckets"));
    p->setNoun("bucket", "buckets");
    p->setEmptyHint(QObject::tr("Buckets provide S3-compatible object storage on pools that support it."));
    auto *pool = poolCombo(p);
    p->addHeaderWidget(pool);
    auto base = [pool] { return QStringLiteral("/1.0/storage-pools/%1/buckets").arg(enc(pool->currentText())); };
    p->setEndpoint([pool, base] { return pool->currentText().isEmpty() ? QStringLiteral("/1.0/storage-pools") : base() + "?recursion=1"; });
    p->setTransform([pool](const QJsonValue &v) { return pool->currentText().isEmpty() ? QJsonArray() : v.toArray(); });
    p->setEvents({"storage-bucket-"});
    auto path = [base](const QJsonObject &o) { return base() + '/' + enc(S(o, "name")); };
    p->setColumns({
        nameColumn(240),
        {QObject::tr("Size"), [](const QJsonObject &o) { return conf(o, "size"); }, 110},
        {QObject::tr("S3 URL"), [](const QJsonObject &o) { return S(o, "s3_url"); }, 320, false, nullptr, true},
        descriptionColumn(),
    });
    p->setActivate([p, path](const QJsonObject &o) { Ui::editResource(p, "bucket " + S(o, "name"), path(o)); });
    p->addHeaderButton(QObject::tr("Create bucket"), "plus", "primary", [p, base, pool] {
        if (pool->currentText().isEmpty())
            return;
        FormDialog d(p, QObject::tr("Create bucket in %1").arg(pool->currentText()));
        d.addText("name", QObject::tr("Name"));
        d.addText("size", QObject::tr("Size"), {}, QObject::tr("optional quota, e.g. 5GiB"));
        d.addText("description", QObject::tr("Description"));
        if (d.exec() != QDialog::Accepted || d.text("name").trimmed().isEmpty())
            return;
        QJsonObject cfg;
        if (!d.text("size").trimmed().isEmpty())
            cfg.insert("size", d.text("size").trimmed());
        incus()->run(QObject::tr("Create bucket %1").arg(d.text("name").trimmed()), "POST", base(),
                     QJsonObject{{"name", d.text("name").trimmed()}, {"description", d.text("description")}, {"config", cfg}});
    });
    p->addAction(editAction("bucket", path, p));
    p->addAction({QObject::tr("Access keys"), "key", [p, path](const Rows &r) {
        const QString kbase = path(r.first()) + "/keys";
        auto *kp = new ResourcePage({});
        kp->setNoun("key", "keys");
        kp->setEndpoint(kbase + "?recursion=1");
        kp->setEvents({"storage-bucket-key-"});
        auto kpath = [kbase](const QJsonObject &o) { return kbase + '/' + enc(S(o, "name")); };
        kp->setColumns({nameColumn(180), {QObject::tr("Role"), [](const QJsonObject &o) { return S(o, "role"); }, 110},
                        {QObject::tr("Access key"), [](const QJsonObject &o) { return S(o, "access-key"); }, 0, false, nullptr, true}});
        kp->addHeaderButton(QObject::tr("Create key"), "plus", "primary", [kp, kbase] {
            FormDialog d(kp, QObject::tr("Create access key"));
            d.addText("name", QObject::tr("Name"));
            d.addCombo("role", QObject::tr("Role"), {"read-only", "admin"});
            if (d.exec() == QDialog::Accepted && !d.text("name").trimmed().isEmpty())
                incus()->run(QObject::tr("Create key %1").arg(d.text("name").trimmed()), "POST", kbase,
                             QJsonObject{{"name", d.text("name").trimmed()}, {"role", d.text("role")}});
        });
        kp->addAction({QObject::tr("Show credentials"), "info", [kp](const Rows &rows) {
            Ui::showText(kp, QObject::tr("Key %1").arg(S(rows.first(), "name")), Yaml::dump(rows.first())); }, nullptr, true});
        kp->addAction(deleteAction("key", kpath, kp));
        listDialog(p, QObject::tr("Keys of %1").arg(S(r.first(), "name")), kp);
    }, nullptr, true});
    p->addAction(deleteAction("bucket", path, p));
    return p;
}

// ---------------------------------------------------------------- Images

ResourcePage *images()
{
    auto *p = new ResourcePage(QObject::tr("Images"));
    p->setNoun("image", "images");
    p->setEmptyHint(QObject::tr("Images are cached here when you launch instances. You can also download them ahead of time."));
    p->setEndpoint("/1.0/images?recursion=1");
    p->setEvents({"image-"});
    p->setKey([](const QJsonObject &o) { return S(o, "fingerprint"); });
    auto path = [](const QJsonObject &o) { return "/1.0/images/" + S(o, "fingerprint"); };
    auto title = [](const QJsonObject &o) {
        const QString d = o.value("properties").toObject().value("description").toString();
        return d.isEmpty() ? S(o, "fingerprint").left(12) : d;
    };
    p->setColumns({
        {QObject::tr("Description"), title},
        {QObject::tr("Aliases"), [](const QJsonObject &o) {
            QStringList a;
            for (const QJsonValue &v : o.value("aliases").toArray())
                a << S(v.toObject(), "name");
            return a.join(", "); }, 190},
        {QObject::tr("Type"), [](const QJsonObject &o) {
            return S(o, "type") == "virtual-machine" ? QStringLiteral("VM") : QStringLiteral("Container"); }, 112, true},
        {QObject::tr("Architecture"), [](const QJsonObject &o) { return S(o, "architecture"); }, 110},
        {QObject::tr("Size"), [](const QJsonObject &o) { return Util::bytes(o.value("size").toDouble()); }, 95, false,
            [](const QJsonObject &o) { return o.value("size").toDouble(); }},
        {QObject::tr("Fingerprint"), [](const QJsonObject &o) { return S(o, "fingerprint").left(12); }, 125, false, nullptr, true},
        ageColumn(QObject::tr("Uploaded"), "uploaded_at"),
    });
    p->addHeaderButton(QObject::tr("Download image"), "download", "primary", [p] {
        showRemoteImages(p, [](const QJsonObject &img) {
            QJsonObject source{{"type", "image"}, {"mode", "pull"}, {"protocol", "simplestreams"},
                               {"server", S(img, "server")}, {"alias", S(img, "alias")}};
            if (S(img, "type") == "virtual-machine")
                source.insert("image_type", "virtual-machine");
            incus()->run(QObject::tr("Download %1").arg(S(img, "title")), "POST", "/1.0/images",
                         QJsonObject{{"source", source}, {"auto_update", true}});
        }, QObject::tr("Download"));
    });
    p->setActivate([p](const QJsonObject &o) { showCreateInstance(p, o); });
    p->addAction({QObject::tr("Create instance"), "plus", [p](const Rows &r) { showCreateInstance(p, r.first()); }, nullptr, true, false, true});
    p->addAction({QObject::tr("Add alias"), "link", [p, title](const Rows &r) {
        const QString name = Ui::prompt(p, QObject::tr("Add alias"), QObject::tr("Alias for %1").arg(title(r.first())), {},
                                        QObject::tr("Add"));
        if (!name.isEmpty())
            incus()->run(QObject::tr("Add alias %1").arg(name), "POST", "/1.0/images/aliases",
                         QJsonObject{{"name", name}, {"target", S(r.first(), "fingerprint")}});
    }, nullptr, true});
    p->addAction({QObject::tr("Remove aliases"), "close", [](const Rows &rows) {
        for (const QJsonObject &o : rows)
            for (const QJsonValue &v : o.value("aliases").toArray())
                incus()->run(QObject::tr("Remove alias %1").arg(S(v.toObject(), "name")), "DELETE",
                             "/1.0/images/aliases/" + enc(S(v.toObject(), "name")));
    }, [](const QJsonObject &o) { return !o.value("aliases").toArray().isEmpty(); }});
    p->addAction({QObject::tr("Edit YAML"), "code", [p, path, title](const Rows &r) {
        Ui::editResource(p, "image " + title(r.first()), path(r.first())); }, nullptr, true});
    p->addAction({QObject::tr("Refresh from source"), "refresh", [path, title](const Rows &rows) {
        for (const QJsonObject &o : rows)
            incus()->run(QObject::tr("Refresh %1").arg(title(o)), "POST", path(o) + "/refresh", QJsonObject{});
    }, [](const QJsonObject &o) { return o.contains("update_source"); }});
    p->addAction({QObject::tr("Export…"), "download", [p, path, title](const Rows &r) {
        const QString file = QFileDialog::getSaveFileName(p, QObject::tr("Export image"),
                                                          S(r.first(), "fingerprint").left(12) + ".tar.gz");
        if (file.isEmpty())
            return;
        auto *f = new QFile(file);
        if (!f->open(QIODevice::WriteOnly)) {
            incus()->notify(f->errorString(), IncusClient::Error);
            delete f;
            return;
        }
        HttpRequest *req = incus()->raw("GET", path(r.first()) + "/export");
        f->setParent(req);
        req->setSink(f);
        const QString t = title(r.first());
        incus()->notify(QObject::tr("Exporting %1…").arg(t));
        QObject::connect(req, &HttpRequest::finished, incus(), [t, file](const HttpResponse &resp) {
            if (resp.ok() && resp.status == 200)
                incus()->notify(QObject::tr("Exported %1 to %2").arg(t, file), IncusClient::Success);
            else
                incus()->notify(QObject::tr("Export failed: %1").arg(resp.ok() ? QString::fromUtf8(resp.body.left(200)) : resp.error),
                                IncusClient::Error);
        });
        req->start();
    }, nullptr, true});
    RowAction del{QObject::tr("Delete"), "trash", [p, path, title](const Rows &rows) {
        if (!Ui::confirm(p, QObject::tr("Delete image"), QObject::tr("Delete %1 selected image(s)? Instances created from them are not affected.").arg(rows.size()),
                         QObject::tr("Delete")))
            return;
        for (const QJsonObject &o : rows)
            incus()->run(QObject::tr("Delete image %1").arg(title(o)), "DELETE", path(o));
    }};
    del.danger = del.toolbar = del.separatorBefore = true;
    p->addAction(del);
    return p;
}

// ---------------------------------------------------------------- Projects

ResourcePage *projects()
{
    auto *p = new ResourcePage(QObject::tr("Projects"));
    p->setNoun("project", "projects");
    p->setEndpoint("/1.0/projects?recursion=1");
    p->setEvents({"project-"});
    auto path = [](const QJsonObject &o) { return "/1.0/projects/" + enc(S(o, "name")); };
    auto feature = [](const char *key) {
        return [key](const QJsonObject &o) { return conf(o, key) == "true" ? QStringLiteral("Isolated") : QStringLiteral("Shared"); };
    };
    p->setColumns({
        {QObject::tr("Name"), [](const QJsonObject &o) {
            return S(o, "name") + (S(o, "name") == incus()->project() ? QObject::tr("  (current)") : QString()); }, 220},
        descriptionColumn(),
        {QObject::tr("Images"), feature("features.images"), 95},
        {QObject::tr("Profiles"), feature("features.profiles"), 95},
        {QObject::tr("Volumes"), feature("features.storage.volumes"), 95},
        {QObject::tr("Networks"), feature("features.networks"), 95},
        usedByColumn(),
    });
    QObject::connect(incus(), &IncusClient::projectChanged, p, &ResourcePage::markDirty);
    p->setActivate([](const QJsonObject &o) { incus()->setProject(S(o, "name")); });
    p->addHeaderButton(QObject::tr("Create project"), "plus", "primary", [p] {
        FormDialog d(p, QObject::tr("Create project"));
        d.addText("name", QObject::tr("Name"));
        d.addText("description", QObject::tr("Description"));
        d.addSection(QObject::tr("Isolation"));
        d.addNote(QObject::tr("Isolated features get their own set of objects; otherwise the default project's are shared."));
        d.addCheck("images", QObject::tr("Separate images"), true);
        d.addCheck("profiles", QObject::tr("Separate profiles"), true);
        d.addCheck("volumes", QObject::tr("Separate storage volumes"), true);
        d.addCheck("buckets", QObject::tr("Separate storage buckets"), true);
        d.addCheck("networks", QObject::tr("Separate networks"), false);
        d.setValidator([&d] { return d.text("name").trimmed().isEmpty() ? QObject::tr("A name is required.") : QString(); });
        if (d.exec() != QDialog::Accepted)
            return;
        auto b = [&d](const char *k) { return d.checked(k) ? QStringLiteral("true") : QStringLiteral("false"); };
        incus()->run(QObject::tr("Create project %1").arg(d.text("name").trimmed()), "POST", "/1.0/projects",
                     QJsonObject{{"name", d.text("name").trimmed()}, {"description", d.text("description")},
                                 {"config", QJsonObject{{"features.images", b("images")}, {"features.profiles", b("profiles")},
                                                        {"features.storage.volumes", b("volumes")},
                                                        {"features.storage.buckets", b("buckets")},
                                                        {"features.networks", b("networks")}}}},
                     incus(), [](const Result &) { incus()->refreshProjects(); });
    });
    p->addAction({QObject::tr("Switch to project"), "switch", [](const Rows &r) { incus()->setProject(S(r.first(), "name")); },
                  [](const QJsonObject &o) { return S(o, "name") != incus()->project(); }, true, false, true});
    p->addAction(editAction("project", path, p));
    auto ren = renameAction("project", path, p);
    ren.enabled = [](const QJsonObject &o) { return S(o, "name") != "default"; };
    p->addAction(ren);
    auto del = deleteAction("project", path, p);
    del.enabled = [](const QJsonObject &o) { return S(o, "name") != "default"; };
    p->addAction(del);
    return p;
}

// ---------------------------------------------------------------- Operations, warnings

ResourcePage *operations()
{
    auto *p = new ResourcePage(QObject::tr("Operations"));
    p->setNoun("operation", "operations");
    p->setEmptyHint(QObject::tr("Background tasks such as image downloads, copies and backups show up here."));
    p->setEndpoint("/1.0/operations?recursion=1");
    p->setKey([](const QJsonObject &o) { return S(o, "id"); });
    p->setTransform([](const QJsonValue &v) {
        // Server-side operations by status, plus finished ones remembered from this session.
        QJsonArray out;
        QSet<QString> seen;
        const QJsonObject groups = v.toObject();
        for (auto it = groups.begin(); it != groups.end(); ++it)
            for (const QJsonValue &op : it.value().toArray()) {
                out.append(op);
                seen << S(op.toObject(), "id");
            }
        for (const TrackedOp &t : incus()->operations()) {
            if (seen.contains(t.id))
                continue;
            QJsonObject o = t.json;
            if (!t.title.isEmpty())
                o.insert("description", t.title);
            out.append(o);
        }
        return out;
    });
    QObject::connect(incus(), &IncusClient::operationsChanged, p, &ResourcePage::markDirty);
    p->setColumns({
        {QObject::tr("Description"), [](const QJsonObject &o) { return S(o, "description"); }},
        {QObject::tr("Status"), [](const QJsonObject &o) { return S(o, "status"); }, 120, true},
        {QObject::tr("Detail"), [](const QJsonObject &o) {
            const QString err = S(o, "err");
            if (!err.isEmpty())
                return err;
            const QJsonObject m = o.value("metadata").toObject();
            for (auto it = m.begin(); it != m.end(); ++it)
                if (it.key().endsWith("progress"))
                    return it.value().toString();
            return QString(); }, 300},
        {QObject::tr("Class"), [](const QJsonObject &o) { return S(o, "class"); }, 95},
        ageColumn(QObject::tr("Started"), "created_at"),
    });
    p->setActivate([p](const QJsonObject &o) { Ui::showText(p, QObject::tr("Operation"), Yaml::dump(o)); });
    RowAction cancel{QObject::tr("Cancel"), "close", [](const Rows &rows) {
        for (const QJsonObject &o : rows)
            incus()->cancelOperation(S(o, "id"));
    }, [](const QJsonObject &o) { return o.value("status_code").toInt() < 200; }};
    cancel.toolbar = cancel.danger = true;
    p->addAction(cancel);
    p->addAction({QObject::tr("Show details"), "info", [p](const Rows &r) {
        Ui::showText(p, QObject::tr("Operation"), Yaml::dump(r.first())); }, nullptr, true});
    return p;
}

ResourcePage *warnings()
{
    auto *p = new ResourcePage(QObject::tr("Warnings"));
    p->setNoun("warning", "warnings");
    p->setEmptyHint(QObject::tr("The server has not reported any problems."));
    p->setEndpoint("/1.0/warnings?recursion=1");
    p->setEvents({"warning-"});
    p->setKey([](const QJsonObject &o) { return S(o, "uuid"); });
    auto path = [](const QJsonObject &o) { return "/1.0/warnings/" + S(o, "uuid"); };
    p->setColumns({
        {QObject::tr("Type"), [](const QJsonObject &o) { return S(o, "type"); }, 280},
        {QObject::tr("Severity"), [](const QJsonObject &o) { return S(o, "severity"); }, 110, true},
        {QObject::tr("Status"), [](const QJsonObject &o) { return S(o, "status"); }, 130, true},
        {QObject::tr("Message"), [](const QJsonObject &o) { return S(o, "last_message"); }},
        {QObject::tr("Count"), [](const QJsonObject &o) { return QString::number(o.value("count").toInt()); }, 70, false,
            [](const QJsonObject &o) { return o.value("count").toInt(); }},
        ageColumn(QObject::tr("Last seen"), "last_seen_at"),
    });
    p->setActivate([p](const QJsonObject &o) { Ui::showText(p, QObject::tr("Warning"), Yaml::dump(o)); });
    RowAction ack{QObject::tr("Acknowledge"), "check", [path](const Rows &rows) {
        for (const QJsonObject &o : rows)
            incus()->run(QObject::tr("Acknowledge warning"), "PUT", path(o), QJsonObject{{"status", "acknowledged"}});
    }, [](const QJsonObject &o) { return S(o, "status") == "new"; }};
    ack.toolbar = true;
    p->addAction(ack);
    RowAction del{QObject::tr("Delete"), "trash", [path](const Rows &rows) {
        for (const QJsonObject &o : rows)
            incus()->run(QObject::tr("Delete warning"), "DELETE", path(o));
    }};
    del.danger = del.toolbar = true;
    p->addAction(del);
    return p;
}

// ---------------------------------------------------------------- Certificates, cluster

ResourcePage *certificates()
{
    auto *p = new ResourcePage(QObject::tr("Trusted clients"));
    p->setNoun("certificate", "certificates");
    p->setEndpoint("/1.0/certificates?recursion=1");
    p->setEvents({"certificate-"});
    p->setKey([](const QJsonObject &o) { return S(o, "fingerprint"); });
    auto path = [](const QJsonObject &o) { return "/1.0/certificates/" + S(o, "fingerprint"); };
    p->setColumns({
        nameColumn(),
        {QObject::tr("Type"), [](const QJsonObject &o) { return S(o, "type"); }, 100},
        {QObject::tr("Access"), [](const QJsonObject &o) {
            return o.value("restricted").toBool() ? QStringLiteral("Restricted") : QStringLiteral("Full"); }, 120, true},
        {QObject::tr("Projects"), [](const QJsonObject &o) {
            QStringList l;
            for (const QJsonValue &v : o.value("projects").toArray())
                l << v.toString();
            return l.join(", "); }, 200},
        {QObject::tr("Fingerprint"), [](const QJsonObject &o) { return S(o, "fingerprint").left(16); }, 160, false, nullptr, true},
    });
    p->setActivate([p, path](const QJsonObject &o) { Ui::editResource(p, "certificate " + S(o, "name"), path(o)); });
    p->addHeaderButton(QObject::tr("Add client"), "plus", "primary", [p] {
        FormDialog d(p, QObject::tr("Add trusted client"), QObject::tr("Generate token"));
        d.addNote(QObject::tr("Generates a one-time token. On the other machine run "
                              "<code>incus remote add &lt;name&gt; &lt;token&gt;</code>."));
        d.addText("name", QObject::tr("Client name"));
        d.addCheck("restricted", QObject::tr("Restrict to selected projects"));
        d.addText("projects", QObject::tr("Projects"), incus()->project(), QObject::tr("comma separated"));
        d.setValidator([&d] { return d.text("name").trimmed().isEmpty() ? QObject::tr("A name is required.") : QString(); });
        if (d.exec() != QDialog::Accepted)
            return;
        QJsonArray projects;
        if (d.checked("restricted"))
            for (const QString &s : d.text("projects").split(',', Qt::SkipEmptyParts))
                projects.append(s.trimmed());
        const QString name = d.text("name").trimmed();
        incus()->send("POST", "/1.0/certificates",
                      QJsonObject{{"name", name}, {"type", "client"}, {"token", true},
                                  {"restricted", d.checked("restricted")}, {"projects", projects}},
                      p, [p, name](const Result &r) {
            if (!r.ok) {
                incus()->notify(QObject::tr("Could not create token: %1").arg(r.error), IncusClient::Error);
                return;
            }
            const QJsonObject m = r.operation.value("metadata").toObject();
            const QJsonObject token{{"client_name", name}, {"fingerprint", S(m, "fingerprint")},
                                    {"addresses", m.value("addresses")}, {"secret", S(m, "secret")},
                                    {"expires_at", m.value("expiresAt").toString("0001-01-01T00:00:00Z")}};
            const QString encoded = QString::fromLatin1(QJsonDocument(token).toJson(QJsonDocument::Compact).toBase64());
            QApplication::clipboard()->setText(encoded);
            Ui::showText(p, QObject::tr("Token for %1 (copied to clipboard)").arg(name),
                         QStringLiteral("incus remote add %1 %2\n").arg(incus()->env().value("server_name").toString("myserver"), encoded));
        });
    });
    p->addAction(editAction("certificate", path, p));
    p->addAction(deleteAction("certificate", path, p));
    return p;
}

ResourcePage *clusterMembers()
{
    auto *p = new ResourcePage(QObject::tr("Cluster members"));
    p->setNoun("member", "members");
    p->setEndpoint("/1.0/cluster/members?recursion=1");
    p->setEvents({"cluster-"});
    p->setKey([](const QJsonObject &o) { return S(o, "server_name"); });
    auto name = [](const QJsonObject &o) { return S(o, "server_name"); };
    auto path = [name](const QJsonObject &o) { return "/1.0/cluster/members/" + enc(name(o)); };
    p->setColumns({
        {QObject::tr("Name"), name, 200},
        {QObject::tr("URL"), [](const QJsonObject &o) { return S(o, "url"); }, 240, false, nullptr, true},
        {QObject::tr("Roles"), [](const QJsonObject &o) {
            QStringList l;
            for (const QJsonValue &v : o.value("roles").toArray())
                l << v.toString();
            return l.join(", "); }, 200},
        {QObject::tr("Architecture"), [](const QJsonObject &o) { return S(o, "architecture"); }, 110},
        {QObject::tr("Status"), [](const QJsonObject &o) { return S(o, "status"); }, 120, true},
        {QObject::tr("Message"), [](const QJsonObject &o) { return S(o, "message"); }},
    });
    p->setActivate([p, path, name](const QJsonObject &o) { Ui::editResource(p, "member " + name(o), path(o)); });
    p->addAction({QObject::tr("Edit YAML"), "code", [p, path, name](const Rows &r) {
        Ui::editResource(p, "member " + name(r.first()), path(r.first())); }, nullptr, true});
    p->addAction({QObject::tr("Evacuate"), "upload", [p, path, name](const Rows &r) {
        if (Ui::confirm(p, QObject::tr("Evacuate member"), QObject::tr("Move or stop all instances on <b>%1</b>?").arg(name(r.first())),
                        QObject::tr("Evacuate")))
            incus()->run(QObject::tr("Evacuate %1").arg(name(r.first())), "POST", path(r.first()) + "/state",
                         QJsonObject{{"action", "evacuate"}});
    }, [](const QJsonObject &o) { return S(o, "status") != "Evacuated"; }, true});
    p->addAction({QObject::tr("Restore"), "restore", [path, name](const Rows &r) {
        incus()->run(QObject::tr("Restore %1").arg(name(r.first())), "POST", path(r.first()) + "/state",
                     QJsonObject{{"action", "restore"}});
    }, [](const QJsonObject &o) { return S(o, "status") == "Evacuated"; }, true});
    RowAction del{QObject::tr("Remove from cluster"), "trash", [p, path, name](const Rows &r) {
        if (Ui::confirm(p, QObject::tr("Remove member"), QObject::tr("Remove <b>%1</b> from the cluster?").arg(name(r.first())),
                        QObject::tr("Remove")))
            incus()->run(QObject::tr("Remove %1").arg(name(r.first())), "DELETE", path(r.first()));
    }, nullptr, true};
    del.danger = del.separatorBefore = true;
    p->addAction(del);
    return p;
}

// ---------------------------------------------------------------- Server

namespace {
class ServerPage : public QWidget {
public:
    ServerPage()
    {
        setObjectName("page");
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        outer->addWidget(scroll);
        auto *body = new QWidget;
        scroll->setWidget(body);
        auto *v = new QVBoxLayout(body);
        v->setContentsMargins(28, 22, 28, 22);
        v->setSpacing(14);

        auto *head = new QHBoxLayout;
        auto *titles = new QVBoxLayout;
        titles->setSpacing(1);
        titles->addWidget(Ui::label(tr("Server"), "pageTitle"));
        m_subtitle = Ui::label({}, "pageSubtitle");
        titles->addWidget(m_subtitle);
        head->addLayout(titles);
        head->addStretch();
        auto *edit = Ui::button(tr("Edit configuration"), "code");
        connect(edit, &QPushButton::clicked, this, [this] { editConfig(); });
        head->addWidget(edit);
        auto *reload = Ui::button({}, "refresh", "flat");
        connect(reload, &QPushButton::clicked, this, [this] { reloadAll(); });
        head->addWidget(reload);
        v->addLayout(head);

        m_grid = new QGridLayout;
        m_grid->setSpacing(14);
        v->addLayout(m_grid);
        v->addStretch();
        connect(incus(), &IncusClient::connectionChanged, this, [this] { m_dirty = true; if (isVisible()) reloadAll(); });
    }

protected:
    void showEvent(QShowEvent *) override
    {
        if (m_dirty)
            reloadAll();
    }

private:
    QWidget *infoCard(const QString &title, const QList<QPair<QString, QString>> &rows)
    {
        auto *g = new QGridLayout;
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
        return Ui::card(g);
    }

    static QString list(const QJsonValue &v)
    {
        QStringList l;
        for (const QJsonValue &e : v.toArray())
            l << e.toString();
        return l.join(", ");
    }

    void reloadAll()
    {
        m_dirty = false;
        incus()->get("/1.0", this, [this](const Result &r) {
            m_server = r.obj();
            incus()->get("/1.0/resources", this, [this](const Result &res) {
                m_resources = res.obj();
                rebuild();
            });
        });
    }

    void rebuild()
    {
        while (QLayoutItem *item = m_grid->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        const QJsonObject e = m_server.value("environment").toObject();
        m_subtitle->setText(tr("%1 · Incus %2").arg(incus()->endpoint().describe(), S(e, "server_version")));

        m_grid->addWidget(infoCard(tr("Incus"), {
            {tr("Server name"), S(e, "server_name")},
            {tr("Version"), S(e, "server_version")},
            {tr("API"), tr("%1 (%2), %3 extensions").arg(S(m_server, "api_version"), S(m_server, "api_status"))
                            .arg(m_server.value("api_extensions").toArray().size())},
            {tr("Access"), S(m_server, "auth") + (incus()->endpoint().kind == Endpoint::Bridge ? tr(" (administrator)") : QString())},
            {tr("Clustered"), e.value("server_clustered").toBool() ? tr("Yes") : tr("No")},
            {tr("Addresses"), list(e.value("addresses"))},
            {tr("Instance drivers"), S(e, "driver") + "  " + S(e, "driver_version")},
            {tr("Storage"), S(e, "storage") + "  " + S(e, "storage_version")},
            {tr("Firewall"), S(e, "firewall")},
        }), 0, 0);

        m_grid->addWidget(infoCard(tr("Host"), {
            {tr("Operating system"), S(e, "os_name") + ' ' + S(e, "os_version")},
            {tr("Kernel"), S(e, "kernel") + ' ' + S(e, "kernel_version")},
            {tr("Architecture"), S(e, "kernel_architecture")},
            {tr("Project"), S(e, "project")},
            {tr("PID"), e.contains("server_pid") ? QString::number(e.value("server_pid").toInt()) : QString()},
        }), 0, 1);

        if (!m_resources.isEmpty()) {
            const QJsonObject cpu = m_resources.value("cpu").toObject();
            const QJsonObject mem = m_resources.value("memory").toObject();
            QStringList models;
            int cores = 0;
            for (const QJsonValue &s : cpu.value("sockets").toArray()) {
                models << S(s.toObject(), "name");
                cores += s.toObject().value("cores").toArray().size();
            }
            models.removeDuplicates();
            QStringList gpus;
            for (const QJsonValue &g : m_resources.value("gpu").toObject().value("cards").toArray())
                gpus << (S(g.toObject(), "product").isEmpty() ? S(g.toObject(), "vendor") : S(g.toObject(), "product"));
            const QJsonObject sys = m_resources.value("system").toObject();
            m_grid->addWidget(infoCard(tr("Hardware"), {
                {tr("System"), (S(sys, "vendor") + ' ' + S(sys, "product")).trimmed()},
                {tr("Processor"), models.join(", ")},
                {tr("Cores / threads"), tr("%1 / %2").arg(cores).arg(cpu.value("total").toInt())},
                {tr("Memory"), tr("%1 used of %2").arg(Util::bytes(mem.value("used").toDouble()), Util::bytes(mem.value("total").toDouble()))},
                {tr("Graphics"), gpus.join("\n")},
            }), 1, 0);

            QList<QPair<QString, QString>> disks;
            for (const QJsonValue &d : m_resources.value("storage").toObject().value("disks").toArray()) {
                const QJsonObject o = d.toObject();
                disks.append({S(o, "id"), tr("%1 · %2 · %3").arg(S(o, "model").trimmed().isEmpty() ? S(o, "type") : S(o, "model").trimmed(),
                                                               Util::bytes(o.value("size").toDouble()), S(o, "type"))});
            }
            QList<QPair<QString, QString>> nics;
            for (const QJsonValue &c : m_resources.value("network").toObject().value("cards").toArray()) {
                const QJsonObject o = c.toObject();
                QStringList ports;
                for (const QJsonValue &pt : o.value("ports").toArray())
                    ports << S(pt.toObject(), "id");
                QString what = (S(o, "vendor") + ' ' + S(o, "product")).trimmed();
                if (what.isEmpty())
                    what = S(o, "driver");
                if (!what.isEmpty())
                    nics.append({ports.join(", ").isEmpty() ? S(o, "pci_address") : ports.join(", "), what});
            }
            if (!disks.isEmpty())
                m_grid->addWidget(infoCard(tr("Disks"), disks), 1, 1);
            if (!nics.isEmpty())
                m_grid->addWidget(infoCard(tr("Network adapters"), nics), 2, 0);
        }
        const QJsonObject cfg = m_server.value("config").toObject();
        QList<QPair<QString, QString>> rows;
        for (auto it = cfg.begin(); it != cfg.end(); ++it)
            rows.append({it.key(), it.value().toString()});
        if (rows.isEmpty())
            rows.append({tr("No server options are set"), tr("defaults in use")});
        m_grid->addWidget(infoCard(tr("Configuration"), rows), 2, 1);
        m_grid->setColumnStretch(0, 1);
        m_grid->setColumnStretch(1, 1);
    }

    void editConfig()
    {
        auto *d = new YamlDialog(this, tr("Edit server configuration"),
                                 Yaml::dump(QJsonObject{{"config", m_server.value("config").toObject()}}),
                                 [this](const QJsonValue &value, YamlDialog::Done done) {
            incus()->run(tr("Save server configuration"), "PUT", "/1.0", value, this, [this, done](const Result &r) {
                done(r.ok ? QString() : r.error);
                if (r.ok)
                    reloadAll();
            });
        });
        d->setNote(tr("Server-wide options such as core.https_address. See the Incus documentation for all keys."));
        d->open();
    }

    QLabel *m_subtitle;
    QGridLayout *m_grid;
    QJsonObject m_server, m_resources;
    bool m_dirty = true;
};
} // namespace

QWidget *server() { return new ServerPage; }

} // namespace Pages
