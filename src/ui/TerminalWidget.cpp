#include "TerminalWidget.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QStyleHints>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace {

const int kPad = 6;            // padding around the grid, px
const int kBarWidth = 8;       // scrollbar width, px
const int kMaxScrollback = 5000;

// Background, foreground and the 16 ANSI colours.
const QRgb kBackground = 0xff101216;
const QRgb kForeground = 0xffd7dae0;
const QRgb kAnsi[16] = {
    0xff1d2027, 0xffe5616b, 0xff8cc570, 0xffe0b25c, 0xff5fa8ee, 0xffc079dc, 0xff4fb8c4, 0xffb4bac6,
    0xff596070, 0xfff0838b, 0xffa8dc8c, 0xfff0cc7e, 0xff85c0f8, 0xffd69bec, 0xff74d4de, 0xfff2f4f8,
};

bool isBlank(const VTermScreenCell &c)
{
    return (c.chars[0] == 0 || c.chars[0] == ' ') && VTERM_COLOR_IS_DEFAULT_BG(&c.bg) && !c.attrs.reverse
           && !c.attrs.underline && !c.attrs.strike;
}

VTermScreenCell blankCell()
{
    VTermScreenCell c{};
    c.width = 1;
    c.fg.type = VTERM_COLOR_DEFAULT_FG;
    c.bg.type = VTERM_COLOR_DEFAULT_BG;
    return c;
}

bool isWordChar(uint32_t ch)
{
    if (ch == 0 || ch == ' ')
        return false;
    if (ch > 0x7f)
        return true;
    return QChar(char16_t(ch)).isLetterOrNumber() || strchr("_-./~:@%+#=?&", int(ch)) != nullptr;
}

} // namespace

// ---------------------------------------------------------------- setup

TerminalWidget::TerminalWidget(QWidget *parent) : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_InputMethodEnabled);
    setCursor(Qt::IBeamCursor);
    setMouseTracking(true);

    m_fg = QColor::fromRgb(kForeground);
    m_bg = QColor::fromRgb(kBackground);
    m_selBg = QColor(0x34, 0x4a, 0x6e);
    m_cursorColor = QColor(0xe8, 0xea, 0xf0);

    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setStyleHint(QFont::Monospace);
    f.setFixedPitch(true);
    f.setKerning(false);
    if (f.pointSizeF() > 0 && f.pointSizeF() < 10)
        f.setPointSizeF(10);
    m_fonts[0] = f;
    m_fonts[1] = f;
    m_fonts[1].setBold(true);
    m_fonts[2] = f;
    m_fonts[2].setItalic(true);
    m_fonts[3] = m_fonts[1];
    m_fonts[3].setItalic(true);
    updateMetrics();

    m_bar = new QScrollBar(Qt::Vertical, this);
    m_bar->setCursor(Qt::ArrowCursor);
    m_bar->setFocusPolicy(Qt::NoFocus);
    m_bar->setStyleSheet(QStringLiteral(
        "QScrollBar:vertical { background: transparent; width: %1px; margin: 0; border: none; }"
        "QScrollBar::handle:vertical { background: rgba(255,255,255,50); border-radius: %2px; min-height: 28px; }"
        "QScrollBar::handle:vertical:hover { background: rgba(255,255,255,95); }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }")
                             .arg(kBarWidth).arg(kBarWidth / 2));
    m_bar->hide();
    connect(m_bar, &QScrollBar::valueChanged, this, [this](int v) { setScroll(sbSize() - v); });

    m_repaint = new QTimer(this);
    m_repaint->setSingleShot(true);
    m_repaint->setInterval(0);
    connect(m_repaint, &QTimer::timeout, this, [this] {
        if (m_allDirty)
            update();
        else if (!m_dirty.isEmpty())
            update(m_dirty);
        m_allDirty = false;
        m_dirty = QRegion();
    });

    m_blink = new QTimer(this);
    m_blink->setInterval(qMax(200, QGuiApplication::styleHints()->cursorFlashTime() / 2));
    connect(m_blink, &QTimer::timeout, this, [this] {
        m_blinkOn = !m_blinkOn;
        if (m_scroll == 0)
            markDirty(m_cursor.row, m_cursor.row);
    });

    m_vt = vterm_new(m_rows, m_cols);
    vterm_set_utf8(m_vt, 1);
    vterm_output_set_callback(m_vt, &TerminalWidget::cbOutput, this);
    m_state = vterm_obtain_state(m_vt);
    m_screen = vterm_obtain_screen(m_vt);
    static const VTermScreenCallbacks callbacks = {
        &TerminalWidget::cbDamage,
        nullptr, // moverect: fall back to damage
        &TerminalWidget::cbMoveCursor,
        &TerminalWidget::cbSetTermProp,
        &TerminalWidget::cbBell,
        nullptr, // resize
        &TerminalWidget::cbPushLine,
        &TerminalWidget::cbPopLine,
        &TerminalWidget::cbClearScrollback,
    };
    vterm_screen_set_callbacks(m_screen, &callbacks, this);
    vterm_screen_enable_altscreen(m_screen, 1);
    vterm_screen_set_damage_merge(m_screen, VTERM_DAMAGE_SCROLL);
    vterm_screen_reset(m_screen, 1);
    applyColors();
}

