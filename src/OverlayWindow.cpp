#include "OverlayWindow.h"
#include "AudioReactiveMonitor.h"
#include "GiftHitWindow.h"
#include "SnowballCatcherWindow.h"

#include <LayerShellQt/Window>
#include <QDebug>
#include <QGuiApplication>
#include <QOpenGLContext>
#include <QRegion>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStringList>
#include <QSurfaceFormat>
#include <QVector2D>
#include <QVector4D>
#include <QWindow>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numbers>

namespace {

constexpr std::array<float, 12> kUnitQuadVertices = {
    -0.5f, -0.5f,
     0.5f, -0.5f,
    -0.5f,  0.5f,
     0.5f, -0.5f,
     0.5f,  0.5f,
    -0.5f,  0.5f,
};

qint64 steadyNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::unique_ptr<CachedShaderProgram> compileProgram(const char *vertRes, const char *fragRes)
{
    auto prog = std::make_unique<CachedShaderProgram>();
    if (!prog->addShaderFromSourceFile(QOpenGLShader::Vertex, QString::fromLatin1(vertRes))) {
        qWarning() << "[linux-snow] Vertex shader error:" << vertRes << prog->log();
        return nullptr;
    }
    if (!prog->addShaderFromSourceFile(QOpenGLShader::Fragment, QString::fromLatin1(fragRes))) {
        qWarning() << "[linux-snow] Fragment shader error:" << fragRes << prog->log();
        return nullptr;
    }
    if (!prog->link()) {
        qWarning() << "[linux-snow] Shader link error:" << prog->log();
        return nullptr;
    }
    return prog;
}

} // namespace

OverlayWindow::OverlayWindow(QScreen *targetScreen,
                             TextureManager *textureManager,
                             bool allowComputeShader)
    : QOpenGLWindow(QOpenGLWindow::NoPartialUpdate, nullptr)
    , m_targetScreen(targetScreen)
    , m_textureManager(textureManager)
    , m_allowComputeShader(allowComputeShader)
{
    updateAccentFlag();

    QSurfaceFormat fmt;
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    fmt.setRedBufferSize(8);
    fmt.setGreenBufferSize(8);
    fmt.setBlueBufferSize(8);
    fmt.setAlphaBufferSize(8);
    fmt.setDepthBufferSize(0);
    fmt.setStencilBufferSize(0);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    fmt.setSwapInterval(0);
    setSurfaceType(QSurface::OpenGLSurface);
    setFormat(fmt);

    setFlags(Qt::FramelessWindowHint | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus);

    if (m_targetScreen) {
        setScreen(m_targetScreen);
        const QRect geo = m_targetScreen->geometry();
        setGeometry(geo);
        m_simulation.resize(QRectF(geo));
        m_screenGeoConn = connect(m_targetScreen, &QScreen::geometryChanged,
                                  this, &OverlayWindow::onScreenGeometryChanged);
    }
    bindScreenSignals(activeScreen());
    connect(this, &QWindow::screenChanged, this, [this](QScreen *newScreen) {
        // Keep refresh-rate tracking bound to the mapped output without hijacking target geometry.
        if (!m_targetScreen && newScreen) {
            disconnect(m_screenGeoConn);
            m_screenGeoConn = connect(newScreen, &QScreen::geometryChanged,
                                      this, &OverlayWindow::onScreenGeometryChanged);
        }
        bindScreenSignals(activeScreen());
    });

    // Configure LayerShellQt BEFORE create() so KWin creates a LayerOverlay directly without xdg_shell animation
    configureLayerShell();
    create();
    setMask(QRegion());

    m_throttleTimer.setSingleShot(true);
    m_throttleTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_throttleTimer, &QTimer::timeout, this, [this]() {
        m_perfLastWasWatchdog = false;
        if (!m_paused && !m_suppressed && isVisible()) {
            if (!m_config.vsyncEnabled) {
                renderFrameNoVsync();
            } else {
                update();
            }
        }
    });

    // Fallback watchdog ensures animation keeps ticking even if Wayland skips a frame callback
    m_frameWatchdog.setSingleShot(true);
    connect(&m_frameWatchdog, &QTimer::timeout, this, [this]() {
        m_perfLastWasWatchdog = true;
        if (!m_paused && !m_suppressed && isVisible()) {
            if (!m_config.vsyncEnabled) {
                renderFrameNoVsync();
            } else {
                update();
            }
        }
    });

    m_frameTimer.start();
    // DirectConnection arms requestUpdate() immediately after swapBuffers while Wayland wl_surface.frame is still pending
    connect(this, &QOpenGLWindow::frameSwapped,
            this, &OverlayWindow::onFrameSwapped,
            Qt::DirectConnection);
}

OverlayWindow::~OverlayWindow()
{
    m_throttleTimer.stop();
    m_frameWatchdog.stop();
    disconnect(m_screenGeoConn);
    disconnect(m_screenHzConn);
    m_giftHitWindow.reset();
    if (m_snowballCatcher) {
        m_snowballCatcher->setActive(false);
        m_snowballCatcher.reset();
    }
    destroyGLResources();
}

QScreen *OverlayWindow::activeScreen() const
{
    if (m_targetScreen) {
        return m_targetScreen.data();
    }
    return screen();
}

MonitorOverride OverlayWindow::effectiveMonitorOverride() const
{
    QScreen *scr = activeScreen();
    if (!scr) {
        return {};
    }
    const auto it = m_config.monitorOverrides.constFind(scr->name());
    return (it != m_config.monitorOverrides.constEnd()) ? it.value() : MonitorOverride{};
}

bool OverlayWindow::effectiveBehindWindows() const
{
    const MonitorOverride ov = effectiveMonitorOverride();
    if (ov.behindWindowsMode == 1) {
        return false;
    }
    if (ov.behindWindowsMode == 2) {
        return true;
    }
    return m_config.behindWindows;
}

bool OverlayWindow::effectiveDrawDecorHere() const
{
    const MonitorOverride ov = effectiveMonitorOverride();
    if (ov.decorationsMode == 1) {
        return true;
    }
    if (ov.decorationsMode == 2) {
        return false;
    }
    return !m_config.decorPrimaryOnly ||
           !m_targetScreen ||
           !QGuiApplication::primaryScreen() ||
           m_targetScreen == QGuiApplication::primaryScreen();
}

void OverlayWindow::bindScreenSignals(QScreen *scr)
{
    if (m_observedHzScreen == scr && m_screenHzConn) {
        if (scr) {
            m_cachedRefreshHz = std::clamp(scr->refreshRate(), 30.0, 360.0);
        }
        return;
    }
    disconnect(m_screenHzConn);
    m_observedHzScreen = scr;
    if (!scr) {
        return;
    }
    m_cachedRefreshHz = std::clamp(scr->refreshRate(), 30.0, 360.0);
    m_lastRefreshQueryNs = m_frameTimer.isValid() ? m_frameTimer.nsecsElapsed() : 0;
    m_screenHzConn = connect(scr, &QScreen::refreshRateChanged, this, [this](qreal hz) {
        m_cachedRefreshHz = std::clamp(hz, 30.0, 360.0);
        m_lastRefreshQueryNs = m_frameTimer.isValid() ? m_frameTimer.nsecsElapsed() : 0;
        m_noVsyncNextDeadlineNs = 0;
    });
}

void OverlayWindow::updateAccentFlag()
{
    // Custom accent is in use whenever Plasma accent sync is on or the configured custom
    // color is valid. Comparing against the fallback hex (#3daee9) treated an explicitly
    // chosen #3daee9 as "no accent" even though currentAccentColor() returns it.
    const QColor custom(m_config.customAccentColor);
    m_useCustomAccent = m_config.accentColorSync || custom.isValid();
}

void OverlayWindow::setDBusBridge(DBusBridge *bridge)
{
    m_bridge = bridge;
}

void OverlayWindow::setAudioReactiveMonitor(const AudioReactiveMonitor *monitor)
{
    m_audioMonitor = monitor;
}

void OverlayWindow::setKWinButtonLayout(const KWinButtonLayout &layout)
{
    m_kwinButtonLayout = layout;
    if (!m_suppressed && isVisible()) {
        update();
    }
}

// Must only be called before the platform window/surface exists (constructor or after
// QWindow::destroy() in recreateLayerSurfaceForLayerChange): layer-shell only accepts
// set_layer before the initial surface commit.
void OverlayWindow::configureLayerShell()
{
    LayerShellQt::Window *layerWin = LayerShellQt::Window::get(this);
    if (!layerWin) {
        qWarning() << "[linux-snow] LayerShellQt::Window::get() returned null!";
        return;
    }

    layerWin->setLayer(effectiveBehindWindows()
                           ? LayerShellQt::Window::LayerBottom
                           : LayerShellQt::Window::LayerOverlay);
    layerWin->setAnchors(
        LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop) |
        LayerShellQt::Window::AnchorBottom |
        LayerShellQt::Window::AnchorLeft |
        LayerShellQt::Window::AnchorRight);
    layerWin->setExclusiveZone(-1);
    layerWin->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
    layerWin->setScope(QStringLiteral("linux-snow"));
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

void OverlayWindow::recreateLayerSurfaceForLayerChange()
{
    if (!handle()) {
        // Not created yet: just store the new layer/shell properties; they are applied when
        // the platform window is created.
        configureLayerShell();
        return;
    }

    const bool wasVisible = isVisible();
    // Reconcile GPU compute simulation state back to the CPU before the native surface is
    // recreated. The compute backend is rebuilt lazily by paintGL (m_computeDirty) against
    // the replacement surface.
    if (m_useComputePath && m_computeBackend) {
        if (context() && context()->isValid()) {
            if (QOpenGLContext::currentContext() != context()) {
                makeCurrent();
            }
            if (QOpenGLContext::currentContext() == context()) {
                abandonComputeBackend(true);
                m_computeDirty = true;
            }
        } else {
            m_computeBackend.reset();
            m_useComputePath = false;
            m_simulation.setComputeMode(false);
            m_computeDirty = true;
        }
    }
    if (wasVisible) {
        hide();
    }
    // Destroying the platform window emits SurfaceAboutToBeDestroyed so LayerShellQt drops
    // the old zwlr_layer_surface; properties are set before create() so the replacement
    // layer surface is born on the new layer.
    destroy();
    configureLayerShell();
    create();
    setMask(QRegion());
    if (wasVisible) {
        show();
        if (!m_paused && !m_suppressed) {
            requestUpdate();
        }
    }
}

void OverlayWindow::onScreenGeometryChanged(const QRect &geometry)
{
    setGeometry(geometry);
    m_simulation.resize(QRectF(geometry));
    if (m_snowballCatcher) {
        m_snowballCatcher->syncGeometry();
    }
    if (!m_suppressed && isVisible()) {
        update();
    }
}

void OverlayWindow::applyConfig(const SnowConfig &config)
{
    m_lastEffectiveConfig = config;
    m_hasLastEffectiveConfig = true;
    const bool accentChanged = (m_config.accentColorSync != config.accentColorSync ||
                                m_config.customAccentColor != config.customAccentColor);
    const bool prevBehind = effectiveBehindWindows();
    const bool prevDecorHere = effectiveDrawDecorHere();
    const bool computeChanged = (m_config.computeShaderEnabled != config.computeShaderEnabled);
    const bool vsyncChanged = (m_config.vsyncEnabled != config.vsyncEnabled);
    const bool maxFpsChanged = (m_config.maxFps != config.maxFps);
    const bool perfChanged = (m_config.perfDebugEnabled != config.perfDebugEnabled);
    const bool prevAdaptiveEnabled = m_config.adaptiveQualityEnabled;
    m_config = config;
    updateFpsCapRamp(0.0f);
    const bool layerChanged = (prevBehind != effectiveBehindWindows());
    const bool decorChanged = (prevDecorHere != effectiveDrawDecorHere());
    updateAccentFlag();
    {
        WeatherCycleConfig cycleCfg;
        cycleCfg.enabled = m_config.weatherCycleEnabled;
        cycleCfg.periodMinutes = static_cast<float>(m_config.weatherCyclePeriodMin);
        cycleCfg.intensityScale = m_config.weatherIntensityScale;
        cycleCfg.allowBlizzard = m_config.weatherAllowBlizzard;
        m_weatherCycle.setConfig(cycleCfg);

        AdaptiveQualityConfig aqCfg;
        aqCfg.minScale = m_config.adaptiveQualityMinScale;
        aqCfg.sensitivity = m_config.adaptiveQualitySensitivity;
        m_adaptiveQuality.setConfig(aqCfg);
        if (prevAdaptiveEnabled != m_config.adaptiveQualityEnabled) {
            m_adaptiveQuality.reset();
        }
    }
    m_simulation.applyConfig(config);
    if (vsyncChanged || maxFpsChanged) {
        m_noVsyncNextDeadlineNs = 0;
        if (vsyncChanged) {
            m_rapidSwapStreak = 0;
        }
    }
    if (perfChanged) {
        resetPerfStats();
        QScreen *scr = activeScreen();
        const QString scrName = scr ? scr->name() : QStringLiteral("screen");
        if (!m_config.perfDebugEnabled) {
            m_lastPerfSummary.clear();
            Q_EMIT perfHealthChanged(scrName, false, QString(), 0);
        }
        qInfo() << "[linux-snow][perf]" << scrName
                << (m_config.perfDebugEnabled ? "diagnostics enabled" : "diagnostics disabled");
    }
    if (layerChanged) {
        const bool behind = effectiveBehindWindows();
        if (m_giftHitWindow) {
            m_giftHitWindow->setLayerBottom(behind);
        }
        recreateLayerSurfaceForLayerChange();
    }
    if (computeChanged) {
        m_computeDirty = true;
    }
    if (!m_config.giftClickEnabled && m_giftHitWindow && m_giftHitWindow->isVisible()) {
        m_giftHitWindow->hide();
    }
    if (!m_config.snowballEnabled) {
        m_snowballArmed = false;
    }
    updateSnowballCatcher();
    if (accentChanged && m_glInitialized) {
        invalidateStaticBake();
    }
    if ((computeChanged || layerChanged || decorChanged || accentChanged) && !m_suppressed && isVisible()) {
        update();
    }
    const bool repaceNoVsync = maxFpsChanged && !m_config.vsyncEnabled;
    if ((effectiveFpsCap() == 0 || vsyncChanged || repaceNoVsync) && m_throttleTimer.isActive()) {
        m_throttleTimer.stop();
        if (!m_paused && !m_suppressed && isVisible()) {
            if (!m_config.vsyncEnabled) {
                scheduleNextFrame();
            } else {
                update();
            }
        }
    } else if ((vsyncChanged || repaceNoVsync) && !m_paused && !m_suppressed && isVisible()) {
        scheduleNextFrame();
    }
    if (m_paused && !m_suppressed && isVisible()) {
        update();
    }
}

bool OverlayWindow::applyEffectiveConfig(const SnowConfig &config)
{
    if (m_hasLastEffectiveConfig && m_lastEffectiveConfig == config) {
        return false;
    }
    applyConfig(config);
    return true;
}

void OverlayWindow::setPowerProfile(float densityScale, int fpsCap)
{
    const int nextCap = std::max(0, fpsCap);
    const bool capChanged = (m_targetFpsCap != nextCap);
    m_simulation.setDensityScale(densityScale);
    m_targetFpsCap = nextCap;
    updateFpsCapRamp(0.0f);
    m_noVsyncNextDeadlineNs = 0;
    if ((effectiveFpsCap() == 0 || capChanged) && m_throttleTimer.isActive()) {
        m_throttleTimer.stop();
        if (!m_paused && !m_suppressed && isVisible()) {
            if (!m_config.vsyncEnabled) {
                scheduleNextFrame();
            } else {
                update();
            }
        }
    }
}

void OverlayWindow::setIdleThrottleActive(bool active)
{
    m_idleThrottleActive = active;
}

void OverlayWindow::setRealWeatherModifiers(const WeatherModifiers &modifiers)
{
    m_realWeatherModifiers = clampWeatherModifiers(modifiers);
    if (m_paused && !m_suppressed && isVisible()) {
        update();
    }
}

int OverlayWindow::desiredFpsCap() const
{
    const int userCap = std::max(0, m_config.maxFps);
    const int powerCap = std::max(0, m_targetFpsCap);
    if (userCap > 0 && powerCap > 0) {
        return std::min(userCap, powerCap);
    }
    return std::max(userCap, powerCap);
}

void OverlayWindow::updateFpsCapRamp(float dt)
{
    (void)m_fpsCapRamp.update(static_cast<double>(dt),
                              desiredFpsCap(),
                              m_cachedRefreshHz);
}

int OverlayWindow::effectiveFpsCap() const
{
    return m_fpsCapRamp.effectiveCapFps();
}

float OverlayWindow::activeBrightness() const
{
    const float base = std::clamp(m_config.overlayBrightness, 0.30f, 1.0f);
    const float nightMul = m_config.nightLightSync ? m_nightBrightness : 1.0f;
    return std::clamp(base * nightMul * m_focusDimMultiplier, 0.05f, 1.0f);
}

void OverlayWindow::setFocusDimmed(bool dimmed, float targetFactor)
{
    m_focusDimmed = dimmed;
    m_focusDimTarget = dimmed ? std::clamp(targetFactor, 0.15f, 1.0f) : 1.0f;
    if (m_paused && !m_suppressed && isVisible()) {
        m_focusDimMultiplier = m_focusDimTarget;
        update();
    }
}

QString OverlayWindow::telemetrySnapshot() const
{
    if (m_config.perfDebugEnabled && !m_lastPerfSummary.isEmpty()) {
        return m_lastPerfSummary;
    }
    QScreen *scrObj = activeScreen();
    const QString scr = scrObj ? scrObj->name() : QStringLiteral("screen");
    const int activeCap = effectiveFpsCap();
    QString capDesc = QStringLiteral("none");
    if (activeCap > 0) {
        if (m_targetFpsCap > 0 && (m_config.maxFps <= 0 || m_targetFpsCap <= m_config.maxFps)) {
            capDesc = QStringLiteral("%1/pwr").arg(m_targetFpsCap);
        } else {
            capDesc = QStringLiteral("%1/cfg").arg(m_config.maxFps);
        }
    }
    const double fpsEst = (m_recentAvgIntervalMs > 0.1) ? (1000.0 / m_recentAvgIntervalMs) : 0.0;
    return QStringLiteral("%1: %2 fps (hz %3, cap %4, vsync %5, %6) | swap %7ms | flakes %8 | surfs %9 | comp %10%11")
        .arg(scr,
             fpsEst > 0.0 ? QString::number(fpsEst, 'f', 1) : QStringLiteral("idle"),
             QString::number(m_cachedRefreshHz, 'f', 0),
             capDesc,
             m_config.vsyncEnabled ? QStringLiteral("on") : QStringLiteral("off"),
             QString::fromLatin1(m_perfPaceMode),
             QString::number(m_recentLastSwapMs, 'f', 2),
             QString::number(m_simulation.effectiveFlakeCount()),
             QString::number(m_simulation.surfaces().size()),
             QString::number(m_useComputePath ? 1 : 0),
             m_paused ? QStringLiteral(" [paused]") : (m_suppressed ? QStringLiteral(" [suppressed]") : QString()));
}

