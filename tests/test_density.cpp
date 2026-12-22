#include "Config.h"
#include "SnowSimulation.h"

#include <QtTest/QtTest>
#include <cmath>

#include "TestEnvGuard.h"

namespace {
const TestEnvGuard g_testEnvGuard;
} // namespace

namespace {
const QRectF k1080p(0.0, 0.0, 1920.0, 1080.0);
const QRectF k4K(0.0, 0.0, 3840.0, 2160.0);

void setupSim(SnowSimulation &sim, const QRectF &screen, int density, float densityScale = 1.0f) {
    sim.setSeed(42u);
    sim.resize(screen);
    SnowConfig cfg;
    cfg.flakeDensity = density;
    sim.applyConfig(cfg);
    if (densityScale != 1.0f) {
        sim.setDensityScale(densityScale);
    }
}
} // namespace

class TestSnowDensity : public QObject {
    Q_OBJECT

  private Q_SLOTS:
    void testAreaScalingAndCaps();
    void testDensityScaleMultiplies();
    void testResizeRebuildsPoolAndAspectResizeStaysValid();
    void testLinkedMeltMultiplierResolutionIndependent();
};

void TestSnowDensity::testAreaScalingAndCaps() {
    {
        // Reference area 1920x1080 has areaFactor 1.0.
        SnowSimulation sim;
        setupSim(sim, k1080p, 600);
        QCOMPARE(sim.effectiveFlakeCount(), 600);
        QCOMPARE(sim.instances().size(), size_t(600));
    }
    {
        // 4K is exactly 4x the reference area.
        SnowSimulation sim;
        setupSim(sim, k4K, 600);
        QCOMPARE(sim.effectiveFlakeCount(), 2400);
        QCOMPARE(sim.instances().size(), size_t(2400));
    }
    {
        // 4000 * 4.0 = 16000, capped at 8000.
        SnowSimulation sim;
        setupSim(sim, k4K, 4000);
        QCOMPARE(sim.effectiveFlakeCount(), 8000);
        QCOMPARE(sim.instances().size(), size_t(8000));
    }
    {
        // 1280x720 area is 4/9 of reference: 600 * 0.4444 ~= 267.
        SnowSimulation sim;
        setupSim(sim, QRectF(0.0, 0.0, 1280.0, 720.0), 600);
        QCOMPARE(sim.effectiveFlakeCount(), 267);
    }
    {
        // 640x480 area is below 0.25 of reference, so areaFactor clamps to 0.25:
        // 600 * 0.25 = 150.
        SnowSimulation sim;
        setupSim(sim, QRectF(0.0, 0.0, 640.0, 480.0), 600);
        QCOMPARE(sim.effectiveFlakeCount(), 150);
        QCOMPARE(sim.instances().size(), size_t(150));
    }
    {
        // Lowest config density on a tiny screen: 100 * 0.25 = 25, never below 50.
        SnowSimulation sim;
        setupSim(sim, QRectF(0.0, 0.0, 640.0, 480.0), 100);
        QCOMPARE(sim.effectiveFlakeCount(), 50);
        QCOMPARE(sim.instances().size(), size_t(50));
    }
}

void TestSnowDensity::testDensityScaleMultiplies() {
    {
        SnowSimulation sim;
        setupSim(sim, k1080p, 600);
        QCOMPARE(sim.effectiveFlakeCount(), 600);
        sim.setDensityScale(0.5f);
        QCOMPARE(sim.effectiveFlakeCount(), 300);
        QCOMPARE(sim.instances().size(), size_t(300));
        sim.setDensityScale(1.0f);
        QCOMPARE(sim.effectiveFlakeCount(), 600);
        QCOMPARE(sim.instances().size(), size_t(600));
    }
    {
        // Battery densityScale combines with the 4K area factor: 600 * 0.5 * 4 = 1200.
        SnowSimulation sim;
        setupSim(sim, k4K, 600, 0.5f);
        QCOMPARE(sim.effectiveFlakeCount(), 1200);
        QCOMPARE(sim.instances().size(), size_t(1200));
    }
}

