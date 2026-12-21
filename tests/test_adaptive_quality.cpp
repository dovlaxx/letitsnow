#include "AdaptiveQuality.h"
#include "ConfigLimits.h"

#include <QtTest>

#include <limits>
#include <vector>

#include "TestEnvGuard.h"

namespace
{
const TestEnvGuard g_testEnvGuard;

void feedFrames(AdaptiveQualityController &controller,
                int frames,
                float frameMs,
                float targetMs,
                bool idleThrottleActive = false)
{
    for (int i = 0; i < frames; ++i) {
        controller.update(frameMs, targetMs, idleThrottleActive);
    }
}

// Feeds frames until the ladder level changes. Returns the number of frames needed, or 0 if
// the level did not change within maxFrames.
int feedUntilLevelChanges(AdaptiveQualityController &controller,
                          int maxFrames,
                          float frameMs,
                          float targetMs,
                          bool idleThrottleActive = false)
{
    const int startLevel = controller.state().level;
    for (int i = 1; i <= maxFrames; ++i) {
        controller.update(frameMs, targetMs, idleThrottleActive);
        if (controller.state().level != startLevel) {
            return i;
        }
    }
    return 0;
}

struct ExpectedLevel {
    float densityScale;
    float decorationDetailScale;
};

// Descends through every rung, asserting the exact monotonic sequence and the ~1 s timeout
// (sensitivity 1.0; 20 ms frames against a 10 ms budget => 1 s of over-budget time).
void verifyFullDescent(AdaptiveQualityController &controller,
                       const std::vector<ExpectedLevel> &expected)
{
    constexpr float kTargetMs = 10.0f;
    constexpr float kOverFrameMs = 20.0f;

    QCOMPARE(controller.state().level, 0);
    QCOMPARE(controller.state().densityScale, expected.front().densityScale);
    QCOMPARE(controller.state().decorationDetailScale, expected.front().decorationDetailScale);

    AdaptiveQualityState previous = controller.state();
    for (int level = 1; level < static_cast<int>(expected.size()); ++level) {
        // 40 frames = 0.8 s of over-budget time: must not have stepped down yet.
        feedFrames(controller, 40, kOverFrameMs, kTargetMs);
        QCOMPARE(controller.state().level, level - 1);

        // Crossing 1 s (between 0.8 s and 1.4 s) steps down exactly one rung.
        const int frames = feedUntilLevelChanges(controller, 30, kOverFrameMs, kTargetMs);
        QVERIFY2(frames > 0 && frames <= 30, "expected a monotonic step down after ~1 s");

        const AdaptiveQualityState current = controller.state();
        QCOMPARE(current.level, level);
        QCOMPARE(current.densityScale, expected[static_cast<size_t>(level)].densityScale);
        QCOMPARE(current.decorationDetailScale,
                 expected[static_cast<size_t>(level)].decorationDetailScale);
        // Monotonic non-increasing quality.
        QVERIFY(current.densityScale <= previous.densityScale);
        QVERIFY(current.decorationDetailScale <= previous.decorationDetailScale);
        QVERIFY(current.densityScale < previous.densityScale
                || current.decorationDetailScale < previous.decorationDetailScale);
        previous = current;
    }
}

// Steps all the way down for the default ladder, then climbs back up rung by rung.
void verifyFullAscent(AdaptiveQualityController &controller,
                      const std::vector<ExpectedLevel> &expected)
{
    constexpr float kTargetMs = 10.0f;
    constexpr float kOverFrameMs = 20.0f;
    constexpr float kHeadroomFrameMs = 5.0f; // 50 % of budget => clear headroom

    for (int level = 1; level < static_cast<int>(expected.size()); ++level) {
        const int frames = feedUntilLevelChanges(controller, 100, kOverFrameMs, kTargetMs);
        QVERIFY(frames > 0);
    }
    QCOMPARE(controller.state().level, static_cast<int>(expected.size()) - 1);
    const int bottom = controller.state().level;

    AdaptiveQualityState previous = controller.state();
    for (int level = bottom - 1; level >= 0; --level) {
        if (level < bottom - 1) {
            // Post-step-up dwell: 12 s of wall time at 5 ms/frame (2400 frames) must elapse
            // before recovery can continue; headroom during the dwell does not accumulate.
            feedFrames(controller, 2400, kHeadroomFrameMs, kTargetMs);
            QCOMPARE(controller.state().level, level + 1);
        }
        // 4.5 s of headroom at 5 ms/frame (900 frames) is not enough to step up.
        feedFrames(controller, 900, kHeadroomFrameMs, kTargetMs);
        QCOMPARE(controller.state().level, level + 1);

        // Crossing 5 s happens within the next 1.1 s (220 frames).
        const int frames = feedUntilLevelChanges(controller, 220, kHeadroomFrameMs, kTargetMs);
        QVERIFY2(frames > 0 && frames <= 220,
                 "expected a stable step up shortly after the 5 s headroom window");

        const AdaptiveQualityState current = controller.state();
        QCOMPARE(current.level, level);
        QCOMPARE(current.densityScale, expected[static_cast<size_t>(level)].densityScale);
        QCOMPARE(current.decorationDetailScale,
                 expected[static_cast<size_t>(level)].decorationDetailScale);
        // Monotonic non-decreasing quality on the way up.
        QVERIFY(current.densityScale >= previous.densityScale);
        QVERIFY(current.decorationDetailScale >= previous.decorationDetailScale);
        previous = current;
    }
}
} // namespace

