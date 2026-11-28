#include "ConfigEditor.h"

#include "Theme.h"
#include "Widgets.h"
#include "core/IncusClient.h"
#include "core/Util.h"
#include "core/Yaml.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QJsonArray>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

struct OptionDoc {
    QString key, shortdesc, longdesc, type, def, condition;
    bool required = false;
    bool pattern() const { return key.contains('*'); }
    QString prefix() const { return key.left(key.indexOf('*')); }
};

namespace {

// ---------------------------------------------------------------- server documentation

QHash<QString, QList<OptionDoc>> g_instanceDocs, g_deviceDocs; // group -> options
bool g_docsLoaded = false;

QString plain(QString s)
{
    s.remove('`');
    return s.trimmed();
}

QList<OptionDoc> parseGroup(const QJsonObject &group)
{
    QList<OptionDoc> out;
    for (const QJsonValue &k : group.value("keys").toArray()) {
        const QJsonObject ko = k.toObject();
        for (auto it = ko.begin(); it != ko.end(); ++it) {
            const QJsonObject o = it.value().toObject();
            OptionDoc d;
            d.key = it.key();
            d.shortdesc = plain(o.value("shortdesc").toString());
            d.longdesc = o.value("longdesc").toString();
            d.type = o.value("type").toString();
            d.def = plain(o.contains("defaultdesc") ? o.value("defaultdesc").toString() : o.value("default").toString());
            if (d.def == "-")
                d.def.clear();
            d.condition = o.value("condition").toString();
            d.required = o.value("required").toString().startsWith("yes");
            out << d;
        }
    }
    return out;
}

void ensureDocs(QObject *ctx, std::function<void()> ready)
{
    if (g_docsLoaded) {
        ready();
        return;
    }
    incus()->get("/1.0/metadata/configuration", ctx, [ready](const Result &r) {
        if (r.ok && !g_docsLoaded) {
            const QJsonObject configs = r.obj().value("configs").toObject();
            const QJsonObject inst = configs.value("instance").toObject();
            for (auto it = inst.begin(); it != inst.end(); ++it)
                g_instanceDocs.insert(it.key(), parseGroup(it.value().toObject()));
            const QJsonObject dev = configs.value("devices").toObject();
            for (auto it = dev.begin(); it != dev.end(); ++it)
                g_deviceDocs.insert(it.key(), parseGroup(it.value().toObject()));
            g_docsLoaded = true;
        }
        ready();
    });
}

bool hidden(const QString &key) { return key.startsWith("volatile.") || key.startsWith("image."); }

bool multiline(const QString &key, const QString &type, const QString &value)
{
    return key.startsWith("cloud-init.") || key.startsWith("raw.") || type == "blob" || value.contains('\n')
        || key == "user.user-data" || key == "user.vendor-data" || key == "user.network-config";
}

struct Section { const char *id, *title; QStringList groups; };
const QList<Section> &sections()
{
    static const QList<Section> s = {
        {"resource-limits", "Resource limits", {"resource-limits"}},
        {"security", "Security policies", {"security"}},
        {"snapshots", "Snapshots", {"snapshots"}},
        {"migration", "Migration", {"migration"}},
        {"boot", "Boot", {"boot"}},
        {"cloud-init", "Cloud init", {"cloud-init"}},
        {"advanced", "Advanced", {"miscellaneous", "nvidia", "raw", "oci"}},
    };
    return s;
}

QString deviceCategory(const QString &type)
{
    if (type == "disk" || type == "nic" || type == "gpu" || type == "proxy")
        return type;
    return QStringLiteral("other");
}

QString categoryNoun(const QString &category)
{
    if (category == "disk") return QObject::tr("disk");
    if (category == "nic") return QObject::tr("network interface");
    if (category == "gpu") return QObject::tr("GPU");
    if (category == "proxy") return QObject::tr("proxy");
    return QObject::tr("device");
}

QLabel *wrapped(const QString &text, const char *name)
{
    auto *l = Ui::label(text, name);
    l->setWordWrap(true);
    return l;
}

// ---------------------------------------------------------------- device dialog

class DeviceDialog : public QDialog {
public:
    DeviceDialog(QWidget *parent, const QString &name, const QJsonObject &device, const QString &category,
                 const QStringList &taken)
        : QDialog(parent), m_category(category), m_isNew(name.isEmpty()), m_taken(taken)
    {
        setWindowTitle(m_isNew ? tr("Attach %1").arg(categoryNoun(category)) : tr("Device %1").arg(name));
        resize(720, 680);
        for (auto it = device.begin(); it != device.end(); ++it)
            m_values.insert(it.key(), it.value().toString());

        auto *v = new QVBoxLayout(this);
        v->setContentsMargins(22, 20, 22, 18);
        v->setSpacing(12);
        auto *t = Ui::label(windowTitle(), "dialogTitle");
        v->addWidget(t);

        auto *form = new QFormLayout;
        form->setHorizontalSpacing(16);
        form->setVerticalSpacing(10);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        m_name = new QLineEdit(name);
        m_name->setEnabled(m_isNew);
        m_name->setPlaceholderText(category == "nic" ? "eth1" : category == "disk" ? "data" : category + "0");
        form->addRow(tr("Device name"), m_name);

        m_kind = new QComboBox;
        const QString type = device.value("type").toString();
        if (category == "nic") {
            m_kind->addItems({"bridged", "ovn", "macvlan", "sriov", "physical", "ipvlan", "p2p", "routed"});
            m_kind->setCurrentText(m_values.value("nictype", "bridged"));
            form->addRow(tr("NIC type"), m_kind);
        } else if (category == "gpu") {
            m_kind->addItems({"physical", "mdev", "mig", "sriov", "native-context"});
            m_kind->setCurrentText(m_values.value("gputype", "physical"));
            form->addRow(tr("GPU type"), m_kind);
        } else if (category == "other") {
            m_kind->addItems({"usb", "pci", "tpm", "unix-char", "unix-block", "unix-hotplug", "infiniband"});
            if (!type.isEmpty())
                m_kind->setCurrentText(type);
            m_kind->setEnabled(m_isNew);
            form->addRow(tr("Device type"), m_kind);
        } else {
            m_kind->hide();
        }
        v->addLayout(form);

        auto *head = new QHBoxLayout;
        head->addWidget(Ui::label(tr("Options"), "sectionTitle"));
        head->addWidget(Ui::label(tr("Leave an option empty to use its default."), "muted"));
        head->addStretch();
        m_filter = new QLineEdit;
        m_filter->setPlaceholderText(tr("Find option"));
        m_filter->setClearButtonEnabled(true);
        m_filter->setFixedWidth(200);
        head->addWidget(m_filter);
        v->addLayout(head);

        m_scroll = new QScrollArea;
        m_scroll->setWidgetResizable(true);
        m_scroll->setObjectName("formScroll");
        v->addWidget(m_scroll, 1);

        m_error = Ui::label({}, "errorBanner");
        m_error->setWordWrap(true);
        m_error->hide();
        v->addWidget(m_error);
        auto *row = new QHBoxLayout;
        row->addStretch();
        auto *cancel = Ui::button(tr("Cancel"));
        auto *ok = Ui::button(m_isNew ? tr("Attach") : tr("Apply"), {}, "primary");
        ok->setDefault(true);
        row->addWidget(cancel);
        row->addWidget(ok);
        v->addLayout(row);

        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        connect(ok, &QPushButton::clicked, this, [this] { tryAccept(); });
        connect(m_kind, &QComboBox::currentTextChanged, this, [this] { collect(); buildRows(); });
        connect(m_filter, &QLineEdit::textChanged, this, [this] { collect(); buildRows(); });

        // Offer the server's networks and pools where a device refers to one.
        incus()->get("/1.0/networks?recursion=1", this, [this](const Result &r) {
            for (const QJsonValue &n : r.arr()) {
                const QJsonObject o = n.toObject();
                if (o.value("managed").toBool())
                    m_networks << o.value("name").toString();
                m_networkTypes.insert(o.value("name").toString(), o.value("type").toString());
            }
            // A NIC attached to a managed network takes its kind from that network.
            if (m_category == "nic" && !m_values.contains("nictype") && m_values.contains("network")) {
                const QString nt = m_networkTypes.value(m_values.value("network"));
                if (m_kind->findText(nt) >= 0)
                    m_kind->setCurrentText(nt);
            }
            collect();
            buildRows();
        });
        incus()->get("/1.0/storage-pools", this, [this](const Result &r) {
            for (const QJsonValue &p : r.arr())
                m_pools << Util::lastSegment(p.toString());
            collect();
            buildRows();
        });
        ensureDocs(this, [this] { buildRows(); });
    }

