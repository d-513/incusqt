#include "Widgets.h"

#include "Theme.h"
#include "core/IncusClient.h"
#include "core/Yaml.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFormLayout>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QLabel>
#include <QLineEdit>
#include <QActionGroup>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTimer>
#include <QVBoxLayout>

namespace Ui {

QPushButton *button(const QString &text, const QString &icon, const QString &kind)
{
    auto *b = new QPushButton(text);
    if (!kind.isEmpty())
        b->setProperty("kind", kind);
    if (!icon.isEmpty()) {
        const auto &k = Theme::c();
        const QColor col = kind == "primary" ? k.onAccent : kind == "danger" ? k.red : k.muted;
        b->setIcon(Theme::icon(icon, col, 16));
        b->setIconSize({16, 16});
    }
    b->setCursor(Qt::PointingHandCursor);
    b->setAutoDefault(false);
    return b;
}

QLabel *label(const QString &text, const char *objectName)
{
    auto *l = new QLabel(text);
    if (objectName)
        l->setObjectName(QLatin1String(objectName));
    return l;
}

QFrame *card(QLayout *inner)
{
    auto *f = new QFrame;
    f->setObjectName("card");
    inner->setContentsMargins(16, 14, 16, 14);
    f->setLayout(inner);
    return f;
}

bool confirm(QWidget *parent, const QString &title, const QString &text, const QString &action, bool danger)
{
    QDialog d(parent);
    d.setWindowTitle(title);
    auto *v = new QVBoxLayout(&d);
    v->setContentsMargins(22, 20, 22, 18);
    v->setSpacing(10);
    auto *t = label(title, "dialogTitle");
    v->addWidget(t);
    auto *body = label(text);
    body->setWordWrap(true);
    body->setMinimumWidth(380);
    body->setTextFormat(Qt::RichText);
    v->addWidget(body);
    v->addSpacing(8);
    auto *row = new QHBoxLayout;
    row->addStretch();
    auto *cancel = button(QObject::tr("Cancel"));
    auto *ok = button(action, {}, danger ? "danger" : "primary");
    row->addWidget(cancel);
    row->addWidget(ok);
    v->addLayout(row);
    QObject::connect(cancel, &QPushButton::clicked, &d, &QDialog::reject);
    QObject::connect(ok, &QPushButton::clicked, &d, &QDialog::accept);
    ok->setDefault(!danger);
    cancel->setDefault(danger);
    return d.exec() == QDialog::Accepted;
}

QString prompt(QWidget *parent, const QString &title, const QString &labelText, const QString &value,
               const QString &action, bool *ok)
{
    FormDialog d(parent, title, action);
    auto *e = d.addText("v", labelText, value);
    e->selectAll();
    const bool accepted = d.exec() == QDialog::Accepted;
    if (ok)
        *ok = accepted;
    return accepted ? d.text("v").trimmed() : QString();
}

void showText(QWidget *parent, const QString &title, const QString &text)
{
    auto *d = new QDialog(parent);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(title);
    d->resize(820, 560);
    auto *v = new QVBoxLayout(d);
    auto *e = new QPlainTextEdit(text);
    e->setReadOnly(true);
    e->setFont(Theme::mono());
    e->setLineWrapMode(QPlainTextEdit::NoWrap);
    v->addWidget(e);
    auto *row = new QHBoxLayout;
    row->addStretch();
    auto *close = button(QObject::tr("Close"));
    row->addWidget(close);
    v->addLayout(row);
    QObject::connect(close, &QPushButton::clicked, d, &QDialog::close);
    d->show();
}

// ---------------------------------------------------------------- Selector

Selector::Selector(QWidget *parent) : QToolButton(parent), m_menu(new QMenu(this))
{
    setProperty("hasMenu", true);
    setAutoRaise(true);
    setPopupMode(QToolButton::InstantPopup);
    setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    setFocusPolicy(Qt::NoFocus); // like the toolbar's own buttons
    setMenu(m_menu);
}

void Selector::setItems(const QStringList &items, const QString &current)
{
    m_menu->clear();
    auto *group = new QActionGroup(m_menu);
    for (int i = 0; i < items.size(); ++i) {
        QAction *a = m_menu->addAction(items[i]);
        a->setCheckable(true);
        group->addAction(a);
        connect(a, &QAction::triggered, this, [this, i, item = items[i]] {
            setText(item);
            Q_EMIT picked(i, item);
        });
    }
    setCurrent(current);
}

void Selector::setCurrent(const QString &item)
{
    setText(item);
    for (QAction *a : m_menu->actions())
        a->setChecked(a->text() == item);
}

// ---------------------------------------------------------------- PillDelegate

void PillDelegate::paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &idx) const
{
    if (!idx.data(PillRole).toBool()) {
        QStyledItemDelegate::paint(p, option, idx);
        return;
    }
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, idx);
    const QString text = opt.text;
    opt.text.clear();
    opt.widget->style()->drawControl(QStyle::CE_ItemViewItem, &opt, p, opt.widget);
    if (text.isEmpty())
        return;
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    QFont f = opt.font;
    f.setPointSizeF(f.pointSizeF() - 0.5);
    f.setWeight(QFont::DemiBold);
    p->setFont(f);
    const QColor col = Theme::statusColor(text);
    const QFontMetrics fm(f);
    const int w = fm.horizontalAdvance(text) + 26;
    const int h = fm.height() + 6;
    QRectF r(opt.rect.left() + 8, opt.rect.center().y() - h / 2.0 + 0.5, w, h);
    QColor bg = col;
    bg.setAlphaF(Theme::c().dark ? 0.16 : 0.13);
    p->setPen(Qt::NoPen);
    p->setBrush(bg);
    p->drawRoundedRect(r, h / 2.0, h / 2.0);
    p->setBrush(col);
    p->drawEllipse(QPointF(r.left() + 10, r.center().y()), 3, 3);
    p->setPen(Theme::c().dark ? col.lighter(125) : col.darker(125));
    p->drawText(r.adjusted(18, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, text);
    p->restore();
}

