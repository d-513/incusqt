// A list of API objects: header with title, filter and actions, a sortable
// table, live refresh from lifecycle events, context menu and bulk actions.
// Every section of the app (instances, profiles, networks, ...) is one of these
// configured with columns and actions.
#pragma once

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QWidget>
#include <functional>

class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSortFilterProxyModel;
class QStackedWidget;
class QStandardItemModel;
class QTimer;
class QTreeView;
struct Result;

using Rows = QList<QJsonObject>;

struct Column {
    QString title;
    std::function<QString(const QJsonObject &)> text;
    int width = 0;                                         // 0: stretch
    bool pill = false;                                     // draw as a status pill
    std::function<QVariant(const QJsonObject &)> sortKey;  // defaults to the text
    bool mono = false;
};

struct RowAction {
    QString text, icon;
    std::function<void(const Rows &)> run;
    std::function<bool(const QJsonObject &)> enabled; // per row; null = always
    bool single = false;    // only for exactly one selected row
    bool danger = false;
    bool toolbar = false;   // also show as a button when rows are selected
    bool separatorBefore = false;
};

class ResourcePage : public QWidget {
    Q_OBJECT
public:
    explicit ResourcePage(const QString &title, QWidget *parent = nullptr);

    void setTitle(const QString &title);
    void setNoun(const QString &singular, const QString &plural);
    void setEmptyHint(const QString &hint) { m_emptyHint = hint; }
    // API path (with recursion); evaluated on each refresh so it can depend on other state.
    void setEndpoint(std::function<QString()> endpoint) { m_endpoint = std::move(endpoint); }
    void setEndpoint(const QString &path) { m_endpoint = [path] { return path; }; }
    void setTransform(std::function<QJsonArray(const QJsonValue &)> t) { m_transform = std::move(t); }
    void setKey(std::function<QString(const QJsonObject &)> key) { m_key = std::move(key); }
    void setColumns(const QList<Column> &columns);
    void addAction(const RowAction &action) { m_actions.append(action); }
    QPushButton *addHeaderButton(const QString &text, const QString &icon, const QString &kind,
                                 std::function<void()> run);
    void addHeaderWidget(QWidget *w);
    void setActivate(std::function<void(const QJsonObject &)> a) { m_activate = std::move(a); }
    // Lifecycle action prefixes ("instance-", "profile-") that trigger a reload.
    void setEvents(const QStringList &prefixes) { m_events = prefixes; }
    void setPolling(int ms);
    void setEmbedded(); // compact header for use inside tabs/dialogs

    Rows selection() const;
    Rows rows() const { return m_rows; }
    void refresh();
    void markDirty();

Q_SIGNALS:
    void loaded();

protected:
    void showEvent(QShowEvent *e) override;

private:
    void populate(const Rows &rows);
    void updateSelectionBar();
    void showMenu(const QPoint &pos);
    bool actionApplies(const RowAction &a, const Rows &sel) const;
    void setState(const QString &title, const QString &detail, bool error);
    bool hasMenuColumn() const { return !m_actions.isEmpty(); }

    QString m_singular = QStringLiteral("item"), m_plural = QStringLiteral("items"), m_emptyHint;
    std::function<QString()> m_endpoint;
    std::function<QJsonArray(const QJsonValue &)> m_transform;
    std::function<QString(const QJsonObject &)> m_key;
    std::function<void(const QJsonObject &)> m_activate;
    QList<Column> m_columns;
    QList<RowAction> m_actions;
    QStringList m_events;
    Rows m_rows;
    bool m_dirty = true, m_loading = false, m_reloadQueued = false, m_loadedOnce = false;
    int m_generation = 0;
    QString m_lastActivated;
    QElapsedTimer m_activateClock;

    QLabel *m_title, *m_subtitle, *m_stateTitle, *m_stateDetail;
    QLineEdit *m_filter;
    QHBoxLayout *m_headerButtons, *m_selectionBar, *m_header;
    QWidget *m_selectionHost, *m_headerHost;
    QStackedWidget *m_stack;
    QTreeView *m_view;
    QStandardItemModel *m_model;
    QSortFilterProxyModel *m_proxy;
    QTimer *m_debounce, *m_poll = nullptr;
};
