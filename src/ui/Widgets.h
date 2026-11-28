// Small reusable widgets and dialogs.
#pragma once

#include <QDialog>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QWidget>
#include <functional>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QFrame;
class QLabel;
class QLayout;
class QLineEdit;
class QMenu;
class QPlainTextEdit;
class QPushButton;
class QTextDocument;
class QVBoxLayout;

namespace Ui {

enum { PillRole = Qt::UserRole + 20, SortRole, JsonRole, KeyRole };

QPushButton *button(const QString &text, const QString &icon = {}, const QString &kind = {});
QFrame *card(QLayout *inner);
QLabel *label(const QString &text, const char *objectName = nullptr);
bool confirm(QWidget *parent, const QString &title, const QString &text, const QString &action, bool danger = true);
QString prompt(QWidget *parent, const QString &title, const QString &label, const QString &value = {},
               const QString &action = QStringLiteral("OK"), bool *ok = nullptr);
void showText(QWidget *parent, const QString &title, const QString &text);
void highlightYaml(QTextDocument *document);

// Draws cells flagged with PillRole as coloured status pills.
class PillDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;
};

class Sparkline : public QWidget {
public:
    explicit Sparkline(const QString &title, const QColor &color, QWidget *parent = nullptr);
    void setFormatter(std::function<QString(double)> f) { m_format = std::move(f); }
    void setFixedMax(double max) { m_fixedMax = max; }
    void setDetail(const QString &detail) { m_detail = detail; update(); }
    void push(double value);
    void clear();
    QSize sizeHint() const override { return {260, 120}; }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QString m_title, m_detail;
    QColor m_color;
    QList<double> m_values;
    double m_fixedMax = 0;
    std::function<QString(double)> m_format;
};

// A flat button that shows the current choice and opens a menu of the others (projects, remotes).
class Selector : public QToolButton {
    Q_OBJECT
public:
    explicit Selector(QWidget *parent = nullptr);
    void setItems(const QStringList &items, const QString &current);
    void setCurrent(const QString &item);
    QString current() const { return text(); }

Q_SIGNALS:
    void picked(int index, const QString &item);

private:
    QMenu *m_menu;
};

class Toasts : public QObject {
public:
    explicit Toasts(QWidget *host);
    void show(const QString &message, int level);

protected:
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    void layout();
    QWidget *m_host;
    QList<QLabel *> m_items;
};

class FormDialog : public QDialog {
    Q_OBJECT
public:
    FormDialog(QWidget *parent, const QString &title, const QString &submit = QStringLiteral("Create"));
    QLineEdit *addText(const QString &key, const QString &label, const QString &value = {},
                       const QString &placeholder = {});
    QComboBox *addCombo(const QString &key, const QString &label, const QStringList &options,
                        const QString &current = {}, bool editable = false);
    QCheckBox *addCheck(const QString &key, const QString &label, bool checked = false);
    void addNote(const QString &text);
    void addRow(const QString &label, QWidget *w);
    void addSection(const QString &title);
    QString text(const QString &key) const;
    bool checked(const QString &key) const;
    // Return an error message to keep the dialog open.
    void setValidator(std::function<QString()> v) { m_validator = std::move(v); }
    void setError(const QString &error);
    QFormLayout *form() const { return m_form; }

private:
    QFormLayout *m_form;
    QLabel *m_error;
    QHash<QString, QWidget *> m_fields;
    std::function<QString()> m_validator;
};

class YamlDialog : public QDialog {
    Q_OBJECT
public:
    using Done = std::function<void(const QString &error)>;
    using Save = std::function<void(const QJsonValue &value, Done done)>;
    YamlDialog(QWidget *parent, const QString &title, const QString &yaml, Save save);
    void setNote(const QString &note);

private:
    QPlainTextEdit *m_edit;
    QLabel *m_error, *m_note;
    QPushButton *m_save;
};

// GET `path`, let the user edit the YAML, PUT it back.
void editResource(QWidget *parent, const QString &title, const QString &path);
// Edit a template as YAML and POST it to `path`.
void createFromYaml(QWidget *parent, const QString &title, const QString &path, const QJsonObject &tmpl);
// Remove read-only noise before showing an object as YAML.
QJsonObject editable(QJsonObject o);

} // namespace Ui

using Ui::FormDialog;
using Ui::YamlDialog;
