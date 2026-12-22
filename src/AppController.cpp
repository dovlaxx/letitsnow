#include "AppController.h"
#include "ConfigLimits.h"

#include <QApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>
#include <algorithm>
#include <chrono>
#include <cmath>

namespace {

// Test seam: when set (by tests/TestEnvGuard.h or CTest ENVIRONMENT), AppController
// skips side effects that would escape the test process: D-Bus service
// registration, KWin script loading, wlroots compositor IPC and weather
// network fetches. Pure in-process wiring (signals, overlays, timers) is kept
// so tests exercise the real controller paths.
bool testIsolationRequested()
{
    return qEnvironmentVariableIsSet("LINUX_SNOW_TEST_ISOLATION");
}

constexpr qint64 kMaxAccumulationStateBytes = 2 * 1024 * 1024;
constexpr int kAccumulationSaveIntervalMs = 5 * 60 * 1000;

QString accumulationStateFilePath()
{
    const QString xdgState = qEnvironmentVariable(
        "XDG_STATE_HOME", QDir::homePath() + QStringLiteral("/.local/state"));
    return xdgState + QStringLiteral("/linux-snow/accumulation.json");
}

void cleanupLegacyRuntimeKWinBridgeCache()
{
    const QString cacheBase =
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheBase.isEmpty()) {
        return;
    }
    // Older builds appended "linux-snow" to CacheLocation even though Qt already
    // includes the application name there, leaving a doubled path behind.
    const QString legacyScriptPath =
        cacheBase + QStringLiteral("/linux-snow/kwin-bridge/main.js");
    if (!QFileInfo::exists(legacyScriptPath)) {
        return;
    }
    QFile::remove(legacyScriptPath);
    const QString legacyScriptDir = QFileInfo(legacyScriptPath).absolutePath();
    QDir().rmdir(legacyScriptDir);
    QDir().rmdir(QFileInfo(legacyScriptDir).absolutePath());
}

template <typename Callback>
void readDBusPropertyAsync(QObject *context,
                           const QDBusConnection &bus,
                           const QString &service,
                           const QString &path,
                           const QString &iface,
                           const QString &prop,
                           Callback &&onValue)
{
    if (!bus.isConnected()) {
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(
        service, path, QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
    msg << iface << prop;
    QDBusPendingCall pending = bus.asyncCall(msg, 500);
    auto *watcher = new QDBusPendingCallWatcher(pending, context);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, context,
                     [watcher, fn = std::forward<Callback>(onValue)](QDBusPendingCallWatcher *) {
                         watcher->deleteLater();
                         QDBusPendingReply<QDBusVariant> reply = *watcher;
                         if (!reply.isError()) {
                             fn(reply.value().variant());
                         }
                     });
}

} // namespace

AppController::AppController(QObject *parent)
    : QObject(parent)
    , m_config(SnowConfig::load())
    , m_dbusBridge(this)
    , m_wlrootsBridge(this)
    , m_idleMonitor(this)
    , m_weatherService(this)
    , m_tray(this)
{
    m_kwinButtonLayout = loadKWinButtonLayout();
    rebuildExcludedRegexCache();
    rebuildDimmedRegexCache();
    m_scheduleTimer.setInterval(60000);
    connect(&m_scheduleTimer, &QTimer::timeout, this, &AppController::updateEffectivePauseState);
    // Real weather is strictly opt-in: WeatherService::configure()/start() performs no network
    // activity unless weatherSyncEnabled (and, for IP lookup, weatherAutoLocate) is true.
    connect(&m_weatherService, &WeatherService::readingUpdated, this,
            [this](const WeatherReading &) { applyRealWeatherToOverlays(); });
    connect(&m_weatherService, &WeatherService::statusChanged, this,
            [this](const QString &status) {
                if (m_settingsDialog) {
                    m_settingsDialog->setWeatherStatusText(status);
                }
            });
    m_snowballDisarmTimer.setSingleShot(true);
    m_snowballDisarmTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_snowballDisarmTimer, &QTimer::timeout, this, [this]() {
        setSnowballArmed(false);
    });
    // Debounced config persistence: Settings emits configChanged on every slider
    // tick; coalesce rapid changes into one disk write shortly after the last edit.
    m_configSaveTimer.setSingleShot(true);
    connect(&m_configSaveTimer, &QTimer::timeout, this, [this]() { saveConfigNow(); });
    m_accumulationSaveTimer.setInterval(kAccumulationSaveIntervalMs);
    connect(&m_accumulationSaveTimer, &QTimer::timeout, this,
            [this]() { savePersistedAccumulation(); });
}

void AppController::syncSnowballConfigToController()
{
    SnowballGestureConfig cfg;
    cfg.enabled = m_config.snowballEnabled;
    cfg.snowballScale = m_config.snowballScale;
    cfg.throwSpeed = m_config.snowballThrowSpeed;
    cfg.cooldownMs = static_cast<float>(m_config.snowballCooldownMs);
    cfg.armTimeoutSec = static_cast<float>(m_config.snowballArmTimeoutSec);
    m_snowballArm.setConfig(cfg);
    if (!m_config.snowballEnabled) {
        setSnowballArmed(false);
    } else if (m_snowballArm.isArmed()) {
        m_snowballDisarmTimer.start(
            std::clamp(m_config.snowballArmTimeoutSec,
                       config_limits::kSnowballArmTimeoutSecMin,
                       config_limits::kSnowballArmTimeoutSecMax) *
            1000);
    }
    m_tray.setSnowballState(m_config.snowballEnabled, m_snowballArm.isArmed());
}

void AppController::advanceSnowballArmClock()
{
    if (!m_snowballArmClock.isValid()) {
        m_snowballArmClock.start();
        return;
    }
    const qint64 elapsedNs = m_snowballArmClock.nsecsElapsed();
    m_snowballArmClock.restart();
    const bool wasArmed = m_snowballArm.isArmed();
    m_snowballArm.update(std::min(1.0f, static_cast<float>(elapsedNs) * 1e-9f));
    if (wasArmed && !m_snowballArm.isArmed()) {
        m_snowballDisarmTimer.stop();
        for (auto &overlay : m_overlays) {
            overlay->setSnowballArmed(false);
        }
        m_tray.setSnowballState(m_config.snowballEnabled, false);
    }
}

void AppController::setSnowballArmed(bool armed)
{
    if (!m_config.snowballEnabled) {
        armed = false;
    }
    if (armed) {
        if (!m_snowballArm.arm()) {
            armed = false;
        }
        if (armed) {
            m_snowballArmClock.restart();
            m_snowballDisarmTimer.start(
                std::clamp(m_config.snowballArmTimeoutSec,
                           config_limits::kSnowballArmTimeoutSecMin,
                           config_limits::kSnowballArmTimeoutSecMax) *
                1000);
        } else {
            m_snowballDisarmTimer.stop();
        }
    } else {
        m_snowballArm.disarm();
        m_snowballDisarmTimer.stop();
    }
    const bool state = m_snowballArm.isArmed();
    if (state) {
        // Resolve the pointer monitor before arming so only one overlay activates its
        // input-blocking catcher.
        updateSnowballCatcherTarget();
    }
    for (auto &overlay : m_overlays) {
        overlay->setSnowballArmed(state);
    }
    if (!state) {
        updateSnowballCatcherTarget();
    }
    m_tray.setSnowballState(m_config.snowballEnabled, state);
}

void AppController::updateSnowballCatcherTarget()
{
    if (m_overlays.empty()) {
        return;
    }
    if (!m_hasLastCursorGlobal) {
        // No cursor sample yet: default to the primary monitor so input is never blocked
        // on every output simultaneously.
        QScreen *primary = QGuiApplication::primaryScreen();
        for (auto &overlay : m_overlays) {
            overlay->setSnowballPointerPresent(primary && overlay->targetScreen() == primary);
        }
        return;
    }
    for (auto &overlay : m_overlays) {
        QScreen *scr = overlay->targetScreen();
        const bool contains = scr && QRectF(scr->geometry()).contains(m_lastCursorGlobal);
        overlay->setSnowballPointerPresent(contains);
    }
}

void AppController::configureWeatherService()
{
    m_weatherService.configure(m_config.weatherSyncEnabled, m_config.weatherAutoLocate,
                               m_config.weatherLatitude, m_config.weatherLongitude,
                               m_config.weatherSyncIntervalMin);
    applyRealWeatherToOverlays();
    if (m_settingsDialog) {
        m_settingsDialog->setWeatherStatusText(m_weatherService.statusText());
    }
}

void AppController::applyRealWeatherToOverlays()
{
    WeatherModifiers mods;
    QStringList statusTags;
    if (m_config.weatherCycleEnabled) {
        statusTags << QStringLiteral("Dynamic Weather");
    }
    if (m_config.weatherSyncEnabled) {
        const WeatherReading reading = m_weatherService.lastReading();
        const WeatherMultipliers mapped =
            mapWeatherToMultipliers(reading, m_config.weatherInfluence);
        mods.densityScale = mapped.densityScale;
        mods.windScale = mapped.windScale;
        mods.accumScale = mapped.accumulationScale;
        if (reading.valid) {
            statusTags << QStringLiteral("Live %1 mm/h").arg(
                QString::number(reading.snowfallMmPerHour, 'f', 1));
        }
    }
    m_tray.setStatusSummary(statusTags.join(QStringLiteral(", ")));
    m_realWeatherModifiers = clampWeatherModifiers(mods);
    for (auto &overlay : m_overlays) {
        overlay->setRealWeatherModifiers(m_realWeatherModifiers);
    }
}

AppController::~AppController()
{
    // Flush any debounced config save so a pending edit is never lost on exit.
    if (m_configSaveTimer.isActive()) {
        saveConfigNow();
    }
    // Snapshot accumulated snow BEFORE m_overlays.clear(): the parked-buffer flush on window
    // vanish must never dump persisted window snow to the taskbar.
    m_accumulationSaveTimer.stop();
    savePersistedAccumulation();
    unloadDynamicKWinBridge();
    m_overlays.clear();
}

