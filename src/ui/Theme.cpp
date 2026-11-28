#include "Theme.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QFontDatabase>
#include <QHash>
#include <algorithm>
#include <QPainter>
#include <QPalette>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QSvgRenderer>

namespace Theme {

// Colours the desktop uses, so the app sits next to its own title bar instead of fighting it.
// KDE keeps them in kdeglobals, which we read directly (a Nix or AppImage build often cannot
// load the KDE platform plugin); anywhere else the palette the platform hands Qt is used.
struct SystemColors {
    QColor header, window, view, text, accent;
    QString widgetStyle;
};

static QColor kdeColor(const QString &value)
{
    const QStringList parts = value.split(',');
    if (parts.size() < 3)
        return {};
    return QColor(parts[0].trimmed().toInt(), parts[1].trimmed().toInt(), parts[2].trimmed().toInt());
}

static SystemColors readKdeColors()
{
    SystemColors sys;
    // System-wide defaults (/etc/xdg/kdeglobals) first, the user's file overriding them.
    QStringList files = QStandardPaths::locateAll(QStandardPaths::GenericConfigLocation, "kdeglobals");
    std::reverse(files.begin(), files.end());
    for (const QString &path : std::as_const(files)) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        QString group;
        while (!file.atEnd()) {
            const QString line = QString::fromUtf8(file.readLine()).trimmed();
            if (line.startsWith('[')) {
                group = line;
                continue;
            }
            const QString key = line.section('=', 0, 0), value = line.section('=', 1);
            if (key == "BackgroundNormal") {
                if (group == "[Colors:Header]")
                    sys.header = kdeColor(value);
                else if (group == "[Colors:View]")
                    sys.view = kdeColor(value);
                else if (group == "[Colors:Window]")
                    sys.window = kdeColor(value);
                else if (group == "[Colors:Selection]" && !sys.accent.isValid())
                    sys.accent = kdeColor(value);
            } else if (key == "ForegroundNormal" && group == "[Colors:View]") {
                sys.text = kdeColor(value);
            } else if (key == "widgetStyle" && group == "[KDE]") {
                sys.widgetStyle = value.trimmed();
            } else if (key == "AccentColor" && group == "[General]") {
                sys.accent = kdeColor(value); // wins over the selection colour
            }
        }
    }
    if (!sys.header.isValid())
        sys.header = sys.window; // older schemes have no header colours: the title bar uses the window colour
    return sys;
}

// No colour scheme in kdeglobals (stock Breeze keeps its colours compiled in, other desktops
// have none): take the surfaces from the platform's palette instead.
static void fillFromPalette(SystemColors &sys, const QPalette &pal)
{
    if (!sys.window.isValid())
        sys.window = pal.color(QPalette::Window);
    if (!sys.header.isValid())
        sys.header = sys.window;
    if (!sys.view.isValid())
        sys.view = pal.color(QPalette::Base);
    if (!sys.text.isValid())
        sys.text = pal.color(QPalette::Text);
}

static QColor mix(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t);
}

static bool isDarkColor(const QColor &c) { return c.lightnessF() < 0.5; }

