#pragma once

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QPalette>
#include <QString>

class QApplication;
class QStyle;

namespace Theme {

struct Colors {
    bool dark;
    // chrome: toolbar + sidebar, in the desktop's window colour like native toolbars and panels.
    QColor chrome, chromeBorder;
    QColor window, sidebar, panel, raised, border, borderStrong;
    QColor text, muted, faint;
    QColor accent, accentHover, accentText, onAccent;
    QColor hover, selected;
    QColor green, amber, red, blue, violet;
};

const Colors &c();
void apply(QApplication &app); // installs palette + stylesheet, follows the system colour scheme

QIcon icon(const QString &name, QColor color = {}, int size = 18);
QPixmap pixmap(const QString &name, const QColor &color, int size, qreal dpr);
QColor statusColor(const QString &status);
QFont mono(int pointDelta = 0);
QString rgba(const QColor &color, qreal alpha);
// The desktop's own widget style (Kvantum, Breeze, ...) for the parts that should look like
// every other app on the system, such as the toolbar. Null when there is none to use.
QStyle *systemStyle();
// The desktop's palette, for widgets drawn with systemStyle().
QPalette systemPalette();

} // namespace Theme