void AppController::start(bool startPaused,
                          bool openSettingsOnStart,
                          int computeCliOverride,
                          const QString &initialPreset,
                          bool perfDebugCliOverride)
{
    m_computeCliOverride = computeCliOverride;
    m_perfDebugCliOverride = perfDebugCliOverride;
    m_manualPaused = startPaused;
    m_tray.setPaused(m_manualPaused);
    cleanupLegacyRuntimeKWinBridgeCache();
    if (!initialPreset.isEmpty()) {
        SnowConfig resolved;
        bool isBuiltIn = false;
        if (SnowConfig::resolvePreset(initialPreset, resolved, &isBuiltIn)) {
            if (isBuiltIn) {
                m_config = SnowConfig::mergeWeatherPreset(resolved, m_config);
            } else {
                QJsonObject presetJson;
                if (SnowConfig::loadCustomPresetJson(initialPreset, &presetJson)) {
                    m_config = SnowConfig::overlayCustomPresetJson(m_config, presetJson);
                }
            }
            m_config.clamp();
            m_config.save();
            rebuildExcludedRegexCache();
            rebuildDimmedRegexCache();
        }
    }
    m_dbusBridge.setTelemetryProvider([this]() {
        if (m_overlays.empty()) {
            return QStringLiteral("No active overlay windows.");
        }
        QStringList parts;
        parts.reserve(static_cast<int>(m_overlays.size()));
        for (const auto &overlay : m_overlays) {
            parts.push_back(overlay->telemetrySnapshot());
        }
        return parts.join(QStringLiteral("\n"));
    });
    m_dbusBridge.setDiagnosticsProvider([this]() { return buildDiagnosticsReport(); });
    m_dbusBridge.setPresetHandler([this](const QString &name) { return applyPresetByName(name); });
    if (!testIsolationRequested() || m_registerServiceOverride) {
        m_registerServiceAttempted = true;
        const bool registered =
            m_registerServiceOverride ? m_registerServiceOverride() : m_dbusBridge.registerService();
        m_dbusServiceRegistered = registered;
        if (!registered) {
            qWarning().noquote()
                << "[linux-snow] D-Bus service registration failed; continuing without D-Bus control/KWin telemetry bridge.";
        }
    }

    connect(&m_dbusBridge, &DBusBridge::cursorMoved, this, [this](const QPointF &pos) {
        m_idleMonitor.reportActivity();
        m_lastCursorGlobal = pos;
        m_hasLastCursorGlobal = true;
        for (auto &overlay : m_overlays) {
            overlay->setCursorGlobal(pos);
        }
        updateSnowballCatcherTarget();
    });

    connect(&m_dbusBridge, &DBusBridge::windowsChanged, this, [this](const QVector<WindowSurfaceInfo> &windows) {
        for (auto &overlay : m_overlays) {
            overlay->setWindowsGlobal(windows);
            restorePersistedAccumulationForOverlay(overlay.get());
        }
    });

    connect(&m_dbusBridge, &DBusBridge::docksChanged, this, [this](const QVector<QRectF> &docks) {
        for (auto &overlay : m_overlays) {
            overlay->setDocksGlobal(docks);
        }
    });

    connect(&m_dbusBridge, &DBusBridge::activeWindowRectChanged,
            this, &AppController::onActiveWindowRectChanged);
    connect(&m_dbusBridge, &DBusBridge::fullscreenWindowsChanged,
            this, &AppController::onFullscreenWindowsChanged);

    connect(&m_dbusBridge, &DBusBridge::bridgeConnectedChanged, this, [this](bool connected) {
        if (m_settingsDialog) {
            m_settingsDialog->setKWinBridgeConnected(connected);
        }
    });

    connect(&m_dbusBridge, &DBusBridge::togglePauseRequested, this, &AppController::onTogglePause);
    connect(&m_dbusBridge, &DBusBridge::setPausedRequested, this, &AppController::setManualPaused);
    connect(&m_dbusBridge, &DBusBridge::clearSnowRequested, this, &AppController::onClearSnow);
    connect(&m_dbusBridge, &DBusBridge::triggerReindeerRequested, this, &AppController::onTriggerReindeer);
    connect(&m_dbusBridge, &DBusBridge::triggerGustRequested, this, &AppController::onTriggerGust);
    connect(&m_dbusBridge, &DBusBridge::snowballArmToggleRequested, this, [this]() {
        setSnowballArmed(!m_snowballArm.isArmed());
    });
    connect(&m_dbusBridge, &DBusBridge::snowballArmedSetRequested,
            this, &AppController::setSnowballArmed);
    connect(&m_dbusBridge, &DBusBridge::presetRequested, this, &AppController::onPresetRequested);
    connect(&m_dbusBridge, &DBusBridge::openSettingsRequested, this, &AppController::onOpenSettings);
    connect(&m_dbusBridge, &DBusBridge::quitRequested, qApp, &QCoreApplication::quit);

    connect(&m_wlrootsBridge, &WlrootsBridge::cursorMoved, this, [this](const QPointF &pos) {
        m_idleMonitor.reportActivity();
        m_lastCursorGlobal = pos;
        m_hasLastCursorGlobal = true;
        for (auto &overlay : m_overlays) {
            overlay->setCursorGlobal(pos);
        }
        updateSnowballCatcherTarget();
    });
    connect(&m_wlrootsBridge, &WlrootsBridge::windowsChanged, this, [this](const QVector<WindowSurfaceInfo> &windows) {
        for (auto &overlay : m_overlays) {
            overlay->setWindowsGlobal(windows);
            restorePersistedAccumulationForOverlay(overlay.get());
        }
    });
    connect(&m_wlrootsBridge, &WlrootsBridge::docksChanged, this, [this](const QVector<QRectF> &docks) {
        for (auto &overlay : m_overlays) {
            overlay->setDocksGlobal(docks);
        }
    });
    connect(&m_wlrootsBridge, &WlrootsBridge::activeWindowRectChanged,
            this, &AppController::onActiveWindowRectChanged);
    connect(&m_wlrootsBridge, &WlrootsBridge::bridgeConnectedChanged, this, [this](bool connected) {
        if (m_settingsDialog) {
            m_settingsDialog->setKWinBridgeConnected(connected || m_dbusBridge.hasKWinBridgeTraffic());
        }
    });

    // Pause automatically while KDE session / screen locker is active
    QDBusConnection::sessionBus().connect(
        QStringLiteral("org.freedesktop.ScreenSaver"),
        QStringLiteral("/ScreenSaver"),
        QStringLiteral("org.freedesktop.ScreenSaver"),
        QStringLiteral("ActiveChanged"),
        this,
        SLOT(onScreenLockChanged(bool)));

    connect(&m_idleMonitor, &IdleMonitor::idleChanged, this, [this](bool idle) {
        if (m_userIdle == idle) {
            return;
        }
        m_userIdle = idle;
        applyPowerProfileToOverlays();
    });
    m_idleMonitor.configure(m_config.idleThrottleEnabled, m_config.idleTimeoutSec);

    setupPowerAndGameModeMonitors();
    setupLogindMonitors();
    if (!testIsolationRequested()) {
        setupKWinServiceWatcher();
        ensureKWinBridgeLoaded();
        QDBusConnection bus = QDBusConnection::sessionBus();
        const bool hasKWin = bus.isConnected() && bus.interface() &&
                             bus.interface()->isServiceRegistered(QStringLiteral("org.kde.KWin"));
        if (!hasKWin && m_wlrootsBridge.start()) {
            // start() means "candidate socket found, probe started"; the bridge reports
            // connected via bridgeConnectedChanged once the first async query succeeds.
            qInfo() << "[linux-snow] Compositor IPC bridge probing:" << m_wlrootsBridge.backendName();
        }
    }
    setupFileWatchers();

    // Tray actions
    connect(&m_tray, &TrayController::togglePauseRequested, this, &AppController::onTogglePause);
    connect(&m_tray, &TrayController::openSettingsRequested, this, &AppController::onOpenSettings);
    connect(&m_tray, &TrayController::clearSnowRequested, this, &AppController::onClearSnow);
    connect(&m_tray, &TrayController::clearSavedSnowRequested, this, &AppController::onClearSavedSnow);
    connect(&m_tray, &TrayController::triggerReindeerRequested, this, &AppController::onTriggerReindeer);
    connect(&m_tray, &TrayController::triggerGustRequested, this, &AppController::onTriggerGust);
    connect(&m_tray, &TrayController::snowballArmToggled, this, &AppController::setSnowballArmed);
    connect(&m_tray, &TrayController::reloadAssetsRequested, this, &AppController::onReloadAssets);
    connect(&m_tray, &TrayController::presetSelected, this, &AppController::applyWeatherPresetMerged);
    connect(&m_tray, &TrayController::customPresetSelected,
            this, &AppController::onCustomPresetSelected);
    connect(&m_tray, &TrayController::vsyncToggled, this, [this](bool enabled) {
        if (m_config.vsyncEnabled != enabled) {
            SnowConfig next = m_config;
            next.vsyncEnabled = enabled;
            onConfigChanged(next);
            if (m_settingsDialog) {
                m_settingsDialog->setConfig(m_config);
            }
        }
    });
    connect(&m_tray, &TrayController::perfDebugToggled, this, [this](bool enabled) {
        if (m_config.perfDebugEnabled != enabled) {
            SnowConfig next = m_config;
            next.perfDebugEnabled = enabled;
            onConfigChanged(next);
            if (m_settingsDialog) {
                m_settingsDialog->setConfig(m_config);
            }
        }
    });
    connect(&m_tray, &TrayController::maxFpsSelected, this, [this](int maxFps) {
        if (m_config.maxFps != maxFps) {
            SnowConfig next = m_config;
            next.maxFps = maxFps;
            onConfigChanged(next);
            if (m_settingsDialog) {
                m_settingsDialog->setConfig(m_config);
            }
        }
    });
    connect(&m_tray, &TrayController::quitRequested, qApp, &QCoreApplication::quit);
    m_tray.setCliOverrides(m_perfDebugCliOverride);
    m_tray.syncConfig(m_config);
    m_snowballArmClock.start();
    syncSnowballConfigToController();
    m_tray.setSnowballState(m_config.snowballEnabled, m_snowballArm.isArmed());
    m_tray.show();
    syncScheduleTimer();

    qApp->installEventFilter(this);

    // Multi-monitor setup + hotplugging
    const QList<QScreen *> screens = QGuiApplication::screens();
    for (QScreen *screen : screens) {
        createOverlayForScreen(screen);
    }

    if (!testIsolationRequested()) {
        m_accumulationSaveTimer.start();
        // Restore normally happens right after the first setWindowsGlobal() sync so window
        // surfaces exist to match against. If no window sync ever lands (no bridge / no open
        // windows), restore the taskbar state after a short grace period.
        QTimer::singleShot(2000, this, [this]() {
            for (auto &overlay : m_overlays) {
                restorePersistedAccumulationForOverlay(overlay.get());
            }
        });
    }

    connect(qGuiApp, &QGuiApplication::screenAdded, this, &AppController::onScreenAdded);
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, &AppController::onScreenRemoved);

    // Configure and start real-weather sync only after overlays exist. Calls are asynchronous and
    // strictly opt-in (no network unless weatherSyncEnabled == true; no IP lookup unless
    // weatherAutoLocate == true as well), so startup is never blocked.
    configureWeatherService();
    if (!testIsolationRequested()) {
        m_weatherService.start();
    }

    // Idle-zero analytical sleigh scheduling (single-shot wait/finish timer, no 16ms polling)
    m_sleighWaitTimer.setSingleShot(true);
    connect(&m_sleighWaitTimer, &QTimer::timeout, this, [this]() {
        if (m_sleighFlight.active) {
            onFinishSleighFlight();
        } else {
            onStartSleighFlight();
        }
    });

    updateEffectivePauseState();

    if (m_config.reindeerEnabled && !m_manualPaused && !m_autoPausedByMedia && !m_gameModeActive &&
        !isPausedByLockOrSuspend() && !isSeasonallySuppressed()) {
        scheduleNextSleighFlight(5000);
    }
    updateAudioMonitorState();
    if (openSettingsOnStart) {
        QTimer::singleShot(0, this, &AppController::onOpenSettings);
    }

    QTimer::singleShot(3000, this, [this]() {
        if (!m_dbusBridge.hasKWinBridgeTraffic() && !m_wlrootsBridge.isConnected()) {
            qInfo() << "[linux-snow] KWin 6 bridge not detected yet — run ./kwin-bridge/install.sh "
                       "(or click 'Install / Reload KWin 6 Bridge' in Settings) for mouse swirl & window-top snow.";
        }
    });
}

void AppController::setupKWinServiceWatcher()
{
    if (m_kwinServiceWatcher) {
        return;
    }
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }
    m_kwinServiceWatcher = new QDBusServiceWatcher(
        QStringLiteral("org.kde.KWin"),
        bus,
        QDBusServiceWatcher::WatchForRegistration | QDBusServiceWatcher::WatchForUnregistration,
        this);
    connect(m_kwinServiceWatcher, &QDBusServiceWatcher::serviceRegistered, this,
            [this](const QString &service) {
                if (service != QStringLiteral("org.kde.KWin") || testIsolationRequested()) {
                    return;
                }
                qInfo() << "[linux-snow] KWin D-Bus service registered; re-checking KWin 6 bridge.";
                // KWin can publish the service name slightly before its rendering
                // loop finishes loading configured persistent scripts.
                QTimer::singleShot(250, this, [this]() {
                    if (!testIsolationRequested()) {
                        ensureKWinBridgeLoaded();
                    }
                });
            });
    connect(m_kwinServiceWatcher, &QDBusServiceWatcher::serviceUnregistered, this,
            [this](const QString &service) {
                if (service != QStringLiteral("org.kde.KWin")) {
                    return;
                }
                qInfo() << "[linux-snow] KWin D-Bus service unregistered; runtime KWin bridge will reload when KWin returns.";
                m_dynamicallyLoadedKWinScript = false;
                m_loadedKWinScriptId = -1;
                m_kwinBridgeLoadInFlight = false;
                m_kwinLoadAttempt = 0;
            });
}

