#include "ConfigLimits.h"
#include "WeatherCycle.h"

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "TestEnvGuard.h"

namespace {

const TestEnvGuard g_testEnvGuard;

WeatherCycleConfig enabledConfig(float periodMinutes = 5.0f,
                                 bool allowBlizzard = true,
                                 float intensityScale = 1.0f)
{
    WeatherCycleConfig cfg;
    cfg.enabled = true;
    cfg.periodMinutes = periodMinutes;
    cfg.intensityScale = intensityScale;
    cfg.allowBlizzard = allowBlizzard;
    return cfg;
}

bool near(float a, float b, float eps = 1e-4f)
{
    return std::abs(a - b) <= eps;
}

bool isNeutral(const WeatherCycleMultipliers &m)
{
    return m.densityScale == 1.0f && m.fallSpeedScale == 1.0f && m.windScale == 1.0f
        && m.gustScale == 1.0f;
}

float measureFullCycleSeconds(float periodMinutes, std::uint32_t seed = 555)
{
    WeatherCycle cycle(seed);
    cycle.setConfig(enabledConfig(periodMinutes));
    cycle.reset();

    const float dt = 0.5f;
    WeatherStage previous = cycle.stage();
    bool leftCalm = false;
    for (int i = 1; i <= 20000; ++i) {
        cycle.update(dt);
        const WeatherStage current = cycle.stage();
        if (current != previous) {
            if (current == WeatherStage::Calm && leftCalm) {
                return static_cast<float>(i) * dt;
            }
            if (current != WeatherStage::Calm) {
                leftCalm = true;
            }
            previous = current;
        }
    }
    return -1.0f;
}

} // namespace

class TestWeatherCycle : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void deterministicSeed();
    void longRunStageSequence();
    void rampDurationAndRandomizedHolds();
    void smoothRamps();
    void intensityScaleScalesDeviations();
    void allowBlizzardFalseCapsAtFlurry();
    void periodMinutesScalesFullCycle();
    void disabledReturnsNeutralAndDoesNotAdvance();
    void configValuesAreClamped();
    void sharedConfigLimitsMatchHistoricalBounds();
};

void TestWeatherCycle::deterministicSeed()
{
    const WeatherCycleConfig cfg = enabledConfig(5.0f);

    WeatherCycle a(1234);
    WeatherCycle b(1234);
    WeatherCycle different(4321);
    a.setConfig(cfg);
    b.setConfig(cfg);
    different.setConfig(cfg);
    a.reset();
    b.reset();
    different.reset();

    const float dt = 0.1f;
    bool identical = true;
    bool differsFromOtherSeed = false;
    for (int i = 0; i < 12000; ++i) { // 1200 s = 4 cycles
        const WeatherCycleMultipliers ma = a.update(dt);
        const WeatherCycleMultipliers mb = b.update(dt);
        const WeatherCycleMultipliers mc = different.update(dt);

        identical = identical && (a.stage() == b.stage())
            && (ma.densityScale == mb.densityScale)
            && (ma.fallSpeedScale == mb.fallSpeedScale)
            && (ma.windScale == mb.windScale)
            && (ma.gustScale == mb.gustScale);

        differsFromOtherSeed = differsFromOtherSeed
            || std::abs(ma.densityScale - mc.densityScale) > 1e-4f
            || std::abs(ma.windScale - mc.windScale) > 1e-4f
            || std::abs(ma.gustScale - mc.gustScale) > 1e-4f;
    }

    QVERIFY(identical);
    QVERIFY(differsFromOtherSeed);
}

