#pragma once

#include "ConfigLimits.h"

#include <algorithm>
#include <cmath>

// Composed weather/quality modifiers applied to the snow simulation and rendering.
// Wave 5 integration contract:
//  - `dynamicMod` comes from WeatherCycle (density, fall speed, wind, gust frequency).
//  - `realMod` comes from WeatherService::mapWeatherToMultipliers() (density, wind, accumulation).
//  - `adaptiveMod` comes from AdaptiveQualityController (density scale, decoration detail scale)
//    and is applied last as a hard upper cap.
// All fields default to 1.0 (neutral). composeModifiers() is a pure, allocation-free function
// so it can be unit-tested directly without Qt or a renderer.
struct WeatherModifiers {
    float densityScale = 1.0f;
    float fallSpeedScale = 1.0f;
    float windScale = 1.0f;
    float gustScale = 1.0f;
    float accumScale = 1.0f;
    float decorationDetailScale = 1.0f;
};

namespace weather_modifier_bounds {
// Safe clamp bounds for composed modifiers. They comfortably contain WeatherCycle's nominal
// Blizzard output (density 1.8 / gust 2.8, up to ~2.6 / ~4.6 at intensityScale 2.0) and
// WeatherService's mapped output (up to 2.5), while preventing extreme products from two
// strong sources stacking unboundedly (e.g. 2.6 * 2.5 for density).
// Values live in ConfigLimits.h so the bounds cannot drift from the config ranges.
inline constexpr float kMinDensityScale = config_limits::kModifierMinDensityScale;
inline constexpr float kMaxDensityScale = config_limits::kModifierMaxDensityScale;
inline constexpr float kMinFallSpeedScale = config_limits::kModifierMinFallSpeedScale;
inline constexpr float kMaxFallSpeedScale = config_limits::kModifierMaxFallSpeedScale;
inline constexpr float kMinWindScale = config_limits::kModifierMinWindScale;
inline constexpr float kMaxWindScale = config_limits::kModifierMaxWindScale;
inline constexpr float kMinGustScale = config_limits::kModifierMinGustScale;
inline constexpr float kMaxGustScale = config_limits::kModifierMaxGustScale;
inline constexpr float kMinAccumScale = config_limits::kModifierMinAccumScale;
inline constexpr float kMaxAccumScale = config_limits::kModifierMaxAccumScale;
inline constexpr float kMinDecorationDetailScale =
    config_limits::kModifierMinDecorationDetailScale;
inline constexpr float kMaxDecorationDetailScale =
    config_limits::kModifierMaxDecorationDetailScale;
} // namespace weather_modifier_bounds

// Clamps/sanitizes a modifier struct into the safe simulation bounds. Non-finite values fall
// back to the neutral multiplier (1.0) before clamping.
inline WeatherModifiers clampWeatherModifiers(const WeatherModifiers &in)
{
    const auto clean = [](float value, float fallback, float lo, float hi) {
        if (!std::isfinite(value)) {
            value = fallback;
        }
        return std::clamp(value, lo, hi);
    };
    WeatherModifiers out;
    out.densityScale = clean(in.densityScale, 1.0f,
                             weather_modifier_bounds::kMinDensityScale,
                             weather_modifier_bounds::kMaxDensityScale);
    out.fallSpeedScale = clean(in.fallSpeedScale, 1.0f,
                               weather_modifier_bounds::kMinFallSpeedScale,
                               weather_modifier_bounds::kMaxFallSpeedScale);
    out.windScale = clean(in.windScale, 1.0f,
                          weather_modifier_bounds::kMinWindScale,
                          weather_modifier_bounds::kMaxWindScale);
    out.gustScale = clean(in.gustScale, 1.0f,
                          weather_modifier_bounds::kMinGustScale,
                          weather_modifier_bounds::kMaxGustScale);
    out.accumScale = clean(in.accumScale, 1.0f,
                           weather_modifier_bounds::kMinAccumScale,
                           weather_modifier_bounds::kMaxAccumScale);
    out.decorationDetailScale = clean(in.decorationDetailScale, 1.0f,
                                      weather_modifier_bounds::kMinDecorationDetailScale,
                                      weather_modifier_bounds::kMaxDecorationDetailScale);
    return out;
}

