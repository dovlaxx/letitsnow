#pragma once

#include "AdaptiveQuality.h"
#include "CachedShaderProgram.h"
#include "Config.h"
#include "DBusBridge.h"
#include "FpsCapRamp.h"
#include "GpuComputeBackend.h"
#include "SnowSimulation.h"
#include "Snowball.h"
#include "TextureManager.h"
#include "WeatherCycle.h"
#include "WeatherModifiers.h"

#include <QColor>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLWindow>
#include <QPointF>
#include <QPointer>
#include <QScreen>
#include <QSizeF>
#include <QTimer>
#include <QVector3D>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

class AudioReactiveMonitor;
class GiftHitWindow;
class SnowballCatcherWindow;

// Wave 3: idle-throttled simulation budget.
//
// While the overlay is idle-throttled, accumulate frame dt and only advance the
// simulation once the accumulator reaches ~30 Hz worth of time, stepping with the
// full accumulated dt so SnowSimulation::step()'s dt-correct physics is unchanged.
// When idle throttling turns off, any sub-tick remainder is folded into that
// frame's dt (flushed once) so the simulation resumes without losing time.
// Non-idle calls with an empty accumulator return frameDt untouched.
inline float simBudgetFor(float frameDt, bool idleThrottled, float &accumulator)
{
    constexpr float kIdleSimIntervalSec = 1.0f / 30.0f;
    if (!idleThrottled) {
        const float remainder = accumulator;
        if (remainder == 0.0f) {
            return frameDt;
        }
        accumulator = 0.0f;
        return frameDt + remainder;
    }
    if (!(frameDt > 0.0f)) {
        return 0.0f;
    }
    accumulator += frameDt;
    if (accumulator < kIdleSimIntervalSec) {
        return 0.0f;
    }
    const float budget = accumulator;
    accumulator = 0.0f;
    return budget;
}

class OverlayWindow : public QOpenGLWindow, protected QOpenGLFunctions_3_3_Core
{
    Q_OBJECT

public:
    explicit OverlayWindow(QScreen *targetScreen,
                           TextureManager *textureManager,
                           bool allowComputeShader = true);
    ~OverlayWindow() override;

    QScreen *targetScreen() const { return m_targetScreen.data(); }
    SnowSimulation &simulation() { return m_simulation; }
    const SnowSimulation &simulation() const { return m_simulation; }

    void setDBusBridge(DBusBridge *bridge);
    void setAudioReactiveMonitor(const AudioReactiveMonitor *monitor);
    void setKWinButtonLayout(const KWinButtonLayout &layout);
    void applyConfig(const SnowConfig &config);
    // Applies the effective config only when it differs from the last one applied to this
    // overlay (returns false on a cache hit). Used by AppController to avoid duplicate
    // applyConfig work on config changes and monitor hotplug.
    bool applyEffectiveConfig(const SnowConfig &config);
    void setPowerProfile(float densityScale, int fpsCap);
    void setIdleThrottleActive(bool active);
    void setRealWeatherModifiers(const WeatherModifiers &modifiers);
    void setNightBrightness(float brightness);
    void setFocusDimmed(bool dimmed, float targetFactor);
    void setAccentColor(const QColor &color);
    QString telemetrySnapshot() const;
    void setPaused(bool paused);
    void setSuppressed(bool suppressed);
    void triggerGust();

