#include "ResourcePage.h"

#include "Theme.h"
#include "Widgets.h"
#include "core/IncusClient.h"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QSortFilterProxyModel>
#include <QStackedWidget>
#include <QStyle>
#include <QStandardItemModel>
#include <QTimer>
#include <QTreeView>

ResourcePage::ResourcePage(const QString &title, QWidget *parent) : QWidget(parent)
{
    setObjectName("page");
    m_key = [](const QJsonObject &o) { return o.value("name").toString(); };

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_headerHost = new QWidget;
    m_header = new QHBoxLayout(m_headerHost);
    m_header->setContentsMargins(28, 20, 28, 18);
    m_header->setSpacing(8);
    auto *titles = new QVBoxLayout;
    titles->setSpacing(1);
    m_title = Ui::label(title, "pageTitle");
    m_subtitle = Ui::label({}, "pageSubtitle");
    titles->addWidget(m_title);
    titles->addWidget(m_subtitle);
    m_header->addLayout(titles);
    m_header->addStretch();

    m_selectionHost = new QWidget;
    m_selectionBar = new QHBoxLayout(m_selectionHost);
    m_selectionBar->setContentsMargins(0, 0, 6, 0);
    m_selectionBar->setSpacing(6);
    m_header->addWidget(m_selectionHost);

    m_filter = new QLineEdit;
    m_filter->setPlaceholderText(tr("Filter"));
    m_filter->setClearButtonEnabled(true);
    m_filter->addAction(Theme::icon("search", Theme::c().faint, 15), QLineEdit::LeadingPosition);
    m_filter->setFixedWidth(210);
    m_header->addWidget(m_filter);

    m_headerButtons = new QHBoxLayout;
    m_headerButtons->setSpacing(8);
    m_header->addLayout(m_headerButtons);
    auto *reload = Ui::button({}, "refresh", "flat");
    reload->setToolTip(tr("Reload (F5)"));
    connect(reload, &QPushButton::clicked, this, &ResourcePage::refresh);
    m_header->addWidget(reload);
    root->addWidget(m_headerHost);

    m_stack = new QStackedWidget;
    root->addWidget(m_stack, 1);

    m_model = new QStandardItemModel(this);
    m_proxy = new QSortFilterProxyModel(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_proxy->setFilterKeyColumn(-1);
    m_proxy->setSortRole(Ui::SortRole);
    m_proxy->setSortCaseSensitivity(Qt::CaseInsensitive);

    m_view = new QTreeView;
    m_view->setObjectName("flush");
    m_view->setModel(m_proxy);
    m_view->setRootIsDecorated(false);
    m_view->setItemsExpandable(false);
    m_view->setUniformRowHeights(true);
    m_view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_view->setMouseTracking(true);
    m_view->setSortingEnabled(true);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setItemDelegate(new Ui::PillDelegate(m_view));
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setAllColumnsShowFocus(true);
    m_view->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_view->header()->setStretchLastSection(true);
    m_view->header()->setHighlightSections(false);
    m_view->header()->setSectionsMovable(false);
    m_view->header()->setMinimumSectionSize(70);
    m_stack->addWidget(m_view);

    auto *state = new QWidget;
    auto *sv = new QVBoxLayout(state);
    sv->addStretch(2);
    m_stateTitle = Ui::label({}, "emptyTitle");
    m_stateTitle->setAlignment(Qt::AlignCenter);
    m_stateDetail = Ui::label({}, "muted");
    m_stateDetail->setAlignment(Qt::AlignCenter);
    m_stateDetail->setWordWrap(true);
    sv->addWidget(m_stateTitle);
    sv->addWidget(m_stateDetail);
    sv->addStretch(3);
    m_stack->addWidget(state);

    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(250);
    connect(m_debounce, &QTimer::timeout, this, &ResourcePage::refresh);

    connect(m_filter, &QLineEdit::textChanged, m_proxy, &QSortFilterProxyModel::setFilterFixedString);
    connect(m_view, &QTreeView::customContextMenuRequested, this, &ResourcePage::showMenu);
    auto activate = [this](const QModelIndex &idx) {
        if (!m_activate)
            return;
        // A double click also delivers a click; open only once.
        const QString key = m_proxy->index(idx.row(), 0).data(Ui::KeyRole).toString();
        if (key == m_lastActivated && m_activateClock.isValid() && m_activateClock.elapsed() < 600)
            return;
        m_lastActivated = key;
        m_activateClock.restart();
        m_activate(m_proxy->index(idx.row(), 0).data(Ui::JsonRole).toJsonObject());
    };
    connect(m_view, &QTreeView::activated, this, activate);
    connect(m_view, &QTreeView::clicked, this, [this, activate](const QModelIndex &idx) {
        const bool plain = QGuiApplication::keyboardModifiers() == Qt::NoModifier;
        if (hasMenuColumn() && idx.column() == m_columns.size()) {
            // The trailing "more" cell opens the same menu as a right click.
            const QRect cell = m_view->visualRect(idx);
            showMenu(QPoint(cell.left(), cell.bottom()));
        } else if (idx.column() == 0 && plain) {
            activate(idx); // the name works like a link
        }
    });
    connect(m_view, &QTreeView::entered, this, [this](const QModelIndex &idx) {
        const bool link = (idx.column() == 0 && m_activate) || (hasMenuColumn() && idx.column() == m_columns.size());
        m_view->viewport()->setCursor(link ? Qt::PointingHandCursor : Qt::ArrowCursor);
    });
    connect(m_view, &QTreeView::viewportEntered, this, [this] { m_view->viewport()->unsetCursor(); });
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &ResourcePage::updateSelectionBar);
    auto *f5 = new QShortcut(QKeySequence::Refresh, this);
    f5->setContext(Qt::WidgetWithChildrenShortcut);
    connect(f5, &QShortcut::activated, this, &ResourcePage::refresh);
    auto *find = new QShortcut(QKeySequence::Find, this);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find, &QShortcut::activated, m_filter, [this] { m_filter->setFocus(); m_filter->selectAll(); });

    connect(incus(), &IncusClient::lifecycle, this, [this](const QString &action, const QString &) {
        for (const QString &prefix : std::as_const(m_events)) {
            if (action.startsWith(prefix)) {
                markDirty();
                return;
            }
        }
    });
    connect(incus(), &IncusClient::projectChanged, this, [this] {
        m_loadedOnce = false;
        markDirty();
    });
}