TerminalWidget::~TerminalWidget()
{
    vterm_free(m_vt);
}

void TerminalWidget::applyColors()
{
    VTermColor fg, bg;
    vterm_color_rgb(&fg, m_fg.red(), m_fg.green(), m_fg.blue());
    vterm_color_rgb(&bg, m_bg.red(), m_bg.green(), m_bg.blue());
    vterm_state_set_default_colors(m_state, &fg, &bg);
    for (int i = 0; i < 16; ++i) {
        VTermColor c;
        vterm_color_rgb(&c, qRed(kAnsi[i]), qGreen(kAnsi[i]), qBlue(kAnsi[i]));
        vterm_state_set_palette_color(m_state, i, &c);
    }
}

void TerminalWidget::updateMetrics()
{
    const QFontMetricsF fm(m_fonts[0]);
    const qreal adv = fm.horizontalAdvance(QLatin1Char('M'));
    m_cellW = qMax(1, int(std::ceil(adv - 0.01)));
    m_cellH = qMax(1, int(std::ceil(fm.height())));
    m_ascent = int(std::ceil(fm.ascent()));
    // When a run of N characters is exactly N cells wide we can draw whole
    // runs in one call; otherwise every glyph is placed on the grid by hand.
    m_exactAdvance = qAbs(fm.horizontalAdvance(QString(16, QLatin1Char('M'))) - 16.0 * m_cellW) < 0.01
                     && qAbs(QFontMetricsF(m_fonts[1]).horizontalAdvance(QString(16, QLatin1Char('M')))
                             - 16.0 * m_cellW) < 0.01;
}

QSize TerminalWidget::sizeHint() const
{
    return {80 * m_cellW + 2 * kPad + kBarWidth, 24 * m_cellH + 2 * kPad};
}

QSize TerminalWidget::minimumSizeHint() const
{
    return {2 * m_cellW + 2 * kPad + kBarWidth, 2 * m_cellH + 2 * kPad};
}

// ---------------------------------------------------------------- public API

void TerminalWidget::feed(const QByteArray &data)
{
    if (data.isEmpty())
        return;
    vterm_input_write(m_vt, data.constData(), size_t(data.size()));
    vterm_screen_flush_damage(m_screen);
    flushOutput(); // replies to queries (cursor position reports etc.)
}

void TerminalWidget::reset()
{
    m_scrollback.clear();
    m_scroll = 0;
    m_selActive = false;
    m_titleBuf.clear();
    vterm_screen_reset(m_screen, 1);
    applyColors();
    vterm_screen_flush_damage(m_screen);
    m_out.clear();
    updateScrollBar();
    markAllDirty();
}

void TerminalWidget::setOverlay(const QString &text)
{
    if (m_overlay == text)
        return;
    m_overlay = text;
    update();
}

// ---------------------------------------------------------------- libvterm callbacks

int TerminalWidget::cbDamage(VTermRect rect, void *user)
{
    static_cast<TerminalWidget *>(user)->markDirty(rect.start_row, rect.end_row - 1);
    return 1;
}

int TerminalWidget::cbMoveCursor(VTermPos pos, VTermPos oldpos, int visible, void *user)
{
    auto *t = static_cast<TerminalWidget *>(user);
    t->m_cursor = pos;
    t->m_cursorVisible = visible;
    t->m_blinkOn = true;
    t->markDirty(oldpos.row, oldpos.row);
    t->markDirty(pos.row, pos.row);
    return 1;
}

int TerminalWidget::cbSetTermProp(VTermProp prop, VTermValue *val, void *user)
{
    auto *t = static_cast<TerminalWidget *>(user);
    switch (prop) {
    case VTERM_PROP_CURSORVISIBLE:
        t->m_cursorVisible = val->boolean;
        t->markDirty(t->m_cursor.row, t->m_cursor.row);
        break;
    case VTERM_PROP_CURSORBLINK:
        t->m_cursorBlink = val->boolean;
        t->m_blinkOn = true;
        if (t->m_cursorBlink && t->hasFocus())
            t->m_blink->start();
        else
            t->m_blink->stop();
        break;
    case VTERM_PROP_CURSORSHAPE:
        t->m_cursorShape = val->number;
        t->markDirty(t->m_cursor.row, t->m_cursor.row);
        break;
    case VTERM_PROP_ALTSCREEN:
        t->m_altScreen = val->boolean;
        t->m_selActive = false;
        t->m_scroll = 0;
        t->updateScrollBar();
        t->markAllDirty();
        break;
    case VTERM_PROP_MOUSE:
        t->m_mouseMode = val->number;
        t->setCursor(t->m_mouseMode == VTERM_PROP_MOUSE_NONE ? Qt::IBeamCursor : Qt::ArrowCursor);
        break;
    case VTERM_PROP_TITLE:
        if (val->string.initial)
            t->m_titleBuf.clear();
        t->m_titleBuf += QString::fromUtf8(val->string.str, qsizetype(val->string.len));
        if (val->string.final)
            Q_EMIT t->titleChanged(t->m_titleBuf);
        break;
    case VTERM_PROP_REVERSE:
        t->markAllDirty();
        break;
    default:
        break;
    }
    return 1;
}

