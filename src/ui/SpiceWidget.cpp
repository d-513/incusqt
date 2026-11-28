#include "SpiceWidget.h"

#include "core/IncusClient.h"
#include "core/Util.h"

#include <QAbstractEventDispatcher>
#include <QCursor>
#include <QHash>
#include <QImage>
#include <QKeyEvent>
#include <QLocalSocket>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QTimer>
#include <QWheelEvent>

#include <spice-client.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

// Linux evdev key code -> PC XT set 1 scancode. Codes up to 88 are identical;
// the rest are the e0-prefixed keys, written as 0x100 | code as spice expects.
int evdevToXt(int code)
{
    if (code >= 1 && code <= 88)
        return code;
    switch (code) {
    case 89: return 0x73;   // RO
    case 92: return 0x79;   // HENKAN
    case 93: return 0x70;   // KATAKANAHIRAGANA
    case 94: return 0x7b;   // MUHENKAN
    case 96: return 0x11c;  // keypad enter
    case 97: return 0x11d;  // right ctrl
    case 98: return 0x135;  // keypad /
    case 99: return 0x137;  // print screen
    case 100: return 0x138; // right alt
    case 102: return 0x147; // home
    case 103: return 0x148; // up
    case 104: return 0x149; // page up
    case 105: return 0x14b; // left
    case 106: return 0x14d; // right
    case 107: return 0x14f; // end
    case 108: return 0x150; // down
    case 109: return 0x151; // page down
    case 110: return 0x152; // insert
    case 111: return 0x153; // delete
    case 113: return 0x120; // mute
    case 114: return 0x12e; // volume down
    case 115: return 0x130; // volume up
    case 117: return 0x59;  // keypad =
    case 119: return 0x146; // pause/break
    case 124: return 0x7d;  // yen
    case 125: return 0x15b; // left super
    case 126: return 0x15c; // right super
    case 127: return 0x15d; // menu
    default: return 0;
    }
}