    void setCursorGlobal(const QPointF &globalPos);
    void setWindowsGlobal(const QVector<WindowSurfaceInfo> &windows);
    void setDocksGlobal(const QVector<QRectF> &docks);
    void setSleighFlight(const SleighFlightSpec &flight);
    void clearAccumulation();
    void syncAccumulationForSave();
    void reloadTextures();
    void setSnowballArmed(bool armed);
    // Multi-monitor catcher targeting: only the overlay whose screen contains the pointer
    // activates its input-blocking catcher while snowball mode is armed.
    void setSnowballPointerPresent(bool present);
    void throwSnowball(const SnowballLaunch &launch);

Q_SIGNALS:
    void rendererIdentified(const QString &rendererInfo);
    void initializationFailed(const QString &reason);
    void perfStatsUpdated(const QString &screenName, const QString &summary);
    void perfHealthChanged(const QString &screenName,
                           bool hasWarning,
                           const QString &hintText,
                           int recommendedHz);
    void snowballGesturePressed(const QPointF &localPos, const QSizeF &viewSize);
    void snowballGestureMoved(const QPointF &localPos);
    void snowballGestureReleased(const QPointF &localPos);
    void snowballGestureCancelled();
    void snowballGestureRightClicked();

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;
    bool event(QEvent *e) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private Q_SLOTS:
    void onFrameSwapped();
    void scheduleNextFrame();
    void onScreenGeometryChanged(const QRect &geometry);

private:
    void bindScreenSignals(QScreen *scr);
    QScreen *activeScreen() const;
    MonitorOverride effectiveMonitorOverride() const;
    bool effectiveBehindWindows() const;
    bool effectiveDrawDecorHere() const;
    void updateAccentFlag();
    void scheduleNextFrameInternal(qint64 nowNs, bool fromSwap);
    void configureLayerShell();
    void recreateLayerSurfaceForLayerChange();
    void ensureGiftHitWindow();
    void ensureSnowballCatcher();
    void updateSnowballCatcher();
    float snowballWindXAt(float localY) const;
    void invalidateStaticBake();
    void bakeStaticOverlayTextures();
    void uploadTextures();
    void uploadAccumulationTexture();
    void drawCpuInstances(const std::vector<SnowInstanceData> &instances,
                          float viewW,
                          float viewH,
                          float minDepth = -10.0f,
                          float maxDepth = 10.0f);
    void drawAccumulationPass(float viewW, float viewH, int surfCount, GLuint heightTex, int heightTexWidth);
    void drawSnowInstancedPass(float viewW,
                               float viewH,
                               int instanceCount,
                               GLuint vao,
                               float minDepth = -10.0f,
                               float maxDepth = 10.0f);
    void drawSleighPass(float viewW, float viewH);
    void drawCornerFrostPass(float viewW, float viewH);
    void drawIciclesPass(float viewW, float viewH);
    void drawGiftDropsPass(float viewW, float viewH, int hoveredGiftIdx);
    void drawAllLightsEdges(float viewW, float viewH, bool drawMonitorEdges = true);
    void drawTreePass(float viewW, float viewH, float windBias);
    void drawSnowmanPass(float viewW, float viewH, float windBias);
    int updateGiftHitWindow();
    float activeBrightness() const;
    int desiredFpsCap() const;
    void updateFpsCapRamp(float dt);
    int effectiveFpsCap() const;
    void syncComputeMode(bool emitAlways = true);
    void abandonComputeBackend(bool readbackSimulation);
    void renderFrameNoVsync();
    void resetPerfStats();
    void reportGlFailure(const QString &reason);
    void destroyGLResources();

    GLuint createTextureFromRgbaImage(const QImage &img, bool repeatHorizontal);
    GLuint createSnowSpriteArray(const QImage &sheet,
                                 int cols,
                                 int rows,
                                 int &outLayerCount,
                                 float &outCellAspect);

    QPointer<QScreen> m_targetScreen;
    QPointer<QScreen> m_observedHzScreen;
    QMetaObject::Connection m_screenGeoConn;
    QMetaObject::Connection m_screenHzConn;
    TextureManager *m_textureManager = nullptr;
    DBusBridge *m_bridge = nullptr;
    const AudioReactiveMonitor *m_audioMonitor = nullptr;
    SnowSimulation m_simulation;
    SnowConfig m_config;
    WeatherCycle m_weatherCycle;
    AdaptiveQualityController m_adaptiveQuality;
    WeatherModifiers m_realWeatherModifiers;
    WeatherModifiers m_weatherModifiers;
    bool m_idleThrottleActive = false;
    float m_idleSimDtAccumSec = 0.0f;
    KWinButtonLayout m_kwinButtonLayout;
    SleighFlightSpec m_sleighFlight;
    GlobalSleighState m_sleigh;
    qint64 m_sleighPauseStartNs = 0;
    float m_sleighPausedAccumSec = 0.0f;