int TerminalWidget::cbBell(void *)
{
    QApplication::beep();
    return 1;
}

int TerminalWidget::cbPushLine(int cols, const VTermScreenCell *cells, void *user)
{
    auto *t = static_cast<TerminalWidget *>(user);
    while (cols > 0 && isBlank(cells[cols - 1]))
        --cols;
    t->m_scrollback.emplace_back(cells, cells + cols);
    if (t->sbSize() > kMaxScrollback) {
        t->m_scrollback.pop_front();
        // Absolute line numbers shift down by one.
        if (t->m_selActive) {
            if (--t->m_selStart.line < 0 || --t->m_selEnd.line < 0)
                t->m_selActive = false;
        }
    } else if (t->m_scroll > 0) {
        ++t->m_scroll; // keep showing the same lines while scrolled back
    }
    t->updateScrollBar();
    if (t->m_scroll > 0 || t->m_selActive)
        t->markAllDirty();
    return 1;
}

int TerminalWidget::cbPopLine(int cols, VTermScreenCell *cells, void *user)
{
    auto *t = static_cast<TerminalWidget *>(user);
    if (t->m_scrollback.empty())
        return 0;
    const Line &line = t->m_scrollback.back();
    const int n = qMin(cols, int(line.size()));
    std::copy(line.begin(), line.begin() + n, cells);
    for (int i = n; i < cols; ++i)
        cells[i] = blankCell();
    t->m_scrollback.pop_back();
    t->m_scroll = qMin(t->m_scroll, t->sbSize());
    t->updateScrollBar();
    t->markAllDirty();
    return 1;
}

int TerminalWidget::cbClearScrollback(void *user)
{
    auto *t = static_cast<TerminalWidget *>(user);
    t->m_scrollback.clear();
    t->m_scroll = 0;
    t->m_selActive = false;
    t->updateScrollBar();
    t->markAllDirty();
    return 1;
}

void TerminalWidget::cbOutput(const char *s, size_t len, void *user)
{
    static_cast<TerminalWidget *>(user)->m_out.append(s, qsizetype(len));
}

void TerminalWidget::flushOutput()
{
    if (m_out.isEmpty())
        return;
    const QByteArray bytes = m_out;
    m_out.clear();
    Q_EMIT input(bytes);
}

void TerminalWidget::send(const QByteArray &bytes)
{
    flushOutput();
    if (!bytes.isEmpty())
        Q_EMIT input(bytes);
}

// ---------------------------------------------------------------- geometry

void TerminalWidget::updateGrid()
{
    const int cols = qMax(2, (width() - 2 * kPad - kBarWidth) / m_cellW);
    const int rows = qMax(2, (height() - 2 * kPad) / m_cellH);
    m_bar->setGeometry(width() - kBarWidth - 1, 2, kBarWidth, height() - 4);
    if (cols == m_cols && rows == m_rows)
        return;
    m_cols = cols;
    m_rows = rows;
    m_selActive = false;
    vterm_set_size(m_vt, rows, cols);
    vterm_screen_flush_damage(m_screen);
    m_scroll = qMin(m_scroll, sbSize());
    updateScrollBar();
    markAllDirty();
    Q_EMIT sizeChanged(m_cols, m_rows);
}

void TerminalWidget::resizeEvent(QResizeEvent *)
{
    updateGrid();
}

void TerminalWidget::updateScrollBar()
{
    if (!m_bar)
        return;
    const QSignalBlocker block(m_bar);
    m_bar->setRange(0, sbSize());
    m_bar->setPageStep(m_rows);
    m_bar->setValue(sbSize() - m_scroll);
    m_bar->setVisible(sbSize() > 0 && !m_altScreen);
}

void TerminalWidget::setScroll(int linesFromBottom)
{
    linesFromBottom = qBound(0, linesFromBottom, sbSize());
    if (linesFromBottom == m_scroll)
        return;
    m_scroll = linesFromBottom;
    updateScrollBar();
    markAllDirty();
}

void TerminalWidget::markDirty(int firstRow, int lastRow)
{
    if (m_scroll != 0) { // screen rows are displaced; keep it simple
        markAllDirty();
        return;
    }
    firstRow = qMax(0, firstRow);
    lastRow = qMin(m_rows - 1, lastRow);
    if (lastRow < firstRow)
        return;
    // One extra pixel row either side for underlines and tall glyphs.
    m_dirty += QRect(0, kPad + firstRow * m_cellH - 1, width(), (lastRow - firstRow + 1) * m_cellH + 2);
    if (m_repaint && !m_repaint->isActive())
        m_repaint->start();
}

void TerminalWidget::markAllDirty()
{
    m_allDirty = true;
    if (m_repaint && !m_repaint->isActive())
        m_repaint->start();
}

QRect TerminalWidget::cellRect(int viewRow, int col, int span) const
{
    return {kPad + col * m_cellW, kPad + viewRow * m_cellH, span * m_cellW, m_cellH};
}

TerminalWidget::Pos TerminalWidget::posAt(const QPoint &p, bool clampToGrid) const
{
    int col = int(std::floor(double(p.x() - kPad) / m_cellW));
    int row = int(std::floor(double(p.y() - kPad) / m_cellH));
    if (clampToGrid) {
        col = qBound(0, col, m_cols - 1);
        row = qBound(0, row, m_rows - 1);
    }
    return {sbSize() - m_scroll + row, col};
}

