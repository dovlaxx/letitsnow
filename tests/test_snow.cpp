#include "Config.h"
#include "DBusBridge.h"
#include "GpuEnv.h"
#include "SnowSimulation.h"
#include "WlrootsBridge.h"

#include <QDate>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <cmath>

class TestLinuxSnow : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testConfigClampAndRoundtrip();
    void testSeasonalScheduleWindow();
    void testDBusBridgeJsonAndControls();
    void testSimulationPhysicsAndDeltaTime();
    void testSimulationOcclusionAndAccumulationClamp();
    void testAccumulationGrowsAndCursorString();
    void testDockSnapAndIdleCursorCap();
    void testWindModesAndManualGust();
    void testWindowShakeAvalancheAndIcicles();
    void testShakeClumpsDropToGroundWithoutFading();
    void testComputeShakeAndFastPathDrag();
    void testWindowSnowSurvivesSlowRebuild();
    void testPausedStartupSeedsInstances();
    void testGiftDropsAndCustomPresets();
    void testGiftClickToggleAndAirborneClick();
    void testSleighTrailDoesNotWrapAcrossScreen();
    void testUpwardWindowDragScoopsSnow();
    void testWindowSnowDisableAndAutoGustToggle();
    void testCompactDbusAndWlrootsParsers();
    void testDimmingConfigGustDriftAndHorizontalShedding();
    void testHybridGpuEnvironmentSelection();
    void testIdleMonitorConfigAndTopExposedSpans();
    void testShakeClumpSizeMatchesAccumulatedDepth();
    void testTitlebarButtonDetectionAndReserves();
    void testDBusPayloadLimits();
};

void TestLinuxSnow::testConfigClampAndRoundtrip()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QByteArray oldXdg = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());

    SnowConfig cfg;
    cfg.flakeDensity = 99999;
    cfg.flakeScale = 5.0f;
    cfg.snowflakeStyle = 9;
    cfg.icicleScale = 9.0f;
    cfg.lightsScale = 0.1f;
    cfg.sleighScale = 9.0f;
    cfg.snowmanCorner = 7;
    cfg.overlayBrightness = 0.05f;
    cfg.fallSpeed = 12.0f;
    cfg.windStrength = -2.0f;
    cfg.parallaxDepth = 5.0f;
    cfg.mouseRepulsionRadius = 5.0f;
    cfg.mouseRepulsionForce = 9000.0f;
    cfg.accumulationHeightLimit = 250.0f;
    cfg.taskbarOffset = 999;
    cfg.meltRate = -1.0f;
    cfg.lightsTop = false;
    cfg.lightsBottom = true;
    cfg.lightsLeft = true;
    cfg.lightsRight = false;
    cfg.twinkleSpeed = 99.0f;
    cfg.cornerFrostOpacity = 1.5f;
    cfg.reindeerEnabled = false;
    cfg.reindeerIntervalSec = 2.0f;
    cfg.giftMaxCount = 99;
    cfg.giftScale = 9.0f;
    cfg.giftFallSpeed = 0.1f;
    cfg.giftClickEnabled = false;
    cfg.maxFps = 999;
    cfg.vsyncEnabled = false;
    cfg.computeShaderEnabled = true;
    cfg.perfDebugEnabled = true;
    cfg.behindWindows = true;
    cfg.decorPrimaryOnly = true;
    cfg.lightsWindEnabled = false;
    cfg.treeWindEnabled = false;
    cfg.snowmanWindEnabled = false;
    cfg.accentColorSync = false;
    cfg.customAccentColor = QStringLiteral("not-a-color");
    cfg.disabledMonitors = {QStringLiteral(" DP-1 "), QString(), QStringLiteral("DP-1"), QStringLiteral("HDMI-A-1")};
    cfg.cursorAccumulationEnabled = false;
    cfg.linkMeltToFallRate = true;
    cfg.clamp();

    QCOMPARE(cfg.flakeDensity, 4000);
    QCOMPARE(cfg.flakeScale, 2.5f);
    QCOMPARE(cfg.fallSpeed, 3.0f);
    QCOMPARE(cfg.windStrength, 0.0f);
    QCOMPARE(cfg.parallaxDepth, 2.0f);
    QCOMPARE(cfg.mouseRepulsionRadius, 20.0f);
    QCOMPARE(cfg.mouseRepulsionForce, 1200.0f);
    QCOMPARE(cfg.accumulationHeightLimit, 120.0f);
    QCOMPARE(cfg.taskbarOffset, 200);
    QCOMPARE(cfg.meltRate, 0.0f);
    QCOMPARE(cfg.twinkleSpeed, 8.0f);
    QCOMPARE(cfg.cornerFrostOpacity, 0.8f);
    QCOMPARE(cfg.reindeerIntervalSec, 10.0f);
    QCOMPARE(cfg.giftMaxCount, 8);
    QCOMPARE(cfg.giftScale, 2.5f);
    QCOMPARE(cfg.giftFallSpeed, 0.4f);
    QCOMPARE(cfg.maxFps, 240);
    QCOMPARE(cfg.customAccentColor, QStringLiteral("#3daee9"));

    cfg.customAccentColor = QStringLiteral("#A855F7");
    cfg.clamp();
    QCOMPARE(cfg.customAccentColor, QStringLiteral("#a855f7"));

    QVERIFY(cfg.save());
    const SnowConfig loaded = SnowConfig::load();
    QCOMPARE(loaded.flakeDensity, 4000);
    QCOMPARE(loaded.vsyncEnabled, false);
    QCOMPARE(loaded.computeShaderEnabled, true);
    QCOMPARE(loaded.perfDebugEnabled, true);
    QCOMPARE(loaded.accentColorSync, false);
    QCOMPARE(loaded.customAccentColor, QStringLiteral("#a855f7"));
    QCOMPARE(loaded.behindWindows, true);
    QCOMPARE(loaded.decorPrimaryOnly, true);
    QCOMPARE(loaded.lightsWindEnabled, false);
    QCOMPARE(loaded.treeWindEnabled, false);
    QCOMPARE(loaded.snowmanWindEnabled, false);
    QCOMPARE(loaded.disabledMonitors, (QStringList{QStringLiteral("DP-1"), QStringLiteral("HDMI-A-1")}));
    QCOMPARE(loaded.flakeScale, 2.5f);
    QCOMPARE(loaded.lightsTop, false);
    QCOMPARE(loaded.lightsBottom, true);
    QCOMPARE(loaded.lightsLeft, true);
    QCOMPARE(loaded.lightsRight, false);
    QCOMPARE(loaded.reindeerEnabled, false);
    QCOMPARE(loaded.taskbarOffset, 200);
    QCOMPARE(loaded.cursorAccumulationEnabled, false);
    QCOMPARE(loaded.linkMeltToFallRate, true);
    QCOMPARE(loaded.giftClickEnabled, false);

    // Legacy v1 config migration should auto-save configVersion: 2
    {
        QFile f(SnowConfig::configFilePath());
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(R"({"flakeDensity":900,"meltRate":0.5,"lightsEnabled":false})");
        f.close();

        const SnowConfig migrated = SnowConfig::load();
        QCOMPARE(migrated.flakeDensity, 900);
        QCOMPARE(migrated.meltRate, SnowConfig{}.meltRate); // v1 meltRate ignored in favor of current default
        QCOMPARE(migrated.lightsTop, false);

        QFile rf(SnowConfig::configFilePath());
        QVERIFY(rf.open(QIODevice::ReadOnly));
        const QJsonDocument mdoc = QJsonDocument::fromJson(rf.readAll());
        QCOMPARE(mdoc.object().value("configVersion").toInt(), 11);
    }

    {
        QFile fv5(SnowConfig::configFilePath());
        QVERIFY(fv5.open(QIODevice::WriteOnly | QIODevice::Truncate));
        fv5.write(R"({"configVersion":5,"flakeDensity":1200,"meltRate":0.045,"accumulationHeightLimit":18.0,"accentColorSync":false,"mouseRepulsionRadius":52.0,"mouseRepulsionForce":580.0})");
        fv5.close();
        const SnowConfig upgradedV5 = SnowConfig::load();
        QCOMPARE(upgradedV5.flakeDensity, 600);
        QCOMPARE(upgradedV5.meltRate, 0.012f);
        QCOMPARE(upgradedV5.accumulationHeightLimit, 24.0f);
        QCOMPARE(upgradedV5.accentColorSync, true);
        QCOMPARE(upgradedV5.mouseRepulsionRadius, 84.0f);
        QCOMPARE(upgradedV5.mouseRepulsionForce, 860.0f);
    }

    {
        QFile f2(SnowConfig::configFilePath());
        QVERIFY(f2.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f2.write(R"({"configVersion":4,"meltRate":0.09,"cornerFrostOpacity":0.22,"treeScale":1.0})");
        f2.close();
        const SnowConfig upgraded = SnowConfig::load();
        QCOMPARE(upgraded.meltRate, 0.09f);
        QCOMPARE(upgraded.cornerFrostOpacity, 0.22f);
        QCOMPARE(upgraded.treeScale, SnowConfig{}.treeScale);
    }

    {
        QFile f3(SnowConfig::configFilePath());
        QVERIFY(f3.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f3.write(R"({"configVersion":2,"meltRate":0.09,"cornerFrostOpacity":0.22})");
        f3.close();
        const SnowConfig upgradedV2 = SnowConfig::load();
        QCOMPARE(upgradedV2.meltRate, SnowConfig{}.meltRate);
        QCOMPARE(upgradedV2.cornerFrostOpacity, 0.0f);
    }

    if (oldXdg.isEmpty()) {
        qunsetenv("XDG_CONFIG_HOME");
    } else {
        qputenv("XDG_CONFIG_HOME", oldXdg);
    }
}

void TestLinuxSnow::testDBusBridgeJsonAndControls()
{
    DBusBridge bridge;
    QSignalSpy winSpy(&bridge, &DBusBridge::windowsChanged);
    QSignalSpy connSpy(&bridge, &DBusBridge::bridgeConnectedChanged);

    // Invalid JSON should still mark bridge traffic, but not emit windowsChanged
    bridge.updateWindowsJson(QStringLiteral("{not-an-array"));
    QCOMPARE(connSpy.count(), 1);
    QCOMPARE(winSpy.count(), 0);
    QVERIFY(bridge.hasKWinBridgeTraffic());

    // Valid array with one tiny window (filtered) and two unsorted windows
    const QString json = QStringLiteral(R"([
        {"id":"tiny","x":0,"y":0,"w":20,"h":15,"stack":0},
        {"id":"top","x":300,"y":200,"w":500,"h":400,"stack":10},
        {"id":"bottom","x":100,"y":250,"w":600,"h":400,"stack":2}
    ])");
    bridge.updateWindowsJson(json);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);

    const auto windows = winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>();
    QCOMPARE(windows.size(), 2);
    QCOMPARE(windows[0].id, QStringLiteral("bottom"));
    QCOMPARE(windows[1].id, QStringLiteral("top"));

    // Identical geometry after a move (forceResync / delta -> 0) must not emit spurious changes
    const QString movedJson = QStringLiteral(R"([
        {"id":"top","x":310,"y":200,"w":500,"h":400,"stack":10},
        {"id":"bottom","x":100,"y":250,"w":600,"h":400,"stack":2}
    ])");
    bridge.updateWindowsJson(movedJson);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    const auto movedWin = winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>();
    QCOMPARE(movedWin[1].delta, QPointF(10.0, 0.0));
    QVERIFY(movedWin[1].hasPrevious);
    bridge.updateWindowsJson(movedJson);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 0);

    QSignalSpy pauseSpy(&bridge, &DBusBridge::togglePauseRequested);
    QSignalSpy setPauseSpy(&bridge, &DBusBridge::setPausedRequested);
    QSignalSpy clearSpy(&bridge, &DBusBridge::clearSnowRequested);
    QSignalSpy reindeerSpy(&bridge, &DBusBridge::triggerReindeerRequested);
    QSignalSpy settingsSpy(&bridge, &DBusBridge::openSettingsRequested);
    QSignalSpy quitSpy(&bridge, &DBusBridge::quitRequested);
    QSignalSpy activeRectSpy(&bridge, &DBusBridge::activeWindowRectChanged);

    bridge.togglePause();
    bridge.setPaused(true);
    bridge.clearSnow();
    bridge.triggerReindeer();
    bridge.openSettings();
    bridge.quit();
    bridge.updateActiveWindowRect(QStringLiteral("firefox"), true, 1920, 0, 1920, 1080);

    QCOMPARE(pauseSpy.count(), 1);
    QCOMPARE(setPauseSpy.count(), 1);
    QCOMPARE(setPauseSpy.at(0).at(0).toBool(), true);
    QCOMPARE(clearSpy.count(), 1);
    QCOMPARE(reindeerSpy.count(), 1);
    QCOMPARE(settingsSpy.count(), 1);
    QCOMPARE(quitSpy.count(), 1);
    QCOMPARE(activeRectSpy.count(), 1);
    QCOMPARE(activeRectSpy.at(0).at(2).toRectF(), QRectF(1920.0, 0.0, 1920.0, 1080.0));
}