class TestAdaptiveQuality : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initialStateIsFullQuality();
    void monotonicStepDownThroughLadder();
    void stableStepUpRequiresFiveSecondsHeadroom();
    void stepUpReversesLadder();
    void sensitivityScalesReactionSpeed();
    void noOscillationWithDeadbandAndMixedFrames();
    void idleThrottleNeverDegradesAt30FpsCap();
    void idleThrottlePausesAndResetsAccumulators();
    void resetRestoresFullQualityAndClearsAccumulators();
    void customMinScaleBuildsMonotonicLadder();
    void setConfigClampsLevelAndConfig();
    void invalidInputsAndSingleLargeFrame();
    void vsyncRecoveryWithWorkTime();
    void configChangeOnlyResetsWhenLimitsChange();
    void stepUpCooldownPreventsOscillationAtBoundary();
    void sharedConfigLimitsMatchHistoricalBounds();
};

void TestAdaptiveQuality::initialStateIsFullQuality()
{
    AdaptiveQualityController controller;
    const AdaptiveQualityState state = controller.state();
    QCOMPARE(state.densityScale, 1.0f);
    QCOMPARE(state.decorationDetailScale, 1.0f);
    QCOMPARE(state.level, 0);
    QCOMPARE(controller.maxLevel(), 6);

    const AdaptiveQualityState updated = controller.update(16.6f, 16.6f, false);
    QCOMPARE(updated.level, 0);
    QCOMPARE(updated.densityScale, 1.0f);
    QCOMPARE(updated.decorationDetailScale, 1.0f);
}

void TestAdaptiveQuality::monotonicStepDownThroughLadder()
{
    AdaptiveQualityController controller;
    const std::vector<ExpectedLevel> expected = {
        {1.0f, 1.0f},  // level 0: full
        {0.8f, 1.0f},  // level 1: density 0.8
        {0.6f, 1.0f},  // level 2: density 0.6
        {0.45f, 1.0f}, // level 3: density minScale
        {0.45f, 0.75f}, // level 4: decoration steps down after density exhausted
        {0.45f, 0.5f},  // level 5
        {0.45f, 0.25f}, // level 6
    };
    verifyFullDescent(controller, expected);

    // Bottom of the ladder is stable; further over-budget frames never go lower.
    feedFrames(controller, 500, 20.0f, 10.0f);
    QCOMPARE(controller.state().level, controller.maxLevel());
    QCOMPARE(controller.state().densityScale, 0.45f);
    QCOMPARE(controller.state().decorationDetailScale, 0.25f);
}