void ResourcePage::setTitle(const QString &title) { m_title->setText(title); }

void ResourcePage::setNoun(const QString &singular, const QString &plural)
{
    m_singular = singular;
    m_plural = plural;
}

void ResourcePage::setEmbedded()
{
    // Inside a tab or dialog the list is a card again rather than running to the window edges.
    m_header->setContentsMargins(0, 0, 0, 14);
    m_view->setObjectName(QString());
    m_view->style()->unpolish(m_view);
    m_view->style()->polish(m_view);
    m_title->hide();
    m_subtitle->setObjectName("muted");
}

void ResourcePage::setColumns(const QList<Column> &columns)
{
    m_columns = columns;
    QStringList titles;
    for (const Column &c : columns)
        titles << c.title;
    titles << QString(); // row menu
    m_model->setColumnCount(titles.size());
    m_model->setHorizontalHeaderLabels(titles);
    m_view->setColumnWidth(columns.size(), 46);
    m_view->header()->setSectionResizeMode(columns.size(), QHeaderView::Fixed);
    for (int i = 0; i < columns.size(); ++i) {
        if (columns[i].width > 0)
            m_view->setColumnWidth(i, columns[i].width);
    }
    // Give the flexible column whatever is left.
    for (int i = 0; i < columns.size(); ++i) {
        if (columns[i].width == 0) {
            m_view->header()->setStretchLastSection(false);
            m_view->header()->setSectionResizeMode(i, QHeaderView::Stretch);
            break;
        }
    }
    m_view->sortByColumn(0, Qt::AscendingOrder);
}