void TestLinuxSnow::testSimulationPhysicsAndDeltaTime()
{
    SnowSimulation sim60;
    SnowSimulation sim240;
    const QRectF screen(0.0, 0.0, 1920.0, 1080.0);
    sim60.resize(screen);
    sim240.resize(screen);

    SnowConfig cfg;
    cfg.flakeDensity = 250;
    cfg.reindeerEnabled = true;
    sim60.applyConfig(cfg);
    sim240.applyConfig(cfg);

    QCOMPARE(static_cast<int>(sim60.instances().size()), 250);

    sim60.setCursorGlobal(QPointF(960.0, 540.0));
    sim240.setCursorGlobal(QPointF(960.0, 540.0));

    GlobalSleighState sleigh;
    sleigh.active = true;
    sleigh.globalX = 600.0f;
    sleigh.globalY = 220.0f;

    for (int i = 0; i < 10; ++i) {
        sim60.step(0.016f, sleigh);
        for (int sub = 0; sub < 4; ++sub) {
            sim240.step(0.004f, sleigh);
        }
    }

    QVERIFY(std::abs(sim60.elapsedTime() - sim240.elapsedTime()) < 1e-4f);
    // Sleigh stardust particles should be appended beyond 250 snowflakes
    QVERIFY(sim60.instances().size() > 250);

    for (const SnowInstanceData &inst : sim60.instances()) {
        QVERIFY(std::isfinite(inst.x));
        QVERIFY(std::isfinite(inst.y));
        QVERIFY(std::isfinite(inst.alpha));
    }
}

void TestLinuxSnow::testSimulationOcclusionAndAccumulationClamp()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

    WindowSurfaceInfo lower;
    lower.id = QStringLiteral("lower");
    lower.rect = QRectF(100.0, 300.0, 800.0, 500.0);
    lower.stackingOrder = 1;

    WindowSurfaceInfo upper;
    upper.id = QStringLiteral("upper");
    upper.rect = QRectF(400.0, 200.0, 300.0, 300.0);
    upper.stackingOrder = 2;

    sim.setWindowsGlobal({lower, upper});
    QCOMPARE(static_cast<int>(sim.surfaces().size()), 3); // bottom + 2 windows

    const AccumSurface &lowerSurf = sim.surfaces()[1];
    QCOMPARE(lowerSurf.id, QStringLiteral("lower"));

    // Bin at localX=200 (bin index ~50) is exposed; localX=550 (bin index ~225) is covered by upper
    const int exposedBin = (200 - 100) / SnowSimulation::kBinWidthPx;
    const int coveredBin = (550 - 100) / SnowSimulation::kBinWidthPx;
    const int rightExposedBin = (800 - 100) / SnowSimulation::kBinWidthPx;

    QCOMPARE(lowerSurf.visibility[exposedBin], 1.0f);
    QCOMPARE(lowerSurf.visibility[coveredBin], 0.0f);
    QCOMPARE(lowerSurf.visibility[rightExposedBin], 1.0f);

    // Partial bottom-edge occlusion: upper window (400..700, y 200..500) covers middle of bottom-edge y=800?
    // Move upper down to intersect lower's bottom edge y=800 -> lower should split into 2 exposed spans [100..400] & [700..900]
    upper.rect = QRectF(400.0, 400.0, 300.0, 450.0);
    sim.setWindowsGlobal({lower, upper});
    const AccumSurface &splitLower = sim.surfaces()[1];
    QVERIFY(splitLower.bottomVisible);
    QCOMPARE(static_cast<int>(splitLower.bottomExposedSpans.size()), 2);
    QCOMPARE(splitLower.bottomExposedSpans[0].x1, 100.0f);
    QCOMPARE(splitLower.bottomExposedSpans[0].x2, 400.0f);
    QCOMPARE(splitLower.bottomExposedSpans[1].x1, 700.0f);
    QCOMPARE(splitLower.bottomExposedSpans[1].x2, 900.0f);

    // Disable accumulation -> surfaces cleared
    SnowConfig cfg;
    cfg.accumulationHeightLimit = 0.0f;
    sim.applyConfig(cfg);
    for (const AccumSurface &s : sim.surfaces()) {
        for (float h : s.heights) {
            QCOMPARE(h, 0.0f);
        }
    }
}

void TestLinuxSnow::testAccumulationGrowsAndCursorString()
{
    DBusBridge bridge;
    QSignalSpy cursorSpy(&bridge, &DBusBridge::cursorMoved);
    bridge.updateCursorPos(QStringLiteral("500,325.5"));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 1);
    QCOMPARE(cursorSpy.takeFirst().at(0).toPointF(), QPointF(500.0, 325.5));

    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg; // default meltRate = 0.045f, windStrength = 1.0f
    sim.applyConfig(cfg);
    sim.setCursorGlobal(QPointF(960.0, 540.0));

    GlobalSleighState sleigh;
    // Simulate 20 seconds at 60Hz
    for (int f = 0; f < 1200; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }

    QVERIFY(sim.hasAnyAccumulatedSnow());
    float maxH = 0.0f;
    for (float h : sim.surfaces().at(0).heights) {
        maxH = std::max(maxH, h);
    }
    QVERIFY2(maxH > 0.5f, "Default snow accumulation should grow visibly above 0.5 px");
    QVERIFY2(maxH < 12.0f, "Default equilibrium should keep accumulation at a small level");
    QVERIFY(std::abs(sim.currentTimeWindBase()) > 1.0f);
}

