#pragma once

#include <vector>

// Standalone adaptive-quality controller (plan phase 3.2).
// Pure logic: no Qt, no dependency on SnowSimulation/Config so it can be unit-tested in
// isolation and wired into OverlayWindow for per-frame adaptive quality.

struct AdaptiveQualityConfig {
    float minScale = 0.45f;   // adaptiveQualityMinScale   (0.3 - 1.0)
    float sensitivity = 1.0f; // adaptiveQualitySensitivity (0.5 - 2.0)
};

struct AdaptiveQualityState {
    float densityScale = 1.0f;          // particle density multiplier
    float decorationDetailScale = 1.0f; // decoration detail multiplier
    int level = 0;                      // ladder index, 0 = full quality
};

class AdaptiveQualityController
{
public:
    // Thresholds in seconds at sensitivity 1.0. Sensitivity scales reaction speed:
    // effective thresholds are kStepDownSeconds / sensitivity and kStepUpSeconds / sensitivity.
    static constexpr float kStepDownSeconds = 1.0f;
    static constexpr float kStepUpSeconds = 5.0f;
    // Dwell time (wall-clock seconds) after a step-up during which another step-up cannot
    // repeat, and during which headroom is not accumulated. Prevents oscillation at a boundary
    // where the extra headroom from stepping down immediately triggers a step-up again.
    static constexpr float kStepUpCooldownSeconds = 12.0f;

    // Hysteresis band around targetFrameMs. Frames above kOverBudgetFactor * target count as
    // over budget; frames below kHeadroomFactor * target count as headroom; frames in between
    // are a deadband that clears both accumulators so jitter cannot cause oscillation.
    static constexpr float kOverBudgetFactor = 1.05f;
    static constexpr float kHeadroomFactor = 0.85f;

    explicit AdaptiveQualityController(const AdaptiveQualityConfig &config = {});

    void setConfig(const AdaptiveQualityConfig &config);
    AdaptiveQualityConfig config() const { return m_config; }

    // Call once per rendered frame.
    //  frameMs            measured CPU/GPU work cost in ms (falls back to wall interval when elapsedDtSec < 0)
    //  targetFrameMs      budget for the current pacing target (1000 / effective fps)
    //  idleThrottleActive when true the controller pauses and resets its accumulators so the
    //                     idle FPS cap never triggers quality degradation
    //  elapsedDtSec       real elapsed wall dt in seconds for advancing step-down/up timers;
    //                     when < 0, falls back to frameMs * 0.001f
    AdaptiveQualityState update(float frameMs,
                                float targetFrameMs,
                                bool idleThrottleActive,
                                float elapsedDtSec = -1.0f);

    AdaptiveQualityState state() const { return m_state; }
    int maxLevel() const { return static_cast<int>(m_ladder.size()) - 1; }
    void reset();
    // Test seam
    float stepUpCooldownRemaining() const { return m_stepUpCooldownRemaining; }

private:
    void rebuildLadder();

    AdaptiveQualityConfig m_config;
    AdaptiveQualityState m_state;
    std::vector<AdaptiveQualityState> m_ladder;
    float m_overBudgetSec = 0.0f; // effective (sensitivity-scaled) seconds over budget
    float m_headroomSec = 0.0f;   // effective (sensitivity-scaled) seconds of headroom
    float m_stepUpCooldownRemaining = 0.0f; // wall-clock seconds of post-step-up dwell
};
