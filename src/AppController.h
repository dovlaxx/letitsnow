#pragma once

#include "AudioReactiveMonitor.h"
#include "Config.h"
#include "DBusBridge.h"
#include "IdleMonitor.h"
#include "OverlayWindow.h"
#include "SettingsDialog.h"
#include "Snowball.h"
#include "TextureManager.h"
#include "TrayController.h"
#include "WeatherModifiers.h"
#include "WeatherService.h"
#include "WlrootsBridge.h"

#include <QColor>
#include <QElapsedTimer>
#include <QEvent>
#include <QFileSystemWatcher>
#include <QList>
#include <QMap>
#include <QObject>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QTimer>
#include <QVariantMap>
#include <QVector>
#include <functional>
#include <memory>
#include <vector>

class QDBusInterface;
class QDBusServiceWatcher;

class AppController : public QObject
{
    Q_OBJECT
    friend class TestAppController;

public:
    explicit AppController(QObject *parent = nullptr);
    ~AppController() override;

    void start(bool startPaused = false,
               bool openSettingsOnStart = false,
               int computeCliOverride = -1,
               const QString &initialPreset = QString(),
               bool perfDebugCliOverride = false);
    QString buildDiagnosticsReport() const;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private Q_SLOTS:
    void onScreenAdded(QScreen *screen);
    void onScreenRemoved(QScreen *screen);
    void onTogglePause();
    void setManualPaused(bool paused);
    void onScreenLockChanged(bool locked);
    void onPrepareForSleep(bool start);
    void onSessionLocked(const QString &sessionId);
    void onSessionUnlocked(const QString &sessionId);
    void onActiveWindowRectChanged(const QString &resourceClass, bool isFullScreen, const QRectF &rect);
    void onFullscreenWindowsChanged(const QVector<QRectF> &rects);
    void onUPowerPropertiesChanged(const QString &iface, const QVariantMap &changed, const QStringList &invalidated);
    void onPowerProfilesChanged(const QString &iface, const QVariantMap &changed, const QStringList &invalidated);
    void onGameModePropertiesChanged(const QString &iface, const QVariantMap &changed, const QStringList &invalidated);
    void onNightLightPropertiesChanged(const QString &iface, const QVariantMap &changed, const QStringList &invalidated);
    void onPaletteChanged();
    void onOpenSettings();
    void onClearSnow();
    void onClearSavedSnow();
    void onTriggerReindeer();
    void onTriggerGust();
    void onPresetRequested(const QString &name);
    void onCustomPresetSelected(const QString &name);
    void onReloadAssets();
    void onReloadConfigFromDisk();
    void onConfigChanged(const SnowConfig &newConfig);
    void scheduleConfigSave();
    void saveConfigNow();
    void onStartSleighFlight();
    void onFinishSleighFlight();
    void setSnowballArmed(bool armed);

private:
    void syncSnowballConfigToController();
    void advanceSnowballArmClock();
    void updateSnowballCatcherTarget();
    void applyWeatherPresetMerged(const SnowConfig &preset);
    QString applyPresetByName(const QString &name);
    SnowConfig effectiveOverlayConfig() const;
    void createOverlayForScreen(QScreen *screen);
    void setupFileWatchers();
    void setupPowerAndGameModeMonitors();
    void setupLogindMonitors();
    void configureWeatherService();
    void applyRealWeatherToOverlays();
    void setupKWinServiceWatcher();
    void ensureKWinBridgeLoaded();
    void loadRuntimeKWinScriptAttempt();
    void startLoadedKWinScript(int scriptId);
    void unloadDynamicKWinBridge();
    void applyPowerProfileToOverlays();
    void evaluateMediaAutoPause();
    bool isFullscreenCoveredForScreen(const QRectF &screenGeo) const;
    bool isOverlaySuppressed(const OverlayWindow *overlay) const;
    bool isPausedByLockOrSuspend() const;
    bool isSeasonallySuppressed() const;
    void syncScheduleTimer();
    void updateNightLightBrightness();
    QColor currentAccentColor() const;
    void updateEffectivePauseState();
    void updateAudioMonitorState();
    void scheduleNextSleighFlight(int delayMs = -1);
    bool isClassExcluded(const QString &resourceClass) const;
    void rebuildExcludedRegexCache();
    bool isClassDimmed(const QString &resourceClass) const;
    void rebuildDimmedRegexCache();
    void updateActiveWindowDimming();
    void restorePersistedAccumulationForOverlay(OverlayWindow *overlay);
    void savePersistedAccumulation();
    QJsonObject persistedStateForOverlay(const OverlayWindow *overlay) const;
    QRectF virtualDesktopBounds() const;
    QString formatAssetsStatus() const;
    QString formatPowerStatus() const;
    QString formatPerfStatsText() const;
    QString formatPerfHealthText(bool &outWarn, int &outRecommendedHz) const;
    void reloadKWinButtonLayout();