void TestLinuxSnow::testDockSnapAndIdleCursorCap()
{
    DBusBridge bridge;
    QSignalSpy dockSpy(&bridge, &DBusBridge::docksChanged);
    bridge.updateDocksJson(QStringLiteral(R"([{"x":0,"y":1038,"w":1920,"h":42}])"));
    bridge.flushPendingUpdates();
    QCOMPARE(dockSpy.count(), 1);
    const auto docks = dockSpy.takeFirst().at(0).value<QVector<QRectF>>();
    QCOMPARE(docks.size(), 1);

    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.autoDetectTaskbar = true;
    sim.applyConfig(cfg);
    sim.setDocksGlobal(docks);
    QCOMPARE(sim.bottomSurfaceY(), 1044.0f);

    // Hold cursor still for > 15s -> no shield when still, and __cursor__ shelf activates after 15s
    sim.setCursorGlobal(QPointF(500.0, 400.0));
    bool active = true;
    float cx = 0.0f, cy = 0.0f, cvx = 0.0f, cvy = 0.0f;
    sim.queryCursorState(active, cx, cy, cvx, cvy);
    QVERIFY(!active);

    // Moving cursor activates snow deflection temporarily
    sim.setCursorGlobal(QPointF(540.0, 400.0));
    sim.queryCursorState(active, cx, cy, cvx, cvy);
    QVERIFY(active);

    GlobalSleighState sleigh;
    for (int f = 0; f < 960; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    bool hasCursorSurf = false;
    for (const AccumSurface &s : sim.surfaces()) {
        if (s.id == QStringLiteral("__cursor__")) {
            hasCursorSurf = true;
        }
    }
    QVERIFY(hasCursorSurf);

    // Moving cursor away removes __cursor__ shelf and sheds snow burst
    sim.setCursorGlobal(QPointF(620.0, 400.0));
    bool stillHasCursorSurf = false;
    for (const AccumSurface &s : sim.surfaces()) {
        if (s.id == QStringLiteral("__cursor__")) {
            stillHasCursorSurf = true;
        }
    }
    QVERIFY(!stillHasCursorSurf);

    // Disabling cursorAccumulationEnabled prevents __cursor__ shelf even after 16s still
    cfg.cursorAccumulationEnabled = false;
    sim.applyConfig(cfg);
    for (int f = 0; f < 960; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    bool disabledHasCursor = false;
    for (const AccumSurface &s : sim.surfaces()) {
        if (s.id == QStringLiteral("__cursor__")) {
            disabledHasCursor = true;
        }
    }
    QVERIFY(!disabledHasCursor);

    // Linked melt scales proportionally with flakeDensity * fallSpeed
    cfg.flakeDensity = 300;
    cfg.fallSpeed = 1.0f;
    cfg.linkMeltToFallRate = true;
    sim.applyConfig(cfg);
    QVERIFY(std::abs(sim.effectiveMeltMultiplier() - 0.5f * sim.postGustMeltMultiplier()) < 0.02f);
}

void TestLinuxSnow::testWindModesAndManualGust()
{
    DBusBridge bridge;
    QSignalSpy gustSpy(&bridge, &DBusBridge::triggerGustRequested);
    bridge.triggerGust();
    QCOMPARE(gustSpy.count(), 1);

    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    GlobalSleighState sleigh;

    SnowConfig cfg;
    cfg.windStrength = 1.5f;
    cfg.windMode = 1; // Left -> Right
    sim.applyConfig(cfg);
    sim.step(1.0f / 60.0f, sleigh);
    QVERIFY(sim.currentTimeWindBase() > 5.0f);

    cfg.windMode = 2; // Right -> Left
    sim.applyConfig(cfg);
    sim.step(1.0f / 60.0f, sleigh);
    QVERIFY(sim.currentTimeWindBase() < -5.0f);

    cfg.windMode = 3; // Calm
    sim.applyConfig(cfg);
    sim.step(1.0f / 60.0f, sleigh);
    QVERIFY(std::abs(sim.currentTimeWindBase()) < 15.0f);

    cfg.windMode = 0;
    sim.applyConfig(cfg);
    sim.triggerGust();
    for (int f = 0; f < 30; ++f) {
        sim.step(0.05f, sleigh);
    }
    QVERIFY(sim.currentGustFactor() > 0.25f);
}

void TestLinuxSnow::testWindowShakeAvalancheAndIcicles()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 1800;
    cfg.meltRate = 0.01f;
    cfg.iciclesEnabled = true;
    cfg.windowShakeAvalanche = true;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("shakewin");
    win.rect = QRectF(400.0, 260.0, 600.0, 420.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});

    GlobalSleighState sleigh;
    for (int f = 0; f < 600; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }

    QVERIFY(sim.topIcicleGrowth() > 0.05f);

    float maxBefore = 0.0f;
    QVERIFY(sim.surfaces().size() >= 2);
    for (float h : sim.surfaces()[1].heights) {
        maxBefore = std::max(maxBefore, h);
    }
    QVERIFY(maxBefore > 0.2f);
    QVERIFY(sim.surfaces()[1].icicleGrowth > 0.02f);

    // Smooth unidirectional drag (12 steps) + slow reversed drag after pause should carry snow without shedding
    for (int i = 1; i <= 12; ++i) {
        win.rect.moveLeft(400.0 + i * 24.0);
        sim.setWindowsGlobal({win});
    }
    for (int f = 0; f < 30; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    win.rect.moveLeft(640.0);
    sim.setWindowsGlobal({win});
    float maxAfterDrag = 0.0f;
    for (float h : sim.surfaces()[1].heights) {
        maxAfterDrag = std::max(maxAfterDrag, h);
    }
    QVERIFY(maxAfterDrag >= maxBefore * 0.75f);

    // Shake window horizontally rapidly -> should shed snow immediately
    for (int i = 0; i < 6; ++i) {
        win.rect.moveLeft((i % 2 == 0) ? 540.0 : 320.0);
        sim.setWindowsGlobal({win});
    }

    float maxAfter = 0.0f;
    for (float h : sim.surfaces()[1].heights) {
        maxAfter = std::max(maxAfter, h);
    }
    QCOMPARE(maxAfter, 0.0f);
    sim.step(1.0f / 60.0f, sleigh);
    QVERIFY(sim.instances().size() > static_cast<size_t>(cfg.flakeDensity) + 10);

    cfg.iciclesEnabled = false;
    sim.applyConfig(cfg);
    const float growthBeforeDisable = sim.topIcicleGrowth();
    for (int f = 0; f < 180; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.topIcicleGrowth() < growthBeforeDisable);
    QCOMPARE(sim.topIcicleGrowth(), 0.0f);
}

void TestLinuxSnow::testShakeClumpsDropToGroundWithoutFading()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 1800;
    cfg.meltRate = 0.0f;
    cfg.windStrength = 0.0f;
    cfg.windowShakeAvalanche = true;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("ground-shake");
    win.rect = QRectF(400.0, 260.0, 600.0, 420.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    QCOMPARE(static_cast<int>(sim.surfaces().size()), 2);

    GlobalSleighState sleigh;
    for (int f = 0; f < 600; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.surfaces()[1].hasSnow);

    // Rapid horizontal shake sheds the window snow.
    for (int i = 0; i < 6; ++i) {
        win.rect.moveLeft((i % 2 == 0) ? 520.0 : 280.0);
        sim.setWindowsGlobal({win});
    }
    sim.step(1.0f / 60.0f, sleigh);

    const size_t flakeCount = static_cast<size_t>(cfg.flakeDensity);
    QVERIFY(sim.instances().size() > flakeCount + 10);

    // After 1 s the shed clumps must still be falling with constant alpha (no fade-out).
    for (int f = 0; f < 60; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.instances().size() >= flakeCount + 10);
    for (size_t i = flakeCount; i < sim.instances().size(); ++i) {
        QVERIFY2(sim.instances()[i].y > 420.0f, "Shake clumps should fall downward under gravity");
        QVERIFY2(sim.instances()[i].alpha > 0.85f,
                 "Shake clumps must keep constant opacity while airborne instead of fading out");
    }

    // Eventually every clump reaches the ground and is removed (deposited on the bottom surface).
    for (int f = 0; f < 360; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QCOMPARE(sim.instances().size(), flakeCount);
}

void TestLinuxSnow::testComputeShakeAndFastPathDrag()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    sim.setComputeMode(true);

    SnowConfig cfg;
    cfg.windowShakeAvalanche = true;
    sim.applyConfig(cfg);

    WindowSurfaceInfo w;
    w.id = QStringLiteral("gpuwin");
    w.rect = QRectF(300.0, 240.0, 500.0, 360.0);
    w.stackingOrder = 1;
    sim.setWindowsGlobal({w});
    QCOMPARE(sim.consumeGpuAvalancheMask(), 0u);

    // Unidirectional drag hits fast-path and keeps GPU avalanche mask clean
    for (int i = 1; i <= 4; ++i) {
        w.rect.moveLeft(300.0 + i * 20.0);
        sim.setWindowsGlobal({w});
    }
    QCOMPARE(sim.consumeGpuAvalancheMask(), 0u);
    QVERIFY(sim.surfaces().size() == 2);
    QCOMPARE(sim.surfaces()[1].localX, 380.0f);

    // Rapid shake reversal in compute mode triggers GPU avalanche bit for row 1
    for (int i = 0; i < 6; ++i) {
        w.rect.moveLeft((i % 2 == 0) ? 520.0 : 280.0);
        sim.setWindowsGlobal({w});
    }
    const uint32_t mask = sim.consumeGpuAvalancheMask();
    QVERIFY((mask & (1u << 1)) != 0u);
    QCOMPARE(sim.consumeGpuAvalancheMask(), 0u);

    // Compute-mode auxiliary clumps must also keep constant alpha while falling
    // and disappear only when they reach the ground (no mid-air fade-out).
    GlobalSleighState sleigh;
    sim.stepGpuAux(1.0f / 60.0f, sleigh);
    QVERIFY(!sim.sparkleInstances().empty());
    for (const SnowInstanceData &inst : sim.sparkleInstances()) {
        QVERIFY2(inst.alpha > 0.85f, "Compute-path shake clumps must not fade in mid-air");
    }
    for (int f = 0; f < 60; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
    }
    QVERIFY(!sim.sparkleInstances().empty());
    for (const SnowInstanceData &inst : sim.sparkleInstances()) {
        QVERIFY(inst.y > 420.0f);
        QVERIFY(inst.alpha > 0.85f);
    }
    for (int f = 0; f < 360; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
    }
    QCOMPARE(sim.sparkleInstances().size(), size_t(0));
}

void TestLinuxSnow::testWindowSnowSurvivesSlowRebuild()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 1800;
    cfg.meltRate = 0.0f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo winA;
    winA.id = QStringLiteral("win-a");
    winA.rect = QRectF(300.0, 240.0, 600.0, 400.0);
    winA.stackingOrder = 1;
    sim.setWindowsGlobal({winA});

    GlobalSleighState sleigh;
    for (int f = 0; f < 600; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }

    QVERIFY(sim.surfaces().size() >= 2);
    QVERIFY(sim.surfaces()[1].hasSnow);
    float maxBefore = 0.0f;
    for (float h : sim.surfaces()[1].heights) {
        maxBefore = std::max(maxBefore, h);
    }
    QVERIFY(maxBefore > 0.2f);

    // Adding a second window forces the slow rebuild path; the existing surface is resampled and
    // must be marked hasSnow again so it continues to render and relax.
    WindowSurfaceInfo winB;
    winB.id = QStringLiteral("win-b");
    winB.rect = QRectF(1100.0, 480.0, 480.0, 300.0);
    winB.stackingOrder = 2;
    sim.setWindowsGlobal({winA, winB});

    bool foundA = false;
    bool foundB = false;
    for (const AccumSurface &surf : sim.surfaces()) {
        if (surf.id == QStringLiteral("win-a")) {
            foundA = true;
            float maxAfter = 0.0f;
            for (float h : surf.heights) {
                maxAfter = std::max(maxAfter, h);
            }
            QVERIFY(maxAfter > 0.2f);
            QVERIFY2(surf.hasSnow, "Resampled window surface must keep hasSnow set");
        } else if (surf.id == QStringLiteral("win-b")) {
            foundB = true;
            QVERIFY2(!surf.hasSnow, "Brand-new window surface should start without snow");
        }
    }
    QVERIFY(foundA);
    QVERIFY(foundB);
}