VTermScreenCell TerminalWidget::cellAt(int line, int col) const
{
    if (line < 0 || col < 0 || col >= m_cols)
        return blankCell();
    if (line < sbSize()) {
        const Line &l = m_scrollback[size_t(line)];
        return col < int(l.size()) ? l[size_t(col)] : blankCell();
    }
    const int row = line - sbSize();
    if (row >= m_rows)
        return blankCell();
    VTermScreenCell cell;
    if (!vterm_screen_get_cell(m_screen, VTermPos{row, col}, &cell))
        return blankCell();
    return cell;
}

QColor TerminalWidget::color(VTermColor c, bool foreground) const
{
    if (foreground ? VTERM_COLOR_IS_DEFAULT_FG(&c) : VTERM_COLOR_IS_DEFAULT_BG(&c))
        return foreground ? m_fg : m_bg;
    vterm_screen_convert_color_to_rgb(m_screen, &c);
    return QColor(c.rgb.red, c.rgb.green, c.rgb.blue);
}

// ---------------------------------------------------------------- painting

void TerminalWidget::paintEvent(QPaintEvent *e)
{
    QPainter p(this);
    const QRect clip = e->rect();
    p.fillRect(clip, m_bg);

    const int r0 = qMax(0, (clip.top() - kPad) / m_cellH);
    const int r1 = qMin(m_rows - 1, (clip.bottom() - kPad) / m_cellH);
    const int c0 = qMax(0, (clip.left() - kPad) / m_cellW - 1);
    const int c1 = qMin(m_cols - 1, (clip.right() - kPad) / m_cellW + 1);
    for (int r = r0; r <= r1; ++r)
        paintRow(p, r, c0, c1);

    if (!m_overlay.isEmpty()) {
        p.fillRect(rect(), QColor(16, 18, 22, 150));
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() + 1);
        p.setFont(f);
        const QFontMetrics fm(f);
        QRect box = fm.boundingRect(QRect(0, 0, qMax(60, width() - 80), height()),
                                    Qt::AlignCenter | Qt::TextWordWrap, m_overlay);
        box.adjust(-18, -10, 18, 10);
        box.moveCenter(rect().center());
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QColor(255, 255, 255, 30));
        p.setBrush(QColor(38, 42, 52, 235));
        p.drawRoundedRect(box, 8, 8);
        p.setPen(QColor(0xe6, 0xe8, 0xee));
        p.drawText(box, Qt::AlignCenter | Qt::TextWordWrap, m_overlay);
    }
}

void TerminalWidget::paintRow(QPainter &p, int viewRow, int c0, int c1)
{
    const int line = sbSize() - m_scroll + viewRow;
    const int y = kPad + viewRow * m_cellH;
    const bool cursorRow = m_scroll == 0 && m_cursorVisible && viewRow == m_cursor.row && m_overlay.isEmpty();
    const bool focused = hasFocus();
    const bool cursorOn = cursorRow && (!focused || !m_cursorBlink || m_blinkOn);

    struct Item {
        int col, span;
        QColor fg, bg;
        QString text;
        int font;
        bool underline, strike, ascii;
    };
    QVarLengthArray<Item, 256> items;

    // A wide character that starts left of the clip still has to be drawn.
    if (c0 > 0 && cellAt(line, c0 - 1).width == 2)
        --c0;

    for (int col = c0; col <= c1; ++col) {
        const VTermScreenCell cell = cellAt(line, col);
        const int span = cell.width == 2 ? 2 : 1;
        QColor fg = color(cell.fg, true);
        QColor bg = color(cell.bg, false);
        if (cell.attrs.reverse)
            std::swap(fg, bg);
        if (m_selActive && selected(line, col))
            bg = m_selBg;
        const bool block = cursorOn && focused && col == m_cursor.col
                           && m_cursorShape == VTERM_PROP_CURSORSHAPE_BLOCK;
        if (block) {
            bg = m_cursorColor;
            fg = m_bg;
        }
        Item it{col, span, fg, bg, {}, (cell.attrs.bold ? 1 : 0) | (cell.attrs.italic ? 2 : 0),
                cell.attrs.underline != 0, cell.attrs.strike != 0, false};
        if (!cell.attrs.conceal && cell.chars[0] != 0 && cell.chars[0] != ' ') {
            int n = 0;
            while (n < VTERM_MAX_CHARS_PER_CELL && cell.chars[n])
                ++n;
            it.text = QString::fromUcs4(reinterpret_cast<const char32_t *>(cell.chars), n);
            it.ascii = n == 1 && cell.chars[0] < 0x7f && span == 1;
        }
        items.append(it);
        col += span - 1;
    }

    // Backgrounds first (merged into runs), so glyphs that overhang their
    // cell are not clipped by the neighbour's background.
    for (int i = 0; i < items.size();) {
        int j = i + 1;
        while (j < items.size() && items[j].bg == items[i].bg)
            ++j;
        if (items[i].bg != m_bg) {
            const int x0 = kPad + items[i].col * m_cellW;
            const int x1 = kPad + (items[j - 1].col + items[j - 1].span) * m_cellW;
            p.fillRect(x0, y, x1 - x0, m_cellH, items[i].bg);
        }
        i = j;
    }

    for (int i = 0; i < items.size();) {
        const Item &it = items[i];
        int j = i + 1;
        const int x = kPad + it.col * m_cellW;
        if (it.text.isEmpty()) {
            if (it.underline || it.strike) {
                p.setPen(it.fg);
                if (it.underline)
                    p.drawLine(x, y + m_ascent + 1, x + it.span * m_cellW - 1, y + m_ascent + 1);
                if (it.strike)
                    p.drawLine(x, y + m_cellH / 2, x + it.span * m_cellW - 1, y + m_cellH / 2);
            }
            i = j;
            continue;
        }
        QString text = it.text;
        if (it.ascii && m_exactAdvance) {
            while (j < items.size() && items[j].ascii && items[j].fg == it.fg && items[j].font == it.font
                   && items[j].underline == it.underline && items[j].strike == it.strike) {
                text += items[j].text;
                ++j;
            }
        }
        const int w = (items[j - 1].col + items[j - 1].span - it.col) * m_cellW;
        p.setFont(m_fonts[it.font]);
        p.setPen(it.fg);
        p.drawText(QPoint(x, y + m_ascent), text);
        if (it.underline)
            p.drawLine(x, y + m_ascent + 1, x + w - 1, y + m_ascent + 1);
        if (it.strike)
            p.drawLine(x, y + m_cellH / 2, x + w - 1, y + m_cellH / 2);
        i = j;
    }

    if (cursorRow && m_cursor.col >= c0 && m_cursor.col <= c1) {
        const int span = cellAt(line, m_cursor.col).width == 2 ? 2 : 1;
        const QRect r = cellRect(viewRow, m_cursor.col, span);
        if (!focused) {
            p.setPen(m_cursorColor);
            p.setBrush(Qt::NoBrush);
            p.drawRect(r.adjusted(0, 0, -1, -1));
        } else if (cursorOn && m_cursorShape == VTERM_PROP_CURSORSHAPE_UNDERLINE) {
            p.fillRect(r.left(), r.bottom() - 1, r.width(), 2, m_cursorColor);
        } else if (cursorOn && m_cursorShape == VTERM_PROP_CURSORSHAPE_BAR_LEFT) {
            p.fillRect(r.left(), r.top(), 2, r.height(), m_cursorColor);
        }
    }
}