// ---------------------------------------------------------------- Sparkline

Sparkline::Sparkline(const QString &title, const QColor &color, QWidget *parent)
    : QWidget(parent), m_title(title), m_color(color)
{
    setMinimumHeight(110);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void Sparkline::push(double value)
{
    m_values.append(value);
    while (m_values.size() > 90)
        m_values.removeFirst();
    update();
}

void Sparkline::clear()
{
    m_values.clear();
    update();
}

void Sparkline::paintEvent(QPaintEvent *)
{
    const auto &k = Theme::c();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(k.border);
    p.setBrush(k.panel);
    p.drawRoundedRect(r, 10, 10);

    QFont small = font();
    small.setPointSizeF(small.pointSizeF() - 1);
    p.setFont(small);
    p.setPen(k.muted);
    p.drawText(QRectF(14, 10, width() - 28, 18), Qt::AlignLeft | Qt::AlignVCenter, m_title);
    if (!m_detail.isEmpty())
        p.drawText(QRectF(14, 10, width() - 28, 18), Qt::AlignRight | Qt::AlignVCenter, m_detail);

    const double current = m_values.isEmpty() ? 0 : m_values.last();
    QFont big = font();
    big.setPointSizeF(big.pointSizeF() + 5);
    big.setWeight(QFont::DemiBold);
    p.setFont(big);
    p.setPen(k.text);
    const QString value = m_values.isEmpty() ? QStringLiteral("–") : m_format ? m_format(current) : QString::number(current);
    p.drawText(QRectF(14, 30, width() - 28, 28), Qt::AlignLeft | Qt::AlignVCenter, value);

    const QRectF plot(14, 64, width() - 28, height() - 76);
    if (m_values.size() < 2 || plot.height() < 8)
        return;
    double max = m_fixedMax;
    if (max <= 0) {
        for (double v : m_values)
            max = qMax(max, v);
        max = max <= 0 ? 1 : max * 1.15;
    }
    const double step = plot.width() / 89.0;
    const double x0 = plot.right() - step * (m_values.size() - 1);
    QPainterPath line;
    for (int i = 0; i < m_values.size(); ++i) {
        const QPointF pt(x0 + i * step, plot.bottom() - qBound(0.0, m_values[i] / max, 1.0) * plot.height());
        if (i == 0)
            line.moveTo(pt);
        else
            line.lineTo(pt);
    }
    QPainterPath area = line;
    area.lineTo(plot.right(), plot.bottom());
    area.lineTo(x0, plot.bottom());
    area.closeSubpath();
    QLinearGradient g(0, plot.top(), 0, plot.bottom());
    QColor top = m_color, bottom = m_color;
    top.setAlphaF(0.30);
    bottom.setAlphaF(0.0);
    g.setColorAt(0, top);
    g.setColorAt(1, bottom);
    p.fillPath(area, g);
    p.setPen(QPen(m_color, 1.6));
    p.setBrush(Qt::NoBrush);
    p.drawPath(line);
}

// ---------------------------------------------------------------- Toasts

Toasts::Toasts(QWidget *host) : QObject(host), m_host(host)
{
    host->installEventFilter(this);
}

void Toasts::show(const QString &message, int level)
{
    const auto &k = Theme::c();
    const QColor col = level == IncusClient::Error ? k.red : level == IncusClient::Success ? k.green : k.blue;
    auto *l = new QLabel(m_host);
    l->setObjectName("toast");
    l->setTextFormat(Qt::RichText);
    l->setWordWrap(true);
    l->setText(QStringLiteral("<span style='color:%1'>●</span>&nbsp;&nbsp;%2").arg(col.name(), message.toHtmlEscaped()));
    l->setFixedWidth(qMin(420, qMax(240, m_host->width() - 48)));
    l->adjustSize();
    l->setCursor(Qt::PointingHandCursor);
    l->installEventFilter(this);
    auto *fx = new QGraphicsOpacityEffect(l);
    l->setGraphicsEffect(fx);
    auto *fade = new QPropertyAnimation(fx, "opacity", l);
    fade->setDuration(180);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->start(QAbstractAnimation::DeleteWhenStopped);
    l->show();
    l->raise();
    m_items.append(l);
    while (m_items.size() > 5)
        delete m_items.takeFirst();
    layout();
    QTimer::singleShot(level == IncusClient::Error ? 9000 : 3500, l, [this, l, fx] {
        auto *out = new QPropertyAnimation(fx, "opacity", l);
        out->setDuration(220);
        out->setEndValue(0.0);
        connect(out, &QPropertyAnimation::finished, l, [this, l] {
            m_items.removeAll(l);
            l->deleteLater();
            layout();
        });
        out->start();
    });
}

void Toasts::layout()
{
    int y = m_host->height() - 18;
    for (int i = m_items.size() - 1; i >= 0; --i) {
        QLabel *l = m_items[i];
        y -= l->height();
        l->move(m_host->width() - l->width() - 18, y);
        y -= 8;
    }
}

bool Toasts::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_host && e->type() == QEvent::Resize)
        layout();
    if (e->type() == QEvent::MouseButtonPress) {
        if (auto *l = qobject_cast<QLabel *>(o); l && m_items.contains(l)) {
            m_items.removeAll(l);
            l->deleteLater();
            layout();
            return true;
        }
    }
    return QObject::eventFilter(o, e);
}