void OverlayWindow::setNightBrightness(float brightness)
{
    const float clamped = std::clamp(brightness, 0.35f, 1.0f);
    if (std::abs(m_nightBrightness - clamped) < 0.005f) {
        return;
    }
    m_nightBrightness = clamped;
    if (m_paused && !m_suppressed && isVisible()) {
        update();
    }
}

void OverlayWindow::setAccentColor(const QColor &color)
{
    if (!color.isValid()) {
        return;
    }
    const QVector3D nextRgb(static_cast<float>(color.redF()),
                            static_cast<float>(color.greenF()),
                            static_cast<float>(color.blueF()));
    if ((nextRgb - m_accentRgb).lengthSquared() > 1e-4f && m_glInitialized) {
        invalidateStaticBake();
    }
    m_accentRgb = nextRgb;
    if (m_paused && !m_suppressed && isVisible()) {
        update();
    }
}

void OverlayWindow::triggerGust()
{
    m_simulation.triggerGust();
}

void OverlayWindow::setPaused(bool paused)
{
    if (m_paused == paused) {
        return;
    }
    m_paused = paused;
    m_hasLastFrame = false;
    m_hasLastSwap = false;
    m_lastPaintEndNs = 0;
    m_lastSwapStalled = false;
    m_smoothedDt = 0.0f;
    m_idleSimDtAccumSec = 0.0f;
    m_rapidSwapStreak = 0;
    m_noVsyncNextDeadlineNs = 0;
    m_perf.lastSwapEndNs = 0;
    m_perf.hasLastSwapSample = false;
    m_perfLastWasWatchdog = false;
    if (m_paused) {
        m_lastCpuWorkMs = 0.0f;
        m_lastGpuWorkMs = 0.0f;
        if (m_sleighFlight.active) {
            m_sleighPauseStartNs = steadyNowNs();
        }
        m_throttleTimer.stop();
        m_frameWatchdog.stop();
        if (m_giftHitWindow && m_giftHitWindow->isVisible()) {
            m_giftHitWindow->hide();
        }
        updateSnowballCatcher();
    } else {
        updateSnowballCatcher();
        if (m_sleighPauseStartNs != 0) {
            const qint64 nowEpochNs = steadyNowNs();
            if (nowEpochNs > m_sleighPauseStartNs) {
                m_sleighPausedAccumSec += static_cast<float>(nowEpochNs - m_sleighPauseStartNs) * 1e-9f;
            }
            m_sleighPauseStartNs = 0;
        }
        if (!m_suppressed && isVisible()) {
            requestUpdate();
        }
    }
}

void OverlayWindow::setSuppressed(bool suppressed)
{
    if (m_suppressed == suppressed) {
        return;
    }
    m_suppressed = suppressed;
    m_hasLastFrame = false;
    m_hasLastSwap = false;
    m_lastPaintEndNs = 0;
    m_lastSwapStalled = false;
    m_smoothedDt = 0.0f;
    m_rapidSwapStreak = 0;
    m_noVsyncNextDeadlineNs = 0;
    m_perf.lastSwapEndNs = 0;
    m_perf.hasLastSwapSample = false;
    m_perfLastWasWatchdog = false;
    if (m_suppressed) {
        m_lastCpuWorkMs = 0.0f;
        m_lastGpuWorkMs = 0.0f;
        m_throttleTimer.stop();
        m_frameWatchdog.stop();
        if (m_giftHitWindow && m_giftHitWindow->isVisible()) {
            m_giftHitWindow->hide();
        }
        updateSnowballCatcher();
        if (isVisible()) {
            update(); // Immediately render cleared transparent frame without hide/show animation
        }
    } else if (isVisible() && !m_paused) {
        updateSnowballCatcher();
        requestUpdate();
    } else {
        updateSnowballCatcher();
    }
}

void OverlayWindow::setCursorGlobal(const QPointF &globalPos)
{
    m_simulation.setCursorGlobal(globalPos);
}

void OverlayWindow::setWindowsGlobal(const QVector<WindowSurfaceInfo> &windows)
{
    m_simulation.setWindowsGlobal(windows);
    if (m_paused && !m_suppressed && isVisible() && !m_inPaintGL) {
        update();
    }
}

void OverlayWindow::setDocksGlobal(const QVector<QRectF> &docks)
{
    m_simulation.setDocksGlobal(docks);
    if (m_paused && !m_suppressed && isVisible() && !m_inPaintGL) {
        update();
    }
}

void OverlayWindow::setSleighFlight(const SleighFlightSpec &flight)
{
    m_sleighFlight = flight;
    m_sleighPausedAccumSec = 0.0f;
    m_sleighPauseStartNs = (m_paused && m_sleighFlight.active) ? steadyNowNs() : 0;
    if (!m_sleighFlight.active) {
        m_sleigh.active = false;
    }
}

void OverlayWindow::clearAccumulation()
{
    m_simulation.clearAccumulation();
    if (m_paused && !m_suppressed && isVisible()) {
        update();
    }
}

void OverlayWindow::syncAccumulationForSave()
{
    if (!m_useComputePath || !m_computeBackend || !m_glInitialized || !m_glFunctionsReady) {
        return;
    }
    if (!context() || !context()->isValid()) {
        return;
    }
    const bool wasCurrent = (QOpenGLContext::currentContext() == context());
    if (!wasCurrent) {
        makeCurrent();
    }
    if (QOpenGLContext::currentContext() == context()) {
        m_computeBackend->readbackHeights(m_simulation);
        if (!wasCurrent) {
            doneCurrent();
        }
    }
}

void OverlayWindow::reloadTextures()
{
    m_texturesDirty = true;
    if (m_paused && !m_suppressed && isVisible()) {
        update();
    }
}

void OverlayWindow::setSnowballArmed(bool armed)
{
    if (!m_config.snowballEnabled) {
        armed = false;
    }
    m_snowballArmed = armed;
    updateSnowballCatcher();
}

void OverlayWindow::setSnowballPointerPresent(bool present)
{
    if (m_snowballPointerPresent == present) {
        return;
    }
    m_snowballPointerPresent = present;
    updateSnowballCatcher();
}

void OverlayWindow::throwSnowball(const SnowballLaunch &launch)
{
    if (!m_config.snowballEnabled || m_paused || m_suppressed) {
        return;
    }
    if (m_simulation.throwSnowball(launch)) {
        if (!m_paused && !m_suppressed && isVisible()) {
            requestUpdate();
        }
    }
}

bool OverlayWindow::event(QEvent *e)
{
    if (m_glContextFailed &&
        (e->type() == QEvent::Expose || e->type() == QEvent::UpdateRequest || e->type() == QEvent::Paint)) {
        e->accept();
        return true;
    }
    return QOpenGLWindow::event(e);
}

void OverlayWindow::showEvent(QShowEvent *event)
{
    QOpenGLWindow::showEvent(event);
    // Layer-shell properties are configured before create()/surface creation; configuring
    // them again from showEvent would send set_layer on an already-mapped surface, which the
    // protocol only permits before the initial commit.
    bindScreenSignals(activeScreen());
    setMask(QRegion());
    // GiftHitWindow is created lazily on first hover in updateGiftHitWindow().
    updateSnowballCatcher();
    if (!m_paused && !m_suppressed) {
        m_hasLastFrame = false;
        m_hasLastSwap = false;
        m_lastPaintEndNs = 0;
        m_lastSwapStalled = false;
        requestUpdate();
    }
}

void OverlayWindow::hideEvent(QHideEvent *event)
{
    QOpenGLWindow::hideEvent(event);
    updateSnowballCatcher();
}

void OverlayWindow::resizeEvent(QResizeEvent *event)
{
    QOpenGLWindow::resizeEvent(event);
    setMask(QRegion());
}

void OverlayWindow::onFrameSwapped()
{
    if (m_paused || !isVisible() || m_suppressed) {
        m_lastPaintEndNs = 0;
        return;
    }
    const qint64 nowNs = m_frameTimer.nsecsElapsed();
    if (m_lastPaintEndNs > 0) {
        const double swapMs = static_cast<double>(std::max<qint64>(0, nowNs - m_lastPaintEndNs)) * 1e-6;
        const int activeCap = effectiveFpsCap();
        const double targetHz = (activeCap > 0) ? static_cast<double>(activeCap) : m_cachedRefreshHz;
        const double expectedMs = 1000.0 / std::max(30.0, targetHz);
        const double stallThreshMs = std::max(16.0, expectedMs * 1.25);

        m_lastSwapStalled = (swapMs > stallThreshMs);
        m_recentLastSwapMs = swapMs;
        if (m_config.perfDebugEnabled) {
            m_perf.lastSwapMs = swapMs;
            m_perf.hasLastSwapSample = true;
            m_perf.sumSwapMs += swapMs;
            m_perf.maxSwapMs = std::max(m_perf.maxSwapMs, swapMs);
            m_perf.lastSwapEndNs = nowNs;
        }
        m_lastPaintEndNs = 0;
    }
    scheduleNextFrameInternal(nowNs, true);
}

void OverlayWindow::scheduleNextFrame()
{
    scheduleNextFrameInternal(m_frameTimer.nsecsElapsed(), false);
}