    bool m_allowComputeShader = true;
    bool m_useComputePath = false;
    bool m_computeDirty = false;
    bool m_paused = false;
    bool m_suppressed = false;
    bool m_inPaintGL = false;
    bool m_glInitialized = false;
    bool m_glFunctionsReady = false;
    bool m_glContextFailed = false;
    bool m_glFailureReported = false;
    QMetaObject::Connection m_glContextDestroyConn;
    bool m_texturesDirty = true;
    bool m_firstPaintLogged = false;
    bool m_useCustomAccent = false;
    bool m_hasLastEffectiveConfig = false;
    SnowConfig m_lastEffectiveConfig;
    int m_targetFpsCap = 0; // 0 = native refresh rate
    FpsCapRamp m_fpsCapRamp;
    float m_nightBrightness = 1.0f;
    bool m_focusDimmed = false;
    float m_focusDimTarget = 1.0f;
    float m_focusDimMultiplier = 1.0f;
    float m_activeLightsFade = 0.0f;
    float m_decorPuffCooldown = 0.0f;
    float m_smoothedWindBias = 0.0f;
    QVector3D m_accentRgb{0.24f, 0.68f, 0.96f};
    QTimer m_throttleTimer;
    QTimer m_frameWatchdog;

    QElapsedTimer m_frameTimer;
    qint64 m_lastFrameNs = 0;
    qint64 m_lastSwapNs = 0;
    qint64 m_lastPaintEndNs = 0;
    bool m_lastSwapStalled = false;
    float m_smoothedDt = 0.0f;
    bool m_hasLastFrame = false;
    bool m_hasLastSwap = false;
    int m_rapidSwapStreak = 0;
    qint64 m_noVsyncNextDeadlineNs = 0;
    double m_cachedRefreshHz = 60.0;
    qint64 m_lastRefreshQueryNs = 0;
    double m_recentAvgIntervalMs = 0.0;
    double m_recentLastSwapMs = 0.0;
    QString m_lastPerfSummary;

    // OpenGL 3.3 Core resources
    std::unique_ptr<CachedShaderProgram> m_snowProgram;
    std::unique_ptr<CachedShaderProgram> m_accumProgram;
    std::unique_ptr<CachedShaderProgram> m_spriteProgram;
    std::unique_ptr<CachedShaderProgram> m_lightsProgram;
    std::unique_ptr<CachedShaderProgram> m_treeProgram;
    std::unique_ptr<CachedShaderProgram> m_frostProgram;
    std::unique_ptr<CachedShaderProgram> m_iciclesProgram;
    std::unique_ptr<CachedShaderProgram> m_giftProgram;

    // Optional OpenGL 4.3 Compute backend
    std::unique_ptr<GpuComputeBackend> m_computeBackend;
    std::unique_ptr<GiftHitWindow> m_giftHitWindow;
    std::unique_ptr<SnowballCatcherWindow> m_snowballCatcher;
    bool m_snowballArmed = false;
    bool m_snowballPointerPresent = true;
    // Compute path owns its immutable height texture separately from the CPU streaming texture.
    GLuint m_computeHeightTex = 0;
    int m_computeHeightTexWidth = 0;

