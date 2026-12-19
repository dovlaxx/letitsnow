#include "SnowballCatcherWindow.h"
#include "ConfigLimits.h"
#include "Snowball.h"

#include <LayerShellQt/Window>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QRegion>
#include <QScreen>
#include <QShowEvent>
#include <QSurfaceFormat>
#include <algorithm>
#include <cmath>

SnowballCatcherWindow::SnowballCatcherWindow(QScreen *screen,
                                             PointCallback onLeftPress,
                                             PointCallback onLeftMove,
                                             PointCallback onLeftRelease,
                                             VoidCallback onRightClick)
    : m_targetScreen(screen)
    , m_onLeftPress(std::move(onLeftPress))
    , m_onLeftMove(std::move(onLeftMove))
    , m_onLeftRelease(std::move(onLeftRelease))
    , m_onRightClick(std::move(onRightClick))
{
    QSurfaceFormat fmt;
    fmt.setRedBufferSize(8);
    fmt.setGreenBufferSize(8);
    fmt.setBlueBufferSize(8);
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);
    setFlags(Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    setCursor(Qt::CrossCursor);
    if (m_targetScreen) {
        setScreen(m_targetScreen);
        setGeometry(m_targetScreen->geometry());
    }
    configureShell();
    if (m_targetScreen) {
        resize(m_targetScreen->geometry().size());
    }
    create();
}

void SnowballCatcherWindow::setThrowSpeed(float throwSpeed)
{
    m_throwSpeed = std::clamp(throwSpeed, config_limits::kSnowballThrowSpeedMin,
                              config_limits::kSnowballThrowSpeedMax);
    if (m_active && m_leftPressed) {
        update();
    }
}

void SnowballCatcherWindow::syncGeometry()
{
    if (!m_targetScreen) {
        return;
    }
    const QRect geo = m_targetScreen->geometry();
    if (geometry() != geo) {
        setGeometry(geo);
    }
    if (size() != geo.size()) {
        resize(geo.size());
    }
}

void SnowballCatcherWindow::setActive(bool active)
{
    if (m_active == active) {
        if (active && isVisible()) {
            update();
        }
        return;
    }
    m_active = active;
    m_leftPressed = false;
    if (active) {
        syncGeometry();
        show();
        update();
    } else {
        hide();
    }
}

void SnowballCatcherWindow::showEvent(QShowEvent *event)
{
    QRasterWindow::showEvent(event);
    configureShell();
    setMask(QRegion());
    syncGeometry();
}

void SnowballCatcherWindow::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(QRect(QPoint(0, 0), size()), QColor(0, 0, 0, 1));
    if (!m_active) {
        return;
    }

    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QString hint = QStringLiteral("Snowball armed \u2014 drag to throw, right-click to cancel");
    const QFontMetrics fm(p.font());
    const int pillW = fm.horizontalAdvance(hint) + 28;
    const int pillH = 28;
    const QRect pillRect((width() - pillW) / 2, 16, pillW, pillH);
    p.setPen(QPen(QColor(255, 255, 255, 90), 1.0));
    p.setBrush(QColor(18, 24, 34, 175));
    p.drawRoundedRect(pillRect, 14.0, 14.0);
    p.setPen(QColor(240, 246, 255, 235));
    p.drawText(pillRect, Qt::AlignCenter, hint);

    if (m_leftPressed) {
        p.setPen(QPen(QColor(210, 235, 255, 200), 2.5, Qt::DashLine, Qt::RoundCap));
        p.drawLine(m_pressPos, m_currentPos);
        p.setPen(QPen(QColor(255, 255, 255, 230), 2.0));
        p.setBrush(QColor(180, 225, 255, 110));
        p.drawEllipse(m_pressPos, 10.0, 10.0);

        const float dx = static_cast<float>(m_currentPos.x() - m_pressPos.x());
        const float dy = static_cast<float>(m_currentPos.y() - m_pressPos.y());
        const float dragLen = std::hypot(dx, dy);
        if (dragLen >= SnowballPhysics::kClickDragThresholdPx) {
            const SnowballPhysics::SnowballVec2 velocity =
                SnowballPhysics::slingshotVelocity(dx, dy, m_throwSpeed);
            p.setPen(Qt::NoPen);
            for (int step = 1; step <= 8; ++step) {
                const float t = static_cast<float>(step) * 0.042f;
                const SnowballPhysics::SnowballVec2 point = SnowballPhysics::ballisticPoint(
                    static_cast<float>(m_pressPos.x()),
                    static_cast<float>(m_pressPos.y()), velocity.x, velocity.y, t);
                const int alpha = std::max(30, 210 - step * 22);
                const qreal rad = std::max(2.0, 5.2 - static_cast<qreal>(step) * 0.35);
                p.setBrush(QColor(225, 242, 255, alpha));
                p.drawEllipse(QPointF(point.x, point.y), rad, rad);
            }
        }
    }
}

void SnowballCatcherWindow::mousePressEvent(QMouseEvent *event)
{
    if (!m_active) {
        event->ignore();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        m_leftPressed = true;
        m_pressPos = event->position();
        m_currentPos = event->position();
        if (m_onLeftPress) {
            m_onLeftPress(event->position());
        }
        update();
        event->accept();
        return;
    }
    if (event->button() == Qt::RightButton) {
        m_leftPressed = false;
        if (m_onRightClick) {
            m_onRightClick();
        }
        update();
        event->accept();
        return;
    }
    event->ignore();
}

void SnowballCatcherWindow::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_active || !m_leftPressed) {
        event->ignore();
        return;
    }
    m_currentPos = event->position();
    if (m_onLeftMove) {
        m_onLeftMove(event->position());
    }
    update();
    event->accept();
}

void SnowballCatcherWindow::mouseReleaseEvent(QMouseEvent *event)
{
    if (!m_active) {
        m_leftPressed = false;
        event->ignore();
        return;
    }
    if (event->button() == Qt::LeftButton && m_leftPressed) {
        m_leftPressed = false;
        if (m_onLeftRelease) {
            m_onLeftRelease(event->position());
        }
        update();
        event->accept();
        return;
    }
    event->ignore();
}

void SnowballCatcherWindow::configureShell()
{
    auto *layerWin = LayerShellQt::Window::get(this);
    if (!layerWin) {
        return;
    }
    layerWin->setLayer(LayerShellQt::Window::LayerOverlay);
    layerWin->setAnchors(LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop) |
                         LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorBottom) |
                         LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorLeft) |
                         LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorRight));
    layerWin->setExclusiveZone(-1);
    layerWin->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
    layerWin->setScope(QStringLiteral("linux-snow-snowball"));
    layerWin->setActivateOnShow(false);
    layerWin->setCloseOnDismissed(false);
#if LINUX_SNOW_LAYERSHELL_6_6
    layerWin->setWantsToBeOnActiveScreen(false);
    if (m_targetScreen) {
        layerWin->setScreen(m_targetScreen);
    }
#else
    layerWin->setScreenConfiguration(LayerShellQt::Window::ScreenFromQWindow);
#endif
}
