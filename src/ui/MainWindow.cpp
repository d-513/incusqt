#include "MainWindow.h"

#include "InstanceDetail.h"
#include "Pages.h"
#include "Theme.h"
#include "Widgets.h"
#include "core/AdminBridge.h"
#include "core/IncusClient.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QStyle>
#include <QStackedWidget>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
constexpr int kSidebarWidth = 228;
struct NavItem { const char *key, *text, *icon, *section; };
const NavItem kNav[] = {
    {"instances", "Instances", "instances", nullptr},
    {"profiles", "Profiles", "profiles", nullptr},
    {"images", "Images", "images", nullptr},
    {"networks", "Networks", "networks", "Networking"},
    {"acls", "ACLs", "acls", nullptr},
    {"zones", "Zones", "zones", nullptr},
    {"pools", "Pools", "storage", "Storage"},
    {"volumes", "Volumes", "volumes", nullptr},
    {"buckets", "Buckets", "buckets", nullptr},
    {"projects", "Projects", "projects", "Administration"},
    {"operations", "Operations", "operations", nullptr},
    {"warnings", "Warnings", "warnings", nullptr},
    {"certificates", "Trusted clients", "certificates", nullptr},
    {"cluster", "Cluster", "cluster", nullptr},
    {"server", "Server", "server", nullptr},
};

// The sidebar: filled with the desktop's window colour like the toolbar above it (and like
// the side panels of native apps), with a rule against the page.
class Sidebar : public QWidget {
protected:
    void paintEvent(QPaintEvent *) override
    {
        const auto &k = Theme::c();
        QPainter p(this);
        p.fillRect(rect(), k.chrome);
        // A filled rect rather than a line, so fractional display scales give a crisp edge.
        p.fillRect(QRect(width() - 1, 0, 1, height()), k.chromeBorder); // the current nav row covers it
    }
};
} // namespace

MainWindow::MainWindow()
{
    setWindowTitle(tr("IncusQt"));
    resize(1440, 900);
    setMinimumSize(980, 600);

    auto *central = new QWidget;
    setCentralWidget(central);
    auto *outer = new QVBoxLayout(central);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    buildToolbar();
    auto *h = new QHBoxLayout;
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(0);
    outer->addLayout(h, 1);
    auto *sidebar = new Sidebar;
    sidebar->setObjectName("sidebar");
    sidebar->setFixedWidth(kSidebarWidth);
    buildSidebar(sidebar);
    h->addWidget(sidebar);

    m_stack = new QStackedWidget;
    h->addWidget(m_stack, 1);

    m_statePage = new QWidget;
    m_statePage->setObjectName("page");
    auto *sv = new QVBoxLayout(m_statePage);
    sv->addStretch(2);
    m_stateTitle = Ui::label(tr("Connecting to Incus…"), "pageTitle");
    m_stateTitle->setAlignment(Qt::AlignCenter);
    m_stateDetail = Ui::label({}, "muted");
    m_stateDetail->setAlignment(Qt::AlignCenter);
    m_stateDetail->setWordWrap(true);
    m_retry = Ui::button(tr("Retry"), "refresh", "primary");
    m_retry->hide();
    sv->addWidget(m_stateTitle);
    sv->addSpacing(6);
    sv->addWidget(m_stateDetail);
    sv->addSpacing(14);
    sv->addWidget(m_retry, 0, Qt::AlignCenter);
    sv->addStretch(3);
    m_stack->addWidget(m_statePage);
    connect(m_retry, &QPushButton::clicked, this, [this] {
        m_stateTitle->setText(tr("Connecting to Incus…"));
        m_stateDetail->clear();
        m_retry->hide();
        incus()->connectTo(incus()->endpoint());
    });

    m_toasts = new Ui::Toasts(central);
    connect(incus(), &IncusClient::toast, this, [this](const QString &msg, int level) { m_toasts->show(msg, level); });
    connect(incus(), &IncusClient::connectionChanged, this, &MainWindow::onConnectionChanged);
    connect(incus(), &IncusClient::operationsChanged, this, &MainWindow::updateOperations);
    connect(incus(), &IncusClient::projectsChanged, this, [this] {
        m_project->setItems(incus()->projects(), incus()->project());
    });
    connect(incus(), &IncusClient::projectChanged, this, [this] {
        m_project->setCurrent(incus()->project());
        if (m_detail && m_detailProject != incus()->project())
            closeInstance();
    });
    connect(m_project, &Ui::Selector::picked, this, [](int, const QString &p) { incus()->setProject(p); });

    auto *bridge = AdminBridge::instance();
    connect(bridge, &AdminBridge::activeChanged, this, [this](bool active) {
        connectLocal(active);
        incus()->notify(active ? tr("Administrator access unlocked") : tr("Administrator access locked"),
                        active ? IncusClient::Success : IncusClient::Info);
        updateAdminButton();
    });
    connect(bridge, &AdminBridge::failed, this, [this](const QString &e) {
        incus()->notify(tr("Administrator access: %1").arg(e), IncusClient::Error);
        updateAdminButton();
    });
    connect(m_admin, &QToolButton::clicked, this, [this, bridge] {
        if (bridge->active())
            bridge->lock();
        else
            bridge->unlock();
        updateAdminButton();
    });

    auto *palette = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_K), this);
    connect(palette, &QShortcut::activated, this, &MainWindow::quickSwitch);

    const QList<Endpoint> remotes = incus()->remotes();
    QStringList remoteNames;
    for (const Endpoint &e : remotes)
        remoteNames << e.name;
    m_remote->setItems(remoteNames, remotes.first().name);
    m_remoteAction->setVisible(remotes.size() > 1);
    connect(m_remote, &Ui::Selector::picked, this, [this](int idx) {
        const QList<Endpoint> list = incus()->remotes();
        if (idx < 0 || idx >= list.size())
            return;
        if (AdminBridge::instance()->active()) {
            QSignalBlocker b(AdminBridge::instance());
            AdminBridge::instance()->lock();
        }
        closeInstance();
        m_stateTitle->setText(tr("Connecting to %1…").arg(list[idx].name));
        m_stateDetail->clear();
        m_retry->hide();
        m_stack->setCurrentWidget(m_statePage);
        incus()->connectTo(list[idx]);
        updateAdminButton();
    });
    updateAdminButton();
    incus()->connectTo(remotes.first());
}