void TestWeatherCycle::longRunStageSequence()
{
    WeatherCycle cycle(42);
    cycle.setConfig(enabledConfig(5.0f));
    cycle.reset();
    QVERIFY(cycle.stage() == WeatherStage::Calm);

    const float dt = 0.25f;
    const int steps = static_cast<int>(1400.0f / dt); // four full cycles + part of a fifth
    std::vector<WeatherStage> transitions;
    WeatherStage previous = cycle.stage();
    for (int i = 0; i < steps; ++i) {
        const WeatherCycleMultipliers m = cycle.update(dt);
        const WeatherCycleMultipliers current = cycle.multipliers();
        QVERIFY(near(m.densityScale, current.densityScale, 1e-6f));
        QVERIFY(near(m.fallSpeedScale, current.fallSpeedScale, 1e-6f));
        QVERIFY(near(m.windScale, current.windScale, 1e-6f));
        QVERIFY(near(m.gustScale, current.gustScale, 1e-6f));

        if (cycle.stage() != previous) {
            transitions.push_back(cycle.stage());
            previous = cycle.stage();
        }
    }

    // Every stage change only happens after a completed ramp, so the sequence must be
    // Calm -> Steady -> Flurry -> Blizzard -> Calm repeated for the whole run.
    QVERIFY(transitions.size() >= 16);
    const WeatherStage expected[4] = {
        WeatherStage::Steady,
        WeatherStage::Flurry,
        WeatherStage::Blizzard,
        WeatherStage::Calm,
    };
    for (std::size_t i = 0; i < transitions.size(); ++i) {
        QCOMPARE(static_cast<int>(transitions[i]),
                 static_cast<int>(expected[i % 4]));
    }

    // A full cycle is 300 s at periodMinutes = 5; the first return to Calm is at ~300 s.
    const auto firstCalm = std::find_if(transitions.begin(), transitions.end(),
                                        [](WeatherStage s) {
                                            return s == WeatherStage::Calm;
                                        });
    QVERIFY(firstCalm != transitions.end());
}

void TestWeatherCycle::rampDurationAndRandomizedHolds()
{
    WeatherCycle cycle(88);
    cycle.setConfig(enabledConfig(5.0f));
    cycle.reset();

    const float dt = 0.1f;
    const int steps = static_cast<int>(600.0f / dt); // two full cycles
    bool previousRamping = cycle.isRamping();
    float phaseStart = 0.0f;
    std::vector<float> rampDurations;
    std::vector<float> holdDurations;

    for (int i = 1; i <= steps; ++i) {
        const float t = static_cast<float>(i) * dt;
        cycle.update(dt);
        const bool ramping = cycle.isRamping();
        if (ramping != previousRamping) {
            const float duration = t - phaseStart;
            if (ramping) {
                holdDurations.push_back(duration);
            } else {
                rampDurations.push_back(duration);
            }
            phaseStart = t;
            previousRamping = ramping;
        }
    }

    QVERIFY(rampDurations.size() >= 4);
    for (const float duration : rampDurations) {
        const float error = std::abs(duration - WeatherCycle::kRampSeconds);
        QVERIFY2(error <= 0.25f,
                 qPrintable(QStringLiteral("ramp duration %1 s, expected %2 s")
                                .arg(duration)
                                .arg(WeatherCycle::kRampSeconds)));
    }

    QVERIFY(holdDurations.size() >= 4);
    const auto holdRange = std::minmax_element(holdDurations.begin(), holdDurations.end());
    QVERIFY2(*holdRange.second - *holdRange.first > 1.0f,
             "holds should be randomized between cycles/stages");
}