QPushButton *ResourcePage::addHeaderButton(const QString &text, const QString &icon, const QString &kind,
                                           std::function<void()> run)
{
    auto *b = Ui::button(text, icon, kind);
    connect(b, &QPushButton::clicked, this, [run] { run(); });
    m_headerButtons->addWidget(b);
    return b;
}

void ResourcePage::addHeaderWidget(QWidget *w)
{
    m_header->insertWidget(m_header->indexOf(m_filter), w);
}

void ResourcePage::setPolling(int ms)
{
    if (!m_poll) {
        m_poll = new QTimer(this);
        connect(m_poll, &QTimer::timeout, this, [this] {
            if (isVisible() && !m_loading)
                refresh();
        });
    }
    m_poll->start(ms);
}

void ResourcePage::markDirty()
{
    m_dirty = true;
    if (isVisible())
        m_debounce->start();
}

void ResourcePage::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    if (m_dirty)
        refresh();
}

void ResourcePage::setState(const QString &title, const QString &detail, bool error)
{
    m_stateTitle->setText(title);
    m_stateDetail->setText(detail);
    m_stateTitle->setStyleSheet(error ? QStringLiteral("color: %1;").arg(Theme::c().red.name()) : QString());
    m_stack->setCurrentIndex(1);
}

void ResourcePage::refresh()
{
    if (!m_endpoint || !incus()->isConnected()) {
        m_dirty = true;
        return;
    }
    if (m_loading) {
        m_reloadQueued = true;
        return;
    }
    m_dirty = false;
    m_loading = true;
    const int gen = ++m_generation;
    if (!m_loadedOnce)
        setState(tr("Loading…"), {}, false);
    incus()->get(m_endpoint(), this, [this, gen](const Result &r) {
        m_loading = false;
        if (gen != m_generation)
            return;
        if (!r.ok) {
            m_rows.clear();
            m_model->removeRows(0, m_model->rowCount());
            m_subtitle->clear();
            const bool forbidden = r.code == 403;
            setState(forbidden ? tr("Not available with your current access") : tr("Could not load %1").arg(m_plural),
                     forbidden ? tr("%1\nUnlock administrator access from the sidebar to manage this.").arg(r.error)
                               : r.error,
                     !forbidden);
            updateSelectionBar();
        } else {
            m_loadedOnce = true;
            Rows rows;
            const QJsonArray arr = m_transform ? m_transform(r.data) : r.arr();
            rows.reserve(arr.size());
            for (const QJsonValue &v : arr)
                rows << v.toObject();
            populate(rows);
        }
        Q_EMIT loaded();
        if (m_reloadQueued) {
            m_reloadQueued = false;
            m_debounce->start();
        }
    });
}