void MainWindow::connectLocal(bool admin)
{
    closeInstance();
    Endpoint ep;
    for (const Endpoint &e : incus()->remotes())
        if (e.name == "local")
            ep = e;
    if (admin) {
        ep.kind = Endpoint::Bridge;
        ep.project.clear(); // administrators start in whatever project was open, else "default"
    }
    incus()->connectTo(ep);
}

void MainWindow::addNav(QVBoxLayout *layout, const QString &key, const QString &text, const QString &icon)
{
    auto *b = new QToolButton;
    b->setText(QStringLiteral("  ") + text); // breathing room between icon and label
    QIcon ic;
    ic.addPixmap(Theme::pixmap(icon, Theme::c().muted, 18, 2), QIcon::Normal, QIcon::Off);
    ic.addPixmap(Theme::pixmap(icon, Theme::c().accent, 18, 2), QIcon::Normal, QIcon::On);
    b->setIcon(ic);
    b->setIconSize({18, 18});
    b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    b->setCheckable(true);
    b->setCursor(Qt::PointingHandCursor);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_navGroup->addButton(b);
    m_navButtons.insert(key, b);
    layout->addWidget(b);
    connect(b, &QToolButton::clicked, this, [this, key] { showPage(key); });
}

// A standard toolbar, drawn by the desktop's widget style when there is one, so the top of the
// window looks like every other app's: title bar, then toolbar.
void MainWindow::buildToolbar()
{
    auto *bar = new QToolBar(tr("Main toolbar"));
    bar->setObjectName("mainToolbar");
    bar->setMovable(false);
    bar->setFloatable(false);
    bar->setContextMenuPolicy(Qt::PreventContextMenu);
    bar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    bar->setIconSize({16, 16});
    addToolBar(Qt::TopToolBarArea, bar);
    QStyle *native = Theme::systemStyle();
    bar->setProperty("fallback", native == nullptr);
    // Desktop icon theme first, the app's own drawing when the theme lacks one.
    auto icon = [](const char *themeName, const char *own) {
        return QIcon::fromTheme(QLatin1String(themeName), Theme::icon(QLatin1String(own), Theme::c().muted, 16));
    };

    m_remote = new Ui::Selector;
    m_remote->setToolTip(tr("Remote server"));
    m_remote->setIcon(icon("network-server", "server"));
    m_remoteAction = bar->addWidget(m_remote);
    m_project = new Ui::Selector;
    m_project->setToolTip(tr("Project"));
    m_project->setIcon(icon("folder", "folder"));
    bar->addWidget(m_project);
    bar->addSeparator();
    m_conn = Ui::label({}, "connStatus");
    m_conn->setTextFormat(Qt::RichText);
    bar->addWidget(m_conn);

    auto *spacer = new QWidget;
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(spacer);

    QAction *search = bar->addAction(icon("search", "search"), tr("Search"));
    search->setToolTip(tr("Jump to a section or instance (Ctrl+K)"));
    connect(search, &QAction::triggered, this, &MainWindow::quickSwitch);

    m_admin = new QToolButton;
    m_admin->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_admin->setAutoRaise(true);
    m_adminAction = bar->addWidget(m_admin);

    if (native) {
        // Native look: the desktop's style and palette, not the app's.
        const QPalette pal = Theme::systemPalette();
        bar->setStyle(native);
        bar->setPalette(pal);
        for (QWidget *w : bar->findChildren<QWidget *>()) {
            w->setStyle(native);
            w->setPalette(pal);
        }
    }
}