void AppController::ensureKWinBridgeLoaded()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || !bus.interface() ||
        !bus.interface()->isServiceRegistered(QStringLiteral("org.kde.KWin"))) {
        return;
    }
    if (m_kwinBridgeLoadInFlight || testIsolationRequested()) {
        return;
    }

    if (!m_kwinScriptingInterface || !m_kwinScriptingInterface->isValid()) {
        if (m_kwinScriptingInterface) {
            m_kwinScriptingInterface->deleteLater();
            m_kwinScriptingInterface = nullptr;
        }
        m_kwinScriptingInterface = new QDBusInterface(
            QStringLiteral("org.kde.KWin"),
            QStringLiteral("/Scripting"),
            QStringLiteral("org.kde.kwin.Scripting"),
            bus,
            this);
        if (!m_kwinScriptingInterface->isValid()) {
            qWarning() << "[linux-snow] KWin org.kde.kwin.Scripting D-Bus interface unavailable.";
            m_kwinScriptingInterface->deleteLater();
            m_kwinScriptingInterface = nullptr;
            return;
        }
    }

    m_kwinBridgeLoadInFlight = true;
    const QString persistentId = QStringLiteral("linux-snow-bridge");
    QDBusPendingCall checkCall = m_kwinScriptingInterface->asyncCall(
        QStringLiteral("isScriptLoaded"), persistentId);
    auto *checkWatcher = new QDBusPendingCallWatcher(checkCall, this);
    connect(checkWatcher, &QDBusPendingCallWatcher::finished, this,
            [this](QDBusPendingCallWatcher *w) {
                w->deleteLater();
                if (!m_kwinScriptingInterface) {
                    m_kwinBridgeLoadInFlight = false;
                    return;
                }
                QDBusPendingReply<bool> reply = *w;
                if (reply.isError()) {
                    qWarning() << "[linux-snow] KWin Scripting.isScriptLoaded failed:"
                               << reply.error().message();
                }
                const bool persistentLoaded = !reply.isError() && reply.value();
                if (persistentLoaded) {
                    m_kwinBridgeLoadInFlight = false;
                    m_kwinLoadAttempt = 0;
                    qInfo() << "[linux-snow] Reusing loaded persistent KWin 6 bridge 'linux-snow-bridge'; skipping runtime script load.";
                    return;
                }

                QFile resFile(QStringLiteral(":/kwin-bridge/main.js"));
                if (!resFile.open(QIODevice::ReadOnly)) {
                    qWarning() << "[linux-snow] Failed to open embedded :/kwin-bridge/main.js.";
                    m_kwinBridgeLoadInFlight = false;
                    return;
                }
                const QByteArray scriptBytes = resFile.readAll();

                const QString cacheBase =
                    QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
                // CacheLocation already ends with the application name (linux-snow).
                const QString scriptDir = cacheBase + QStringLiteral("/kwin-bridge");
                if (!QDir().mkpath(scriptDir)) {
                    qWarning() << "[linux-snow] Failed to create runtime KWin bridge cache directory:"
                               << scriptDir;
                    m_kwinBridgeLoadInFlight = false;
                    return;
                }
                const QString scriptPath = scriptDir + QStringLiteral("/main.js");
                QSaveFile out(scriptPath);
                if (!out.open(QIODevice::WriteOnly) ||
                    out.write(scriptBytes) != scriptBytes.size() ||
                    !out.commit()) {
                    qWarning() << "[linux-snow] Failed to write runtime KWin bridge script:"
                               << scriptPath;
                    m_kwinBridgeLoadInFlight = false;
                    return;
                }
                m_runtimeKWinScriptPath = scriptPath;

                const QString runtimeId = QStringLiteral("linux-snow-runtime");
                QDBusPendingCall unloadCall = m_kwinScriptingInterface->asyncCall(
                    QStringLiteral("unloadScript"), runtimeId);
                auto *unloadWatcher = new QDBusPendingCallWatcher(unloadCall, this);
                connect(unloadWatcher, &QDBusPendingCallWatcher::finished, this,
                        [this](QDBusPendingCallWatcher *uw) {
                            uw->deleteLater();
                            if (!m_kwinScriptingInterface) {
                                m_kwinBridgeLoadInFlight = false;
                                return;
                            }
                            const QDBusMessage unloadReply = uw->reply();
                            if (unloadReply.type() == QDBusMessage::ErrorMessage) {
                                qWarning() << "[linux-snow] KWin Scripting.unloadScript('linux-snow-runtime') failed:"
                                           << unloadReply.errorMessage()
                                           << "- retrying loadScript if the name is still settling.";
                            }
                            // Wait for the unload reply before loading so the plugin
                            // name is free; loadRuntimeKWinScriptAttempt() further
                            // retries when loadScript still returns -1.
                            m_kwinLoadAttempt = 0;
                            loadRuntimeKWinScriptAttempt();
                        });
            });
}

void AppController::loadRuntimeKWinScriptAttempt()
{
    if (!m_kwinScriptingInterface) {
        m_kwinBridgeLoadInFlight = false;
        m_kwinLoadAttempt = 0;
        return;
    }
    const QString runtimeId = QStringLiteral("linux-snow-runtime");
    // Two QString arguments produce the explicit "ss" D-Bus signature expected by
    // org.kde.kwin.Scripting.loadScript(QString path, QString pluginName).
    QDBusPendingCall loadCall = m_kwinScriptingInterface->asyncCall(
        QStringLiteral("loadScript"), m_runtimeKWinScriptPath, runtimeId);
    auto *loadWatcher = new QDBusPendingCallWatcher(loadCall, this);
    connect(loadWatcher, &QDBusPendingCallWatcher::finished, this,
            [this](QDBusPendingCallWatcher *w) {
                w->deleteLater();
                QDBusPendingReply<int> reply = *w;
                const int scriptId = reply.isError() ? -1 : reply.value();
                if (scriptId >= 0) {
                    m_dynamicallyLoadedKWinScript = true;
                    m_loadedKWinScriptId = scriptId;
                    m_kwinBridgeLoadInFlight = false;
                    m_kwinLoadAttempt = 0;
                    startLoadedKWinScript(scriptId);
                    return;
                }
                if (m_kwinLoadAttempt < 2) {
                    ++m_kwinLoadAttempt;
                    qInfo() << "[linux-snow] KWin loadScript returned -1 after unload; retrying ("
                            << m_kwinLoadAttempt << "/2).";
                    QTimer::singleShot(150, this, [this]() { loadRuntimeKWinScriptAttempt(); });
                    return;
                }
                qWarning() << "[linux-snow] Failed to auto-load KWin 6 bridge via D-Bus:"
                           << (reply.isError() ? reply.error().message()
                                               : QStringLiteral("loadScript returned -1"));
                m_kwinBridgeLoadInFlight = false;
                m_kwinLoadAttempt = 0;
            });
}

void AppController::startLoadedKWinScript(int scriptId)
{
    const QString scriptObjPath = QStringLiteral("/Scripting/Script%1").arg(scriptId);
    QDBusConnection bus = QDBusConnection::sessionBus();
    QDBusMessage runMsg = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"),
        scriptObjPath,
        QStringLiteral("org.kde.kwin.Script"),
        QStringLiteral("run"));
    QDBusPendingCall runPending = bus.asyncCall(runMsg, 500);
    auto *runWatcher = new QDBusPendingCallWatcher(runPending, this);
    connect(runWatcher, &QDBusPendingCallWatcher::finished, this,
            [this, bus, scriptObjPath](QDBusPendingCallWatcher *w) {
                w->deleteLater();
                if (w->reply().type() == QDBusMessage::ErrorMessage) {
                    qWarning() << "[linux-snow] KWin Script.run() error on" << scriptObjPath << ":"
                               << w->reply().errorMessage();
                    QDBusMessage startMsg = QDBusMessage::createMethodCall(
                        QStringLiteral("org.kde.KWin"),
                        QStringLiteral("/Scripting"),
                        QStringLiteral("org.kde.kwin.Scripting"),
                        QStringLiteral("start"));
                    QDBusConnection copyBus = bus;
                    copyBus.call(startMsg, QDBus::NoBlock);
                } else {
                    qInfo() << "[linux-snow] Auto-loaded and started KWin 6 bridge script:"
                            << scriptObjPath << m_runtimeKWinScriptPath;
                }
            });
}

void AppController::unloadDynamicKWinBridge()
{
    const bool wasDynamic = m_dynamicallyLoadedKWinScript;
    const int scriptId = m_loadedKWinScriptId;
    m_dynamicallyLoadedKWinScript = false;
    m_loadedKWinScriptId = -1;
    if (wasDynamic) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        if (bus.isConnected()) {
            if (scriptId >= 0) {
                QDBusMessage stopMsg = QDBusMessage::createMethodCall(
                    QStringLiteral("org.kde.KWin"),
                    QStringLiteral("/Scripting/Script%1").arg(scriptId),
                    QStringLiteral("org.kde.kwin.Script"),
                    QStringLiteral("stop"));
                bus.call(stopMsg, QDBus::BlockWithGui, 500);
            }
            QDBusMessage unloadMsg = QDBusMessage::createMethodCall(
                QStringLiteral("org.kde.KWin"),
                QStringLiteral("/Scripting"),
                QStringLiteral("org.kde.kwin.Scripting"),
                QStringLiteral("unloadScript"));
            unloadMsg << QStringLiteral("linux-snow-runtime");
            bus.call(unloadMsg, QDBus::BlockWithGui, 500);
        }
    }
    if (!m_runtimeKWinScriptPath.isEmpty()) {
        QFile::remove(m_runtimeKWinScriptPath);
        // Remove only the kwin-bridge subdirectory (CacheLocation may hold other cache files).
        const QString scriptDir = QFileInfo(m_runtimeKWinScriptPath).absolutePath();
        QDir().rmdir(scriptDir);
        m_runtimeKWinScriptPath.clear();
    }
}

void AppController::setupFileWatchers()
{
    m_assetsReloadDebounce.setSingleShot(true);
    m_assetsReloadDebounce.setInterval(150);
    connect(&m_assetsReloadDebounce, &QTimer::timeout, this, &AppController::onReloadAssets);

    m_configReloadDebounce.setSingleShot(true);
    m_configReloadDebounce.setInterval(150);
    connect(&m_configReloadDebounce, &QTimer::timeout, this, &AppController::onReloadConfigFromDisk);

    const QString cfgPath = SnowConfig::configFilePath();
    const QString cfgDir = QFileInfo(cfgPath).absolutePath();
    QDir().mkpath(cfgDir);
    m_fileWatcher.addPath(cfgDir);
    if (QFileInfo::exists(cfgPath)) {
        m_fileWatcher.addPath(cfgPath);
    }
    const QString kwinrcPath = qEnvironmentVariable("XDG_CONFIG_HOME",
                                                    QDir::homePath() + QStringLiteral("/.config")) +
                               QStringLiteral("/kwinrc");
    if (QFileInfo::exists(kwinrcPath)) {
        m_fileWatcher.addPath(kwinrcPath);
    }

    const QStringList assetDirs = m_textures.allExistingAssetDirs();
    if (!assetDirs.isEmpty()) {
        m_fileWatcher.addPaths(assetDirs);
    }

    connect(&m_fileWatcher, &QFileSystemWatcher::directoryChanged, this, [this, cfgDir](const QString &dir) {
        if (dir == cfgDir) {
            for (const QString &assetDir : m_textures.allExistingAssetDirs()) {
                if (!m_fileWatcher.directories().contains(assetDir)) {
                    m_fileWatcher.addPath(assetDir);
                    m_assetsReloadDebounce.start();
                }
            }
            if (!m_lastSelfSaveTimer.isValid() || m_lastSelfSaveTimer.elapsed() >= 450) {
                m_configReloadDebounce.start();
            }
        } else {
            m_assetsReloadDebounce.start();
        }
    });

    connect(&m_fileWatcher, &QFileSystemWatcher::fileChanged, this, [this, cfgPath, kwinrcPath](const QString &file) {
        if (file == cfgPath) {
            if (!m_lastSelfSaveTimer.isValid() || m_lastSelfSaveTimer.elapsed() >= 450) {
                m_configReloadDebounce.start();
            }
            if (QFileInfo::exists(cfgPath) && !m_fileWatcher.files().contains(cfgPath)) {
                m_fileWatcher.addPath(cfgPath);
            }
        } else if (file == kwinrcPath) {
            reloadKWinButtonLayout();
            if (QFileInfo::exists(kwinrcPath) && !m_fileWatcher.files().contains(kwinrcPath)) {
                m_fileWatcher.addPath(kwinrcPath);
            }
        } else {
            m_assetsReloadDebounce.start();
        }
    });
}