void OverlayWindow::scheduleNextFrameInternal(qint64 nowNs, bool fromSwap)
{
    if (m_paused || !isVisible() || m_suppressed || m_glContextFailed) {
        return;
    }
    m_perfLastWasWatchdog = false;
    double refreshHz = m_cachedRefreshHz;
    if (QScreen *scr = activeScreen()) {
        if (m_lastRefreshQueryNs == 0 || (nowNs - m_lastRefreshQueryNs) > 2'000'000'000LL) {
            m_cachedRefreshHz = std::clamp(scr->refreshRate(), 30.0, 360.0);
            m_lastRefreshQueryNs = nowNs;
        }
        refreshHz = m_cachedRefreshHz;
    }
    const int fpsCap = effectiveFpsCap();
    if (!m_config.vsyncEnabled) {
        if (fromSwap) {
            m_lastSwapNs = nowNs;
            m_hasLastSwap = true;
            m_rapidSwapStreak = 0;
        }
        const double paceHz = (fpsCap > 0) ? static_cast<double>(fpsCap) : std::clamp(refreshHz, 30.0, 360.0);
        m_perfPaceMode = (fpsCap > 0) ? "noVsyncCap" : "noVsyncHz";
        const qint64 targetPeriodNs = static_cast<qint64>(std::llround(1'000'000'000.0 / paceHz));
        if (m_noVsyncNextDeadlineNs <= 0) {
            m_noVsyncNextDeadlineNs = nowNs + targetPeriodNs;
        } else {
            m_noVsyncNextDeadlineNs += targetPeriodNs;
        }
        if (m_noVsyncNextDeadlineNs <= nowNs) {
            // Already behind after a compositor stall: catch up immediately instead of sleeping another period
            m_noVsyncNextDeadlineNs = nowNs;
            m_throttleTimer.start(0);
            m_frameWatchdog.start(std::max(40, static_cast<int>(targetPeriodNs / 1'000'000LL) + 80));
        } else {
            const qint64 remNs = m_noVsyncNextDeadlineNs - nowNs;
            const int waitMs = static_cast<int>((remNs + 500'000LL) / 1'000'000LL);
            m_throttleTimer.start(waitMs);
            m_frameWatchdog.start(std::max(40, waitMs + 80));
        }
        return;
    }

    const bool useCapTimer = (fpsCap > 0) && (static_cast<double>(fpsCap) < refreshHz - 1.5);
    if (useCapTimer) {
        m_perfPaceMode = "capTimer";
        if (fromSwap) {
            m_lastSwapNs = nowNs;
            m_hasLastSwap = true;
            m_rapidSwapStreak = 0;
        }
        const qint64 targetPeriodNs = 1'000'000'000LL / static_cast<qint64>(fpsCap);
        const qint64 elapsedSincePaintNs = m_hasLastFrame ? std::max<qint64>(0, nowNs - m_lastFrameNs) : 0;
        // Wake ~1.2ms ahead of deadline with PreciseTimer so VBlank cadence isn't skewed by waking too early
        const qint64 remNs = targetPeriodNs - elapsedSincePaintNs - 1'200'000LL;
        const int waitMs = (remNs <= 0) ? 0 : static_cast<int>((remNs + 500'000LL) / 1'000'000LL);
        const int watchdogMs = std::max(40, static_cast<int>(targetPeriodNs / 1'000'000LL) + 80);
        if (waitMs <= 1) {
            requestUpdate();
            m_frameWatchdog.start(watchdogMs);
        } else {
            m_throttleTimer.start(waitMs);
            m_frameWatchdog.start(waitMs + 80);
        }
        return;
    }

    if (fromSwap) {
        if (m_hasLastSwap && (nowNs - m_lastSwapNs) < 1'200'000LL) {
            ++m_rapidSwapStreak;
        } else {
            m_rapidSwapStreak = 0;
        }
        m_lastSwapNs = nowNs;
        m_hasLastSwap = true;
    }

    const int nativeWatchdogMs = std::clamp(static_cast<int>(std::ceil(10000.0 / refreshHz)), 150, 250);
    // Only engage timer fallback if swaps repeatedly return unpaced (<1.2ms x12, e.g., non-vsync platforms)
    if (m_rapidSwapStreak >= 12) {
        m_perfPaceMode = "rapidTimer";
        const int paceMs = std::max(4, qRound(1000.0 / refreshHz) - 1);
        m_throttleTimer.start(paceMs);
        m_frameWatchdog.start(paceMs + 80);
    } else {
        m_perfPaceMode = "vsync";
        requestUpdate();
        m_frameWatchdog.start(nativeWatchdogMs);
    }
}

void OverlayWindow::reportGlFailure(const QString &reason)
{
    m_glContextFailed = true;
    m_throttleTimer.stop();
    m_frameWatchdog.stop();
    qWarning().noquote() << "[linux-snow] OpenGL initialization failed:" << reason;
    if (!m_glFailureReported) {
        m_glFailureReported = true;
        Q_EMIT initializationFailed(reason);
    }
}

void OverlayWindow::initializeGL()
{
    if (!QOpenGLContext::currentContext() || !context() || !context()->isValid()) {
        reportGlFailure(QStringLiteral("OpenGL context unavailable or invalid"));
        return;
    }

    // Hook context destruction as soon as the context is current so any partially created
    // programs/buffers/textures are released on every failure path and on context teardown.
    disconnect(m_glContextDestroyConn);
    m_glContextDestroyConn =
        connect(context(), &QOpenGLContext::aboutToBeDestroyed,
                this, &OverlayWindow::destroyGLResources, Qt::DirectConnection);

    const QSurfaceFormat actualFormat = context()->format();
    if (actualFormat.majorVersion() > 0 &&
        (actualFormat.majorVersion() < 3 ||
         (actualFormat.majorVersion() == 3 && actualFormat.minorVersion() < 3))) {
        reportGlFailure(QStringLiteral("OpenGL 3.3 Core is required, but the context is %1.%2")
                            .arg(actualFormat.majorVersion())
                            .arg(actualFormat.minorVersion()));
        destroyGLResources();
        return;
    }

    if (!initializeOpenGLFunctions()) {
        reportGlFailure(QStringLiteral("Failed to resolve OpenGL 3.3 Core functions"));
        destroyGLResources();
        return;
    }
    m_glFunctionsReady = true;

    m_snowProgram = compileProgram(":/shaders/snow.vert", ":/shaders/snow.frag");
    m_accumProgram = compileProgram(":/shaders/accumulation.vert", ":/shaders/accumulation.frag");
    m_spriteProgram = compileProgram(":/shaders/sprite.vert", ":/shaders/sprite.frag");
    m_lightsProgram = compileProgram(":/shaders/sprite.vert", ":/shaders/lights.frag");
    m_treeProgram = compileProgram(":/shaders/sprite.vert", ":/shaders/tree.frag");
    m_frostProgram = compileProgram(":/shaders/sprite.vert", ":/shaders/frost.frag");
    m_iciclesProgram = compileProgram(":/shaders/sprite.vert", ":/shaders/icicles.frag");
    m_giftProgram = compileProgram(":/shaders/sprite.vert", ":/shaders/gift.frag");

    QStringList failedShaders;
    if (!m_snowProgram) {
        failedShaders << QStringLiteral("snow");
    }
    if (!m_accumProgram) {
        failedShaders << QStringLiteral("accumulation");
    }
    if (!m_spriteProgram) {
        failedShaders << QStringLiteral("sprite");
    }
    if (!m_lightsProgram) {
        failedShaders << QStringLiteral("lights");
    }
    if (!m_treeProgram) {
        failedShaders << QStringLiteral("tree");
    }
    if (!m_frostProgram) {
        failedShaders << QStringLiteral("frost");
    }
    if (!m_iciclesProgram) {
        failedShaders << QStringLiteral("icicles");
    }
    if (!m_giftProgram) {
        failedShaders << QStringLiteral("gift");
    }
    if (!failedShaders.isEmpty()) {
        reportGlFailure(QStringLiteral("Required shader compilation failed: %1")
                            .arg(failedShaders.join(QStringLiteral(", "))));
        destroyGLResources();
        return;
    }

    glGenBuffers(1, &m_quadVbo);
    glBindBuffer(GL_ARRAY_BUFFER, m_quadVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(kUnitQuadVertices.size() * sizeof(float)),
                 kUnitQuadVertices.data(),
                 GL_STATIC_DRAW);

    glGenVertexArrays(kVboRingSize, m_snowVaos.data());
    glGenBuffers(kVboRingSize, m_instanceVbos.data());
    for (int i = 0; i < kVboRingSize; ++i) {
        glBindVertexArray(m_snowVaos[static_cast<size_t>(i)]);

        glBindBuffer(GL_ARRAY_BUFFER, m_quadVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);

        glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbos[static_cast<size_t>(i)]);

        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(SnowInstanceData),
                              reinterpret_cast<void *>(0));
        glVertexAttribDivisor(1, 1);

        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(SnowInstanceData),
                              static_cast<const char *>(nullptr) + offsetof(SnowInstanceData, alpha));
        glVertexAttribDivisor(2, 1);
    }

    // Minimal instance stream for window slide-off snow clumps; reuses the snow shader pass.
    glGenVertexArrays(1, &m_clumpVao);
    glGenBuffers(1, &m_clumpVbo);
    glBindVertexArray(m_clumpVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_quadVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glBindBuffer(GL_ARRAY_BUFFER, m_clumpVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>((SnowSimulation::kMaxSnowClumps +
                                          SnowballPhysics::kMaxSnowballs) *
                                         sizeof(SnowInstanceData)),
                 nullptr,
                 GL_STREAM_DRAW);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(SnowInstanceData),
                          reinterpret_cast<void *>(0));
    glVertexAttribDivisor(1, 1);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(SnowInstanceData),
                          static_cast<const char *>(nullptr) + offsetof(SnowInstanceData, alpha));
    glVertexAttribDivisor(2, 1);

    glGenVertexArrays(1, &m_simpleVao);
    glBindVertexArray(m_simpleVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_quadVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);

    glGenVertexArrays(1, &m_accumVao);
    glGenBuffers(1, &m_accumInstanceVbo);
    glBindVertexArray(m_accumVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_quadVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glBindBuffer(GL_ARRAY_BUFFER, m_accumInstanceVbo);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(AccumInstanceData),
                          reinterpret_cast<void *>(0));
    glVertexAttribDivisor(1, 1);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(AccumInstanceData),
                          static_cast<const char *>(nullptr) + offsetof(AccumInstanceData, rowV));
    glVertexAttribDivisor(2, 1);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(AccumInstanceData),
                          static_cast<const char *>(nullptr) + offsetof(AccumInstanceData, worldXOffset));
    glVertexAttribDivisor(3, 1);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    syncComputeMode(true);

    glGenTextures(1, &m_heightTex);
    glBindTexture(GL_TEXTURE_2D, m_heightTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    m_heightTexWidth = 0;

    m_texturesDirty = true;
    uploadTextures();
    bakeStaticOverlayTextures();
    m_glInitialized = true;
}

void OverlayWindow::invalidateStaticBake()
{
    m_treeBaked = false;
    m_lightsWireBaked = false;
    m_staticBakeAttempted = false;
}

void OverlayWindow::bakeStaticOverlayTextures()
{
    if (!m_treeProgram || !m_lightsProgram || m_simpleVao == 0) {
        return;
    }
    m_staticBakeAttempted = true;
    m_treeBaked = false;
    m_lightsWireBaked = false;

    GLint prevFbo = 0;
    GLint prevViewport[4] = {0, 0, 1, 1};
    const GLboolean wasBlendEnabled = glIsEnabled(GL_BLEND);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevViewport);

    if (m_treeBakeTex) { glDeleteTextures(1, &m_treeBakeTex); m_treeBakeTex = 0; }
    if (m_lightsWireTex) { glDeleteTextures(1, &m_lightsWireTex); m_lightsWireTex = 0; }

    constexpr int kTreeW = 512;
    constexpr int kTreeH = 720;
    glGenTextures(1, &m_treeBakeTex);
    glBindTexture(GL_TEXTURE_2D, m_treeBakeTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kTreeW, kTreeH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    constexpr int kWireW = 216;
    constexpr int kWireH = 76;
    glGenTextures(1, &m_lightsWireTex);
    glBindTexture(GL_TEXTURE_2D, m_lightsWireTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kWireW, kWireH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);

    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    // 1. Bake procedural Christmas tree foliage, trunk & snow mound
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_treeBakeTex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        glViewport(0, 0, kTreeW, kTreeH);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        m_treeProgram->bind();
        m_treeProgram->setUniformValue("uViewportSize", QVector2D(kTreeW, kTreeH));
        m_treeProgram->setUniformValue("uPos", QVector2D(kTreeW * 0.5f, kTreeH * 0.5f));
        m_treeProgram->setUniformValue("uSize", QVector2D(kTreeW, kTreeH));
        m_treeProgram->setUniformValue("uRotation", 0.0f);
        m_treeProgram->setUniformValue("uFlipX", 1.0f);
        m_treeProgram->setUniformValue("uHasTreeTex", 0);
        m_treeProgram->setUniformValue("uRenderPass", 1);
        m_treeProgram->setUniformValue("uTime", 0.0f);
        m_treeProgram->setUniformValue("uTwinkleSpeed", 1.0f);
        m_treeProgram->setUniformValue("uUseAccent", m_useCustomAccent ? 1 : 0);
        m_treeProgram->setUniformValue("uAccentColor", m_accentRgb);
        m_treeProgram->setUniformValue("uBrightness", 1.0f);
        m_treeProgram->setUniformValue("uWindBias", 0.0f);
        glBindVertexArray(m_simpleVao);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindVertexArray(0);
        m_treeProgram->release();
        m_treeBaked = true;
    } else {
        glDeleteTextures(1, &m_treeBakeTex);
        m_treeBakeTex = 0;
    }

    // 2. Bake seamless festoon wire + bulb sockets (one 108x26 period at 2x supersampling)
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_lightsWireTex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        glViewport(0, 0, kWireW, kWireH);
        glBindVertexArray(m_simpleVao);
        // Warm up dynamic overlay shader pipelines once at startup (color writes masked off) so Mesa ACO never JIT-compiles mid-frame
        if (!m_shadersWarmedUp) {
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            if (m_giftProgram) {
                m_giftProgram->bind();
                m_giftProgram->setUniformValue("uViewportSize", QVector2D(108.0f, 38.0f));
                m_giftProgram->setUniformValue("uPos", QVector2D(54.0f, 19.0f));
                m_giftProgram->setUniformValue("uSize", QVector2D(64.0f, 64.0f));
                m_giftProgram->setUniformValue("uRotation", 0.0f);
                m_giftProgram->setUniformValue("uFlipX", 1.0f);
                m_giftProgram->setUniformValue("uStyle", 0);
                m_giftProgram->setUniformValue("uRibbonStyle", 0);
                m_giftProgram->setUniformValue("uChuteStyle", 0);
                m_giftProgram->setUniformValue("uChuteColor", 0);
                m_giftProgram->setUniformValue("uAlpha", 0.5f);
                m_giftProgram->setUniformValue("uLandProgress", 0.0f);
                m_giftProgram->setUniformValue("uOpenPulse", 0.5f);
                m_giftProgram->setUniformValue("uHover", 0.0f);
                m_giftProgram->setUniformValue("uBrightness", 1.0f);
                m_giftProgram->setUniformValue("uTime", 0.0f);
                glDrawArrays(GL_TRIANGLES, 0, 6);
                m_giftProgram->release();
            }
            if (m_spriteProgram && m_sleighTex) {
                m_spriteProgram->bind();
                m_spriteProgram->setUniformValue("uViewportSize", QVector2D(108.0f, 38.0f));
                m_spriteProgram->setUniformValue("uPos", QVector2D(54.0f, 19.0f));
                m_spriteProgram->setUniformValue("uSize", QVector2D(64.0f, 32.0f));
                m_spriteProgram->setUniformValue("uRotation", 0.0f);
                m_spriteProgram->setUniformValue("uFlipX", 1.0f);
                m_spriteProgram->setUniformValue("uAlpha", 0.5f);
                m_spriteProgram->setUniformValue("uTime", 0.0f);
                m_spriteProgram->setUniformValue("uBrightness", 1.0f);
                m_spriteProgram->setUniformValue("uFrameCount", 1);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, m_sleighTex);
                m_spriteProgram->setUniformValue("uSpriteTex", 0);
                glDrawArrays(GL_TRIANGLES, 0, 6);
                glBindTexture(GL_TEXTURE_2D, 0);
                m_spriteProgram->release();
            }
            if (m_frostProgram) {
                m_frostProgram->bind();
                m_frostProgram->setUniformValue("uViewportSize", QVector2D(108.0f, 38.0f));
                m_frostProgram->setUniformValue("uPos", QVector2D(54.0f, 19.0f));
                m_frostProgram->setUniformValue("uSize", QVector2D(32.0f, 32.0f));
                m_frostProgram->setUniformValue("uRotation", 0.0f);
                m_frostProgram->setUniformValue("uFlipX", 1.0f);
                m_frostProgram->setUniformValue("uOpacity", 0.5f);
                m_frostProgram->setUniformValue("uTime", 0.0f);
                glDrawArrays(GL_TRIANGLES, 0, 6);
                m_frostProgram->release();
            }
            if (m_iciclesProgram) {
                m_iciclesProgram->bind();
                m_iciclesProgram->setUniformValue("uViewportSize", QVector2D(108.0f, 38.0f));
                m_iciclesProgram->setUniformValue("uPos", QVector2D(54.0f, 19.0f));
                m_iciclesProgram->setUniformValue("uSize", QVector2D(108.0f, 26.0f));
                m_iciclesProgram->setUniformValue("uStripSize", QVector2D(108.0f, 26.0f));
                m_iciclesProgram->setUniformValue("uRotation", 0.0f);
                m_iciclesProgram->setUniformValue("uFlipX", 1.0f);
                m_iciclesProgram->setUniformValue("uGrowth", 0.5f);
                m_iciclesProgram->setUniformValue("uOriginPx", 0.0f);
                m_iciclesProgram->setUniformValue("uWindowWidth", 108.0f);
                m_iciclesProgram->setUniformValue("uEdgeInsetPx", 0.0f);
                m_iciclesProgram->setUniformValue("uSeed", 1.0f);
                m_iciclesProgram->setUniformValue("uTime", 0.0f);
                m_iciclesProgram->setUniformValue("uBrightness", 1.0f);
                glDrawArrays(GL_TRIANGLES, 0, 6);
                m_iciclesProgram->release();
            }
            if (m_accumProgram && m_accumVao != 0 && m_accumInstanceVbo != 0) {
                const AccumInstanceData warmAccum{
                    0.0f, 0.0f, 108.0f, 24.0f,
                    0.5f, 0.0f, 1.0f, 108.0f,
                    0.0f, 0.0f, 0.0f, 0.0f};
                if (m_accumInstanceVboCap < 1) {
                    m_accumInstanceVboCap = SnowSimulation::kMaxSurfaces;
                    glBindBuffer(GL_ARRAY_BUFFER, m_accumInstanceVbo);
                    glBufferData(GL_ARRAY_BUFFER,
                                 static_cast<GLsizeiptr>(m_accumInstanceVboCap * sizeof(AccumInstanceData)),
                                 nullptr,
                                 GL_STREAM_DRAW);
                } else {
                    glBindBuffer(GL_ARRAY_BUFFER, m_accumInstanceVbo);
                }
                glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(AccumInstanceData), &warmAccum);
                glBindBuffer(GL_ARRAY_BUFFER, 0);

                m_accumProgram->bind();
                m_accumProgram->setUniformValue("uViewportSize", QVector2D(108.0f, 38.0f));
                m_accumProgram->setUniformValue("uBandHeight", 24.0f);
                m_accumProgram->setUniformValue("uBottomPad", 0.5f);
                m_accumProgram->setUniformValue("uBrightness", 1.0f);
                m_accumProgram->setUniformValue("uTime", 0.0f);
                glActiveTexture(GL_TEXTURE0);
                // Bind a texture not currently attached as an FBO render target to avoid a GL feedback loop.
                glBindTexture(GL_TEXTURE_2D, m_treeBakeTex);
                m_accumProgram->setUniformValue("uHeightTex", 0);
                glBindVertexArray(m_accumVao);
                glDrawArraysInstanced(GL_TRIANGLES, 0, 6, 1);
                glBindTexture(GL_TEXTURE_2D, 0);
                glBindVertexArray(m_simpleVao);
                m_accumProgram->release();
            }
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            m_shadersWarmedUp = true;
        }
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        m_lightsProgram->bind();
        m_lightsProgram->setUniformValue("uViewportSize", QVector2D(108.0f, 38.0f));
        m_lightsProgram->setUniformValue("uPos", QVector2D(54.0f, 19.0f));
        m_lightsProgram->setUniformValue("uSize", QVector2D(108.0f, 38.0f));
        m_lightsProgram->setUniformValue("uStripSize", QVector2D(108.0f, 38.0f));
        m_lightsProgram->setUniformValue("uRotation", 0.0f);
        m_lightsProgram->setUniformValue("uFlipX", 1.0f);
        m_lightsProgram->setUniformValue("uHasLightsTex", 0);
        m_lightsProgram->setUniformValue("uRenderPass", 1);
        m_lightsProgram->setUniformValue("uTileWidth", 108.0f);
        m_lightsProgram->setUniformValue("uOriginPx", 0.0f);
        m_lightsProgram->setUniformValue("uGarlandClip", QVector4D(0.0f, 0.0f, 0.0f, 0.0f));
        m_lightsProgram->setUniformValue("uTime", 0.0f);
        m_lightsProgram->setUniformValue("uTwinkleSpeed", 1.0f);
        m_lightsProgram->setUniformValue("uLightsTheme", 0);
        m_lightsProgram->setUniformValue("uLightsPattern", 0);
        m_lightsProgram->setUniformValue("uAccentColor", m_accentRgb);
        m_lightsProgram->setUniformValue("uBrightness", 1.0f);
        m_lightsProgram->setUniformValue("uWindBias", 0.0f);
        m_lightsProgram->setUniformValue("uAudioLevel", 0.0f);
        m_lightsProgram->setUniformValue("uAudioBass", 0.0f);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindVertexArray(0);
        m_lightsProgram->release();
        m_lightsWireBaked = true;
    } else {
        glDeleteTextures(1, &m_lightsWireTex);
        m_lightsWireTex = 0;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glDeleteFramebuffers(1, &fbo);
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    if (wasBlendEnabled) {
        glEnable(GL_BLEND);
    }
}

void OverlayWindow::resizeGL(int w, int h)
{
    if (m_glInitialized && isValid()) {
        const qreal dpr = devicePixelRatio();
        glViewport(0, 0, std::max(1, qRound(w * dpr)), std::max(1, qRound(h * dpr)));
    }
    if (m_targetScreen) {
        m_simulation.resize(QRectF(m_targetScreen->geometry().topLeft(), QSizeF(w, h)));
    } else {
        m_simulation.resize(QRectF(0.0, 0.0, w, h));
    }
}

GLuint OverlayWindow::createTextureFromRgbaImage(const QImage &img, bool repeatHorizontal)
{
    if (img.isNull()) {
        return 0;
    }

    const QImage rgba = (img.format() == QImage::Format_RGBA8888)
                            ? img
                            : img.convertToFormat(QImage::Format_RGBA8888);

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,
                    repeatHorizontal ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D,
                 0,
                 GL_RGBA8,
                 rgba.width(),
                 rgba.height(),
                 0,
                 GL_RGBA,
                 GL_UNSIGNED_BYTE,
                 rgba.constBits());
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

GLuint OverlayWindow::createSnowSpriteArray(const QImage &sheet,
                                            int cols,
                                            int rows,
                                            int &outLayerCount,
                                            float &outCellAspect)
{
    outLayerCount = 0;
    outCellAspect = 1.0f;
    const int safeCols = std::max(1, cols);
    const int safeRows = std::max(1, rows);
    const int cellW = sheet.width() / safeCols;
    const int cellH = sheet.height() / safeRows;
    if (sheet.isNull() || cellW <= 0 || cellH <= 0) {
        return 0;
    }

    GLint maxLayers = 256;
    glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &maxLayers);
    const int layers = std::min(safeCols * safeRows, std::max(1, static_cast<int>(maxLayers)));

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    glTexImage3D(GL_TEXTURE_2D_ARRAY,
                 0,
                 GL_RGBA8,
                 cellW,
                 cellH,
                 layers,
                 0,
                 GL_RGBA,
                 GL_UNSIGNED_BYTE,
                 nullptr);

    for (int layer = 0; layer < layers; ++layer) {
        const int col = layer % safeCols;
        const int row = layer / safeCols;
        // Premultiply RGB by alpha before mipmap generation so transparent pixels never bleed dark halos.
        const QImage cell = sheet.copy(col * cellW, row * cellH, cellW, cellH)
                                .convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY,
                        0,
                        0,
                        0,
                        layer,
                        cellW,
                        cellH,
                        1,
                        GL_RGBA,
                        GL_UNSIGNED_BYTE,
                        cell.constBits());
    }

    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    outLayerCount = layers;
    outCellAspect = static_cast<float>(cellW) / static_cast<float>(cellH);
    return tex;
}

void OverlayWindow::uploadTextures()
{
    if (!m_textureManager || !m_texturesDirty) {
        return;
    }
    m_texturesDirty = false;

    if (m_snowTex) { glDeleteTextures(1, &m_snowTex); m_snowTex = 0; }
    m_snowLayerCount = 0;
    m_snowSpriteAspect = 1.0f;
    m_snowUsingCustomTex = false;
    if (m_lightsTex) { glDeleteTextures(1, &m_lightsTex); m_lightsTex = 0; }
    if (m_sleighTex) { glDeleteTextures(1, &m_sleighTex); m_sleighTex = 0; }
    if (m_treeTex) { glDeleteTextures(1, &m_treeTex); m_treeTex = 0; }

    if (m_textureManager->hasSnowflakesImage()) {
        const QImage &sheet = m_textureManager->snowflakesImage();
        const int cols = std::max(1, m_textureManager->snowflakeCols());
        const int rows = std::max(1, m_textureManager->snowflakeRows());
        m_snowTex = createSnowSpriteArray(sheet, cols, rows, m_snowLayerCount, m_snowSpriteAspect);
        if (m_snowTex != 0 && m_snowLayerCount > 0) {
            m_snowUsingCustomTex = true;
            m_simulation.setSpriteCount(m_snowLayerCount);
            qInfo() << "[linux-snow] Loaded snowflake texture array:"
                    << "sheet=" << sheet.size()
                    << "grid=" << cols << "x" << rows
                    << "layers=" << m_snowLayerCount
                    << "cell=" << (sheet.width() / cols) << "x" << (sheet.height() / rows);
        } else {
            m_snowSpriteAspect = 1.0f;
            qWarning() << "[linux-snow] Snowflake image invalid (" << sheet.size()
                       << "grid" << cols << "x" << rows << "); using procedural crystals.";
        }
    }

    if (m_snowTex == 0) {
        const QImage procSheet = TextureManager::renderProceduralSnowflakes();
        m_snowTex = createSnowSpriteArray(procSheet, 8, 1, m_snowLayerCount, m_snowSpriteAspect);
        if (m_snowTex != 0 && m_snowLayerCount > 0) {
            m_simulation.setSpriteCount(m_snowLayerCount);
        } else {
            m_simulation.setSpriteCount(8);
        }
    }

    if (m_textureManager->hasLightsImage()) {
        m_lightsTex = createTextureFromRgbaImage(m_textureManager->lightsImage(), true);
    }

    if (m_textureManager->hasTreeImage()) {
        m_treeTex = createTextureFromRgbaImage(m_textureManager->treeImage(), false);
    }

    m_sleighTex = createTextureFromRgbaImage(m_textureManager->sleighCompositeImage(), false);
}