// ---------------------------------------------------------------- FormDialog

FormDialog::FormDialog(QWidget *parent, const QString &title, const QString &submit) : QDialog(parent)
{
    setWindowTitle(title);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(22, 20, 22, 18);
    v->setSpacing(12);
    auto *t = label(title, "dialogTitle");
    v->addWidget(t);
    m_form = new QFormLayout;
    m_form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_form->setHorizontalSpacing(16);
    m_form->setVerticalSpacing(10);
    m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    v->addLayout(m_form);
    m_error = label({}, "errorBanner");
    m_error->setWordWrap(true);
    m_error->hide();
    v->addWidget(m_error);
    v->addStretch();
    auto *row = new QHBoxLayout;
    row->addStretch();
    auto *cancel = button(tr("Cancel"));
    auto *ok = button(submit, {}, "primary");
    ok->setDefault(true);
    row->addWidget(cancel);
    row->addWidget(ok);
    v->addLayout(row);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(ok, &QPushButton::clicked, this, [this] {
        const QString err = m_validator ? m_validator() : QString();
        if (err.isEmpty())
            accept();
        else
            setError(err);
    });
    setMinimumWidth(460);
}

void FormDialog::setError(const QString &error)
{
    m_error->setText(error);
    m_error->setVisible(!error.isEmpty());
}