void TestLinuxSnow::testPausedStartupSeedsInstances()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 400;
    sim.applyConfig(cfg);

    // No step() has run yet (equivalent to launching with --paused).
    const auto &instances = sim.instances();
    QCOMPARE(static_cast<int>(instances.size()), 400);
    int visibleCount = 0;
    float minY = 1e9f;
    float maxY = -1e9f;
    for (const SnowInstanceData &inst : instances) {
        minY = std::min(minY, inst.y);
        maxY = std::max(maxY, inst.y);
        if (inst.alpha > 0.0f && inst.size > 0.0f) {
            ++visibleCount;
        }
    }
    QVERIFY2(minY < 200.0f && maxY > 800.0f,
             "Initial launch particles should be distributed across the full screen height");
    QVERIFY2(visibleCount > 300, "Initial instance buffer must contain spawned particles");
    QVERIFY2(sim.hasAnyAccumulatedSnow(),
             "Initial launch should seed light snow accumulation right away");

    // Rebuilding the pool while paused (e.g. density change) must also reseed instance data.
    cfg.flakeDensity = 250;
    sim.applyConfig(cfg);
    QCOMPARE(static_cast<int>(sim.instances().size()), 250);
    int visibleAfterRebuild = 0;
    float rebuildMinY = 1e9f;
    float rebuildMaxY = -1e9f;
    for (const SnowInstanceData &inst : sim.instances()) {
        rebuildMinY = std::min(rebuildMinY, inst.y);
        rebuildMaxY = std::max(rebuildMaxY, inst.y);
        if (inst.alpha > 0.0f && inst.size > 0.0f) {
            ++visibleAfterRebuild;
        }
    }
    QVERIFY2(rebuildMinY < 200.0f && rebuildMaxY > 800.0f,
             "Rebuilt startup pool should remain distributed across the full screen height");
    QVERIFY2(visibleAfterRebuild > 180, "Rebuilt pool must reseed the instance buffer");
}

void TestLinuxSnow::testGiftDropsAndCustomPresets()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.reindeerEnabled = true;
    cfg.sleighGiftDropEnabled = true;
    cfg.giftMaxCount = 6;
    cfg.giftScale = 1.25f;
    cfg.giftFallSpeed = 1.40f;
    sim.applyConfig(cfg);

    GlobalSleighState sleigh;
    sleigh.active = true;
    sleigh.globalX = 960.0f;
    sleigh.globalY = 180.0f;
    sleigh.flipX = false;

    sim.step(1.0f / 60.0f, sleigh);
    QCOMPARE(static_cast<int>(sim.giftDrops().size()), 1);
    QVERIFY(!sim.giftDrops()[0].landed);
    QVERIFY(sim.giftDrops()[0].sizeScale >= 0.55f && sim.giftDrops()[0].sizeScale <= 1.70f);
    QVERIFY(sim.giftDrops()[0].style >= 0 && sim.giftDrops()[0].style <= 3);
    QVERIFY(sim.giftDrops()[0].ribbonStyle >= 0 && sim.giftDrops()[0].ribbonStyle <= 3);
    QVERIFY(!(sim.giftDrops()[0].style == 0 && sim.giftDrops()[0].ribbonStyle == 2));
    QVERIFY(!(sim.giftDrops()[0].style == 1 && sim.giftDrops()[0].ribbonStyle == 3));
    QVERIFY(!(sim.giftDrops()[0].style == 2 && sim.giftDrops()[0].ribbonStyle == 3));
    QVERIFY(!(sim.giftDrops()[0].style == 3 && sim.giftDrops()[0].ribbonStyle == 2));
    QVERIFY(sim.giftDrops()[0].chuteStyle >= 0 && sim.giftDrops()[0].chuteStyle <= 3);
    QVERIFY(sim.giftDrops()[0].chuteColor >= 0 && sim.giftDrops()[0].chuteColor <= 2);
    QVERIFY(sim.giftDrops()[0].y > sleigh.globalY + 35.0f);

    sleigh.active = false;
    bool landedSawSparkles = false;
    for (int f = 0; f < 750; ++f) {
        sim.step(1.0f / 30.0f, sleigh);
        if (!sim.giftDrops().empty() && sim.giftDrops()[0].landed && sim.giftDrops()[0].life > 1.5f &&
            sim.giftDrops()[0].life < 4.5f) {
            for (const SnowInstanceData &inst : sim.instances()) {
                if (inst.depth < -0.5f && inst.depth > -1.5f) {
                    landedSawSparkles = true;
                    break;
                }
            }
        }
    }
    // Landed gift keeps shimmering sparkles and then fades out after maxLife
    QVERIFY(landedSawSparkles);
    QVERIFY(sim.giftDrops().empty());

    // Clicking an active gift requires cursor moving near it (stays unmapped when idle or absent)
    sleigh.active = true;
    sim.step(1.0f / 60.0f, sleigh);
    sleigh.active = false;
    QCOMPARE(static_cast<int>(sim.giftDrops().size()), 1);
    QRectF hitRect;
    QVERIFY(!sim.findHoveredGiftRect(cfg.giftScale, hitRect));
    sim.setCursorGlobal(QPointF(sim.giftDrops()[0].x - 12.0f, sim.giftDrops()[0].y - 12.0f));
    sim.setCursorGlobal(QPointF(sim.giftDrops()[0].x, sim.giftDrops()[0].y - 12.0f));
    QVERIFY(sim.findHoveredGiftRect(cfg.giftScale, hitRect));
    int hoveredIdx = -1;
    QVERIFY(sim.findHoveredGiftRect(cfg.giftScale, hitRect, &hoveredIdx));
    QCOMPARE(hoveredIdx, 0);
    for (int f = 0; f < 90; ++f) {
        sim.stepGpuAux(1.0f / 30.0f, sleigh);
    }
    QVERIFY(!sim.findHoveredGiftRect(cfg.giftScale, hitRect));
    const GiftDrop &movedGift = sim.giftDrops()[0];
    sim.setCursorGlobal(QPointF(movedGift.x, movedGift.y - 12.0f));
    QVERIFY(sim.triggerGiftClick(movedGift.x, movedGift.y - 12.0f, cfg.giftScale));
    QVERIFY(sim.giftDrops()[0].opening);
    for (int f = 0; f < 25; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.giftDrops().empty());
    QVERIFY(sim.sparkleInstances().size() <= 260);
    bool hasConfetti = false;
    bool hasStarSparks = false;
    for (const SnowInstanceData &inst : sim.sparkleInstances()) {
        if (inst.depth < -1.5f) hasConfetti = true;
        else if (inst.depth < -0.5f) hasStarSparks = true;
    }
    QVERIFY(hasConfetti);
    QVERIFY(hasStarSparks);

    // Custom preset save / list / load / delete
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QByteArray oldXdg = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());

    SnowConfig saved;
    saved.flakeDensity = 2400;
    saved.lightsTheme = 3;
    saved.lightsPattern = 1;
    saved.cornerFrostOpacity = 0.65f;
    saved.snowmanEnabled = true;
    saved.iciclesEnabled = true;
    saved.giftMaxCount = 7;
    saved.giftScale = 1.85f;
    saved.giftFallSpeed = 0.75f;
    QVERIFY(SnowConfig::saveCustomPreset(QStringLiteral("Nordic Frost"), saved));

    const QStringList presets = SnowConfig::listCustomPresets();
    QVERIFY(presets.contains(QStringLiteral("Nordic Frost")));

    SnowConfig loaded;
    QVERIFY(SnowConfig::loadCustomPreset(QStringLiteral("Nordic Frost"), loaded));
    QCOMPARE(loaded.flakeDensity, 2400);
    QCOMPARE(loaded.lightsTheme, 3);
    QCOMPARE(loaded.lightsPattern, 1);
    QVERIFY(std::abs(loaded.cornerFrostOpacity - 0.65f) < 1e-4f);
    QVERIFY(loaded.snowmanEnabled);
    QVERIFY(loaded.iciclesEnabled);
    QCOMPARE(loaded.giftMaxCount, 7);
    QVERIFY(std::abs(loaded.giftScale - 1.85f) < 1e-4f);
    QVERIFY(std::abs(loaded.giftFallSpeed - 0.75f) < 1e-4f);

    QVERIFY(SnowConfig::deleteCustomPreset(QStringLiteral("Nordic Frost")));
    QVERIFY(!SnowConfig::listCustomPresets().contains(QStringLiteral("Nordic Frost")));

    if (oldXdg.isEmpty()) {
        qunsetenv("XDG_CONFIG_HOME");
    } else {
        qputenv("XDG_CONFIG_HOME", oldXdg);
    }
}