void TestAdaptiveQuality::stableStepUpRequiresFiveSecondsHeadroom()
{
    AdaptiveQualityController controller;
    constexpr float kTargetMs = 20.0f;

    // Step down twice: 30 ms frames against a 20 ms budget => ~1.2 s per rung.
    const int downFrames = feedUntilLevelChanges(controller, 200, 30.0f, kTargetMs);
    QVERIFY(downFrames > 0);
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 40, 30.0f, kTargetMs); // ~1.2 s more over budget
    QCOMPARE(controller.state().level, 2);

    // Clear headroom: 10 ms frames against a 20 ms budget.
    // 4.5 s (450 frames) must not step up yet.
    feedFrames(controller, 450, 10.0f, kTargetMs);
    QCOMPARE(controller.state().level, 2);
    QCOMPARE(controller.state().densityScale, 0.6f);

    // Continue past 5 s: one rung up to level 1, stopping on the exact step-up frame.
    const int upFrames = feedUntilLevelChanges(controller, 150, 10.0f, kTargetMs);
    QVERIFY(upFrames > 0 && upFrames <= 150);
    QCOMPARE(controller.state().level, 1);
    QCOMPARE(controller.state().densityScale, 0.8f);
    QCOMPARE(controller.stepUpCooldownRemaining(),
             AdaptiveQualityController::kStepUpCooldownSeconds);

    // Immediately afterwards a short burst of headroom must not climb further.
    feedFrames(controller, 100, 10.0f, kTargetMs); // 1.0 s
    QCOMPARE(controller.state().level, 1);

    // Post-step-up dwell: a full 12 s wall-clock cooldown must elapse, and headroom
    // accumulated during it is discarded, so a fresh 5 s headroom window is required.
    feedFrames(controller, 1100, 10.0f, kTargetMs); // reaches 12.0 s since the step-up
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 450, 10.0f, kTargetMs); // 4.5 s fresh headroom
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 100, 10.0f, kTargetMs); // +1.0 s crosses the 5 s window
    QCOMPARE(controller.state().level, 0);
    QCOMPARE(controller.state().densityScale, 1.0f);
    QCOMPARE(controller.state().decorationDetailScale, 1.0f);

    // Already at full quality: sustained headroom never changes anything.
    feedFrames(controller, 1000, 10.0f, kTargetMs);
    QCOMPARE(controller.state().level, 0);
    QCOMPARE(controller.state().densityScale, 1.0f);
}

void TestAdaptiveQuality::stepUpReversesLadder()
{
    AdaptiveQualityController controller;
    const std::vector<ExpectedLevel> expected = {
        {1.0f, 1.0f},  {0.8f, 1.0f},  {0.6f, 1.0f},  {0.45f, 1.0f},
        {0.45f, 0.75f}, {0.45f, 0.5f}, {0.45f, 0.25f},
    };
    verifyFullAscent(controller, expected);
}

void TestAdaptiveQuality::sensitivityScalesReactionSpeed()
{
    constexpr float kTargetMs = 10.0f;
    constexpr float kOverFrameMs = 20.0f;
    constexpr float kHeadroomFrameMs = 5.0f;

    // High sensitivity (2.0): step down after ~0.5 s instead of 1 s.
    AdaptiveQualityController fast(AdaptiveQualityConfig{0.45f, 2.0f});
    feedFrames(fast, 20, kOverFrameMs, kTargetMs); // 0.4 s wall => 0.8 s effective
    QCOMPARE(fast.state().level, 0);
    feedFrames(fast, 10, kOverFrameMs, kTargetMs); // 0.6 s wall => 1.2 s effective
    QCOMPARE(fast.state().level, 1);

    // Step up after ~2.5 s of wall time instead of 5 s.
    feedFrames(fast, 450, kHeadroomFrameMs, kTargetMs); // 2.25 s wall => 4.5 s effective
    QCOMPARE(fast.state().level, 1);
    feedFrames(fast, 100, kHeadroomFrameMs, kTargetMs); // 2.75 s wall => 5.5 s effective
    QCOMPARE(fast.state().level, 0);

    // Low sensitivity (0.5): step down after ~2 s instead of 1 s.
    AdaptiveQualityController slow(AdaptiveQualityConfig{0.45f, 0.5f});
    feedFrames(slow, 90, kOverFrameMs, kTargetMs); // 1.8 s wall => 0.9 s effective
    QCOMPARE(slow.state().level, 0);
    feedFrames(slow, 20, kOverFrameMs, kTargetMs); // 2.2 s wall => 1.1 s effective
    QCOMPARE(slow.state().level, 1);

    // Step up after ~10 s instead of 5 s.
    feedFrames(slow, 900, kHeadroomFrameMs, kTargetMs); // 4.5 s wall => 2.25 s effective
    QCOMPARE(slow.state().level, 1);
    feedFrames(slow, 400, kHeadroomFrameMs, kTargetMs); // 6.5 s wall => 3.25 s effective
    QCOMPARE(slow.state().level, 1);
    feedFrames(slow, 1000, kHeadroomFrameMs, kTargetMs); // 11.5 s wall => 5.75 s effective
    QCOMPARE(slow.state().level, 0);
}