// Fallback for events without a native scancode (synthetic events, platforms
// that do not report one). Assumes a US layout.
int qtKeyToXt(int key)
{
    static const QHash<int, int> map = {
        {Qt::Key_Escape, 0x01}, {Qt::Key_1, 0x02}, {Qt::Key_2, 0x03}, {Qt::Key_3, 0x04}, {Qt::Key_4, 0x05},
        {Qt::Key_5, 0x06}, {Qt::Key_6, 0x07}, {Qt::Key_7, 0x08}, {Qt::Key_8, 0x09}, {Qt::Key_9, 0x0a},
        {Qt::Key_0, 0x0b}, {Qt::Key_Minus, 0x0c}, {Qt::Key_Equal, 0x0d}, {Qt::Key_Backspace, 0x0e},
        {Qt::Key_Tab, 0x0f}, {Qt::Key_Backtab, 0x0f}, {Qt::Key_Q, 0x10}, {Qt::Key_W, 0x11}, {Qt::Key_E, 0x12},
        {Qt::Key_R, 0x13}, {Qt::Key_T, 0x14}, {Qt::Key_Y, 0x15}, {Qt::Key_U, 0x16}, {Qt::Key_I, 0x17},
        {Qt::Key_O, 0x18}, {Qt::Key_P, 0x19}, {Qt::Key_BracketLeft, 0x1a}, {Qt::Key_BracketRight, 0x1b},
        {Qt::Key_Return, 0x1c}, {Qt::Key_Enter, 0x11c}, {Qt::Key_Control, 0x1d}, {Qt::Key_A, 0x1e},
        {Qt::Key_S, 0x1f}, {Qt::Key_D, 0x20}, {Qt::Key_F, 0x21}, {Qt::Key_G, 0x22}, {Qt::Key_H, 0x23},
        {Qt::Key_J, 0x24}, {Qt::Key_K, 0x25}, {Qt::Key_L, 0x26}, {Qt::Key_Semicolon, 0x27},
        {Qt::Key_Apostrophe, 0x28}, {Qt::Key_QuoteLeft, 0x29}, {Qt::Key_Shift, 0x2a}, {Qt::Key_Backslash, 0x2b},
        {Qt::Key_Z, 0x2c}, {Qt::Key_X, 0x2d}, {Qt::Key_C, 0x2e}, {Qt::Key_V, 0x2f}, {Qt::Key_B, 0x30},
        {Qt::Key_N, 0x31}, {Qt::Key_M, 0x32}, {Qt::Key_Comma, 0x33}, {Qt::Key_Period, 0x34},
        {Qt::Key_Slash, 0x35}, {Qt::Key_Alt, 0x38}, {Qt::Key_Space, 0x39}, {Qt::Key_CapsLock, 0x3a},
        {Qt::Key_F1, 0x3b}, {Qt::Key_F2, 0x3c}, {Qt::Key_F3, 0x3d}, {Qt::Key_F4, 0x3e}, {Qt::Key_F5, 0x3f},
        {Qt::Key_F6, 0x40}, {Qt::Key_F7, 0x41}, {Qt::Key_F8, 0x42}, {Qt::Key_F9, 0x43}, {Qt::Key_F10, 0x44},
        {Qt::Key_NumLock, 0x45}, {Qt::Key_ScrollLock, 0x46}, {Qt::Key_F11, 0x57}, {Qt::Key_F12, 0x58},
        {Qt::Key_AltGr, 0x138}, {Qt::Key_Home, 0x147}, {Qt::Key_Up, 0x148}, {Qt::Key_PageUp, 0x149},
        {Qt::Key_Left, 0x14b}, {Qt::Key_Right, 0x14d}, {Qt::Key_End, 0x14f}, {Qt::Key_Down, 0x150},
        {Qt::Key_PageDown, 0x151}, {Qt::Key_Insert, 0x152}, {Qt::Key_Delete, 0x153}, {Qt::Key_Meta, 0x15b},
        {Qt::Key_Super_L, 0x15b}, {Qt::Key_Super_R, 0x15c}, {Qt::Key_Menu, 0x15d}, {Qt::Key_Print, 0x137},
        {Qt::Key_Pause, 0x146},
    };
    return map.value(key, 0);
}

// One SPICE channel: spice-glib talks to one end of a socketpair, the other
// end is pumped to and from a dedicated console WebSocket.
class ChannelPipe : public QObject {
public:
    ChannelPipe(int fd, const QString &wsPath, QObject *parent) : QObject(parent)
    {
        m_local = new QLocalSocket(this);
        m_local->setSocketDescriptor(fd);
        m_ws = incus()->socket(wsPath, this);
        connect(m_local, &QLocalSocket::readyRead, this, [this] {
            const QByteArray data = m_local->readAll();
            if (m_ws->isOpen())
                m_ws->sendBinary(data);
            else
                m_pending += data;
        });
        connect(m_ws, &WebSocket::opened, this, [this] {
            if (!m_pending.isEmpty())
                m_ws->sendBinary(m_pending);
            m_pending.clear();
        });
        connect(m_ws, &WebSocket::binaryMessage, this, [this](const QByteArray &data) { m_local->write(data); });
        connect(m_ws, &WebSocket::closed, this, [this] {
            m_local->flush();
            m_local->disconnectFromServer(); // spice-glib sees EOF on its end
        });
        connect(m_local, &QLocalSocket::disconnected, this, [this] { m_ws->close(); });
        m_ws->open();
    }

private:
    QLocalSocket *m_local;
    WebSocket *m_ws;
    QByteArray m_pending;
};

} // namespace

struct SpiceWidget::Private {
    SpiceWidget *q = nullptr;
    int generation = 0;
    bool active = false;
    QString dataPath; // websocket path used for every SPICE channel
    QPointer<WebSocket> control;
    QObject *pipes = nullptr; // parent of all ChannelPipe objects

    SpiceSession *session = nullptr;
    QList<SpiceChannel *> channels;
    SpiceMainChannel *mainChannel = nullptr;
    SpiceChannel *display = nullptr;
    SpiceInputsChannel *inputs = nullptr;

