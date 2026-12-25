#include "AppController.h"
#include "Config.h"
#include "DBusBridge.h"
#include "GpuComputeBackend.h"
#include "OverlayWindow.h"
#include "TrayController.h"

#include <QAction>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QRectF>
#include <QSaveFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QSurfaceFormat>
#include <QSystemTrayIcon>
#include <QtTest>
#include <cmath>

#include "TestEnvGuard.h"

namespace {
// Process-wide RAII isolation: XDG state redirects + LINUX_SNOW_TEST_ISOLATION
// so AppController tests never touch the real config, D-Bus, KWin or weather.
const TestEnvGuard g_testEnvGuard;

class ScopedEnvVar
{
public:
    explicit ScopedEnvVar(const char *name)
        : m_name(name)
        , m_hadValue(qEnvironmentVariableIsSet(name))
        , m_value(qgetenv(name))
    {
    }

    ~ScopedEnvVar()
    {
        if (m_hadValue) {
            qputenv(m_name.constData(), m_value.constData());
        } else {
            qunsetenv(m_name.constData());
        }
    }

    ScopedEnvVar(const ScopedEnvVar &) = delete;
    ScopedEnvVar &operator=(const ScopedEnvVar &) = delete;

private:
    QByteArray m_name;
    bool m_hadValue = false;
    QByteArray m_value;
};
} // namespace

