#include "WeatherCycle.h"

#include "ConfigLimits.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kMaxStepSeconds = 3600.0f;
constexpr float kMinMultiplier = 0.05f;

constexpr float kHoldWeightMin = 0.65f;
constexpr float kHoldWeightSpan = 0.70f; // weights in [0.65, 1.35)

struct StageLevels {
    float density;
    float fallSpeed;
    float wind;
    float gust;
};

// Reference levels at intensityScale == 1.0. Intensity scaling expands or compresses the
// deviation from neutral (1.0): value = 1 + (level - 1) * intensityScale.
constexpr StageLevels kStageLevels[4] = {
    // Calm
    {0.60f, 0.88f, 0.55f, 0.55f},
    // Steady
    {1.00f, 1.00f, 1.00f, 1.00f},
    // Flurry
    {1.35f, 1.12f, 1.50f, 1.85f},
    // Blizzard
    {1.80f, 1.25f, 2.20f, 2.80f},
};

int stageIndex(WeatherStage stage)
{
    return static_cast<int>(stage);
}

float clampFinite(float value, float fallback, float lo, float hi)
{
    if (!std::isfinite(value)) {
        value = fallback;
    }
    return std::clamp(value, lo, hi);
}

float smoothstep(float t)
{
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

WeatherCycle::WeatherCycle(std::uint32_t seed)
    : m_seed(seed)
{
    reset();
}

void WeatherCycle::setConfig(const WeatherCycleConfig &config)
{
    const float oldPeriod = m_config.periodMinutes;
    const bool oldAllowBlizzard = m_config.allowBlizzard;

    WeatherCycleConfig clamped = config;
    clamped.periodMinutes =
        clampFinite(config.periodMinutes, 20.0f,
                    static_cast<float>(config_limits::kWeatherCyclePeriodMinMinutes),
                    static_cast<float>(config_limits::kWeatherCyclePeriodMaxMinutes));
    clamped.intensityScale =
        clampFinite(config.intensityScale, 1.0f, config_limits::kWeatherIntensityScaleMin,
                    config_limits::kWeatherIntensityScaleMax);
    m_config = clamped;

    const bool scheduleChanged =
        (m_config.periodMinutes != oldPeriod) || (m_config.allowBlizzard != oldAllowBlizzard);
    if (!scheduleChanged) {
        return;
    }

    // Enforce the Blizzard cap even if a running cycle was already in Blizzard.
    if (!m_config.allowBlizzard && m_stage == WeatherStage::Blizzard) {
        m_stage = WeatherStage::Flurry;
        m_phase = Phase::Hold;
        m_phaseElapsed = 0.0f;
    }

    generateHolds();
    if (m_phase == Phase::Hold) {
        m_phaseDuration = m_holds[stageIndex(m_stage)];
        if (m_phaseElapsed > m_phaseDuration) {
            m_phaseElapsed = m_phaseDuration;
        }
    }
}

void WeatherCycle::reset()
{
    m_stage = WeatherStage::Calm;
    m_phase = Phase::Hold;
    m_phaseElapsed = 0.0f;
    m_phaseDuration = 0.0f;
    m_rngState = static_cast<std::uint64_t>(m_seed);
    generateHolds();
    m_phaseDuration = m_holds[stageIndex(m_stage)];
}

WeatherCycleMultipliers WeatherCycle::update(float dt)
{
    if (!m_config.enabled) {
        return WeatherCycleMultipliers{};
    }

    if (!std::isfinite(dt) || dt <= 0.0f) {
        return multipliers();
    }

    float remaining = std::min(dt, kMaxStepSeconds);
    while (remaining > 0.0f) {
        const float left = m_phaseDuration - m_phaseElapsed;
        if (remaining < left) {
            m_phaseElapsed += remaining;
            break;
        }

        remaining -= std::max(0.0f, left);
        if (m_phase == Phase::Hold) {
            m_phase = Phase::Ramp;
            m_phaseElapsed = 0.0f;
            m_phaseDuration = kRampSeconds;
        } else {
            const WeatherStage next = nextStage(m_stage);
            if (next == WeatherStage::Calm) {
                generateHolds();
            }
            m_stage = next;
            m_phase = Phase::Hold;
            m_phaseElapsed = 0.0f;
            m_phaseDuration = m_holds[stageIndex(m_stage)];
        }
    }

    return multipliers();
}

WeatherCycleMultipliers WeatherCycle::multipliers() const
{
    if (!m_config.enabled) {
        return WeatherCycleMultipliers{};
    }

    const StageLevels &from = kStageLevels[stageIndex(m_stage)];
    StageLevels base = from;
    if (m_phase == Phase::Ramp) {
        const StageLevels &to = kStageLevels[stageIndex(nextStage(m_stage))];
        const float t = (m_phaseDuration > 0.0f)
            ? std::clamp(m_phaseElapsed / m_phaseDuration, 0.0f, 1.0f)
            : 1.0f;
        const float eased = smoothstep(t);
        base.density = from.density + (to.density - from.density) * eased;
        base.fallSpeed = from.fallSpeed + (to.fallSpeed - from.fallSpeed) * eased;
        base.wind = from.wind + (to.wind - from.wind) * eased;
        base.gust = from.gust + (to.gust - from.gust) * eased;
    }

    const float intensity = m_config.intensityScale;
    const auto scale = [intensity](float level) {
        return std::max(kMinMultiplier, 1.0f + (level - 1.0f) * intensity);
    };

    WeatherCycleMultipliers out;
    out.densityScale = scale(base.density);
    out.fallSpeedScale = scale(base.fallSpeed);
    out.windScale = scale(base.wind);
    out.gustScale = scale(base.gust);
    return out;
}

bool WeatherCycle::isRamping() const
{
    return m_phase == Phase::Ramp;
}

void WeatherCycle::generateHolds()
{
    const int count = activeStageCount();
    const float periodSeconds = m_config.periodMinutes * 60.0f;
    const float holdBudget =
        std::max(0.0f, periodSeconds - static_cast<float>(count) * kRampSeconds);

    std::array<float, 4> weights{};
    float weightSum = 0.0f;
    for (int i = 0; i < count; ++i) {
        weights[i] = kHoldWeightMin + kHoldWeightSpan * nextUnitRandom();
        weightSum += weights[i];
    }
    if (weightSum <= 0.0f) {
        weightSum = 1.0f;
    }

    m_holds.fill(0.0f);
    for (int i = 0; i < count; ++i) {
        // The weights are normalized so the holds always sum to the budget and the whole
        // cycle (count holds + count ramps) takes exactly periodMinutes.
        m_holds[i] = std::max(0.01f, holdBudget * weights[i] / weightSum);
    }
}

float WeatherCycle::nextUnitRandom()
{
    // SplitMix64: compact, self-contained and portable across standard libraries.
    m_rngState += 0x9E3779B97F4A7C15ull;
    std::uint64_t z = m_rngState;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= (z >> 31);
    return static_cast<float>(z >> 40) * (1.0f / 16777216.0f);
}

WeatherStage WeatherCycle::nextStage(WeatherStage stage) const
{
    switch (stage) {
    case WeatherStage::Calm:
        return WeatherStage::Steady;
    case WeatherStage::Steady:
        return WeatherStage::Flurry;
    case WeatherStage::Flurry:
        return m_config.allowBlizzard ? WeatherStage::Blizzard : WeatherStage::Calm;
    case WeatherStage::Blizzard:
        return WeatherStage::Calm;
    }
    // Defensive fallback only: the switch above handles every WeatherStage enumerator.
    return WeatherStage::Calm;
}

int WeatherCycle::activeStageCount() const
{
    return m_config.allowBlizzard ? 4 : 3;
}