    QImage image; // wraps spice-glib's primary surface, no copy
    bool marked = false;
    int mouseMode = SPICE_MOUSE_MODE_SERVER;
    int buttonState = 0;
    QPoint lastPos;
    bool haveLastPos = false;
    QHash<quint32, int> pressed; // key identity -> XT scancode
    QTimer resizeTimer;
    QTimer *glibPump = nullptr;

    QRect targetRect() const
    {
        if (image.isNull())
            return {};
        const QSize s = image.size().scaled(q->size(), Qt::KeepAspectRatio);
        return QRect(QPoint((q->width() - s.width()) / 2, (q->height() - s.height()) / 2), s);
    }

    QPoint toGuest(const QPointF &p) const
    {
        const QRect t = targetRect();
        if (t.isEmpty())
            return {};
        const int x = int((p.x() - t.x()) * image.width() / t.width());
        const int y = int((p.y() - t.y()) * image.height() / t.height());
        return QPoint(qBound(0, x, image.width() - 1), qBound(0, y, image.height() - 1));
    }

    void keyDown(int xt)
    {
        if (inputs && xt)
            spice_inputs_channel_key_press(inputs, guint(xt));
    }
    void keyUp(int xt)
    {
        if (inputs && xt)
            spice_inputs_channel_key_release(inputs, guint(xt));
    }
    void releaseAllKeys()
    {
        for (int xt : std::as_const(pressed))
            keyUp(xt);
        pressed.clear();
    }

    // Stopping from inside a GObject signal emission would destroy the
    // emitter under its own feet, so defer to the Qt event loop.
    void stopLater(const QString &reason)
    {
        const int gen = generation;
        QTimer::singleShot(0, q, [this, gen, reason] {
            if (gen != generation || !active)
                return;
            q->stop();
            Q_EMIT q->statusChanged(reason.isEmpty() ? SpiceWidget::tr("Disconnected")
                                                     : SpiceWidget::tr("Disconnected: %1").arg(reason));
        });
    }

    void requestGuestResize()
    {
        if (!mainChannel || !active)
            return;
        const qreal dpr = q->devicePixelRatioF();
        const int w = qMax(640, int(q->width() * dpr)), h = qMax(480, int(q->height() * dpr));
        spice_main_channel_update_display_enabled(mainChannel, 0, TRUE, FALSE);
        spice_main_channel_update_display(mainChannel, 0, 0, 0, w, h, TRUE);
    }

    void setPrimary(int format, int width, int height, int stride, void *data)
    {
        QImage::Format f = QImage::Format_RGB32;
        if (format == SPICE_SURFACE_FMT_16_555)
            f = QImage::Format_RGB555;
        else if (format == SPICE_SURFACE_FMT_16_565)
            f = QImage::Format_RGB16;
        image = data ? QImage(static_cast<const uchar *>(data), width, height, stride, f) : QImage();
        q->updateGeometry();
        q->update();
    }

    // ---- GObject signal handlers