static Colors make(bool dark, const SystemColors &sys)
{
    // Neutral greys; the desktop's own surfaces replace them when they suit the chosen scheme
    // (a forced INCUSQT_THEME can disagree with the desktop).
    QColor chrome = dark ? QColor("#303030") : QColor("#e9e9ea");
    QColor side = chrome;
    QColor base = dark ? QColor("#212121") : QColor("#fbfbfb");
    QColor ink = dark ? QColor("#f2f2f2") : QColor("#1b1b1d");
    QColor accent = dark ? QColor("#3b82f6") : QColor("#2563eb");
    if (sys.window.isValid() && isDarkColor(sys.window) == dark) {
        side = sys.window; // side panels of native apps use the window colour
        chrome = sys.header.isValid() && isDarkColor(sys.header) == dark ? sys.header : sys.window; // title bar + toolbar
        if (sys.view.isValid() && isDarkColor(sys.view) == dark)
            base = sys.view;
        if (sys.text.isValid() && isDarkColor(sys.text) != dark)
            ink = sys.text;
    }
    if (sys.accent.isValid())
        accent = sys.accent;

    Colors k;
    k.dark = dark;
    k.chrome = chrome;
    k.sidebar = side;
    k.chromeBorder = dark ? mix(side, Qt::black, 0.32) : mix(side, Qt::black, 0.11);
    k.window = base;
    k.text = mix(ink, base, dark ? 0.08 : 0.0);
    k.panel = mix(base, ink, dark ? 0.03 : 0.0);
    k.raised = dark ? mix(base, ink, 0.07) : QColor(Qt::white);
    k.border = mix(base, ink, dark ? 0.10 : 0.12);
    k.borderStrong = mix(base, ink, dark ? 0.18 : 0.22);
    k.muted = mix(ink, base, dark ? 0.40 : 0.38);
    k.faint = mix(ink, base, dark ? 0.60 : 0.55);
    k.hover = mix(base, ink, dark ? 0.045 : 0.04);
    k.selected = mix(base, ink, dark ? 0.085 : 0.075);
    k.accent = accent;
    k.accentHover = dark ? accent.lighter(115) : accent.darker(112);
    // Saturated accents are too dark to read as text on a dark background.
    k.accentText = dark ? mix(accent, Qt::white, 0.35) : accent.darker(110);
    k.onAccent = QColor(Qt::white);
    if (dark) {
        k.green = "#4cc38a";
        k.amber = "#e5a93d";
        k.red = "#f0616d";
        k.blue = "#62a0f8";
        k.violet = "#ad8cf2";
    } else {
        k.green = "#1d9a5b";
        k.amber = "#b0760c";
        k.red = "#d23b47";
        k.blue = "#2c6fd6";
        k.violet = "#7650d4";
    }
    return k;
}

static Colors g_colors = make(true, {});
static QString g_systemStyleName;
static QPalette g_systemPalette;

QPalette systemPalette() { return g_systemPalette; }

QStyle *systemStyle()
{
    static QStyle *style = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        const QString name = g_systemStyleName.toLower();
        const bool forced = qEnvironmentVariableIsSet("INCUSQT_TOOLBAR_STYLE");
        if (!name.isEmpty() && name != "fusion" && name != "windows"
            && (forced || QGuiApplication::platformName() != "offscreen"))
            style = QStyleFactory::create(g_systemStyleName);
        if (style)
            style->setParent(qApp);
    }
    return style;
}
static QHash<QString, QIcon> g_iconCache;

const Colors &c() { return g_colors; }

QString rgba(const QColor &color, qreal alpha)
{
    return QStringLiteral("rgba(%1,%2,%3,%4)").arg(color.red()).arg(color.green()).arg(color.blue()).arg(alpha);
}

QFont mono(int pointDelta)
{
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPointSizeF(qApp->font().pointSizeF() + pointDelta);
    return f;
}

QColor statusColor(const QString &status)
{
    const QString s = status.toLower();
    if (s == "running" || s == "created" || s == "online" || s == "success" || s == "available" || s == "ready"
        || s == "yes" || s == "resolved")
        return g_colors.green;
    if (s == "frozen" || s == "pending" || s == "starting" || s == "stopping" || s == "evacuated" || s == "moderate"
        || s == "acknowledged" || s == "cancelling")
        return g_colors.amber;
    if (s == "error" || s == "failure" || s == "offline" || s == "errored" || s == "high" || s == "blocked"
        || s == "unavailable" || s == "unknown")
        return g_colors.red;
    if (s == "new" || s == "low" || s == "container" || s == "restricted")
        return g_colors.blue;
    if (s == "vm" || s == "virtual-machine")
        return g_colors.violet;
    return g_colors.muted;
}