void OverlayWindow::uploadAccumulationTexture()
{
    const int texW = m_simulation.maxBins();
    const int texH = SnowSimulation::kMaxSurfaces;
    const size_t requiredFloats = static_cast<size_t>(texW) * static_cast<size_t>(texH) * 2;
    const bool bufferSizeChanged = (m_heightUploadBuffer.size() != requiredFloats);
    const bool layoutChanged = (m_simulation.surfaceLayoutRevision() != m_lastSurfaceLayoutRevision);
    const bool visibilityChanged = (m_simulation.visibilityRevision() != m_lastVisibilityRevision);
    const bool clearReq = m_simulation.consumeClearAccumRequested();

    if (!bufferSizeChanged && !layoutChanged && !visibilityChanged && !clearReq && !m_simulation.accumulationDirty()) {
        return;
    }

    const qint64 nowNs = m_frameTimer.nsecsElapsed();
    const int currentSurfCount = static_cast<int>(m_simulation.surfaces().size());
    const bool surfCountChanged = (currentSurfCount != m_lastAccumSurfCount);

    // Defer routine accumulation uploads on compositor-stall recovery frames and inside the 50ms throttle window.
    if (!bufferSizeChanged && !layoutChanged && !visibilityChanged && !clearReq && !m_paused &&
        !surfCountChanged &&
        (m_lastSwapStalled || (nowNs - m_lastAccumUploadNs) < 50'000'000LL)) {
        // Keep the dirty flag set so the deferred change uploads on the next clean frame.
        return;
    }
    m_simulation.consumeAccumulationDirty();
    m_simulation.consumeSurfacesDirty();
    m_lastAccumUploadNs = nowNs;
    m_lastAccumSurfCount = currentSurfCount;

    if (bufferSizeChanged) {
        m_heightUploadBuffer.assign(requiredFloats, 0.0f);
    }

    // Single streaming texture: coalesced dirty row span uploads minimize glTexSubImage2D sync points.
    const bool slotNeedsAlloc = (m_heightTex == 0) || (m_heightTexWidth != texW);
    if (slotNeedsAlloc) {
        if (m_heightTex == 0) {
            glGenTextures(1, &m_heightTex);
        }
        glBindTexture(GL_TEXTURE_2D, m_heightTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RG32F, texW, texH, 0, GL_RG, GL_FLOAT, nullptr);
        glBindTexture(GL_TEXTURE_2D, 0);
        m_heightTexWidth = texW;
    }

    const auto &surfaces = m_simulation.surfaces();
    const int surfCount = std::min<int>(texH, static_cast<int>(surfaces.size()));
    const bool fullUpload = bufferSizeChanged || layoutChanged || surfCountChanged || slotNeedsAlloc || clearReq;

    if (fullUpload) {
        for (int row = 0; row < surfCount; ++row) {
            const AccumSurface &surf = surfaces[static_cast<size_t>(row)];
            const int bins = std::min<int>(texW, static_cast<int>(surf.heights.size()));
            float *dst = &m_heightUploadBuffer[static_cast<size_t>(row) * static_cast<size_t>(texW) * 2];
            for (int col = 0; col < bins; ++col) {
                dst[col * 2 + 0] = surf.heights[static_cast<size_t>(col)];
                dst[col * 2 + 1] = surf.visibility[static_cast<size_t>(col)];
            }
            if (bins < texW) {
                std::fill(dst + bins * 2, dst + texW * 2, 0.0f);
            }
        }
        if (surfCount > 0) {
            glBindTexture(GL_TEXTURE_2D, m_heightTex);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, texW, surfCount,
                            GL_RG, GL_FLOAT, m_heightUploadBuffer.data());
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        m_uploadedRowRevisions.fill(0);
        for (int row = 0; row < surfCount; ++row) {
            m_uploadedRowRevisions[static_cast<size_t>(row)] =
                surfaces[static_cast<size_t>(row)].textureRevision;
        }
    } else {
        int firstDirty = -1;
        int lastDirty = -1;
        for (int row = 0; row < surfCount; ++row) {
            const AccumSurface &surf = surfaces[static_cast<size_t>(row)];
            if (m_uploadedRowRevisions[static_cast<size_t>(row)] == surf.textureRevision) {
                continue;
            }
            const int bins = std::min<int>(texW, static_cast<int>(surf.heights.size()));
            float *dst = &m_heightUploadBuffer[static_cast<size_t>(row) * static_cast<size_t>(texW) * 2];
            for (int col = 0; col < bins; ++col) {
                dst[col * 2 + 0] = surf.heights[static_cast<size_t>(col)];
                dst[col * 2 + 1] = surf.visibility[static_cast<size_t>(col)];
            }
            if (bins < texW) {
                std::fill(dst + bins * 2, dst + texW * 2, 0.0f);
            }
            m_uploadedRowRevisions[static_cast<size_t>(row)] = surf.textureRevision;
            if (firstDirty < 0) {
                firstDirty = row;
            }
            lastDirty = row;
        }
        if (firstDirty >= 0) {
            const int rowSpan = lastDirty - firstDirty + 1;
            const float *src = &m_heightUploadBuffer[static_cast<size_t>(firstDirty) * static_cast<size_t>(texW) * 2];
            glBindTexture(GL_TEXTURE_2D, m_heightTex);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, firstDirty, texW, rowSpan,
                            GL_RG, GL_FLOAT, src);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
    }
    m_lastSurfaceLayoutRevision = m_simulation.surfaceLayoutRevision();
    m_lastVisibilityRevision = m_simulation.visibilityRevision();
}

void OverlayWindow::drawCpuInstances(const std::vector<SnowInstanceData> &instances,
                                     float viewW,
                                     float viewH,
                                     float minDepth,
                                     float maxDepth)
{
    if (instances.empty()) {
        return;
    }
    const size_t requiredCount = instances.size();
    const size_t curSlot = static_cast<size_t>(m_lastDrawnRingIdx);
    const uint32_t cpuRev = m_simulation.cpuInstancesRevision();
    const bool needUpload = (cpuRev != m_lastUploadedCpuRevision) ||
                            (static_cast<int>(requiredCount) != m_uploadedCounts[curSlot]);
    int drawSlot = m_lastDrawnRingIdx;
    if (needUpload) {
        m_vboRingIdx = (m_vboRingIdx + 1) % kVboRingSize;
        drawSlot = m_vboRingIdx;
        const size_t slot = static_cast<size_t>(drawSlot);
        const GLsizeiptr byteSize = static_cast<GLsizeiptr>(requiredCount * sizeof(SnowInstanceData));
        glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbos[slot]);
        if (requiredCount > m_instanceVboCapacities[slot]) {
            m_instanceVboCapacities[slot] = requiredCount + 128;
        }
        // Orphan the backing store so glBufferSubData never stalls if the ring wraps during a compositor freeze.
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(m_instanceVboCapacities[slot] * sizeof(SnowInstanceData)),
                     nullptr,
                     GL_STREAM_DRAW);
        glBufferSubData(GL_ARRAY_BUFFER, 0, byteSize, instances.data());
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        m_uploadedCounts[slot] = static_cast<int>(requiredCount);
        m_lastUploadedCpuRevision = cpuRev;
        m_lastDrawnRingIdx = drawSlot;
    }

    const int drawCount = m_uploadedCounts[static_cast<size_t>(drawSlot)];
    const GLuint drawVao = m_snowVaos[static_cast<size_t>(drawSlot)];
    // Draw back-to-front in depth bands so alpha blending follows parallax depth order
    // instead of particle index order. Shader uDepthRange culls each band's instances.
    static constexpr std::array<std::pair<float, float>, 4> kDepthBands = {{
        {-10.0f, -0.5f},  // sparkles / confetti composite depths
        {-0.5f, 0.30f},   // far background layer
        {0.30f, 0.62f},   // mid layers
        {0.62f, 10.0f},   // near foreground layers
    }};
    for (const auto &[bandMin, bandMax] : kDepthBands) {
        const float lo = std::max(minDepth, bandMin);
        const float hi = std::min(maxDepth, bandMax);
        if (lo >= hi) {
            continue;
        }
        drawSnowInstancedPass(viewW, viewH, drawCount, drawVao, lo, hi);
    }
}

void OverlayWindow::drawAccumulationPass(float viewW, float viewH, int surfCount, GLuint heightTex, int heightTexWidth)
{
    if (!m_accumProgram || m_accumVao == 0 || m_accumInstanceVbo == 0 ||
        surfCount <= 0 || heightTex == 0 || heightTexWidth <= 0) {
        return;
    }

    const float bottomPad = 0.5f;
    const float windowLimit = (m_config.windowPileHeightLimit > 0.5f)
                                  ? m_config.windowPileHeightLimit
                                  : m_config.accumulationHeightLimit;
    const float bandHeight = std::max(m_config.accumulationHeightLimit, windowLimit) + bottomPad + 4.0f;

    m_accumInstancesScratch.clear();
    const auto &surfaces = m_simulation.surfaces();
    const int clampedCount = std::min<int>(surfCount, static_cast<int>(surfaces.size()));
    const float texW = static_cast<float>(std::max(1, heightTexWidth));
    for (int row = 0; row < clampedCount; ++row) {
        const AccumSurface &surf = surfaces[static_cast<size_t>(row)];
        if (!m_useComputePath && !surf.hasSnow) {
            continue;
        }
        if (row > 0 && surf.kind == SurfaceKind::Window && !m_config.windowSnowEnabled) {
            continue;
        }
        const int bins = std::min<int>(heightTexWidth, static_cast<int>(surf.heights.size()));
        if (bins < 2) {
            continue;
        }
        const float rowV = (static_cast<float>(row) + 0.5f) /
                           static_cast<float>(SnowSimulation::kMaxSurfaces);
        const float uOffset = 0.5f / texW;
        const float uScale = static_cast<float>(bins - 1) / texW;
        const float rectTopY = surf.localY - bandHeight;
        const bool isWindowSurf = (surf.kind == SurfaceKind::Window);
        const float leftCornerR = (isWindowSurf && surf.clipBinOffset == 0) ? 11.0f : 0.0f;
        const float rightCornerR =
            (isWindowSurf && (surf.unclippedLocalX + surf.unclippedWidth <= viewW + 0.5f)) ? 11.0f : 0.0f;

        m_accumInstancesScratch.push_back(AccumInstanceData{
            surf.localX,
            rectTopY,
            surf.width,
            bandHeight,
            rowV,
            uOffset,
            uScale,
            surf.width,
            surf.localX - surf.unclippedLocalX,
            leftCornerR,
            rightCornerR,
            0.0f});
    }

    if (m_accumInstancesScratch.empty()) {
        return;
    }

    const size_t activeCount = m_accumInstancesScratch.size();
    glBindBuffer(GL_ARRAY_BUFFER, m_accumInstanceVbo);
    if (activeCount > m_accumInstanceVboCap) {
        m_accumInstanceVboCap = std::max<size_t>(activeCount, SnowSimulation::kMaxSurfaces);
    }
    // Orphan single streaming VBO before upload so Mesa/NVIDIA never blocks on prior frame's draw.
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(m_accumInstanceVboCap * sizeof(AccumInstanceData)),
                 nullptr,
                 GL_STREAM_DRAW);
    glBufferSubData(GL_ARRAY_BUFFER,
                    0,
                    static_cast<GLsizeiptr>(activeCount * sizeof(AccumInstanceData)),
                    m_accumInstancesScratch.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    m_accumProgram->bind();
    m_accumProgram->setUniformValue("uViewportSize", QVector2D(viewW, viewH));
    m_accumProgram->setUniformValue("uBandHeight", bandHeight);
    m_accumProgram->setUniformValue("uBottomPad", bottomPad);
    m_accumProgram->setUniformValue("uBrightness", activeBrightness());
    m_accumProgram->setUniformValue("uTime", m_simulation.shaderTime());

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, heightTex);
    m_accumProgram->setUniformValue("uHeightTex", 0);

    glBindVertexArray(m_accumVao);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, static_cast<GLsizei>(activeCount));
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
    m_accumProgram->release();
}

void OverlayWindow::drawSnowInstancedPass(float viewW,
                                          float viewH,
                                          int instanceCount,
                                          GLuint vao,
                                          float minDepth,
                                          float maxDepth)
{
    if (instanceCount <= 0 || !m_snowProgram || vao == 0) {
        return;
    }

    const int snowTexMode = (m_snowTex != 0 && m_snowLayerCount > 0)
                                ? (m_snowUsingCustomTex ? 1 : 2)
                                : 0;

    m_snowProgram->bind();
    m_snowProgram->setUniformValue("uViewportSize", QVector2D(viewW, viewH));
    m_snowProgram->setUniformValue("uBrightness", activeBrightness());
    m_snowProgram->setUniformValue("uHasTexture", snowTexMode);
    m_snowProgram->setUniformValue("uFlakeStyle", m_config.snowflakeStyle);
    m_snowProgram->setUniformValue("uSpriteCount", static_cast<float>(snowTexMode > 0 ? m_snowLayerCount : 1));
    m_snowProgram->setUniformValue("uSpriteAspect", snowTexMode > 0 ? m_snowSpriteAspect : 1.0f);
    m_snowProgram->setUniformValue("uDepthRange", QVector2D(minDepth, maxDepth));
    if (snowTexMode > 0) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D_ARRAY, m_snowTex);
        m_snowProgram->setUniformValue("uSnowTex", 0);
    }

    glBindVertexArray(vao);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, static_cast<GLsizei>(instanceCount));
    glBindVertexArray(0);
    if (snowTexMode > 0) {
        glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    }
    m_snowProgram->release();
}

void OverlayWindow::drawSleighPass(float viewW, float viewH)
{
    if (!m_config.reindeerEnabled || !m_sleigh.active || !m_sleighTex || !m_spriteProgram || !m_textureManager) {
        return;
    }
    const float localX = m_sleigh.globalX - static_cast<float>(m_simulation.screenRect().x());
    const float localY = m_sleigh.globalY - static_cast<float>(m_simulation.screenRect().y());
    const QImage &sleighImg = m_textureManager->sleighCompositeImage();
    const int frameCount = std::max(1, m_textureManager->sleighFrameCount());
    const float targetH = 104.0f * m_sleigh.scale;
    const float frameH = static_cast<float>(sleighImg.height()) / static_cast<float>(frameCount);
    const float aspect = static_cast<float>(sleighImg.width()) / std::max(1.0f, frameH);
    const float targetW = targetH * aspect;

    if (localX + targetW <= -40.0f || localX - targetW >= viewW + 40.0f) {
        return;
    }

    m_spriteProgram->bind();
    m_spriteProgram->setUniformValue("uViewportSize", QVector2D(viewW, viewH));
    m_spriteProgram->setUniformValue("uPos", QVector2D(localX, localY));
    m_spriteProgram->setUniformValue("uSize", QVector2D(targetW, targetH));
    m_spriteProgram->setUniformValue("uRotation", m_sleigh.rotation);
    m_spriteProgram->setUniformValue("uFlipX", m_sleigh.flipX ? -1.0f : 1.0f);
    m_spriteProgram->setUniformValue("uAlpha", 0.95f);
    m_spriteProgram->setUniformValue("uTime", m_simulation.shaderTime());
    m_spriteProgram->setUniformValue("uBrightness", activeBrightness());
    m_spriteProgram->setUniformValue("uFrameCount", frameCount);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_sleighTex);
    m_spriteProgram->setUniformValue("uSpriteTex", 0);

    glBindVertexArray(m_simpleVao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
    m_spriteProgram->release();
}

// Caller binds m_treeProgram, shared uniforms, and m_simpleVao before calling drawTreePass / drawSnowmanPass.
void OverlayWindow::drawTreePass(float viewW, float viewH, float windBias)
{
    if (!m_config.treeEnabled || !m_treeProgram) {
        return;
    }

    const bool hasTex = (m_treeTex != 0 && m_textureManager && m_textureManager->hasTreeImage());
    const float treeScale = std::clamp(m_config.treeScale, 0.5f, 4.0f);
    const float baseH = 158.0f * treeScale;
    float baseW = 112.0f * treeScale;
    if (hasTex) {
        const QImage &timg = m_textureManager->treeImage();
        const float aspect = static_cast<float>(timg.width()) /
                             static_cast<float>(std::max(1, timg.height()));
        baseW = baseH * aspect;
    }

    const float marginX = 24.0f;
    const float centerX = m_config.treeOnLeft
                              ? (marginX + baseW * 0.5f)
                              : (viewW - marginX - baseW * 0.5f);
    const float groundY = std::clamp(m_simulation.bottomSurfaceY(), baseH + 8.0f, viewH);
    const float centerY = groundY - baseH * 0.48f;

    m_treeProgram->setUniformValue("uPos", QVector2D(centerX, centerY));
    m_treeProgram->setUniformValue("uSize", QVector2D(baseW, baseH));
    m_treeProgram->setUniformValue("uFlipX", 1.0f);
    m_treeProgram->setUniformValue("uHasTreeTex", hasTex ? 1 : 0);
    m_treeProgram->setUniformValue("uRenderPass", (!hasTex && m_treeBaked && m_treeBakeTex) ? 2 : 0);
    m_treeProgram->setUniformValue("uWindBias", m_config.treeWindEnabled ? windBias : 0.0f);

    if (hasTex) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_treeTex);
        m_treeProgram->setUniformValue("uTreeTex", 0);
    } else if (m_treeBaked && m_treeBakeTex) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_treeBakeTex);
        m_treeProgram->setUniformValue("uTreeTex", 0);
    }

    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void OverlayWindow::drawSnowmanPass(float viewW, float viewH, float windBias)
{
    if (!m_config.snowmanEnabled || !m_treeProgram) {
        return;
    }

    const float scale = std::clamp(m_config.treeScale, 0.5f, 4.0f);
    const bool onLeft = (m_config.snowmanCorner == 1)
                            ? true
                            : ((m_config.snowmanCorner == 2) ? false : m_config.treeOnLeft);
    float treeFootprintW = 0.0f;
    if (m_config.treeEnabled && onLeft == m_config.treeOnLeft) {
        const float treeH = 158.0f * scale;
        if (m_treeTex != 0 && m_textureManager && m_textureManager->hasTreeImage()) {
            const QImage &timg = m_textureManager->treeImage();
            const float aspect = static_cast<float>(timg.width()) /
                                 static_cast<float>(std::max(1, timg.height()));
            treeFootprintW = treeH * aspect;
        } else {
            treeFootprintW = 112.0f * scale;
        }
        treeFootprintW += 10.0f;
    }

    const float snowH = 110.0f * scale;
    const float snowW = snowH * 0.86f;
    const float offsetFromEdge = 24.0f + treeFootprintW;
    const float centerX = onLeft
                              ? (offsetFromEdge + snowW * 0.5f)
                              : (viewW - offsetFromEdge - snowW * 0.5f);
    const float groundY = std::clamp(m_simulation.bottomSurfaceY(), snowH + 8.0f, viewH);
    const float centerY = groundY - snowH * 0.47f;

    m_treeProgram->setUniformValue("uPos", QVector2D(centerX, centerY));
    m_treeProgram->setUniformValue("uSize", QVector2D(snowW, snowH));
    m_treeProgram->setUniformValue("uFlipX", onLeft ? 1.0f : -1.0f);
    m_treeProgram->setUniformValue("uHasTreeTex", 0);
    m_treeProgram->setUniformValue("uRenderPass", 3);
    float effectiveWind = m_config.snowmanWindEnabled ? windBias : 0.0f;
    bool cursorActive = false;
    float cx = 0.0f, cy = 0.0f, cvx = 0.0f, cvy = 0.0f;
    m_simulation.queryCursorState(cursorActive, cx, cy, cvx, cvy);
    if (cursorActive && m_config.snowmanWindEnabled) {
        const float dx = cx - centerX;
        const float dy = cy - centerY;
        const float dist = std::hypot(dx, dy);
        if (dist < 110.0f) {
            const float push = (1.0f - dist / 110.0f);
            effectiveWind += ((dx >= 0.0f) ? -1.0f : 1.0f) * 28.0f * push;
        }
    }
    m_treeProgram->setUniformValue("uWindBias", effectiveWind);

    glDrawArrays(GL_TRIANGLES, 0, 6);
}