    SnowConfig m_config;
    KWinButtonLayout m_kwinButtonLayout;
    TextureManager m_textures;
    DBusBridge m_dbusBridge;
    WlrootsBridge m_wlrootsBridge;
    IdleMonitor m_idleMonitor;
    AudioReactiveMonitor m_audioMonitor;
    WeatherService m_weatherService;
    WeatherModifiers m_realWeatherModifiers;
    TrayController m_tray;
    std::unique_ptr<SettingsDialog> m_settingsDialog;

    std::vector<std::unique_ptr<OverlayWindow>> m_overlays;
    int m_computeCliOverride = -1; // -1 = follow config, 0 = force off, 1 = force on
    bool m_perfDebugCliOverride = false;
    QMap<QString, QString> m_perfStatsByScreen;
    struct PerfHealthEntry {
        QString text;
        int recommendedHz = 0;
    };
    QMap<QString, PerfHealthEntry> m_perfHealthByScreen;
    bool m_manualPaused = false;
    bool m_effectivePaused = false;
    bool m_glFailureNotified = false;
    bool m_screenLocked = false;
    bool m_systemSuspended = false;
    bool m_sessionLocked = false;
    bool m_autoPausedByMedia = false;
    bool m_gameModeActive = false;
    bool m_userIdle = false;
    QString m_activeWindowClass;
    bool m_activeWindowFullScreen = false;
    QRectF m_activeWindowRect;
    QVector<QRectF> m_fullscreenWindowRects;
    QList<QRegularExpression> m_excludedRegexes;
    QList<QRegularExpression> m_dimmedRegexes;

    bool m_onBattery = false;
    QString m_powerProfile = QStringLiteral("balanced");
    bool m_nightLightRunning = false;
    uint m_nightLightTemp = 6500;
    float m_nightBrightness = 1.0f;
    QString m_gpuRendererInfo = QStringLiteral("Detecting...");

    QFileSystemWatcher m_fileWatcher;
    QTimer m_assetsReloadDebounce;
    QTimer m_configReloadDebounce;
    QTimer m_scheduleTimer;
    QElapsedTimer m_lastSelfSaveTimer;
    QTimer m_configSaveTimer;
    bool m_configSaveFailedNotified = false;
    QTimer m_accumulationSaveTimer;
    QJsonObject m_persistedStateCache;
    bool m_persistedStateLoaded = false;
    QSet<const OverlayWindow *> m_persistenceRestoreAttempted;
    bool m_dynamicallyLoadedKWinScript = false;
    int m_loadedKWinScriptId = -1;
    QString m_runtimeKWinScriptPath;
    QDBusInterface *m_kwinScriptingInterface = nullptr;
    QDBusServiceWatcher *m_kwinServiceWatcher = nullptr;
    bool m_kwinBridgeLoadInFlight = false;
    int m_kwinLoadAttempt = 0;

    // Test seam for D-Bus service registration failure handling; production
    // uses DBusBridge::registerService() directly.
    std::function<bool()> m_registerServiceOverride;
    bool m_dbusServiceRegistered = false;
    bool m_registerServiceAttempted = false;

    // Global reindeer/sleigh flight state across all monitors (analytical VSync evaluation)
    QTimer m_sleighWaitTimer;
    bool m_sleighLeftToRight = true;
    SleighFlightSpec m_sleighFlight;

    // Armed snowball-throw state machine (tray / D-Bus / global shortcut).
    SnowballArmController m_snowballArm;
    QTimer m_snowballDisarmTimer;
    QElapsedTimer m_snowballArmClock;
    QPointF m_lastCursorGlobal;
    bool m_hasLastCursorGlobal = false;
};