void AppController::setupPowerAndGameModeMonitors()
{
    QDBusConnection sysBus = QDBusConnection::systemBus();
    if (sysBus.isConnected()) {
        readDBusPropertyAsync(
            this,
            sysBus,
            QStringLiteral("org.freedesktop.UPower"),
            QStringLiteral("/org/freedesktop/UPower"),
            QStringLiteral("org.freedesktop.UPower"),
            QStringLiteral("OnBattery"),
            [this](const QVariant &val) {
                if (val.isValid()) {
                    m_onBattery = val.toBool();
                    applyPowerProfileToOverlays();
                }
            });

        readDBusPropertyAsync(
            this,
            sysBus,
            QStringLiteral("net.hadess.PowerProfiles"),
            QStringLiteral("/net/hadess/PowerProfiles"),
            QStringLiteral("net.hadess.PowerProfiles"),
            QStringLiteral("ActiveProfile"),
            [this](const QVariant &val) {
                if (val.isValid()) {
                    m_powerProfile = val.toString();
                    applyPowerProfileToOverlays();
                }
            });

        sysBus.connect(
            QStringLiteral("org.freedesktop.UPower"),
            QStringLiteral("/org/freedesktop/UPower"),
            QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("PropertiesChanged"),
            this,
            SLOT(onUPowerPropertiesChanged(QString, QVariantMap, QStringList)));

        sysBus.connect(
            QStringLiteral("net.hadess.PowerProfiles"),
            QStringLiteral("/net/hadess/PowerProfiles"),
            QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("PropertiesChanged"),
            this,
            SLOT(onPowerProfilesChanged(QString, QVariantMap, QStringList)));
    }

    QDBusConnection sessBus = QDBusConnection::sessionBus();
    if (sessBus.isConnected()) {
        readDBusPropertyAsync(
            this,
            sessBus,
            QStringLiteral("com.feralinteractive.GameMode"),
            QStringLiteral("/com/feralinteractive/GameMode"),
            QStringLiteral("com.feralinteractive.GameMode"),
            QStringLiteral("ClientCount"),
            [this](const QVariant &val) {
                if (val.isValid()) {
                    m_gameModeActive = (val.toInt() > 0);
                    evaluateMediaAutoPause();
                }
            });

        sessBus.connect(
            QStringLiteral("com.feralinteractive.GameMode"),
            QStringLiteral("/com/feralinteractive/GameMode"),
            QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("PropertiesChanged"),
            this,
            SLOT(onGameModePropertiesChanged(QString, QVariantMap, QStringList)));

        readDBusPropertyAsync(
            this,
            sessBus,
            QStringLiteral("org.kde.KWin"),
            QStringLiteral("/org/kde/KWin/NightLight"),
            QStringLiteral("org.kde.KWin.NightLight"),
            QStringLiteral("running"),
            [this](const QVariant &val) {
                if (val.isValid()) {
                    m_nightLightRunning = val.toBool();
                    updateNightLightBrightness();
                }
            });

        readDBusPropertyAsync(
            this,
            sessBus,
            QStringLiteral("org.kde.KWin"),
            QStringLiteral("/org/kde/KWin/NightLight"),
            QStringLiteral("org.kde.KWin.NightLight"),
            QStringLiteral("currentTemperature"),
            [this](const QVariant &val) {
                if (val.isValid()) {
                    m_nightLightTemp = val.toUInt();
                    updateNightLightBrightness();
                }
            });

        sessBus.connect(
            QStringLiteral("org.kde.KWin"),
            QStringLiteral("/org/kde/KWin/NightLight"),
            QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("PropertiesChanged"),
            this,
            SLOT(onNightLightPropertiesChanged(QString, QVariantMap, QStringList)));
    }
}

void AppController::setupLogindMonitors()
{
    // logind is a system bus service; connect-only hooks are harmless when it is absent.
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        return;
    }
    // PrepareForSleep pauses for real suspend regardless of pauseOnScreenLock;
    // session Lock/Unlock share the pauseOnScreenLock gating with ScreenSaver.
    bus.connect(QStringLiteral("org.freedesktop.login1"),
                QStringLiteral("/org/freedesktop/login1"),
                QStringLiteral("org.freedesktop.login1.Manager"),
                QStringLiteral("PrepareForSleep"),
                this,
                SLOT(onPrepareForSleep(bool)));
    bus.connect(QStringLiteral("org.freedesktop.login1"),
                QStringLiteral("/org/freedesktop/login1"),
                QStringLiteral("org.freedesktop.login1.Manager"),
                QStringLiteral("LockSession"),
                this,
                SLOT(onSessionLocked(QString)));
    bus.connect(QStringLiteral("org.freedesktop.login1"),
                QStringLiteral("/org/freedesktop/login1"),
                QStringLiteral("org.freedesktop.login1.Manager"),
                QStringLiteral("UnlockSession"),
                this,
                SLOT(onSessionUnlocked(QString)));
}

void AppController::onUPowerPropertiesChanged(const QString &, const QVariantMap &changed, const QStringList &)
{
    if (changed.contains(QStringLiteral("OnBattery"))) {
        m_onBattery = changed.value(QStringLiteral("OnBattery")).toBool();
        applyPowerProfileToOverlays();
    }
}

void AppController::onPowerProfilesChanged(const QString &, const QVariantMap &changed, const QStringList &)
{
    if (changed.contains(QStringLiteral("ActiveProfile"))) {
        m_powerProfile = changed.value(QStringLiteral("ActiveProfile")).toString();
        applyPowerProfileToOverlays();
    }
}

void AppController::onGameModePropertiesChanged(const QString &, const QVariantMap &changed, const QStringList &)
{
    if (changed.contains(QStringLiteral("ClientCount"))) {
        m_gameModeActive = (changed.value(QStringLiteral("ClientCount")).toInt() > 0);
        evaluateMediaAutoPause();
    }
}

void AppController::onNightLightPropertiesChanged(const QString &, const QVariantMap &changed, const QStringList &)
{
    bool updated = false;
    if (changed.contains(QStringLiteral("running"))) {
        m_nightLightRunning = changed.value(QStringLiteral("running")).toBool();
        updated = true;
    }
    if (changed.contains(QStringLiteral("currentTemperature"))) {
        m_nightLightTemp = changed.value(QStringLiteral("currentTemperature")).toUInt();
        updated = true;
    }
    if (updated) {
        updateNightLightBrightness();
    }
}

void AppController::updateNightLightBrightness()
{
    float brightness = 1.0f;
    if (m_nightLightRunning && m_nightLightTemp < 6200) {
        const float warmFactor = std::clamp(
            (6200.0f - static_cast<float>(m_nightLightTemp)) / 3000.0f, 0.0f, 1.0f);
        brightness = 1.0f - warmFactor * 0.42f;
    }
    m_nightBrightness = brightness;
    for (auto &overlay : m_overlays) {
        overlay->setNightBrightness(m_nightBrightness);
    }
}

QColor AppController::currentAccentColor() const
{
    if (!m_config.accentColorSync) {
        const QColor custom(m_config.customAccentColor);
        if (custom.isValid()) {
            return custom;
        }
    }
    QColor col = QGuiApplication::palette().color(QPalette::Highlight);
    if (!col.isValid()) {
        col = QColor(61, 174, 233);
    }
    return col;
}

void AppController::onPaletteChanged()
{
    const QColor accent = currentAccentColor();
    for (auto &overlay : m_overlays) {
        overlay->setAccentColor(accent);
    }
}

bool AppController::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == qApp && event && event->type() == QEvent::ApplicationPaletteChange) {
        onPaletteChanged();
    }
    return QObject::eventFilter(watched, event);
}

void AppController::onActiveWindowRectChanged(const QString &resourceClass, bool isFullScreen, const QRectF &rect)
{
    const QString prevClass = m_activeWindowClass;
    const bool prevFs = m_activeWindowFullScreen;
    const QRectF prevRect = m_activeWindowRect;

    m_activeWindowClass = resourceClass.trimmed().toLower();
    m_activeWindowFullScreen = isFullScreen;
    m_activeWindowRect = (rect.width() > 0.0 && rect.height() > 0.0) ? rect : QRectF();
    if (prevClass != m_activeWindowClass || prevFs != m_activeWindowFullScreen || prevRect != m_activeWindowRect) {
        m_idleMonitor.reportActivity();
        evaluateMediaAutoPause();
        updateActiveWindowDimming();
        updateEffectivePauseState();
    }
}

void AppController::onFullscreenWindowsChanged(const QVector<QRectF> &rects)
{
    if (m_fullscreenWindowRects == rects) {
        return;
    }
    m_fullscreenWindowRects = rects;
    updateEffectivePauseState();
}

void AppController::rebuildExcludedRegexCache()
{
    m_excludedRegexes.clear();
    const QStringList patterns = m_config.excludedAppClasses.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &rawPat : patterns) {
        const QString pat = rawPat.trimmed().toLower();
        if (!pat.isEmpty()) {
            m_excludedRegexes.push_back(QRegularExpression::fromWildcard(pat, Qt::CaseInsensitive));
        }
    }
}

void AppController::rebuildDimmedRegexCache()
{
    m_dimmedRegexes.clear();
    for (const QString &rawPat : m_config.dimmedAppClasses) {
        const QString pat = rawPat.trimmed().toLower();
        if (!pat.isEmpty()) {
            const QString wildcard = (pat.contains(QLatin1Char('*')) || pat.contains(QLatin1Char('?')))
                                         ? pat
                                         : (QStringLiteral("*") + pat + QStringLiteral("*"));
            m_dimmedRegexes.push_back(QRegularExpression::fromWildcard(wildcard, Qt::CaseInsensitive));
        }
    }
}

bool AppController::isClassDimmed(const QString &resourceClass) const
{
    if (resourceClass.isEmpty()) {
        return false;
    }
    for (const QRegularExpression &rx : m_dimmedRegexes) {
        if (rx.match(resourceClass).hasMatch()) {
            return true;
        }
    }
    return false;
}

void AppController::updateActiveWindowDimming()
{
    const bool dimmed = m_config.activeWindowDimmingEnabled &&
                        !m_autoPausedByMedia &&
                        !m_gameModeActive &&
                        isClassDimmed(m_activeWindowClass);
    for (auto &overlay : m_overlays) {
        overlay->setFocusDimmed(dimmed, m_config.dimmedOverlayBrightness);
    }
}

bool AppController::isClassExcluded(const QString &resourceClass) const
{
    if (resourceClass.isEmpty()) {
        return false;
    }
    for (const QRegularExpression &rx : m_excludedRegexes) {
        if (rx.match(resourceClass).hasMatch()) {
            return true;
        }
    }
    return false;
}

bool AppController::isSeasonallySuppressed() const
{
    return m_config.seasonalScheduleEnabled &&
           !isWithinSeasonWindow(m_config, QDate::currentDate());
}

void AppController::syncScheduleTimer()
{
    if (m_config.seasonalScheduleEnabled) {
        if (!m_scheduleTimer.isActive()) {
            m_scheduleTimer.start(60000);
        }
    } else {
        m_scheduleTimer.stop();
    }
}