// ---------------------------------------------------------------- selection

void TerminalWidget::selectionBounds(Pos &a, Pos &b) const
{
    a = m_selStart;
    b = m_selEnd;
    if (b < a)
        std::swap(a, b);
}

bool TerminalWidget::selected(int line, int col) const
{
    Pos a, b;
    selectionBounds(a, b);
    const Pos p{line, col};
    return !(p < a) && !(b < p);
}

void TerminalWidget::clearSelection()
{
    if (!m_selActive)
        return;
    m_selActive = false;
    markAllDirty();
}

QString TerminalWidget::lineText(int line, int c0, int c1) const
{
    QString s;
    for (int col = c0; col <= c1 && col < m_cols; ++col) {
        const VTermScreenCell cell = cellAt(line, col);
        if (cell.chars[0] == 0) {
            s += QLatin1Char(' ');
        } else {
            int n = 0;
            while (n < VTERM_MAX_CHARS_PER_CELL && cell.chars[n])
                ++n;
            s += QString::fromUcs4(reinterpret_cast<const char32_t *>(cell.chars), n);
        }
        if (cell.width == 2)
            ++col;
    }
    return s;
}

QString TerminalWidget::selectedText() const
{
    if (!m_selActive)
        return {};
    Pos a, b;
    selectionBounds(a, b);
    QStringList lines;
    for (int line = a.line; line <= b.line; ++line) {
        const int c0 = line == a.line ? a.col : 0;
        const int c1 = line == b.line ? b.col : m_cols - 1;
        QString s = lineText(line, c0, c1);
        // Cells that were never written to are not real trailing spaces.
        if (line != b.line || c1 >= m_cols - 1) {
            while (s.endsWith(QLatin1Char(' ')))
                s.chop(1);
        }
        lines << s;
    }
    return lines.join(QLatin1Char('\n'));
}

void TerminalWidget::selectWordAt(Pos p)
{
    const bool word = isWordChar(cellAt(p.line, p.col).chars[0]);
    int c0 = p.col, c1 = p.col;
    if (word) {
        while (c0 > 0 && isWordChar(cellAt(p.line, c0 - 1).chars[0]))
            --c0;
        while (c1 < m_cols - 1 && isWordChar(cellAt(p.line, c1 + 1).chars[0]))
            ++c1;
    }
    m_selStart = {p.line, c0};
    m_selEnd = {p.line, c1};
    m_selActive = true;
    markAllDirty();
}

void TerminalWidget::selectLineAt(int line)
{
    m_selStart = {line, 0};
    m_selEnd = {line, m_cols - 1};
    m_selActive = true;
    markAllDirty();
}

void TerminalWidget::selectAll()
{
    m_selStart = {0, 0};
    m_selEnd = {totalLines() - 1, m_cols - 1};
    m_selActive = true;
    markAllDirty();
}

