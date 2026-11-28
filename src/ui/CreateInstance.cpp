// "Create instance" dialog and the remote image browser (simplestreams).
#include "Pages.h"
#include "Theme.h"
#include "Widgets.h"
#include "core/IncusClient.h"
#include "core/Util.h"
#include "core/Yaml.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QRadioButton>
#include <QTreeWidget>
#include <QVBoxLayout>

using Pages::S;

namespace {

const QString kImageServer = QStringLiteral("https://images.linuxcontainers.org");

// Incus architecture names -> simplestreams names.
QString streamArch(const QString &arch)
{
    static const QHash<QString, QString> map = {{"x86_64", "amd64"}, {"aarch64", "arm64"}, {"i686", "i386"},
        {"armv7l", "armhf"}, {"ppc64le", "ppc64el"}, {"s390x", "s390x"}, {"riscv64", "riscv64"}};
    return map.value(arch, arch);
}

// One row per (product, instance type) that the server can actually run.
QList<QJsonObject> parseStreams(const QByteArray &json)
{
    QStringList archs;
    for (const QJsonValue &v : incus()->env().value("architectures").toArray())
        archs << streamArch(v.toString());
    const QString primary = archs.value(0);
    const QString drivers = incus()->env().value("driver").toString();

    QList<QJsonObject> out;
    const QJsonObject products = QJsonDocument::fromJson(json).object().value("products").toObject();
    for (auto it = products.begin(); it != products.end(); ++it) {
        const QJsonObject p = it.value().toObject();
        const QString arch = S(p, "arch");
        if (!archs.isEmpty() && !archs.contains(arch))
            continue;
        const QJsonObject versions = p.value("versions").toObject();
        if (versions.isEmpty())
            continue;
        const QString latest = versions.keys().last();
        bool container = false, vm = false;
        double containerSize = 0, vmSize = 0;
        const QJsonObject items = versions.value(latest).toObject().value("items").toObject();
        for (auto f = items.begin(); f != items.end(); ++f) {
            const QJsonObject item = f.value().toObject();
            const QString ftype = S(item, "ftype");
            if (ftype == "squashfs" || ftype == "root.tar.xz") {
                container = true;
                containerSize = qMax(containerSize, item.value("size").toDouble());
            } else if (ftype == "disk-kvm.img") {
                vm = true;
                vmSize = item.value("size").toDouble();
            }
        }
        // Shortest alias reads best ("debian/12").
        QString alias;
        for (const QString &a : S(p, "aliases").split(',', Qt::SkipEmptyParts))
            if (alias.isEmpty() || a.size() < alias.size())
                alias = a;
        if (arch != primary)
            alias += '/' + arch;
        QJsonObject base{{"server", kImageServer}, {"alias", alias}, {"os", S(p, "os")},
                         {"release", S(p, "release_title").isEmpty() ? S(p, "release") : S(p, "release_title")},
                         {"variant", S(p, "variant")}, {"arch", arch}, {"serial", latest}};
        base.insert("title", QStringLiteral("%1 %2").arg(S(p, "os"), base.value("release").toString())
                                 + (S(p, "variant") == "default" ? QString() : " (" + S(p, "variant") + ')'));
        if (container && drivers.contains("lxc")) {
            QJsonObject o = base;
            o.insert("type", "container");
            o.insert("size", containerSize);
            out << o;
        }
        if (vm && drivers.contains("qemu")) {
            QJsonObject o = base;
            o.insert("type", "virtual-machine");
            o.insert("size", vmSize);
            out << o;
        }
    }
    return out;
}

} // namespace

