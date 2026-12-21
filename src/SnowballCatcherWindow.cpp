#include "SnowballCatcherWindow.h"
#include "ConfigLimits.h"
#include "Snowball.h"

#include <LayerShellQt/Window>
#include <QEvent>
#include <QHideEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QRegion>
#include <QScreen>
#include <QShowEvent>
#include <QSurfaceFormat>
#include <algorithm>
#include <array>
#include <cmath>

SnowballCatcherWindow::SnowballCatcherWindow(QScreen *screen,
                                             PointCallback onLeftPress,
                                             PointCallback onLeftMove,
                                             PointCallback onLeftRelease,
                                             VoidCallback onRightClick,
                                             VoidCallback onCancel)
    : m_targetScreen(screen)
    , m_onLeftPress(std::move(onLeftPress))
    , m_onLeftMove(std::move(onLeftMove))
    , m_onLeftRelease(std::move(onLeftRelease))
    , m_onRightClick(std::move(onRightClick))
    , m_onCancel(std::move(onCancel))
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

void SnowballCatcherWindow::setSnowballScale(float snowballScale)
{
    m_snowballScale = std::clamp(snowballScale, config_limits::kSnowballScaleMin,
                                 config_limits::kSnowballScaleMax);
    if (m_active && m_leftPressed) {
        update();
    }
}

void SnowballCatcherWindow::setWindSpeed(float windX)
{
    if (std::isfinite(windX)) {
        m_windSpeed = windX;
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
    if (!active) {
        cancelPress();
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

void SnowballCatcherWindow::cancelPress()
{
    if (!m_leftPressed) {
        return;
    }
    m_leftPressed = false;
    m_currentPos = m_pressPos;
    if (m_onCancel) {
        m_onCancel();
    }
    if (isVisible()) {
        update();
    }
}

bool SnowballCatcherWindow::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::FocusOut:
    case QEvent::WindowDeactivate:
    case QEvent::Hide:
    case QEvent::TouchCancel:
        // Qt has no QEvent::Cancel; these are the cancel-like lifecycle events that mean the
        // in-progress drag can no longer complete reliably.
        cancelPress();
        break;
    default:
        break;
    }
    return QRasterWindow::event(event);
}

void SnowballCatcherWindow::showEvent(QShowEvent *event)
{
    QRasterWindow::showEvent(event);
    configureShell();
    setMask(QRegion());
    syncGeometry();
}

void SnowballCatcherWindow::hideEvent(QHideEvent *event)
{
    cancelPress();
    QRasterWindow::hideEvent(event);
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
            const float radius =
                SnowballPhysics::kBaseRadiusPx *
                std::clamp(m_snowballScale, config_limits::kSnowballScaleMin,
                           config_limits::kSnowballScaleMax);
            constexpr int kPreviewSamples = 8;
            constexpr float kPreviewIntervalSec = 0.042f;
            std::array<SnowballPhysics::SnowballPreviewPoint, kPreviewSamples> points{};
            const int sampleCount = SnowballPhysics::simulatePreviewArc(
                static_cast<float>(m_pressPos.x()),
                static_cast<float>(m_pressPos.y()),
                velocity.x,
                velocity.y,
                radius,
                m_windSpeed,
                kPreviewSamples,
                kPreviewIntervalSec,
                points.data());
            p.setPen(Qt::NoPen);
            for (int i = 0; i < sampleCount; ++i) {
                const int step = i + 1;
                const int alpha = std::max(30, 210 - step * 22);
                const qreal rad = std::max(
                    2.0, static_cast<qreal>(points[static_cast<size_t>(i)].radius) * 0.42 -
                             static_cast<qreal>(step) * 0.35);
                p.setBrush(QColor(225, 242, 255, alpha));
                p.drawEllipse(QPointF(points[static_cast<size_t>(i)].x,
                                      points[static_cast<size_t>(i)].y),
                              rad, rad);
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
        cancelPress();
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
    if (!(event->buttons() & Qt::LeftButton)) {
        // Button state was released without a matching release event (e.g. focus/grabbed
        // outside the surface): abort the drag rather than launching a stale preview.
        cancelPress();
        event->accept();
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
        cancelPress();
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
    if (event->button() != Qt::LeftButton && m_leftPressed) {
        cancelPress();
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