// 24x24 stroke icons, drawn for this app.
static const QHash<QString, QString> &iconPaths()
{
    static const QHash<QString, QString> p = {
        {"instances", "M21 8 12 3 3 8v8l9 5 9-5z M3 8l9 5 9-5 M12 13v8"},
        {"profiles", "M4 6h9 M17 6h3 M4 12h3 M11 12h9 M4 18h11 M19 18h1 M15 4v4 M9 10v4 M17 16v4"},
        {"networks", "M9 3h6v5H9z M3 16h6v5H3z M15 16h6v5h-6z M12 8v4 M6 16v-4h12v4"},
        {"storage", "M4 6c0-1.7 3.6-3 8-3s8 1.3 8 3-3.6 3-8 3-8-1.3-8-3z M4 6v6c0 1.7 3.6 3 8 3s8-1.3 8-3V6 "
                    "M4 12v6c0 1.7 3.6 3 8 3s8-1.3 8-3v-6"},
        {"volumes", "M3 14h18v6H3z M5 14l2-9h10l2 9 M7 17h.01 M11 17h.01"},
        {"buckets", "M4 7l2 13h12l2-13 M4 7c0-1.7 3.6-3 8-3s8 1.3 8 3-3.6 3-8 3-8-1.3-8-3z"},
        {"images", "M12 3 3 8l9 5 9-5z M3 12l9 5 9-5 M3 16l9 5 9-5"},
        {"projects", "M3 6a2 2 0 0 1 2-2h4l2 3h8a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"},
        {"folder", "M3 6a2 2 0 0 1 2-2h4l2 3h8a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"},
        {"operations", "M3 12h4l3-8 4 16 3-8h4"},
        {"warnings", "M12 3 2 20h20z M12 10v4 M12 17v.5"},
        {"server", "M4 4h16v6H4z M4 14h16v6H4z M8 7h.01 M8 17h.01"},
        {"cluster", "M12 3v4 M5 21v-4 M19 21v-4 M12 11v2 M5 13h14v0 M5 13v4 M19 13v4 M9 7h6v4H9z M2 17h6v4H2z M16 17h6v4h-6z"},
        {"certificates", "M8 11a4 4 0 1 0 0 8 4 4 0 0 0 0-8z M11 12l9-9 M16 7l3 3 M14 9l2 2"},
        {"acls", "M12 3l8 3v6c0 5-3.5 8-8 9-4.5-1-8-4-8-9V6z M9 12l2 2 4-4"},
        {"zones", "M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18z M3 12h18 M12 3c3 3 3 15 0 18 M12 3c-3 3-3 15 0 18"},
        {"play", "M7 4v16l13-8z"},
        {"stop", "M6 6h12v12H6z"},
        {"pause", "M8 5v14 M16 5v14"},
        {"restart", "M20 11a8 8 0 1 0-2.3 6.3 M20 4v7h-7"},
        {"refresh", "M20 11a8 8 0 1 0-2.3 6.3 M20 4v7h-7"},
        {"trash", "M4 7h16 M9 7V4h6v3 M6 7l1 13h10l1-13 M10 11v5 M14 11v5"},
        {"plus", "M12 5v14 M5 12h14"},
        {"terminal", "M3 5h18v14H3z M7 9l3 3-3 3 M12 15h5"},
        {"monitor", "M3 4h18v12H3z M8 20h8 M12 16v4"},
        {"lock", "M6 11h12v9H6z M8 11V7a4 4 0 0 1 8 0v4"},
        {"unlock", "M6 11h12v9H6z M8 11V7a4 4 0 0 1 7.6-1.8"},
        {"search", "M11 4a7 7 0 1 0 0 14 7 7 0 0 0 0-14z M16 16l5 5"},
        {"back", "M15 5l-7 7 7 7"},
        {"up", "M5 15l7-7 7 7"},
        {"edit", "M4 20h4L19 9l-4-4L4 16z M13 7l4 4"},
        {"copy", "M9 9h11v11H9z M5 15V4h11"},
        {"download", "M12 4v12 M7 11l5 5 5-5 M4 20h16"},
        {"upload", "M12 16V4 M7 9l5-5 5 5 M4 20h16"},
        {"file", "M6 3h8l4 4v14H6z M14 3v4h4"},
        {"snapshot", "M4 8h3l2-3h6l2 3h3v11H4z M12 10a3.5 3.5 0 1 0 0 7 3.5 3.5 0 0 0 0-7z"},
        {"restore", "M4 12a8 8 0 1 0 2.3-5.6 M4 4v5h5 M12 8v4l3 2"},
        {"close", "M6 6l12 12 M18 6L6 18"},
        {"check", "M5 12l5 5 9-10"},
        {"info", "M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18z M12 11v6 M12 7.5v.5"},
        {"logs", "M5 5h14 M5 10h14 M5 15h9 M5 20h6"},
        {"code", "M9 7l-5 5 5 5 M15 7l5 5-5 5"},
        {"rename", "M4 7V5h10v2 M9 5v14 M7 19h4 M15 12h5 M17.5 9v10"},
        {"link", "M10 14a4 4 0 0 0 5.7 0l3-3a4 4 0 0 0-5.7-5.7l-1 1 M14 10a4 4 0 0 0-5.7 0l-3 3a4 4 0 0 0 5.7 5.7l1-1"},
        {"devices", "M9 3v4 M15 3v4 M6 7h12v5a6 6 0 0 1-12 0z M12 18v3"},
        {"chart", "M4 20V4 M4 20h16 M8 16v-5 M12 16V8 M16 16v-3"},
        {"switch", "M4 8h13 M13 4l4 4-4 4 M20 16H7 M11 12l-4 4 4 4"},
        {"key", "M8 11a4 4 0 1 0 0 8 4 4 0 0 0 0-8z M11 12l9-9 M16 7l3 3"},
        {"power", "M12 3v9 M6.3 6.3a8 8 0 1 0 11.4 0"},
        {"chevron", "M8 10l4 4 4-4"},
        {"more", "M5 12h.01 M12 12h.01 M19 12h.01"},
        {"sun", "M12 8a4 4 0 1 0 0 8 4 4 0 0 0 0-8z M12 2v2 M12 20v2 M2 12h2 M20 12h2 M5 5l1.5 1.5 M17.5 17.5 19 19 M5 19l1.5-1.5 M17.5 6.5 19 5"},
    };
    return p;
}