void TestLinuxSnow::testGiftClickToggleAndAirborneClick()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.reindeerEnabled = true;
    cfg.sleighGiftDropEnabled = true;
    cfg.giftMaxCount = 1;
    cfg.giftFallSpeed = 0.4f;
    QVERIFY(cfg.giftClickEnabled);
    sim.applyConfig(cfg);

    GlobalSleighState sleigh;
    sleigh.active = true;
    sleigh.globalX = 960.0f;
    sleigh.globalY = 180.0f;
    sim.step(1.0f / 60.0f, sleigh);
    QCOMPARE(static_cast<int>(sim.giftDrops().size()), 1);
    QVERIFY(!sim.giftDrops()[0].landed);

    SnowConfig disabled = cfg;
    disabled.giftClickEnabled = false;
    sim.applyConfig(disabled);
    const GiftDrop airborne = sim.giftDrops()[0];
    QRectF hitRect;
    sim.setCursorGlobal(QPointF(airborne.x - 12.0f, airborne.y - 12.0f));
    sim.setCursorGlobal(QPointF(airborne.x, airborne.y - 12.0f));
    QVERIFY(!sim.findHoveredGiftRect(cfg.giftScale, hitRect));
    QVERIFY(!sim.triggerGiftClick(airborne.x, airborne.y - 12.0f, cfg.giftScale));
    QVERIFY(!sim.giftDrops()[0].opening);

    sim.applyConfig(cfg);
    const GiftDrop &clickable = sim.giftDrops()[0];
    QVERIFY(!clickable.landed);
    sim.setCursorGlobal(QPointF(clickable.x - 8.0f, clickable.y - 12.0f));
    sim.setCursorGlobal(QPointF(clickable.x, clickable.y - 12.0f));
    QVERIFY(sim.findHoveredGiftRect(cfg.giftScale, hitRect));
    int hoveredIdx = -1;
    QVERIFY(sim.findHoveredGiftRect(cfg.giftScale, hitRect, &hoveredIdx));
    QCOMPARE(hoveredIdx, 0);
    // Hit rect should stay tight around the visible gift box rather than spanning a wide area.
    const float baseGiftSize = 36.0f * std::clamp(cfg.giftScale, 0.5f, 2.5f);
    const float giftSize = baseGiftSize * std::clamp(clickable.sizeScale, 0.50f, 1.80f);
    QVERIFY(hitRect.width() <= giftSize * 0.85f + 10.0f);
    QVERIFY(hitRect.height() <= giftSize * 0.95f + 10.0f);
    QVERIFY(!sim.triggerGiftClick(clickable.x + 70.0f, clickable.y, cfg.giftScale));
    QVERIFY(sim.triggerGiftClick(clickable.x, clickable.y - 12.0f, cfg.giftScale));
    QVERIFY(sim.giftDrops()[0].opening);

    sleigh.active = false;
    for (int f = 0; f < 20; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.giftDrops().empty());
    QVERIFY(!sim.sparkleInstances().empty());
}

void TestLinuxSnow::testSleighTrailDoesNotWrapAcrossScreen()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.reindeerEnabled = true;
    cfg.sleighGiftDropEnabled = false;
    sim.applyConfig(cfg);

    GlobalSleighState sleigh;
    sleigh.active = true;
    sleigh.globalX = 50.0f;
    sleigh.globalY = 220.0f;
    sleigh.scale = 1.0f;
    sleigh.flipX = false; // left-to-right flight, trail behind on the left

    bool sawSparkles = false;
    for (int f = 0; f < 20; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
        for (const SnowInstanceData &inst : sim.sparkleInstances()) {
            sawSparkles = true;
            QVERIFY2(inst.x < 960.0f, "Sleigh trail must not wrap to the right edge while sleigh is on the left");
        }
    }
    QVERIFY(sawSparkles);
}

void TestLinuxSnow::testUpwardWindowDragScoopsSnow()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 1800;
    cfg.meltRate = 0.0f;
    cfg.windStrength = 0.0f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("updrag");
    win.rect = QRectF(300.0, 850.0, 1200.0, 200.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});

    // Advance 5s so layer-2 flakes populate mid-screen (above y=850) without reaching the window yet
    GlobalSleighState sleigh;
    for (int f = 0; f < 300; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    // Drag window rapidly upward through the falling mid-screen flakes (>3px/frame)
    for (int f = 0; f < 26; ++f) {
        win.rect.moveTop(850.0 - static_cast<qreal>(f + 1) * 25.0);
        sim.setWindowsGlobal({win});
        sim.step(1.0f / 60.0f, sleigh);
    }
    float maxH = 0.0f;
    QVERIFY(sim.surfaces().size() >= 2);
    for (float h : sim.surfaces().at(1).heights) {
        maxH = std::max(maxH, h);
    }
    QVERIFY2(maxH > 0.1f, "Dragging a window upward must still scoop/accumulate flakes onto its top edge");
}

void TestLinuxSnow::testWindowSnowDisableAndAutoGustToggle()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

    SnowConfig cfg;
    cfg.flakeDensity = 1800;
    cfg.meltRate = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.windMode = 0;
    cfg.windStrength = 1.0f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("win-off");
    win.rect = QRectF(200.0, 240.0, 1200.0, 400.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});

    GlobalSleighState sleigh;
    // With windowSnowEnabled = true, window accumulates snow and auto gusts stay off
    for (int f = 0; f < 450; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QCOMPARE(sim.currentGustFactor(), 0.0f);
    QVERIFY(sim.surfaces().at(1).hasSnow);

    // Turning off windowSnowEnabled clears existing window snow while keeping bottom snow
    cfg.windowSnowEnabled = false;
    sim.applyConfig(cfg);
    QVERIFY(!sim.surfaces().at(1).hasSnow);
    for (int f = 0; f < 200; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QVERIFY(!sim.surfaces().at(1).hasSnow);
    QVERIFY(sim.surfaces().at(0).hasSnow);
}

void TestLinuxSnow::testCompactDbusAndWlrootsParsers()
{
    DBusBridge bridge;
    QSignalSpy winSpy(&bridge, &DBusBridge::windowsChanged);
    QSignalSpy presetSpy(&bridge, &DBusBridge::presetRequested);
    bridge.updateWindowsCompact(QStringLiteral(
        "tiny\tkitty\t0\t0\t30\t20\t0\n"
        "w2\tkitty\t400\t180\t700\t500\t5\n"
        "w1\tfirefox\t100\t120\t800\t600\t1\n"));
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    const auto wins = winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>();
    QCOMPARE(wins.size(), 2);
    QCOMPARE(wins[0].id, QStringLiteral("w1"));
    QCOMPARE(wins[1].id, QStringLiteral("w2"));

    bridge.applyPreset(QStringLiteral("Blizzard"));
    QCOMPARE(presetSpy.count(), 1);
    SnowConfig blizzard;
    QVERIFY(SnowConfig::resolvePreset(presetSpy.takeFirst().at(0).toString(), blizzard));
    QCOMPARE(blizzard.flakeDensity, 2400);

    // Hyprland cursor + clients + layers parsers
    QPointF hCursor;
    QVERIFY(WlrootsBridge::parseHyprlandCursorText(QByteArrayLiteral("912, 404"), hCursor));
    QCOMPARE(hCursor, QPointF(912.0, 404.0));

    QString activeCls;
    bool activeFs = false;
    QRectF activeRect;
    const auto hWins = WlrootsBridge::parseHyprlandClientsJson(
        QByteArrayLiteral(R"([
            {"address":"0x1","mapped":true,"hidden":false,"at":[120,80],"size":[900,600],"class":"kitty","fullscreen":0,"floating":false,"focusHistoryID":0},
            {"address":"0x2","mapped":true,"hidden":false,"at":[0,0],"size":[1920,1080],"class":"linux-snow","fullscreen":0,"floating":true,"focusHistoryID":1}
        ])"),
        nullptr, &activeCls, &activeFs, &activeRect);
    QCOMPARE(hWins.size(), 1);
    QCOMPARE(hWins[0].resourceClass, QStringLiteral("kitty"));
    QCOMPARE(activeCls, QStringLiteral("kitty"));
    QVERIFY(!activeFs);

    const auto hDocks = WlrootsBridge::parseHyprlandLayersJson(
        QByteArrayLiteral(R"({"eDP-1":{"levels":{"2":[{"namespace":"waybar","x":0,"y":1040,"w":1920,"h":40}]}}})"));
    QCOMPARE(hDocks.size(), 1);
    QCOMPARE(hDocks[0], QRectF(0.0, 1040.0, 1920.0, 40.0));

    // Sway tree parser
    QVector<QRectF> sDocks;
    const auto sWins = WlrootsBridge::parseSwayTreeJson(
        QByteArrayLiteral(R"({
            "type":"workspace","visible":true,
            "nodes":[
                {"type":"dockarea","rect":{"x":0,"y":0,"width":1920,"height":32}},
                {"type":"con","pid":1234,"visible":true,"focused":true,"app_id":"foot","fullscreen_mode":0,"rect":{"x":50,"y":60,"width":800,"height":500}}
            ]
        })"),
        &sDocks);
    QCOMPARE(sDocks.size(), 1);
    QCOMPARE(sWins.size(), 1);
    QCOMPARE(sWins[0].resourceClass, QStringLiteral("foot"));
}