class TestAppController : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void testStartupPauseAndScreenLock()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);
        QVERIFY(!ctrl.m_overlays.empty());
        QVERIFY(!ctrl.m_effectivePaused);

        ctrl.onTogglePause();
        QVERIFY(ctrl.m_manualPaused);
        QVERIFY(ctrl.m_effectivePaused);

        ctrl.onScreenLockChanged(true);
        QVERIFY(ctrl.m_screenLocked);
        QVERIFY(ctrl.m_effectivePaused);

        ctrl.onScreenLockChanged(false);
        QVERIFY(!ctrl.m_screenLocked);
        QVERIFY(ctrl.m_manualPaused);
        QVERIFY(ctrl.m_effectivePaused);

        ctrl.onTogglePause();
        QVERIFY(!ctrl.m_manualPaused);
        QVERIFY(!ctrl.m_effectivePaused);
    }

    void testSuspendAndSessionLockPause()
    {
        ScopedEnvVar sessionGuard("XDG_SESSION_ID");
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);
        QVERIFY(!ctrl.m_overlays.empty());
        QVERIFY(!ctrl.m_manualPaused);
        QVERIFY(!ctrl.m_screenLocked);
        QVERIFY(!ctrl.m_sessionLocked);
        QVERIFY(!ctrl.m_systemSuspended);
        QVERIFY(!ctrl.m_effectivePaused);
        QVERIFY(ctrl.m_config.pauseOnScreenLock);

        // Suspend pauses unconditionally and clears stale perf snapshots on resume.
        ctrl.m_perfStatsByScreen.insert(QStringLiteral("screen"), QStringLiteral("stale"));
        ctrl.m_perfHealthByScreen.insert(QStringLiteral("screen"),
                                         AppController::PerfHealthEntry{QStringLiteral("warn"), 60});
        ctrl.onPrepareForSleep(true);
        QVERIFY(ctrl.m_systemSuspended);
        QVERIFY(ctrl.m_effectivePaused);
        ctrl.onPrepareForSleep(false);
        QVERIFY(!ctrl.m_systemSuspended);
        QVERIFY(!ctrl.m_effectivePaused);
        QVERIFY(ctrl.m_perfStatsByScreen.isEmpty());
        QVERIFY(ctrl.m_perfHealthByScreen.isEmpty());

        // Matching XDG_SESSION_ID: only our session's lock/unlock toggles pause.
        qputenv("XDG_SESSION_ID", "test-session-42");
        ctrl.onSessionLocked(QStringLiteral("other-session"));
        QVERIFY(!ctrl.m_sessionLocked);
        QVERIFY(!ctrl.m_effectivePaused);

        ctrl.onSessionLocked(QStringLiteral("test-session-42"));
        QVERIFY(ctrl.m_sessionLocked);
        QVERIFY(ctrl.m_effectivePaused);

        ctrl.onSessionUnlocked(QStringLiteral("other-session"));
        QVERIFY(ctrl.m_sessionLocked);
        QVERIFY(ctrl.m_effectivePaused);

        ctrl.onSessionUnlocked(QStringLiteral("test-session-42"));
        QVERIFY(!ctrl.m_sessionLocked);
        QVERIFY(!ctrl.m_effectivePaused);

        // Unset XDG_SESSION_ID: any lock/unlock signal is conservatively treated as ours.
        qunsetenv("XDG_SESSION_ID");
        ctrl.onSessionLocked(QStringLiteral("arbitrary-session"));
        QVERIFY(ctrl.m_sessionLocked);
        QVERIFY(ctrl.m_effectivePaused);
        ctrl.onSessionUnlocked(QStringLiteral("another-session"));
        QVERIFY(!ctrl.m_sessionLocked);
        QVERIFY(!ctrl.m_effectivePaused);

        // Session lock respects pauseOnScreenLock=false gating.
        SnowConfig lockDisabled = ctrl.m_config;
        lockDisabled.pauseOnScreenLock = false;
        ctrl.onConfigChanged(lockDisabled);
        ctrl.onSessionLocked(QStringLiteral("arbitrary-session"));
        QVERIFY(ctrl.m_sessionLocked);
        QVERIFY(!ctrl.m_effectivePaused);
        ctrl.onSessionUnlocked(QStringLiteral("arbitrary-session"));
        QVERIFY(!ctrl.m_sessionLocked);
        QVERIFY(!ctrl.m_effectivePaused);

        // Suspend always pauses regardless of pauseOnScreenLock.
        ctrl.onPrepareForSleep(true);
        QVERIFY(ctrl.m_systemSuspended);
        QVERIFY(ctrl.m_effectivePaused);
        ctrl.onPrepareForSleep(false);
        QVERIFY(!ctrl.m_systemSuspended);
        QVERIFY(!ctrl.m_effectivePaused);
    }

    void testMediaAutoPauseAndActiveWindowDimming()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);

        SnowConfig cfg = ctrl.m_config;
        cfg.autoPauseOnMedia = true;
        cfg.activeWindowDimmingEnabled = true;
        cfg.dimmedAppClasses = {QStringLiteral("konsole")};
        cfg.dimmedOverlayBrightness = 0.40f;
        ctrl.onConfigChanged(cfg);

        QVERIFY(ctrl.isClassDimmed(QStringLiteral("org.kde.konsole")));
        QVERIFY(!ctrl.isClassDimmed(QStringLiteral("dolphin")));

        ctrl.onActiveWindowRectChanged(QStringLiteral("vlc"), true, QRectF(0, 0, 1920, 1080));
        QVERIFY(ctrl.m_autoPausedByMedia);
        QVERIFY(ctrl.m_effectivePaused);

        ctrl.onActiveWindowRectChanged(QStringLiteral("org.kde.konsole"), false, QRectF(10, 10, 800, 600));
        QVERIFY(!ctrl.m_autoPausedByMedia);
        QVERIFY(!ctrl.m_effectivePaused);
    }

    void testIdleThrottleAndPresetMerge()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);

        SnowConfig cfg = ctrl.m_config;
        cfg.idleThrottleEnabled = true;
        cfg.idleFpsCap = 25;
        cfg.customAccentColor = QStringLiteral("#ff5500");
        ctrl.onConfigChanged(cfg);

        ctrl.m_userIdle = true;
        ctrl.applyPowerProfileToOverlays();
        QVERIFY(ctrl.formatPowerStatus().contains(QStringLiteral("Idle"), Qt::CaseInsensitive));

        ctrl.m_userIdle = false;
        ctrl.applyPowerProfileToOverlays();

        SnowConfig preset;
        preset.flakeDensity = 2.0f;
        ctrl.applyWeatherPresetMerged(preset);
        QCOMPARE(ctrl.m_config.customAccentColor, QStringLiteral("#ff5500"));
    }

    void testIdleSimBudgetCadenceAndFlush()
    {
        // Non-idle frames pass through untouched with no accumulator involvement.
        float accumulator = 0.0f;
        const float frameDt = 1.0f / 120.0f;
        QCOMPARE(simBudgetFor(frameDt, false, accumulator), frameDt);
        QCOMPARE(accumulator, 0.0f);

        // At 120 Hz with idle throttling, the simulation advances every ~4th frame
        // and receives the full accumulated dt (~1/30 s).
        int stepCount = 0;
        int framesSinceStep = 0;
        for (int f = 0; f < 240; ++f) {
            const float dt = simBudgetFor(frameDt, true, accumulator);
            ++framesSinceStep;
            if (dt > 0.0f) {
                QVERIFY(std::abs(dt - (1.0f / 30.0f)) < 1e-5f);
                QCOMPARE(framesSinceStep, 4);
                framesSinceStep = 0;
                ++stepCount;
            }
        }
        QCOMPARE(stepCount, 60);
        QCOMPARE(framesSinceStep, 0);
        QVERIFY(accumulator < 1.0f / 30.0f);

        // Toggling idle off flushes the pending sub-tick remainder immediately.
        float flushAcc = 0.0f;
        QCOMPARE(simBudgetFor(0.02f, true, flushAcc), 0.0f);
        QVERIFY(std::abs(flushAcc - 0.02f) < 1e-6f);
        const float flushed = simBudgetFor(0.008f, false, flushAcc);
        QVERIFY(std::abs(flushed - 0.028f) < 1e-6f);
        QCOMPARE(flushAcc, 0.0f);
        const float passThrough = 0.012f;
        QCOMPARE(simBudgetFor(passThrough, false, flushAcc), passThrough);
        QCOMPARE(flushAcc, 0.0f);

        // At 60 Hz idle frame cadence the accumulated step lands every 2nd frame.
        float fastAcc = 0.0f;
        const float dt60 = 1.0f / 60.0f;
        QCOMPARE(simBudgetFor(dt60, true, fastAcc), 0.0f);
        const float step60 = simBudgetFor(dt60, true, fastAcc);
        QVERIFY(std::abs(step60 - (1.0f / 30.0f)) < 1e-5f);
        QCOMPARE(fastAcc, 0.0f);
    }

    void testDumpDiagnosticsReturnsFullReport()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);

        const QString report = ctrl.m_dbusBridge.dumpDiagnostics();
        QCOMPARE(report, ctrl.buildDiagnosticsReport());
        QVERIFY(report.contains(QStringLiteral("Linux Snow")));
        QVERIFY(report.contains(QStringLiteral("Qt platform:")));
        QVERIFY(report.contains(QStringLiteral("GPU:")));
        QVERIFY(report.contains(QStringLiteral("Config:")));
        QVERIFY(report.contains(QStringLiteral("Telemetry:")));
        QVERIFY(report.contains(QStringLiteral("accumulationGain=")));
        QVERIFY(report.contains(QStringLiteral("autoGustStrength=")));
        QVERIFY(report.contains(QStringLiteral("autoGustCooldownSec=")));
        QVERIFY(report.contains(QStringLiteral("autoGustDurationSec=")));
        QVERIFY(report.contains(QStringLiteral("windowPileHeightLimit=")));

        // Standalone bridge falls back cleanly when no provider is wired.
        DBusBridge bareBridge;
        QVERIFY(!bareBridge.dumpDiagnostics().isEmpty());
    }

    void testTrayFpsMenuIncludes90And240()
    {
        TrayController tray;
        QSystemTrayIcon *icon = tray.findChild<QSystemTrayIcon *>();
        QVERIFY(icon != nullptr);
        QMenu *rootMenu = icon->contextMenu();
        QVERIFY(rootMenu != nullptr);

        QMenu *fpsMenu = nullptr;
        for (QMenu *sub : rootMenu->findChildren<QMenu *>()) {
            if (sub->title() == QStringLiteral("FPS Cap")) {
                fpsMenu = sub;
                break;
            }
        }
        QVERIFY(fpsMenu != nullptr);

        QMap<int, QAction *> fpsActions;
        for (QAction *act : fpsMenu->actions()) {
            if (!act->isSeparator()) {
                fpsActions.insert(act->data().toInt(), act);
            }
        }
        const QList<int> expectedChoices = {0, 240, 144, 120, 90, 60};
        QCOMPARE(static_cast<int>(fpsActions.size()),
                 static_cast<int>(expectedChoices.size()));
        for (int cap : expectedChoices) {
            QVERIFY2(fpsActions.contains(cap), qPrintable(QString::number(cap)));
            QVERIFY(fpsActions.value(cap)->isCheckable());
        }
        QVERIFY(fpsActions.value(90)->text().contains(QStringLiteral("90")));
        QVERIFY(fpsActions.value(240)->text().contains(QStringLiteral("240")));

        // Checked-state sync reflects every offered FPS value.
        for (int cap : expectedChoices) {
            SnowConfig cfg;
            cfg.maxFps = cap;
            tray.syncConfig(cfg);
            int checkedCount = 0;
            for (QAction *act : fpsMenu->actions()) {
                if (act->isSeparator()) {
                    continue;
                }
                const bool shouldCheck = act->data().toInt() == cap;
                QCOMPARE(act->isChecked(), shouldCheck);
                if (act->isChecked()) {
                    ++checkedCount;
                }
            }
            QCOMPARE(checkedCount, 1);
        }
    }

    void testTrayClearSnowAction()
    {
        TrayController tray;
        QSystemTrayIcon *icon = tray.findChild<QSystemTrayIcon *>();
        QVERIFY(icon != nullptr);
        QMenu *rootMenu = icon->contextMenu();
        QVERIFY(rootMenu != nullptr);

        QAction *clearSnowAction = nullptr;
        for (QAction *act : rootMenu->actions()) {
            if (act->text() == QStringLiteral("Clear Accumulated Snow")) {
                clearSnowAction = act;
            }
            QVERIFY(act->text() != QStringLiteral("Clear Saved Snow"));
        }
        QVERIFY(clearSnowAction != nullptr);

        QSignalSpy clearSpy(&tray, &TrayController::clearSnowRequested);
        clearSnowAction->trigger();
        QCOMPARE(clearSpy.count(), 1);
    }

    void testTrayClearError()
    {
        TrayController tray;
        QSystemTrayIcon *icon = tray.findChild<QSystemTrayIcon *>();
        QVERIFY(icon != nullptr);

        tray.showErrorNotification(QStringLiteral("Linux Snow — OpenGL Unavailable"),
                                   QStringLiteral("OpenGL initialization failed: test"));
        QVERIFY(icon->toolTip().contains(QStringLiteral("Error:")));
        QVERIFY(icon->toolTip().contains(QStringLiteral("OpenGL initialization failed: test")));

        tray.clearError();
        QVERIFY(!icon->toolTip().contains(QStringLiteral("Error:")));
        QVERIFY(!icon->toolTip().contains(QStringLiteral("OpenGL initialization failed: test")));
        QCOMPARE(icon->toolTip(), QStringLiteral("Linux Snow Overlay"));

        // Later state changes must not resurrect the cleared error.
        tray.setPaused(true);
        QVERIFY(icon->toolTip().contains(QStringLiteral("Paused")));
        QVERIFY(!icon->toolTip().contains(QStringLiteral("Error:")));
        tray.setPaused(false);
        QCOMPARE(icon->toolTip(), QStringLiteral("Linux Snow Overlay"));

        // Clearing an error restores the normal status summary tooltip.
        tray.setStatusSummary(QStringLiteral("Live 1.2 mm/h"));
        tray.showErrorNotification(QStringLiteral("Error"), QStringLiteral("boom"));
        QVERIFY(icon->toolTip().contains(QStringLiteral("boom")));
        tray.clearError();
        QVERIFY(!icon->toolTip().contains(QStringLiteral("boom")));
        QVERIFY(icon->toolTip().contains(QStringLiteral("Live 1.2 mm/h")));
    }

    void testTrayErrorClearedAfterRendererInit()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);
        QVERIFY(!ctrl.m_overlays.empty());
        QSystemTrayIcon *icon = ctrl.m_tray.findChild<QSystemTrayIcon *>();
        QVERIFY(icon != nullptr);

        ctrl.m_tray.showErrorNotification(
            QStringLiteral("Linux Snow — OpenGL Unavailable"),
            QStringLiteral("OpenGL initialization failed: transient"));
        QVERIFY(icon->toolTip().contains(QStringLiteral("Error:")));

        Q_EMIT ctrl.m_overlays.front()->rendererIdentified(
            QStringLiteral("Test Renderer — GL 3.3 CPU Sim"));
        QVERIFY(!icon->toolTip().contains(QStringLiteral("Error:")));
        QVERIFY(!icon->toolTip().contains(QStringLiteral("transient")));
        QCOMPARE(ctrl.m_gpuRendererInfo, QStringLiteral("Test Renderer — GL 3.3 CPU Sim"));
    }

    void testDbusActiveAndCursorValidation()
    {
        DBusBridge activeBridge;
        QVector<QString> activeClasses;
        QVector<bool> activeFs;
        QVector<QRectF> activeRects;
        QObject::connect(&activeBridge, &DBusBridge::activeWindowRectChanged, &activeBridge,
                         [&](const QString &cls, bool fs, const QRectF &rect) {
                             activeClasses.push_back(cls);
                             activeFs.push_back(fs);
                             activeRects.push_back(rect);
                         });

        activeBridge.updateActiveWindowRect(QStringLiteral("vlc"), true, 100, 50, 800, 600);
        QCOMPARE(activeClasses.size(), 1);

        activeBridge.updateActiveWindowRect(QString(129, QLatin1Char('a')), false, 0, 0, 800, 600);
        activeBridge.updateActiveWindowRect(QStringLiteral("app"), false, 100001, 0, 800, 600);
        activeBridge.updateActiveWindowRect(QStringLiteral("app"), false, 0, -100001, 800, 600);
        activeBridge.updateActiveWindowRect(QStringLiteral("app"), false, 0, 0, 50001, 600);
        activeBridge.updateActiveWindowRect(QStringLiteral("app"), false, 0, 0, 800, 50001);
        activeBridge.updateActiveWindowRect(QStringLiteral("app"), false, 0, 0, -1, 600);
        QCOMPARE(activeClasses.size(), 1);
        QCOMPARE(activeClasses.first(), QStringLiteral("vlc"));
        QCOMPARE(activeFs.first(), true);
        QCOMPARE(activeRects.first(), QRectF(100, 50, 800, 600));

        activeBridge.updateActiveWindowRect(QStringLiteral(""), false, 0, 0, 0, 0);
        QCOMPARE(activeClasses.size(), 2);
        QCOMPARE(activeClasses.last(), QStringLiteral(""));
        QCOMPARE(activeFs.last(), false);
        QCOMPARE(activeRects.last(), QRectF(0, 0, 0, 0));

        DBusBridge cursorBridge;
        QVector<QPointF> cursorPositions;
        QObject::connect(&cursorBridge, &DBusBridge::cursorMoved, &cursorBridge,
                         [&](const QPointF &pos) { cursorPositions.push_back(pos); });

        cursorBridge.updateCursorPos(QStringLiteral("nan,10"));
        cursorBridge.updateCursorPos(QStringLiteral("10,inf"));
        cursorBridge.updateCursorPos(QStringLiteral("-inf,0"));
        cursorBridge.updateCursorPos(QStringLiteral("1e7,0"));
        cursorBridge.updateCursorPos(QStringLiteral("0,-1000001"));
        cursorBridge.updateCursorPos(QString(65, QLatin1Char('1')));
        cursorBridge.flushPendingUpdates();
        QCOMPARE(cursorPositions.size(), 0);
        QVERIFY(!cursorBridge.hasKWinBridgeTraffic());

        cursorBridge.updateCursorPos(QStringLiteral("1000000,-1000000"));
        cursorBridge.flushPendingUpdates();
        QCOMPARE(cursorPositions.size(), 1);
        QCOMPARE(cursorPositions.first(), QPointF(1000000.0, -1000000.0));
        QVERIFY(cursorBridge.hasKWinBridgeTraffic());

        cursorBridge.updateCursorPos(QStringLiteral("1000000.5,0"));
        cursorBridge.flushPendingUpdates();
        QCOMPARE(cursorPositions.size(), 1);
    }

    void testDbusCompactPayloadValidation()
    {
        DBusBridge bridge;
        QVector<WindowSurfaceInfo> lastWindows;
        QVector<QRectF> lastFullscreen;
        int windowEmits = 0;
        int fullscreenEmits = 0;
        QObject::connect(&bridge, &DBusBridge::windowsChanged, &bridge,
                         [&](const QVector<WindowSurfaceInfo> &windows) {
                             lastWindows = windows;
                             ++windowEmits;
                         });
        QObject::connect(&bridge, &DBusBridge::fullscreenWindowsChanged, &bridge,
                         [&](const QVector<QRectF> &rects) {
                             lastFullscreen = rects;
                             ++fullscreenEmits;
                         });

        const QString oversizedId = QString(129, QLatin1Char('i'));
        const QString oversizedClass = QString(129, QLatin1Char('c'));
        const QString payload = QStringList{
            QStringLiteral("win-ok\tkonsole\t10\t20\t800\t600\t1\t1\t0\t0"),
            QStringLiteral("fs-ok\tvlc\t1920\t0\t1920\t1080\t2\t0\t0\t1"),
            QStringLiteral("six\tapp\t10\t20\t300\t200"),
            QStringLiteral("seven\tapp\t10\t20\t300\t200\t7"),
            QStringLiteral("eight\tapp\t10\t20\t300\t200\t8\t0"),
            QStringLiteral("nine\tapp\t10\t20\t300\t200\t9\t0\t1"),
            QStringLiteral("ten\tapp\t10\t20\t300\t200\t10\t0\t1\t0"),
            QStringLiteral("bad-nan\tapp\tnan\t0\t800\t600\t0\t0\t0\t0"),
            QStringLiteral("bad-inf\tapp\tinf\t0\t800\t600\t0\t0\t0\t0"),
            QStringLiteral("bad-coord\tapp\t100001\t0\t800\t600\t0\t0\t0\t0"),
            QStringLiteral("bad-dim\tapp\t0\t0\t50001\t600\t0\t0\t0\t0"),
            QStringLiteral("bad-stack-neg\tapp\t0\t0\t800\t600\t-1\t0\t0\t0"),
            QStringLiteral("bad-stack-big\tapp\t0\t0\t800\t600\t100001\t0\t0\t0"),
            QStringLiteral("bad-act\tapp\t0\t0\t800\t600\t0\t2\t0\t0"),
            QStringLiteral("bad-mask\tapp\t0\t0\t800\t600\t0\t0\t999\t0"),
            QStringLiteral("bad-fs\tapp\t0\t0\t800\t600\t0\t0\t0\t2"),
            oversizedId + QStringLiteral("\tapp\t0\t0\t800\t600\t0\t0\t0\t0"),
            QStringLiteral("big-id\t") + oversizedClass + QStringLiteral("\t0\t0\t800\t600\t0\t0\t0\t0"),
            // Tab injected into the class field turns the line into 11 fields -> rejected.
            QStringLiteral("tab-injected\tapp\tkonsole\t0\t0\t800\t600\t0\t0\t0\t0"),
            QStringLiteral("too-few\ta\t0\t0\t800"),
            QStringLiteral("too-many\ta\t0\t0\t800\t600\t0\t0\t0\t0\textra")
        }.join(QLatin1Char('\n'));

        bridge.updateWindowsCompact(payload);
        bridge.flushPendingUpdates();

        QCOMPARE(windowEmits, 1);
        QCOMPARE(lastWindows.size(), 6);
        QSet<QString> ids;
        for (const WindowSurfaceInfo &info : lastWindows) {
            ids.insert(info.id);
            QVERIFY(info.rect.width() >= 40.0 && info.rect.width() <= 50000.0);
            QVERIFY(info.rect.height() >= 20.0 && info.rect.height() <= 50000.0);
            QVERIFY(info.stackingOrder >= 0 && info.stackingOrder <= 100000);
        }
        QVERIFY(ids.contains(QStringLiteral("win-ok")));
        QVERIFY(ids.contains(QStringLiteral("six")));
        QVERIFY(ids.contains(QStringLiteral("seven")));
        QVERIFY(ids.contains(QStringLiteral("eight")));
        QVERIFY(ids.contains(QStringLiteral("nine")));
        QVERIFY(ids.contains(QStringLiteral("ten")));
        QVERIFY(!ids.contains(QStringLiteral("tab-injected")));
        QVERIFY(!ids.contains(QStringLiteral("bad-nan")));
        QVERIFY(!ids.contains(QStringLiteral("bad-coord")));
        QVERIFY(!ids.contains(QStringLiteral("bad-dim")));
        QVERIFY(!ids.contains(oversizedId));
        QVERIFY(!ids.contains(QStringLiteral("big-id")));
        for (const WindowSurfaceInfo &info : lastWindows) {
            if (info.id == QStringLiteral("win-ok")) {
                QCOMPARE(info.resourceClass, QStringLiteral("konsole"));
                QCOMPARE(info.rect, QRectF(10, 20, 800, 600));
                QCOMPARE(info.stackingOrder, 1);
                QVERIFY(info.isActive);
                QCOMPARE(info.titlebarMask, 0);
            }
        }
        QCOMPARE(fullscreenEmits, 1);
        QCOMPARE(lastFullscreen.size(), 1);
        QCOMPARE(lastFullscreen.first(), QRectF(1920, 0, 1920, 1080));
        QVERIFY(bridge.hasKWinBridgeTraffic());

        DBusBridge invalidOnly;
        int invalidWindowEmits = 0;
        QObject::connect(&invalidOnly, &DBusBridge::windowsChanged, &invalidOnly,
                         [&](const QVector<WindowSurfaceInfo> &) { ++invalidWindowEmits; });
        invalidOnly.updateWindowsCompact(QStringLiteral("garbage\tline\twithout\tvalid\tdata"));
        invalidOnly.flushPendingUpdates();
        QCOMPARE(invalidWindowEmits, 0);
        QVERIFY(!invalidOnly.hasKWinBridgeTraffic());
    }

    void testDbusJsonPayloadValidation()
    {
        DBusBridge bridge;
        QVector<WindowSurfaceInfo> lastWindows;
        QVector<QRectF> lastFullscreen;
        QVector<QRectF> lastDocks;
        int windowEmits = 0;
        int fullscreenEmits = 0;
        int dockEmits = 0;
        QObject::connect(&bridge, &DBusBridge::windowsChanged, &bridge,
                         [&](const QVector<WindowSurfaceInfo> &windows) {
                             lastWindows = windows;
                             ++windowEmits;
                         });
        QObject::connect(&bridge, &DBusBridge::fullscreenWindowsChanged, &bridge,
                         [&](const QVector<QRectF> &rects) {
                             lastFullscreen = rects;
                             ++fullscreenEmits;
                         });
        QObject::connect(&bridge, &DBusBridge::docksChanged, &bridge,
                         [&](const QVector<QRectF> &docks) {
                             lastDocks = docks;
                             ++dockEmits;
                         });

        const QByteArray windowsJson = R"JSON([
            {"id":"ok","cls":"app","x":10,"y":20,"w":400,"h":300,"stack":2,"active":true,"btns":3,"fs":false},
            {"id":"fs","cls":"vlc","x":0,"y":0,"w":1920,"h":1080,"stack":5,"active":false,"btns":0,"fs":true},
            {"id":123,"cls":"app","x":0,"y":0,"w":400,"h":300},
            {"id":"bad-cls","cls":42,"x":0,"y":0,"w":400,"h":300},
            {"id":"bad-x","cls":"app","x":"10","y":0,"w":400,"h":300},
            {"id":"bad-w","cls":"app","x":0,"y":0,"w":null,"h":300},
            {"id":"bad-active","cls":"app","x":0,"y":0,"w":400,"h":300,"active":"yes"},
            {"id":"bad-fs","cls":"app","x":0,"y":0,"w":400,"h":300,"fs":1},
            {"id":"bad-stack","cls":"app","x":0,"y":0,"w":400,"h":300,"stack":-2},
            {"id":"bad-huge","cls":"app","x":100001,"y":0,"w":400,"h":300},
            {"id":"bad-dim","cls":"app","x":0,"y":0,"w":50001,"h":300}
        ])JSON";
        const QByteArray docksJson = R"JSON([
            {"x":0,"y":1000,"w":1920,"h":40},
            {"x":"0","y":1000,"w":1920,"h":40},
            {"x":0,"y":1000,"w":null,"h":40},
            {"x":0,"y":1000,"w":50001,"h":40},
            {"x":100001,"y":1000,"w":1920,"h":40},
            {"x":0,"y":1000,"w":1920,"h":-1},
            "not-an-object"
        ])JSON";

        bridge.updateWindowsJson(QString::fromUtf8(windowsJson));
        bridge.updateDocksJson(QString::fromUtf8(docksJson));
        bridge.flushPendingUpdates();

        QCOMPARE(windowEmits, 1);
        QCOMPARE(lastWindows.size(), 1);
        QCOMPARE(lastWindows.first().id, QStringLiteral("ok"));
        QVERIFY(lastWindows.first().isActive);
        QCOMPARE(lastWindows.first().titlebarMask, 3);
        QCOMPARE(fullscreenEmits, 1);
        QCOMPARE(lastFullscreen.size(), 1);
        QCOMPARE(lastFullscreen.first(), QRectF(0, 0, 1920, 1080));
        QCOMPARE(dockEmits, 1);
        QCOMPARE(lastDocks.size(), 1);
        QCOMPARE(lastDocks.first(), QRectF(0, 1000, 1920, 40));

        DBusBridge invalidOnly;
        int invalidDockEmits = 0;
        QObject::connect(&invalidOnly, &DBusBridge::docksChanged, &invalidOnly,
                         [&](const QVector<QRectF> &) { ++invalidDockEmits; });
        invalidOnly.updateDocksJson(QStringLiteral("[{\"x\":\"bad\",\"y\":0,\"w\":100,\"h\":40}]"));
        invalidOnly.updateWindowsJson(QStringLiteral("not json"));
        invalidOnly.flushPendingUpdates();
        QCOMPARE(invalidDockEmits, 0);
        QVERIFY(!invalidOnly.hasKWinBridgeTraffic());
    }

    void testDbusPresetValidation()
    {
        DBusBridge bridge;
        QVector<QString> requestedPresets;
        QObject::connect(&bridge, &DBusBridge::presetRequested, &bridge,
                         [&](const QString &name) { requestedPresets.push_back(name); });

        const QString oversized(DBusBridge::kMaxPresetNameChars + 1, QLatin1Char('p'));
        QVERIFY(!bridge.applyPreset(oversized).isEmpty());
        QVERIFY(!bridge.applyPreset(QStringLiteral("   ")).isEmpty());
        QVERIFY(requestedPresets.isEmpty());

        QVERIFY(bridge.applyPreset(QStringLiteral("Blizzard")).isEmpty());
        QCOMPARE(requestedPresets.size(), 1);
        QCOMPARE(requestedPresets.first(), QStringLiteral("Blizzard"));

        bridge.setPresetHandler([](const QString &name) {
            return name == QStringLiteral("bad") ? QStringLiteral("Unknown preset 'bad'.") : QString();
        });
        QCOMPARE(bridge.applyPreset(QStringLiteral("bad")), QStringLiteral("Unknown preset 'bad'."));
        QVERIFY(bridge.applyPreset(QStringLiteral("Classic Snowfall")).isEmpty());
        QCOMPARE(requestedPresets.size(), 1);

        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);
        const float beforeDensity = ctrl.m_config.flakeDensity;
        const QString unknownError = ctrl.m_dbusBridge.applyPreset(QStringLiteral("No Such Preset"));
        QVERIFY(!unknownError.isEmpty());
        QCOMPARE(ctrl.m_config.flakeDensity, beforeDensity);
        QVERIFY(ctrl.m_dbusBridge.applyPreset(QStringLiteral("Blizzard")).isEmpty());
        QCOMPARE(ctrl.m_config.flakeDensity, 2400.0f);
    }

    void testDbusHeartbeatDisconnect()
    {
        DBusBridge bridge;
        bridge.setBridgeHeartbeatTimeoutMs(60);
        QVector<bool> connectedEvents;
        QVector<WindowSurfaceInfo> lastWindows;
        QVector<QRectF> lastDocks;
        QVector<QRectF> lastFullscreen;
        QVector<QString> activeClasses;
        int windowEmits = 0;
        int dockEmits = 0;
        int fullscreenEmits = 0;
        QObject::connect(&bridge, &DBusBridge::bridgeConnectedChanged, &bridge,
                         [&](bool connected) { connectedEvents.push_back(connected); });
        QObject::connect(&bridge, &DBusBridge::windowsChanged, &bridge,
                         [&](const QVector<WindowSurfaceInfo> &windows) {
                             lastWindows = windows;
                             ++windowEmits;
                         });
        QObject::connect(&bridge, &DBusBridge::docksChanged, &bridge,
                         [&](const QVector<QRectF> &docks) {
                             lastDocks = docks;
                             ++dockEmits;
                         });
        QObject::connect(&bridge, &DBusBridge::fullscreenWindowsChanged, &bridge,
                         [&](const QVector<QRectF> &rects) {
                             lastFullscreen = rects;
                             ++fullscreenEmits;
                         });
        QObject::connect(&bridge, &DBusBridge::activeWindowRectChanged, &bridge,
                         [&](const QString &cls, bool, const QRectF &) {
                             activeClasses.push_back(cls);
                         });

        bridge.updateWindowsCompact(QStringLiteral(
            "win-1\tkonsole\t10\t20\t800\t600\t1\t1\t0\t0\n"
            "fs-1\tvlc\t0\t0\t1920\t1080\t2\t0\t0\t1"));
        bridge.updateDocksJson(QStringLiteral("[{\"x\":0,\"y\":1000,\"w\":1920,\"h\":40}]"));
        bridge.updateActiveWindowRect(QStringLiteral("konsole"), false, 10, 20, 800, 600);
        bridge.flushPendingUpdates();

        QVERIFY(bridge.hasKWinBridgeTraffic());
        QVERIFY(bridge.msSinceLastTraffic() >= 0);
        QCOMPARE(connectedEvents, QVector<bool>({true}));
        QCOMPARE(lastWindows.size(), 1);
        QCOMPARE(lastDocks.size(), 1);
        QCOMPARE(lastFullscreen.size(), 1);
        QCOMPARE(activeClasses.last(), QStringLiteral("konsole"));
        QCOMPARE(windowEmits, 1);
        QCOMPARE(dockEmits, 1);
        QCOMPARE(fullscreenEmits, 1);

        QTRY_VERIFY_WITH_TIMEOUT(!bridge.hasKWinBridgeTraffic(), 2000);
        QCOMPARE(connectedEvents, QVector<bool>({true, false}));
        QCOMPARE(windowEmits, 2);
        QCOMPARE(dockEmits, 2);
        QCOMPARE(fullscreenEmits, 2);
        QVERIFY(lastWindows.isEmpty());
        QVERIFY(lastDocks.isEmpty());
        QVERIFY(lastFullscreen.isEmpty());
        QVERIFY(!activeClasses.isEmpty());
        QCOMPARE(activeClasses.last(), QStringLiteral(""));

        // Invalid traffic must never mark the bridge connected or keep it alive.
        DBusBridge invalidBridge;
        invalidBridge.setBridgeHeartbeatTimeoutMs(40);
        QVector<bool> invalidConnected;
        QObject::connect(&invalidBridge, &DBusBridge::bridgeConnectedChanged, &invalidBridge,
                         [&](bool connected) { invalidConnected.push_back(connected); });
        invalidBridge.updateWindowsCompact(QStringLiteral("bad\tentry"));
        invalidBridge.flushPendingUpdates();
        QVERIFY(!invalidBridge.hasKWinBridgeTraffic());
        QTest::qWait(100);
        QVERIFY(invalidConnected.isEmpty());
    }

    void testRegisterServiceFailureHandled()
    {
        AppController failing;
        failing.m_registerServiceOverride = []() { return false; };
        failing.start(false, false, 0, QString(), false);
        QVERIFY(failing.m_registerServiceAttempted);
        QVERIFY(!failing.m_dbusServiceRegistered);
        QVERIFY(!failing.m_overlays.empty());
        QVERIFY(!failing.m_effectivePaused);

        AppController succeeding;
        succeeding.m_registerServiceOverride = []() { return true; };
        succeeding.start(false, false, 0, QString(), false);
        QVERIFY(succeeding.m_registerServiceAttempted);
        QVERIFY(succeeding.m_dbusServiceRegistered);
        QVERIFY(!succeeding.m_overlays.empty());

        AppController isolated;
        isolated.start(false, false, 0, QString(), false);
        QVERIFY(!isolated.m_registerServiceAttempted);
        QVERIFY(!isolated.m_dbusServiceRegistered);
        QVERIFY(!isolated.m_overlays.empty());
    }

    void testFullscreenPerOutputSuppressionBoundaryAndActiveClear()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);
        QVERIFY(!ctrl.m_overlays.empty());
        OverlayWindow *overlay = ctrl.m_overlays.front().get();
        QScreen *screen = overlay->targetScreen();
        QVERIFY(screen != nullptr);
        const QRectF scrGeo(screen->geometry());
        QVERIFY(scrGeo.width() > 0.0 && scrGeo.height() > 0.0);

        SnowConfig cfg = ctrl.m_config;
        cfg.autoPauseOnMedia = true;
        cfg.activeWindowDimmingEnabled = true;
        cfg.dimmedAppClasses = {QStringLiteral("konsole")};
        cfg.dimmedOverlayBrightness = 0.40f;
        cfg.excludedAppClasses = QStringLiteral("excludedapp");
        ctrl.onConfigChanged(cfg);
        QVERIFY(!ctrl.m_autoPausedByMedia);
        QVERIFY(!ctrl.isOverlaySuppressed(overlay));

        // Real active normal window on this monitor.
        const QRectF activeRect(scrGeo.x() + 10.0, scrGeo.y() + 10.0,
                                std::min(400.0, scrGeo.width() - 20.0),
                                std::min(300.0, scrGeo.height() - 20.0));
        ctrl.m_dbusBridge.updateActiveWindowRect(QStringLiteral("konsole"), false,
                                                 qRound(activeRect.x()), qRound(activeRect.y()),
                                                 qRound(activeRect.width()), qRound(activeRect.height()));
        QCOMPARE(ctrl.m_activeWindowClass, QStringLiteral("konsole"));
        QVERIFY(!ctrl.m_activeWindowFullScreen);
        QVERIFY(!ctrl.m_autoPausedByMedia);
        QVERIFY(!ctrl.isOverlaySuppressed(overlay));

        const int fullW = qRound(scrGeo.width());
        const int fullH = qRound(scrGeo.height());
        const int halfW = (fullW + 1) / 2;
        const int belowHalfW = halfW - 1;
        QVERIFY(belowHalfW > 0);
        QVERIFY((belowHalfW * fullH) < 0.5 * fullW * fullH);
        QVERIFY((halfW * fullH) >= 0.5 * fullW * fullH);
        const auto makeFsLine = [&](const QString &id, int w) {
            return QStringLiteral("%1\tvlc\t%2\t%3\t%4\t%5\t1\t0\t0\t1")
                .arg(id)
                .arg(qRound(scrGeo.x()))
                .arg(qRound(scrGeo.y()))
                .arg(w)
                .arg(fullH);
        };

        // 50% coverage boundary via compact fullscreen payload (fs=1): suppressed.
        ctrl.m_dbusBridge.updateWindowsCompact(makeFsLine(QStringLiteral("fs"), halfW));
        ctrl.m_dbusBridge.flushPendingUpdates();
        QCOMPARE(ctrl.m_fullscreenWindowRects.size(), 1);
        QVERIFY(ctrl.isOverlaySuppressed(overlay));
        // Active window remains the real normal window, not the fullscreen entry.
        QCOMPARE(ctrl.m_activeWindowClass, QStringLiteral("konsole"));
        QVERIFY(!ctrl.m_activeWindowFullScreen);
        QVERIFY(!ctrl.m_autoPausedByMedia);

        // Just below 50% coverage: not suppressed.
        ctrl.m_dbusBridge.updateWindowsCompact(makeFsLine(QStringLiteral("fs"), belowHalfW));
        ctrl.m_dbusBridge.flushPendingUpdates();
        QCOMPARE(ctrl.m_fullscreenWindowRects.size(), 1);
        QVERIFY(!ctrl.isOverlaySuppressed(overlay));

        // Fullscreen rect on a different (non-overlapping) output region: not suppressed.
        ctrl.onFullscreenWindowsChanged({QRectF(scrGeo.right() + 5000.0, scrGeo.y(), 1920.0, 1080.0)});
        QVERIFY(!ctrl.isOverlaySuppressed(overlay));
        ctrl.onFullscreenWindowsChanged({});

        // Excluded real active class auto-pauses while it covers the monitor.
        ctrl.onActiveWindowRectChanged(QStringLiteral("excludedapp"), false, scrGeo);
        QVERIFY(ctrl.m_autoPausedByMedia);
        QVERIFY(ctrl.isOverlaySuppressed(overlay));

        // Explicit clear payload from the bridge clears active state.
        ctrl.m_dbusBridge.updateActiveWindowRect(QStringLiteral(""), false, 0, 0, 0, 0);
        QVERIFY(ctrl.m_activeWindowClass.isEmpty());
        QVERIFY(!ctrl.m_activeWindowFullScreen);
        QVERIFY(!ctrl.m_activeWindowRect.isValid() || ctrl.m_activeWindowRect.isEmpty());
        QVERIFY(!ctrl.m_autoPausedByMedia);
        QVERIFY(!ctrl.isOverlaySuppressed(overlay));
    }

    void testRuntimeScriptCacheCleanupSeam()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);
        const QString cacheDir =
            QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
            QStringLiteral("/kwin-bridge");
        QVERIFY(QDir().mkpath(cacheDir));
        const QString scriptPath = cacheDir + QStringLiteral("/main.js");
        QFile file(scriptPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("// test");
        file.close();
        QVERIFY(QFileInfo::exists(scriptPath));
        ctrl.m_runtimeKWinScriptPath = scriptPath;
        ctrl.unloadDynamicKWinBridge();
        QVERIFY(!QFileInfo::exists(scriptPath));
        QVERIFY(!QFileInfo::exists(cacheDir));
        QVERIFY(ctrl.m_runtimeKWinScriptPath.isEmpty());
    }

    void testLegacyRuntimeScriptCacheCleanup()
    {
        const QString cacheBase =
            QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        QVERIFY(!cacheBase.isEmpty());
        const QString legacyDir = cacheBase + QStringLiteral("/linux-snow/kwin-bridge");
        QVERIFY(QDir().mkpath(legacyDir));
        const QString legacyPath = legacyDir + QStringLiteral("/main.js");
        {
            QFile file(legacyPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("// legacy");
        }
        QVERIFY(QFileInfo::exists(legacyPath));

        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);
        QVERIFY(!ctrl.m_overlays.empty());
        QVERIFY(!QFileInfo::exists(legacyPath));
        QVERIFY(!QFileInfo::exists(legacyDir));
        QVERIFY(!QFileInfo::exists(cacheBase + QStringLiteral("/linux-snow")));
    }

    void testNoAccumulationFileWrittenOnStartOrExit()
    {
        const QString stateHome = qEnvironmentVariable("XDG_STATE_HOME");
        QVERIFY(!stateHome.isEmpty());
        const QString dir = stateHome + QStringLiteral("/linux-snow");
        const QString path = dir + QStringLiteral("/accumulation.json");
        QDir().mkpath(dir);
        QFile::remove(path);

        {
            AppController ctrl;
            ctrl.start(false, false, 0, QString(), false);
            QVERIFY(!ctrl.m_overlays.empty());
        }
        QVERIFY2(!QFileInfo::exists(path),
                 "AppController must not write accumulation.json");
    }

    void testRealConfigMtimeUntouchedByIsolation()
    {
        const QString realConfig =
            QDir::homePath() + QStringLiteral("/.config/linux-snow/config.json");
        const bool existedBefore = QFileInfo::exists(realConfig);
        const QDateTime mtimeBefore = QFileInfo(realConfig).lastModified();

        QVERIFY(QFileInfo(SnowConfig::configFilePath()).absoluteFilePath() !=
                QFileInfo(realConfig).absoluteFilePath());

        AppController ctrl;
        ctrl.start(false, false, 0, QStringLiteral("Blizzard"), false);
        QVERIFY(!ctrl.m_overlays.empty());

        const QFileInfo afterInfo(realConfig);
        if (existedBefore) {
            QVERIFY(afterInfo.exists());
            QCOMPARE(afterInfo.lastModified(), mtimeBefore);
        } else {
            QVERIFY(!afterInfo.exists());
        }
    }

    void testGpuComputeMinimizedWindowRestoresSnow()
    {
        QSurfaceFormat fmt;
        fmt.setVersion(4, 3);
        fmt.setProfile(QSurfaceFormat::CoreProfile);
        fmt.setRenderableType(QSurfaceFormat::OpenGL);
        QOpenGLContext ctx;
        ctx.setFormat(fmt);
        const bool reqCompute = qEnvironmentVariableIsSet("LINUX_SNOW_REQUIRE_COMPUTE");
        if (!ctx.create() || ctx.format().majorVersion() < 4 ||
            (ctx.format().majorVersion() == 4 && ctx.format().minorVersion() < 3)) {
            if (reqCompute) QFAIL("GL 4.3 context unavailable under LINUX_SNOW_REQUIRE_COMPUTE");
            QSKIP("GL 4.3 context unavailable");
        }
        QOffscreenSurface surface;
        surface.setFormat(ctx.format());
        surface.create();
        if (!surface.isValid() || !ctx.makeCurrent(&surface)) {
            if (reqCompute) QFAIL("Failed to make GL 4.3 context current");
            QSKIP("Failed to make GL 4.3 context current");
        }

        QOpenGLFunctions *f = ctx.functions();
        GLuint quadVbo = 0, instanceVbo = 0, snowVao = 0, heightTex = 0;
        f->glGenBuffers(1, &quadVbo);
        f->glGenBuffers(1, &instanceVbo);
        const float quad[12] = {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1};
        f->glBindBuffer(GL_ARRAY_BUFFER, quadVbo);
        f->glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
        f->glBindBuffer(GL_ARRAY_BUFFER, 0);

        GpuComputeBackend backend;
        QVERIFY(backend.initialize(quadVbo));

        SnowConfig cfg;
        cfg.computeShaderEnabled = true;
        cfg.windowSnowEnabled = true;
        cfg.meltRate = 0.0f;
        cfg.windStrength = 0.0f;
        cfg.autoGustsEnabled = false;
        cfg.accumulationHeightLimit = 24.0f;
        cfg.windowPileHeightLimit = 18.0f;

        SnowSimulation sim;
        sim.resize(QRectF(0.0, 0.0, 1280.0, 720.0));
        sim.applyConfig(cfg);
        sim.setComputeMode(true);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("gpu-min-win");
        win.rect = QRectF(200.0, 200.0, 600.0, 320.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});
        QCOMPARE(static_cast<int>(sim.surfaces().size()), 2);

        int heightTexWidth = 0;
        size_t instanceCap = 0;
        GlobalSleighState sleigh;
        auto noopAccum = [](int) {};
        auto noopSnow = [](int, GLuint, float, float) {};
        QVERIFY(backend.stepAndDraw(1.0f / 60.0f, 1, false, 1280.0f, 720.0f, cfg, sleigh, sim,
                                    heightTex, heightTexWidth, instanceVbo, instanceCap, snowVao,
                                    noopAccum, noopSnow));

        // Read back initial GPU snow on the window row.
        backend.readbackHeights(sim);
        double beforeMass = 0.0;
        for (float h : sim.surfaces()[1].heights) beforeMass += h;
        QVERIFY2(beforeMass > 10.0, qPrintable(QStringLiteral("beforeMass=%1").arg(beforeMass)));

        // Minimize window -> GPU caches its live heights before row 1 is cleared.
        sim.setWindowsGlobal({});
        QCOMPARE(static_cast<int>(sim.surfaces().size()), 1);
        QVERIFY(backend.stepAndDraw(1.0f / 60.0f, 1, false, 1280.0f, 720.0f, cfg, sleigh, sim,
                                    heightTex, heightTexWidth, instanceVbo, instanceCap, snowVao,
                                    noopAccum, noopSnow));

        // Un-minimize window -> GPU restores cached snow onto row 1.
        sim.setWindowsGlobal({win});
        QCOMPARE(static_cast<int>(sim.surfaces().size()), 2);
        QVERIFY(backend.stepAndDraw(1.0f / 60.0f, 1, false, 1280.0f, 720.0f, cfg, sleigh, sim,
                                    heightTex, heightTexWidth, instanceVbo, instanceCap, snowVao,
                                    noopAccum, noopSnow));
        backend.readbackHeights(sim);
        double afterMass = 0.0;
        for (float h : sim.surfaces()[1].heights) afterMass += h;
        QVERIFY2(std::abs(afterMass - beforeMass) <= 5.0,
                 qPrintable(QStringLiteral("before=%1 after=%2").arg(beforeMass).arg(afterMass)));

        backend.destroy();
        if (heightTex) f->glDeleteTextures(1, &heightTex);
        f->glDeleteBuffers(1, &instanceVbo);
        f->glDeleteBuffers(1, &quadVbo);
        ctx.doneCurrent();
    }
};

QTEST_MAIN(TestAppController)
#include "test_app_controller.moc"