QPixmap pixmap(const QString &name, const QColor &color, int size, qreal dpr)
{
    const QString path = iconPaths().value(name);
    const bool solid = name == "play" || name == "stop";
    const QString svg = QStringLiteral(
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='%1' stroke='%2' stroke-width='1.8' "
        "stroke-linecap='round' stroke-linejoin='round'><path d='%3'/></svg>")
                            .arg(solid ? color.name() : QStringLiteral("none"), color.name(), path)
                            .replace("stroke-width='1.8'", name == "more" ? "stroke-width='3'" : "stroke-width='1.7'");
    QSvgRenderer renderer(svg.toUtf8());
    QPixmap pm(QSize(size, size) * dpr);
    pm.fill(Qt::transparent);
    QPainter painter(&pm);
    painter.setOpacity(color.alphaF());
    renderer.render(&painter);
    painter.end();
    pm.setDevicePixelRatio(dpr);
    return pm;
}

QIcon icon(const QString &name, QColor color, int size)
{
    if (!color.isValid())
        color = g_colors.muted;
    const QString key = name + color.name(QColor::HexArgb) + QString::number(size);
    auto it = g_iconCache.find(key);
    if (it != g_iconCache.end())
        return *it;
    QIcon ic;
    QColor disabled = g_colors.faint;
    disabled.setAlphaF(0.55);
    for (qreal dpr : {1.0, 2.0, 3.0}) {
        ic.addPixmap(pixmap(name, color, size, dpr), QIcon::Normal);
        ic.addPixmap(pixmap(name, disabled, size, dpr), QIcon::Disabled);
    }
    g_iconCache.insert(key, ic);
    return ic;
}

// Small images QSS needs as files (it cannot draw them itself).
static QString asset(const QString &name, const QPixmap &pm)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QDir().mkpath(dir);
    const QString path = QStringLiteral("%1/%2-%3.png").arg(dir, name, g_colors.dark ? "dark" : "light");
    pm.save(path);
    return path;
}

static QPixmap switchPixmap(bool on)
{
    const Colors &k = g_colors;
    QPixmap pm(68, 40);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(on ? k.accent : k.borderStrong);
    p.drawRoundedRect(QRectF(2, 4, 64, 32), 16, 16);
    p.setBrush(on ? k.onAccent : (k.dark ? k.text : QColor(Qt::white)));
    p.drawEllipse(QPointF(on ? 50 : 18, 20), 11, 11);
    p.end();
    pm.setDevicePixelRatio(2);
    return pm;
}