void TestWeatherCycle::smoothRamps()
{
    WeatherCycle cycle(7);
    cycle.setConfig(enabledConfig(5.0f));
    cycle.reset();

    const float dt = 0.1f;
    const int steps = 9000; // 900 s = 3 cycles
    WeatherCycleMultipliers previous = cycle.multipliers();
    float maxDelta = 0.0f;
    float minGust = previous.gustScale;
    float maxGust = previous.gustScale;
    bool sawRamp = false;

    for (int i = 0; i < steps; ++i) {
        const WeatherCycleMultipliers current = cycle.update(dt);
        sawRamp = sawRamp || cycle.isRamping();

        const float delta = std::max({
            std::abs(current.densityScale - previous.densityScale),
            std::abs(current.fallSpeedScale - previous.fallSpeedScale),
            std::abs(current.windScale - previous.windScale),
            std::abs(current.gustScale - previous.gustScale),
        });
        maxDelta = std::max(maxDelta, delta);
        minGust = std::min(minGust, current.gustScale);
        maxGust = std::max(maxGust, current.gustScale);
        previous = current;
    }

    QVERIFY(sawRamp);

    // Smoothstep over a 45 s ramp has a peak slope of 1.5 / 45 per second. The largest
    // adjacent stage delta at intensity 1.0 is gust 2.80 - 0.55 = 2.25, so a 0.1 s step
    // may change by at most ~0.0075 (no jumps at stage boundaries).
    QVERIFY2(maxDelta < 0.012f,
             qPrintable(QStringLiteral("max per-step delta %1").arg(maxDelta)));

    // The run actually swept the full Calm <-> Blizzard range.
    QVERIFY(maxGust > 2.6f);
    QVERIFY(minGust < 0.7f);
    QVERIFY(maxGust - minGust > 2.0f);
}

void TestWeatherCycle::intensityScaleScalesDeviations()
{
    WeatherCycle low(99);
    WeatherCycle normal(99);
    WeatherCycle high(99);
    low.setConfig(enabledConfig(5.0f, true, 0.5f));
    normal.setConfig(enabledConfig(5.0f, true, 1.0f));
    high.setConfig(enabledConfig(5.0f, true, 2.0f));
    low.reset();
    normal.reset();
    high.reset();

    const float dt = 0.25f;
    float maxError = 0.0f;
    float lowMaxDensity = 0.0f;
    float normalMaxDensity = 0.0f;
    float highMaxDensity = 0.0f;
    bool stagesMatch = true;

    for (int i = 0; i < 2400; ++i) { // 600 s = 2 cycles
        const WeatherCycleMultipliers l = low.update(dt);
        const WeatherCycleMultipliers n = normal.update(dt);
        const WeatherCycleMultipliers h = high.update(dt);

        stagesMatch = stagesMatch && (low.stage() == normal.stage())
            && (high.stage() == normal.stage());

        const auto check = [&](float lv, float nv, float hv) {
            maxError = std::max(maxError, std::abs(lv - (1.0f + (nv - 1.0f) * 0.5f)));
            maxError = std::max(maxError, std::abs(hv - (1.0f + (nv - 1.0f) * 2.0f)));
        };
        check(l.densityScale, n.densityScale, h.densityScale);
        check(l.fallSpeedScale, n.fallSpeedScale, h.fallSpeedScale);
        check(l.windScale, n.windScale, h.windScale);
        check(l.gustScale, n.gustScale, h.gustScale);

        lowMaxDensity = std::max(lowMaxDensity, l.densityScale);
        normalMaxDensity = std::max(normalMaxDensity, n.densityScale);
        highMaxDensity = std::max(highMaxDensity, h.densityScale);
    }

    QVERIFY(stagesMatch);
    QVERIFY2(maxError < 1e-4f,
             qPrintable(QStringLiteral("intensity scaling error %1").arg(maxError)));
    QVERIFY(lowMaxDensity < normalMaxDensity);
    QVERIFY(normalMaxDensity < highMaxDensity);
}

