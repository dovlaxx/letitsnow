#pragma once

#include <QPointF>
#include <QPointer>
#include <QRasterWindow>
#include <QSize>
#include <functional>

class QEvent;
class QHideEvent;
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
                          VoidCallback onRightClick,
                          VoidCallback onCancel = {});

    void setActive(bool active);
    void setThrowSpeed(float throwSpeed);
    void setSnowballScale(float snowballScale);
    // Local horizontal wind velocity (px/s) fed to the shared preview integrator.
    void setWindSpeed(float windX);
    void syncGeometry();
    // Test seam
    bool isPressActive() const { return m_leftPressed; }

protected:
    bool event(QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void configureShell();
    void cancelPress();

    QPointer<QScreen> m_targetScreen;
    PointCallback m_onLeftPress;
    PointCallback m_onLeftMove;
    PointCallback m_onLeftRelease;
    VoidCallback m_onRightClick;
    VoidCallback m_onCancel;
    bool m_active = false;
    bool m_leftPressed = false;
    float m_throwSpeed = 1.0f;
    float m_snowballScale = 1.0f;
    float m_windSpeed = 0.0f;
    QPointF m_pressPos;
    QPointF m_currentPos;
};