void TerminalWidget::copy()
{
    const QString text = selectedText();
    if (!text.isEmpty())
        QGuiApplication::clipboard()->setText(text);
}

void TerminalWidget::paste(bool fromSelection)
{
    QClipboard *cb = QGuiApplication::clipboard();
    QString text = fromSelection && cb->supportsSelection() ? cb->text(QClipboard::Selection) : cb->text();
    if (text.isEmpty())
        return;
    text.replace(QLatin1String("\r\n"), QLatin1String("\r"));
    text.replace(QLatin1Char('\n'), QLatin1Char('\r'));
    // Never let pasted data close the bracketed paste early.
    text.remove(QLatin1String("\x1b[201~"));
    setScroll(0);
    vterm_keyboard_start_paste(m_vt); // emits ESC[200~ only when the app asked for it
    m_out += text.toUtf8();
    vterm_keyboard_end_paste(m_vt);
    flushOutput();
}

// ---------------------------------------------------------------- keyboard

VTermModifier TerminalWidget::vtermMods(Qt::KeyboardModifiers m) const
{
    int mod = VTERM_MOD_NONE;
    if (m & Qt::ShiftModifier)
        mod |= VTERM_MOD_SHIFT;
    if (m & Qt::AltModifier)
        mod |= VTERM_MOD_ALT;
    if (m & Qt::ControlModifier)
        mod |= VTERM_MOD_CTRL;
    return VTermModifier(mod);
}

bool TerminalWidget::focusNextPrevChild(bool)
{
    return false; // Tab belongs to the terminal
}

bool TerminalWidget::event(QEvent *e)
{
    if (e->type() == QEvent::ShortcutOverride) {
        // Everything typed here goes to the remote side, not to window shortcuts.
        e->accept();
        return true;
    }
    if (e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) {
            keyPressEvent(ke);
            return true;
        }
    }
    return QWidget::event(e);
}

void TerminalWidget::keyPressEvent(QKeyEvent *e)
{
    const int key = e->key();
    const Qt::KeyboardModifiers mods = e->modifiers();
    const bool ctrl = mods & Qt::ControlModifier;
    const bool shift = mods & Qt::ShiftModifier;
    const bool alt = mods & Qt::AltModifier;
    e->accept();

    // Local shortcuts.
    if (ctrl && shift && key == Qt::Key_C) {
        copy();
        return;
    }
    if ((ctrl && shift && key == Qt::Key_V) || (shift && !ctrl && key == Qt::Key_Insert)) {
        paste();
        return;
    }
    if (ctrl && shift && key == Qt::Key_A) {
        selectAll();
        return;
    }
    if (shift && !ctrl && !m_altScreen && (key == Qt::Key_PageUp || key == Qt::Key_PageDown)) {
        setScroll(m_scroll + (key == Qt::Key_PageUp ? 1 : -1) * qMax(1, m_rows - 1));
        return;
    }
    if (shift && ctrl && !m_altScreen && (key == Qt::Key_Up || key == Qt::Key_Down)) {
        setScroll(m_scroll + (key == Qt::Key_Up ? 1 : -1));
        return;
    }

    switch (key) { // pure modifier presses produce nothing
    case Qt::Key_Shift: case Qt::Key_Control: case Qt::Key_Alt: case Qt::Key_Meta: case Qt::Key_AltGr:
    case Qt::Key_CapsLock: case Qt::Key_NumLock: case Qt::Key_ScrollLock: case Qt::Key_Super_L:
    case Qt::Key_Super_R: case Qt::Key_Hyper_L: case Qt::Key_Hyper_R: case Qt::Key_unknown:
        return;
    default:
        break;
    }

    VTermKey vk = VTERM_KEY_NONE;
    VTermModifier vmod = vtermMods(mods);
    switch (key) {
    // libvterm would encode modified Enter/Backspace/Escape as CSI u, which
    // shells do not understand; send them plain (keeping Alt as ESC prefix).
    case Qt::Key_Return:
    case Qt::Key_Enter:     vk = VTERM_KEY_ENTER; vmod = VTermModifier(vmod & VTERM_MOD_ALT); break;
    case Qt::Key_Escape:    vk = VTERM_KEY_ESCAPE; vmod = VTermModifier(vmod & VTERM_MOD_ALT); break;
    case Qt::Key_Backspace:
        if (ctrl) { // conventional: Ctrl+Backspace deletes a word
            send(alt ? QByteArray("\x1b\x08") : QByteArray("\x08"));
            setScroll(0);
            clearSelection();
            return;
        }
        vk = VTERM_KEY_BACKSPACE;
        vmod = VTermModifier(vmod & VTERM_MOD_ALT);
        break;
    case Qt::Key_Tab:       vk = VTERM_KEY_TAB; vmod = VTermModifier(vmod & ~VTERM_MOD_CTRL); break;
    case Qt::Key_Backtab:   vk = VTERM_KEY_TAB; vmod = VTermModifier((vmod & VTERM_MOD_ALT) | VTERM_MOD_SHIFT); break;
    case Qt::Key_Up:        vk = VTERM_KEY_UP; break;
    case Qt::Key_Down:      vk = VTERM_KEY_DOWN; break;
    case Qt::Key_Left:      vk = VTERM_KEY_LEFT; break;
    case Qt::Key_Right:     vk = VTERM_KEY_RIGHT; break;
    case Qt::Key_Insert:    vk = VTERM_KEY_INS; break;
    case Qt::Key_Delete:    vk = VTERM_KEY_DEL; break;
    case Qt::Key_Home:      vk = VTERM_KEY_HOME; break;
    case Qt::Key_End:       vk = VTERM_KEY_END; break;
    case Qt::Key_PageUp:    vk = VTERM_KEY_PAGEUP; break;
    case Qt::Key_PageDown:  vk = VTERM_KEY_PAGEDOWN; break;
    case Qt::Key_Clear:     vk = VTERM_KEY_KP_5; break; // keypad 5 without NumLock
    default:
        if (key >= Qt::Key_F1 && key <= Qt::Key_F35)
            vk = VTermKey(VTERM_KEY_FUNCTION(key - Qt::Key_F1 + 1));
        break;
    }

    QByteArray bytes;
    if (vk != VTERM_KEY_NONE) {
        vterm_keyboard_key(m_vt, vk, vmod);
    } else if (ctrl && !(mods & Qt::KeypadModifier && e->text().isEmpty())) {
        // Classic control characters. libvterm's own encoder uses CSI u for
        // several of these (Ctrl+I, Ctrl+M, Ctrl+[ ...), so do it by hand.
        int c = -1;
        if (key >= Qt::Key_A && key <= Qt::Key_Z)
            c = key - Qt::Key_A + 1;
        else if (key == Qt::Key_Space || key == Qt::Key_At || key == Qt::Key_2)
            c = 0;
        else if (key == Qt::Key_BracketLeft || key == Qt::Key_3)
            c = 0x1b;
        else if (key == Qt::Key_Backslash || key == Qt::Key_4)
            c = 0x1c;
        else if (key == Qt::Key_BracketRight || key == Qt::Key_5)
            c = 0x1d;
        else if (key == Qt::Key_AsciiCircum || key == Qt::Key_6)
            c = 0x1e;
        else if (key == Qt::Key_Underscore || key == Qt::Key_Minus || key == Qt::Key_Slash || key == Qt::Key_7)
            c = 0x1f;
        else if (key == Qt::Key_Question || key == Qt::Key_8)
            c = 0x7f;
        if (c >= 0) {
            bytes.append(char(c));
        } else if (!e->text().isEmpty()) {
            bytes = e->text().toUtf8(); // e.g. AltGr combinations reported with Ctrl
        }
        if (alt && !bytes.isEmpty())
            bytes.prepend('\x1b');
    } else if (!e->text().isEmpty()) {
        bytes = e->text().toUtf8();
        if (alt)
            bytes.prepend('\x1b'); // Alt acts as Meta
    }

    if (bytes.isEmpty() && m_out.isEmpty())
        return;
    send(bytes);
    setScroll(0);
    clearSelection();
}