static QString styleSheet()
{
    const Colors &k = g_colors;
    QString s = QStringLiteral(R"(
* { outline: none; }
QWidget { color: @text; }
QMainWindow, QDialog, #page { background: @window; }
QToolTip { background: @raised; color: @text; border: 1px solid @borderStrong; padding: 6px 9px; border-radius: 6px; }

/* ---- sidebar. Filled with the window colour (MainWindow); the current row is a tab that
   opens into the page on its right edge. */
#sidebar QToolButton { text-align: left; padding: 9px 16px 9px 10px; margin: 0 0 0 8px; border: none;
    border-top-left-radius: 7px; border-bottom-left-radius: 7px; color: @muted; font-weight: 500;
    background: transparent; }
#sidebar QToolButton:hover { background: @chromeHover; color: @text; }
#sidebar QToolButton:pressed { background: @chromePressed; }
#sidebar QToolButton:checked { background: @window; color: @text; font-weight: 600; }
#sidebarSection { color: @faint; font-size: 11px; font-weight: 600; padding: 18px 18px 6px 18px; }
#sidebarFoot { color: @faint; font-size: 12px; }
#brand { font-size: 15px; font-weight: 700; }
/* Main toolbar. With a desktop widget style its buttons are drawn natively. */
/* The bar itself always continues the title bar's colour; only the fallback styles its buttons. */
QToolBar#mainToolbar { background: @chrome; border: none; padding: 4px 8px; spacing: 4px; }
QToolBar[fallback="true"] QToolButton { background: transparent; border: 1px solid transparent; border-radius: 6px;
    padding: 5px 8px; }
QToolBar[fallback="true"] QToolButton:hover { background: @chromeHover; border-color: @chromeLine; }
QToolBar[fallback="true"] QToolButton:pressed, QToolBar[fallback="true"] QToolButton:open { background: @chromePressed; }
QToolBar[fallback="true"] QToolButton[admin="true"] { color: @amber; }
QToolBar[fallback="true"] QToolButton::menu-indicator { image: url(@chevron); width: 12px; height: 12px;
    subcontrol-origin: padding; subcontrol-position: right center; right: 6px; }
QToolBar[fallback="true"] QToolButton[hasMenu="true"] { padding-right: 24px; }
QToolBar[fallback="true"]::separator { background: @chromeLine; width: 1px; margin: 6px 6px; }
#connStatus { color: @muted; padding: 0 6px; }
QMenu::indicator { width: 14px; height: 14px; padding-left: 6px; }
QMenu::indicator:checked { image: url(@checkMuted); }

/* ---- text roles */
#pageTitle { font-size: 22px; font-weight: 600; }
#dialogTitle { font-size: 17px; font-weight: 600; }
#pageSubtitle, #muted { color: @muted; }
#sectionTitle { font-size: 14px; font-weight: 600; color: @text; }
#fieldLabel { font-weight: 600; }
#card { background: @panel; border: 1px solid @border; border-radius: 8px; }
#cardLabel { color: @muted; }
#bigValue { font-size: 22px; font-weight: 600; }
#errorBanner { background: @redSoft; color: @text; border: 1px solid @redLine; border-radius: 8px; padding: 9px 12px; }
#infoBanner { background: @blueSoft; color: @text; border: 1px solid @blueLine; border-radius: 8px; padding: 9px 12px; }
#emptyTitle { font-size: 16px; font-weight: 600; color: @text; }

/* ---- configuration form */
#optRow { border: none; border-bottom: 1px solid @border; }
#optKey { font-weight: 600; }
#optDesc { color: @muted; font-size: 12px; }
#inheritedValue { color: @text; }
#originTag { color: @muted; font-size: 12px; padding-right: 6px; }
#originTag[local="true"] { color: @accentText; }
#saveBar { border-top: 1px solid @border; }
#formScroll { background: transparent; border: none; }
QTreeWidget#subnav { background: transparent; border: none; border-radius: 0; }
QTreeWidget#subnav::item { min-height: 34px; padding: 0 10px; border: none; color: @muted; }
QTreeWidget#subnav::item:hover { background: @hover; color: @text; }
QTreeWidget#subnav::item:selected { background: @selected; color: @text; }
QTreeWidget#subnav::item:first { border-top-left-radius: 7px; border-bottom-left-radius: 7px; }
QTreeWidget#subnav::item:last { border-top-right-radius: 7px; border-bottom-right-radius: 7px; }
QTreeWidget#subnav::branch { background: transparent; }

/* ---- buttons */
QPushButton { background: @raised; border: 1px solid @borderStrong; border-radius: 6px; padding: 7px 13px;
    font-weight: 500; min-height: 18px; }
QPushButton:hover { background: @hover; border-color: @faint; }
QPushButton:pressed { background: @border; }
QPushButton:disabled { color: @faint; border-color: @border; background: transparent; }
QPushButton[kind="primary"] { background: @accent; border-color: @accent; color: @onAccent; font-weight: 600; }
QPushButton[kind="primary"]:hover { background: @accentHover; border-color: @accentHover; }
QPushButton[kind="primary"]:pressed { background: @accent; }
QPushButton[kind="primary"]:disabled { background: @border; border-color: @border; color: @faint; }
QPushButton[kind="danger"] { color: @red; }
QPushButton[kind="danger"]:hover { background: @redSoft; border-color: @red; }
QPushButton[kind="flat"] { background: transparent; border-color: transparent; padding: 7px 9px; color: @muted; }
QPushButton[kind="flat"]:hover { background: @hover; color: @text; }
QPushButton[kind="flat"]:pressed { background: @selected; }
QPushButton[kind="flat"]:disabled { color: @faint; }
QPushButton::menu-indicator { width: 0; }

/* ---- inputs */
QLineEdit, QPlainTextEdit, QTextEdit, QSpinBox, QComboBox, QListWidget#inputList { background: @panel;
    border: 1px solid @borderStrong; border-radius: 6px; padding: 7px 10px; selection-background-color: @accent;
    selection-color: @onAccent; }