    static void onChannelNew(SpiceSession *, SpiceChannel *channel, gpointer user)
    {
        auto *d = static_cast<Private *>(user);
        d->channels << channel;
        g_signal_connect(channel, "open-fd", G_CALLBACK(onOpenFd), d);

        if (SPICE_IS_MAIN_CHANNEL(channel)) {
            d->mainChannel = SPICE_MAIN_CHANNEL(channel);
            g_signal_connect(channel, "channel-event", G_CALLBACK(onMainEvent), d);
            g_signal_connect(channel, "main-mouse-update", G_CALLBACK(onMouseUpdate), d);
            onMouseUpdate(channel, d);
            return; // connected by spice_session_open_fd itself
        }
        if (SPICE_IS_DISPLAY_CHANNEL(channel)) {
            int id = 0;
            g_object_get(channel, "channel-id", &id, nullptr);
            if (id != 0 || d->display)
                return; // only the first monitor
            d->display = channel;
            g_signal_connect(channel, "display-primary-create", G_CALLBACK(onPrimaryCreate), d);
            g_signal_connect(channel, "display-primary-destroy", G_CALLBACK(onPrimaryDestroy), d);
            g_signal_connect(channel, "display-invalidate", G_CALLBACK(onInvalidate), d);
            g_signal_connect(channel, "display-mark", G_CALLBACK(onMark), d);
            spice_channel_connect(channel);
            SpiceDisplayPrimary primary{};
            if (spice_display_channel_get_primary(channel, 0, &primary)) {
                d->setPrimary(primary.format, primary.width, primary.height, primary.stride, primary.data);
                d->marked = primary.marked;
            }
        } else if (SPICE_IS_INPUTS_CHANNEL(channel)) {
            d->inputs = SPICE_INPUTS_CHANNEL(channel);
            spice_channel_connect(channel);
        } else if (SPICE_IS_CURSOR_CHANNEL(channel)) {
            g_signal_connect(channel, "cursor-set", G_CALLBACK(onCursorSet), d);
            g_signal_connect(channel, "cursor-hide", G_CALLBACK(onCursorHide), d);
            g_signal_connect(channel, "cursor-reset", G_CALLBACK(onCursorReset), d);
            spice_channel_connect(channel);
        }
        // Audio, usbredir, webdav, smartcard and port channels stay unconnected.
    }

    static void onChannelDestroy(SpiceSession *, SpiceChannel *channel, gpointer user)
    {
        auto *d = static_cast<Private *>(user);
        g_signal_handlers_disconnect_by_data(channel, d);
        d->channels.removeAll(channel);
        if (channel == d->display) {
            d->display = nullptr;
            d->setPrimary(0, 0, 0, 0, nullptr);
        }
        if (channel == SPICE_CHANNEL(d->inputs))
            d->inputs = nullptr;
        if (channel == SPICE_CHANNEL(d->mainChannel))
            d->mainChannel = nullptr;
    }

    static void onOpenFd(SpiceChannel *channel, int /*withTls*/, gpointer user)
    {
        auto *d = static_cast<Private *>(user);
        int fds[2];
        if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) < 0) {
            d->stopLater(SpiceWidget::tr("cannot create socket pair"));
            return;
        }
        new ChannelPipe(fds[0], d->dataPath, d->pipes);
        if (!spice_channel_open_fd(channel, fds[1]))
            ::close(fds[1]);
    }

    static void onMainEvent(SpiceChannel *, SpiceChannelEvent event, gpointer user)
    {
        auto *d = static_cast<Private *>(user);
        switch (event) {
        case SPICE_CHANNEL_OPENED:
            Q_EMIT d->q->statusChanged(SpiceWidget::tr("Connected"));
            d->resizeTimer.start();
            break;
        case SPICE_CHANNEL_CLOSED:
            d->stopLater({});
            break;
        case SPICE_CHANNEL_ERROR_CONNECT:
        case SPICE_CHANNEL_ERROR_LINK:
        case SPICE_CHANNEL_ERROR_IO:
            d->stopLater(SpiceWidget::tr("connection to the display failed"));
            break;
        case SPICE_CHANNEL_ERROR_TLS:
        case SPICE_CHANNEL_ERROR_AUTH:
            d->stopLater(SpiceWidget::tr("authentication failed"));
            break;
        default:
            break;
        }
    }

    static void onMouseUpdate(SpiceChannel *channel, gpointer user)
    {
        auto *d = static_cast<Private *>(user);
        int mode = SPICE_MOUSE_MODE_SERVER;
        g_object_get(channel, "mouse-mode", &mode, nullptr);
        d->mouseMode = mode;
        d->haveLastPos = false;
    }

    static void onPrimaryCreate(SpiceChannel *, gint format, gint width, gint height, gint stride, gint /*shmid*/,
                                gpointer data, gpointer user)
    {
        static_cast<Private *>(user)->setPrimary(format, width, height, stride, data);
    }

    static void onPrimaryDestroy(SpiceChannel *, gpointer user)
    {
        static_cast<Private *>(user)->setPrimary(0, 0, 0, 0, nullptr);
    }

    static void onInvalidate(SpiceChannel *, gint x, gint y, gint w, gint h, gpointer user)
    {
        auto *d = static_cast<Private *>(user);
        const QRect t = d->targetRect();
        if (t.isEmpty())
            return;
        const double sx = double(t.width()) / d->image.width(), sy = double(t.height()) / d->image.height();
        d->q->update(QRect(t.x() + int(x * sx) - 1, t.y() + int(y * sy) - 1, int(w * sx) + 3, int(h * sy) + 3));
    }

    static void onMark(SpiceChannel *, gint mark, gpointer user)
    {
        auto *d = static_cast<Private *>(user);
        d->marked = mark;
        d->q->update();
    }

    static void onCursorSet(SpiceCursorChannel *, gint width, gint height, gint hotX, gint hotY, gpointer rgba,
                            gpointer user)
    {
        auto *d = static_cast<Private *>(user);
        if (!rgba || width <= 0 || height <= 0) {
            d->q->unsetCursor();
            return;
        }
        const QImage img(static_cast<const uchar *>(rgba), width, height, width * 4, QImage::Format_RGBA8888);
        d->q->setCursor(QCursor(QPixmap::fromImage(img.copy()), hotX, hotY));
    }

    static void onCursorHide(SpiceCursorChannel *, gpointer user)
    {
        static_cast<Private *>(user)->q->setCursor(Qt::BlankCursor);
    }

    static void onCursorReset(SpiceCursorChannel *, gpointer user)
    {
        static_cast<Private *>(user)->q->unsetCursor();
    }
};