    QString name() const { return m_name->text().trimmed(); }

    QJsonObject device() const
    {
        QJsonObject d;
        for (auto it = m_values.begin(); it != m_values.end(); ++it)
            if (!it.value().isEmpty() && it.key() != "type" && it.key() != "nictype" && it.key() != "gputype")
                d.insert(it.key(), it.value());
        if (m_category == "nic") {
            d.insert("type", "nic");
            if (!d.contains("network")) // a managed network implies the NIC type
                d.insert("nictype", m_kind->currentText());
        } else if (m_category == "gpu") {
            d.insert("type", "gpu");
            d.insert("gputype", m_kind->currentText());
        } else if (m_category == "other") {
            d.insert("type", m_kind->currentText());
        } else {
            d.insert("type", m_category);
        }
        return d;
    }

private:
    QString group() const
    {
        if (m_category == "nic")
            return "nic_" + m_kind->currentText();
        if (m_category == "gpu")
            return "gpu_" + m_kind->currentText().replace('-', '_');
        if (m_category == "other") {
            const QString k = m_kind->currentText();
            return k == "unix-char" || k == "unix-block" ? QStringLiteral("unix-char-block") : k;
        }
        return m_category;
    }

    void collect()
    {
        for (auto it = m_editors.begin(); it != m_editors.end(); ++it) {
            QString value;
            if (auto *e = qobject_cast<QLineEdit *>(it.value()))
                value = e->text();
            else if (auto *c = qobject_cast<QComboBox *>(it.value()))
                value = c->isEditable() ? c->currentText() : c->currentData().toString();
            if (value.isEmpty())
                m_values.remove(it.key());
            else
                m_values.insert(it.key(), value);
        }
    }

    void buildRows()
    {
        m_editors.clear();
        auto *body = new QWidget;
        auto *v = new QVBoxLayout(body);
        v->setContentsMargins(0, 0, 8, 0);
        v->setSpacing(0);

        QList<OptionDoc> docs = g_deviceDocs.value(group());
        // Properties already on the device that this type does not document still need a row.
        QSet<QString> known;
        for (const OptionDoc &d : std::as_const(docs))
            known << d.key;
        for (auto it = m_values.begin(); it != m_values.end(); ++it)
            if (!known.contains(it.key()) && it.key() != "type" && it.key() != "nictype" && it.key() != "gputype")
                docs.append(OptionDoc{it.key(), {}, {}, {}, {}, {}, false});
        // The options that define what the device is come first, then whatever is already set.
        static const QStringList primary = {"network", "parent", "pool", "source", "path", "listen", "connect",
                                            "size", "vendorid", "productid", "address", "pci", "id"};
        auto rank = [this](const OptionDoc &d) {
            const int p = primary.indexOf(d.key);
            if (p >= 0)
                return p;
            return d.required ? 100 : m_values.contains(d.key) ? 101 : 102;
        };
        std::stable_sort(docs.begin(), docs.end(),
                         [&rank](const OptionDoc &a, const OptionDoc &b) { return rank(a) < rank(b); });

        const QString needle = m_filter->text().trimmed().toLower();
        for (const OptionDoc &d : std::as_const(docs)) {
            if (d.key == "nictype" || d.key == "gputype" || d.key == "type")
                continue;
            if (!needle.isEmpty() && !d.key.toLower().contains(needle) && !d.shortdesc.toLower().contains(needle))
                continue;
            auto *row = new QFrame;
            row->setObjectName("optRow");
            auto *h = new QHBoxLayout(row);
            h->setContentsMargins(0, 10, 0, 10);
            h->setSpacing(18);
            auto *left = new QVBoxLayout;
            left->setSpacing(2);
            left->addWidget(Ui::label(d.key + (d.required ? tr("  ·  required") : QString()), "optKey"));
            if (!d.shortdesc.isEmpty())
                left->addWidget(wrapped(d.shortdesc, "optDesc"));
            auto *leftHost = new QWidget;
            leftHost->setLayout(left);
            leftHost->setFixedWidth(330);
            leftHost->setToolTip(d.longdesc.trimmed());
            h->addWidget(leftHost, 0, Qt::AlignTop);

            const QString value = m_values.value(d.key);
            QWidget *editor;
            if (d.type == "bool") {
                auto *c = new QComboBox;
                c->addItem(d.def.isEmpty() ? tr("Default") : tr("Default (%1)").arg(d.def), QString());
                c->addItem("true", "true");
                c->addItem("false", "false");
                c->setCurrentIndex(qMax(0, c->findData(value)));
                editor = c;
            } else if ((d.key == "network" && !m_networks.isEmpty()) || (d.key == "pool" && !m_pools.isEmpty())) {
                auto *c = new QComboBox;
                c->setEditable(true);
                c->addItem(QString());
                c->addItems(d.key == "network" ? m_networks : m_pools);
                c->setCurrentText(value);
                editor = c;
            } else {
                auto *e = new QLineEdit(value);
                e->setPlaceholderText(d.def.isEmpty() ? QString() : tr("default: %1").arg(d.def));
                editor = e;
            }
            m_editors.insert(d.key, editor);
            h->addWidget(editor, 1, Qt::AlignTop);
            v->addWidget(row);
        }
        if (docs.isEmpty())
            v->addWidget(Ui::label(tr("Loading options…"), "muted"));
        v->addStretch();
        const int scroll = m_scroll->verticalScrollBar()->value();
        if (QWidget *old = m_scroll->takeWidget())
            old->deleteLater();
        m_scroll->setWidget(body);
        m_scroll->verticalScrollBar()->setValue(scroll);
    }