// PURE composition:
//  1. Combine Dynamic Weather + Real Weather by multiplying each channel and clamping the
//     product to the safe bounds above. Neutral inputs multiply to exactly 1.0.
//  2. Apply Adaptive Quality LAST as a hard upper cap per channel: a cap below 1.0 clamps the
//     combined value down to the cap (e.g. combined density 2.7 with adaptive density 0.6 ->
//     0.6). Adaptive 1.0 means "full quality / no reduction", so it leaves weather boosts > 1.0
//     intact rather than clamping all weather density to the configured baseline.
// Non-finite inputs are sanitized to neutral (1.0) before composition.
inline WeatherModifiers composeModifiers(const WeatherModifiers &dynamicMod,
                                         const WeatherModifiers &realMod,
                                         const WeatherModifiers &adaptiveMod)
{
    const auto combine = [](float a, float b, float lo, float hi) {
        const float left = std::isfinite(a) ? a : 1.0f;
        const float right = std::isfinite(b) ? b : 1.0f;
        double product = static_cast<double>(left) * static_cast<double>(right);
        if (!std::isfinite(product)) {
            product = 1.0;
        }
        return static_cast<float>(std::clamp(product, static_cast<double>(lo),
                                             static_cast<double>(hi)));
    };

    WeatherModifiers out;
    out.densityScale = combine(dynamicMod.densityScale, realMod.densityScale,
                               weather_modifier_bounds::kMinDensityScale,
                               weather_modifier_bounds::kMaxDensityScale);
    out.fallSpeedScale = combine(dynamicMod.fallSpeedScale, realMod.fallSpeedScale,
                                 weather_modifier_bounds::kMinFallSpeedScale,
                                 weather_modifier_bounds::kMaxFallSpeedScale);
    out.windScale = combine(dynamicMod.windScale, realMod.windScale,
                            weather_modifier_bounds::kMinWindScale,
                            weather_modifier_bounds::kMaxWindScale);
    out.gustScale = combine(dynamicMod.gustScale, realMod.gustScale,
                            weather_modifier_bounds::kMinGustScale,
                            weather_modifier_bounds::kMaxGustScale);
    out.accumScale = combine(dynamicMod.accumScale, realMod.accumScale,
                             weather_modifier_bounds::kMinAccumScale,
                             weather_modifier_bounds::kMaxAccumScale);
    out.decorationDetailScale = combine(dynamicMod.decorationDetailScale,
                                        realMod.decorationDetailScale,
                                        weather_modifier_bounds::kMinDecorationDetailScale,
                                        weather_modifier_bounds::kMaxDecorationDetailScale);

    // Adaptive Quality hard caps, applied last. A neutral/non-finite/full-quality (>= 1.0)
    // adaptive value means "no cap"; an active reduction (< 1.0) is an absolute ceiling.
    const auto applyAdaptiveCap = [](float value, float cap, float lo) {
        if (!std::isfinite(cap) || cap >= 1.0f) {
            return value;
        }
        return std::min(value, std::max(lo, cap));
    };
    out.densityScale = applyAdaptiveCap(out.densityScale, adaptiveMod.densityScale,
                                        weather_modifier_bounds::kMinDensityScale);
    out.fallSpeedScale = applyAdaptiveCap(out.fallSpeedScale, adaptiveMod.fallSpeedScale,
                                          weather_modifier_bounds::kMinFallSpeedScale);
    out.windScale = applyAdaptiveCap(out.windScale, adaptiveMod.windScale,
                                     weather_modifier_bounds::kMinWindScale);
    out.gustScale = applyAdaptiveCap(out.gustScale, adaptiveMod.gustScale,
                                     weather_modifier_bounds::kMinGustScale);
    out.accumScale = applyAdaptiveCap(out.accumScale, adaptiveMod.accumScale,
                                      weather_modifier_bounds::kMinAccumScale);
    out.decorationDetailScale =
        applyAdaptiveCap(out.decorationDetailScale, adaptiveMod.decorationDetailScale,
                         weather_modifier_bounds::kMinDecorationDetailScale);
    return out;
}