bool AppController::isFullscreenCoveredForScreen(const QRectF &screenGeo) const
{
    if (!m_config.autoPauseOnMedia || !screenGeo.isValid() || screenGeo.isEmpty()) {
        return false;
    }
    const qreal screenArea = screenGeo.width() * screenGeo.height();
    if (screenArea <= 0.0) {
        return false;
    }
    auto coversAtLeastHalf = [&screenGeo, screenArea](const QRectF &fsRect) {
        if (!fsRect.isValid() || fsRect.isEmpty()) {
            return false;
        }
        const QRectF hit = screenGeo.intersected(fsRect);
        if (hit.isEmpty()) {
            return false;
        }
        return (hit.width() * hit.height()) >= screenArea * 0.5;
    };
    for (const QRectF &fsRect : m_fullscreenWindowRects) {
        if (coversAtLeastHalf(fsRect)) {
            return true;
        }
    }
    // Legacy bridge compat: older payloads reported fullscreen only through the
    // active-window channel, so treat that rect as a candidate fullscreen rect.
    if (m_activeWindowFullScreen && coversAtLeastHalf(m_activeWindowRect)) {
        return true;
    }
    return false;
}

bool AppController::isPausedByLockOrSuspend() const
{
    return m_systemSuspended ||
           (m_config.pauseOnScreenLock && (m_screenLocked || m_sessionLocked));
}

bool AppController::isOverlaySuppressed(const OverlayWindow *overlay) const
{
    if (overlay && overlay->targetScreen()) {
        const QString scrName = overlay->targetScreen()->name();
        const auto ovIt = m_config.monitorOverrides.constFind(scrName);
        if ((ovIt != m_config.monitorOverrides.constEnd() && !ovIt.value().enabled) ||
            m_config.disabledMonitors.contains(scrName)) {
            return true;
        }
    }
    if (isSeasonallySuppressed()) {
        return true;
    }
    if (isPausedByLockOrSuspend()) {
        return true;
    }
    if (!m_config.autoPauseOnMedia) {
        return false;
    }
    if (m_gameModeActive) {
        return true;
    }
    if (!overlay || !overlay->targetScreen()) {
        return m_autoPausedByMedia;
    }
    const QRectF scrGeo(overlay->targetScreen()->geometry());
    // A monitor is suppressed by fullscreen windows independently of which
    // window is focused, so a fullscreen video on monitor B never replaces or
    // suppresses the real active window reported for monitor A.
    if (isFullscreenCoveredForScreen(scrGeo)) {
        return true;
    }
    if (isClassExcluded(m_activeWindowClass)) {
        if (!m_activeWindowRect.isValid() || m_activeWindowRect.isEmpty()) {
            return true;
        }
        const QRectF hit = scrGeo.intersected(m_activeWindowRect);
        const qreal area = scrGeo.width() * scrGeo.height();
        return area > 0.0 && (hit.width() * hit.height()) >= area * 0.25;
    }
    return false;
}

void AppController::evaluateMediaAutoPause()
{
    const bool mediaMatch = m_config.autoPauseOnMedia &&
                            (m_gameModeActive ||
                             m_activeWindowFullScreen ||
                             isClassExcluded(m_activeWindowClass));
    if (m_autoPausedByMedia != mediaMatch) {
        m_autoPausedByMedia = mediaMatch;
        qInfo() << "[linux-snow] Media/GameMode auto-pause:" << m_autoPausedByMedia
                << "activeClass=" << m_activeWindowClass
                << "fullscreen=" << m_activeWindowFullScreen
                << "gameMode=" << m_gameModeActive;
        updateEffectivePauseState();
        updateActiveWindowDimming();
    } else if (m_autoPausedByMedia && m_overlays.size() > 1) {
        updateEffectivePauseState();
    }
}

SnowConfig AppController::effectiveOverlayConfig() const
{
    SnowConfig eff = m_config;
    if (m_computeCliOverride == 1) {
        eff.computeShaderEnabled = true;
    } else if (m_computeCliOverride == 0) {
        eff.computeShaderEnabled = false;
    }
    if (m_perfDebugCliOverride) {
        eff.perfDebugEnabled = true;
    }
    if (m_config.powerAwareThrottling && m_onBattery && !m_config.batteryPreset.isEmpty()) {
        SnowConfig batt;
        // The battery preset owns the same whitelist as mergeWeatherPreset() so a
        // selected preset behaves identically whether applied from the tray, Settings
        // or the battery path (lights theme included, not just the physics subset).
        if (SnowConfig::resolvePreset(m_config.batteryPreset, batt)) {
            eff.flakeDensity = batt.flakeDensity;
            eff.fallSpeed = batt.fallSpeed;
            eff.windStrength = batt.windStrength;
            eff.parallaxDepth = batt.parallaxDepth;
            eff.accumulationHeightLimit = batt.accumulationHeightLimit;
            eff.meltRate = batt.meltRate;
            eff.twinkleSpeed = batt.twinkleSpeed;
            eff.lightsTop = batt.lightsTop;
            eff.lightsTheme = batt.lightsTheme;
        }
    }
    return eff;
}

void AppController::applyPowerProfileToOverlays()
{
    const SnowConfig eff = effectiveOverlayConfig();
    float densityScale = 1.0f;
    int fpsCap = 0;

    if (m_config.powerAwareThrottling) {
        // The gentler density reduction only applies when the configured battery
        // preset actually resolves (a stale/deleted custom name must not silently
        // keep the milder scaling).
        SnowConfig batteryPresetCfg;
        const bool hasBatteryPreset =
            m_onBattery && SnowConfig::resolvePreset(m_config.batteryPreset, batteryPresetCfg);
        if (m_powerProfile == QStringLiteral("power-saver")) {
            densityScale = hasBatteryPreset ? 0.65f : 0.35f;
            fpsCap = 60;
        } else if (m_onBattery) {
            densityScale = hasBatteryPreset ? 1.0f : 0.55f;
            fpsCap = 60;
        }
    }
    if (m_config.idleThrottleEnabled && m_userIdle) {
        const int idleCap = std::clamp(m_config.idleFpsCap, 10, 60);
        fpsCap = (fpsCap > 0) ? std::min(fpsCap, idleCap) : idleCap;
    }

    const bool idleThrottleActive = m_config.idleThrottleEnabled && m_userIdle;
    for (auto &overlay : m_overlays) {
        // Single applier of the effective config: the per-overlay cache makes repeat calls
        // (config changes, power/status updates, hotplug) cheap no-ops.
        overlay->applyEffectiveConfig(eff);
        overlay->setIdleThrottleActive(idleThrottleActive);
        overlay->setPowerProfile(densityScale, fpsCap);
    }
    if (m_settingsDialog) {
        m_settingsDialog->setPowerStatusText(formatPowerStatus());
    }
    updateAudioMonitorState();
}

void AppController::createOverlayForScreen(QScreen *screen)
{
    if (!screen) {
        return;
    }
    for (const auto &existing : m_overlays) {
        if (existing->targetScreen() == screen) {
            return;
        }
    }

    auto overlay = std::make_unique<OverlayWindow>(
        screen, &m_textures, m_computeCliOverride != 0);
    overlay->setDBusBridge(&m_dbusBridge);
    overlay->setAudioReactiveMonitor(&m_audioMonitor);
    connect(overlay.get(), &OverlayWindow::rendererIdentified, this, [this](const QString &info) {
        m_gpuRendererInfo = info;
        m_tray.clearError();
        if (m_settingsDialog) {
            m_settingsDialog->setRendererInfoText(m_gpuRendererInfo);
        }
    });
    connect(overlay.get(), &OverlayWindow::initializationFailed, this,
            [this, overlayRaw = overlay.get()](const QString &reason) {
                const QString errorText =
                    QStringLiteral("OpenGL initialization failed: %1").arg(reason);
                m_gpuRendererInfo = errorText;
                if (m_settingsDialog) {
                    m_settingsDialog->setRendererInfoText(errorText);
                }
                if (!m_glFailureNotified) {
                    m_glFailureNotified = true;
                    m_tray.showErrorNotification(
                        QStringLiteral("Linux Snow — OpenGL Unavailable"), errorText);
                }
                // Remove the non-functional overlay after returning to the event loop
                // (never destroy an OverlayWindow from inside its own GL callback).
                QPointer<OverlayWindow> failedOverlay(overlayRaw);
                QTimer::singleShot(0, this, [this, failedOverlay]() {
                    if (!failedOverlay) {
                        return;
                    }
                    failedOverlay->hide();
                    m_persistenceRestoreAttempted.remove(failedOverlay.data());
                    auto it = std::remove_if(
                        m_overlays.begin(), m_overlays.end(),
                        [failedOverlay](const std::unique_ptr<OverlayWindow> &win) {
                            return win.get() == failedOverlay.data();
                        });
                    m_overlays.erase(it, m_overlays.end());
                });
            });
    connect(overlay.get(), &OverlayWindow::perfStatsUpdated, this,
            [this](const QString &screenName, const QString &summary) {
                m_perfStatsByScreen.insert(screenName, summary);
                if (m_settingsDialog) {
                    m_settingsDialog->setPerfStatsText(formatPerfStatsText());
                }
            });
    connect(overlay.get(), &OverlayWindow::snowballGesturePressed, this,
            [this](const QPointF &pos, const QSizeF &size) {
                advanceSnowballArmClock();
                m_snowballArm.pointerPress(static_cast<float>(pos.x()),
                                           static_cast<float>(pos.y()),
                                           static_cast<float>(size.width()),
                                           static_cast<float>(size.height()));
            });
    connect(overlay.get(), &OverlayWindow::snowballGestureMoved, this,
            [this](const QPointF &pos) {
                advanceSnowballArmClock();
                m_snowballArm.pointerMove(static_cast<float>(pos.x()),
                                          static_cast<float>(pos.y()));
            });
    connect(overlay.get(), &OverlayWindow::snowballGestureReleased, this,
            [this, overlayRaw = overlay.get()](const QPointF &pos) {
                advanceSnowballArmClock();
                SnowballLaunch launch;
                if (m_snowballArm.pointerRelease(static_cast<float>(pos.x()),
                                                 static_cast<float>(pos.y()),
                                                 &launch)) {
                    if (overlayRaw) {
                        overlayRaw->throwSnowball(launch);
                    }
                }
            });
    connect(overlay.get(), &OverlayWindow::snowballGestureRightClicked, this,
            [this]() {
                if (m_snowballArm.rightClick()) {
                    setSnowballArmed(false);
                }
            });
    connect(overlay.get(), &OverlayWindow::snowballGestureCancelled, this, [this]() {
        m_snowballArm.pointerCancel();
    });
    connect(overlay.get(), &OverlayWindow::perfHealthChanged, this,
            [this](const QString &screenName, bool hasWarn, const QString &hintText, int recHz) {
                if (hasWarn) {
                    m_perfHealthByScreen.insert(screenName, PerfHealthEntry{hintText, recHz});
                } else {
                    m_perfHealthByScreen.remove(screenName);
                }
                if (m_settingsDialog) {
                    bool warn = false;
                    int hz = 0;
                    const QString txt = formatPerfHealthText(warn, hz);
                    m_settingsDialog->setPerfHealthHint(warn, txt, hz);
                }
            });

    overlay->applyEffectiveConfig(effectiveOverlayConfig());
    overlay->setRealWeatherModifiers(m_realWeatherModifiers);
    overlay->setIdleThrottleActive(m_config.idleThrottleEnabled && m_userIdle);
    overlay->setKWinButtonLayout(m_kwinButtonLayout);
    const bool suppressed = isOverlaySuppressed(overlay.get());
    overlay->setNightBrightness(m_nightBrightness);
    overlay->setFocusDimmed(m_config.activeWindowDimmingEnabled && !m_autoPausedByMedia &&
                                !m_gameModeActive && isClassDimmed(m_activeWindowClass),
                            m_config.dimmedOverlayBrightness);
    overlay->setAccentColor(currentAccentColor());
    overlay->setPaused(m_manualPaused || suppressed);
    overlay->setSleighFlight(m_sleighFlight);
    overlay->setSuppressed(suppressed);
    overlay->show();
    overlay->setSnowballPointerPresent(false);
    overlay->setSnowballArmed(m_snowballArm.isArmed());

    qInfo() << "[linux-snow] Overlay attached to monitor:" << screen->name() << screen->geometry();
    m_overlays.push_back(std::move(overlay));
    updateSnowballCatcherTarget();
    applyPowerProfileToOverlays();
}