    void tryAccept()
    {
        collect();
        QString err;
        if (name().isEmpty())
            err = tr("Give the device a name.");
        else if (m_isNew && m_taken.contains(name()))
            err = tr("There is already a device named “%1”.").arg(name());
        if (!err.isEmpty()) {
            m_error->setText(err);
            m_error->show();
            return;
        }
        accept();
    }

    QString m_category;
    bool m_isNew;
    QStringList m_taken, m_networks, m_pools;
    QHash<QString, QString> m_networkTypes;
    QMap<QString, QString> m_values;
    QHash<QString, QWidget *> m_editors;
    QLineEdit *m_name, *m_filter;
    QComboBox *m_kind;
    QScrollArea *m_scroll;
    QLabel *m_error;
};

} // namespace

// ================================================================ ConfigEditor

ConfigEditor::ConfigEditor(Kind kind, const QString &apiPath, QWidget *parent)
    : QWidget(parent), m_kind(kind), m_path(apiPath)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 16, 0, 0);
    outer->setSpacing(0);
    auto *h = new QHBoxLayout;
    h->setSpacing(24);
    outer->addLayout(h, 1);

    auto *left = new QVBoxLayout;
    left->setSpacing(10);
    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Search all options"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::icon("search", Theme::c().faint, 15), QLineEdit::LeadingPosition);
    left->addWidget(m_search);
    m_nav = new QTreeWidget;
    m_nav->setObjectName("subnav");
    m_nav->setHeaderHidden(true);
    m_nav->setColumnCount(2);
    m_nav->setIndentation(0);
    m_nav->setRootIsDecorated(false);
    m_nav->setFocusPolicy(Qt::NoFocus);
    m_nav->header()->setStretchLastSection(false);
    m_nav->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_nav->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_nav->setCursor(Qt::PointingHandCursor);
    left->addWidget(m_nav, 1);
    m_yamlToggle = new QCheckBox(tr("YAML configuration"));
    m_yamlToggle->setObjectName("switch");
    left->addWidget(m_yamlToggle);
    auto *leftHost = new QWidget;
    leftHost->setLayout(left);
    leftHost->setFixedWidth(232);
    left->setContentsMargins(0, 0, 0, 12);
    h->addWidget(leftHost);

    m_stack = new QStackedWidget;
    m_scroll = new QScrollArea;
    m_scroll->setWidgetResizable(true);
    m_scroll->setObjectName("formScroll");
    m_stack->addWidget(m_scroll);
    m_yaml = new QPlainTextEdit;
    m_yaml->setFont(Theme::mono());
    m_yaml->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_yaml->setTabStopDistance(QFontMetricsF(m_yaml->font()).horizontalAdvance(' ') * 2);
    Ui::highlightYaml(m_yaml->document());
    m_stack->addWidget(m_yaml);
    h->addWidget(m_stack, 1);

    m_saveBar = new QFrame;
    m_saveBar->setObjectName("saveBar");
    auto *sb = new QHBoxLayout(m_saveBar);
    sb->setContentsMargins(0, 12, 0, 0);
    m_saveLabel = Ui::label({}, "muted");
    m_saveLabel->setWordWrap(true);
    sb->addWidget(m_saveLabel, 1);
    m_cancelButton = Ui::button(tr("Discard"));
    m_saveButton = Ui::button(tr("Save changes"), {}, "primary");
    sb->addWidget(m_cancelButton);
    sb->addWidget(m_saveButton);
    outer->addWidget(m_saveBar);

    buildNav();
    connect(m_nav, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *it) {
        if (!it)
            return;
        QString id = it->data(0, Qt::UserRole).toString();
        if (id == "devices") { // the group header opens its first child
            m_nav->setCurrentItem(it->child(0));
            return;
        }
        m_section = id;
        if (!m_search->text().isEmpty()) {
            QSignalBlocker b(m_search);
            m_search->clear();
        }
        m_scroll->verticalScrollBar()->setValue(0);
        scheduleRebuild();
    });
    connect(m_search, &QLineEdit::textChanged, this, [this] { scheduleRebuild(); });
    connect(m_yamlToggle, &QCheckBox::toggled, this, [this](bool on) { setYamlMode(on); });
    connect(m_yaml, &QPlainTextEdit::textChanged, this, [this] { updateSaveBar(); });
    connect(m_saveButton, &QPushButton::clicked, this, [this] { save(); });
    connect(m_cancelButton, &QPushButton::clicked, this, [this] { revert(); });
    connect(incus(), &IncusClient::lifecycle, this, [this](const QString &action) {
        if (action.startsWith("profile-") && m_kind == Instance && isVisible())
            reload();
    });
    updateSaveBar();
}

void ConfigEditor::buildNav()
{
    auto add = [this](QTreeWidgetItem *parent, const QString &id, const QString &title) {
        auto *it = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_nav);
        it->setText(0, title);
        it->setData(0, Qt::UserRole, id);
        it->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        return it;
    };
    auto *main = add(nullptr, "main", tr("Main configuration"));
    auto *devices = add(nullptr, "devices", tr("Devices"));
    const QString indent = QStringLiteral("     ");
    add(devices, "dev:disk", indent + tr("Disk"));
    add(devices, "dev:nic", indent + tr("Network"));
    add(devices, "dev:gpu", indent + tr("GPU"));
    add(devices, "dev:proxy", indent + tr("Proxy"));
    add(devices, "dev:other", indent + tr("Other"));
    devices->setExpanded(true);
    for (const Section &s : sections())
        add(nullptr, s.id, tr(s.title));
    add(nullptr, "user", tr("User properties"));
    m_nav->setCurrentItem(main);
}

void ConfigEditor::openSection(const QString &id)
{
    QTreeWidgetItemIterator it(m_nav);
    for (; *it; ++it)
        if ((*it)->data(0, Qt::UserRole).toString() == id)
            m_nav->setCurrentItem(*it);
}

