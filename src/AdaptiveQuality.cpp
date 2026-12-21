#include "AdaptiveQuality.h"

#include "ConfigLimits.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr float kDefaultMinScale = 0.45f;
constexpr float kDefaultSensitivity = 1.0f;

AdaptiveQualityConfig sanitizeConfig(AdaptiveQualityConfig config)
{
    if (!std::isfinite(config.minScale)) {
        config.minScale = kDefaultMinScale;
    }
    if (!std::isfinite(config.sensitivity)) {
        config.sensitivity = kDefaultSensitivity;
    }
    config.minScale = std::clamp(config.minScale, config_limits::kAdaptiveQualityMinScaleMin,
                                 config_limits::kAdaptiveQualityMinScaleMax);
    config.sensitivity =
        std::clamp(config.sensitivity, config_limits::kAdaptiveQualitySensitivityMin,
                   config_limits::kAdaptiveQualitySensitivityMax);
    return config;
}
} // namespace

AdaptiveQualityController::AdaptiveQualityController(const AdaptiveQualityConfig &config)
    : m_config(sanitizeConfig(config))
{
    rebuildLadder();
    reset();
}

void AdaptiveQualityController::setConfig(const AdaptiveQualityConfig &config)
{
    // Only reset timers/accumulators when a relevant limit actually changes. The overlay
    // calls applyConfig() for unrelated edits (density, lights, etc.); treating those as
    // config changes used to wipe accumulated evidence every time, delaying adaptation.
    const AdaptiveQualityConfig sanitized = sanitizeConfig(config);
    if (sanitized.minScale == m_config.minScale &&
        sanitized.sensitivity == m_config.sensitivity) {
        return;
    }
    const int currentLevel = m_state.level;
    m_config = sanitized;
    rebuildLadder();
    const int clampedLevel = std::clamp(currentLevel, 0, maxLevel());
    m_state = m_ladder[static_cast<size_t>(clampedLevel)];
    m_overBudgetSec = 0.0f;
    m_headroomSec = 0.0f;
}

void AdaptiveQualityController::rebuildLadder()
{
    m_ladder.clear();

    auto pushLevel = [this](float density, float decoration) {
        AdaptiveQualityState levelState;
        levelState.densityScale = density;
        levelState.decorationDetailScale = decoration;
        levelState.level = static_cast<int>(m_ladder.size());
        m_ladder.push_back(levelState);
    };

    // Density ladder: 1.0 -> 0.8 -> 0.6 -> minScale. Skip rungs at or below the configured
    // minimum so the ladder stays strictly monotonic for every minScale in [0.3, 1.0].
    pushLevel(1.0f, 1.0f);
    float lastDensity = 1.0f;
    for (const float density : {0.8f, 0.6f}) {
        if (density < lastDensity && density > m_config.minScale) {
            pushLevel(density, 1.0f);
            lastDensity = density;
        }
    }
    if (m_config.minScale < lastDensity) {
        pushLevel(m_config.minScale, 1.0f);
    }

    // Once density is exhausted, step decoration detail down.
    for (const float decoration : {0.75f, 0.5f, 0.25f}) {
        pushLevel(m_config.minScale, decoration);
    }
}

AdaptiveQualityState AdaptiveQualityController::update(float frameMs,
                                                       float targetFrameMs,
                                                       bool idleThrottleActive,
                                                       float elapsedDtSec)
{
    if (idleThrottleActive) {
        // Idle throttling lowers the wall-clock frame rate on purpose. Pause the controller
        // and clear the accumulators so the idle cap can never look like a performance problem.
        m_overBudgetSec = 0.0f;
        m_headroomSec = 0.0f;
        return m_state;
    }

    if (!std::isfinite(frameMs) || !std::isfinite(targetFrameMs) || frameMs <= 0.0f
        || targetFrameMs <= 0.0f) {
        return m_state;
    }

    const float wallDtSec = (elapsedDtSec >= 0.0f && std::isfinite(elapsedDtSec))
                                ? elapsedDtSec
                                : (frameMs * 0.001f);
    const float scaledDtSec = wallDtSec * m_config.sensitivity;

    // Advance the post-step-up dwell in wall-clock time regardless of frame classification.
    const bool cooldownActiveThisFrame = m_stepUpCooldownRemaining > 0.0f;
    if (cooldownActiveThisFrame) {
        m_stepUpCooldownRemaining =
            std::max(0.0f, m_stepUpCooldownRemaining - wallDtSec);
    }

    if (frameMs > targetFrameMs * kOverBudgetFactor) {
        m_overBudgetSec += scaledDtSec;
        m_headroomSec = 0.0f;
        if (m_overBudgetSec >= kStepDownSeconds) {
            m_overBudgetSec = 0.0f;
            if (m_state.level < maxLevel()) {
                m_state = m_ladder[static_cast<size_t>(m_state.level + 1)];
            }
        }
    } else if (frameMs < targetFrameMs * kHeadroomFactor) {
        m_overBudgetSec = 0.0f;
        if (cooldownActiveThisFrame || m_stepUpCooldownRemaining > 0.0f) {
            // Do not bank headroom during the dwell: a full kStepUpSeconds window is
            // required after the cooldown expires.
            m_headroomSec = 0.0f;
        } else {
            m_headroomSec += scaledDtSec;
            if (m_headroomSec >= kStepUpSeconds) {
                m_headroomSec = 0.0f;
                if (m_state.level > 0) {
                    m_state = m_ladder[static_cast<size_t>(m_state.level - 1)];
                    m_stepUpCooldownRemaining = kStepUpCooldownSeconds;
                }
            }
        }
    } else {
        // Deadband: not clearly over budget and not clearly under it. Require continuous
        // evidence in one direction so jitter around the target cannot cause oscillation.
        m_overBudgetSec = 0.0f;
        m_headroomSec = 0.0f;
    }

    return m_state;
}

void AdaptiveQualityController::reset()
{
    m_overBudgetSec = 0.0f;
    m_headroomSec = 0.0f;
    m_stepUpCooldownRemaining = 0.0f;
    if (m_ladder.empty()) {
        m_state = AdaptiveQualityState{};
    } else {
        m_state = m_ladder.front();
    }
}