void AppController::onScreenAdded(QScreen *screen)
{
    createOverlayForScreen(screen);
    if (m_settingsDialog) {
        m_settingsDialog->refreshMonitorChoices();
    }
}

void AppController::onScreenRemoved(QScreen *screen)
{
    auto it = std::remove_if(m_overlays.begin(), m_overlays.end(),
                             [screen](const std::unique_ptr<OverlayWindow> &win) {
                                 return win->targetScreen() == screen;
                             });
    if (it != m_overlays.end()) {
        qInfo() << "[linux-snow] Overlay removed for disconnected monitor:"
                << (screen ? screen->name() : QStringLiteral("unknown"));
        if (screen) {
            m_perfStatsByScreen.remove(screen->name());
            m_perfHealthByScreen.remove(screen->name());
        }
        for (auto eraseIt = it; eraseIt != m_overlays.end(); ++eraseIt) {
            m_persistenceRestoreAttempted.remove(eraseIt->get());
        }
        m_overlays.erase(it, m_overlays.end());
        updateSnowballCatcherTarget();
    }
    if (m_settingsDialog) {
        m_settingsDialog->refreshMonitorChoices();
        m_settingsDialog->setPerfStatsText(formatPerfStatsText());
        bool warn = false;
        int hz = 0;
        const QString txt = formatPerfHealthText(warn, hz);
        m_settingsDialog->setPerfHealthHint(warn, txt, hz);
    }
}

void AppController::onTogglePause()
{
    setManualPaused(!m_manualPaused);
}

void AppController::setManualPaused(bool paused)
{
    if (m_manualPaused == paused) {
        return;
    }
    m_manualPaused = paused;
    m_tray.setPaused(m_manualPaused);
    if (m_settingsDialog) {
        m_settingsDialog->setPaused(m_manualPaused);
    }
    updateEffectivePauseState();
}

void AppController::onScreenLockChanged(bool locked)
{
    if (m_screenLocked == locked) {
        return;
    }
    m_screenLocked = locked;
    updateEffectivePauseState();
}

void AppController::onPrepareForSleep(bool start)
{
    if (m_systemSuspended == start) {
        return;
    }
    m_systemSuspended = start;
    if (!start) {
        // Drop pre-suspend diagnostics snapshots and re-apply the effective config/power
        // profile so the overlay FPS ramp and throttling state do not carry stale history
        // across a suspend/resume cycle.
        m_perfStatsByScreen.clear();
        m_perfHealthByScreen.clear();
        if (m_settingsDialog) {
            m_settingsDialog->setPerfStatsText(formatPerfStatsText());
            bool warn = false;
            int hz = 0;
            const QString hint = formatPerfHealthText(warn, hz);
            m_settingsDialog->setPerfHealthHint(warn, hint, hz);
        }
        applyPowerProfileToOverlays();
    }
    updateEffectivePauseState();
}

void AppController::onSessionLocked(const QString &sessionId)
{
    const QString ownSession = qEnvironmentVariable("XDG_SESSION_ID");
    // An unset/empty XDG_SESSION_ID cannot distinguish sessions: conservatively
    // treat any LockSession signal as ours.
    if (!ownSession.isEmpty() && ownSession != sessionId) {
        return;
    }
    if (m_sessionLocked) {
        return;
    }
    m_sessionLocked = true;
    updateEffectivePauseState();
}

void AppController::onSessionUnlocked(const QString &sessionId)
{
    const QString ownSession = qEnvironmentVariable("XDG_SESSION_ID");
    if (!ownSession.isEmpty() && ownSession != sessionId) {
        return;
    }
    if (!m_sessionLocked) {
        return;
    }
    m_sessionLocked = false;
    updateEffectivePauseState();
}

void AppController::updateEffectivePauseState()
{
    bool anyUnpaused = false;
    for (auto &overlay : m_overlays) {
        const bool suppressed = isOverlaySuppressed(overlay.get());
        const bool effPaused = m_manualPaused || suppressed;
        overlay->setPaused(effPaused);
        overlay->setSuppressed(suppressed);
        if (!effPaused) {
            anyUnpaused = true;
        }
    }
    const bool effectivePaused =
        m_overlays.empty()
            ? (m_manualPaused || isPausedByLockOrSuspend() ||
               m_autoPausedByMedia || isSeasonallySuppressed())
            : !anyUnpaused;
    const bool wasEffectivePaused = m_effectivePaused;
    m_effectivePaused = effectivePaused;
    // Stop/resume compositor IPC polling with the effective pause state (covers
    // manual pause, screen lock, suppressed overlays, media auto-pause, seasonal).
    m_wlrootsBridge.setSuspended(effectivePaused);

    const qint64 nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
    if (effectivePaused != wasEffectivePaused) {
        if (effectivePaused) {
            if (m_sleighFlight.active) {
                m_sleighFlight.elapsedAtStartSec += std::max(
                    0.0f, static_cast<float>(nowNs - m_sleighFlight.startTimeNs) * 1e-9f);
                m_sleighFlight.startTimeNs = nowNs;
                for (auto &overlay : m_overlays) {
                    overlay->setSleighFlight(m_sleighFlight);
                }
            }
            m_sleighWaitTimer.stop();
        } else if (m_config.reindeerEnabled) {
            if (m_sleighFlight.active) {
                m_sleighFlight.startTimeNs = nowNs;
                const float remaining = std::max(0.05f, m_sleighFlight.durationSec - m_sleighFlight.elapsedAtStartSec);
                for (auto &overlay : m_overlays) {
                    overlay->setSleighFlight(m_sleighFlight);
                }
                m_sleighWaitTimer.start(qRound(remaining * 1000.0f));
            } else if (!m_sleighWaitTimer.isActive()) {
                scheduleNextSleighFlight();
            }
        }
    } else if (!effectivePaused && m_config.reindeerEnabled && !m_sleighFlight.active && !m_sleighWaitTimer.isActive()) {
        scheduleNextSleighFlight();
    }

    if (m_settingsDialog) {
        m_settingsDialog->setPowerStatusText(formatPowerStatus());
    }
    updateAudioMonitorState();
}

void AppController::updateAudioMonitorState()
{
    m_audioMonitor.setSensitivity(m_config.audioReactiveSensitivity);
    const bool anyLights = m_config.lightsTop || m_config.lightsBottom ||
                           m_config.lightsLeft || m_config.lightsRight ||
                           m_config.activeWindowLightsEnabled;
    const bool wantActive =
        m_config.audioReactiveLightsEnabled && anyLights && !m_effectivePaused;
    m_audioMonitor.setActive(wantActive);
}

void AppController::onOpenSettings()
{
    if (!m_settingsDialog) {
        m_settingsDialog = std::make_unique<SettingsDialog>(m_config);
        connect(m_settingsDialog.get(), &SettingsDialog::configChanged,
                this, &AppController::onConfigChanged);
        connect(m_settingsDialog.get(), &SettingsDialog::clearSnowRequested,
                this, &AppController::onClearSnow);
        connect(m_settingsDialog.get(), &SettingsDialog::reloadAssetsRequested,
                this, &AppController::onReloadAssets);
        connect(m_settingsDialog.get(), &SettingsDialog::triggerReindeerRequested,
                this, &AppController::onTriggerReindeer);
        connect(m_settingsDialog.get(), &SettingsDialog::triggerGustRequested,
                this, &AppController::onTriggerGust);
        connect(m_settingsDialog.get(), &SettingsDialog::armSnowballRequested,
                this, [this]() { setSnowballArmed(true); });
        connect(m_settingsDialog.get(), &SettingsDialog::presetSelected,
                this, &AppController::onPresetRequested);
        connect(m_settingsDialog.get(), &SettingsDialog::togglePauseRequested,
                this, &AppController::onTogglePause);
        connect(m_settingsDialog.get(), &SettingsDialog::quitRequested,
                qApp, &QCoreApplication::quit);
        connect(m_settingsDialog.get(), &SettingsDialog::customPresetsChanged,
                &m_tray, &TrayController::reloadCustomPresets);
        connect(m_settingsDialog.get(), &SettingsDialog::refreshWeatherRequested,
                &m_weatherService, &WeatherService::refreshNow);
        connect(m_settingsDialog.get(), &SettingsDialog::clearWeatherCacheRequested,
                &m_weatherService, &WeatherService::clearCache);
        m_settingsDialog->setCliOverrides(m_computeCliOverride, m_perfDebugCliOverride);
    }

    m_settingsDialog->setDiagnosticsProvider([this]() { return buildDiagnosticsReport(); });

    m_settingsDialog->setConfig(m_config);
    m_settingsDialog->setPaused(m_manualPaused);
    m_settingsDialog->refreshMonitorChoices();
    m_settingsDialog->setKWinBridgeConnected(m_dbusBridge.hasKWinBridgeTraffic() || m_wlrootsBridge.isConnected());
    m_settingsDialog->setRendererInfoText(m_gpuRendererInfo);
    m_settingsDialog->setWeatherStatusText(m_weatherService.statusText());
    m_settingsDialog->setPowerStatusText(formatPowerStatus());
    m_settingsDialog->setAssetsStatusText(formatAssetsStatus());
    m_settingsDialog->setPerfStatsText(formatPerfStatsText());
    {
        bool warn = false;
        int hz = 0;
        const QString txt = formatPerfHealthText(warn, hz);
        m_settingsDialog->setPerfHealthHint(warn, txt, hz);
    }
    m_settingsDialog->show();
    m_settingsDialog->raise();
    m_settingsDialog->activateWindow();
}

void AppController::onClearSnow()
{
    for (auto &overlay : m_overlays) {
        overlay->clearAccumulation();
    }
}

void AppController::onClearSavedSnow()
{
    // Clears live snow AND the saved state file so old piles do not return on restart.
    onClearSnow();
    m_accumulationSaveTimer.stop();
    m_persistedStateCache = {};
    if (!testIsolationRequested()) {
        QFile::remove(accumulationStateFilePath());
    }
}

void AppController::onTriggerReindeer()
{
    if (m_manualPaused || isPausedByLockOrSuspend() || isSeasonallySuppressed()) {
        return;
    }
    bool anyActiveScreen = m_overlays.empty() && !m_autoPausedByMedia;
    for (const auto &overlay : m_overlays) {
        if (!isOverlaySuppressed(overlay.get())) {
            anyActiveScreen = true;
            break;
        }
    }
    if (!anyActiveScreen) {
        return;
    }
    if (!m_sleighFlight.active) {
        m_sleighWaitTimer.stop();
        onStartSleighFlight();
    }
}

void AppController::onTriggerGust()
{
    if (m_manualPaused || isPausedByLockOrSuspend()) {
        return;
    }
    for (auto &overlay : m_overlays) {
        if (!isOverlaySuppressed(overlay.get())) {
            overlay->triggerGust();
        }
    }
}

void AppController::applyWeatherPresetMerged(const SnowConfig &preset)
{
    const SnowConfig merged = SnowConfig::mergeWeatherPreset(preset, m_config);
    if (m_settingsDialog) {
        m_settingsDialog->setConfig(merged);
    }
    onConfigChanged(merged);
}