void showRemoteImages(QWidget *parent, std::function<void(const QJsonObject &)> picked, const QString &action)
{
    auto *d = new QDialog(parent);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(QObject::tr("Images from images.linuxcontainers.org"));
    d->resize(960, 640);
    auto *v = new QVBoxLayout(d);
    v->setContentsMargins(18, 16, 18, 16);
    v->setSpacing(10);
    auto *head = new QHBoxLayout;
    auto *t = Ui::label(QObject::tr("Browse images"), "dialogTitle");
    head->addWidget(t);
    head->addStretch();
    auto *type = new QComboBox;
    type->addItems({QObject::tr("All types"), QObject::tr("Containers"), QObject::tr("Virtual machines")});
    head->addWidget(type);
    auto *variant = new QComboBox;
    variant->addItems({QObject::tr("Default variant"), QObject::tr("All variants")});
    head->addWidget(variant);
    auto *filter = new QLineEdit;
    filter->setPlaceholderText(QObject::tr("Search distribution or release"));
    filter->setClearButtonEnabled(true);
    filter->setFixedWidth(250);
    head->addWidget(filter);
    v->addLayout(head);

    auto *tree = new QTreeWidget;
    tree->setRootIsDecorated(false);
    tree->setUniformRowHeights(true);
    tree->setItemDelegate(new Ui::PillDelegate(tree));
    tree->setHeaderLabels({QObject::tr("Distribution"), QObject::tr("Release"), QObject::tr("Variant"),
                           QObject::tr("Type"), QObject::tr("Architecture"), QObject::tr("Size"), QObject::tr("Alias")});
    tree->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    tree->setColumnWidth(0, 160);
    tree->setColumnWidth(1, 120);
    tree->setColumnWidth(2, 90);
    tree->setColumnWidth(3, 112);
    tree->setColumnWidth(4, 100);
    tree->setColumnWidth(5, 90);
    tree->setSortingEnabled(true);
    tree->sortByColumn(0, Qt::AscendingOrder);
    v->addWidget(tree, 1);
    auto *status = Ui::label(QObject::tr("Loading image list…"), "muted");
    v->addWidget(status);

    auto *row = new QHBoxLayout;
    row->addStretch();
    auto *cancel = Ui::button(QObject::tr("Cancel"));
    auto *ok = Ui::button(action, {}, "primary");
    ok->setEnabled(false);
    row->addWidget(cancel);
    row->addWidget(ok);
    v->addLayout(row);

    auto images = std::make_shared<QList<QJsonObject>>();
    auto fill = [=] {
        tree->clear();
        const QString needle = filter->text().trimmed().toLower();
        for (const QJsonObject &o : std::as_const(*images)) {
            const bool vm = S(o, "type") == "virtual-machine";
            if ((type->currentIndex() == 1 && vm) || (type->currentIndex() == 2 && !vm))
                continue;
            if (variant->currentIndex() == 0 && S(o, "variant") != "default")
                continue;
            if (!needle.isEmpty() && !(S(o, "title") + ' ' + S(o, "alias")).toLower().contains(needle))
                continue;
            auto *it = new QTreeWidgetItem(tree, {S(o, "os"), S(o, "release"), S(o, "variant"),
                                                  vm ? "VM" : "Container", S(o, "arch"),
                                                  Util::bytes(o.value("size").toDouble()), S(o, "alias")});
            it->setData(0, Ui::JsonRole, o);
            it->setData(3, Ui::PillRole, true);
            QFont f = it->font(0);
            f.setWeight(QFont::DemiBold);
            it->setFont(0, f);
            it->setFont(6, Theme::mono(-1));
        }
        status->setText(QObject::tr("%1 images").arg(tree->topLevelItemCount()));
    };
    QObject::connect(filter, &QLineEdit::textChanged, d, fill);
    QObject::connect(type, &QComboBox::currentIndexChanged, d, fill);
    QObject::connect(variant, &QComboBox::currentIndexChanged, d, fill);
    QObject::connect(tree, &QTreeWidget::itemSelectionChanged, d,
                     [=] { ok->setEnabled(!tree->selectedItems().isEmpty()); });
    auto accept = [=] {
        if (tree->selectedItems().isEmpty())
            return;
        const QJsonObject o = tree->selectedItems().first()->data(0, Ui::JsonRole).toJsonObject();
        d->close();
        picked(o);
    };
    QObject::connect(ok, &QPushButton::clicked, d, accept);
    QObject::connect(tree, &QTreeWidget::itemActivated, d, accept);
    QObject::connect(cancel, &QPushButton::clicked, d, &QDialog::close);

    static QByteArray cache; // the index is ~1 MB; fetch it once per run
    if (!cache.isEmpty()) {
        *images = parseStreams(cache);
        fill();
    } else {
        auto *nam = new QNetworkAccessManager(d);
        QNetworkReply *reply = nam->get(QNetworkRequest(QUrl(kImageServer + "/streams/v1/images.json")));
        QObject::connect(reply, &QNetworkReply::finished, d, [=] {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError) {
                status->setText(QObject::tr("Could not load the image list: %1").arg(reply->errorString()));
                return;
            }
            cache = reply->readAll();
            *images = parseStreams(cache);
            fill();
        });
    }
    d->show();
    filter->setFocus();
}

namespace {

class CreateDialog : public QDialog {
public:
    CreateDialog(QWidget *parent, const QJsonObject &localImage) : QDialog(parent)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(tr("Create instance"));
        setMinimumWidth(560);
        auto *v = new QVBoxLayout(this);
        v->setContentsMargins(22, 20, 22, 18);
        v->setSpacing(12);
        auto *t = Ui::label(tr("Create instance"), "dialogTitle");
        v->addWidget(t);