void ConfigEditor::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    reload();
}

void ConfigEditor::reload()
{
    ensureDocs(this, [this] { scheduleRebuild(); });
    if (m_kind == Instance) {
        incus()->get("/1.0/profiles?recursion=1", this, [this](const Result &r) {
            m_profileData.clear();
            for (const QJsonValue &p : r.arr())
                m_profileData.insert(p.toObject().value("name").toString(), p.toObject());
            scheduleRebuild();
        });
    } else {
        incus()->get(m_path, this, [this](const Result &r) {
            if (r.ok)
                setObject(r.obj());
            else
                m_saveLabel->setText(tr("Could not load: %1").arg(r.error));
        });
    }
}

void ConfigEditor::setObject(const QJsonObject &object)
{
    if (m_loaded && isDirty()) {
        return; // never clobber edits in progress
    }
    m_obj = object;
    loadFromObject();
}

QJsonObject ConfigEditor::serverConfig() const
{
    QJsonObject out;
    const QJsonObject cfg = m_obj.value("config").toObject();
    for (auto it = cfg.begin(); it != cfg.end(); ++it)
        if (!hidden(it.key()))
            out.insert(it.key(), it.value());
    return out;
}

void ConfigEditor::loadFromObject()
{
    m_loaded = true;
    m_config = serverConfig();
    m_devices = m_obj.value("devices").toObject();
    m_description = m_obj.value("description").toString();
    m_profiles.clear();
    for (const QJsonValue &p : m_obj.value("profiles").toArray())
        m_profiles << p.toString();
    if (m_yamlToggle->isChecked()) {
        QSignalBlocker b(m_yaml);
        m_yaml->setPlainText(Yaml::dump(staged()));
    }
    scheduleRebuild();
    updateSaveBar();
}

QJsonObject ConfigEditor::staged() const
{
    QJsonObject cfg;
    for (auto it = m_config.begin(); it != m_config.end(); ++it)
        if (!it.value().toString().isEmpty()) // an empty value means "not set" to Incus
            cfg.insert(it.key(), it.value());
    QJsonObject o{{"description", m_description}, {"config", cfg}, {"devices", m_devices}};
    if (m_kind == Instance)
        o.insert("profiles", QJsonArray::fromStringList(m_profiles));
    return o;
}

int ConfigEditor::changeCount() const
{
    if (!m_loaded)
        return 0;
    int n = 0;
    const QJsonObject before = serverConfig(), after = staged().value("config").toObject();
    for (auto it = after.begin(); it != after.end(); ++it)
        n += before.value(it.key()) != it.value();
    for (auto it = before.begin(); it != before.end(); ++it)
        n += !after.contains(it.key());
    const QJsonObject devBefore = m_obj.value("devices").toObject();
    for (auto it = m_devices.begin(); it != m_devices.end(); ++it)
        n += devBefore.value(it.key()) != it.value();
    for (auto it = devBefore.begin(); it != devBefore.end(); ++it)
        n += !m_devices.contains(it.key());
    n += m_description != m_obj.value("description").toString();
    if (m_kind == Instance) {
        QStringList profiles;
        for (const QJsonValue &p : m_obj.value("profiles").toArray())
            profiles << p.toString();
        n += profiles != m_profiles;
    }
    return n;
}

void ConfigEditor::updateSaveBar()
{
    int n = changeCount();
    bool yamlEdited = false;
    if (m_yamlToggle->isChecked() && m_loaded) {
        yamlEdited = m_yaml->toPlainText() != Yaml::dump(staged());
        n += yamlEdited;
    }
    const bool dirty = n > 0;
    m_saveButton->setEnabled(dirty && !m_busy);
    m_cancelButton->setEnabled(dirty && !m_busy);
    m_saveBar->setProperty("dirty", dirty);
    if (!m_saveLabel->property("error").toBool() || !dirty)
        m_saveLabel->setText(!dirty ? tr("No unsaved changes")
                             : yamlEdited ? tr("Unsaved YAML edits")
                             : n == 1 ? tr("1 unsaved change") : tr("%1 unsaved changes").arg(n));
    if (!dirty)
        m_saveLabel->setProperty("error", false);
    m_saveLabel->setStyleSheet(m_saveLabel->property("error").toBool()
                                   ? QStringLiteral("color: %1;").arg(Theme::c().red.name()) : QString());

    // Per-section count of what this object sets itself.
    if (!g_docsLoaded)
        return;
    QHash<QString, int> counts;
    QHash<QString, QString> keySection;
    QList<QPair<QString, QString>> prefixes;
    for (const Section &s : sections())
        for (const QString &g : s.groups)
            for (const OptionDoc &d : g_instanceDocs.value(g)) {
                if (d.pattern())
                    prefixes.append({d.prefix(), s.id});
                else
                    keySection.insert(d.key, s.id);
            }
    const QJsonObject cfg = staged().value("config").toObject();
    for (auto it = cfg.begin(); it != cfg.end(); ++it) {
        QString sec = keySection.value(it.key());
        if (sec.isEmpty() && it.key().startsWith("user."))
            sec = "user";
        if (sec.isEmpty())
            for (const auto &p : std::as_const(prefixes))
                if (it.key().startsWith(p.first))
                    sec = p.second;
        counts[sec.isEmpty() ? QStringLiteral("advanced") : sec]++;
    }
    for (auto it = m_devices.begin(); it != m_devices.end(); ++it)
        counts["dev:" + deviceCategory(it.value().toObject().value("type").toString())]++;
    QTreeWidgetItemIterator it(m_nav);
    for (; *it; ++it) {
        const int c = counts.value((*it)->data(0, Qt::UserRole).toString());
        (*it)->setText(1, c ? QString::number(c) : QString());
        (*it)->setForeground(1, Theme::c().accentText);
        (*it)->setToolTip(0, c ? tr("%1 set on this %2").arg(c).arg(m_kind == Instance ? tr("instance") : tr("profile")) : QString());
    }
}

void ConfigEditor::scheduleRebuild()
{
    if (m_rebuildQueued)
        return;
    m_rebuildQueued = true;
    QTimer::singleShot(0, this, [this] {
        m_rebuildQueued = false;
        rebuild();
    });
}