void TestSnowDensity::testResizeRebuildsPoolAndAspectResizeStaysValid() {
    SnowSimulation sim;
    setupSim(sim, k1080p, 600);
    QCOMPARE(sim.effectiveFlakeCount(), 600);
    QCOMPARE(sim.instances().size(), size_t(600));

    // Growing 1080p -> 4K changes the effective count and must rebuild pool/instances.
    sim.resize(k4K);
    QCOMPARE(sim.screenRect(), k4K);
    QCOMPARE(sim.effectiveFlakeCount(), 2400);
    QCOMPARE(sim.instances().size(), size_t(2400));
    for (const SnowInstanceData &inst : sim.instances()) {
        QVERIFY(std::isfinite(inst.x));
        QVERIFY(std::isfinite(inst.y));
        QVERIFY(std::isfinite(inst.alpha));
    }

    // Shrinking back restores the reference count.
    sim.resize(k1080p);
    QCOMPARE(sim.effectiveFlakeCount(), 600);
    QCOMPARE(sim.instances().size(), size_t(600));

    // Same-area aspect change (1920x1080 -> 1080x1920) keeps the count and rescales particles
    // in-bounds without invalidating the simulation.
    sim.resize(QRectF(0.0, 0.0, 1080.0, 1920.0));
    QCOMPARE(sim.effectiveFlakeCount(), 600);
    QCOMPARE(sim.instances().size(), size_t(600));
    for (const SnowInstanceData &inst : sim.instances()) {
        QVERIFY(std::isfinite(inst.x));
        QVERIFY(std::isfinite(inst.y));
        QVERIFY(inst.x >= -200.0f);
        QVERIFY(inst.x <= 1080.0f + 200.0f);
        QVERIFY(inst.y >= -200.0f);
        QVERIFY(inst.y <= 1920.0f + 200.0f);
    }

    GlobalSleighState sleigh;
    sim.step(1.0f / 60.0f, sleigh);
    for (const SnowInstanceData &inst : sim.instances()) {
        QVERIFY(std::isfinite(inst.x));
        QVERIFY(std::isfinite(inst.y));
        QVERIFY(std::isfinite(inst.alpha));
    }
}

void TestSnowDensity::testLinkedMeltMultiplierResolutionIndependent() {
    SnowConfig cfg;
    cfg.flakeDensity = 300;
    cfg.fallSpeed = 1.0f;
    cfg.linkMeltToFallRate = true;

    SnowSimulation sim1080;
    sim1080.setSeed(42u);
    sim1080.resize(k1080p);
    sim1080.applyConfig(cfg);

    SnowSimulation sim4k;
    sim4k.setSeed(42u);
    sim4k.resize(k4K);
    sim4k.applyConfig(cfg);

    QCOMPARE(sim1080.effectiveFlakeCount(), 300);
    QCOMPARE(sim4k.effectiveFlakeCount(), 1200);
    const float melt1080 = sim1080.effectiveMeltMultiplier();
    const float melt4k = sim4k.effectiveMeltMultiplier();
    QVERIFY2(std::abs(melt1080 - melt4k) < 1e-5f,
             "Linked melt multiplier must not depend on resolution area factor");
    const float expectedLinkedMelt =
        (300.0f / static_cast<float>(SnowConfig{}.flakeDensity)) * sim1080.postGustMeltMultiplier();
    QVERIFY(std::abs(melt1080 - expectedLinkedMelt) < 0.02f);
    QVERIFY(std::abs(melt4k - expectedLinkedMelt) < 0.02f);

    // Resizing the same simulation 1080p -> 4K must not change linked melt speed either.
    sim1080.resize(k4K);
    QCOMPARE(sim1080.effectiveFlakeCount(), 1200);
    QCOMPARE(sim1080.instances().size(), size_t(1200));
    QVERIFY2(std::abs(sim1080.effectiveMeltMultiplier() - melt4k) < 1e-5f,
             "Resizing to 4K must not alter linked melt multiplier");

    // Battery density scale applies to both resolutions consistently.
    sim1080.setDensityScale(0.5f);
    sim4k.setDensityScale(0.5f);
    QCOMPARE(sim1080.effectiveFlakeCount(), sim4k.effectiveFlakeCount());
    QVERIFY2(std::abs(sim1080.effectiveMeltMultiplier() - sim4k.effectiveMeltMultiplier()) < 1e-5f,
             "Linked melt multiplier must stay resolution-independent with density scaling");

    // Preserve the historical minimum-50 density floor in the linked-melt ratio.
    SnowConfig lowDensityCfg;
    lowDensityCfg.flakeDensity = 100;
    lowDensityCfg.fallSpeed = 1.0f;
    lowDensityCfg.linkMeltToFallRate = true;
    SnowSimulation lowDensity1080;
    lowDensity1080.resize(k1080p);
    lowDensity1080.applyConfig(lowDensityCfg);
    lowDensity1080.setDensityScale(0.2f);
    SnowSimulation lowDensity4k;
    lowDensity4k.resize(k4K);
    lowDensity4k.applyConfig(lowDensityCfg);
    lowDensity4k.setDensityScale(0.2f);
    const float lowDensityMelt = lowDensity1080.effectiveMeltMultiplier();
    const float expectedLowDensityMelt = (50.0f / static_cast<float>(SnowConfig{}.flakeDensity)) *
                                         lowDensity1080.postGustMeltMultiplier();
    QVERIFY(std::abs(lowDensityMelt - expectedLowDensityMelt) < 1e-5f);
    QCOMPARE(lowDensityMelt, lowDensity4k.effectiveMeltMultiplier());
}

QTEST_GUILESS_MAIN(TestSnowDensity)
#include "test_density.moc"