void TestWeatherCycle::allowBlizzardFalseCapsAtFlurry()
{
    WeatherCycle cycle(2024);
    cycle.setConfig(enabledConfig(5.0f, false));
    cycle.reset();
    QVERIFY(cycle.stage() == WeatherStage::Calm);

    const float dt = 0.25f;
    const int steps = static_cast<int>(1500.0f / dt); // five cycles
    bool sawCalm = false;
    bool sawSteady = false;
    bool sawFlurry = false;
    bool sawBlizzard = false;
    bool exceededFlurry = false;
    std::vector<WeatherStage> transitions;
    WeatherStage previous = cycle.stage();

    for (int i = 0; i < steps; ++i) {
        const WeatherCycleMultipliers m = cycle.update(dt);
        const WeatherStage current = cycle.stage();

        sawCalm = sawCalm || current == WeatherStage::Calm;
        sawSteady = sawSteady || current == WeatherStage::Steady;
        sawFlurry = sawFlurry || current == WeatherStage::Flurry;
        sawBlizzard = sawBlizzard || current == WeatherStage::Blizzard;

        if (current != previous) {
            transitions.push_back(current);
            previous = current;
        }

        // At intensity 1.0 the Flurry reference level is the cap when Blizzard is off.
        exceededFlurry = exceededFlurry
            || m.densityScale > 1.35f + 1e-3f
            || m.fallSpeedScale > 1.12f + 1e-3f
            || m.windScale > 1.50f + 1e-3f
            || m.gustScale > 1.85f + 1e-3f;
    }

    QVERIFY(!sawBlizzard);
    QVERIFY(sawCalm);
    QVERIFY(sawSteady);
    QVERIFY(sawFlurry);
    QVERIFY(!exceededFlurry);

    QVERIFY(transitions.size() >= 12);
    const WeatherStage expected[3] = {
        WeatherStage::Steady,
        WeatherStage::Flurry,
        WeatherStage::Calm,
    };
    for (std::size_t i = 0; i < transitions.size(); ++i) {
        QCOMPARE(static_cast<int>(transitions[i]),
                 static_cast<int>(expected[i % 3]));
    }
}

void TestWeatherCycle::periodMinutesScalesFullCycle()
{
    const float cycle5 = measureFullCycleSeconds(5.0f);
    const float cycle20 = measureFullCycleSeconds(20.0f);

    QVERIFY(cycle5 > 0.0f);
    QVERIFY(cycle20 > 0.0f);
    QVERIFY2(std::abs(cycle5 - 300.0f) <= 1.0f,
             qPrintable(QStringLiteral("5 min cycle measured %1 s").arg(cycle5)));
    QVERIFY2(std::abs(cycle20 - 1200.0f) <= 1.0f,
             qPrintable(QStringLiteral("20 min cycle measured %1 s").arg(cycle20)));
    QVERIFY2(std::abs(cycle20 / cycle5 - 4.0f) < 0.01f,
             qPrintable(QStringLiteral("cycle ratio %1").arg(cycle20 / cycle5)));
}

void TestWeatherCycle::disabledReturnsNeutralAndDoesNotAdvance()
{
    WeatherCycle disabled(77);
    WeatherCycleConfig offCfg = enabledConfig(5.0f);
    offCfg.enabled = false;
    disabled.setConfig(offCfg);

    const WeatherStage initialStage = disabled.stage();
    for (int i = 0; i < 600; ++i) {
        const WeatherCycleMultipliers m = disabled.update(1.0f);
        if (!isNeutral(m) || !isNeutral(disabled.multipliers())) {
            QFAIL("disabled cycle returned non-neutral multipliers");
        }
        QVERIFY(disabled.stage() == initialStage);
    }
    QVERIFY(disabled.stage() == WeatherStage::Calm);

    // Enabling after a long disabled span continues from the untouched initial state:
    // at t = 1.0 the Calm reference level, not some advanced stage.
    WeatherCycleConfig onCfg = offCfg;
    onCfg.enabled = true;
    disabled.setConfig(onCfg);
    const WeatherCycleMultipliers first = disabled.update(1.0f);
    QVERIFY(disabled.stage() == WeatherStage::Calm);
    QVERIFY(near(first.densityScale, 0.60f));
    QVERIFY(near(first.fallSpeedScale, 0.88f));
    QVERIFY(near(first.windScale, 0.55f));
    QVERIFY(near(first.gustScale, 0.55f));

    // Freeze check against an identical twin that was never disabled.
    WeatherCycle a(314);
    WeatherCycle b(314);
    a.setConfig(enabledConfig(5.0f));
    b.setConfig(enabledConfig(5.0f));
    a.reset();
    b.reset();

    a.update(37.0f);
    b.update(37.0f);
    const WeatherStage stageBefore = a.stage();
    QVERIFY(stageBefore == b.stage());
    QVERIFY(near(a.multipliers().densityScale, b.multipliers().densityScale, 1e-6f));

    WeatherCycleConfig freezeCfg = enabledConfig(5.0f);
    freezeCfg.enabled = false;
    a.setConfig(freezeCfg);
    const WeatherCycleMultipliers neutral = a.update(5000.0f);
    QVERIFY(isNeutral(neutral));
    QVERIFY(isNeutral(a.multipliers()));
    QVERIFY(a.stage() == stageBefore);

    a.setConfig(enabledConfig(5.0f));
    const WeatherCycleMultipliers ma = a.update(2.5f);
    const WeatherCycleMultipliers mb = b.update(2.5f);
    QVERIFY(a.stage() == b.stage());
    QVERIFY(near(ma.densityScale, mb.densityScale, 1e-6f));
    QVERIFY(near(ma.fallSpeedScale, mb.fallSpeedScale, 1e-6f));
    QVERIFY(near(ma.windScale, mb.windScale, 1e-6f));
    QVERIFY(near(ma.gustScale, mb.gustScale, 1e-6f));
}