void MainWindow::buildSidebar(QWidget *sidebar)
{
    auto *v = new QVBoxLayout(sidebar);
    v->setContentsMargins(0, 0, 0, 12); // the first row lines up with the top of the page
    v->setSpacing(0);

    m_navGroup = new QButtonGroup(this);
    m_navGroup->setExclusive(true);
    for (const NavItem &n : kNav) {
        if (n.section)
            v->addWidget(Ui::label(tr(n.section).toUpper(), "sidebarSection"));
        addNav(v, n.key, tr(n.text), n.icon);
    }
    m_navButtons.value("cluster")->hide();
    v->addStretch();
}

void MainWindow::updateAdminButton()
{
    auto *bridge = AdminBridge::instance();
    bool restricted = false;
    IncusClient::localSocketPath(&restricted);
    const bool local = incus()->endpoint().name == "local" || incus()->endpoint().name.isEmpty();
    // Only useful when the local socket we can reach is the restricted per-user one.
    m_adminAction->setVisible(local && (restricted || bridge->active()));
    m_admin->setEnabled(!bridge->busy());
    m_admin->setProperty("admin", bridge->active());
    m_admin->style()->unpolish(m_admin);
    m_admin->style()->polish(m_admin);
    if (bridge->active()) {
        m_admin->setText(tr("Admin · Lock"));
        m_admin->setIcon(QIcon::fromTheme("object-unlocked", Theme::icon("unlock", Theme::c().amber, 16)));
        m_admin->setToolTip(tr("You have full control of this Incus server. Click to drop back to your restricted access."));
    } else {
        m_admin->setText(bridge->busy() ? tr("Waiting for authorisation…") : tr("Unlock admin"));
        m_admin->setIcon(QIcon::fromTheme("object-locked", Theme::icon("lock", Theme::c().muted, 16)));
        m_admin->setToolTip(tr("Your account is limited to its own project. Authenticate as an administrator (polkit) to manage the whole server."));
    }
}

void MainWindow::onConnectionChanged()
{
    updateAdminButton();
    if (!incus()->isConnected()) {
        closeInstance();
        m_stateTitle->setText(tr("Cannot reach Incus"));
        m_stateDetail->setText(tr("%1\n\n%2").arg(incus()->endpoint().describe(), incus()->connectionError()));
        m_retry->show();
        m_stack->setCurrentWidget(m_statePage);
        m_conn->setText(QStringLiteral("<span style='color:%1'>●</span>&nbsp; %2")
                            .arg(Theme::c().red.name(), tr("Disconnected")));
        return;
    }
    const QJsonObject env = incus()->env();
    QString access = tr("restricted access");
    if (incus()->endpoint().kind == Endpoint::Bridge)
        access = tr("administrator");
    else if (!incus()->endpoint().path.endsWith(".user"))
        access = tr("full access");
    m_conn->setText(QStringLiteral("<span style='color:%1'>●</span>&nbsp; %2")
                        .arg(Theme::c().green.name(),
                             tr("%1 · Incus %2 · %3")
                                 .arg(env.value("server_name").toString(), env.value("server_version").toString(),
                                      access)
                                 .toHtmlEscaped()));
    m_navButtons.value("cluster")->setVisible(env.value("server_clustered").toBool());
    showPage(m_current);
    if (!m_pendingInstance.isEmpty()) {
        const QString inst = m_pendingInstance, tab = m_pendingTab;
        m_pendingInstance.clear();
        openInstance(inst, tab);
    }
}

QWidget *MainWindow::createPage(const QString &key)
{
    Nav nav{[this](const QString &name, const QString &tab) { openInstance(name, tab); }};
    if (key == "instances") return Pages::instances(nav);
    if (key == "profiles") return Pages::profiles();
    if (key == "images") return Pages::images();
    if (key == "networks") return Pages::networks();
    if (key == "acls") return Pages::networkAcls();
    if (key == "zones") return Pages::networkZones();
    if (key == "pools") return Pages::storagePools();
    if (key == "volumes") return Pages::volumes();
    if (key == "buckets") return Pages::buckets();
    if (key == "projects") return Pages::projects();
    if (key == "operations") return Pages::operations();
    if (key == "warnings") return Pages::warnings();
    if (key == "certificates") return Pages::certificates();
    if (key == "cluster") return Pages::clusterMembers();
    if (key == "server") return Pages::server();
    return nullptr;
}