void TestLinuxSnow::testDimmingConfigGustDriftAndHorizontalShedding()
{
    // 1. Active-window dimming config clamp & JSON round-trip
    SnowConfig cfg;
    cfg.activeWindowDimmingEnabled = true;
    cfg.dimmedAppClasses = {QStringLiteral(" Konsole "), QString(), QStringLiteral("konsole"), QStringLiteral("kitty")};
    cfg.dimmedOverlayBrightness = 0.05f;
    cfg.clamp();
    QCOMPARE(cfg.dimmedOverlayBrightness, 0.15f);
    QCOMPARE(cfg.dimmedAppClasses, (QStringList{QStringLiteral("konsole"), QStringLiteral("kitty")}));
    const SnowConfig roundTrip = SnowConfig::fromJsonObject(cfg.toJsonObject());
    QCOMPARE(roundTrip.activeWindowDimmingEnabled, true);
    QCOMPARE(roundTrip.dimmedAppClasses, cfg.dimmedAppClasses);
    QVERIFY(std::abs(roundTrip.dimmedOverlayBrightness - 0.15f) < 1e-4f);

    // 2. D-Bus triggerSleigh + dumpTelemetrySnapshot
    DBusBridge bridge;
    QSignalSpy sleighSpy(&bridge, &DBusBridge::triggerReindeerRequested);
    bridge.triggerSleigh();
    QCOMPARE(sleighSpy.count(), 1);
    bridge.setTelemetryProvider([]() { return QStringLiteral("eDP-1: 144.0 fps"); });
    QCOMPARE(bridge.dumpTelemetrySnapshot(), QStringLiteral("eDP-1: 144.0 fps"));

    // 3. Gust downwind drift & horizontal window-drag edge shedding
    SnowSimulation sim;
    sim.setSeed(77);
    sim.resize(QRectF(0.0, 0.0, 1280.0, 720.0));
    SnowConfig simCfg;
    simCfg.flakeDensity = 1200;
    simCfg.windStrength = 2.0f;
    simCfg.windMode = 1; // Left -> Right
    simCfg.meltRate = 0.0f;
    simCfg.windowSnowEnabled = true;
    simCfg.windowShakeAvalanche = false; // Isolate horizontal drag shedding
    sim.applyConfig(simCfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("dragWin");
    win.resourceClass = QStringLiteral("dolphin");
    win.rect = QRectF(200.0, 220.0, 480.0, 320.0);
    sim.setWindowsGlobal({win});

    const GlobalSleighState idleSleigh;
    for (int f = 0; f < 200; ++f) {
        sim.step(1.0f / 60.0f, idleSleigh);
    }
    QVERIFY(sim.surfaces().size() >= 2);
    const std::vector<float> &winHeights = sim.surfaces()[1].heights;
    QVERIFY(!winHeights.empty());
    double edgeBefore = 0.0;
    for (size_t i = 0; i < 6 && i < winHeights.size(); ++i) {
        edgeBefore += winHeights[i];
    }
    QVERIFY(edgeBefore > 1.0);

    // Rapid horizontal move right without reversing direction -> sheds trailing left edge
    for (int step = 1; step <= 6; ++step) {
        win.rect = QRectF(200.0 + step * 35.0, 220.0, 480.0, 320.0);
        win.delta = QPointF(35.0, 0.0);
        win.hasPrevious = true;
        sim.setWindowsGlobal({win});
    }
    double edgeAfter = 0.0;
    for (size_t i = 0; i < 6 && i < sim.surfaces()[1].heights.size(); ++i) {
        edgeAfter += sim.surfaces()[1].heights[i];
    }
    QVERIFY(edgeAfter < edgeBefore * 0.85);

    // Strong gust shifts bottom snow center of mass downwind (+X)
    const auto &bottomBefore = sim.surfaces()[0].heights;
    double weightedXBefore = 0.0;
    double totalHBefore = 0.0;
    for (size_t i = 0; i < bottomBefore.size(); ++i) {
        weightedXBefore += static_cast<double>(i) * bottomBefore[i];
        totalHBefore += bottomBefore[i];
    }
    QVERIFY(totalHBefore > 0.0);
    const double comBefore = weightedXBefore / totalHBefore;

    sim.triggerGust();
    for (int f = 0; f < 60; ++f) {
        sim.step(1.0f / 60.0f, idleSleigh);
    }
    const auto &bottomAfter = sim.surfaces()[0].heights;
    double weightedXAfter = 0.0;
    double totalHAfter = 0.0;
    for (size_t i = 0; i < bottomAfter.size(); ++i) {
        weightedXAfter += static_cast<double>(i) * bottomAfter[i];
        totalHAfter += bottomAfter[i];
    }
    QVERIFY(totalHAfter > 0.0);
    const double comAfter = weightedXAfter / totalHAfter;
    QVERIFY(comAfter > comBefore);
}

void TestLinuxSnow::testHybridGpuEnvironmentSelection()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString mesaJsonPath = tempDir.filePath(QStringLiteral("50_mesa.json"));
    {
        QFile f(mesaJsonPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("{}");
    }
    const QStringList mesaPaths{mesaJsonPath};

    constexpr const char *kEnvVars[] = {
        "DRI_PRIME",
        "__NV_PRIME_RENDER_OFFLOAD",
        "__EGL_VENDOR_LIBRARY_FILENAMES",
        "__EGL_VENDOR_LIBRARY_DIRS",
        "__GLX_VENDOR_LIBRARY_NAME",
    };
    struct SavedEnv {
        const char *name;
        bool wasSet;
        QByteArray val;
    };
    std::vector<SavedEnv> saved;
    for (const char *v : kEnvVars) {
        saved.push_back({v, qEnvironmentVariableIsSet(v), qgetenv(v)});
        qunsetenv(v);
    }
    auto resetGpuEnv = [&]() {
        for (const char *v : kEnvVars) {
            qunsetenv(v);
        }
    };
    auto makeCard = [&](const QString &drmRoot, const QString &cardName, const QByteArray &vendorHex,
                        const QString &connName, const QByteArray &status) {
        QDir root(drmRoot);
        QVERIFY(root.mkpath(cardName + QStringLiteral("/device")));
        QFile vf(root.filePath(cardName + QStringLiteral("/device/vendor")));
        QVERIFY(vf.open(QIODevice::WriteOnly | QIODevice::Truncate));
        vf.write(vendorHex);
        if (!connName.isEmpty()) {
            QVERIFY(root.mkpath(connName));
            QFile sf(root.filePath(connName + QStringLiteral("/status")));
            QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            sf.write(status);
        }
    };

    // 1. iGPU only (NVIDIA off): env untouched
    const QString drmIgpuOnly = tempDir.filePath(QStringLiteral("drm_igpu"));
    makeCard(drmIgpuOnly, QStringLiteral("card1"), "0x1002\n", QStringLiteral("card1-eDP-1"), "connected\n");
    QVERIFY(!LinuxSnowGpu::configureHybridGpuEnvironment(drmIgpuOnly, mesaPaths));
    QVERIFY(!qEnvironmentVariableIsSet("__EGL_VENDOR_LIBRARY_FILENAMES"));
    QVERIFY(!qEnvironmentVariableIsSet("DRI_PRIME"));

    // 2. Hybrid AMD iGPU + NVIDIA: pins GLVND EGL/GLX to Mesa without setting DRI_PRIME
    const QString drmHybrid = tempDir.filePath(QStringLiteral("drm_hybrid"));
    makeCard(drmHybrid, QStringLiteral("card0"), "0x10de\n", QString(), QByteArray());
    makeCard(drmHybrid, QStringLiteral("card1"), "0x1002\n", QStringLiteral("card1-eDP-1"), "connected\n");
    QVERIFY(LinuxSnowGpu::configureHybridGpuEnvironment(drmHybrid, mesaPaths));
    QCOMPARE(qEnvironmentVariable("__EGL_VENDOR_LIBRARY_FILENAMES"), mesaJsonPath);
    QCOMPARE(qEnvironmentVariable("__GLX_VENDOR_LIBRARY_NAME"), QStringLiteral("mesa"));
    QVERIFY(!qEnvironmentVariableIsSet("DRI_PRIME"));

    // 3. User override present: skipped even in hybrid topology
    resetGpuEnv();
    qputenv("__NV_PRIME_RENDER_OFFLOAD", "1");
    QVERIFY(!LinuxSnowGpu::configureHybridGpuEnvironment(drmHybrid, mesaPaths));
    QVERIFY(!qEnvironmentVariableIsSet("__EGL_VENDOR_LIBRARY_FILENAMES"));

    // 4. dGPU MUX mode (AMD connectors disconnected, NVIDIA present): env untouched
    resetGpuEnv();
    const QString drmMux = tempDir.filePath(QStringLiteral("drm_mux"));
    makeCard(drmMux, QStringLiteral("card0"), "0x10de\n", QString(), QByteArray());
    makeCard(drmMux, QStringLiteral("card1"), "0x1002\n", QStringLiteral("card1-eDP-1"), "disconnected\n");
    QVERIFY(!LinuxSnowGpu::configureHybridGpuEnvironment(drmMux, mesaPaths));
    QVERIFY(!qEnvironmentVariableIsSet("__EGL_VENDOR_LIBRARY_FILENAMES"));

    for (const SavedEnv &entry : saved) {
        if (entry.wasSet) {
            qputenv(entry.name, entry.val);
        } else {
            qunsetenv(entry.name);
        }
    }
}

void TestLinuxSnow::testIdleMonitorConfigAndTopExposedSpans()
{
    // 1. Config clamp + JSON round-trip + legacy disabledMonitors migration
    SnowConfig cfg;
    cfg.pauseOnScreenLock = false;
    cfg.idleThrottleEnabled = false;
    cfg.idleTimeoutSec = 5;
    cfg.idleFpsCap = 200;
    cfg.activeWindowLightsEnabled = true;

    MonitorOverride dpOv;
    dpOv.enabled = true;
    dpOv.behindWindowsMode = 7;
    dpOv.decorationsMode = -3;
    cfg.monitorOverrides.insert(QStringLiteral("DP-1"), dpOv);

    MonitorOverride hdmiOv;
    hdmiOv.enabled = false;
    hdmiOv.behindWindowsMode = 2;
    hdmiOv.decorationsMode = 1;
    cfg.monitorOverrides.insert(QStringLiteral("HDMI-A-1"), hdmiOv);
    cfg.clamp();

    QCOMPARE(cfg.idleTimeoutSec, 30);
    QCOMPARE(cfg.idleFpsCap, 60);
    QCOMPARE(cfg.monitorOverrides.value(QStringLiteral("DP-1")).behindWindowsMode, 2);
    QCOMPARE(cfg.monitorOverrides.value(QStringLiteral("DP-1")).decorationsMode, 0);
    QCOMPARE(cfg.disabledMonitors, (QStringList{QStringLiteral("HDMI-A-1")}));

    const SnowConfig rt = SnowConfig::fromJsonObject(cfg.toJsonObject());
    QCOMPARE(rt.pauseOnScreenLock, false);
    QCOMPARE(rt.idleThrottleEnabled, false);
    QCOMPARE(rt.idleTimeoutSec, 30);
    QCOMPARE(rt.idleFpsCap, 60);
    QCOMPARE(rt.activeWindowLightsEnabled, true);
    QCOMPARE(rt.monitorOverrides, cfg.monitorOverrides);
    QCOMPARE(rt.disabledMonitors, cfg.disabledMonitors);

    QJsonObject legacyObj;
    legacyObj["disabledMonitors"] = QJsonArray{QStringLiteral("eDP-1")};
    const SnowConfig migrated = SnowConfig::fromJsonObject(legacyObj);
    QVERIFY(migrated.monitorOverrides.contains(QStringLiteral("eDP-1")));
    QCOMPARE(migrated.monitorOverrides.value(QStringLiteral("eDP-1")).enabled, false);
    QCOMPARE(migrated.disabledMonitors, (QStringList{QStringLiteral("eDP-1")}));

    // 2. topExposedSpans clips cleanly when a higher window occludes part of active window's top edge
    SnowSimulation sim;
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    WindowSurfaceInfo activeWin;
    activeWin.id = QStringLiteral("act");
    activeWin.resourceClass = QStringLiteral("dolphin");
    activeWin.rect = QRectF(100.0, 150.0, 800.0, 500.0); // top edge [100..900] @ y=150
    activeWin.stackingOrder = 1;
    activeWin.isActive = true;

    WindowSurfaceInfo occluder;
    occluder.id = QStringLiteral("occ");
    occluder.resourceClass = QStringLiteral("konsole");
    occluder.rect = QRectF(350.0, 80.0, 250.0, 200.0); // crosses y=150 over [350..600]
    occluder.stackingOrder = 5;
    occluder.isActive = false;

    sim.setWindowsGlobal({activeWin, occluder});
    QCOMPARE(sim.surfaces().size(), size_t(3));
    const AccumSurface &actSurf = sim.surfaces()[1];
    QVERIFY(actSurf.isActive);
    QCOMPARE(actSurf.topExposedSpans.size(), size_t(2));
    QVERIFY(std::abs(actSurf.topExposedSpans[0].x1 - 100.0f) < 0.5f);
    QVERIFY(std::abs(actSurf.topExposedSpans[0].x2 - 350.0f) < 0.5f);
    QVERIFY(std::abs(actSurf.topExposedSpans[1].x1 - 600.0f) < 0.5f);
    QVERIFY(std::abs(actSurf.topExposedSpans[1].x2 - 900.0f) < 0.5f);

    // 3. Audio-reactive lights config clamping + Audio Pulse pattern (3)
    SnowConfig audioCfg;
    audioCfg.lightsPattern = 3;
    audioCfg.audioReactiveLightsEnabled = true;
    audioCfg.audioReactiveSensitivity = 9.0f;
    audioCfg.clamp();
    QCOMPARE(audioCfg.lightsPattern, 3);
    QCOMPARE(audioCfg.audioReactiveSensitivity, 2.5f);
    audioCfg.audioReactiveSensitivity = 0.01f;
    audioCfg.clamp();
    QCOMPARE(audioCfg.audioReactiveSensitivity, 0.25f);
    const SnowConfig audioRt = SnowConfig::fromJsonObject(audioCfg.toJsonObject());
    QCOMPARE(audioRt.lightsPattern, 3);
    QCOMPARE(audioRt.audioReactiveLightsEnabled, true);
    QVERIFY(std::abs(audioRt.audioReactiveSensitivity - 0.25f) < 1e-4f);
}

void TestLinuxSnow::testShakeClumpSizeMatchesAccumulatedDepth()
{
    auto measureMeanClumpSize = [](float targetAccumLimit, int simFrames) {
        SnowSimulation sim;
        sim.setSeed(99u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig cfg;
        cfg.flakeDensity = 2400;
        cfg.meltRate = 0.0f;
        cfg.windStrength = 0.0f;
        cfg.accumulationHeightLimit = targetAccumLimit;
        cfg.windowSnowEnabled = true;
        cfg.windowShakeAvalanche = true;
        sim.applyConfig(cfg);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("depth-win");
        win.rect = QRectF(400.0, 220.0, 600.0, 400.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});

        GlobalSleighState idle;
        for (int f = 0; f < simFrames; ++f) {
            sim.step(1.0f / 60.0f, idle);
        }

        for (int i = 0; i < 6; ++i) {
            win.rect.moveLeft((i % 2 == 0) ? 520.0 : 280.0);
            sim.setWindowsGlobal({win});
        }
        sim.step(1.0f / 60.0f, idle);

        double sumSize = 0.0;
        int count = 0;
        for (size_t i = static_cast<size_t>(cfg.flakeDensity); i < sim.instances().size(); ++i) {
            sumSize += sim.instances()[i].size;
            ++count;
        }
        return std::pair<double, int>{(count > 0) ? (sumSize / count) : 0.0, count};
    };

    const auto [thinSize, thinCount] = measureMeanClumpSize(2.0f, 180);
    const auto [deepSize, deepCount] = measureMeanClumpSize(48.0f, 3200);
    QVERIFY(thinCount > 0);
    QVERIFY(deepCount > thinCount);
    QVERIFY2(deepSize > thinSize * 1.8,
             "Deep accumulated snow must drop noticeably larger clumps than thin snow");
}

void TestLinuxSnow::testTitlebarButtonDetectionAndReserves()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString kwinrcPath = tmp.filePath(QStringLiteral("kwinrc"));
    {
        QFile f(kwinrcPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("[org.kde.kdecoration2]\nButtonsOnLeft=M\nButtonsOnRight=IAX\n");
    }
    const KWinButtonLayout defLayout = loadKWinButtonLayout(kwinrcPath);
    QCOMPARE(defLayout.left, QStringLiteral("M"));
    QCOMPARE(defLayout.right, QStringLiteral("IAX"));

    float lRes = 0.0f, rRes = 0.0f;
    // Borderless / no-buttons window -> spans full width cleanly
    computeTitlebarButtonReserves(defLayout, 0, lRes, rRes);
    QCOMPARE(lRes, 2.0f);
    QCOMPARE(rRes, 2.0f);

    // SSD window with Close, Min, Max enabled
    computeTitlebarButtonReserves(defLayout, 1 | 2 | 4 | 8, lRes, rRes);
    QCOMPARE(lRes, 2.0f);
    QCOMPARE(rRes, 76.0f);

    // SSD dialog with Close only
    computeTitlebarButtonReserves(defLayout, 1 | 2, lRes, rRes);
    QCOMPARE(rRes, 28.0f);

    // SSD window with zero close/min/max capabilities -> spans whole width
    computeTitlebarButtonReserves(defLayout, 1, lRes, rRes);
    QCOMPARE(lRes, 2.0f);
    QCOMPARE(rRes, 2.0f);

    // User disabled all right-side buttons in kwinrc -> spans whole width
    {
        QFile f(kwinrcPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("[org.kde.kdecoration2]\nButtonsOnLeft=XAI\nButtonsOnRight=\n");
    }
    const KWinButtonLayout leftLayout = loadKWinButtonLayout(kwinrcPath);
    computeTitlebarButtonReserves(leftLayout, 1 | 2 | 4 | 8, lRes, rRes);
    QCOMPARE(lRes, 76.0f);
    QCOMPARE(rRes, 2.0f);

    // Compact D-Bus parser preserves optional titlebarMask
    DBusBridge bridge;
    QSignalSpy winSpy(&bridge, &DBusBridge::windowsChanged);
    bridge.updateWindowsCompact(QStringLiteral(
        "nb\tkitty\t100\t100\t700\t400\t1\t1\t0\n"
        "ssd\tdolphin\t200\t200\t800\t500\t2\t0\t15\n"));
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    const auto wins = winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>();
    QCOMPARE(wins.size(), 2);
    QCOMPARE(wins[0].titlebarMask, 0);
    QCOMPARE(wins[1].titlebarMask, 15);
}

void TestLinuxSnow::testDBusPayloadLimits()
{
    DBusBridge bridge;
    QSignalSpy winSpy(&bridge, &DBusBridge::windowsChanged);
    QSignalSpy dockSpy(&bridge, &DBusBridge::docksChanged);
    QSignalSpy cursorSpy(&bridge, &DBusBridge::cursorMoved);

    // Seed a valid window state that rejected payloads must not clobber
    bridge.updateWindowsCompact(QStringLiteral("w1\tkitty\t100\t100\t700\t400\t1\n"));
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    winSpy.clear();

    // Oversized window payloads are dropped (JSON + compact), bridge still marked alive
    const QString hugeJson = QStringLiteral("[{\"id\":\"x\"}]") +
                             QString(DBusBridge::kMaxWindowsPayloadChars, QLatin1Char(' '));
    bridge.updateWindowsJson(hugeJson);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 0);
    QVERIFY(bridge.hasKWinBridgeTraffic());

    bridge.updateWindowsCompact(QString(DBusBridge::kMaxWindowsPayloadChars + 1, QLatin1Char('a')));
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 0);

    // Oversized docks payload is dropped
    bridge.updateDocksJson(QString(DBusBridge::kMaxDocksPayloadChars + 1, QLatin1Char(' ')));
    bridge.flushPendingUpdates();
    QCOMPARE(dockSpy.count(), 0);

    // Compact window list larger than the cap is truncated
    QString compact;
    for (int i = 0; i < DBusBridge::kMaxWindowCount + 50; ++i) {
        if (i > 0) {
            compact += QLatin1Char('\n');
        }
        compact += QStringLiteral("w%1\tkitty\t%2\t100\t700\t400\t%3")
                       .arg(i)
                       .arg(50 + (i % 50) * 10)
                       .arg(i);
    }
    bridge.updateWindowsCompact(compact);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    QCOMPARE(winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>().size(),
             DBusBridge::kMaxWindowCount);

    // JSON window array larger than the cap is truncated
    QString json = QStringLiteral("[");
    for (int i = 0; i < DBusBridge::kMaxWindowCount + 50; ++i) {
        if (i > 0) {
            json += QLatin1Char(',');
        }
        json += QStringLiteral(
                    "{\"id\":\"j%1\",\"cls\":\"kitty\",\"x\":%2,\"y\":100,\"w\":700,\"h\":400,\"stack\":%3}")
                    .arg(i)
                    .arg(50 + (i % 50) * 10)
                    .arg(i);
    }
    json += QLatin1Char(']');
    bridge.updateWindowsJson(json);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    QCOMPARE(winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>().size(),
             DBusBridge::kMaxWindowCount);

    // Docks list larger than the cap is truncated
    QString docksJson = QStringLiteral("[");
    for (int i = 0; i < DBusBridge::kMaxDockCount + 10; ++i) {
        if (i > 0) {
            docksJson += QLatin1Char(',');
        }
        docksJson += QStringLiteral("{\"x\":%1,\"y\":1000,\"w\":1920,\"h\":40}").arg(i * 10);
    }
    docksJson += QLatin1Char(']');
    bridge.updateDocksJson(docksJson);
    bridge.flushPendingUpdates();
    QCOMPARE(dockSpy.count(), 1);
    QCOMPARE(dockSpy.takeFirst().at(0).value<QVector<QRectF>>().size(),
             DBusBridge::kMaxDockCount);

    // Cursor: valid, then non-finite / overflow / oversized payloads rejected
    bridge.updateCursorPos(QStringLiteral("100,200"));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 1);
    cursorSpy.clear();

    bridge.updateCursorPos(QStringLiteral("nan,inf"));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 0);
    bridge.updateCursorPos(QStringLiteral("1e999,-1e999"));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 0);
    bridge.updateCursorPos(QString(DBusBridge::kMaxCursorChars + 1, QLatin1Char('9')));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 0);

    // Valid traffic still accepted after rejections
    bridge.updateCursorPos(QStringLiteral("321,123"));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 1);
    QCOMPARE(cursorSpy.takeFirst().at(0).value<QPointF>(), QPointF(321.0, 123.0));
}