        auto *form = new QFormLayout;
        form->setHorizontalSpacing(16);
        form->setVerticalSpacing(10);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        v->addLayout(form);

        m_name = new QLineEdit;
        m_name->setPlaceholderText(tr("leave empty for a generated name"));
        form->addRow(tr("Name"), m_name);

        auto *imageRow = new QHBoxLayout;
        imageRow->setSpacing(8);
        m_imageLabel = Ui::label(tr("No image selected"), "muted");
        m_imageLabel->setWordWrap(true);
        imageRow->addWidget(m_imageLabel, 1);
        auto *browse = Ui::button(tr("Browse…"), "search");
        auto *local = Ui::button(tr("Local"), "images");
        imageRow->addWidget(browse);
        imageRow->addWidget(local);
        form->addRow(tr("Image"), imageRow);
        connect(browse, &QPushButton::clicked, this, [this] {
            QPointer<CreateDialog> self(this);
            showRemoteImages(this, [self](const QJsonObject &img) {
                if (self)
                    self->setRemote(img);
            }, tr("Select"));
        });
        m_localMenu = new QMenu(this);
        local->setMenu(m_localMenu);

        auto *typeRow = new QHBoxLayout;
        m_container = new QRadioButton(tr("Container"));
        m_vm = new QRadioButton(tr("Virtual machine"));
        m_container->setChecked(true);
        typeRow->setSpacing(18);
        typeRow->addWidget(m_container);
        typeRow->addWidget(m_vm);
        typeRow->addStretch();
        form->addRow(tr("Type"), typeRow);

        m_profiles = new QListWidget;
        m_profiles->setObjectName("inputList");
        m_profiles->setMaximumHeight(96);
        form->addRow(tr("Profiles"), m_profiles);

        m_cpu = new QLineEdit;
        m_cpu->setPlaceholderText(tr("unlimited, or a number of CPUs e.g. 2"));
        form->addRow(tr("CPU limit"), m_cpu);
        m_memory = new QLineEdit;
        m_memory->setPlaceholderText(tr("unlimited, e.g. 4GiB"));
        form->addRow(tr("Memory limit"), m_memory);
        m_disk = new QLineEdit;
        m_disk->setPlaceholderText(tr("profile default, e.g. 20GiB"));
        form->addRow(tr("Root disk size"), m_disk);
        m_start = new QCheckBox(tr("Start after creation"));
        m_start->setChecked(true);
        form->addRow(QString(), m_start);

        m_error = Ui::label({}, "errorBanner");
        m_error->setWordWrap(true);
        m_error->hide();
        v->addWidget(m_error);

        auto *row = new QHBoxLayout;
        auto *yaml = Ui::button(tr("Customise as YAML"), "code", "flat");
        row->addWidget(yaml);
        row->addStretch();
        auto *cancel = Ui::button(tr("Cancel"));
        m_ok = Ui::button(tr("Create"), {}, "primary");
        m_ok->setDefault(true);
        row->addWidget(cancel);
        row->addWidget(m_ok);
        v->addLayout(row);
        connect(cancel, &QPushButton::clicked, this, &QDialog::close);
        connect(m_ok, &QPushButton::clicked, this, [this] { submit(false); });
        connect(yaml, &QPushButton::clicked, this, [this] { submit(true); });
        connect(m_vm, &QRadioButton::toggled, this, [this] {
            // Without an image a VM starts empty, ready for an ISO install.
            if (m_source.isEmpty())
                m_imageLabel->setText(m_vm->isChecked() ? tr("None: empty virtual machine (attach an ISO to install)")
                                                         : tr("No image selected"));
        });

        incus()->get("/1.0/profiles?recursion=1", this, [this](const Result &r) {
            for (const QJsonValue &pv : r.arr()) {
                const QJsonObject p = pv.toObject();
                m_profileData.insert(S(p, "name"), p);
                auto *it = new QListWidgetItem(S(p, "name"), m_profiles);
                it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                it->setCheckState(S(p, "name") == "default" ? Qt::Checked : Qt::Unchecked);
            }
        });
        incus()->get("/1.0/images?recursion=1", this, [this](const Result &r) {
            for (const QJsonValue &iv : r.arr()) {
                const QJsonObject img = iv.toObject();
                QString label = img.value("properties").toObject().value("description").toString();
                if (label.isEmpty())
                    label = S(img, "fingerprint").left(12);
                label += S(img, "type") == "virtual-machine" ? tr("  ·  VM") : tr("  ·  Container");
                m_localMenu->addAction(label, this, [this, img] { setLocal(img); });
            }
            if (m_localMenu->isEmpty())
                m_localMenu->addAction(tr("No local images yet"))->setEnabled(false);
        });
        if (!localImage.isEmpty())
            setLocal(localImage);
    }

private:
    void setType(const QString &type)
    {
        const bool vm = type == "virtual-machine";
        m_vm->setChecked(vm);
        m_container->setChecked(!vm);
        m_vm->setEnabled(vm);
        m_container->setEnabled(!vm);
    }