SpiceWidget::SpiceWidget(QWidget *parent) : QWidget(parent), d(new Private)
{
    d->q = this;
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_InputMethodEnabled, false);
    setMinimumSize(320, 200);

    d->resizeTimer.setSingleShot(true);
    d->resizeTimer.setInterval(500);
    connect(&d->resizeTimer, &QTimer::timeout, this, [this] { d->requestGuestResize(); });

    // spice-glib runs on the default GLib main context. Qt normally drives
    // that context itself; if it was built or started without GLib support
    // (QT_NO_GLIB), pump it by hand.
    const auto *dispatcher = QAbstractEventDispatcher::instance();
    if (!dispatcher || !QByteArray(dispatcher->metaObject()->className()).contains("Glib")) {
        d->glibPump = new QTimer(this);
        d->glibPump->setInterval(4);
        connect(d->glibPump, &QTimer::timeout, this, [] {
            while (g_main_context_iteration(nullptr, FALSE)) { }
        });
    }
}

SpiceWidget::~SpiceWidget()
{
    stop();
    delete d;
}

bool SpiceWidget::isActive() const { return d->active; }

QSize SpiceWidget::guestSize() const { return d->image.size(); }

QSize SpiceWidget::sizeHint() const
{
    return d->image.isNull() ? QSize(800, 600) : d->image.size() / devicePixelRatioF();
}

void SpiceWidget::start(const QString &instance)
{
    stop();
    const int gen = ++d->generation;
    d->active = true;
    Q_EMIT activeChanged(true);
    Q_EMIT statusChanged(tr("Connecting…"));

    const QJsonObject body{{"type", "vga"}, {"width", 0}, {"height", 0}};
    incus()->send("POST", QStringLiteral("/1.0/instances/%1/console").arg(Util::enc(instance)), body, this,
                  [this, gen](const Result &r) {
        if (gen != d->generation || !d->active)
            return;
        const QJsonObject fds = r.operation.value("metadata").toObject().value("fds").toObject();
        const QString id = r.operation.value("id").toString();
        if (!r.ok || id.isEmpty() || !fds.contains("0")) {
            stop();
            Q_EMIT statusChanged(tr("Disconnected: %1").arg(r.ok ? tr("the server did not offer a display") : r.error));
            return;
        }
        const QString base = QStringLiteral("/1.0/operations/%1/websocket?secret=").arg(id);
        d->dataPath = base + fds.value("0").toString();

        // The control socket keeps the console operation alive.
        d->control = incus()->socket(base + fds.value("control").toString(), this);
        connect(d->control, &WebSocket::closed, this, [this, gen] {
            if (gen != d->generation || !d->active)
                return;
            stop();
            Q_EMIT statusChanged(tr("Disconnected"));
        });
        d->control->open();

        d->pipes = new QObject(this);
        d->session = spice_session_new();
        g_object_set(d->session, "enable-audio", FALSE, "enable-usbredir", FALSE, "enable-smartcard", FALSE, nullptr);
        g_signal_connect(d->session, "channel-new", G_CALLBACK(Private::onChannelNew), d);
        g_signal_connect(d->session, "channel-destroy", G_CALLBACK(Private::onChannelDestroy), d);
        if (d->glibPump)
            d->glibPump->start();
        spice_session_open_fd(d->session, -1);
    });
}