QString AppController::applyPresetByName(const QString &name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return QStringLiteral("Preset name is empty.");
    }
    if (name.size() > DBusBridge::kMaxPresetNameChars) {
        return QStringLiteral("Preset name is too long (max 64 characters).");
    }
    SnowConfig loaded;
    bool isBuiltIn = false;
    if (!SnowConfig::resolvePreset(trimmed, loaded, &isBuiltIn)) {
        return QStringLiteral("Unknown preset '%1'.").arg(trimmed);
    }
    if (isBuiltIn) {
        applyWeatherPresetMerged(loaded);
    } else {
        QJsonObject presetJson;
        if (!SnowConfig::loadCustomPresetJson(trimmed, &presetJson)) {
            qWarning().noquote() << "[linux-snow] Failed to load custom preset:" << trimmed;
            return QStringLiteral("Unknown preset '%1'.").arg(trimmed);
        }
        loaded = SnowConfig::overlayCustomPresetJson(m_config, presetJson);
        if (m_settingsDialog) {
            m_settingsDialog->setConfig(loaded);
        }
        onConfigChanged(loaded);
    }
    return {};
}

void AppController::onPresetRequested(const QString &name)
{
    const QString error = applyPresetByName(name);
    if (!error.isEmpty()) {
        qWarning().noquote() << "[linux-snow] Preset request rejected:" << error;
    }
}

void AppController::onCustomPresetSelected(const QString &name)
{
    QJsonObject presetJson;
    if (!SnowConfig::loadCustomPresetJson(name, &presetJson)) {
        return;
    }
    const SnowConfig loaded = SnowConfig::overlayCustomPresetJson(m_config, presetJson);
    if (m_settingsDialog) {
        m_settingsDialog->setConfig(loaded);
    }
    onConfigChanged(loaded);
}

void AppController::onReloadAssets()
{
    m_textures.reload();
    for (auto &overlay : m_overlays) {
        overlay->reloadTextures();
    }
    if (m_settingsDialog) {
        m_settingsDialog->setAssetsStatusText(formatAssetsStatus());
    }
}

void AppController::onReloadConfigFromDisk()
{
    reloadKWinButtonLayout();
    bool diskCfgOk = true;
    const SnowConfig diskCfg = SnowConfig::load(&diskCfgOk);
    if (!diskCfgOk) {
        // Corrupt or half-written hot-reload read: keep the live config instead of
        // replacing it with defaults (load() already backed the corrupt file up).
        qWarning() << "[linux-snow] ignoring invalid config reload from disk";
        return;
    }
    if (diskCfg == m_config) {
        return;
    }
    m_config = diskCfg;
    rebuildExcludedRegexCache();
    rebuildDimmedRegexCache();
    m_tray.syncConfig(m_config);
    syncSnowballConfigToController();
    syncScheduleTimer();
    configureWeatherService();
    const SnowConfig eff = effectiveOverlayConfig();
    if (!eff.perfDebugEnabled) {
        m_perfStatsByScreen.clear();
        m_perfHealthByScreen.clear();
    }
    if (m_settingsDialog) {
        m_settingsDialog->setPerfStatsText(formatPerfStatsText());
        bool warn = false;
        int hz = 0;
        const QString txt = formatPerfHealthText(warn, hz);
        m_settingsDialog->setPerfHealthHint(warn, txt, hz);
    }
    onPaletteChanged();
    if (m_settingsDialog) {
        m_settingsDialog->setConfig(m_config);
    }
    applyPowerProfileToOverlays();
    evaluateMediaAutoPause();
    updateActiveWindowDimming();
    updateEffectivePauseState();
    m_idleMonitor.configure(m_config.idleThrottleEnabled, m_config.idleTimeoutSec);
    updateAudioMonitorState();
}

void AppController::scheduleConfigSave()
{
    // Debounce disk writes: Settings emits configChanged on every slider tick, and
    // each save triggers the config-file watcher pipeline.
    m_configSaveTimer.start(250);
}

void AppController::saveConfigNow()
{
    m_lastSelfSaveTimer.start();
    if (m_config.save()) {
        m_configSaveFailedNotified = false;
        return;
    }
    if (!m_configSaveFailedNotified) {
        m_configSaveFailedNotified = true;
        m_tray.showErrorNotification(
            QStringLiteral("Linux Snow — Config Not Saved"),
            QStringLiteral("Could not write the configuration file; check that the "
                           "config directory is writable."));
    }
}

QJsonObject AppController::persistedStateForOverlay(const OverlayWindow *overlay) const
{
    if (!overlay || m_persistedStateCache.isEmpty()) {
        return {};
    }
    const QJsonArray monitors = m_persistedStateCache.value(QStringLiteral("monitors")).toArray();
    if (monitors.isEmpty()) {
        return {};
    }
    const QScreen *screen = overlay->targetScreen();
    const QString screenName = screen ? screen->name() : QString();
    if (!screenName.isEmpty()) {
        for (const QJsonValue &val : monitors) {
            if (!val.isObject()) {
                continue;
            }
            const QJsonObject state = val.toObject();
            if (state.value(QStringLiteral("screenName")).toString() == screenName) {
                return state;
            }
        }
    }
    const QRectF geo = overlay->simulation().screenRect();
    for (const QJsonValue &val : monitors) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject state = val.toObject();
        const QJsonObject screenObj = state.value(QStringLiteral("screen")).toObject();
        if (screenObj.isEmpty()) {
            continue;
        }
        const double sx = screenObj.value(QStringLiteral("x")).toDouble();
        const double sy = screenObj.value(QStringLiteral("y")).toDouble();
        const double sw = screenObj.value(QStringLiteral("width")).toDouble();
        const double sh = screenObj.value(QStringLiteral("height")).toDouble();
        if (std::abs(sx - geo.x()) < 1.0 && std::abs(sy - geo.y()) < 1.0 &&
            std::abs(sw - geo.width()) < 1.0 && std::abs(sh - geo.height()) < 1.0) {
            return state;
        }
    }
    if (monitors.size() == 1 && m_overlays.size() == 1) {
        return monitors.at(0).toObject();
    }
    return {};
}

void AppController::restorePersistedAccumulationForOverlay(OverlayWindow *overlay)
{
    if (testIsolationRequested() || !m_config.persistAccumulation || !overlay) {
        return;
    }
    if (m_persistenceRestoreAttempted.contains(overlay)) {
        return;
    }
    m_persistenceRestoreAttempted.insert(overlay);

    if (!m_persistedStateLoaded) {
        m_persistedStateLoaded = true;
        const QString path = accumulationStateFilePath();
        QFile file(path);
        if (!file.exists() || file.size() <= 0 || file.size() > kMaxAccumulationStateBytes) {
            return;
        }
        if (!file.open(QIODevice::ReadOnly)) {
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
        if (!doc.isObject()) {
            return;
        }
        const QJsonObject root = doc.object();
        if (root.value(QStringLiteral("schemaVersion")).toInt(0) != 1) {
            return;
        }
        if (!root.value(QStringLiteral("monitors")).isArray()) {
            return;
        }
        m_persistedStateCache = root;
    }

    const QJsonObject state = persistedStateForOverlay(overlay);
    if (state.isEmpty()) {
        return;
    }
    const int restored = overlay->simulation().importAccumulationState(state, m_config);
    if (restored > 0) {
        qInfo() << "[linux-snow] Restored accumulated snow surfaces:"
                << restored
                << "for monitor:" << (overlay->targetScreen() ? overlay->targetScreen()->name()
                                                               : QStringLiteral("unknown"));
    }
}

void AppController::savePersistedAccumulation()
{
    if (testIsolationRequested() || !m_config.persistAccumulation || m_overlays.empty()) {
        return;
    }
    QJsonArray monitors;
    for (const auto &overlay : m_overlays) {
        if (!overlay) {
            continue;
        }
        overlay->syncAccumulationForSave();
        QJsonObject state = overlay->simulation().exportAccumulationState();
        if (state.isEmpty()) {
            continue;
        }
        const QScreen *screen = overlay->targetScreen();
        state[QStringLiteral("screenName")] = screen ? screen->name() : QString();
        monitors.append(state);
    }
    if (monitors.isEmpty()) {
        return;
    }
    QJsonObject root;
    root[QStringLiteral("schemaVersion")] = 1;
    root[QStringLiteral("monitors")] = monitors;
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (bytes.size() > kMaxAccumulationStateBytes) {
        qWarning().noquote() << "[linux-snow] accumulation state exceeds size cap; not saved ("
                             << bytes.size() << "bytes)";
        return;
    }
    const QString path = accumulationStateFilePath();
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        qWarning().noquote() << "[linux-snow] could not create accumulation state directory for"
                             << path;
        return;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning().noquote() << "[linux-snow] could not open accumulation state for writing:" << path;
        return;
    }
    file.write(bytes);
    if (!file.commit()) {
        qWarning().noquote() << "[linux-snow] could not commit accumulation state:" << path;
    }
}

void AppController::onConfigChanged(const SnowConfig &newConfig)
{
    const bool prevReindeer = m_config.reindeerEnabled;
    const float prevInterval = m_config.reindeerIntervalSec;

    m_config = newConfig;
    m_config.clamp();
    rebuildExcludedRegexCache();
    rebuildDimmedRegexCache();
    m_tray.syncConfig(m_config);
    syncSnowballConfigToController();
    syncScheduleTimer();

    scheduleConfigSave();
    configureWeatherService();

    const SnowConfig eff = effectiveOverlayConfig();
    if (!eff.perfDebugEnabled) {
        m_perfStatsByScreen.clear();
        m_perfHealthByScreen.clear();
    }
    if (m_settingsDialog) {
        m_settingsDialog->setPerfStatsText(formatPerfStatsText());
        bool warn = false;
        int hz = 0;
        const QString txt = formatPerfHealthText(warn, hz);
        m_settingsDialog->setPerfHealthHint(warn, txt, hz);
    }
    onPaletteChanged();
    m_idleMonitor.configure(m_config.idleThrottleEnabled, m_config.idleTimeoutSec);
    if (!m_config.idleThrottleEnabled) {
        m_userIdle = false;
    }
    applyPowerProfileToOverlays();
    evaluateMediaAutoPause();
    updateActiveWindowDimming();
    updateEffectivePauseState();
    updateAudioMonitorState();

    if (!m_config.reindeerEnabled) {
        m_sleighWaitTimer.stop();
        if (m_sleighFlight.active) {
            m_sleighFlight.active = false;
            for (auto &overlay : m_overlays) {
                overlay->setSleighFlight(m_sleighFlight);
            }
        }
    } else if (!m_manualPaused && !isPausedByLockOrSuspend() && !m_autoPausedByMedia &&
               !isSeasonallySuppressed() && !m_sleighFlight.active &&
               (!prevReindeer || !qFuzzyCompare(prevInterval, m_config.reindeerIntervalSec))) {
        scheduleNextSleighFlight();
    }
}

void AppController::scheduleNextSleighFlight(int delayMs)
{
    if (m_manualPaused || isPausedByLockOrSuspend() ||
        m_autoPausedByMedia || isSeasonallySuppressed() || !m_config.reindeerEnabled) {
        return;
    }
    const int waitMs = (delayMs >= 0)
                           ? delayMs
                           : std::max(1000, qRound(m_config.reindeerIntervalSec * 1000.0f));
    m_sleighWaitTimer.start(waitMs);
}

QRectF AppController::virtualDesktopBounds() const
{
    QRectF bounds;
    for (QScreen *s : QGuiApplication::screens()) {
        bounds = bounds.united(QRectF(s->geometry()));
    }
    if (bounds.isEmpty()) {
        bounds = QRectF(0.0, 0.0, 1920.0, 1080.0);
    }
    return bounds;
}

void AppController::onStartSleighFlight()
{
    if (m_manualPaused || isPausedByLockOrSuspend() ||
        m_autoPausedByMedia || isSeasonallySuppressed() || !m_config.reindeerEnabled) {
        return;
    }
    const QRectF bounds = virtualDesktopBounds();
    const float margin = 260.0f;
    m_sleighLeftToRight = !m_sleighLeftToRight;

    m_sleighFlight.active = true;
    m_sleighFlight.flipX = !m_sleighLeftToRight;
    m_sleighFlight.elapsedAtStartSec = 0.0f;
    m_sleighFlight.startTimeNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count();
    m_sleighFlight.durationSec = std::clamp(static_cast<float>(bounds.width()) / 240.0f, 7.0f, 22.0f);
    m_sleighFlight.startX = m_sleighLeftToRight
                                ? static_cast<float>(bounds.left() - margin)
                                : static_cast<float>(bounds.right() + margin);
    m_sleighFlight.endX = m_sleighLeftToRight
                              ? static_cast<float>(bounds.right() + margin)
                              : static_cast<float>(bounds.left() - margin);
    m_sleighFlight.baseY = static_cast<float>(bounds.top() + bounds.height() * 0.22);

    for (auto &overlay : m_overlays) {
        overlay->setSleighFlight(m_sleighFlight);
    }
    m_sleighWaitTimer.start(qRound(m_sleighFlight.durationSec * 1000.0f));
}