void TestAdaptiveQuality::noOscillationWithDeadbandAndMixedFrames()
{
    AdaptiveQualityController controller;
    constexpr float kTargetMs = 10.0f;

    // Descend to level 2 so both step-down and step-up remain available. Stopping on the
    // exact frame of each step keeps the accumulator reset clean.
    for (int level = 1; level <= 2; ++level) {
        QVERIFY(feedUntilLevelChanges(controller, 200, 20.0f, kTargetMs) > 0);
        QCOMPARE(controller.state().level, level);
    }

    // Deadband frames (85 %..105 % of target): alternating 90 % and 104 % jitter.
    for (int i = 0; i < 2000; ++i) {
        controller.update((i % 2 == 0) ? 9.0f : 10.4f, kTargetMs, false);
    }
    QCOMPARE(controller.state().level, 2);

    // Steady frames near the target (95 %) also sit in the deadband.
    feedFrames(controller, 3000, 9.5f, kTargetMs);
    QCOMPARE(controller.state().level, 2);

    // Alternating over-budget (200 %) and clear headroom (50 %) frames: each frame resets
    // the opposite accumulator, so neither 1 s nor 5 s can ever accumulate.
    for (int i = 0; i < 1000; ++i) {
        controller.update(20.0f, kTargetMs, false);
        controller.update(5.0f, kTargetMs, false);
    }
    QCOMPARE(controller.state().level, 2);
    QCOMPARE(controller.state().densityScale, 0.6f);
    QCOMPARE(controller.state().decorationDetailScale, 1.0f);

    // Hysteresis after a legitimate step-up: stepping up at level 2 -> 1 then sitting in the
    // deadband must not immediately undo the step up.
    feedFrames(controller, 1100, 5.0f, kTargetMs); // 5.5 s headroom -> level 1
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 4000, 9.0f, kTargetMs); // 36 s of deadband frames
    QCOMPARE(controller.state().level, 1);
}

void TestAdaptiveQuality::idleThrottleNeverDegradesAt30FpsCap()
{
    AdaptiveQualityController controller;
    constexpr float kTarget60Ms = 1000.0f / 60.0f; // 16.667 ms
    constexpr float kIdleFrameMs = 33.3333f;       // 30 FPS idle cap wall interval

    // Simulate 33.3 s of idle-throttled 30 FPS frames: budget is 60 FPS (16.667 ms), wall
    // interval is 33.3 ms. Every frame reports idleThrottleActive == true => zero step-down.
    for (int i = 0; i < 1000; ++i) {
        const AdaptiveQualityState state = controller.update(kIdleFrameMs, kTarget60Ms, true);
        QCOMPARE(state.level, 0);
        QCOMPARE(state.densityScale, 1.0f);
        QCOMPARE(state.decorationDetailScale, 1.0f);
    }

    // Same check even when the target itself is the frame budget (33.3 ms over 16.6 ms target).
    AdaptiveQualityController second;
    feedFrames(second, 2000, 33.3f, 16.6f, true);
    QCOMPARE(second.state().level, 0);
    QCOMPARE(second.state().densityScale, 1.0f);
    QCOMPARE(second.state().decorationDetailScale, 1.0f);
}

void TestAdaptiveQuality::idleThrottlePausesAndResetsAccumulators()
{
    AdaptiveQualityController controller;
    constexpr float kTargetMs = 10.0f;

    // Accumulate 0.8 s of over-budget time, then a single idle-throttled frame resets it.
    feedFrames(controller, 40, 20.0f, kTargetMs); // 0.8 s
    QCOMPARE(controller.state().level, 0);
    const AdaptiveQualityState idleState = controller.update(33.3f, kTargetMs, true);
    QCOMPARE(idleState.level, 0);
    QCOMPARE(idleState.densityScale, 1.0f);

    // Another 0.8 s of over-budget time must still be below the threshold: the pre-idle
    // accumulator was cleared, otherwise 0.8 + 0.8 = 1.6 s would have stepped down.
    feedFrames(controller, 40, 20.0f, kTargetMs); // 0.8 s
    QCOMPARE(controller.state().level, 0);

    // Fresh 1.2 s after the idle frame crosses the threshold exactly once.
    feedFrames(controller, 20, 20.0f, kTargetMs); // +0.4 s => 1.2 s since idle
    QCOMPARE(controller.state().level, 1);

    // Idle throttle also pauses step-up and clears headroom accumulation.
    constexpr float kHeadroomFrameMs = 5.0f;
    feedFrames(controller, 1000, kHeadroomFrameMs, kTargetMs, true); // 5 s idle headroom
    QCOMPARE(controller.state().level, 1);

    // Remember frameMs is 5 ms here: 900 frames = 4.5 s of active headroom with 10 ms target
    // would step up; use 10 ms target and 5 ms frames. 4 s = 800 frames.
    feedFrames(controller, 800, 5.0f, kTargetMs); // 4.0 s active headroom
    QCOMPARE(controller.state().level, 1);
    controller.update(33.3f, kTargetMs, true); // resets headroom accumulator
    feedFrames(controller, 800, 5.0f, kTargetMs); // 4.0 s active headroom since reset
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 300, 5.0f, kTargetMs); // +1.5 s => 5.5 s since reset
    QCOMPARE(controller.state().level, 0);
}

