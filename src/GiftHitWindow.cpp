#include "GiftHitWindow.h"

#include <LayerShellQt/Window>
#include <QMouseEvent>
#include <QPainter>
#include <QRegion>
#include <QScreen>
#include <QSurfaceFormat>
#include <algorithm>
#include <cmath>

GiftHitWindow::GiftHitWindow(QScreen *screen, std::function<void(const QPointF &)> onClick)
    : m_targetScreen(screen)
    , m_onClick(std::move(onClick))
{
    QSurfaceFormat fmt;
    fmt.setRedBufferSize(8);
    fmt.setGreenBufferSize(8);
    fmt.setBlueBufferSize(8);
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);
    setFlags(Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    setCursor(Qt::PointingHandCursor);
    if (m_targetScreen) {
        setScreen(m_targetScreen);
    }
    configureShell();
    if (auto *layerWin = LayerShellQt::Window::get(this)) {
        layerWin->setDesiredSize(kFixedSize);
    }
    resize(kFixedSize);
    create();
}

void GiftHitWindow::setLayerBottom(bool bottom)
{
    if (m_layerBottom == bottom) {
        return;
    }
    m_layerBottom = bottom;
    if (!handle()) {
        // Not created yet: configureShell() will apply m_layerBottom on creation.
        configureShell();
        return;
    }
    // Layer-shell only honours set_layer before the initial surface commit, so recreate the
    // native surface when the layer changes at runtime.
    const bool wasVisible = isVisible();
    if (wasVisible) {
        hide();
    }
    destroy();
    configureShell();
    create();
    if (auto *layerWin = LayerShellQt::Window::get(this)) {
        layerWin->setDesiredSize(kFixedSize);
    }
    setMask(QRegion());
    m_lastRect = QRect();
    if (wasVisible) {
        show();
        update();
    }
}

void GiftHitWindow::updateArea(const QRect &localRect)
{
    const QPoint center = localRect.center();
    QRect targetRect(center.x() - kFixedSize.width() / 2,
                     center.y() - kFixedSize.height() / 2,
                     kFixedSize.width(), kFixedSize.height());
    if (m_targetScreen) {
        const QSize screenSize = m_targetScreen->geometry().size();
        const int maxX = std::max(0, screenSize.width() - kFixedSize.width());
        const int maxY = std::max(0, screenSize.height() - kFixedSize.height());
        targetRect.moveLeft(std::clamp(targetRect.left(), 0, maxX));
        targetRect.moveTop(std::clamp(targetRect.top(), 0, maxY));
    }
    const bool wasHidden = !isVisible();
    const bool moved = wasHidden ||
                       std::abs(targetRect.x() - m_lastRect.x()) > 24 ||
                       std::abs(targetRect.y() - m_lastRect.y()) > 24;
    const QRect nextLastRect = moved ? targetRect : m_lastRect;

    // Restrict the input mask tightly around the gift, quantized to a 4px grid
    // so falling gifts do not trigger a Wayland mask commit on every 1px step.
    QRect inputRect(localRect.topLeft() - nextLastRect.topLeft(), localRect.size());
    inputRect = inputRect.intersected(QRect(QPoint(0, 0), kFixedSize));
    if (inputRect.isEmpty()) {
        // Wayland interprets an empty mask as full-surface input; hide instead.
        if (!wasHidden) {
            hide();
        }
        return;
    }
    const int qx1 = inputRect.x() & ~3;
    const int qy1 = inputRect.y() & ~3;
    const int qx2 = std::min(kFixedSize.width(), (inputRect.x() + inputRect.width() + 3) & ~3);
    const int qy2 = std::min(kFixedSize.height(), (inputRect.y() + inputRect.height() + 3) & ~3);
    const QRegion mask(QRect(qx1, qy1, qx2 - qx1, qy2 - qy1));

    bool needCommit = false;
    if (moved) {
        m_lastRect = targetRect;
        if (auto *layerWin = LayerShellQt::Window::get(this)) {
            layerWin->setMargins(QMargins(targetRect.x(), targetRect.y(), 0, 0));
        }
        needCommit = !wasHidden;
    }
    if (mask != this->mask()) {
        setMask(mask);
        needCommit = needCommit || !wasHidden;
    }
    if (wasHidden) {
        show();
    } else if (needCommit) {
        update();
    }
}

void GiftHitWindow::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(QRect(QPoint(0, 0), size()), QColor(0, 0, 0, 1));
}

void GiftHitWindow::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_onClick) {
        const QPointF localPos(static_cast<qreal>(m_lastRect.x()) + event->position().x(),
                               static_cast<qreal>(m_lastRect.y()) + event->position().y());
        m_onClick(localPos);
        event->accept();
        return;
    }
    QRasterWindow::mousePressEvent(event);
}

void GiftHitWindow::configureShell()
{
    auto *layerWin = LayerShellQt::Window::get(this);
    if (!layerWin) {
        return;
    }
    layerWin->setLayer(m_layerBottom ? LayerShellQt::Window::LayerBottom
                                     : LayerShellQt::Window::LayerOverlay);
    layerWin->setAnchors(LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop) |
                         LayerShellQt::Window::AnchorLeft);
    layerWin->setExclusiveZone(-1);
    layerWin->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
    layerWin->setScope(QStringLiteral("linux-snow-gift"));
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