QLineEdit *FormDialog::addText(const QString &key, const QString &labelText, const QString &value,
                               const QString &placeholder)
{
    auto *e = new QLineEdit(value);
    e->setPlaceholderText(placeholder);
    m_form->addRow(labelText, e);
    m_fields.insert(key, e);
    return e;
}

QComboBox *FormDialog::addCombo(const QString &key, const QString &labelText, const QStringList &options,
                                const QString &current, bool editable)
{
    auto *c = new QComboBox;
    c->addItems(options);
    c->setEditable(editable);
    if (!current.isEmpty()) {
        if (editable)
            c->setCurrentText(current);
        else
            c->setCurrentIndex(qMax(0, options.indexOf(current)));
    }
    m_form->addRow(labelText, c);
    m_fields.insert(key, c);
    return c;
}

QCheckBox *FormDialog::addCheck(const QString &key, const QString &labelText, bool checked)
{
    auto *c = new QCheckBox(labelText);
    c->setChecked(checked);
    m_form->addRow(QString(), c);
    m_fields.insert(key, c);
    return c;
}

void FormDialog::addNote(const QString &text)
{
    auto *l = label(text, "muted");
    l->setWordWrap(true);
    m_form->addRow(l);
}

void FormDialog::addSection(const QString &title)
{
    auto *l = label(title, "sectionTitle");
    l->setContentsMargins(0, 6, 0, 0);
    m_form->addRow(l);
}

void FormDialog::addRow(const QString &labelText, QWidget *w)
{
    m_form->addRow(labelText, w);
}

QString FormDialog::text(const QString &key) const
{
    QWidget *w = m_fields.value(key);
    if (auto *e = qobject_cast<QLineEdit *>(w))
        return e->text();
    if (auto *c = qobject_cast<QComboBox *>(w))
        return c->currentText();
    return {};
}

bool FormDialog::checked(const QString &key) const
{
    auto *c = qobject_cast<QCheckBox *>(m_fields.value(key));
    return c && c->isChecked();
}

// ---------------------------------------------------------------- YamlDialog

namespace {
class YamlHighlighter : public QSyntaxHighlighter {
public:
    using QSyntaxHighlighter::QSyntaxHighlighter;

protected:
    void highlightBlock(const QString &text) override
    {
        const auto &k = Theme::c();
        static const QRegularExpression key(QStringLiteral("^(\\s*-?\\s*)([^\\s#:][^:#]*)(:)(\\s|$)"));
        static const QRegularExpression comment(QStringLiteral("(^|\\s)#.*$"));
        const auto m = key.match(text);
        if (m.hasMatch()) {
            QTextCharFormat f;
            f.setForeground(k.blue);
            setFormat(m.capturedStart(2), m.capturedLength(2), f);
            const QString rest = text.mid(m.capturedEnd(3)).trimmed();
            QTextCharFormat v;
            if (rest.startsWith('"') || rest.startsWith('\''))
                v.setForeground(k.green);
            else if (rest == "true" || rest == "false" || rest == "null")
                v.setForeground(k.violet);
            else
                v.setForeground(k.text);
            setFormat(m.capturedEnd(3), text.size() - m.capturedEnd(3), v);
        }
        const auto cm = comment.match(text);
        if (cm.hasMatch()) {
            QTextCharFormat f;
            f.setForeground(k.faint);
            setFormat(cm.capturedStart(), cm.capturedLength(), f);
        }
    }
};
} // namespace

