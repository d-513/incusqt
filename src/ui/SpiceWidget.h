// Embedded SPICE console for virtual machines.
//
// The protocol and image decoding are done by spice-client-glib; this widget
// paints the guest framebuffer and feeds keyboard and mouse input. Incus
// exposes the VM's SPICE server through the console API: every SPICE channel
// is its own WebSocket, which we bridge to spice-glib through a socketpair.
#pragma once

#include <QList>
#include <QSize>
#include <QString>
#include <QWidget>

class SpiceWidget : public QWidget {
    Q_OBJECT
public:
    explicit SpiceWidget(QWidget *parent = nullptr);
    ~SpiceWidget() override;

    void start(const QString &instance); // open the VGA console of this instance (current project)
    void stop();
    bool isActive() const;
    // Press all scancodes in order, then release them in reverse order.
    // Codes are PC XT set 1; extended (e0-prefixed) keys are 0x100 | code.
    void sendKeyCombo(const QList<int> &xtScancodes);
    void sendCtrlAltDel();
    QSize guestSize() const;

    QSize sizeHint() const override;

Q_SIGNALS:
    void statusChanged(const QString &text); // "Connecting…", "Connected", "Disconnected: reason"
    void activeChanged(bool active);

protected:
    bool event(QEvent *e) override;
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void keyReleaseEvent(QKeyEvent *e) override;
    void focusOutEvent(QFocusEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;

private:
    struct Private;
    Private *d;
};
