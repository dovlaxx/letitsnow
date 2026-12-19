#pragma once

#include <array>
#include <cstdint>

// Standalone dynamic-weather cycle (plan phase 3.1).
// Pure logic: no Qt, no dependency on SnowSimulation/Config so it can be unit-tested in
// isolation and wired into OverlayWindow for per-frame weather cycling.
//
// The cycle progresses Calm -> Steady -> Flurry -> Blizzard -> Calm (or
// Calm -> Steady -> Flurry -> Calm when allowBlizzard is false). Each stage is held for a
// randomized duration and then ramps to the next stage over kRampSeconds using a smoothstep
// ease, so the emitted multipliers are continuous across stage boundaries. The hold durations
// are normalized per cycle so a full cycle always takes exactly config.periodMinutes.
// The hold split is deterministic for a given seed.

enum class WeatherStage : int {
    Calm = 0,
    Steady = 1,
    Flurry = 2,
    Blizzard = 3,
};

struct WeatherCycleConfig {
    bool enabled = false;
    float periodMinutes = 20.0f;  // weatherCyclePeriodMin  (clamped to 5 - 60)
    float intensityScale = 1.0f;  // weatherIntensityScale  (clamped to 0.5 - 2.0)
    bool allowBlizzard = true;    // weatherAllowBlizzard
};

struct WeatherCycleMultipliers {
    float densityScale = 1.0f;
    float fallSpeedScale = 1.0f;
    float windScale = 1.0f;
    float gustScale = 1.0f;
};

class WeatherCycle
{
public:
    static constexpr float kRampSeconds = 45.0f;

    explicit WeatherCycle(std::uint32_t seed = 1);

    // Stores the config, clamping periodMinutes to [5, 60] and intensityScale to [0.5, 2.0].
    // Non-finite values fall back to the defaults (20 min / 1.0).
    void setConfig(const WeatherCycleConfig &config);
    WeatherCycleConfig config() const { return m_config; }

    // Restores the initial Calm state and re-seeds the hold RNG from the constructor seed.
    void reset();

    // Advance the cycle by dt seconds and return the resulting multipliers.
    // When disabled, returns neutral multipliers (all 1.0) and does not advance any state.
    // Non-positive / non-finite dt does not advance; large dt is clamped to one hour.
    WeatherCycleMultipliers update(float dt);

    // Current multipliers without advancing the cycle. Neutral (all 1.0) when disabled.
    WeatherCycleMultipliers multipliers() const;

    WeatherStage stage() const { return m_stage; }
    bool isRamping() const;

private:
    enum class Phase { Hold, Ramp };

    void generateHolds();
    float nextUnitRandom();
    WeatherStage nextStage(WeatherStage stage) const;
    int activeStageCount() const;

    WeatherCycleConfig m_config;
    WeatherStage m_stage = WeatherStage::Calm;
    Phase m_phase = Phase::Hold;
    std::uint32_t m_seed = 1;
    std::uint64_t m_rngState = 0;
    std::array<float, 4> m_holds{};
    float m_phaseElapsed = 0.0f;
    float m_phaseDuration = 0.0f;
};
