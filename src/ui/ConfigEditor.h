// Sectioned configuration form for an instance or a profile.
//
// Every option the server documents (/1.0/metadata/configuration) is listed
// with its description. An option that is not set on the object itself shows
// what it inherits and from where (a profile, or the Incus default) and stays
// untouched unless the user explicitly overrides it. Changes are staged and
// written in one request.
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QStringList>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QTreeWidget;
class QVBoxLayout;
struct OptionDoc;

class ConfigEditor : public QWidget {
    Q_OBJECT
public:
    enum Kind { Instance, Profile };
    ConfigEditor(Kind kind, const QString &apiPath, QWidget *parent = nullptr);

    // Feed the current server state. Ignored while there are unsaved edits.
    void setObject(const QJsonObject &object);
    void reload();
    bool isDirty() const { return changeCount() > 0; }
    void openSection(const QString &id);
    void automate(const QString &step); // scripted use and tests

Q_SIGNALS:
    void saved();

protected:
    void showEvent(QShowEvent *e) override;

private:
    struct Inherited { QString value, profile; bool found = false; };

    void loadFromObject();
    void buildNav();
    void scheduleRebuild();
    void rebuild();
    void updateSaveBar();
    int changeCount() const;
    void save();
    void revert();
    void setYamlMode(bool on);
    bool applyYaml(QString *error);
    QJsonObject staged() const;
    QJsonObject serverConfig() const;

    bool applies(const OptionDoc &doc) const;
    Inherited inherited(const QString &key) const;
    QJsonObject inheritedDevices(QHash<QString, QString> *sources = nullptr) const;

    void buildMain(QVBoxLayout *v);
    void buildOptions(QVBoxLayout *v, const QStringList &groups, const QString &filter);
    void buildUser(QVBoxLayout *v);
    void buildDevices(QVBoxLayout *v, const QString &category);
    QWidget *optionRow(const OptionDoc &doc);
    QWidget *deviceCard(const QString &name, const QJsonObject &device, const QString &source, bool local,
                        bool shadows);
    void editDevice(const QString &name, const QJsonObject &device, const QString &category);
    void addPatternKey(const QString &prefix);

    Kind m_kind;
    QString m_path;
    QJsonObject m_obj;                 // last server state
    QJsonObject m_config, m_devices;   // staged local config (without volatile/image keys) and devices
    QString m_description;
    QStringList m_profiles;            // staged profile order (instances)
    QHash<QString, QJsonObject> m_profileData;
    bool m_loaded = false, m_rebuildQueued = false, m_busy = false;
    QString m_section = QStringLiteral("main");
    QString m_focusKey;                // option whose editor should take focus after a rebuild

    QTreeWidget *m_nav;
    QLineEdit *m_search;
    QCheckBox *m_yamlToggle;
    QStackedWidget *m_stack;
    QScrollArea *m_scroll;
    QPlainTextEdit *m_yaml;
    QWidget *m_saveBar;
    QLabel *m_saveLabel;
    QPushButton *m_saveButton, *m_cancelButton;
};

// Opens a profile in the form editor.
void showProfileEditor(QWidget *parent, const QString &profile);