void ConfigEditor::rebuild()
{
    if (!m_loaded)
        return;
    auto *body = new QWidget;
    auto *v = new QVBoxLayout(body);
    v->setContentsMargins(0, 0, 14, 16);
    v->setSpacing(0);
    const QString filter = m_search->text().trimmed().toLower();
    if (!filter.isEmpty()) {
        QStringList all;
        for (const Section &s : sections())
            all << s.groups;
        v->addWidget(Ui::label(tr("Options matching “%1”").arg(m_search->text().trimmed()), "sectionTitle"));
        v->addSpacing(6);
        buildOptions(v, all, filter);
    } else if (m_section == "main") {
        buildMain(v);
    } else if (m_section.startsWith("dev:")) {
        buildDevices(v, m_section.mid(4));
    } else if (m_section == "user") {
        buildUser(v);
    } else {
        for (const Section &s : sections())
            if (m_section == s.id)
                buildOptions(v, s.groups, {});
    }
    v->addStretch();
    const int scroll = m_scroll->verticalScrollBar()->value();
    if (QWidget *old = m_scroll->takeWidget())
        old->deleteLater();
    m_scroll->setWidget(body);
    m_scroll->verticalScrollBar()->setValue(scroll);
    updateSaveBar();
}

// ---------------------------------------------------------------- inheritance

bool ConfigEditor::applies(const OptionDoc &doc) const
{
    if (m_kind == Profile)
        return true;
    const bool vm = m_obj.value("type").toString() == "virtual-machine";
    const QString c = doc.condition.toLower();
    if (c == "virtual machine")
        return vm;
    if (c == "container" || c == "unprivileged container" || c == "oci container")
        return !vm;
    return true;
}

ConfigEditor::Inherited ConfigEditor::inherited(const QString &key) const
{
    Inherited in;
    for (const QString &p : m_profiles) { // later profiles win
        const QJsonObject cfg = m_profileData.value(p).value("config").toObject();
        if (cfg.contains(key)) {
            in.value = cfg.value(key).toString();
            in.profile = p;
            in.found = true;
        }
    }
    return in;
}

QJsonObject ConfigEditor::inheritedDevices(QHash<QString, QString> *sources) const
{
    QJsonObject out;
    for (const QString &p : m_profiles) {
        const QJsonObject devs = m_profileData.value(p).value("devices").toObject();
        for (auto it = devs.begin(); it != devs.end(); ++it) {
            out.insert(it.key(), it.value());
            if (sources)
                sources->insert(it.key(), p);
        }
    }
    return out;
}

// ---------------------------------------------------------------- sections

void ConfigEditor::buildMain(QVBoxLayout *v)
{
    v->setSpacing(8);
    v->addWidget(Ui::label(tr("Name"), "fieldLabel"));
    auto *name = new QLineEdit(m_obj.value("name").toString());
    name->setEnabled(false);
    v->addWidget(name);
    v->addWidget(Ui::label(m_kind == Instance ? tr("Rename the instance from the More menu while it is stopped.")
                                              : tr("Rename the profile from the profile list."), "optDesc"));
    v->addSpacing(14);
    v->addWidget(Ui::label(tr("Description"), "fieldLabel"));
    auto *desc = new QLineEdit(m_description);
    desc->setPlaceholderText(tr("Enter description"));
    connect(desc, &QLineEdit::textChanged, this, [this](const QString &t) {
        m_description = t;
        updateSaveBar();
    });
    v->addWidget(desc);
    if (m_kind != Instance)
        return;

    v->addSpacing(14);
    v->addWidget(Ui::label(tr("Profiles"), "fieldLabel"));
    QStringList all = m_profileData.keys();
    all.sort();
    for (int i = 0; i < m_profiles.size(); ++i) {
        auto *row = new QHBoxLayout;
        row->setSpacing(8);
        auto *combo = new QComboBox;
        combo->addItems(all);
        if (combo->findText(m_profiles[i]) < 0)
            combo->addItem(m_profiles[i]);
        combo->setCurrentText(m_profiles[i]);
        connect(combo, &QComboBox::currentTextChanged, this, [this, i](const QString &p) {
            if (m_profiles.contains(p)) { // a profile can only be applied once
                scheduleRebuild();
                return;
            }
            m_profiles[i] = p;
            scheduleRebuild();
        });
        row->addWidget(combo, 1);
        auto *up = Ui::button({}, "up", "flat");
        up->setToolTip(tr("Apply earlier (lower priority)"));
        up->setEnabled(i > 0);
        connect(up, &QPushButton::clicked, this, [this, i] { m_profiles.swapItemsAt(i, i - 1); scheduleRebuild(); });
        auto *down = Ui::button({}, "chevron", "flat");
        down->setToolTip(tr("Apply later (higher priority)"));
        down->setEnabled(i < m_profiles.size() - 1);
        connect(down, &QPushButton::clicked, this, [this, i] { m_profiles.swapItemsAt(i, i + 1); scheduleRebuild(); });
        auto *remove = Ui::button(tr("Remove"), "trash", "flat");
        connect(remove, &QPushButton::clicked, this, [this, i] { m_profiles.removeAt(i); scheduleRebuild(); });
        row->addWidget(up);
        row->addWidget(down);
        row->addWidget(remove);
        v->addLayout(row);
    }
    v->addWidget(wrapped(tr("Profiles store a set of configuration options, such as instance and device options. "
                            "Each profile overrides the settings specified in previous profiles."), "optDesc"));
    QStringList unused;
    for (const QString &p : std::as_const(all))
        if (!m_profiles.contains(p))
            unused << p;
    auto *add = Ui::button(tr("Add profile"), "plus");
    add->setEnabled(!unused.isEmpty());
    connect(add, &QPushButton::clicked, this, [this, unused] {
        m_profiles << unused.first();
        scheduleRebuild();
    });
    v->addSpacing(4);
    v->addWidget(add, 0, Qt::AlignLeft);
}