QLineEdit:hover, QComboBox:hover, QPlainTextEdit:hover { border-color: @faint; }
QLineEdit:focus, QPlainTextEdit:focus, QSpinBox:focus, QComboBox:focus, QComboBox:on { border-color: @accent; }
QLineEdit:disabled, QComboBox:disabled { color: @faint; background: @window; border-color: @border; }
QPlainTextEdit, QTextEdit { padding: 8px; }
QComboBox { padding-right: 24px; min-height: 18px; combobox-popup: 0; }
QComboBox::drop-down { border: none; width: 26px; }
QComboBox::down-arrow { image: url(@chevron); width: 12px; height: 12px; }
QComboBox QAbstractItemView { background: @raised; border: 1px solid @borderStrong; border-radius: 8px; padding: 4px;
    selection-background-color: @hover; selection-color: @text; }
QComboBox QAbstractItemView::item { min-height: 30px; padding: 0 8px; border: none; border-radius: 5px; }
QComboBox QAbstractItemView::item:hover, QComboBox QAbstractItemView::item:selected { background: @hover; color: @text; }
QSpinBox::up-button, QSpinBox::down-button { width: 0; border: none; }

/* ---- tables and lists */
QTreeView, QTableView, QListView { background: @panel; border: 1px solid @border; border-radius: 8px;
    alternate-background-color: @panel; selection-background-color: @selected; selection-color: @text;
    show-decoration-selected: 1; }
QTreeView::item, QTableView::item, QListView::item { padding: 0 10px; min-height: 40px; border: none;
    border-bottom: 1px solid @border; }
QTreeView::item:hover, QListView::item:hover { background: @hover; }
QTreeView::item:selected, QListView::item:selected { background: @accentSoft; color: @text; }
QHeaderView { background: transparent; }
QHeaderView::section { background: @panel; color: @muted; font-size: 12px; font-weight: 600; border: none;
    border-bottom: 1px solid @border; padding: 10px 10px; }
QHeaderView::section:hover { color: @text; }
QHeaderView::section:first { border-top-left-radius: 8px; }
QHeaderView::section:last { border-top-right-radius: 8px; }
QHeaderView::up-arrow, QHeaderView::down-arrow { width: 0; height: 0; }
QTableCornerButton::section { background: @panel; border: none; }
/* Page-level lists run to the window edges, their first column lined up with the page title. */
QTreeView#flush { background: @window; border: none; border-top: 1px solid @border; border-radius: 0; }
QTreeView#flush QHeaderView::section { background: @window; }
QTreeView#flush QHeaderView::section:first { border-top-left-radius: 0; padding-left: 28px; }
QTreeView#flush QHeaderView::section:last { border-top-right-radius: 0; }
QTreeView#flush::item:first { padding-left: 28px; }

/* ---- tabs */
QTabWidget::pane { border: none; border-top: 1px solid @border; top: -1px; }
QTabWidget#pageTabs::tab-bar { left: 18px; }
QTabBar { background: transparent; }
QTabBar::tab { background: transparent; color: @muted; padding: 10px 14px 11px 14px; border: none;
    border-bottom: 2px solid transparent; font-weight: 500; }
QTabBar::tab:hover { color: @text; border-bottom-color: @borderStrong; }
QTabBar::tab:selected { color: @text; border-bottom: 2px solid @accent; font-weight: 600; }

/* ---- menus */
QMenu { background: @raised; border: 1px solid @borderStrong; border-radius: 9px; padding: 6px; }
QMenu::item { padding: 7px 28px 7px 10px; border-radius: 6px; }
QMenu::item:selected { background: @hover; }
QMenu::item:disabled { color: @faint; }
QMenu::separator { height: 1px; background: @border; margin: 6px 6px; }
QMenu::icon { padding-left: 8px; }