void highlightYaml(QTextDocument *document) { new YamlHighlighter(document); }

YamlDialog::YamlDialog(QWidget *parent, const QString &title, const QString &yaml, Save save) : QDialog(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(title);
    resize(780, 640);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(18, 16, 18, 16);
    v->setSpacing(10);
    auto *t = label(title, "dialogTitle");
    v->addWidget(t);
    m_note = label({}, "muted");
    m_note->setWordWrap(true);
    m_note->hide();
    v->addWidget(m_note);
    m_edit = new QPlainTextEdit(yaml);
    m_edit->setFont(Theme::mono());
    m_edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_edit->setTabChangesFocus(false);
    m_edit->setTabStopDistance(QFontMetricsF(m_edit->font()).horizontalAdvance(' ') * 2);
    new YamlHighlighter(m_edit->document());
    v->addWidget(m_edit, 1);
    m_error = label({}, "errorBanner");
    m_error->setWordWrap(true);
    m_error->hide();
    v->addWidget(m_error);
    auto *row = new QHBoxLayout;
    row->addStretch();
    auto *cancel = button(tr("Cancel"));
    m_save = button(tr("Save"), {}, "primary");
    row->addWidget(cancel);
    row->addWidget(m_save);
    v->addLayout(row);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_save, &QPushButton::clicked, this, [this, save] {
        QString err;
        const QJsonValue value = Yaml::parse(m_edit->toPlainText(), &err);
        if (value.isUndefined() || !value.isObject()) {
            m_error->setText(err.isEmpty() ? tr("The document must be a YAML mapping.") : err);
            m_error->show();
            return;
        }
        m_save->setEnabled(false);
        m_error->hide();
        QPointer<YamlDialog> self(this);
        save(value, [self](const QString &error) {
            if (!self)
                return;
            self->m_save->setEnabled(true);
            if (error.isEmpty()) {
                self->accept();
            } else {
                self->m_error->setText(error);
                self->m_error->show();
            }
        });
    });
}

void YamlDialog::setNote(const QString &note)
{
    m_note->setText(note);
    m_note->setVisible(!note.isEmpty());
}

QJsonObject editable(QJsonObject o)
{
    for (const char *key : {"expanded_config", "expanded_devices", "state", "snapshots", "backups", "used_by",
                            "status", "status_code", "created_at", "last_used_at", "locations", "managed"})
        o.remove(QLatin1String(key));
    return o;
}

void editResource(QWidget *parent, const QString &title, const QString &path)
{
    QPointer<QWidget> guard(parent);
    incus()->get(path, parent, [=](const Result &r) {
        if (!guard)
            return;
        if (!r.ok) {
            incus()->notify(QObject::tr("Could not load %1: %2").arg(title, r.error), IncusClient::Error);
            return;
        }
        const QString etag = QString::fromLatin1(r.http.headers.value("etag"));
        auto *d = new YamlDialog(guard, QObject::tr("Edit %1").arg(title), Yaml::dump(editable(r.obj())),
                                 [=](const QJsonValue &value, YamlDialog::Done done) {
            incus()->run(QObject::tr("Save %1").arg(title), "PUT", path, value, nullptr,
                         [done](const Result &res) { done(res.ok ? QString() : res.error); });
        });
        Q_UNUSED(etag);
        d->open();
    });
}

void createFromYaml(QWidget *parent, const QString &title, const QString &path, const QJsonObject &tmpl)
{
    auto *d = new YamlDialog(parent, title, Yaml::dump(tmpl), [=](const QJsonValue &value, YamlDialog::Done done) {
        incus()->run(title, "POST", path, value, nullptr,
                     [done](const Result &res) { done(res.ok ? QString() : res.error); });
    });
    d->open();
}

} // namespace Ui