void SpiceWidget::stop()
{
    ++d->generation;
    const bool wasActive = d->active;
    d->active = false;
    d->resizeTimer.stop();
    d->pressed.clear();
    d->buttonState = 0;
    d->haveLastPos = false;

    if (d->session) {
        for (SpiceChannel *c : std::as_const(d->channels))
            g_signal_handlers_disconnect_by_data(c, d);
        g_signal_handlers_disconnect_by_data(d->session, d);
        d->channels.clear();
        d->mainChannel = nullptr;
        d->display = nullptr;
        d->inputs = nullptr;
        d->image = QImage(); // the surface memory goes away with the session
        spice_session_disconnect(d->session);
        g_object_unref(d->session);
        d->session = nullptr;
    }
    if (d->pipes) {
        d->pipes->deleteLater();
        d->pipes = nullptr;
    }
    if (d->control) {
        d->control->disconnect(this);
        d->control->close();
        d->control->deleteLater();
        d->control = nullptr;
    }
    if (d->glibPump) {
        // Let spice-glib finish tearing its coroutines down, then stop pumping.
        QTimer::singleShot(1000, d->glibPump, [this, gen = d->generation] {
            if (gen == d->generation)
                d->glibPump->stop();
        });
    }
    unsetCursor();
    update();
    if (wasActive)
        Q_EMIT activeChanged(false);
}

void SpiceWidget::sendKeyCombo(const QList<int> &xtScancodes)
{
    for (int xt : xtScancodes)
        d->keyDown(xt);
    for (auto it = xtScancodes.crbegin(); it != xtScancodes.crend(); ++it)
        d->keyUp(*it);
}

void SpiceWidget::sendCtrlAltDel() { sendKeyCombo({0x1d, 0x38, 0x153}); }

bool SpiceWidget::event(QEvent *e)
{
    // Keep Tab, shortcuts and friends away from Qt while the guest has focus.
    if (d->active) {
        if (e->type() == QEvent::ShortcutOverride) {
            e->accept();
            return true;
        }
        if (e->type() == QEvent::KeyPress) {
            keyPressEvent(static_cast<QKeyEvent *>(e));
            return true;
        }
        if (e->type() == QEvent::KeyRelease) {
            keyReleaseEvent(static_cast<QKeyEvent *>(e));
            return true;
        }
    }
    return QWidget::event(e);
}

void SpiceWidget::paintEvent(QPaintEvent *e)
{
    QPainter p(this);
    const QRect t = d->targetRect();
    if (t.isEmpty()) {
        p.fillRect(rect(), Qt::black);
        return;
    }
    // Letterbox bars.
    QRegion bars = QRegion(e->rect()) - t;
    for (const QRect &r : bars)
        p.fillRect(r, Qt::black);
    p.setClipRegion(e->region());
    if (t.size() == d->image.size()) {
        p.drawImage(t.topLeft(), d->image);
    } else {
        const qreal dpr = devicePixelRatioF();
        p.setRenderHint(QPainter::SmoothPixmapTransform, t.width() * dpr < d->image.width());
        p.drawImage(t, d->image);
    }
}