/* ---- scrollbars */
QScrollBar:vertical { background: transparent; width: 11px; margin: 2px; }
QScrollBar:horizontal { background: transparent; height: 11px; margin: 2px; }
QScrollBar::handle { background: @borderStrong; border-radius: 3px; min-height: 32px; min-width: 32px; }
QScrollBar::handle:hover, QScrollBar::handle:pressed { background: @faint; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QAbstractScrollArea::corner { background: transparent; }

/* ---- toggles */
QCheckBox, QRadioButton { spacing: 9px; }
QCheckBox::indicator, QRadioButton::indicator, QListView::indicator, QTreeView::indicator { width: 16px; height: 16px;
    border: 1px solid @faint; background: @panel; border-radius: 4px; }
QRadioButton::indicator { border-radius: 9px; }
QCheckBox::indicator:hover, QRadioButton::indicator:hover, QListView::indicator:hover { border-color: @accent; }
QCheckBox::indicator:checked, QListView::indicator:checked, QTreeView::indicator:checked { background: @accent;
    border-color: @accent; image: url(@check); }
QRadioButton::indicator:checked { border: 5px solid @accent; background: @onAccent; width: 8px; height: 8px; }
QCheckBox::indicator:disabled, QRadioButton::indicator:disabled { border-color: @border; }
QCheckBox#switch::indicator { width: 34px; height: 20px; border: none; background: transparent; image: url(@switchOff); }
QCheckBox#switch::indicator:checked { image: url(@switchOn); background: transparent; }

QProgressBar { background: @border; border: none; border-radius: 3px; max-height: 6px; text-align: center; color: transparent; }
QProgressBar::chunk { background: @accent; border-radius: 3px; }
QSplitter::handle { background: @border; }
QSplitter::handle:horizontal { width: 1px; }
QLabel#toast { background: @raised; border: 1px solid @borderStrong; border-radius: 9px; padding: 11px 15px; }
QScrollArea { background: transparent; border: none; }
QScrollArea > QWidget > QWidget { background: transparent; }
)");
    const QHash<QString, QString> vars = {
        {"@borderStrong", k.borderStrong.name()},
        {"@chromeBorder", k.chromeBorder.name()},
        {"@chromePressed", k.dark ? rgba(Qt::white, 0.10) : rgba(Qt::black, 0.08)},
        {"@chrome", k.chrome.name()},
        {"@chromeHover", k.dark ? rgba(Qt::white, 0.06) : rgba(Qt::black, 0.045)},
        {"@chromeField", k.dark ? rgba(Qt::black, 0.20) : rgba(Qt::white, 0.75)},
        {"@chromeLine", k.dark ? rgba(Qt::white, 0.11) : rgba(Qt::black, 0.12)},
        {"@accentSoft", rgba(k.accent, k.dark ? 0.20 : 0.13)},
        {"@accentText", k.accentText.name()},
        {"@amberSoft", rgba(k.amber, 0.12)},
        {"@amberLine", rgba(k.amber, 0.45)},
        {"@amber", k.amber.name()},
        {"@accentHover", k.accentHover.name()},
        {"@onAccent", k.onAccent.name()},
        {"@redSoft", rgba(k.red, 0.12)},
        {"@redLine", rgba(k.red, 0.45)},
        {"@blueSoft", rgba(k.blue, 0.10)},
        {"@blueLine", rgba(k.blue, 0.40)},
        {"@switchOff", asset("switch-off", switchPixmap(false))},
        {"@switchOn", asset("switch-on", switchPixmap(true))},
        {"@chevron", asset("chevron", pixmap("chevron", k.muted, 12, 2))},
        {"@check", asset("check", pixmap("check", k.onAccent, 14, 2))},
        {"@checkMuted", asset("check-menu", pixmap("check", k.accentText, 14, 2))},
        {"@sidebar", k.sidebar.name()},
        {"@selected", k.selected.name()},
        {"@window", k.window.name()},
        {"@raised", k.raised.name()},
        {"@border", k.border.name()},
        {"@accent", k.accent.name()},
        {"@panel", k.panel.name()},
        {"@muted", k.muted.name()},
        {"@faint", k.faint.name()},
        {"@hover", k.hover.name()},
        {"@text", k.text.name()},
        {"@red", k.red.name()},
    };
    // Longest names first so "@border" does not clobber "@borderStrong".
    QStringList keys = vars.keys();
    std::sort(keys.begin(), keys.end(), [](const QString &a, const QString &b) { return a.size() > b.size(); });
    for (const QString &key : keys)
        s.replace(key, vars.value(key));
    return s;
}

