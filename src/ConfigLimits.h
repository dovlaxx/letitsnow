#pragma once

// Shared numeric bounds for SnowConfig::clamp() and the standalone logic units
// (WeatherCycle, AdaptiveQuality, WeatherService, Snowball, WeatherModifiers).
// Pure C++: no Qt and no JSON headers, so the standalone units and their tests can
// include it without pulling in the application stack.
//
// Keeping each bound in one place prevents a range change from drifting between the
// config validation layer and the unit-level sanitizers.

namespace config_limits {

// Dynamic weather cycle (WeatherCycleConfig / weatherCyclePeriodMin / weatherIntensityScale).
inline constexpr int kWeatherCyclePeriodMinMinutes = 5;
inline constexpr int kWeatherCyclePeriodMaxMinutes = 60;
inline constexpr float kWeatherIntensityScaleMin = 0.5f;
inline constexpr float kWeatherIntensityScaleMax = 2.0f;

// Adaptive quality (AdaptiveQualityConfig / adaptiveQualityMinScale /
// adaptiveQualitySensitivity).
inline constexpr float kAdaptiveQualityMinScaleMin = 0.3f;
inline constexpr float kAdaptiveQualityMinScaleMax = 1.0f;
inline constexpr float kAdaptiveQualitySensitivityMin = 0.5f;
inline constexpr float kAdaptiveQualitySensitivityMax = 2.0f;

// Snowball gameplay (SnowballGestureConfig / snowball* config keys).
inline constexpr float kSnowballScaleMin = 0.5f;
inline constexpr float kSnowballScaleMax = 2.0f;
inline constexpr float kSnowballThrowSpeedMin = 0.5f;
inline constexpr float kSnowballThrowSpeedMax = 2.0f;
inline constexpr int kSnowballCooldownMsMin = 100;
inline constexpr int kSnowballCooldownMsMax = 2000;
inline constexpr int kSnowballArmTimeoutSecMin = 5;
inline constexpr int kSnowballArmTimeoutSecMax = 60;

// Real weather sync.
inline constexpr int kWeatherSyncIntervalMinMinutes = 15;
inline constexpr int kWeatherSyncIntervalMaxMinutes = 180;
// SnowConfig::weatherInfluence (settings/config) is clamped to [0.2, 2.0], while the
// pure mapWeatherToMultipliers() function clamps its influence argument to [0.0, 2.0].
// The distinction is deliberate: the mapping function accepts 0.0 (neutral scaling)
// from any caller, while the settings/config range never goes below 0.2.
inline constexpr float kWeatherInfluenceMin = 0.2f;
inline constexpr float kWeatherInfluenceMax = 2.0f;
inline constexpr float kWeatherInfluenceMappingMin = 0.0f;
inline constexpr float kWeatherInfluenceMappingMax = 2.0f;

// Window-top snow piling.
inline constexpr float kWindowSnowBoostMin = 0.5f;
inline constexpr float kWindowSnowBoostMax = 3.0f;
inline constexpr float kWindowMeltScaleMin = 0.3f;
inline constexpr float kWindowMeltScaleMax = 1.0f;
inline constexpr float kWindowGustRetentionMin = 0.0f;
inline constexpr float kWindowGustRetentionMax = 1.0f;
inline constexpr float kWindowSlideScaleMin = 0.5f;
inline constexpr float kWindowSlideScaleMax = 2.0f;

// Cursor shove force.
inline constexpr float kCursorShoveForceMin = 0.2f;
inline constexpr float kCursorShoveForceMax = 2.0f;

// Config v13: snow deposit gain multiplier, auto-gust tuning and window pile cap.
inline constexpr float kAccumulationGainMin = 0.35f;
inline constexpr float kAccumulationGainMax = 2.5f;
inline constexpr float kAutoGustStrengthMin = 0.25f;
inline constexpr float kAutoGustStrengthMax = 2.0f;
inline constexpr float kAutoGustCooldownSecMin = 8.0f;
inline constexpr float kAutoGustCooldownSecMax = 180.0f;
inline constexpr float kAutoGustDurationSecMin = 1.0f;
inline constexpr float kAutoGustDurationSecMax = 10.0f;
inline constexpr float kWindowPileHeightLimitMin = 0.0f;
inline constexpr float kWindowPileHeightLimitMax = 120.0f;

// Composed weather/quality modifier bounds (see WeatherModifiers.h).
inline constexpr float kModifierMinDensityScale = 0.2f;
inline constexpr float kModifierMaxDensityScale = 3.0f;
inline constexpr float kModifierMinFallSpeedScale = 0.25f;
inline constexpr float kModifierMaxFallSpeedScale = 3.0f;
inline constexpr float kModifierMinWindScale = 0.05f;
inline constexpr float kModifierMaxWindScale = 4.0f;
inline constexpr float kModifierMinGustScale = 0.05f;
inline constexpr float kModifierMaxGustScale = 4.0f;
inline constexpr float kModifierMinAccumScale = 0.2f;
inline constexpr float kModifierMaxAccumScale = 3.0f;
inline constexpr float kModifierMinDecorationDetailScale = 0.1f;
inline constexpr float kModifierMaxDecorationDetailScale = 1.0f;

} // namespace config_limits