void MainWindow::showPage(const QString &key)
{
    if (!m_navButtons.contains(key))
        return;
    m_current = key;
    m_navButtons.value(key)->setChecked(true);
    if (!incus()->isConnected())
        return;
    closeInstance();
    QWidget *page = m_pages.value(key);
    if (!page) {
        page = createPage(key);
        m_pages.insert(key, page);
        m_stack->addWidget(page);
    }
    m_stack->setCurrentWidget(page);
}

void MainWindow::openInstance(const QString &name, const QString &tab)
{
    if (!incus()->isConnected()) {
        m_pendingInstance = name;
        m_pendingTab = tab;
        return;
    }
    if (!m_detail || m_detail->instanceName() != name) {
        closeInstance();
        m_detail = new InstanceDetail(name);
        m_detailProject = incus()->project();
        m_stack->addWidget(m_detail);
        connect(m_detail, &InstanceDetail::closeRequested, this, [this] { showPage("instances"); });
    }
    m_navButtons.value("instances")->setChecked(true);
    m_current = "instances";
    m_stack->setCurrentWidget(m_detail);
    if (!tab.isEmpty())
        m_detail->openTab(tab);
}

void MainWindow::closeInstance()
{
    if (!m_detail)
        return;
    m_stack->removeWidget(m_detail);
    m_detail->deleteLater();
    m_detail = nullptr;
}

void MainWindow::updateOperations()
{
    const int n = incus()->runningOperations();
    m_navButtons.value("operations")->setText(n > 0 ? tr("  Operations  (%1)").arg(n) : tr("  Operations"));
}

// Ctrl+K: jump to a section or an instance by typing part of its name.
void MainWindow::quickSwitch()
{
    auto *d = new QDialog(this, Qt::Popup);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setFixedWidth(520);
    auto *v = new QVBoxLayout(d);
    v->setContentsMargins(10, 10, 10, 10);
    auto *edit = new QLineEdit;
    edit->setPlaceholderText(tr("Jump to a section or instance…"));
    v->addWidget(edit);
    auto *list = new QListWidget;
    list->setFixedHeight(320);
    v->addWidget(list);

    struct Entry { QString label, key, instance, icon; };
    auto entries = std::make_shared<QList<Entry>>();
    for (const NavItem &n : kNav)
        if (!m_navButtons.value(n.key)->isHidden())
            entries->append({tr(n.text), n.key, {}, n.icon});
    auto fill = [=] {
        list->clear();
        const QString needle = edit->text().trimmed().toLower();
        for (int i = 0; i < entries->size(); ++i) {
            const Entry &e = entries->at(i);
            if (!needle.isEmpty() && !e.label.toLower().contains(needle))
                continue;
            auto *it = new QListWidgetItem(Theme::icon(e.icon, Theme::c().muted, 16), e.label, list);
            it->setData(Qt::UserRole, i);
        }
        list->setCurrentRow(0);
    };
    auto go = [=, this] {
        if (!list->currentItem())
            return;
        const Entry e = entries->at(list->currentItem()->data(Qt::UserRole).toInt());
        d->close();
        if (e.instance.isEmpty())
            showPage(e.key);
        else
            openInstance(e.instance, {});
    };
    connect(edit, &QLineEdit::textChanged, d, fill);
    connect(edit, &QLineEdit::returnPressed, d, go);
    connect(list, &QListWidget::itemClicked, d, go);
    // Arrow keys move the selection while the text field keeps focus.
    auto *down = new QShortcut(Qt::Key_Down, d);
    auto *up = new QShortcut(Qt::Key_Up, d);
    connect(down, &QShortcut::activated, list, [list] { list->setCurrentRow(qMin(list->count() - 1, list->currentRow() + 1)); });
    connect(up, &QShortcut::activated, list, [list] { list->setCurrentRow(qMax(0, list->currentRow() - 1)); });
    incus()->get("/1.0/instances?recursion=1", d, [=](const Result &r) {
        for (const QJsonValue &i : r.arr()) {
            const QJsonObject o = i.toObject();
            entries->append({tr("%1  ·  %2").arg(o.value("name").toString(), o.value("status").toString()), {},
                             o.value("name").toString(),
                             o.value("type").toString() == "virtual-machine" ? "monitor" : "instances"});
        }
        fill();
    });
    fill();
    d->move(mapToGlobal(QPoint((width() - d->width()) / 2, 90)));
    d->show();
    edit->setFocus();
}
