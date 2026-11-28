// A terminal emulator widget. libvterm does the escape-sequence parsing and
// keeps the screen model; this class renders it, keeps the scrollback and
// translates keyboard and mouse input. It is transport agnostic: bytes from
// the remote side go into feed(), bytes for the remote side come out of
// input().
#pragma once

#include <QColor>
#include <QFont>
#include <QPoint>
#include <QRegion>
#include <QString>
#include <QWidget>

#include <deque>
#include <vector>

#include <vterm.h>

class QScrollBar;
class QTimer;

class TerminalWidget : public QWidget {
    Q_OBJECT
public:
    explicit TerminalWidget(QWidget *parent = nullptr);
    ~TerminalWidget() override;

    void feed(const QByteArray &data);      // bytes from the remote side
    void reset();                            // clear screen + scrollback
    int columns() const { return m_cols; }
    int rows() const { return m_rows; }
    void setOverlay(const QString &text);    // centered dim message; empty hides

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

Q_SIGNALS:
    void input(const QByteArray &data);      // bytes to send to the remote
    void sizeChanged(int columns, int rows); // after a widget resize changed the grid
    void titleChanged(const QString &title);

protected:
    bool event(QEvent *e) override;
    bool focusNextPrevChild(bool next) override;
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void inputMethodEvent(QInputMethodEvent *e) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void focusInEvent(QFocusEvent *e) override;
    void focusOutEvent(QFocusEvent *e) override;

private:
    using Line = std::vector<VTermScreenCell>;
    struct Pos { // a cell in "absolute" coordinates: scrollback lines first, then the screen
        int line = 0, col = 0;
        bool operator==(const Pos &o) const = default;
        bool operator<(const Pos &o) const { return line != o.line ? line < o.line : col < o.col; }
    };

    // libvterm callbacks
    static int cbDamage(VTermRect rect, void *user);
    static int cbMoveCursor(VTermPos pos, VTermPos oldpos, int visible, void *user);
    static int cbSetTermProp(VTermProp prop, VTermValue *val, void *user);
    static int cbBell(void *user);
    static int cbPushLine(int cols, const VTermScreenCell *cells, void *user);
    static int cbPopLine(int cols, VTermScreenCell *cells, void *user);
    static int cbClearScrollback(void *user);
    static void cbOutput(const char *s, size_t len, void *user);

    void applyColors();
    void updateMetrics();
    void updateGrid();
    void updateScrollBar();
    void setScroll(int linesFromBottom);
    void markDirty(int firstRow, int lastRow);
    void markAllDirty();
    void flushOutput();
    void send(const QByteArray &bytes);

    int sbSize() const { return int(m_scrollback.size()); }
    int totalLines() const { return sbSize() + m_rows; }
    VTermScreenCell cellAt(int line, int col) const;
    QColor color(VTermColor c, bool foreground) const;
    QRect cellRect(int viewRow, int col, int span = 1) const;
    Pos posAt(const QPoint &p, bool clampToGrid = true) const;
    void paintRow(QPainter &p, int viewRow, int c0, int c1);

    void selectionBounds(Pos &a, Pos &b) const;
    bool selected(int line, int col) const;
    void clearSelection();
    QString selectedText() const;
    QString lineText(int line, int c0, int c1) const;
    void selectWordAt(Pos p);
    void selectLineAt(int line);
    void copy();
    void paste(bool fromSelection = false);
    void selectAll();
    VTermModifier vtermMods(Qt::KeyboardModifiers m) const;
    bool mouseReporting(Qt::KeyboardModifiers m) const;

    VTerm *m_vt = nullptr;
    VTermScreen *m_screen = nullptr;
    VTermState *m_state = nullptr;
    int m_rows = 24, m_cols = 80;

    std::deque<Line> m_scrollback;
    int m_scroll = 0; // lines scrolled back from the bottom

    QFont m_fonts[4]; // regular, bold, italic, bold italic
    int m_cellW = 8, m_cellH = 16, m_ascent = 12;
    bool m_exactAdvance = false;
    QColor m_fg, m_bg, m_selBg, m_cursorColor;

    VTermPos m_cursor{0, 0};
    bool m_cursorVisible = true, m_cursorBlink = true, m_blinkOn = true;
    int m_cursorShape = VTERM_PROP_CURSORSHAPE_BLOCK;
    bool m_altScreen = false;
    int m_mouseMode = VTERM_PROP_MOUSE_NONE;
    QString m_titleBuf;

    bool m_selActive = false, m_selecting = false;
    Pos m_selStart, m_selEnd;
    int m_clickCount = 0;
    qint64 m_lastClickMs = 0;
    QPoint m_lastClickPos;
    int m_wheelAcc = 0;

    QByteArray m_out;
    QRegion m_dirty;
    bool m_allDirty = false;
    QTimer *m_repaint = nullptr;
    QTimer *m_blink = nullptr;
    QScrollBar *m_bar = nullptr;
    QString m_overlay;
};