void ResourcePage::populate(const Rows &rows)
{
    m_rows = rows;

    // Preserve selection and scroll position across reloads.
    QSet<QString> selected;
    for (const QJsonObject &o : selection())
        selected << m_key(o);
    const QString current = m_view->currentIndex().isValid()
        ? m_proxy->index(m_view->currentIndex().row(), 0).data(Ui::KeyRole).toString() : QString();
    const int scroll = m_view->verticalScrollBar()->value();

    QSignalBlocker block(m_view->selectionModel());
    m_model->removeRows(0, m_model->rowCount());
    const QIcon more = Theme::icon("more", Theme::c().muted, 18);
    for (const QJsonObject &o : rows) {
        QList<QStandardItem *> items;
        for (const Column &c : std::as_const(m_columns)) {
            const QString text = c.text(o);
            auto *it = new QStandardItem(text);
            it->setData(c.sortKey ? c.sortKey(o) : QVariant(text), Ui::SortRole);
            if (c.pill)
                it->setData(true, Ui::PillRole);
            it->setToolTip(text.size() > 24 ? text : QString());
            items << it;
        }
        if (!items.isEmpty()) {
            items.first()->setData(o, Ui::JsonRole);
            items.first()->setData(m_key(o), Ui::KeyRole);
            QFont f = items.first()->font();
            f.setWeight(QFont::DemiBold);
            items.first()->setFont(f);
        }
        auto *menu = new QStandardItem;
        if (hasMenuColumn()) {
            menu->setIcon(more);
            menu->setToolTip(tr("Actions"));
        }
        items << menu;
        m_model->appendRow(items);
    }

    QItemSelection sel;
    for (int r = 0; r < m_proxy->rowCount(); ++r) {
        const QModelIndex idx = m_proxy->index(r, 0);
        const QString key = idx.data(Ui::KeyRole).toString();
        if (selected.contains(key))
            sel.select(idx, m_proxy->index(r, m_proxy->columnCount() - 1));
        if (key == current && !current.isEmpty())
            m_view->selectionModel()->setCurrentIndex(idx, QItemSelectionModel::NoUpdate);
    }
    m_view->selectionModel()->select(sel, QItemSelectionModel::ClearAndSelect);
    m_view->verticalScrollBar()->setValue(scroll);
    block.unblock();

    m_subtitle->setText(rows.size() == 1 ? tr("1 %1").arg(m_singular) : tr("%1 %2").arg(rows.size()).arg(m_plural));
    if (rows.isEmpty())
        setState(tr("No %1").arg(m_plural), m_emptyHint, false);
    else
        m_stack->setCurrentIndex(0);
    updateSelectionBar();
}

Rows ResourcePage::selection() const
{
    Rows out;
    const QModelIndexList rows = m_view->selectionModel()->selectedRows(0);
    for (const QModelIndex &idx : rows)
        out << idx.data(Ui::JsonRole).toJsonObject();
    return out;
}

bool ResourcePage::actionApplies(const RowAction &a, const Rows &sel) const
{
    if (sel.isEmpty() || (a.single && sel.size() != 1))
        return false;
    if (!a.enabled)
        return true;
    for (const QJsonObject &o : sel)
        if (a.enabled(o))
            return true; // bulk actions skip rows they do not apply to
    return false;
}

static Rows applicable(const RowAction &a, const Rows &sel)
{
    if (!a.enabled)
        return sel;
    Rows out;
    for (const QJsonObject &o : sel)
        if (a.enabled(o))
            out << o;
    return out;
}

void ResourcePage::updateSelectionBar()
{
    while (QLayoutItem *item = m_selectionBar->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    const Rows sel = selection();
    if (sel.isEmpty())
        return;
    if (sel.size() > 1)
        m_selectionBar->addWidget(Ui::label(tr("%1 selected").arg(sel.size()), "muted"));
    for (const RowAction &a : std::as_const(m_actions)) {
        if (!a.toolbar || !actionApplies(a, sel))
            continue;
        auto *b = Ui::button(a.text, a.icon, a.danger ? "danger" : QString());
        connect(b, &QPushButton::clicked, this, [this, a] {
            const Rows now = applicable(a, selection());
            if (!now.isEmpty())
                a.run(now);
        });
        m_selectionBar->addWidget(b);
    }
}

void ResourcePage::showMenu(const QPoint &pos)
{
    const Rows sel = selection();
    if (sel.isEmpty() || m_actions.isEmpty())
        return;
    QMenu menu(this);
    for (const RowAction &a : std::as_const(m_actions)) {
        if (a.single && sel.size() != 1)
            continue;
        if (a.separatorBefore && !menu.isEmpty())
            menu.addSeparator();
        QAction *act = menu.addAction(Theme::icon(a.icon, a.danger ? Theme::c().red : Theme::c().muted, 16), a.text);
        act->setEnabled(actionApplies(a, sel));
        connect(act, &QAction::triggered, this, [a, sel] { a.run(applicable(a, sel)); });
    }
    menu.exec(m_view->viewport()->mapToGlobal(pos));
}