QWidget *ConfigEditor::optionRow(const OptionDoc &doc)
{
    const QString key = doc.key;
    const bool local = m_config.contains(key);
    const Inherited in = inherited(key);

    auto *row = new QFrame;
    row->setObjectName("optRow");
    auto *h = new QHBoxLayout(row);
    h->setContentsMargins(0, 12, 0, 12);
    h->setSpacing(20);

    auto *left = new QVBoxLayout;
    left->setSpacing(3);
    left->addWidget(Ui::label(key, "optKey"));
    QString desc = doc.shortdesc;
    if (m_kind == Profile && !doc.condition.isEmpty())
        desc += tr(" (%1 only)").arg(doc.condition);
    if (!desc.isEmpty())
        left->addWidget(wrapped(desc, "optDesc"));
    auto *leftHost = new QWidget;
    leftHost->setLayout(left);
    leftHost->setFixedWidth(340);
    leftHost->setToolTip(doc.longdesc.trimmed());
    h->addWidget(leftHost, 0, Qt::AlignTop);

    auto *right = new QVBoxLayout;
    right->setSpacing(4);
    h->addLayout(right, 1);

    // What this option falls back to when it is not set here.
    QString fallback, origin;
    if (in.found) {
        fallback = in.value;
        origin = tr("From profile %1").arg(in.profile);
    } else if (!doc.def.isEmpty()) {
        fallback = doc.def;
        origin = tr("Incus default");
    } else {
        fallback = QStringLiteral("–");
        origin = tr("Not set");
    }

    if (!local) {
        auto *line = new QHBoxLayout;
        line->setSpacing(10);
        auto *texts = new QVBoxLayout;
        texts->setSpacing(1);
        auto *value = wrapped(fallback.contains('\n') ? fallback.section('\n', 0, 0) + " …" : fallback, "inheritedValue");
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        texts->addWidget(value);
        texts->addWidget(Ui::label(origin, "optDesc"));
        texts->addStretch();
        line->addLayout(texts, 1);
        auto *override = Ui::button(in.found ? tr("Override") : tr("Set"), "edit", "flat");
        override->setToolTip(m_kind == Instance ? tr("Set this option on the instance itself")
                                                : tr("Set this option in the profile"));
        connect(override, &QPushButton::clicked, this, [this, key, in, doc] {
            // Start from the value in effect so the override is a visible, deliberate change.
            m_config.insert(key, in.found ? in.value : doc.type == "bool" ? QStringLiteral("true") : QString());
            m_focusKey = key;
            scheduleRebuild();
        });
        line->addWidget(override, 0, Qt::AlignTop);
        right->addLayout(line);
        return row;
    }

    const QString current = m_config.value(key).toString();
    auto *line = new QHBoxLayout;
    line->setSpacing(8);
    QWidget *editor;
    if (doc.type == "bool" && (current == "true" || current == "false" || current.isEmpty())) {
        auto *c = new QComboBox;
        c->addItems({"true", "false"});
        c->setCurrentText(current.isEmpty() ? "true" : current);
        connect(c, &QComboBox::currentTextChanged, this, [this, key](const QString &t) {
            m_config.insert(key, t);
            updateSaveBar();
        });
        if (current.isEmpty())
            m_config.insert(key, "true");
        editor = c;
    } else if (multiline(key, doc.type, current)) {
        auto *e = new QPlainTextEdit(current);
        e->setFont(Theme::mono());
        e->setLineWrapMode(QPlainTextEdit::NoWrap);
        e->setFixedHeight(170);
        connect(e, &QPlainTextEdit::textChanged, this, [this, key, e] {
            m_config.insert(key, e->toPlainText());
            updateSaveBar();
        });
        editor = e;
    } else {
        auto *e = new QLineEdit(current);
        e->setPlaceholderText(doc.def.isEmpty() ? tr("value") : tr("e.g. default is %1").arg(doc.def));
        connect(e, &QLineEdit::textChanged, this, [this, key](const QString &t) {
            m_config.insert(key, t);
            updateSaveBar();
        });
        editor = e;
    }
    line->addWidget(editor, 1);
    auto *clear = Ui::button(in.found ? tr("Clear override") : tr("Unset"), "close", "flat");
    clear->setToolTip(tr("Remove this value; the option falls back to: %1 (%2)").arg(fallback, origin.toLower()));
    connect(clear, &QPushButton::clicked, this, [this, key] {
        m_config.remove(key);
        scheduleRebuild();
    });
    line->addWidget(clear, 0, Qt::AlignTop);
    right->addLayout(line);
    right->addWidget(Ui::label(in.found ? tr("Overrides “%1” from profile %2").arg(in.value.section('\n', 0, 0), in.profile)
                               : !doc.def.isEmpty() ? tr("Incus default: %1").arg(doc.def)
                               : tr("Set on this %1").arg(m_kind == Instance ? tr("instance") : tr("profile")), "optDesc"));
    if (m_focusKey == key) {
        m_focusKey.clear();
        QTimer::singleShot(0, editor, [editor] {
            editor->setFocus();
            if (auto *le = qobject_cast<QLineEdit *>(editor))
                le->selectAll();
        });
    }
    return row;
}

void ConfigEditor::buildOptions(QVBoxLayout *v, const QStringList &groups, const QString &filter)
{
    if (!g_docsLoaded) {
        v->addWidget(Ui::label(tr("Loading option documentation…"), "muted"));
        return;
    }
    QSet<QString> known;
    QStringList prefixes{"user."};
    QList<OptionDoc> patterns;
    int shown = 0;
    for (auto it = g_instanceDocs.begin(); it != g_instanceDocs.end(); ++it)
        for (const OptionDoc &d : it.value()) {
            if (d.pattern())
                prefixes << d.prefix();
            else
                known << d.key;
        }
    auto matches = [&filter](const OptionDoc &d) {
        return filter.isEmpty() || d.key.toLower().contains(filter) || d.shortdesc.toLower().contains(filter);
    };
    for (const QString &g : groups)
        for (const OptionDoc &d : g_instanceDocs.value(g)) {
            if (d.key.contains('<') || !applies(d))
                continue;
            if (d.pattern()) {
                patterns << d;
                continue;
            }
            if (!matches(d))
                continue;
            v->addWidget(optionRow(d));
            ++shown;
        }

    // Free-form families such as environment.* : list what exists and offer to add more.
    auto familyKeys = [this](const QString &prefix) {
        QStringList keys;
        for (const QString &k : m_config.keys())
            if (k.startsWith(prefix))
                keys << k;
        for (const QString &p : std::as_const(m_profiles))
            for (const QString &k : m_profileData.value(p).value("config").toObject().keys())
                if (k.startsWith(prefix) && !keys.contains(k))
                    keys << k;
        keys.sort();
        return keys;
    };
    for (const OptionDoc &p : std::as_const(patterns)) {
        const QStringList keys = familyKeys(p.prefix());
        if (!filter.isEmpty() && !matches(p) && keys.filter(filter, Qt::CaseInsensitive).isEmpty())
            continue;
        auto *head = new QHBoxLayout;
        head->setContentsMargins(0, 16, 0, 4);
        auto *texts = new QVBoxLayout;
        texts->setSpacing(2);
        texts->addWidget(Ui::label(p.key, "optKey"));
        texts->addWidget(wrapped(p.shortdesc, "optDesc"));
        head->addLayout(texts, 1);
        auto *add = Ui::button(tr("Add"), "plus");
        connect(add, &QPushButton::clicked, this, [this, p] { addPatternKey(p.prefix()); });
        head->addWidget(add, 0, Qt::AlignTop);
        v->addLayout(head);
        for (const QString &k : keys)
            v->addWidget(optionRow(OptionDoc{k, {}, {}, {}, {}, {}, false}));
        ++shown;
    }

    // Keys set here that the server does not document (kept so nothing is hidden).
    if (groups.contains("miscellaneous")) {
        QStringList other;
        for (const QString &k : m_config.keys()) {
            bool family = false;
            for (const QString &p : std::as_const(prefixes))
                family |= k.startsWith(p);
            if (!known.contains(k) && !family && (filter.isEmpty() || k.toLower().contains(filter)))
                other << k;
        }
        if (!other.isEmpty()) {
            auto *l = Ui::label(tr("Other options"), "sectionTitle");
            l->setContentsMargins(0, 18, 0, 4);
            v->addWidget(l);
            for (const QString &k : std::as_const(other))
                v->addWidget(optionRow(OptionDoc{k, {}, {}, {}, {}, {}, false}));
            ++shown;
        }
        if (filter.isEmpty()) {
            auto *add = Ui::button(tr("Add custom option"), "plus");
            connect(add, &QPushButton::clicked, this, [this] { addPatternKey({}); });
            v->addSpacing(14);
            v->addWidget(add, 0, Qt::AlignLeft);
        }
    }
    if (!shown)
        v->addWidget(Ui::label(filter.isEmpty() ? tr("No options apply to this instance type.") : tr("No option matches."), "muted"));
}

