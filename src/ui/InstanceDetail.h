// Detail view of one instance: overview with live graphs, configuration,
// devices, snapshots, backups, file browser, terminal, console and logs.
#pragma once

#include <QJsonObject>
#include <QWidget>

class ConfigEditor;
class QLabel;
class QPushButton;
class QTabWidget;
class QTimer;
class QHBoxLayout;

class InstanceDetail : public QWidget {
    Q_OBJECT
public:
    explicit InstanceDetail(const QString &name, QWidget *parent = nullptr);
    QString instanceName() const { return m_name; }
    void openTab(const QString &tab);
    const QJsonObject &instance() const { return m_inst; }
    QString path() const;
    bool isVm() const { return m_inst.value("type").toString() == "virtual-machine"; }
    bool isRunning() const { return m_inst.value("status").toString() == "Running"; }
    // GET the instance, apply `mutate`, PUT it back.
    void update(const QString &title, std::function<void(QJsonObject &)> mutate, std::function<void(bool)> done = {});
    void reload();

Q_SIGNALS:
    void closeRequested();         // back button, or the instance was deleted
    void instanceChanged();        // m_inst was refreshed
    void stateSampled(const QJsonObject &state);

protected:
    void showEvent(QShowEvent *e) override;

private:
    void rebuildHeader();
    void pollState();

    QString m_name;
    QJsonObject m_inst;
    QLabel *m_title, *m_status, *m_subtitle;
    QHBoxLayout *m_actions;
    QTabWidget *m_tabs;
    ConfigEditor *m_config;
    QTimer *m_poll, *m_debounce;
    bool m_loaded = false;
};