void TestAdaptiveQuality::resetRestoresFullQualityAndClearsAccumulators()
{
    AdaptiveQualityController controller;
    constexpr float kTargetMs = 10.0f;

    // Descend several rungs.
    feedFrames(controller, 60, 20.0f, kTargetMs); // 1.2 s -> level 1
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 60, 20.0f, kTargetMs); // -> level 2
    QCOMPARE(controller.state().level, 2);
    feedFrames(controller, 60, 20.0f, kTargetMs); // -> level 3
    QCOMPARE(controller.state().level, 3);

    controller.reset();
    QCOMPARE(controller.state().level, 0);
    QCOMPARE(controller.state().densityScale, 1.0f);
    QCOMPARE(controller.state().decorationDetailScale, 1.0f);

    // Accumulators are cleared: 0.8 s of over-budget time does not step down.
    feedFrames(controller, 40, 20.0f, kTargetMs);
    QCOMPARE(controller.state().level, 0);
    feedFrames(controller, 20, 20.0f, kTargetMs); // +0.4 s
    QCOMPARE(controller.state().level, 1);
}

void TestAdaptiveQuality::customMinScaleBuildsMonotonicLadder()
{
    // minScale 0.8: density rungs are 1.0 -> 0.8, then decoration detail steps down.
    AdaptiveQualityController highFloor(AdaptiveQualityConfig{0.8f, 1.0f});
    QCOMPARE(highFloor.maxLevel(), 4);
    const std::vector<ExpectedLevel> highExpected = {
        {1.0f, 1.0f}, {0.8f, 1.0f}, {0.8f, 0.75f}, {0.8f, 0.5f}, {0.8f, 0.25f},
    };
    verifyFullDescent(highFloor, highExpected);

    // minScale 1.0: no density reduction, decoration detail still steps down.
    AdaptiveQualityController noDensity(AdaptiveQualityConfig{1.0f, 1.0f});
    QCOMPARE(noDensity.maxLevel(), 3);
    const std::vector<ExpectedLevel> noDensityExpected = {
        {1.0f, 1.0f}, {1.0f, 0.75f}, {1.0f, 0.5f}, {1.0f, 0.25f},
    };
    verifyFullDescent(noDensity, noDensityExpected);

    // minScale 0.45 (default): 4 density rungs + 3 decoration rungs.
    AdaptiveQualityController standard;
    QCOMPARE(standard.maxLevel(), 6);
}

void TestAdaptiveQuality::setConfigClampsLevelAndConfig()
{
    AdaptiveQualityController controller;

    // Out-of-range config values are clamped to the documented ranges.
    const AdaptiveQualityConfig clamped = AdaptiveQualityConfig{0.01f, 99.0f};
    controller.setConfig(clamped);
    QCOMPARE(controller.config().minScale, 0.3f);
    QCOMPARE(controller.config().sensitivity, 2.0f);

    controller.setConfig(AdaptiveQualityConfig{-5.0f, -3.0f});
    QCOMPARE(controller.config().minScale, 0.3f);
    QCOMPARE(controller.config().sensitivity, 0.5f);

    // Descend to the bottom of the default ladder, then raise minScale to 1.0: the current
    // level is clamped to the new maximum and the state matches the rebuilt ladder.
    AdaptiveQualityController ladder;
    feedFrames(ladder, 7 * 60, 20.0f, 10.0f); // plenty of time to reach the bottom
    QCOMPARE(ladder.state().level, ladder.maxLevel());
    ladder.setConfig(AdaptiveQualityConfig{1.0f, 1.0f});
    QCOMPARE(ladder.maxLevel(), 3);
    QCOMPARE(ladder.state().level, 3);
    QCOMPARE(ladder.state().densityScale, 1.0f);
    QCOMPARE(ladder.state().decorationDetailScale, 0.25f);

    // setConfig with unchanged limits keeps the accumulated over-budget evidence:
    // 0.8 s then +0.4 s crosses 1 s and steps down. Changing a limit resets it instead.
    AdaptiveQualityController accum;
    feedFrames(accum, 40, 20.0f, 10.0f); // 0.8 s
    accum.setConfig(AdaptiveQualityConfig{0.45f, 1.0f});
    feedFrames(accum, 40, 20.0f, 10.0f); // +0.8 s -> 1.6 s total, crosses 1 s
    QCOMPARE(accum.state().level, 1);

    AdaptiveQualityController limitChanged;
    feedFrames(limitChanged, 40, 20.0f, 10.0f); // 0.8 s
    limitChanged.setConfig(AdaptiveQualityConfig{0.6f, 1.0f}); // minScale changed
    feedFrames(limitChanged, 40, 20.0f, 10.0f); // 0.8 s fresh, must not step down yet
    QCOMPARE(limitChanged.state().level, 0);
    feedFrames(limitChanged, 20, 20.0f, 10.0f); // +0.4 s crosses 1 s
    QCOMPARE(limitChanged.state().level, 1);
}