void OverlayWindow::drawCornerFrostPass(float viewW, float viewH)
{
    if (m_config.cornerFrostOpacity <= 0.01f || !m_frostProgram) {
        return;
    }

    const float cornerSize = std::clamp(std::min(viewW, viewH) * 0.22f, 140.0f, 280.0f);
    const float halfSize = cornerSize * 0.5f;
    constexpr float kPi = std::numbers::pi_v<float>;

    m_frostProgram->bind();
    m_frostProgram->setUniformValue("uViewportSize", QVector2D(viewW, viewH));
    m_frostProgram->setUniformValue("uSize", QVector2D(cornerSize, cornerSize));
    m_frostProgram->setUniformValue("uFlipX", 1.0f);
    const float detailScale = std::clamp(m_weatherModifiers.decorationDetailScale, 0.1f, 1.0f);
    m_frostProgram->setUniformValue("uOpacity",
                                    std::clamp(m_config.cornerFrostOpacity, 0.0f, 1.0f) *
                                        detailScale * activeBrightness());
    m_frostProgram->setUniformValue("uTime", m_simulation.shaderTime());

    const std::array<std::pair<QVector2D, float>, 4> corners = {{
        {QVector2D(halfSize, halfSize),                 0.0f},
        {QVector2D(viewW - halfSize, halfSize),         kPi * 0.5f},
        {QVector2D(viewW - halfSize, viewH - halfSize), kPi},
        {QVector2D(halfSize, viewH - halfSize),        -kPi * 0.5f},
    }};

    glBindVertexArray(m_simpleVao);
    for (const auto &[pos, rot] : corners) {
        m_frostProgram->setUniformValue("uPos", pos);
        m_frostProgram->setUniformValue("uRotation", rot);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }
    glBindVertexArray(0);
    m_frostProgram->release();
}