void TerminalWidget::inputMethodEvent(QInputMethodEvent *e)
{
    if (!e->commitString().isEmpty()) {
        send(e->commitString().toUtf8());
        setScroll(0);
    }
    e->accept();
}

QVariant TerminalWidget::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (query == Qt::ImCursorRectangle)
        return cellRect(m_cursor.row, m_cursor.col);
    return QWidget::inputMethodQuery(query);
}

void TerminalWidget::focusInEvent(QFocusEvent *e)
{
    QWidget::focusInEvent(e);
    m_blinkOn = true;
    if (m_cursorBlink)
        m_blink->start();
    vterm_state_focus_in(m_state);
    flushOutput();
    markDirty(m_cursor.row, m_cursor.row);
}

void TerminalWidget::focusOutEvent(QFocusEvent *e)
{
    QWidget::focusOutEvent(e);
    m_blink->stop();
    vterm_state_focus_out(m_state);
    flushOutput();
    markDirty(m_cursor.row, m_cursor.row);
}

// ---------------------------------------------------------------- mouse

bool TerminalWidget::mouseReporting(Qt::KeyboardModifiers m) const
{
    return m_mouseMode != VTERM_PROP_MOUSE_NONE && !(m & Qt::ShiftModifier);
}

static int vtermButton(Qt::MouseButton b)
{
    switch (b) {
    case Qt::LeftButton: return 1;
    case Qt::MiddleButton: return 2;
    case Qt::RightButton: return 3;
    default: return 0;
    }
}