void TestAdaptiveQuality::invalidInputsAndSingleLargeFrame()
{
    AdaptiveQualityController controller;

    // Invalid frame/target values are ignored and do not accumulate.
    QCOMPARE(controller.update(0.0f, 10.0f, false).level, 0);
    QCOMPARE(controller.update(-5.0f, 10.0f, false).level, 0);
    QCOMPARE(controller.update(10.0f, 0.0f, false).level, 0);
    QCOMPARE(controller.update(10.0f, -1.0f, false).level, 0);
    QCOMPARE(controller.update(std::numeric_limits<float>::quiet_NaN(), 10.0f, false).level, 0);
    QCOMPARE(controller.update(std::numeric_limits<float>::infinity(), 10.0f, false).level, 0);

    // 0.8 s of valid over-budget time still does not step down after the invalid frames.
    feedFrames(controller, 40, 20.0f, 10.0f);
    QCOMPARE(controller.state().level, 0);
    feedFrames(controller, 20, 20.0f, 10.0f);
    QCOMPARE(controller.state().level, 1);

    // A single enormous frame steps down at most one rung per update.
    AdaptiveQualityController huge;
    const AdaptiveQualityState afterHuge = huge.update(5000.0f, 10.0f, false);
    QCOMPARE(afterHuge.level, 1);
    QCOMPARE(afterHuge.densityScale, 0.8f);
}

void TestAdaptiveQuality::vsyncRecoveryWithWorkTime()
{
    AdaptiveQualityController controller;
    constexpr float kTargetMs = 16.67f;
    constexpr float kWallDtSec = 0.01667f;
    constexpr float kFastWorkMs = 1.0f;
    constexpr float kSlowWorkMs = 20.0f;

    // Steady VSync-paced frames with light GPU/CPU work stay at full quality.
    for (int i = 0; i < 120; ++i) {
        controller.update(kFastWorkMs, kTargetMs, false, kWallDtSec);
    }
    QCOMPARE(controller.state().level, 0);
    QCOMPARE(controller.state().decorationDetailScale, 1.0f);

    // Sustained overload degrades past decoration detail < 0.75f.
    for (int i = 0; i < 360 && controller.state().decorationDetailScale >= 0.75f; ++i) {
        controller.update(kSlowWorkMs, kTargetMs, false, 0.020f);
    }
    QVERIFY(controller.state().level > 0);
    QVERIFY(controller.state().decorationDetailScale < 0.75f);

    // Returning to steady 60 Hz VSync with light work (1.0 ms < 0.85 * 16.67 ms)
    // must recover all the way back to full detail using real elapsed wall dt.
    const float cooldownSec = AdaptiveQualityController::kStepUpCooldownSeconds;
    const int maxRecoveryFrames =
        static_cast<int>(60.0f * (controller.state().level * (5.0f + cooldownSec) + 5.0f));
    for (int i = 0; i < maxRecoveryFrames && controller.state().level > 0; ++i) {
        controller.update(kFastWorkMs, kTargetMs, false, kWallDtSec);
    }
    QCOMPARE(controller.state().level, 0);
    QVERIFY(controller.state().decorationDetailScale >= 0.75f);
    QCOMPARE(controller.state().decorationDetailScale, 1.0f);
}