void TestWeatherCycle::configValuesAreClamped()
{
    WeatherCycle cycle(1);

    WeatherCycleConfig cfg = enabledConfig(1.0f, true, 10.0f);
    cycle.setConfig(cfg);
    QVERIFY(near(cycle.config().periodMinutes, 5.0f));
    QVERIFY(near(cycle.config().intensityScale, 2.0f));

    cfg.periodMinutes = 500.0f;
    cfg.intensityScale = -3.0f;
    cycle.setConfig(cfg);
    QVERIFY(near(cycle.config().periodMinutes, 60.0f));
    QVERIFY(near(cycle.config().intensityScale, 0.5f));

    cfg.periodMinutes = std::numeric_limits<float>::quiet_NaN();
    cfg.intensityScale = std::numeric_limits<float>::infinity();
    cycle.setConfig(cfg);
    QVERIFY(near(cycle.config().periodMinutes, 20.0f));
    QVERIFY(near(cycle.config().intensityScale, 1.0f));
}

void TestWeatherCycle::sharedConfigLimitsMatchHistoricalBounds()
{
    QCOMPARE(config_limits::kWeatherCyclePeriodMinMinutes, 5);
    QCOMPARE(config_limits::kWeatherCyclePeriodMaxMinutes, 60);
    QCOMPARE(config_limits::kWeatherIntensityScaleMin, 0.5f);
    QCOMPARE(config_limits::kWeatherIntensityScaleMax, 2.0f);

    WeatherCycle cycle(7);
    // Values exactly on each shared boundary pass through unchanged.
    cycle.setConfig(enabledConfig(static_cast<float>(config_limits::kWeatherCyclePeriodMinMinutes),
                                  true, config_limits::kWeatherIntensityScaleMin));
    QCOMPARE(cycle.config().periodMinutes,
             static_cast<float>(config_limits::kWeatherCyclePeriodMinMinutes));
    QCOMPARE(cycle.config().intensityScale, 0.5f);

    cycle.setConfig(enabledConfig(static_cast<float>(config_limits::kWeatherCyclePeriodMaxMinutes),
                                  true, config_limits::kWeatherIntensityScaleMax));
    QCOMPARE(cycle.config().periodMinutes,
             static_cast<float>(config_limits::kWeatherCyclePeriodMaxMinutes));
    QCOMPARE(cycle.config().intensityScale, 2.0f);

    // One step outside either boundary clamps to the shared constant.
    cycle.setConfig(enabledConfig(4.99f, true, 0.49f));
    QCOMPARE(cycle.config().periodMinutes, 5.0f);
    QCOMPARE(cycle.config().intensityScale, 0.5f);
    cycle.setConfig(enabledConfig(60.01f, true, 2.01f));
    QCOMPARE(cycle.config().periodMinutes, 60.0f);
    QCOMPARE(cycle.config().intensityScale, 2.0f);
}

QTEST_APPLESS_MAIN(TestWeatherCycle)
#include "test_weather_cycle.moc"