void ConfigEditor::buildUser(QVBoxLayout *v)
{
    v->addWidget(wrapped(tr("Free-form key/value pairs under user.* for your own use: labels, notes, or data for scripts and cloud-init. "
                            "Incus does not interpret them."), "optDesc"));
    QStringList keys;
    for (const QString &k : m_config.keys())
        if (k.startsWith("user."))
            keys << k;
    for (const QString &p : std::as_const(m_profiles))
        for (const QString &k : m_profileData.value(p).value("config").toObject().keys())
            if (k.startsWith("user.") && !keys.contains(k))
                keys << k;
    keys.sort();
    for (const QString &k : std::as_const(keys))
        v->addWidget(optionRow(OptionDoc{k, {}, {}, {}, {}, {}, false}));
    auto *add = Ui::button(tr("Add user property"), "plus");
    connect(add, &QPushButton::clicked, this, [this] { addPatternKey("user."); });
    v->addSpacing(14);
    v->addWidget(add, 0, Qt::AlignLeft);
}

void ConfigEditor::addPatternKey(const QString &prefix)
{
    FormDialog d(this, prefix.isEmpty() ? tr("Add custom option") : tr("Add %1… option").arg(prefix), tr("Add"));
    d.addText("name", prefix.isEmpty() ? tr("Key") : tr("Name"), {}, prefix.isEmpty() ? "some.option" : "name");
    if (!prefix.isEmpty())
        d.addNote(tr("The key will be %1<name>.").arg(prefix));
    d.addText("value", tr("Value"));
    d.setValidator([&d] { return d.text("name").trimmed().isEmpty() ? tr("Enter a name.") : QString(); });
    if (d.exec() != QDialog::Accepted)
        return;
    QString key = d.text("name").trimmed();
    if (!prefix.isEmpty() && !key.startsWith(prefix))
        key.prepend(prefix);
    m_config.insert(key, d.text("value"));
    m_focusKey = key;
    scheduleRebuild();
}

// ---------------------------------------------------------------- devices

QWidget *ConfigEditor::deviceCard(const QString &name, const QJsonObject &device, const QString &source, bool local,
                                  bool shadows)
{
    const QString category = deviceCategory(device.value("type").toString());
    auto *card = new QFrame;
    card->setObjectName("card");
    auto *v = new QVBoxLayout(card);
    v->setContentsMargins(16, 12, 12, 14);
    v->setSpacing(8);
    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    head->addWidget(Ui::label(name, "sectionTitle"));
    QString kind = device.value("type").toString();
    if (device.contains("nictype"))
        kind += " · " + device.value("nictype").toString();
    head->addWidget(Ui::label(kind, "muted"));
    head->addStretch();
    QString origin = local ? (m_kind == Instance ? tr("Set on this instance") : tr("Defined in this profile"))
                           : tr("Inherited from profile %1").arg(source);
    if (local && shadows)
        origin = tr("Overrides profile %1").arg(source);
    auto *o = Ui::label(origin, "originTag");
    o->setProperty("local", local);
    head->addWidget(o);
    auto *edit = Ui::button(local ? tr("Edit") : tr("Override"), "edit", "flat");
    connect(edit, &QPushButton::clicked, this, [this, name, device, category] { editDevice(name, device, category); });
    head->addWidget(edit);
    if (local) {
        auto *remove = Ui::button(shadows ? tr("Clear override") : tr("Detach"), "trash", "flat");
        connect(remove, &QPushButton::clicked, this, [this, name] {
            m_devices.remove(name);
            scheduleRebuild();
        });
        head->addWidget(remove);
    }
    v->addLayout(head);

    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(20);
    grid->setVerticalSpacing(5);
    int r = 0;
    for (auto it = device.begin(); it != device.end(); ++it) {
        if (it.key() == "type" || it.key() == "nictype")
            continue;
        grid->addWidget(Ui::label(it.key(), "cardLabel"), r, 0);
        auto *val = Ui::label(it.value().toString(), "cardValue");
        val->setTextInteractionFlags(Qt::TextSelectableByMouse);
        grid->addWidget(val, r++, 1);
    }
    grid->setColumnMinimumWidth(0, 150);
    grid->setColumnStretch(1, 1);
    v->addLayout(grid);
    return card;
}

void ConfigEditor::buildDevices(QVBoxLayout *v, const QString &category)
{
    v->setSpacing(12);
    static const QHash<QString, QString> intro = {
        {"disk", QObject::tr("Storage attached to the instance: the root disk, storage volumes, host directories and ISO images.")},
        {"nic", QObject::tr("Network interfaces, attached to a managed network or directly to a host interface.")},
        {"gpu", QObject::tr("Graphics cards passed through to the instance, fully or as virtual functions.")},
        {"proxy", QObject::tr("Forward connections between the host and the instance, for example to publish a port.")},
        {"other", QObject::tr("USB and PCI devices, TPM, character and block devices, and InfiniBand.")},
    };
    auto *head = new QHBoxLayout;
    head->addWidget(wrapped(intro.value(category), "optDesc"), 1);
    auto *add = Ui::button(tr("Attach %1").arg(categoryNoun(category)), "plus", "primary");
    connect(add, &QPushButton::clicked, this, [this, category] { editDevice({}, {}, category); });
    head->addWidget(add, 0, Qt::AlignTop);
    v->addLayout(head);

    QHash<QString, QString> sources;
    const QJsonObject profileDevices = inheritedDevices(&sources);
    QJsonObject all = profileDevices;
    for (auto it = m_devices.begin(); it != m_devices.end(); ++it)
        all.insert(it.key(), it.value());
    int shown = 0;
    for (auto it = all.begin(); it != all.end(); ++it) {
        const QJsonObject dev = it.value().toObject();
        if (deviceCategory(dev.value("type").toString()) != category)
            continue;
        const bool local = m_devices.contains(it.key());
        v->addWidget(deviceCard(it.key(), dev, sources.value(it.key()), local, local && profileDevices.contains(it.key())));
        ++shown;
    }
    if (!shown) {
        auto *empty = Ui::label(tr("No %1 devices are attached.").arg(categoryNoun(category)), "muted");
        empty->setContentsMargins(0, 24, 0, 0);
        v->addWidget(empty);
    }
}

