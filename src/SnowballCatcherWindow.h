#pragma once

#include <QPointF>
#include <QPointer>
#include <QRasterWindow>
#include <QSize>
#include <functional>

class QMouseEvent;
class QPaintEvent;
class QScreen;
class QShowEvent;

// Transparent full-monitor click catcher used only while snowball mode is armed
// and snowballEnabled is true. It is created lazily and hidden whenever input
// must pass through to the desktop.
class SnowballCatcherWindow : public QRasterWindow
{
public:
    using PointCallback = std::function<void(const QPointF &)>;
    using VoidCallback = std::function<void()>;

    SnowballCatcherWindow(QScreen *screen,
                          PointCallback onLeftPress,
                          PointCallback onLeftMove,
                          PointCallback onLeftRelease,
                          VoidCallback onRightClick);

    void setActive(bool active);
    void setThrowSpeed(float throwSpeed);
    void syncGeometry();

protected:
    void showEvent(QShowEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void configureShell();

    QPointer<QScreen> m_targetScreen;
    PointCallback m_onLeftPress;
    PointCallback m_onLeftMove;
    PointCallback m_onLeftRelease;
    VoidCallback m_onRightClick;
    bool m_active = false;
    bool m_leftPressed = false;
    float m_throwSpeed = 1.0f;
    QPointF m_pressPos;
    QPointF m_currentPos;
};