void SpiceWidget::resizeEvent(QResizeEvent *)
{
    if (d->active && d->mainChannel)
        d->resizeTimer.start();
}

void SpiceWidget::keyPressEvent(QKeyEvent *e)
{
    e->accept();
    if (!d->inputs)
        return;
    const quint32 native = e->nativeScanCode();
    int xt = native >= 8 ? evdevToXt(int(native) - 8) : 0;
    if (!xt)
        xt = qtKeyToXt(e->key());
    if (!xt)
        return;
    d->pressed.insert(native ? native : quint32(0x10000 + xt), xt);
    d->keyDown(xt); // auto-repeat is sent as repeated presses, like a real keyboard
}

void SpiceWidget::keyReleaseEvent(QKeyEvent *e)
{
    e->accept();
    if (e->isAutoRepeat() || !d->inputs)
        return;
    const quint32 native = e->nativeScanCode();
    int xt = native >= 8 ? evdevToXt(int(native) - 8) : 0;
    if (!xt)
        xt = qtKeyToXt(e->key());
    if (!xt)
        return;
    d->pressed.remove(native ? native : quint32(0x10000 + xt));
    d->keyUp(xt);
}

void SpiceWidget::focusOutEvent(QFocusEvent *e)
{
    d->releaseAllKeys(); // otherwise e.g. Alt stays down in the guest after Alt+Tab
    QWidget::focusOutEvent(e);
}

static int spiceButton(Qt::MouseButton b)
{
    switch (b) {
    case Qt::LeftButton: return SPICE_MOUSE_BUTTON_LEFT;
    case Qt::MiddleButton: return SPICE_MOUSE_BUTTON_MIDDLE;
    case Qt::RightButton: return SPICE_MOUSE_BUTTON_RIGHT;
    case Qt::BackButton: return SPICE_MOUSE_BUTTON_SIDE;
    case Qt::ForwardButton: return SPICE_MOUSE_BUTTON_EXTRA;
    default: return 0;
    }
}

static int spiceButtonMask(int button)
{
    return button ? 1 << (button - 1) : 0;
}

void SpiceWidget::mouseMoveEvent(QMouseEvent *e)
{
    if (!d->inputs || d->image.isNull())
        return;
    const QPoint pos = e->position().toPoint();
    if (d->mouseMode == SPICE_MOUSE_MODE_CLIENT) {
        const QPoint g = d->toGuest(e->position());
        spice_inputs_channel_position(d->inputs, g.x(), g.y(), 0, d->buttonState);
    } else if (d->haveLastPos) {
        const QPoint delta = pos - d->lastPos;
        if (!delta.isNull())
            spice_inputs_channel_motion(d->inputs, delta.x(), delta.y(), d->buttonState);
    }
    d->lastPos = pos;
    d->haveLastPos = true;
}

void SpiceWidget::mousePressEvent(QMouseEvent *e)
{
    setFocus(Qt::MouseFocusReason);
    const int button = spiceButton(e->button());
    if (!d->inputs || !button)
        return;
    mouseMoveEvent(e);
    d->buttonState |= spiceButtonMask(button);
    spice_inputs_channel_button_press(d->inputs, button, d->buttonState);
}

void SpiceWidget::mouseReleaseEvent(QMouseEvent *e)
{
    const int button = spiceButton(e->button());
    if (!d->inputs || !button)
        return;
    mouseMoveEvent(e);
    d->buttonState &= ~spiceButtonMask(button);
    spice_inputs_channel_button_release(d->inputs, button, d->buttonState);
}

void SpiceWidget::wheelEvent(QWheelEvent *e)
{
    e->accept();
    if (!d->inputs || e->angleDelta().y() == 0)
        return;
    const int button = e->angleDelta().y() > 0 ? SPICE_MOUSE_BUTTON_UP : SPICE_MOUSE_BUTTON_DOWN;
    const int mask = spiceButtonMask(button);
    spice_inputs_channel_button_press(d->inputs, button, d->buttonState | mask);
    spice_inputs_channel_button_release(d->inputs, button, d->buttonState);
}
