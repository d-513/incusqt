#pragma once

#include <QHash>
#include <QMainWindow>

class InstanceDetail;
class QAction;
class QButtonGroup;
class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;
namespace Ui { class Selector; class Toasts; }

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    void showPage(const QString &key);
    void openInstance(const QString &name, const QString &tab);

private:
    void buildToolbar();
    void buildSidebar(QWidget *sidebar);
    void addNav(QVBoxLayout *layout, const QString &key, const QString &text, const QString &icon);
    QWidget *createPage(const QString &key);
    void closeInstance();
    void onConnectionChanged();
    void updateAdminButton();
    void updateOperations();
    void quickSwitch();
    void connectLocal(bool admin);

    QStackedWidget *m_stack;
    QWidget *m_statePage;
    QLabel *m_stateTitle, *m_stateDetail, *m_conn;
    QPushButton *m_retry;
    QToolButton *m_admin;
    QAction *m_remoteAction, *m_adminAction;
    Ui::Selector *m_remote, *m_project;
    QButtonGroup *m_navGroup;
    QHash<QString, QToolButton *> m_navButtons;
    QHash<QString, QWidget *> m_pages;
    QString m_current = QStringLiteral("instances");
    InstanceDetail *m_detail = nullptr;
    Ui::Toasts *m_toasts;
    QString m_pendingInstance, m_pendingTab, m_detailProject;
};