    static constexpr int kVboRingSize = 4;
    GLuint m_quadVbo = 0;
    std::array<GLuint, kVboRingSize> m_snowVaos{};
    std::array<GLuint, kVboRingSize> m_instanceVbos{};
    std::array<size_t, kVboRingSize> m_instanceVboCapacities{};
    std::array<int, kVboRingSize> m_uploadedCounts{};
    int m_vboRingIdx = 0;
    int m_lastDrawnRingIdx = 0;
    uint32_t m_lastUploadedCpuRevision = 0;
    GLuint m_clumpVao = 0;
    GLuint m_clumpVbo = 0;
    GLuint m_simpleVao = 0;
    GLuint m_accumVao = 0;
    GLuint m_accumInstanceVbo = 0;
    size_t m_accumInstanceVboCap = 0;
    struct AccumInstanceData {
        float rectX;
        float rectTopY;
        float rectW;
        float rectH;
        float rowV;
        float uOffset;
        float uScale;
        float surfaceWidth;
        float worldXOffset;
        float leftCornerR;
        float rightCornerR;
        float pad;
    };
    std::vector<AccumInstanceData> m_accumInstancesScratch;

    GLuint m_snowTex = 0;
    int m_snowLayerCount = 0;
    float m_snowSpriteAspect = 1.0f;
    bool m_snowUsingCustomTex = false;
    GLuint m_lightsTex = 0;
    GLuint m_sleighTex = 0;
    GLuint m_treeTex = 0;
    GLuint m_treeBakeTex = 0;
    GLuint m_lightsWireTex = 0;
    bool m_treeBaked = false;
    bool m_lightsWireBaked = false;
    bool m_staticBakeAttempted = false;
    bool m_shadersWarmedUp = false;
    GLuint m_heightTex = 0;
    int m_heightTexWidth = 0;
    std::array<uint32_t, SnowSimulation::kMaxSurfaces> m_uploadedRowRevisions{};
    uint32_t m_lastSurfaceLayoutRevision = 0;
    uint32_t m_lastVisibilityRevision = 0;
    qint64 m_lastAccumUploadNs = 0;
    int m_lastAccumSurfCount = 0;
    std::vector<float> m_heightUploadBuffer;

    struct PerfCounters {
        qint64 windowStartNs = 0;
        qint64 lastSpikeLogNs = 0;
        qint64 lastSwapEndNs = 0;
        double lastSwapMs = 0.0;
        bool hasLastSwapSample = false;
        int frames = 0;
        int intervalFrames = 0;
        int slowFrames = 0;
        int watchdogFrames = 0;
        double minIntervalMs = 0.0;
        double sumIntervalMs = 0.0;
        double maxIntervalMs = 0.0;
        double sumPaintMs = 0.0;
        double maxPaintMs = 0.0;
        double sumSwapMs = 0.0;
        double maxSwapMs = 0.0;
        double sumGapMs = 0.0;
        double maxGapMs = 0.0;
        double sumGpuMs = 0.0;
        double maxGpuMs = 0.0;
        int gpuSamples = 0;
        double sumFlushMs = 0.0;
        double sumSyncMs = 0.0;
        double sumSimMs = 0.0;
        double sumUploadMs = 0.0;
        double sumFrostMs = 0.0;
        double sumTreeMs = 0.0;
        double sumSnowmanMs = 0.0;
        double sumAccumMs = 0.0;
        double sumSnowMs = 0.0;
        double sumIciclesMs = 0.0;
        double sumSleighMs = 0.0;
        double sumGiftsMs = 0.0;
        double sumLightsMs = 0.0;
    } m_perf;
    static constexpr int kGpuQueryRingSize = 4;
    std::array<GLuint, kGpuQueryRingSize> m_gpuQueries{};
    std::array<bool, kGpuQueryRingSize> m_gpuQueryActive{};
    int m_gpuQueryWriteIdx = 0;
    bool m_gpuTimerChecked = false;
    bool m_gpuTimerSupported = false;
    float m_lastCpuWorkMs = 0.0f;
    float m_lastGpuWorkMs = 0.0f;
    bool m_perfLastWasWatchdog = false;
    const char *m_perfPaceMode = "vsync";
};