void TestLinuxSnow::testSeasonalScheduleWindow()
{
    // Default config is disabled and always active regardless of date.
    const SnowConfig defaults;
    QCOMPARE(defaults.seasonalScheduleEnabled, false);
    QCOMPARE(defaults.scheduleStartMonth, 11);
    QCOMPARE(defaults.scheduleStartDay, 1);
    QCOMPARE(defaults.scheduleEndMonth, 1);
    QCOMPARE(defaults.scheduleEndDay, 31);
    QVERIFY(isWithinSeasonWindow(defaults, QDate(2026, 7, 1)));
    QVERIFY(isWithinSeasonWindow(defaults, QDate(2026, 10, 31)));
    QVERIFY(isWithinSeasonWindow(defaults, QDate(2026, 12, 16)));
    QVERIFY(isWithinSeasonWindow(defaults, QDate(2027, 2, 1)));

    // Wrap window (default Nov 1 - Jan 31) is inclusive across the year boundary.
    SnowConfig wrap = defaults;
    wrap.seasonalScheduleEnabled = true;
    QVERIFY(isWithinSeasonWindow(wrap, QDate(2026, 11, 1)));
    QVERIFY(isWithinSeasonWindow(wrap, QDate(2026, 12, 16)));
    QVERIFY(isWithinSeasonWindow(wrap, QDate(2027, 1, 31)));
    QVERIFY(!isWithinSeasonWindow(wrap, QDate(2026, 10, 31)));
    QVERIFY(!isWithinSeasonWindow(wrap, QDate(2027, 2, 1)));
    QVERIFY(!isWithinSeasonWindow(wrap, QDate(2026, 7, 1)));

    // Non-wrap window (Dec 1 - Dec 26) uses inclusive bounds.
    SnowConfig nonWrap = wrap;
    nonWrap.scheduleStartMonth = 12;
    nonWrap.scheduleStartDay = 1;
    nonWrap.scheduleEndMonth = 12;
    nonWrap.scheduleEndDay = 26;
    QVERIFY(isWithinSeasonWindow(nonWrap, QDate(2026, 12, 1)));
    QVERIFY(isWithinSeasonWindow(nonWrap, QDate(2026, 12, 16)));
    QVERIFY(isWithinSeasonWindow(nonWrap, QDate(2026, 12, 26)));
    QVERIFY(!isWithinSeasonWindow(nonWrap, QDate(2026, 11, 30)));
    QVERIFY(!isWithinSeasonWindow(nonWrap, QDate(2026, 12, 27)));
    QVERIFY(!isWithinSeasonWindow(nonWrap, QDate(2027, 1, 1)));

    // Single-day window matches only that calendar day.
    SnowConfig singleDay = wrap;
    singleDay.scheduleStartMonth = 12;
    singleDay.scheduleStartDay = 25;
    singleDay.scheduleEndMonth = 12;
    singleDay.scheduleEndDay = 25;
    QVERIFY(isWithinSeasonWindow(singleDay, QDate(2026, 12, 25)));
    QVERIFY(!isWithinSeasonWindow(singleDay, QDate(2026, 12, 24)));
    QVERIFY(!isWithinSeasonWindow(singleDay, QDate(2026, 12, 26)));

    // clamp() validates months first and clamps days to the month length (Feb allows 29).
    SnowConfig clamped;
    clamped.seasonalScheduleEnabled = true;
    clamped.scheduleStartMonth = 99;
    clamped.scheduleStartDay = 999;
    clamped.scheduleEndMonth = 2;
    clamped.scheduleEndDay = 31;
    clamped.clamp();
    QCOMPARE(clamped.scheduleStartMonth, 12);
    QCOMPARE(clamped.scheduleStartDay, 31);
    QCOMPARE(clamped.scheduleEndMonth, 2);
    QCOMPARE(clamped.scheduleEndDay, 29);

    clamped.scheduleStartMonth = -4;
    clamped.scheduleStartDay = 0;
    clamped.clamp();
    QCOMPARE(clamped.scheduleStartMonth, 1);
    QCOMPARE(clamped.scheduleStartDay, 1);

    // JSON round-trip writes configVersion 11 and all five keys.
    const QJsonObject obj = clamped.toJsonObject();
    QCOMPARE(obj.value(QStringLiteral("configVersion")).toInt(), 11);
    QVERIFY(obj.contains(QStringLiteral("seasonalScheduleEnabled")));
    QVERIFY(obj.contains(QStringLiteral("scheduleStartMonth")));
    QVERIFY(obj.contains(QStringLiteral("scheduleStartDay")));
    QVERIFY(obj.contains(QStringLiteral("scheduleEndMonth")));
    QVERIFY(obj.contains(QStringLiteral("scheduleEndDay")));
    QCOMPARE(obj.value(QStringLiteral("seasonalScheduleEnabled")).toBool(), true);
    QCOMPARE(obj.value(QStringLiteral("scheduleStartMonth")).toInt(), 1);
    QCOMPARE(obj.value(QStringLiteral("scheduleStartDay")).toInt(), 1);
    QCOMPARE(obj.value(QStringLiteral("scheduleEndMonth")).toInt(), 2);
    QCOMPARE(obj.value(QStringLiteral("scheduleEndDay")).toInt(), 29);

    const SnowConfig roundTrip = SnowConfig::fromJsonObject(obj);
    QCOMPARE(roundTrip.seasonalScheduleEnabled, true);
    QCOMPARE(roundTrip.scheduleStartMonth, 1);
    QCOMPARE(roundTrip.scheduleStartDay, 1);
    QCOMPARE(roundTrip.scheduleEndMonth, 2);
    QCOMPARE(roundTrip.scheduleEndDay, 29);

    // Legacy v10 JSON without the new keys loads with schedule disabled and default dates.
    const QJsonObject v10 = QJsonDocument::fromJson(QByteArrayLiteral(
        R"({"configVersion":10,"flakeDensity":900,"meltRate":0.5})")).object();
    QVERIFY(!v10.isEmpty());
    const SnowConfig migrated = SnowConfig::fromJsonObject(v10);
    QCOMPARE(migrated.flakeDensity, 900);
    QCOMPARE(migrated.seasonalScheduleEnabled, false);
    QCOMPARE(migrated.scheduleStartMonth, 11);
    QCOMPARE(migrated.scheduleStartDay, 1);
    QCOMPARE(migrated.scheduleEndMonth, 1);
    QCOMPARE(migrated.scheduleEndDay, 31);
    QVERIFY(isWithinSeasonWindow(migrated, QDate(2026, 7, 1)));
}

QTEST_GUILESS_MAIN(TestLinuxSnow)
#include "test_snow.moc"