void OverlayWindow::drawIciclesPass(float viewW, float viewH)
{
    if (!m_config.iciclesEnabled || !m_iciclesProgram ||
        (!m_config.topIciclesEnabled && !m_config.windowIciclesEnabled)) {
        return;
    }

    const float topGrowth = m_config.topIciclesEnabled ? m_simulation.topIcicleGrowth() : 0.0f;
    const auto &surfaces = m_simulation.surfaces();
    bool hasAnyIcicles = (topGrowth > 0.02f);
    if (!hasAnyIcicles && m_config.windowIciclesEnabled) {
        for (const AccumSurface &surf : surfaces) {
            if (surf.kind == SurfaceKind::Window && surf.bottomVisible &&
                surf.icicleGrowth > 0.02f && surf.width > 40.0f) {
                hasAnyIcicles = true;
                break;
            }
        }
    }
    if (!hasAnyIcicles) {
        return;
    }

    const float stripH = 26.0f * std::clamp(m_config.icicleScale, 0.5f, 2.2f);
    m_iciclesProgram->bind();
    m_iciclesProgram->setUniformValue("uViewportSize", QVector2D(viewW, viewH));
    m_iciclesProgram->setUniformValue("uRotation", 0.0f);
    m_iciclesProgram->setUniformValue("uFlipX", 1.0f);
    m_iciclesProgram->setUniformValue("uTime", m_simulation.shaderTime());
    m_iciclesProgram->setUniformValue("uBrightness", activeBrightness());
    m_iciclesProgram->setUniformValue("uWindBias", m_smoothedWindBias);
    m_iciclesProgram->setUniformValue(
        "uMeltBoost",
        std::max(0.0f, m_simulation.postGustMeltMultiplier() - 1.0f));

    glBindVertexArray(m_simpleVao);
    if (topGrowth > 0.02f) {
        const QVector2D size(viewW, stripH);
        m_iciclesProgram->setUniformValue("uPos", QVector2D(viewW * 0.5f, stripH * 0.5f));
        m_iciclesProgram->setUniformValue("uSize", size);
        m_iciclesProgram->setUniformValue("uStripSize", size);
        m_iciclesProgram->setUniformValue("uGrowth", topGrowth);
        m_iciclesProgram->setUniformValue("uOriginPx", 0.0f);
        m_iciclesProgram->setUniformValue("uWindowWidth", viewW);
        m_iciclesProgram->setUniformValue("uEdgeInsetPx", 0.0f);
        m_iciclesProgram->setUniformValue("uSeed", 1.25f);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }

    for (size_t i = 0; m_config.windowIciclesEnabled && i < surfaces.size(); ++i) {
        const AccumSurface &surf = surfaces[i];
        if (surf.kind != SurfaceKind::Window || !surf.bottomVisible ||
            surf.icicleGrowth <= 0.02f || surf.width <= 40.0f ||
            surf.bottomLocalY <= 0.0f || surf.bottomLocalY >= viewH - 12.0f) {
            continue;
        }
        m_iciclesProgram->setUniformValue("uGrowth", surf.icicleGrowth);
        m_iciclesProgram->setUniformValue("uWindowWidth", surf.width);
        m_iciclesProgram->setUniformValue("uEdgeInsetPx", 12.0f);
        m_iciclesProgram->setUniformValue("uSeed", 7.5f + static_cast<float>(i) * 3.17f);
        for (const ExposedSpan &span : surf.bottomExposedSpans) {
            const float spanW = span.x2 - span.x1;
            if (spanW <= 12.0f) {
                continue;
            }
            const QVector2D size(spanW, stripH);
            m_iciclesProgram->setUniformValue("uPos", QVector2D(span.x1 + spanW * 0.5f,
                                                              surf.bottomLocalY + stripH * 0.5f - 1.5f));
            m_iciclesProgram->setUniformValue("uSize", size);
            m_iciclesProgram->setUniformValue("uStripSize", size);
            m_iciclesProgram->setUniformValue("uOriginPx", span.x1 - surf.localX);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }

    glBindVertexArray(0);
    m_iciclesProgram->release();
}

void OverlayWindow::drawGiftDropsPass(float viewW, float viewH, int hoveredGiftIdx)
{
    if (!m_giftProgram) {
        return;
    }
    const auto &gifts = m_simulation.giftDrops();
    if (gifts.empty()) {
        return;
    }

    const float baseGiftSize = 36.0f * std::clamp(m_config.giftScale, 0.5f, 2.5f);
    m_giftProgram->bind();
    m_giftProgram->setUniformValue("uViewportSize", QVector2D(viewW, viewH));
    m_giftProgram->setUniformValue("uFlipX", 1.0f);
    m_giftProgram->setUniformValue("uBrightness", activeBrightness());

    glBindVertexArray(m_simpleVao);
    const float t = m_simulation.shaderTime();
    m_giftProgram->setUniformValue("uTime", t);
    for (size_t i = 0; i < gifts.size(); ++i) {
        const GiftDrop &g = gifts[i];
        const float alpha = g.landed
                                ? std::clamp((g.maxLife - g.life) * 0.55f, 0.0f, 1.0f)
                                : 0.95f;
        if (alpha <= 0.01f) {
            continue;
        }
        const float openProg = g.opening ? std::clamp(g.openElapsed / 0.24f, 0.0f, 1.0f) : 0.0f;
        const float zoomScale = g.opening ? (1.0f + 0.52f * std::sin(openProg * 1.5707963f)) : 1.0f;
        const float giftSize = baseGiftSize * std::clamp(g.sizeScale, 0.50f, 1.80f) * zoomScale;
        const float landProgress = g.landed ? (g.life / 1.75f) : 0.0f;
        const float rot = g.opening
                              ? (std::sin(g.openElapsed * 42.0f) * 0.16f)
                              : (g.landed ? 0.0f
                                          : std::cos(t * 2.1f + static_cast<float>(g.style) * 1.7f + g.sizeScale * 3.1f) * 0.16f);
        m_giftProgram->setUniformValue("uSize", QVector2D(giftSize * 2.05f, giftSize * 2.05f));
        m_giftProgram->setUniformValue("uPos", QVector2D(g.x, g.y - giftSize * 0.76f));
        m_giftProgram->setUniformValue("uRotation", rot);
        m_giftProgram->setUniformValue("uStyle", g.style);
        m_giftProgram->setUniformValue("uRibbonStyle", g.ribbonStyle);
        m_giftProgram->setUniformValue("uChuteStyle", g.chuteStyle);
        m_giftProgram->setUniformValue("uChuteColor", g.chuteColor);
        m_giftProgram->setUniformValue("uLandProgress", landProgress);
        m_giftProgram->setUniformValue("uOpenPulse", openProg);
        m_giftProgram->setUniformValue("uHover", (static_cast<int>(i) == hoveredGiftIdx) ? 1.0f : 0.0f);
        m_giftProgram->setUniformValue("uAlpha", alpha);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }

    glBindVertexArray(0);
    m_giftProgram->release();
}

void OverlayWindow::ensureGiftHitWindow()
{
    if (m_giftHitWindow) {
        return;
    }
    m_giftHitWindow = std::make_unique<GiftHitWindow>(
        activeScreen(),
        [this](const QPointF &localPos) {
            if (m_simulation.triggerGiftClick(static_cast<float>(localPos.x()),
                                              static_cast<float>(localPos.y()),
                                              m_config.giftScale)) {
                if (m_giftHitWindow) {
                    m_giftHitWindow->hide();
                }
                if (!m_paused && !m_suppressed && isVisible()) {
                    requestUpdate();
                }
            }
        });
    m_giftHitWindow->setLayerBottom(effectiveBehindWindows());
}

int OverlayWindow::updateGiftHitWindow()
{
    static const bool kIsOffscreen =
        QGuiApplication::platformName().contains(QStringLiteral("offscreen"));
    if (!m_config.giftClickEnabled || m_paused || m_suppressed || !isVisible() || kIsOffscreen) {
        if (m_giftHitWindow && m_giftHitWindow->isVisible()) {
            m_giftHitWindow->hide();
        }
        return -1;
    }

    QRectF hitRect;
    int hoveredIdx = -1;
    if (!m_simulation.findHoveredGiftRect(m_config.giftScale, hitRect, &hoveredIdx)) {
        if (m_giftHitWindow && m_giftHitWindow->isVisible()) {
            m_giftHitWindow->hide();
        }
        return -1;
    }

    ensureGiftHitWindow();
    m_giftHitWindow->updateArea(hitRect.toAlignedRect());
    return hoveredIdx;
}

float OverlayWindow::snowballWindXAt(float localY) const
{
    // Mirrors SnowSimulation::updateSnowballs(): windX = sampleWindAt(y, timeWindBase) * 0.85.
    const float t = m_simulation.shaderTime();
    const float timeWindBase = m_simulation.currentTimeWindBase();
    const float verticalWave = 11.0f * std::sin(t * 0.28f + localY * 0.0038f);
    return (timeWindBase + verticalWave) * m_simulation.effectiveWindStrength() * 0.85f;
}

void OverlayWindow::ensureSnowballCatcher()
{
    if (!m_snowballCatcher) {
        m_snowballCatcher = std::make_unique<SnowballCatcherWindow>(
            activeScreen(),
            [this](const QPointF &pos) {
                if (m_snowballCatcher) {
                    m_snowballCatcher->setWindSpeed(
                        snowballWindXAt(static_cast<float>(pos.y())));
                }
                Q_EMIT snowballGesturePressed(pos, QSizeF(width(), height()));
            },
            [this](const QPointF &pos) {
                if (m_snowballCatcher) {
                    m_snowballCatcher->setWindSpeed(
                        snowballWindXAt(static_cast<float>(pos.y())));
                }
                Q_EMIT snowballGestureMoved(pos);
            },
            [this](const QPointF &pos) { Q_EMIT snowballGestureReleased(pos); },
            [this]() { Q_EMIT snowballGestureRightClicked(); },
            [this]() { Q_EMIT snowballGestureCancelled(); });
    }
    m_snowballCatcher->setThrowSpeed(m_config.snowballThrowSpeed);
    m_snowballCatcher->setSnowballScale(m_config.snowballScale);
    m_snowballCatcher->setWindSpeed(snowballWindXAt(static_cast<float>(height()) * 0.6f));
}

void OverlayWindow::updateSnowballCatcher()
{
    // Keep preview parameters in sync with the live launcher even while the catcher is
    // hidden, so config edits applied while armed take effect immediately.
    if (m_snowballCatcher) {
        m_snowballCatcher->setThrowSpeed(m_config.snowballThrowSpeed);
        m_snowballCatcher->setSnowballScale(m_config.snowballScale);
        m_snowballCatcher->setWindSpeed(snowballWindXAt(static_cast<float>(height()) * 0.6f));
    }
    static const bool kIsOffscreen =
        QGuiApplication::platformName().contains(QStringLiteral("offscreen"));
    const bool active = m_snowballArmed && m_config.snowballEnabled && !m_paused &&
                        !m_suppressed && isVisible() && !kIsOffscreen &&
                        m_snowballPointerPresent;
    if (!active) {
        if (m_snowballCatcher) {
            m_snowballCatcher->setActive(false);
        }
        return;
    }
    ensureSnowballCatcher();
    m_snowballCatcher->setActive(true);
}

void OverlayWindow::drawAllLightsEdges(float viewW, float viewH, bool drawMonitorEdges)
{
    const bool hasMonitorLights = drawMonitorEdges &&
                                  (m_config.lightsTop || m_config.lightsBottom ||
                                   m_config.lightsLeft || m_config.lightsRight);
    const bool hasActiveWinLights =
        m_config.activeWindowLightsEnabled &&
        m_activeLightsFade > 0.01f &&
        m_weatherModifiers.decorationDetailScale >= 0.75f;
    if (!m_lightsProgram || (!hasMonitorLights && !hasActiveWinLights)) {
        return;
    }

    const float lScale = std::clamp(m_config.lightsScale, 0.5f, 2.0f);
    float stripH = 38.0f * lScale;
    float tileW = 220.0f * lScale;
    const bool hasTex = (m_lightsTex != 0 && m_textureManager && m_textureManager->hasLightsImage());
    if (hasTex) {
        const QImage &limg = m_textureManager->lightsImage();
        stripH = std::clamp(static_cast<float>(limg.height()), 20.0f, 38.0f) * lScale;
        tileW = static_cast<float>(limg.width()) * (stripH / static_cast<float>(std::max(1, limg.height())));
    }

    m_lightsProgram->bind();
    m_lightsProgram->setUniformValue("uViewportSize", QVector2D(viewW, viewH));
    m_lightsProgram->setUniformValue("uFlipX", 1.0f);
    m_lightsProgram->setUniformValue("uHasLightsTex", hasTex ? 1 : 0);
    m_lightsProgram->setUniformValue("uRenderPass", (!hasTex && m_lightsWireBaked && m_lightsWireTex) ? 2 : 0);
    m_lightsProgram->setUniformValue("uTileWidth", tileW);
    m_lightsProgram->setUniformValue("uOriginPx", 0.0f);
    m_lightsProgram->setUniformValue("uGarlandClip", QVector4D(0.0f, 0.0f, 0.0f, 0.0f));
    m_lightsProgram->setUniformValue("uTime", m_simulation.shaderTime());
    m_lightsProgram->setUniformValue("uTwinkleSpeed", m_config.twinkleSpeed);
    m_lightsProgram->setUniformValue("uLightsTheme", m_config.lightsTheme);
    m_lightsProgram->setUniformValue("uLightsPattern", m_config.lightsPattern);
    m_lightsProgram->setUniformValue("uAccentColor", m_accentRgb);
    m_lightsProgram->setUniformValue("uBrightness", activeBrightness());
    const bool useAudio = (m_config.audioReactiveLightsEnabled && m_audioMonitor);
    m_lightsProgram->setUniformValue("uAudioLevel", useAudio ? m_audioMonitor->level() : 0.0f);
    m_lightsProgram->setUniformValue("uAudioBass", useAudio ? m_audioMonitor->bass() : 0.0f);

    if (hasTex) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_lightsTex);
        m_lightsProgram->setUniformValue("uLightsTex", 0);
    } else if (m_lightsWireBaked && m_lightsWireTex) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_lightsWireTex);
        m_lightsProgram->setUniformValue("uLightsTex", 0);
    }

    glBindVertexArray(m_simpleVao);

    constexpr float kPi = std::numbers::pi_v<float>;
    const float baseWind = m_config.lightsWindEnabled ? m_smoothedWindBias : 0.0f;
    if (hasMonitorLights) {
        struct EdgeSpec {
            bool enabled;
            QVector2D pos;
            QVector2D size;
            float rotation;
            float edgeWind;
        };
        const std::array<EdgeSpec, 4> edges = {{
            {m_config.lightsTop,    QVector2D(viewW * 0.5f, stripH * 0.5f),         QVector2D(viewW, stripH), 0.0f,        baseWind},
            {m_config.lightsBottom, QVector2D(viewW * 0.5f, viewH - stripH * 0.5f), QVector2D(viewW, stripH), kPi,        -baseWind},
            {m_config.lightsLeft,   QVector2D(stripH * 0.5f, viewH * 0.5f),         QVector2D(viewH, stripH), -kPi * 0.5f, baseWind * 0.45f},
            {m_config.lightsRight,  QVector2D(viewW - stripH * 0.5f, viewH * 0.5f), QVector2D(viewH, stripH),  kPi * 0.5f, baseWind * 0.45f},
        }};

        for (const EdgeSpec &e : edges) {
            if (!e.enabled) {
                continue;
            }
            m_lightsProgram->setUniformValue("uPos", e.pos);
            m_lightsProgram->setUniformValue("uSize", e.size);
            m_lightsProgram->setUniformValue("uRotation", e.rotation);
            m_lightsProgram->setUniformValue("uStripSize", e.size);
            m_lightsProgram->setUniformValue("uWindBias", e.edgeWind);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }

    if (hasActiveWinLights) {
        for (const AccumSurface &surf : m_simulation.surfaces()) {
            if (surf.kind != SurfaceKind::Window || !surf.isActive) {
                continue;
            }
            if (surf.width < 60.0f || surf.localY < -stripH || surf.localY > viewH) {
                continue;
            }
            const bool looksFullscreen =
                (surf.localX <= 1.0f && surf.localY <= 2.5f &&
                 surf.width >= viewW - 2.0f && surf.bottomLocalY >= viewH - 2.0f);
            if (looksFullscreen) {
                continue;
            }
            m_lightsProgram->setUniformValue("uRotation", 0.0f);
            m_lightsProgram->setUniformValue("uBrightness", activeBrightness() * m_activeLightsFade);
            m_lightsProgram->setUniformValue("uWindBias", baseWind * 0.65f);
            // Only reserve space on sides that actually have close/minimize/maximize buttons.
            // If no buttons exist on a side, allow the lights to span cleanly to that edge.
            float leftReserve = 2.0f;
            float rightReserve = 2.0f;
            computeTitlebarButtonReserves(m_kwinButtonLayout, surf.titlebarMask, leftReserve, rightReserve);
            const bool hasLeftButtons = (leftReserve > 4.0f);
            const bool hasRightButtons = (rightReserve > 4.0f);

            const float fragScale = std::max(0.25f, stripH / 38.0f);
            const float slotPx = hasTex ? std::max(12.0f, tileW / 6.0f) : (27.0f * fragScale);
            const float haloPadPx = 8.0f * fragScale;
            const float winLeftLimit = surf.unclippedLocalX + leftReserve;
            const float winRightLimit = surf.unclippedLocalX + surf.unclippedWidth - rightReserve;

            auto avoidSocketCutLeft = [&](float x) -> float {
                const float rel = x - surf.localX;
                const float idx = std::floor(rel / slotPx);
                const float cx = (idx + 0.5f) * slotPx;
                // If left boundary lands inside or just before a socket+bulb, push slightly past it
                if (rel > cx - 4.0f * fragScale && rel < cx + 5.5f * fragScale) {
                    return surf.localX + cx + 5.5f * fragScale;
                }
                return x;
            };
            auto avoidSocketCutRight = [&](float x) -> float {
                const float rel = x - surf.localX;
                const float idx = std::floor(rel / slotPx);
                const float cx = (idx + 0.5f) * slotPx;
                // Only pull back past the socket edge if limit slices through a bulb/socket
                if (rel >= cx - 4.0f * fragScale && rel < cx + 5.5f * fragScale) {
                    return surf.localX + cx - 4.5f * fragScale;
                }
                return x;
            };

            const float snappedStart = hasLeftButtons ? avoidSocketCutLeft(winLeftLimit) : winLeftLimit;
            const float snappedEnd = hasRightButtons ? avoidSocketCutRight(winRightLimit) : winRightLimit;

            for (const ExposedSpan &span : surf.topExposedSpans) {
                const bool hitsLeftEdge = (span.x1 <= snappedStart);
                const bool hitsRightEdge = (span.x2 > snappedEnd);
                const float gStart = hitsLeftEdge ? snappedStart : span.x1;
                const float gEnd = hitsRightEdge ? snappedEnd : span.x2;
                if (gEnd - gStart <= 24.0f) {
                    continue;
                }
                const float quadX1 = (hitsLeftEdge && hasLeftButtons)
                                         ? std::max(span.x1, gStart - std::min(haloPadPx, 12.0f))
                                         : gStart;
                const float quadX2 = (hitsRightEdge && hasRightButtons)
                                         ? std::min(span.x2, gEnd + std::min(haloPadPx, 12.0f))
                                         : gEnd;
                const float spanW = quadX2 - quadX1;
                if (spanW <= 24.0f) {
                    continue;
                }
                const QVector2D spanSize(spanW, stripH);
                m_lightsProgram->setUniformValue("uPos", QVector2D(quadX1 + spanW * 0.5f,
                                                                   surf.localY + stripH * 0.5f - 2.0f));
                m_lightsProgram->setUniformValue("uSize", spanSize);
                m_lightsProgram->setUniformValue("uStripSize", spanSize);
                m_lightsProgram->setUniformValue("uOriginPx", quadX1 - surf.localX);
                m_lightsProgram->setUniformValue("uGarlandClip",
                                                 QVector4D((gStart - surf.localX) / fragScale,
                                                           (gEnd - surf.localX) / fragScale,
                                                           hitsLeftEdge ? 4.5f : 0.0f,
                                                           hitsRightEdge ? 5.5f : 0.0f));
                glDrawArrays(GL_TRIANGLES, 0, 6);
            }
            break;
        }
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
    m_lightsProgram->release();
}

void OverlayWindow::renderFrameNoVsync()
{
    if (m_paused || m_suppressed || !isVisible() || !isExposed() ||
        !m_glInitialized || !context() || !context()->isValid()) {
        return;
    }
    makeCurrent();
    if (QOpenGLContext::currentContext() != context()) {
        return;
    }
    const qreal dpr = devicePixelRatio();
    const int fbW = std::max(1, qRound(static_cast<qreal>(width()) * dpr));
    const int fbH = std::max(1, qRound(static_cast<qreal>(height()) * dpr));
    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
    glViewport(0, 0, fbW, fbH);
    paintGL();
    context()->swapBuffers(this);
    doneCurrent();
    Q_EMIT frameSwapped();
}

void OverlayWindow::resetPerfStats()
{
    m_perf = PerfCounters{};
    m_perfLastWasWatchdog = false;
}

void OverlayWindow::paintGL()
{
    m_throttleTimer.stop();
    m_frameWatchdog.stop();

    if (!m_glInitialized || !isValid()) {
        return;
    }

    // Cheap viewport guard: compositor scale changes can occur without resizeGL(), so set
    // it from the current logical size and device pixel ratio on every paint.
    {
        const qreal dpr = devicePixelRatio();
        const int fbW = std::max(1, qRound(static_cast<qreal>(width()) * dpr));
        const int fbH = std::max(1, qRound(static_cast<qreal>(height()) * dpr));
        glViewport(0, 0, fbW, fbH);
    }

    const bool perfDbg = m_config.perfDebugEnabled;
    const bool measureWork = perfDbg || m_config.adaptiveQualityEnabled;
    const qint64 paintStartNs = measureWork ? m_frameTimer.nsecsElapsed() : 0;
    const bool triggeredByWatchdog = m_perfLastWasWatchdog;
    m_perfLastWasWatchdog = false;

    qint64 t0 = paintStartNs;
    if (m_bridge) {
        m_inPaintGL = true;
        m_bridge->flushPendingUpdates();
        m_inPaintGL = false;
    }
    const qint64 flushNs = perfDbg ? (m_frameTimer.nsecsElapsed() - t0) : 0;

    t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
    if (m_texturesDirty) {
        uploadTextures();
    }
    if (m_glInitialized && m_computeDirty) {
        m_computeDirty = false;
        syncComputeMode(false);
    }
    const qint64 syncNs = perfDbg ? (m_frameTimer.nsecsElapsed() - t0) : 0;

    const qint64 nowNs = m_frameTimer.nsecsElapsed();
    const bool hadLastFrame = m_hasLastFrame;
    const qint64 prevFrameNs = m_lastFrameNs;
    float dt = 0.0f;
    constexpr float kMaxFrameDtSec = 0.1f; // Matches SnowSimulation::step()'s own clamp
    constexpr float kStallGapSec = 0.25f;  // Compositor stall / TabBox guard threshold
    if (m_hasLastFrame && !m_paused) {
        const int activeCapForDt = effectiveFpsCap();
        const double nominalHz = (activeCapForDt > 0)
                                     ? static_cast<double>(activeCapForDt)
                                     : m_cachedRefreshHz;
        const float nominalDt = 1.0f / static_cast<float>(std::max(30.0, nominalHz));
        const float stallStepSec = std::clamp(nominalDt * 2.0f, 0.014f, 0.025f);
        const float unclampedDt = static_cast<float>(std::max<qint64>(0, nowNs - m_lastFrameNs)) * 1e-9f;
        if (unclampedDt > kStallGapSec) {
            // Compositor pause (e.g., KWin TabBox stall): clamp step tightly and keep m_smoothedDt clean.
            dt = (m_smoothedDt > 0.0f)
                     ? std::min(stallStepSec, std::max(m_smoothedDt * 1.5f, nominalDt))
                     : stallStepSec;
        } else {
            const float clampedDt = std::min(unclampedDt, kMaxFrameDtSec);
            if (m_smoothedDt > 0.0f && std::abs(clampedDt - m_smoothedDt) < 0.0045f) {
                m_smoothedDt = m_smoothedDt * 0.35f + clampedDt * 0.65f;
            } else {
                m_smoothedDt = clampedDt;
            }
            dt = m_smoothedDt;
        }
    } else {
        m_smoothedDt = 0.0f;
    }
    // Wave 3: idle-throttled rendering still paints at the capped frame cadence, but
    // the simulation only steps at ~30 Hz using the accumulated frame dt. Non-idle
    // frames take the pass-through path (remainder == 0) and are unchanged.
    if (m_paused) {
        m_idleSimDtAccumSec = 0.0f;
    }
    const float simDt = simBudgetFor(dt, m_idleThrottleActive, m_idleSimDtAccumSec);
    const int simSubsteps = std::clamp(static_cast<int>(std::ceil(simDt / 0.017f)), 1, 6);
    m_lastFrameNs = nowNs;
    m_hasLastFrame = true;
    updateFpsCapRamp(dt);
    if (hadLastFrame && !m_paused) {
        const double rawIntervalMs = static_cast<double>(std::max<qint64>(0, nowNs - prevFrameNs)) * 1e-6;
        m_recentAvgIntervalMs = (m_recentAvgIntervalMs > 0.0)
                                    ? (m_recentAvgIntervalMs * 0.85 + rawIntervalMs * 0.15)
                                    : rawIntervalMs;
    }

    // --- Wave 5: dynamic weather, adaptive quality, and real-weather composition ---
    {
        const float workMs = (!m_paused && hadLastFrame && dt > 0.0f)
                                 ? std::max(m_lastCpuWorkMs, m_lastGpuWorkMs)
                                 : 0.0f;
        const int adaptiveCap = effectiveFpsCap();
        const float adaptiveTargetHz =
            (adaptiveCap > 0) ? static_cast<float>(adaptiveCap)
                              : static_cast<float>(std::max(30.0, m_cachedRefreshHz));
        const float targetFrameMs = 1000.0f / std::max(1.0f, adaptiveTargetHz);

        const WeatherCycleMultipliers cycleMult = m_weatherCycle.update(dt);
        WeatherModifiers dynamicMod;
        dynamicMod.densityScale = cycleMult.densityScale;
        dynamicMod.fallSpeedScale = cycleMult.fallSpeedScale;
        dynamicMod.windScale = cycleMult.windScale;
        dynamicMod.gustScale = cycleMult.gustScale;

        AdaptiveQualityState adaptiveState;
        if (m_config.adaptiveQualityEnabled) {
            adaptiveState = m_adaptiveQuality.update(workMs, targetFrameMs,
                                                     m_idleThrottleActive, dt);
        } else {
            // Keeps the idle-guard accumulator reset active while the overlay is idle.
            (void)m_adaptiveQuality.update(0.0f, targetFrameMs, m_idleThrottleActive, dt);
            adaptiveState = AdaptiveQualityState{};
        }
        WeatherModifiers adaptiveMod;
        adaptiveMod.densityScale = adaptiveState.densityScale;
        adaptiveMod.decorationDetailScale = adaptiveState.decorationDetailScale;

        m_weatherModifiers = composeModifiers(dynamicMod, m_realWeatherModifiers, adaptiveMod);
        m_simulation.setWeatherModifiers(m_weatherModifiers);
    }

    const float targetDim = m_focusDimmed ? m_focusDimTarget : 1.0f;
    if (dt > 0.0f && !m_paused && std::abs(m_focusDimMultiplier - targetDim) > 0.001f) {
        const float dimAlpha = 1.0f - std::exp(-10.0f * dt);
        m_focusDimMultiplier += (targetDim - m_focusDimMultiplier) * dimAlpha;
        if (std::abs(m_focusDimMultiplier - targetDim) < 0.002f) {
            m_focusDimMultiplier = targetDim;
        }
    } else if (m_paused) {
        m_focusDimMultiplier = targetDim;
    }

    const float viewW = static_cast<float>(std::max(1, width()));
    const float viewH = static_cast<float>(std::max(1, height()));

    if (!m_firstPaintLogged) {
        m_firstPaintLogged = true;
        qInfo() << "[linux-snow] First frame rendering:" << viewW << "x" << viewH
                << "dpr=" << devicePixelRatio()
                << "compute=" << m_useComputePath;
    }

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    if (m_suppressed) {
        m_lastPaintEndNs = 0;
        return;
    }

    const bool drawDecorHere = effectiveDrawDecorHere();
    const float decorationDetail =
        std::clamp(m_weatherModifiers.decorationDetailScale, 0.1f, 1.0f);
    const bool allowActiveWinLights =
        m_config.activeWindowLightsEnabled && drawDecorHere && decorationDetail >= 0.75f;
    bool hasVisibleActiveWin = false;
    if (allowActiveWinLights) {
        const float stripH = 38.0f * std::clamp(m_config.lightsScale, 0.5f, 2.0f);
        for (const AccumSurface &surf : m_simulation.surfaces()) {
            if (surf.kind == SurfaceKind::Window && surf.isActive &&
                !surf.topExposedSpans.empty() && surf.width >= 60.0f &&
                surf.localY >= -stripH && surf.localY <= viewH) {
                hasVisibleActiveWin = true;
                break;
            }
        }
    }
    const float targetLightsFade = hasVisibleActiveWin ? 1.0f : 0.0f;
    if (dt > 0.0f && !m_paused && std::abs(m_activeLightsFade - targetLightsFade) > 0.002f) {
        const float alpha = 1.0f - std::exp(-12.0f * dt);
        m_activeLightsFade += (targetLightsFade - m_activeLightsFade) * alpha;
        if (std::abs(m_activeLightsFade - targetLightsFade) < 0.005f) {
            m_activeLightsFade = targetLightsFade;
        }
    } else if (m_paused || dt <= 0.0f) {
        m_activeLightsFade = targetLightsFade;
    }
    if (!m_staticBakeAttempted && (drawDecorHere || allowActiveWinLights)) {
        const bool needTreeBake =
            drawDecorHere &&
            m_config.treeEnabled &&
            !(m_treeTex != 0 && m_textureManager && m_textureManager->hasTreeImage()) &&
            !m_treeBaked;
        const bool needLightsBake =
            ((drawDecorHere &&
              (m_config.lightsTop || m_config.lightsBottom || m_config.lightsLeft || m_config.lightsRight)) ||
             allowActiveWinLights) &&
            !(m_lightsTex != 0 && m_textureManager && m_textureManager->hasLightsImage()) &&
            !m_lightsWireBaked;
        if (needTreeBake || needLightsBake) {
            bakeStaticOverlayTextures();
        }
    }

    bool gpuQueryStarted = false;
    if (measureWork) {
        if (!m_gpuTimerChecked) {
            m_gpuTimerChecked = true;
            while (glGetError() != GL_NO_ERROR) {
            }
            GLint counterBits = 0;
            glGetQueryiv(GL_TIME_ELAPSED, GL_QUERY_COUNTER_BITS, &counterBits);
            m_gpuTimerSupported = (counterBits > 0) && (glGetError() == GL_NO_ERROR);
            if (m_gpuTimerSupported) {
                glGenQueries(kGpuQueryRingSize, m_gpuQueries.data());
            }
        }
        if (m_gpuTimerSupported) {
            const bool recordGpuSamples = perfDbg && (m_perf.windowStartNs != 0);
            for (int i = 0; i < kGpuQueryRingSize; ++i) {
                const int idx = (m_gpuQueryWriteIdx + i) % kGpuQueryRingSize;
                const size_t sIdx = static_cast<size_t>(idx);
                if (m_gpuQueryActive[sIdx]) {
                    GLint avail = GL_FALSE;
                    glGetQueryObjectiv(m_gpuQueries[sIdx], GL_QUERY_RESULT_AVAILABLE, &avail);
                    if (avail == GL_TRUE) {
                        GLuint64 gpuNs = 0;
                        glGetQueryObjectui64v(m_gpuQueries[sIdx], GL_QUERY_RESULT, &gpuNs);
                        m_gpuQueryActive[sIdx] = false;
                        const double gpuMs = static_cast<double>(gpuNs) * 1e-6;
                        m_lastGpuWorkMs = static_cast<float>(gpuMs);
                        if (recordGpuSamples) {
                            m_perf.sumGpuMs += gpuMs;
                            m_perf.maxGpuMs = std::max(m_perf.maxGpuMs, gpuMs);
                            ++m_perf.gpuSamples;
                        }
                    }
                }
            }
            const size_t wIdx = static_cast<size_t>(m_gpuQueryWriteIdx);
            if (!m_gpuQueryActive[wIdx] && m_gpuQueries[wIdx] != 0) {
                glBeginQuery(GL_TIME_ELAPSED, m_gpuQueries[wIdx]);
                m_gpuQueryActive[wIdx] = true;
                gpuQueryStarted = true;
                m_gpuQueryWriteIdx = (m_gpuQueryWriteIdx + 1) % kGpuQueryRingSize;
            }
        }
    } else {
        m_lastCpuWorkMs = 0.0f;
        m_lastGpuWorkMs = 0.0f;
    }

    qint64 simNs = 0;
    qint64 uploadNs = 0;
    qint64 frostNs = 0;
    qint64 treeNs = 0;
    qint64 snowmanNs = 0;
    qint64 accumNs = 0;
    qint64 snowNs = 0;
    qint64 iciclesNs = 0;
    qint64 sleighNs = 0;
    qint64 giftsNs = 0;
    qint64 lightsNs = 0;

    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    // Update analytical sleigh kinematics at native monitor VSync (freeze in place when paused)
    if (m_config.reindeerEnabled && m_sleighFlight.active) {
        const qint64 nowEpochNs = steadyNowNs();
        const qint64 effectiveNowNs =
            (m_paused && m_sleighPauseStartNs != 0) ? m_sleighPauseStartNs : nowEpochNs;
        const float runningSec = std::max(
            0.0f,
            static_cast<float>(effectiveNowNs - m_sleighFlight.startTimeNs) * 1e-9f -
                m_sleighPausedAccumSec);
        const float elapsedSec = m_sleighFlight.elapsedAtStartSec + runningSec;
        const float t = elapsedSec / std::max(0.1f, m_sleighFlight.durationSec);
        if (t >= 1.0f) {
            m_sleigh.active = false;
        } else {
            constexpr float kWaveAmp = 48.0f;
            constexpr float kWaveCycles = 2.0f * std::numbers::pi_v<float> * 2.0f;
            const float x = m_sleighFlight.startX + (m_sleighFlight.endX - m_sleighFlight.startX) * t;
            const float gallopBob = std::sin(elapsedSec * 9.5f) * 3.5f;
            const float gallopTilt = std::cos(elapsedSec * 9.5f) * 0.035f;
            const float y = m_sleighFlight.baseY + std::sin(t * kWaveCycles) * kWaveAmp + gallopBob;
            const float dx = m_sleighFlight.endX - m_sleighFlight.startX;
            const float dy = std::cos(t * kWaveCycles) * kWaveAmp * kWaveCycles;
            const float slopeAngle = std::atan2(dy, std::abs(dx));

            m_sleigh.active = true;
            m_sleigh.globalX = x;
            m_sleigh.globalY = y;
            m_sleigh.rotation = (m_sleighFlight.flipX ? -slopeAngle : slopeAngle) +
                                (m_sleighFlight.flipX ? -gallopTilt : gallopTilt);
            m_sleigh.scale = std::clamp(m_config.sleighScale, 0.5f, 4.0f);
            m_sleigh.flipX = m_sleighFlight.flipX;
        }
    } else {
        m_sleigh.active = false;
    }

    // 1. Small corner Christmas tree, snowman & frosted screen corners
    if (drawDecorHere) {
        t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
        drawCornerFrostPass(viewW, viewH);
        if (perfDbg) frostNs += m_frameTimer.nsecsElapsed() - t0;

        const float rawWindBias = std::clamp(
            m_simulation.currentTimeWindBase() * m_simulation.effectiveWindStrength(),
            -130.0f, 130.0f);
        if (dt > 0.0f && !m_paused) {
            const float windAlpha = 1.0f - std::exp(-1.6f * dt);
            m_smoothedWindBias += (rawWindBias - m_smoothedWindBias) * windAlpha;
        }

        const bool drawTree = m_config.treeEnabled && m_treeProgram && decorationDetail >= 0.5f;
        const bool drawSnowman =
            m_config.snowmanEnabled && m_treeProgram && decorationDetail >= 0.75f;
        if (drawTree || drawSnowman) {
            m_treeProgram->bind();
            m_treeProgram->setUniformValue("uViewportSize", QVector2D(viewW, viewH));
            m_treeProgram->setUniformValue("uRotation", 0.0f);
            m_treeProgram->setUniformValue("uTime", m_simulation.shaderTime());
            m_treeProgram->setUniformValue("uTwinkleSpeed", m_config.twinkleSpeed);
            m_treeProgram->setUniformValue("uUseAccent", m_useCustomAccent ? 1 : 0);
            m_treeProgram->setUniformValue("uAccentColor", m_accentRgb);
            m_treeProgram->setUniformValue("uBrightness", activeBrightness());
            glBindVertexArray(m_simpleVao);

            if (drawTree) {
                t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
                drawTreePass(viewW, viewH, m_smoothedWindBias);
                if (perfDbg) treeNs += m_frameTimer.nsecsElapsed() - t0;
            }
            if (drawSnowman) {
                t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
                drawSnowmanPass(viewW, viewH, m_smoothedWindBias);
                if (perfDbg) snowmanNs += m_frameTimer.nsecsElapsed() - t0;
            }

            if (!m_paused && dt > 0.0f) {
                m_decorPuffCooldown = std::max(0.0f, m_decorPuffCooldown - dt);
                if (m_decorPuffCooldown <= 0.0f && m_simulation.currentGustFactor() > 0.58f) {
                    const float scale = std::clamp(m_config.treeScale, 0.5f, 4.0f);
                    const float groundY = std::clamp(m_simulation.bottomSurfaceY(), 120.0f, viewH);
                    if (drawTree) {
                        const float treeW = 112.0f * scale;
                        const float tx = m_config.treeOnLeft ? (24.0f + treeW * 0.5f)
                                                             : (viewW - 24.0f - treeW * 0.5f);
                        m_simulation.spawnDecorPuff(tx, groundY - 90.0f * scale, treeW * 0.6f, 5);
                    }
                    if (drawSnowman) {
                        const bool smLeft = (m_config.snowmanCorner == 1)
                                                ? true
                                                : ((m_config.snowmanCorner == 2) ? false : m_config.treeOnLeft);
                        const float sx = smLeft ? (48.0f + 40.0f * scale)
                                                : (viewW - 48.0f - 40.0f * scale);
                        m_simulation.spawnDecorPuff(sx, groundY - 82.0f * scale, 32.0f * scale, 4);
                    }
                    m_decorPuffCooldown = 1.6f;
                }
            }

            glBindVertexArray(0);
            m_treeProgram->release();
        }
    }

    const bool sleighVisible = (m_config.reindeerEnabled && m_sleigh.active);
    auto renderCpuSnowAndMid = [&, this]() {
        if (m_config.accumulationHeightLimit > 0.5f &&
            m_simulation.hasAnyAccumulatedSnow() &&
            !m_simulation.surfaces().empty()) {
            t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
            uploadAccumulationTexture();
            if (perfDbg) uploadNs += m_frameTimer.nsecsElapsed() - t0;

            const int surfCount = std::min<int>(SnowSimulation::kMaxSurfaces,
                                                static_cast<int>(m_simulation.surfaces().size()));
            t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
            drawAccumulationPass(viewW, viewH, surfCount, m_heightTex, m_heightTexWidth);
            if (perfDbg) accumNs += m_frameTimer.nsecsElapsed() - t0;
        } else {
            m_simulation.consumeClearAccumRequested();
        }
        if (sleighVisible) {
            t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
            drawCpuInstances(m_simulation.instances(), viewW, viewH, -10.0f, 0.55f);
            if (perfDbg) snowNs += m_frameTimer.nsecsElapsed() - t0;

            t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
            drawIciclesPass(viewW, viewH);
            if (perfDbg) iciclesNs += m_frameTimer.nsecsElapsed() - t0;

            t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
            drawSleighPass(viewW, viewH);
            if (perfDbg) sleighNs += m_frameTimer.nsecsElapsed() - t0;

            t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
            drawCpuInstances(m_simulation.instances(), viewW, viewH, 0.55f, 10.0f);
            if (perfDbg) snowNs += m_frameTimer.nsecsElapsed() - t0;
        } else {
            t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
            drawCpuInstances(m_simulation.instances(), viewW, viewH);
            if (perfDbg) snowNs += m_frameTimer.nsecsElapsed() - t0;

            t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
            drawIciclesPass(viewW, viewH);
            if (perfDbg) iciclesNs += m_frameTimer.nsecsElapsed() - t0;
        }
    };

    if (m_useComputePath && m_computeBackend) {
        // On idle-throttled skipped frames keep the already-synced VBO slot so
        // stepAndDraw() receives simDt == 0 with a synced slot and skips both physics and
        // the zero-dt slot-sync dispatch; rendering continues from the last synced instances.
        const bool idleSkippedStep =
            m_idleThrottleActive && !m_paused && simDt <= 0.0f;
        if ((!m_paused || !m_computeBackend->hasDispatched()) && !idleSkippedStep) {
            m_vboRingIdx = (m_vboRingIdx + 1) % kVboRingSize;
            m_lastDrawnRingIdx = m_vboRingIdx;
        }
        const size_t computeSlot = static_cast<size_t>(m_lastDrawnRingIdx);
        std::function<void()> midOverlayFn;
        if (sleighVisible) {
            midOverlayFn = [&, this]() {
                const qint64 tIce = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
                drawIciclesPass(viewW, viewH);
                if (perfDbg) iciclesNs += m_frameTimer.nsecsElapsed() - tIce;

                const qint64 tSleigh = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
                drawSleighPass(viewW, viewH);
                if (perfDbg) sleighNs += m_frameTimer.nsecsElapsed() - tSleigh;
            };
        }
        const qint64 compStartNs = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
        const bool ok = m_computeBackend->stepAndDraw(
            simDt, simSubsteps, m_paused, viewW, viewH, m_config, m_sleigh, m_simulation,
            m_computeHeightTex, m_computeHeightTexWidth,
            m_instanceVbos[computeSlot], m_instanceVboCapacities[computeSlot], m_snowVaos[computeSlot],
            [&, this](int surfCount) {
                const qint64 tAcc = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
                drawAccumulationPass(viewW, viewH, surfCount, m_computeHeightTex, m_computeHeightTexWidth);
                if (perfDbg) accumNs += m_frameTimer.nsecsElapsed() - tAcc;
            },
            [&, this](int count, GLuint vao, float minD, float maxD) {
                const qint64 tSn = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
                drawSnowInstancedPass(viewW, viewH, count, vao, minD, maxD);
                if (perfDbg) snowNs += m_frameTimer.nsecsElapsed() - tSn;
            },
            midOverlayFn);
        if (perfDbg && ok) {
            const qint64 compTotalNs = m_frameTimer.nsecsElapsed() - compStartNs;
            simNs += std::max<qint64>(0, compTotalNs - accumNs - iciclesNs - sleighNs - snowNs);
        }
        if (!ok) {
            abandonComputeBackend(true);
            // Verification failed after stepAndDraw() already advanced time/gusts/gifts/
            // clumps/snowballs through stepGpuAux(); skip the CPU step for this frame so the
            // fallback does not double-advance the simulation.
            renderCpuSnowAndMid();
        } else if (!sleighVisible) {
            t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
            drawIciclesPass(viewW, viewH);
            if (perfDbg) iciclesNs += m_frameTimer.nsecsElapsed() - t0;
        }
    } else {
        if (!m_paused && simDt > 0.0f) {
            const float substepDt = simDt / static_cast<float>(simSubsteps);
            t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
            for (int sub = 0; sub < simSubsteps; ++sub) {
                m_simulation.step(substepDt, m_sleigh);
            }
            if (perfDbg) simNs += m_frameTimer.nsecsElapsed() - t0;
        }
        renderCpuSnowAndMid();
    }

    // 3.4. Window slide-off snow clumps + snowballs (drawn via the instanced snow pass)
    if ((!m_simulation.clumps().empty() || !m_simulation.snowballs().empty()) &&
        m_clumpVao != 0 && m_clumpVbo != 0) {
        const qint64 tClump = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
        constexpr size_t kMaxClumpInstances =
            SnowSimulation::kMaxSnowClumps + SnowballPhysics::kMaxSnowballs;
        std::array<SnowInstanceData, kMaxClumpInstances> clumpInstances{};
        const size_t clumpCount =
            std::min(m_simulation.clumps().size(), SnowSimulation::kMaxSnowClumps);
        for (size_t i = 0; i < clumpCount; ++i) {
            const SnowClump &c = m_simulation.clumps()[i];
            SnowInstanceData &inst = clumpInstances[i];
            inst.x = c.x;
            inst.y = c.y;
            inst.size = c.size;
            inst.rotation = c.rotation;
            inst.alpha = 0.90f;
            inst.softness = 0.72f;
            inst.spriteIndex = c.spriteIndex;
            inst.depth = 0.85f;
        }
        const size_t snowballCount = std::min(
            m_simulation.snowballs().size(),
            SnowballPhysics::kMaxSnowballs);
        for (size_t i = 0; i < snowballCount; ++i) {
            const Snowball &b = m_simulation.snowballs()[i];
            SnowInstanceData &inst = clumpInstances[clumpCount + i];
            inst.x = b.x;
            inst.y = b.y;
            inst.size = b.radius * 2.0f;
            inst.rotation = b.rotation;
            inst.alpha = 0.96f;
            inst.softness = 0.68f;
            inst.spriteIndex = b.spriteIndex;
            inst.depth = 0.90f;
        }
        const size_t instanceCount = clumpCount + snowballCount;
        glBindBuffer(GL_ARRAY_BUFFER, m_clumpVbo);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(kMaxClumpInstances * sizeof(SnowInstanceData)),
                     nullptr,
                     GL_STREAM_DRAW);
        glBufferSubData(GL_ARRAY_BUFFER,
                        0,
                        static_cast<GLsizeiptr>(instanceCount * sizeof(SnowInstanceData)),
                        clumpInstances.data());
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        drawSnowInstancedPass(viewW, viewH, static_cast<int>(instanceCount), m_clumpVao, -10.0f, 10.0f);
        if (perfDbg) snowNs += m_frameTimer.nsecsElapsed() - tClump;
    }

    // 3.5. Dropped sleigh gifts
    t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
    const int hoveredGiftIdx = updateGiftHitWindow();
    drawGiftDropsPass(viewW, viewH, hoveredGiftIdx);
    if (perfDbg) giftsNs += m_frameTimer.nsecsElapsed() - t0;

    // 4. Configurable 4-edge + active-window Christmas lights
    if (drawDecorHere || allowActiveWinLights) {
        t0 = perfDbg ? m_frameTimer.nsecsElapsed() : 0;
        drawAllLightsEdges(viewW, viewH, drawDecorHere);
        if (perfDbg) lightsNs += m_frameTimer.nsecsElapsed() - t0;
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_BLEND);

    if (gpuQueryStarted) {
        glEndQuery(GL_TIME_ELAPSED);
    }

    const qint64 paintEndNs = m_frameTimer.nsecsElapsed();
    if (measureWork && !m_paused) {
        m_lastCpuWorkMs =
            static_cast<float>(std::max<qint64>(0, paintEndNs - paintStartNs)) * 1e-6f;
    }
    if (!m_paused) {
        m_lastPaintEndNs = paintEndNs;
    }

    if (perfDbg && !m_paused) {
        const double paintMs = static_cast<double>(paintEndNs - paintStartNs) * 1e-6;
        const double intervalMs = hadLastFrame
                                      ? static_cast<double>(std::max<qint64>(0, nowNs - prevFrameNs)) * 1e-6
                                      : 0.0;
        const double gapMs = (m_perf.lastSwapEndNs > 0)
                                 ? static_cast<double>(std::max<qint64>(0, paintStartNs - m_perf.lastSwapEndNs)) * 1e-6
                                 : 0.0;
        if (m_perf.windowStartNs == 0) {
            m_perf.windowStartNs = paintEndNs;
        } else {
            ++m_perf.frames;
            if (triggeredByWatchdog) {
                ++m_perf.watchdogFrames;
            }
            if (hadLastFrame) {
                if (m_perf.intervalFrames == 0 || intervalMs < m_perf.minIntervalMs) {
                    m_perf.minIntervalMs = intervalMs;
                }
                ++m_perf.intervalFrames;
                m_perf.sumIntervalMs += intervalMs;
                m_perf.maxIntervalMs = std::max(m_perf.maxIntervalMs, intervalMs);
            }
            m_perf.sumPaintMs += paintMs;
            m_perf.maxPaintMs = std::max(m_perf.maxPaintMs, paintMs);
            if (m_perf.lastSwapEndNs > 0) {
                m_perf.sumGapMs += gapMs;
                m_perf.maxGapMs = std::max(m_perf.maxGapMs, gapMs);
            }
            m_perf.sumFlushMs += static_cast<double>(flushNs) * 1e-6;
            m_perf.sumSyncMs += static_cast<double>(syncNs) * 1e-6;
            m_perf.sumSimMs += static_cast<double>(simNs) * 1e-6;
            m_perf.sumUploadMs += static_cast<double>(uploadNs) * 1e-6;
            m_perf.sumFrostMs += static_cast<double>(frostNs) * 1e-6;
            m_perf.sumTreeMs += static_cast<double>(treeNs) * 1e-6;
            m_perf.sumSnowmanMs += static_cast<double>(snowmanNs) * 1e-6;
            m_perf.sumAccumMs += static_cast<double>(accumNs) * 1e-6;
            m_perf.sumSnowMs += static_cast<double>(snowNs) * 1e-6;
            m_perf.sumIciclesMs += static_cast<double>(iciclesNs) * 1e-6;
            m_perf.sumSleighMs += static_cast<double>(sleighNs) * 1e-6;
            m_perf.sumGiftsMs += static_cast<double>(giftsNs) * 1e-6;
            m_perf.sumLightsMs += static_cast<double>(lightsNs) * 1e-6;
        }

        const int activeCap = effectiveFpsCap();
        const double targetHz = (activeCap > 0) ? static_cast<double>(activeCap) : m_cachedRefreshHz;
        const double expectedMs = 1000.0 / std::max(30.0, targetHz);
        const double slowThreshMs = std::max(24.0, expectedMs * 1.75);
        const double swapSlowThreshMs = std::max(16.0, expectedMs * 1.25);
        const bool isSpike = (hadLastFrame && intervalMs > slowThreshMs) ||
                             (paintMs > 10.0) ||
                             (m_perf.hasLastSwapSample && m_perf.lastSwapMs > swapSlowThreshMs) ||
                             (m_perf.lastSwapEndNs > 0 && gapMs > slowThreshMs) ||
                             triggeredByWatchdog;
        if (isSpike) {
            ++m_perf.slowFrames;
            if (m_perf.lastSpikeLogNs == 0 || (paintEndNs - m_perf.lastSpikeLogNs) >= 500'000'000LL) {
                m_perf.lastSpikeLogNs = paintEndNs;
                QScreen *scrObj = activeScreen();
                const QString scr = scrObj ? scrObj->name() : QStringLiteral("screen");
                qWarning().noquote()
                    << QStringLiteral("[linux-snow][perf][SLOW][%1] dt=%2ms (target=%3ms) paint=%4ms prevSwap=%5ms gap=%6ms | "
                                      "flush=%7 sim=%8 up=%9 snow=%10 accum=%11 frost=%12 tree=%13 man=%14 ice=%15 sleigh=%16 gifts=%17 lights=%18 | "
                                      "wdog=%19 rapidSwap=%20 flakes=%21 surfs=%22 comp=%23")
                           .arg(scr,
                                QString::number(intervalMs, 'f', 2),
                                QString::number(expectedMs, 'f', 1),
                                QString::number(paintMs, 'f', 2),
                                QString::number(m_perf.lastSwapMs, 'f', 2),
                                QString::number(gapMs, 'f', 2),
                                QString::number(static_cast<double>(flushNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(simNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(uploadNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(snowNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(accumNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(frostNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(treeNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(snowmanNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(iciclesNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(sleighNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(giftsNs) * 1e-6, 'f', 2),
                                QString::number(static_cast<double>(lightsNs) * 1e-6, 'f', 2),
                                QString::number(triggeredByWatchdog ? 1 : 0),
                                QString::number(m_rapidSwapStreak),
                                QString::number(m_simulation.effectiveFlakeCount()),
                                QString::number(m_simulation.surfaces().size()),
                                QString::number(m_useComputePath ? 1 : 0));
            }
        }

        const qint64 winNs = paintEndNs - m_perf.windowStartNs;
        if (winNs >= 2'000'000'000LL && m_perf.frames > 0) {
            const double invN = 1.0 / static_cast<double>(m_perf.frames);
            const double fps = static_cast<double>(m_perf.frames) / (static_cast<double>(winNs) * 1e-9);
            const double avgInt = (m_perf.intervalFrames > 0)
                                      ? (m_perf.sumIntervalMs / static_cast<double>(m_perf.intervalFrames))
                                      : 0.0;
            const double avgPaint = m_perf.sumPaintMs * invN;
            const double avgSwap = m_perf.sumSwapMs * invN;
            const double avgGap = m_perf.sumGapMs * invN;
            const double avgGpu = (m_perf.gpuSamples > 0)
                                      ? (m_perf.sumGpuMs / static_cast<double>(m_perf.gpuSamples))
                                      : -1.0;

            QString capDesc = QStringLiteral("none");
            if (activeCap > 0) {
                if (m_targetFpsCap > 0 && (m_config.maxFps <= 0 || m_targetFpsCap <= m_config.maxFps)) {
                    capDesc = QStringLiteral("%1/pwr").arg(m_targetFpsCap);
                } else {
                    capDesc = QStringLiteral("%1/cfg").arg(m_config.maxFps);
                }
            }

            const std::array<std::pair<const char *, double>, 12> passes = {{
                {"flush", m_perf.sumFlushMs * invN},
                {"sync", m_perf.sumSyncMs * invN},
                {"sim", m_perf.sumSimMs * invN},
                {"upload", m_perf.sumUploadMs * invN},
                {"frost", m_perf.sumFrostMs * invN},
                {"tree", m_perf.sumTreeMs * invN},
                {"snowman", m_perf.sumSnowmanMs * invN},
                {"accum", m_perf.sumAccumMs * invN},
                {"snow", m_perf.sumSnowMs * invN},
                {"icicles", m_perf.sumIciclesMs * invN},
                {"sleigh", m_perf.sumSleighMs * invN},
                {"lights", m_perf.sumLightsMs * invN},
            }};
            const char *topName = "gifts";
            double topVal = m_perf.sumGiftsMs * invN;
            for (const auto &[name, val] : passes) {
                if (val > topVal) {
                    topName = name;
                    topVal = val;
                }
            }

            QScreen *scrObj = activeScreen();
            const QString scr = scrObj ? scrObj->name() : QStringLiteral("screen");
            const QString gpuStr = (avgGpu >= 0.0)
                                       ? QStringLiteral("%1/%2ms").arg(QString::number(avgGpu, 'f', 2),
                                                                       QString::number(m_perf.maxGpuMs, 'f', 2))
                                       : QStringLiteral("n/a");
            qInfo().noquote()
                << QStringLiteral("[linux-snow][perf][%1] %2fps (hz=%3 cap=%4 pace=%5 dt=%6/%7/%8ms slow=%9 wdog=%10) | "
                                  "paint=%11/%12ms gpu=%13 swap=%14/%15ms gap=%16/%17ms | "
                                  "flush=%18 sim=%19 up=%20 snow=%21 accum=%22 frost=%23 tree=%24 man=%25 ice=%26 sleigh=%27 gifts=%28 lights=%29 | "
                                  "top=%30(%31ms) flakes=%32 surfs=%33 comp=%34")
                       .arg(scr,
                            QString::number(fps, 'f', 1),
                            QString::number(m_cachedRefreshHz, 'f', 0),
                            capDesc,
                            QString::fromLatin1(m_perfPaceMode),
                            QString::number(m_perf.minIntervalMs, 'f', 2),
                            QString::number(avgInt, 'f', 2),
                            QString::number(m_perf.maxIntervalMs, 'f', 2),
                            QString::number(m_perf.slowFrames),
                            QString::number(m_perf.watchdogFrames),
                            QString::number(avgPaint, 'f', 2),
                            QString::number(m_perf.maxPaintMs, 'f', 2),
                            gpuStr,
                            QString::number(avgSwap, 'f', 2),
                            QString::number(m_perf.maxSwapMs, 'f', 2),
                            QString::number(avgGap, 'f', 2),
                            QString::number(m_perf.maxGapMs, 'f', 2),
                            QString::number(m_perf.sumFlushMs * invN, 'f', 2),
                            QString::number(m_perf.sumSimMs * invN, 'f', 2),
                            QString::number(m_perf.sumUploadMs * invN, 'f', 2),
                            QString::number(m_perf.sumSnowMs * invN, 'f', 2),
                            QString::number(m_perf.sumAccumMs * invN, 'f', 2),
                            QString::number(m_perf.sumFrostMs * invN, 'f', 2),
                            QString::number(m_perf.sumTreeMs * invN, 'f', 2),
                            QString::number(m_perf.sumSnowmanMs * invN, 'f', 2),
                            QString::number(m_perf.sumIciclesMs * invN, 'f', 2),
                            QString::number(m_perf.sumSleighMs * invN, 'f', 2),
                            QString::number(m_perf.sumGiftsMs * invN, 'f', 2),
                            QString::number(m_perf.sumLightsMs * invN, 'f', 2),
                            QString::fromLatin1(topName),
                            QString::number(topVal, 'f', 2),
                            QString::number(m_simulation.effectiveFlakeCount()),
                            QString::number(m_simulation.surfaces().size()),
                            QString::number(m_useComputePath ? 1 : 0));

            const QString uiSummary =
                QStringLiteral("%1: %2 fps (hz %3, cap %4, %5) | dt %6..%7ms | CPU %8ms | GPU %9 | swap %10ms | top: %11 %12ms | spikes %13")
                    .arg(scr,
                         QString::number(fps, 'f', 1),
                         QString::number(m_cachedRefreshHz, 'f', 0),
                         capDesc,
                         QString::fromLatin1(m_perfPaceMode),
                         QString::number(m_perf.minIntervalMs, 'f', 1),
                         QString::number(m_perf.maxIntervalMs, 'f', 1),
                         QString::number(avgPaint, 'f', 2),
                         (avgGpu >= 0.0) ? (QString::number(avgGpu, 'f', 2) + QStringLiteral("ms")) : QStringLiteral("n/a"),
                         QString::number(avgSwap, 'f', 2),
                         QString::fromLatin1(topName),
                         QString::number(topVal, 'f', 2),
                         QString::number(m_perf.slowFrames));
            m_lastPerfSummary = uiSummary;
            Q_EMIT perfStatsUpdated(scr, uiSummary);

            const bool capAboveRefresh =
                !m_config.vsyncEnabled && activeCap > 0 &&
                (static_cast<double>(activeCap) > m_cachedRefreshHz + 1.5);
            const bool swapStalling = (m_perf.maxSwapMs > 20.0);
            if (capAboveRefresh || swapStalling) {
                const int recHz = std::clamp(static_cast<int>(std::lround(m_cachedRefreshHz)), 30, 240);
                QString reason;
                if (capAboveRefresh && swapStalling) {
                    reason = QStringLiteral("%1: FPS cap (%2) exceeds %3 Hz with VSync off and swapBuffers stalled up to %4 ms.")
                                 .arg(scr).arg(activeCap).arg(recHz).arg(QString::number(m_perf.maxSwapMs, 'f', 1));
                } else if (capAboveRefresh) {
                    reason = QStringLiteral("%1: FPS cap (%2) exceeds reported %3 Hz display rate while VSync is off.")
                                 .arg(scr).arg(activeCap).arg(recHz);
                } else {
                    reason = QStringLiteral("%1: compositor swapBuffers stalled up to %2 ms (enable VSync or match %3 Hz).")
                                 .arg(scr, QString::number(m_perf.maxSwapMs, 'f', 1)).arg(recHz);
                }
                Q_EMIT perfHealthChanged(scr, true, reason, recHz);
            } else {
                Q_EMIT perfHealthChanged(scr, false, QString(), 0);
            }

            const qint64 keepSwapEnd = m_perf.lastSwapEndNs;
            const double keepSwapMs = m_perf.lastSwapMs;
            const bool keepHasSwap = m_perf.hasLastSwapSample;
            const qint64 keepSpikeLog = m_perf.lastSpikeLogNs;
            m_perf = PerfCounters{};
            m_perf.windowStartNs = paintEndNs;
            m_perf.lastSwapEndNs = keepSwapEnd;
            m_perf.lastSwapMs = keepSwapMs;
            m_perf.hasLastSwapSample = keepHasSwap;
            m_perf.lastSpikeLogNs = keepSpikeLog;
        }
    }

    if (!m_paused && !m_suppressed) {
        const int fpsCap = effectiveFpsCap();
        const bool subRefreshCapActive =
            (fpsCap > 0) && (!m_config.vsyncEnabled || static_cast<double>(fpsCap) < m_cachedRefreshHz - 1.5);
        const int fallbackMs =
            subRefreshCapActive
                ? std::max(40, 1000 / fpsCap + 80)
                : (m_config.vsyncEnabled
                       ? std::clamp(static_cast<int>(std::ceil(10000.0 / m_cachedRefreshHz)), 150, 250)
                       : std::clamp(static_cast<int>(std::ceil(3000.0 / m_cachedRefreshHz)), 40, 250));
        m_frameWatchdog.start(fallbackMs);
    }
}

void OverlayWindow::destroyGLResources()
{
    if (!m_glInitialized && !m_glFunctionsReady) {
        return;
    }
    const bool hasContext = context() && context()->isValid();
    const bool wasCurrent = hasContext && QOpenGLContext::currentContext() == context();
    bool current = false;
    if (hasContext) {
        if (!wasCurrent) {
            makeCurrent();
        }
        current = (QOpenGLContext::currentContext() == context());
    }
    const bool canDelete = current && m_glFunctionsReady;

    if (canDelete) {
        if (m_snowTex) { glDeleteTextures(1, &m_snowTex); m_snowTex = 0; }
        m_snowLayerCount = 0;
        if (m_lightsTex) { glDeleteTextures(1, &m_lightsTex); m_lightsTex = 0; }
        if (m_sleighTex) { glDeleteTextures(1, &m_sleighTex); m_sleighTex = 0; }
        if (m_treeTex) { glDeleteTextures(1, &m_treeTex); m_treeTex = 0; }
        if (m_treeBakeTex) { glDeleteTextures(1, &m_treeBakeTex); m_treeBakeTex = 0; }
        if (m_lightsWireTex) { glDeleteTextures(1, &m_lightsWireTex); m_lightsWireTex = 0; }
        if (m_heightTex) {
            glDeleteTextures(1, &m_heightTex);
            m_heightTex = 0;
        }
        if (m_computeHeightTex) {
            glDeleteTextures(1, &m_computeHeightTex);
            m_computeHeightTex = 0;
        }
        if (m_computeBackend) {
            m_computeBackend->readbackToSimulation(m_simulation);
            m_computeBackend->destroy();
            m_computeBackend.reset();
        }
        for (int i = 0; i < kVboRingSize; ++i) {
            const size_t idx = static_cast<size_t>(i);
            if (m_instanceVbos[idx]) { glDeleteBuffers(1, &m_instanceVbos[idx]); m_instanceVbos[idx] = 0; }
            if (m_snowVaos[idx]) { glDeleteVertexArrays(1, &m_snowVaos[idx]); m_snowVaos[idx] = 0; }
        }
        if (m_quadVbo) { glDeleteBuffers(1, &m_quadVbo); m_quadVbo = 0; }
        if (m_clumpVbo) { glDeleteBuffers(1, &m_clumpVbo); m_clumpVbo = 0; }
        if (m_clumpVao) { glDeleteVertexArrays(1, &m_clumpVao); m_clumpVao = 0; }
        if (m_accumInstanceVbo) { glDeleteBuffers(1, &m_accumInstanceVbo); m_accumInstanceVbo = 0; }
        if (m_accumVao) { glDeleteVertexArrays(1, &m_accumVao); m_accumVao = 0; }
        if (m_simpleVao) { glDeleteVertexArrays(1, &m_simpleVao); m_simpleVao = 0; }
        if (m_gpuQueries[0] != 0) {
            glDeleteQueries(kGpuQueryRingSize, m_gpuQueries.data());
            m_gpuQueries.fill(0);
        }
        m_snowProgram.reset();
        m_accumProgram.reset();
        m_spriteProgram.reset();
        m_lightsProgram.reset();
        m_treeProgram.reset();
        m_frostProgram.reset();
        m_iciclesProgram.reset();
        m_giftProgram.reset();
    } else {
        // No usable context/functions (failed init or destroyed context): drop C++ wrappers
        // and zero the handles without issuing GL calls.
        m_snowTex = 0;
        m_lightsTex = 0;
        m_sleighTex = 0;
        m_treeTex = 0;
        m_treeBakeTex = 0;
        m_lightsWireTex = 0;
        m_heightTex = 0;
        m_computeHeightTex = 0;
        m_quadVbo = 0;
        m_clumpVbo = 0;
        m_clumpVao = 0;
        m_accumInstanceVbo = 0;
        m_accumVao = 0;
        m_simpleVao = 0;
        m_snowVaos.fill(0);
        m_instanceVbos.fill(0);
        m_gpuQueries.fill(0);
        m_computeBackend.reset();
        m_snowProgram.reset();
        m_accumProgram.reset();
        m_spriteProgram.reset();
        m_lightsProgram.reset();
        m_treeProgram.reset();
        m_frostProgram.reset();
        m_iciclesProgram.reset();
        m_giftProgram.reset();
    }

    m_snowLayerCount = 0;
    m_treeBaked = false;
    m_lightsWireBaked = false;
    m_staticBakeAttempted = false;
    m_shadersWarmedUp = false;
    m_computeHeightTexWidth = 0;
    m_heightTexWidth = 0;
    m_lastSurfaceLayoutRevision = 0;
    m_lastVisibilityRevision = 0;
    m_uploadedRowRevisions.fill(0);
    m_lastAccumSurfCount = 0;
    for (int i = 0; i < kVboRingSize; ++i) {
        const size_t idx = static_cast<size_t>(i);
        m_instanceVboCapacities[idx] = 0;
        m_uploadedCounts[idx] = 0;
    }
    m_accumInstanceVboCap = 0;
    m_useComputePath = false;
    m_simulation.setComputeMode(false);
    m_gpuQueryActive.fill(false);
    m_gpuQueryWriteIdx = 0;
    m_gpuTimerChecked = false;
    m_gpuTimerSupported = false;
    m_lastCpuWorkMs = 0.0f;
    m_lastGpuWorkMs = 0.0f;
    m_glInitialized = false;
    m_glFunctionsReady = false;

    if (current && !wasCurrent) {
        doneCurrent();
    }
}

void OverlayWindow::abandonComputeBackend(bool readbackSimulation)
{
    if (m_computeBackend) {
        if (readbackSimulation) {
            m_computeBackend->readbackToSimulation(m_simulation);
        }
        m_computeBackend->destroy();
        m_computeBackend.reset();
    }
    if (m_computeHeightTex) {
        glDeleteTextures(1, &m_computeHeightTex);
        m_computeHeightTex = 0;
    }
    m_computeHeightTexWidth = 0;
    m_useComputePath = false;
    m_simulation.setComputeMode(false);
    // Force the CPU accumulation texture to do a full row re-upload: heights/deposits were
    // just reconciled from the GPU, so incremental revision gating would otherwise leave
    // stale rows on screen.
    m_lastSurfaceLayoutRevision = 0;
    m_lastVisibilityRevision = 0;
    m_uploadedRowRevisions.fill(0);
    m_simulation.markAllSurfaceTexturesDirty();
}

void OverlayWindow::syncComputeMode(bool emitAlways)
{
    if (!context() || !context()->isValid()) {
        return;
    }
    const QSurfaceFormat actualFmt = context()->format();
    const bool gl43Capable = (actualFmt.majorVersion() > 4) ||
                             (actualFmt.majorVersion() == 4 && actualFmt.minorVersion() >= 3);
    const bool wantCompute = m_allowComputeShader && m_config.computeShaderEnabled && gl43Capable;
    const bool prevCompute = m_useComputePath;

    if (wantCompute && !m_useComputePath) {
        m_computeBackend = std::make_unique<GpuComputeBackend>();
        if (m_computeBackend->initialize(m_quadVbo)) {
            m_useComputePath = true;
            m_simulation.setComputeMode(true);
        } else {
            m_computeBackend.reset();
        }
    } else if (!wantCompute && m_useComputePath) {
        abandonComputeBackend(true);
    }

    if (emitAlways || prevCompute != m_useComputePath) {
        const char *vendor = reinterpret_cast<const char *>(glGetString(GL_VENDOR));
        const char *renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
        if (renderer) {
            const QString modeTag = m_useComputePath
                                        ? QStringLiteral("GL %1.%2 Compute GPU Sim")
                                              .arg(actualFmt.majorVersion())
                                              .arg(actualFmt.minorVersion())
                                        : QStringLiteral("GL %1.%2 CPU Sim")
                                              .arg(actualFmt.majorVersion())
                                              .arg(actualFmt.minorVersion());
            const QString info = vendor
                                     ? QStringLiteral("%1 (%2) — %3")
                                           .arg(QString::fromUtf8(renderer), QString::fromUtf8(vendor), modeTag)
                                     : QStringLiteral("%1 — %2").arg(QString::fromUtf8(renderer), modeTag);
            qInfo() << "[linux-snow] OpenGL initialized:" << info;
            Q_EMIT rendererIdentified(info);
        }
    }
}