static void applyScheme(QApplication &app, bool dark, const SystemColors &sys)
{
    g_colors = make(dark, sys);
    g_iconCache.clear();
    const Colors &k = g_colors;
    QPalette p;
    p.setColor(QPalette::Window, k.window);
    p.setColor(QPalette::WindowText, k.text);
    p.setColor(QPalette::Base, k.panel);
    p.setColor(QPalette::AlternateBase, k.panel);
    p.setColor(QPalette::Text, k.text);
    p.setColor(QPalette::Button, k.raised);
    p.setColor(QPalette::ButtonText, k.text);
    p.setColor(QPalette::ToolTipBase, k.raised);
    p.setColor(QPalette::ToolTipText, k.text);
    p.setColor(QPalette::PlaceholderText, k.faint);
    p.setColor(QPalette::Highlight, k.accent);
    p.setColor(QPalette::HighlightedText, k.onAccent);
    p.setColor(QPalette::Link, k.accentText);
    p.setColor(QPalette::Mid, k.border);
    p.setColor(QPalette::Dark, k.borderStrong);
    p.setColor(QPalette::Light, k.raised);
    p.setColor(QPalette::Disabled, QPalette::Text, k.faint);
    p.setColor(QPalette::Disabled, QPalette::WindowText, k.faint);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, k.faint);
    app.setPalette(p);
    app.setStyleSheet(styleSheet());
}

void apply(QApplication &app)
{
    // Remember what the desktop would have used before the app switches to its own style.
    g_systemPalette = app.palette();
    g_systemStyleName = readKdeColors().widgetStyle;
    if (g_systemStyleName.isEmpty())
        g_systemStyleName = app.style()->name();
    if (qEnvironmentVariableIsSet("INCUSQT_TOOLBAR_STYLE"))
        g_systemStyleName = qEnvironmentVariable("INCUSQT_TOOLBAR_STYLE");
    app.setStyle(QStyleFactory::create("Fusion"));
    // Inter ships with the package; without it the system UI font is used.
    QString fontDir = qEnvironmentVariable("INCUSQT_FONT_DIR");
    if (fontDir.isEmpty())
        fontDir = QStringLiteral(INCUSQT_FONT_DIR);
    // The static collection is used rather than the variable font: Qt style sheets
    // only select weights reliably from static faces.
    // Relocatable installs (the AppImage) ship it next to the binary instead.
    if (fontDir.isEmpty() || !QFileInfo::exists(fontDir + "/Inter.ttc"))
        fontDir = QCoreApplication::applicationDirPath() + "/../share/incusqt/fonts";
    if (QFileInfo::exists(fontDir + "/Inter.ttc"))
        QFontDatabase::addApplicationFont(fontDir + "/Inter.ttc");
    QFont f = app.font();
    for (const QString &family : {QStringLiteral("Inter"), QStringLiteral("Inter Variable")}) {
        if (QFontDatabase::hasFamily(family)) {
            f.setFamily(family);
            break;
        }
    }
    f.setPointSizeF(10.5);
    f.setHintingPreference(QFont::PreferNoHinting);
    app.setFont(f);
    const QByteArray forced = qgetenv("INCUSQT_THEME");
    auto refresh = [&app, forced] {
        SystemColors sys = readKdeColors();
        const bool kde = sys.window.isValid();
        bool dark;
        if (forced == "light" || forced == "dark")
            dark = forced == "dark";
        else if (kde) // judged by the content background: some schemes pair a dark header with light content
            dark = isDarkColor(sys.view.isValid() ? sys.view : sys.window);
        else if (QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Unknown)
            dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
        else
            dark = isDarkColor(g_systemPalette.color(QPalette::Window));
        if (!kde) {
            fillFromPalette(sys, g_systemPalette);
            if (!sys.accent.isValid())
                sys.accent = g_systemPalette.color(QPalette::Accent);
        }
        applyScheme(app, dark, sys);
    };
    refresh();
    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, &app, refresh);
}

} // namespace Theme