void TestAdaptiveQuality::configChangeOnlyResetsWhenLimitsChange()
{
    // Unrelated config churn (same sanitized limits) must not clear over-budget evidence.
    AdaptiveQualityController controller;
    constexpr float kTargetMs = 10.0f;
    feedFrames(controller, 40, 20.0f, kTargetMs); // 0.8 s over budget
    QCOMPARE(controller.state().level, 0);
    controller.setConfig(AdaptiveQualityConfig{0.45f, 1.0f});
    controller.setConfig(AdaptiveQualityConfig{0.45f, 1.0f});
    feedFrames(controller, 20, 20.0f, kTargetMs); // +0.4 s => crosses 1 s
    QCOMPARE(controller.state().level, 1);

    // Headroom evidence is likewise preserved across unchanged config updates.
    AdaptiveQualityController headroom;
    headroom.setConfig(AdaptiveQualityConfig{0.45f, 1.0f});
    // Step down once first so there is a rung to recover into.
    feedFrames(headroom, 60, 20.0f, kTargetMs); // 1.2 s -> level 1
    QCOMPARE(headroom.state().level, 1);
    feedFrames(headroom, 800, 5.0f, kTargetMs); // 4.0 s headroom
    headroom.setConfig(AdaptiveQualityConfig{0.45f, 1.0f});
    feedFrames(headroom, 400, 5.0f, kTargetMs); // +2.0 s => crosses 5 s
    QCOMPARE(headroom.state().level, 0);

    // Out-of-range values that sanitize to the already-applied limits are not a change.
    AdaptiveQualityController clampedSame;
    feedFrames(clampedSame, 40, 20.0f, kTargetMs); // 0.8 s
    clampedSame.setConfig(AdaptiveQualityConfig{0.29f, -4.0f}); // clamps to {0.3, 0.5}, differs
    QCOMPARE(clampedSame.config().minScale, 0.3f);
    // Sanitizing to the same limits again must be a no-op and preserve fresh accumulation.
    feedFrames(clampedSame, 20, 20.0f, kTargetMs); // 0.4 s wall * 0.5 sensitivity = 0.2 s
    QCOMPARE(clampedSame.state().level, 0);
    clampedSame.setConfig(AdaptiveQualityConfig{0.3f, 0.5f});
    feedFrames(clampedSame, 160, 20.0f, kTargetMs); // 3.2 s wall * 0.5 = 1.6 s + 0.2 > 1 s
    QCOMPARE(clampedSame.state().level, 1);

    // Changing minScale actually resets accumulators (existing ladder clamp behavior).
    AdaptiveQualityController changed;
    feedFrames(changed, 40, 20.0f, kTargetMs); // 0.8 s
    changed.setConfig(AdaptiveQualityConfig{0.6f, 1.0f});
    feedFrames(changed, 40, 20.0f, kTargetMs); // 0.8 s fresh, must not step down yet
    QCOMPARE(changed.state().level, 0);
    feedFrames(changed, 20, 20.0f, kTargetMs); // +0.4 s crosses 1 s
    QCOMPARE(changed.state().level, 1);
    QCOMPARE(changed.state().densityScale, 0.8f);
}