void TerminalWidget::mousePressEvent(QMouseEvent *e)
{
    setFocus(Qt::MouseFocusReason);
    const Pos pos = posAt(e->pos());
    if (mouseReporting(e->modifiers())) {
        const VTermModifier mod = VTermModifier(vtermMods(e->modifiers()) & ~VTERM_MOD_SHIFT);
        vterm_mouse_move(m_vt, pos.line - (sbSize() - m_scroll), pos.col, mod);
        if (const int b = vtermButton(e->button()))
            vterm_mouse_button(m_vt, b, true, mod);
        flushOutput();
        return;
    }
    if (e->button() == Qt::MiddleButton) {
        paste(true);
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;

    // Qt reports double clicks itself; count further clicks for line selection.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool chained = now - m_lastClickMs < QGuiApplication::styleHints()->mouseDoubleClickInterval()
                         && (e->pos() - m_lastClickPos).manhattanLength() < 6;
    m_clickCount = chained ? m_clickCount + 1 : 1;
    m_lastClickMs = now;
    m_lastClickPos = e->pos();
    if (m_clickCount >= 3) {
        selectLineAt(pos.line);
        m_selecting = false;
        return;
    }
    const bool hadSelection = m_selActive;
    m_selActive = false;
    m_selecting = true;
    m_selStart = m_selEnd = pos;
    if (hadSelection)
        markAllDirty();
}

void TerminalWidget::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (mouseReporting(e->modifiers())) {
        mousePressEvent(e);
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    m_clickCount = 2;
    m_lastClickMs = QDateTime::currentMSecsSinceEpoch();
    m_lastClickPos = e->pos();
    m_selecting = false;
    selectWordAt(posAt(e->pos()));
}

void TerminalWidget::mouseMoveEvent(QMouseEvent *e)
{
    const Pos pos = posAt(e->pos());
    if (mouseReporting(e->modifiers())) {
        if (m_mouseMode == VTERM_PROP_MOUSE_MOVE
            || (m_mouseMode == VTERM_PROP_MOUSE_DRAG && e->buttons() != Qt::NoButton)) {
            vterm_mouse_move(m_vt, pos.line - (sbSize() - m_scroll), pos.col,
                             VTermModifier(vtermMods(e->modifiers()) & ~VTERM_MOD_SHIFT));
            flushOutput();
        }
        return;
    }
    if (!m_selecting || !(e->buttons() & Qt::LeftButton))
        return;
    // Dragging past the top or bottom edge scrolls through the scrollback.
    if (e->pos().y() < kPad)
        setScroll(m_scroll + 1);
    else if (e->pos().y() > height() - kPad)
        setScroll(m_scroll - 1);
    const Pos p = posAt(e->pos());
    if (p == m_selEnd && m_selActive)
        return;
    m_selEnd = p;
    m_selActive = !(m_selStart == m_selEnd);
    markAllDirty();
}

void TerminalWidget::mouseReleaseEvent(QMouseEvent *e)
{
    if (mouseReporting(e->modifiers())) {
        const Pos pos = posAt(e->pos());
        const VTermModifier mod = VTermModifier(vtermMods(e->modifiers()) & ~VTERM_MOD_SHIFT);
        vterm_mouse_move(m_vt, pos.line - (sbSize() - m_scroll), pos.col, mod);
        if (const int b = vtermButton(e->button()))
            vterm_mouse_button(m_vt, b, false, mod);
        flushOutput();
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    m_selecting = false;
    if (m_selActive && QGuiApplication::clipboard()->supportsSelection())
        QGuiApplication::clipboard()->setText(selectedText(), QClipboard::Selection);
}

void TerminalWidget::wheelEvent(QWheelEvent *e)
{
    m_wheelAcc += e->angleDelta().y();
    const int steps = m_wheelAcc / 120;
    if (steps == 0) {
        e->accept();
        return;
    }
    m_wheelAcc -= steps * 120;
    const int lines = qAbs(steps) * 3;
    const bool up = steps > 0;

    if (mouseReporting(e->modifiers())) {
        const Pos pos = posAt(e->position().toPoint());
        const VTermModifier mod = VTermModifier(vtermMods(e->modifiers()) & ~VTERM_MOD_SHIFT);
        vterm_mouse_move(m_vt, pos.line - (sbSize() - m_scroll), pos.col, mod);
        for (int i = 0; i < qAbs(steps); ++i)
            vterm_mouse_button(m_vt, up ? 4 : 5, true, mod);
        flushOutput();
    } else if (m_altScreen) {
        // Full-screen programs (less, man, vim) have no scrollback: send arrows.
        for (int i = 0; i < lines; ++i)
            vterm_keyboard_key(m_vt, up ? VTERM_KEY_UP : VTERM_KEY_DOWN, VTERM_MOD_NONE);
        flushOutput();
    } else {
        setScroll(m_scroll + (up ? lines : -lines));
    }
    e->accept();
}

void TerminalWidget::contextMenuEvent(QContextMenuEvent *e)
{
    if (e->reason() == QContextMenuEvent::Mouse && mouseReporting(e->modifiers()))
        return;
    QMenu menu(this);
    QAction *copyAct = menu.addAction(tr("Copy"), this, [this] { copy(); });
    copyAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    copyAct->setEnabled(m_selActive);
    QAction *pasteAct = menu.addAction(tr("Paste"), this, [this] { paste(); });
    pasteAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_V));
    pasteAct->setEnabled(!QGuiApplication::clipboard()->text().isEmpty());
    menu.addAction(tr("Select all"), this, [this] { selectAll(); });
    menu.addSeparator();
    menu.addAction(tr("Clear"), this, [this] {
        // Drop the scrollback and ask the shell to redraw its prompt.
        m_scrollback.clear();
        m_scroll = 0;
        m_selActive = false;
        updateScrollBar();
        markAllDirty();
        if (!m_altScreen)
            send(QByteArray("\x0c"));
    });
    menu.exec(e->globalPos());
}