void ConfigEditor::editDevice(const QString &name, const QJsonObject &device, const QString &category)
{
    DeviceDialog d(this, name, device, category, m_devices.keys());
    if (d.exec() != QDialog::Accepted)
        return;
    m_devices.insert(d.name(), d.device());
    scheduleRebuild();
}

// ---------------------------------------------------------------- YAML mode, save

void ConfigEditor::setYamlMode(bool on)
{
    if (on) {
        QSignalBlocker b(m_yaml);
        m_yaml->setPlainText(Yaml::dump(staged()));
        m_stack->setCurrentWidget(m_yaml);
    } else {
        QString err;
        if (!applyYaml(&err)) {
            QSignalBlocker b(m_yamlToggle);
            m_yamlToggle->setChecked(true);
            m_saveLabel->setProperty("error", true);
            m_saveLabel->setText(tr("Fix the YAML before leaving this view: %1").arg(err));
            m_saveLabel->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::c().red.name()));
            return;
        }
        m_stack->setCurrentWidget(m_scroll);
        scheduleRebuild();
    }
    m_nav->setEnabled(!on);
    m_search->setEnabled(!on);
    updateSaveBar();
}

bool ConfigEditor::applyYaml(QString *error)
{
    const QJsonValue v = Yaml::parse(m_yaml->toPlainText(), error);
    if (!v.isObject()) {
        if (error && error->isEmpty())
            *error = tr("the document must be a mapping");
        return false;
    }
    const QJsonObject o = v.toObject();
    QJsonObject cfg;
    const QJsonObject in = o.value("config").toObject();
    for (auto it = in.begin(); it != in.end(); ++it) // config values are always strings
        if (!hidden(it.key()))
            cfg.insert(it.key(), it.value().isString() ? it.value().toString() : it.value().toVariant().toString());
    QJsonObject devices;
    const QJsonObject devIn = o.value("devices").toObject();
    for (auto it = devIn.begin(); it != devIn.end(); ++it) {
        QJsonObject dev;
        const QJsonObject d = it.value().toObject();
        for (auto p = d.begin(); p != d.end(); ++p)
            dev.insert(p.key(), p.value().isString() ? p.value().toString() : p.value().toVariant().toString());
        devices.insert(it.key(), dev);
    }
    m_config = cfg;
    m_devices = devices;
    m_description = o.value("description").toString();
    if (m_kind == Instance && o.contains("profiles")) {
        m_profiles.clear();
        for (const QJsonValue &p : o.value("profiles").toArray())
            m_profiles << p.toString();
    }
    return true;
}

void ConfigEditor::revert()
{
    m_saveLabel->setProperty("error", false);
    loadFromObject();
}

void ConfigEditor::save()
{
    auto fail = [this](const QString &error) {
        m_busy = false;
        m_saveLabel->setProperty("error", true);
        m_saveLabel->setText(tr("Not saved: %1").arg(error));
        updateSaveBar();
    };
    if (m_yamlToggle->isChecked()) {
        QString err;
        if (!applyYaml(&err)) {
            fail(err);
            return;
        }
    }
    m_busy = true;
    m_saveLabel->setProperty("error", false);
    m_saveLabel->setText(tr("Saving…"));
    m_saveButton->setEnabled(false);
    m_cancelButton->setEnabled(false);
    const QJsonObject want = staged();
    // Start from the object as the server has it now, so nothing we do not manage is lost.
    incus()->get(m_path, this, [this, want, fail](const Result &g) {
        if (!g.ok) {
            fail(g.error);
            return;
        }
        QJsonObject o = Ui::editable(g.obj());
        QJsonObject cfg = want.value("config").toObject();
        const QJsonObject live = o.value("config").toObject();
        for (auto it = live.begin(); it != live.end(); ++it)
            if (hidden(it.key()))
                cfg.insert(it.key(), it.value());
        o.insert("config", cfg);
        o.insert("devices", want.value("devices"));
        o.insert("description", want.value("description"));
        if (m_kind == Instance)
            o.insert("profiles", want.value("profiles"));
        incus()->send("PUT", m_path, o, this, [this, fail](const Result &r) {
            incus()->waitOperation({}, r, this, [this, fail](const Result &w) {
                if (!w.ok) {
                    fail(w.error);
                    return;
                }
                incus()->get(m_path + (m_kind == Instance ? "?recursion=1" : ""), this, [this](const Result &fresh) {
                    m_busy = false;
                    if (fresh.ok) {
                        m_obj = fresh.obj();
                        loadFromObject();
                    }
                    incus()->notify(tr("Configuration of %1 saved").arg(m_obj.value("name").toString()), IncusClient::Success);
                    Q_EMIT saved();
                });
            });
        });
    });
}

// Drives the editor without a pointer: "section:<id>", "set:<key>=<value>", "unset:<key>", "device:<category>", "yaml", "save".
void ConfigEditor::automate(const QString &step)
{
    const QString verb = step.section(':', 0, 0), arg = step.section(':', 1);
    if (verb == "section")
        openSection(arg);
    else if (verb == "set")
        m_config.insert(arg.section('=', 0, 0), arg.section('=', 1));
    else if (verb == "unset")
        m_config.remove(arg);
    else if (verb == "device")
        QTimer::singleShot(0, this, [this, arg] { editDevice({}, {}, arg); });
    else if (verb == "yaml")
        m_yamlToggle->setChecked(true);
    else if (verb == "save")
        save();
    scheduleRebuild();
}

// ================================================================ profile dialog

void showProfileEditor(QWidget *parent, const QString &profile)
{
    auto *d = new QDialog(parent);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(QObject::tr("Profile %1").arg(profile));
    d->resize(1080, 760);
    auto *v = new QVBoxLayout(d);
    v->setContentsMargins(24, 20, 24, 20);
    v->setSpacing(0);
    v->addWidget(Ui::label(QObject::tr("Profile %1").arg(profile), "pageTitle"));
    v->addWidget(Ui::label(QObject::tr("Options set here apply to every instance that uses this profile."), "pageSubtitle"));
    auto *editor = new ConfigEditor(ConfigEditor::Profile, "/1.0/profiles/" + Util::enc(profile), d);
    v->addWidget(editor, 1);
    d->show();
}