void AppController::onFinishSleighFlight()
{
    m_sleighFlight.active = false;
    for (auto &overlay : m_overlays) {
        overlay->setSleighFlight(m_sleighFlight);
    }
    scheduleNextSleighFlight();
}

void AppController::reloadKWinButtonLayout()
{
    const KWinButtonLayout next = loadKWinButtonLayout();
    if (next.left == m_kwinButtonLayout.left && next.right == m_kwinButtonLayout.right) {
        return;
    }
    m_kwinButtonLayout = next;
    for (auto &overlay : m_overlays) {
        overlay->setKWinButtonLayout(m_kwinButtonLayout);
    }
}

QString AppController::formatAssetsStatus() const
{
    QStringList custom;
    if (m_textures.hasLightsImage()) custom << QStringLiteral("lights.png");
    if (m_textures.hasSnowflakesImage()) custom << QStringLiteral("snowflakes.png");
    if (m_textures.hasCustomReindeerOrSleigh()) custom << QStringLiteral("reindeer/sleigh");
    if (m_textures.hasTreeImage()) custom << QStringLiteral("tree.png");

    const QString dir = m_textures.activeAssetsDirectory();
    if (custom.isEmpty()) {
        return dir.isEmpty()
                   ? QStringLiteral("Assets: Procedural shaders active (drop PNGs into assets/ or ~/.config/linux-snow/assets/)")
                   : QStringLiteral("Assets: Procedural shaders active (folder: %1)").arg(dir);
    }
    return QStringLiteral("Assets (%1): Loaded %2").arg(dir, custom.join(QStringLiteral(", ")));
}

QString AppController::formatPowerStatus() const
{
    QString status = QStringLiteral("Power State: %1 / %2")
                         .arg(m_onBattery ? QStringLiteral("Battery") : QStringLiteral("AC"),
                              m_powerProfile);
    if (m_config.powerAwareThrottling && (m_onBattery || m_powerProfile == QStringLiteral("power-saver"))) {
        SnowConfig batteryPresetCfg;
        const bool presetActive =
            m_onBattery && SnowConfig::resolvePreset(m_config.batteryPreset, batteryPresetCfg);
        status += presetActive
                      ? QStringLiteral(" (battery preset: %1, capped at 60 FPS)")
                            .arg(m_config.batteryPreset)
                      : QStringLiteral(" (throttled to 60 FPS)");
    } else if (m_config.maxFps > 0) {
        status += QStringLiteral(" (capped at %1 FPS)").arg(m_config.maxFps);
    } else {
        status += QStringLiteral(" (native refresh rate)");
    }
    if (m_autoPausedByMedia) {
        status += m_gameModeActive
                      ? QStringLiteral(" — Auto-paused (GameMode)")
                      : QStringLiteral(" — Auto-paused (%1)").arg(
                            m_activeWindowClass.isEmpty() ? QStringLiteral("fullscreen") : m_activeWindowClass);
    } else if (m_config.idleThrottleEnabled && m_userIdle) {
        status += QStringLiteral(" — Idle (%1 FPS)").arg(std::clamp(m_config.idleFpsCap, 10, 60));
    }
    if (m_config.seasonalScheduleEnabled) {
        status += isSeasonallySuppressed() ? QStringLiteral(" — Seasonal schedule: paused")
                                           : QStringLiteral(" — Seasonal schedule: active");
    }
    return status;
}

QString AppController::formatPerfStatsText() const
{
    if (!effectiveOverlayConfig().perfDebugEnabled) {
        return QStringLiteral("Off (enable Performance diagnostics to measure frame, GPU, CPU & swap timings)");
    }
    if (m_perfStatsByScreen.isEmpty()) {
        return QStringLiteral("Sampling active (updating every 2s, check stdout/journal for [SLOW] spikes)...");
    }
    return QStringList(m_perfStatsByScreen.values()).join(QStringLiteral("\n"));
}

QString AppController::formatPerfHealthText(bool &outWarn, int &outRecommendedHz) const
{
    outWarn = false;
    outRecommendedHz = 0;
    if (!effectiveOverlayConfig().perfDebugEnabled || m_perfHealthByScreen.isEmpty()) {
        return {};
    }
    outWarn = true;
    QStringList msgs;
    for (auto it = m_perfHealthByScreen.cbegin(); it != m_perfHealthByScreen.cend(); ++it) {
        msgs.push_back(it.value().text);
        if (outRecommendedHz == 0 && it.value().recommendedHz > 0) {
            outRecommendedHz = it.value().recommendedHz;
        }
    }
    return msgs.join(QStringLiteral("\n"));
}

QString AppController::buildDiagnosticsReport() const
{
    QStringList lines;

    const QString appVersion = QCoreApplication::applicationVersion();
    lines << QStringLiteral("Linux Snow %1")
                 .arg(appVersion.isEmpty() ? QStringLiteral("unknown") : appVersion);

    const QString platform = QGuiApplication::instance()
                                 ? QGuiApplication::platformName()
                                 : QStringLiteral("unknown");
    lines << QStringLiteral("Qt platform: %1").arg(platform);

    lines << QStringLiteral("GPU: %1").arg(m_gpuRendererInfo);

    lines << QStringLiteral("KWin bridge: %1")
                 .arg(m_dbusBridge.hasKWinBridgeTraffic()
                          ? QStringLiteral("Connected (traffic received)")
                          : QStringLiteral("Not connected (waiting for traffic)"));

    lines << QStringLiteral("Compositor bridge: %1")
                 .arg(m_wlrootsBridge.isConnected()
                          ? QStringLiteral("%1 (connected)").arg(m_wlrootsBridge.backendName())
                          : QStringLiteral("not active"));

    QString powerStatus = formatPowerStatus();
    const QString powerPrefix = QStringLiteral("Power State: ");
    if (powerStatus.startsWith(powerPrefix)) {
        powerStatus = powerStatus.mid(powerPrefix.size());
    } else if (powerStatus.startsWith(QStringLiteral("Power: "))) {
        powerStatus = powerStatus.mid(QStringLiteral("Power: ").size());
    }
    lines << QStringLiteral("Power: %1").arg(powerStatus);

    QString assetsStatus = formatAssetsStatus();
    if (assetsStatus.startsWith(QStringLiteral("Assets: "))) {
        assetsStatus = assetsStatus.mid(QStringLiteral("Assets: ").size());
    } else if (assetsStatus.startsWith(QStringLiteral("Assets ("))) {
        const int sep = assetsStatus.indexOf(QStringLiteral("): "));
        if (sep >= 0) {
            const QString dir = assetsStatus.mid(QStringLiteral("Assets (").size(),
                                                 sep - QStringLiteral("Assets (").size());
            assetsStatus = assetsStatus.mid(sep + 3);
            if (!dir.isEmpty()) {
                assetsStatus += QStringLiteral(" (folder: %1)").arg(dir);
            }
        }
    }
    lines << QStringLiteral("Assets: %1").arg(assetsStatus);

    bool perfWarn = false;
    int recommendedHz = 0;
    const QString perfHealth = formatPerfHealthText(perfWarn, recommendedHz);
    lines << QStringLiteral("Perf health: %1")
                 .arg(perfHealth.isEmpty() ? QStringLiteral("OK") : perfHealth);

    const int configVersion =
        m_config.toJsonObject().value(QStringLiteral("configVersion")).toInt();
    lines << QStringLiteral("Config: %1 (configVersion %2)")
                 .arg(SnowConfig::configFilePath(), QString::number(configVersion));
    lines << QStringLiteral("Idle FPS cap: %1").arg(m_config.idleFpsCap);
    lines << QStringLiteral("Dynamic weather: enabled=%1, periodMin=%2, intensityScale=%3, allowBlizzard=%4")
                 .arg(m_config.weatherCycleEnabled ? QStringLiteral("true") : QStringLiteral("false"))
                 .arg(m_config.weatherCyclePeriodMin)
                 .arg(QString::number(m_config.weatherIntensityScale, 'f', 2))
                 .arg(m_config.weatherAllowBlizzard ? QStringLiteral("true") : QStringLiteral("false"));
    lines << QStringLiteral("Mouse shovel: enabled=%1, force=%2")
                 .arg(m_config.cursorShoveEnabled ? QStringLiteral("true") : QStringLiteral("false"))
                 .arg(QString::number(m_config.cursorShoveForce, 'f', 2));
    lines << QStringLiteral("Window snow extras: boost=%1, meltScale=%2, gustRetention=%3, slideEnabled=%4, slideScale=%5, windowPileHeightLimit=%6")
                 .arg(QString::number(m_config.windowSnowBoost, 'f', 2),
                      QString::number(m_config.windowMeltScale, 'f', 2),
                      QString::number(m_config.windowGustRetention, 'f', 2),
                      m_config.windowSlideEnabled ? QStringLiteral("true") : QStringLiteral("false"),
                      QString::number(m_config.windowSlideScale, 'f', 2),
                      QString::number(m_config.windowPileHeightLimit, 'f', 1));
    lines << QStringLiteral("Piling & gusts: accumulationGain=%1, persistAccumulation=%2, autoGustStrength=%3, autoGustCooldownSec=%4, autoGustDurationSec=%5")
                 .arg(QString::number(m_config.accumulationGain, 'f', 2),
                      m_config.persistAccumulation ? QStringLiteral("true") : QStringLiteral("false"),
                      QString::number(m_config.autoGustStrength, 'f', 2),
                      QString::number(m_config.autoGustCooldownSec, 'f', 2),
                      QString::number(m_config.autoGustDurationSec, 'f', 2));
    lines << QStringLiteral("Snowball: enabled=%1, scale=%2, throwSpeed=%3, cooldownMs=%4, armTimeoutSec=%5")
                 .arg(m_config.snowballEnabled ? QStringLiteral("true") : QStringLiteral("false"),
                      QString::number(m_config.snowballScale, 'f', 2),
                      QString::number(m_config.snowballThrowSpeed, 'f', 2),
                      QString::number(m_config.snowballCooldownMs),
                      QString::number(m_config.snowballArmTimeoutSec));
    lines << QStringLiteral("Adaptive quality: enabled=%1, minScale=%2, sensitivity=%3")
                 .arg(m_config.adaptiveQualityEnabled ? QStringLiteral("true") : QStringLiteral("false"),
                      QString::number(m_config.adaptiveQualityMinScale, 'f', 2),
                      QString::number(m_config.adaptiveQualitySensitivity, 'f', 2));
    lines << QStringLiteral("Real weather: enabled=%1, latitude=%2, longitude=%3, autoLocate=%4, intervalMin=%5, influence=%6")
                 .arg(m_config.weatherSyncEnabled ? QStringLiteral("true") : QStringLiteral("false"),
                      m_config.weatherLatitude,
                      m_config.weatherLongitude,
                      m_config.weatherAutoLocate ? QStringLiteral("true") : QStringLiteral("false"),
                      QString::number(m_config.weatherSyncIntervalMin),
                      QString::number(m_config.weatherInfluence, 'f', 2));

    lines << QStringLiteral("Telemetry:");
    bool wroteTelemetry = false;
    for (const auto &overlay : m_overlays) {
        const QString snapshot = overlay->telemetrySnapshot();
        if (!snapshot.isEmpty()) {
            lines << snapshot;
            wroteTelemetry = true;
        }
    }
    if (!wroteTelemetry) {
        lines << QStringLiteral("No active overlay telemetry available.");
    }

    return lines.join(QStringLiteral("\n"));
}