    void setRemote(const QJsonObject &img)
    {
        m_source = QJsonObject{{"type", "image"}, {"mode", "pull"}, {"protocol", "simplestreams"},
                               {"server", S(img, "server")}, {"alias", S(img, "alias")}};
        m_imageLabel->setObjectName({});
        m_imageLabel->setText(QStringLiteral("<b>%1</b><br><span style='color:%2'>images:%3 · %4</span>")
                                  .arg(S(img, "title"), Theme::c().muted.name(), S(img, "alias"), S(img, "arch")));
        setType(S(img, "type"));
    }

    void setLocal(const QJsonObject &img)
    {
        m_source = QJsonObject{{"type", "image"}, {"fingerprint", S(img, "fingerprint")}};
        QString label = img.value("properties").toObject().value("description").toString();
        m_imageLabel->setText(QStringLiteral("<b>%1</b><br><span style='color:%2'>local · %3</span>")
                                  .arg(label.isEmpty() ? tr("Image") : label, Theme::c().muted.name(),
                                       S(img, "fingerprint").left(12)));
        setType(S(img, "type"));
    }

    void fail(const QString &e)
    {
        m_error->setText(e);
        m_error->show();
    }

    void submit(bool asYaml)
    {
        m_error->hide();
        const bool vm = m_vm->isChecked();
        QJsonObject source = m_source;
        if (source.isEmpty()) {
            if (!vm) {
                fail(tr("Choose an image for the container."));
                return;
            }
            source = QJsonObject{{"type", "none"}};
        }
        QJsonArray profiles;
        QJsonObject rootFromProfile;
        for (int i = 0; i < m_profiles->count(); ++i) {
            if (m_profiles->item(i)->checkState() != Qt::Checked)
                continue;
            const QString name = m_profiles->item(i)->text();
            profiles.append(name);
            const QJsonObject devices = m_profileData.value(name).value("devices").toObject();
            for (auto it = devices.begin(); it != devices.end(); ++it) {
                const QJsonObject dev = it.value().toObject();
                if (S(dev, "type") == "disk" && S(dev, "path") == "/")
                    rootFromProfile = dev;
            }
        }
        QJsonObject config, devices;
        if (!m_cpu->text().trimmed().isEmpty())
            config.insert("limits.cpu", m_cpu->text().trimmed());
        if (!m_memory->text().trimmed().isEmpty())
            config.insert("limits.memory", m_memory->text().trimmed());
        if (!m_disk->text().trimmed().isEmpty()) {
            if (rootFromProfile.isEmpty()) {
                fail(tr("None of the selected profiles defines a root disk, so its size cannot be overridden."));
                return;
            }
            rootFromProfile.insert("size", m_disk->text().trimmed());
            devices.insert("root", rootFromProfile);
        }
        QJsonObject body{{"name", m_name->text().trimmed()}, {"type", vm ? "virtual-machine" : "container"},
                         {"profiles", profiles}, {"config", config}, {"devices", devices},
                         {"source", source}, {"start", m_start->isChecked()}};
        const QString label = m_name->text().trimmed().isEmpty() ? tr("Create instance")
                                                                  : tr("Create %1").arg(m_name->text().trimmed());
        if (asYaml) {
            Ui::createFromYaml(parentWidget(), label, "/1.0/instances", body);
            close();
            return;
        }
        m_ok->setEnabled(false);
        // Report request errors inline; the long-running part continues in the background.
        incus()->send("POST", "/1.0/instances", body, this, [this, label](const Result &r) {
            if (!r.ok) {
                m_ok->setEnabled(true);
                fail(r.error);
                return;
            }
            incus()->waitOperation(label, r, nullptr, {});
            close();
        });
    }

    QLineEdit *m_name, *m_cpu, *m_memory, *m_disk;
    QLabel *m_imageLabel, *m_error;
    QRadioButton *m_container, *m_vm;
    QListWidget *m_profiles;
    QCheckBox *m_start;
    QPushButton *m_ok;
    QMenu *m_localMenu;
    QJsonObject m_source;
    QHash<QString, QJsonObject> m_profileData;
};

} // namespace

void showCreateInstance(QWidget *parent, const QJsonObject &localImage)
{
    (new CreateDialog(parent, localImage))->open();
}