void TestAdaptiveQuality::stepUpCooldownPreventsOscillationAtBoundary()
{
    constexpr float kTargetMs = 10.0f;
    constexpr float kOverFrameMs = 20.0f;
    constexpr float kHeadroomFrameMs = 5.0f;

    AdaptiveQualityController controller;
    // Descend to level 2 so both directions are available.
    feedFrames(controller, 60, kOverFrameMs, kTargetMs); // 1.2 s -> level 1
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 60, kOverFrameMs, kTargetMs); // -> level 2
    QCOMPARE(controller.state().level, 2);
    QCOMPARE(controller.stepUpCooldownRemaining(), 0.0f);

    // First recovery does not need a cooldown and uses a full 5 s headroom window.
    const int firstUp = feedUntilLevelChanges(controller, 1100, kHeadroomFrameMs, kTargetMs);
    QVERIFY(firstUp > 0);
    QCOMPARE(controller.state().level, 1);
    QCOMPARE(controller.stepUpCooldownRemaining(),
             AdaptiveQualityController::kStepUpCooldownSeconds);

    // 11.5 s of headroom inside the 12 s cooldown must not step up and must not bank
    // headroom for after the cooldown.
    feedFrames(controller, 2300, kHeadroomFrameMs, kTargetMs); // 11.5 s
    QCOMPARE(controller.state().level, 1);
    QVERIFY(controller.stepUpCooldownRemaining() > 0.0f);

    // Crossing the end of the cooldown still requires a fresh full 5 s headroom window.
    feedFrames(controller, 100, kHeadroomFrameMs, kTargetMs); // 0.5 s -> cooldown ends
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 900, kHeadroomFrameMs, kTargetMs); // 4.5 s fresh headroom
    QCOMPARE(controller.state().level, 1);
    QVERIFY(feedUntilLevelChanges(controller, 120, kHeadroomFrameMs, kTargetMs) > 0);
    QCOMPARE(controller.state().level, 0);
    QCOMPARE(controller.stepUpCooldownRemaining(),
             AdaptiveQualityController::kStepUpCooldownSeconds);

    // Step-down remains unaffected while the post-step-up cooldown is active.
    feedFrames(controller, 60, kOverFrameMs, kTargetMs); // 1.2 s over budget -> level 1
    QCOMPARE(controller.state().level, 1);
    QVERIFY(controller.stepUpCooldownRemaining() > 0.0f);

    // Oscillation at the boundary: even with heavy headroom during cooldown, no step-up
    // happens until cooldown expires plus a full fresh 5 s headroom window.
    feedFrames(controller, 2000, kHeadroomFrameMs, kTargetMs); // 10 s, still inside cooldown
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 200, kHeadroomFrameMs, kTargetMs); // 1 s -> cooldown expired
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 900, kHeadroomFrameMs, kTargetMs); // 4.5 s fresh headroom
    QCOMPARE(controller.state().level, 1);
    feedFrames(controller, 120, kHeadroomFrameMs, kTargetMs); // crosses 5 s
    QCOMPARE(controller.state().level, 0);

    // Idle throttle pauses the dwell timer rather than consuming it.
    AdaptiveQualityController idle;
    feedFrames(idle, 60, kOverFrameMs, kTargetMs); // level 1
    QVERIFY(feedUntilLevelChanges(idle, 1100, kHeadroomFrameMs, kTargetMs) > 0);
    QCOMPARE(idle.state().level, 0);
    const float beforeIdle = idle.stepUpCooldownRemaining();
    QVERIFY(beforeIdle > 0.0f);
    feedFrames(idle, 100, kHeadroomFrameMs, kTargetMs, true); // idle-throttled frames
    QCOMPARE(idle.stepUpCooldownRemaining(), beforeIdle);

    // reset() clears the dwell timer as well.
    idle.reset();
    QCOMPARE(idle.stepUpCooldownRemaining(), 0.0f);
    QCOMPARE(idle.state().level, 0);
}

void TestAdaptiveQuality::sharedConfigLimitsMatchHistoricalBounds()
{
    QCOMPARE(config_limits::kAdaptiveQualityMinScaleMin, 0.3f);
    QCOMPARE(config_limits::kAdaptiveQualityMinScaleMax, 1.0f);
    QCOMPARE(config_limits::kAdaptiveQualitySensitivityMin, 0.5f);
    QCOMPARE(config_limits::kAdaptiveQualitySensitivityMax, 2.0f);

    AdaptiveQualityController controller;
    // Values exactly on each shared boundary pass through unchanged.
    controller.setConfig(AdaptiveQualityConfig{config_limits::kAdaptiveQualityMinScaleMin,
                                               config_limits::kAdaptiveQualitySensitivityMin});
    QCOMPARE(controller.config().minScale, 0.3f);
    QCOMPARE(controller.config().sensitivity, 0.5f);
    controller.setConfig(AdaptiveQualityConfig{config_limits::kAdaptiveQualityMinScaleMax,
                                               config_limits::kAdaptiveQualitySensitivityMax});
    QCOMPARE(controller.config().minScale, 1.0f);
    QCOMPARE(controller.config().sensitivity, 2.0f);

    // One step outside either boundary clamps to the shared constant.
    controller.setConfig(AdaptiveQualityConfig{0.29f, 0.49f});
    QCOMPARE(controller.config().minScale, 0.3f);
    QCOMPARE(controller.config().sensitivity, 0.5f);
    controller.setConfig(AdaptiveQualityConfig{1.01f, 2.01f});
    QCOMPARE(controller.config().minScale, 1.0f);
    QCOMPARE(controller.config().sensitivity, 2.0f);
}

QTEST_APPLESS_MAIN(TestAdaptiveQuality)
#include "test_adaptive_quality.moc"
