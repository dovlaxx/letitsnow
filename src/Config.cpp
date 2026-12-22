#include "Config.h"

#include "ConfigLimits.h"

#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>
#include <cmath>

QString SnowConfig::configFilePath()
{
    const QString xdgConfig = qEnvironmentVariable("XDG_CONFIG_HOME",
                                                   QDir::homePath() + QStringLiteral("/.config"));
    return xdgConfig + QStringLiteral("/linux-snow/config.json");
}

QString SnowConfig::customPresetsDir()
{
    return QFileInfo(configFilePath()).absolutePath() + QStringLiteral("/presets");
}

void SnowConfig::clamp()
{
    flakeDensity = std::clamp(flakeDensity, 100, 4000);
    flakeScale = std::clamp(flakeScale, 0.4f, 2.5f);
    snowflakeStyle = std::clamp(snowflakeStyle, 0, 2);
    fallSpeed = std::clamp(fallSpeed, 0.2f, 3.0f);
    windStrength = std::clamp(windStrength, 0.0f, 3.0f);
    windMode = std::clamp(windMode, 0, 3);
    parallaxDepth = std::clamp(parallaxDepth, 0.0f, 2.0f);

    weatherCyclePeriodMin = std::clamp(weatherCyclePeriodMin,
                                       config_limits::kWeatherCyclePeriodMinMinutes,
                                       config_limits::kWeatherCyclePeriodMaxMinutes);
    weatherIntensityScale = std::clamp(weatherIntensityScale,
                                       config_limits::kWeatherIntensityScaleMin,
                                       config_limits::kWeatherIntensityScaleMax);

    mouseRepulsionRadius = std::clamp(mouseRepulsionRadius, 20.0f, 300.0f);
    mouseRepulsionForce = std::clamp(mouseRepulsionForce, 0.0f, 1200.0f);
    cursorShoveForce =
        std::clamp(cursorShoveForce, config_limits::kCursorShoveForceMin,
                   config_limits::kCursorShoveForceMax);
    if (cursorShoveEnabled) {
        cursorMeltEnabled = false;
    }

    accumulationHeightLimit = std::clamp(accumulationHeightLimit, 0.0f, 120.0f);
    accumulationGain = std::clamp(accumulationGain, config_limits::kAccumulationGainMin,
                                  config_limits::kAccumulationGainMax);
    windowPileHeightLimit = std::clamp(windowPileHeightLimit,
                                       config_limits::kWindowPileHeightLimitMin,
                                       config_limits::kWindowPileHeightLimitMax);
    autoGustStrength = std::clamp(autoGustStrength, config_limits::kAutoGustStrengthMin,
                                  config_limits::kAutoGustStrengthMax);
    autoGustCooldownSec = std::clamp(autoGustCooldownSec, config_limits::kAutoGustCooldownSecMin,
                                     config_limits::kAutoGustCooldownSecMax);
    autoGustDurationSec = std::clamp(autoGustDurationSec, config_limits::kAutoGustDurationSecMin,
                                     config_limits::kAutoGustDurationSecMax);
    taskbarOffset = std::clamp(taskbarOffset, 0, 200);
    meltRate = std::clamp(meltRate, 0.0f, 10.0f);
    windowSnowBoost = std::clamp(windowSnowBoost, config_limits::kWindowSnowBoostMin,
                                 config_limits::kWindowSnowBoostMax);
    windowMeltScale = std::clamp(windowMeltScale, config_limits::kWindowMeltScaleMin,
                                 config_limits::kWindowMeltScaleMax);
    windowGustRetention = std::clamp(windowGustRetention, config_limits::kWindowGustRetentionMin,
                                     config_limits::kWindowGustRetentionMax);
    windowSlideScale = std::clamp(windowSlideScale, config_limits::kWindowSlideScaleMin,
                                  config_limits::kWindowSlideScaleMax);
    icicleScale = std::clamp(icicleScale, 0.5f, 2.2f);

    lightsTheme = std::clamp(lightsTheme, 0, 4);
    lightsPattern = std::clamp(lightsPattern, 0, 3);
    audioReactiveSensitivity = std::clamp(audioReactiveSensitivity, 0.25f, 2.5f);
    lightsScale = std::clamp(lightsScale, 0.5f, 2.0f);
    twinkleSpeed = std::clamp(twinkleSpeed, 0.2f, 8.0f);
    cornerFrostOpacity = std::clamp(cornerFrostOpacity, 0.0f, 0.8f);
    reindeerIntervalSec = std::clamp(reindeerIntervalSec, 10.0f, 300.0f);
    sleighScale = std::clamp(sleighScale, 0.5f, 4.0f);
    giftMaxCount = std::clamp(giftMaxCount, 1, 8);
    giftScale = std::clamp(giftScale, 0.5f, 2.5f);
    giftFallSpeed = std::clamp(giftFallSpeed, 0.4f, 2.2f);
    snowballScale = std::clamp(snowballScale, config_limits::kSnowballScaleMin,
                               config_limits::kSnowballScaleMax);
    snowballThrowSpeed = std::clamp(snowballThrowSpeed, config_limits::kSnowballThrowSpeedMin,
                                    config_limits::kSnowballThrowSpeedMax);
    snowballCooldownMs = std::clamp(snowballCooldownMs, config_limits::kSnowballCooldownMsMin,
                                    config_limits::kSnowballCooldownMsMax);
    snowballArmTimeoutSec = std::clamp(snowballArmTimeoutSec,
                                       config_limits::kSnowballArmTimeoutSecMin,
                                       config_limits::kSnowballArmTimeoutSecMax);
    treeScale = std::clamp(treeScale, 0.5f, 4.0f);
    snowmanCorner = std::clamp(snowmanCorner, 0, 2);
    overlayBrightness = std::clamp(overlayBrightness, 0.3f, 1.0f);
    maxFps = (maxFps <= 0) ? 0 : std::clamp(maxFps, 30, 240);
    idleTimeoutSec = std::clamp(idleTimeoutSec, 30, 900);
    idleFpsCap = std::clamp(idleFpsCap, 10, 60);
    scheduleStartMonth = std::clamp(scheduleStartMonth, 1, 12);
    scheduleEndMonth = std::clamp(scheduleEndMonth, 1, 12);
    auto maxDayForMonth = [](int month) -> int {
        switch (month) {
        case 2:
            return 29;
        case 4:
        case 6:
        case 9:
        case 11:
            return 30;
        default:
            return 31;
        }
    };
    scheduleStartDay = std::clamp(scheduleStartDay, 1, maxDayForMonth(scheduleStartMonth));
    scheduleEndDay = std::clamp(scheduleEndDay, 1, maxDayForMonth(scheduleEndMonth));
    const QColor accentCol(customAccentColor.trimmed());
    customAccentColor = accentCol.isValid()
                            ? accentCol.name(QColor::HexRgb)
                            : QStringLiteral("#3daee9");
    batteryPreset = batteryPreset.trimmed();
    excludedAppClasses = excludedAppClasses.trimmed();
    adaptiveQualityMinScale =
        std::clamp(adaptiveQualityMinScale, config_limits::kAdaptiveQualityMinScaleMin,
                   config_limits::kAdaptiveQualityMinScaleMax);
    adaptiveQualitySensitivity =
        std::clamp(adaptiveQualitySensitivity, config_limits::kAdaptiveQualitySensitivityMin,
                   config_limits::kAdaptiveQualitySensitivityMax);
    weatherLatitude = weatherLatitude.trimmed();
    weatherLongitude = weatherLongitude.trimmed();
    weatherSyncIntervalMin =
        std::clamp(weatherSyncIntervalMin, config_limits::kWeatherSyncIntervalMinMinutes,
                   config_limits::kWeatherSyncIntervalMaxMinutes);
    weatherInfluence = std::clamp(weatherInfluence, config_limits::kWeatherInfluenceMin,
                                  config_limits::kWeatherInfluenceMax);
    dimmedOverlayBrightness = std::clamp(dimmedOverlayBrightness, 0.15f, 1.0f);
    QStringList cleanedDimmed;
    for (const QString &cls : dimmedAppClasses) {
        const QString trimmed = cls.trimmed().toLower();
        if (!trimmed.isEmpty() && !cleanedDimmed.contains(trimmed)) {
            cleanedDimmed.push_back(trimmed);
        }
    }
    dimmedAppClasses = std::move(cleanedDimmed);
    QMap<QString, MonitorOverride> cleanedOverrides;
    for (auto it = monitorOverrides.cbegin(); it != monitorOverrides.cend(); ++it) {
        const QString key = it.key().trimmed();
        if (key.isEmpty()) {
            continue;
        }
        MonitorOverride ov = it.value();
        ov.behindWindowsMode = std::clamp(ov.behindWindowsMode, 0, 2);
        ov.decorationsMode = std::clamp(ov.decorationsMode, 0, 2);
        cleanedOverrides.insert(key, ov);
    }

    QStringList cleanedMonitors;
    for (const QString &m : disabledMonitors) {
        const QString trimmed = m.trimmed();
        if (!trimmed.isEmpty() && !cleanedMonitors.contains(trimmed)) {
            cleanedMonitors.push_back(trimmed);
            if (!cleanedOverrides.contains(trimmed)) {
                MonitorOverride legacyOv;
                legacyOv.enabled = false;
                cleanedOverrides.insert(trimmed, legacyOv);
            }
        }
    }

    QStringList syncedDisabled;
    QMap<QString, MonitorOverride> prunedOverrides;
    for (auto it = cleanedOverrides.cbegin(); it != cleanedOverrides.cend(); ++it) {
        const MonitorOverride &ov = it.value();
        if (!ov.enabled) {
            syncedDisabled.push_back(it.key());
        }
        if (ov != MonitorOverride{}) {
            prunedOverrides.insert(it.key(), ov);
        }
    }
    monitorOverrides = std::move(prunedOverrides);
    disabledMonitors = std::move(syncedDisabled);
}

bool isWithinSeasonWindow(const SnowConfig &cfg, const QDate &today)
{
    if (!cfg.seasonalScheduleEnabled) {
        return true;
    }
    const int startKey = cfg.scheduleStartMonth * 100 + cfg.scheduleStartDay;
    const int endKey = cfg.scheduleEndMonth * 100 + cfg.scheduleEndDay;
    const int todayKey = today.month() * 100 + today.day();
    if (startKey <= endKey) {
        return todayKey >= startKey && todayKey <= endKey;
    }
    return todayKey >= startKey || todayKey <= endKey;
}

namespace {

void applyJsonObjectToConfig(const QJsonObject &obj, SnowConfig &cfg, int defaultVersion)
{
    const int version = obj.value("configVersion").toInt(defaultVersion);

    if (obj.contains("flakeDensity")) {
        int fd = obj["flakeDensity"].toInt(cfg.flakeDensity);
        if (version < 6 && fd == 1200) {
            fd = cfg.flakeDensity;
        }
        cfg.flakeDensity = fd;
    }
    if (obj.contains("flakeScale")) cfg.flakeScale = static_cast<float>(obj["flakeScale"].toDouble(cfg.flakeScale));
    if (obj.contains("snowflakeStyle")) cfg.snowflakeStyle = obj["snowflakeStyle"].toInt(cfg.snowflakeStyle);
    if (obj.contains("fallSpeed")) cfg.fallSpeed = static_cast<float>(obj["fallSpeed"].toDouble(cfg.fallSpeed));
    if (obj.contains("windStrength")) cfg.windStrength = static_cast<float>(obj["windStrength"].toDouble(cfg.windStrength));
    if (obj.contains("windMode")) cfg.windMode = obj["windMode"].toInt(cfg.windMode);
    if (obj.contains("autoGustsEnabled")) cfg.autoGustsEnabled = obj["autoGustsEnabled"].toBool(cfg.autoGustsEnabled);
    if (obj.contains("parallaxDepth")) cfg.parallaxDepth = static_cast<float>(obj["parallaxDepth"].toDouble(cfg.parallaxDepth));

    if (version >= 2) {
        if (obj.contains("mouseRepulsionRadius")) {
            float mrr = static_cast<float>(obj["mouseRepulsionRadius"].toDouble(cfg.mouseRepulsionRadius));
            if (version < 10 && std::abs(mrr - 52.0f) < 0.5f) {
                mrr = cfg.mouseRepulsionRadius;
            }
            cfg.mouseRepulsionRadius = mrr;
        }
        if (obj.contains("mouseRepulsionForce")) {
            float mrf = static_cast<float>(obj["mouseRepulsionForce"].toDouble(cfg.mouseRepulsionForce));
            if (version < 10 && std::abs(mrf - 580.0f) < 1.0f) {
                mrf = cfg.mouseRepulsionForce;
            }
            cfg.mouseRepulsionForce = mrf;
        }
        if (obj.contains("cursorAccumulationEnabled")) cfg.cursorAccumulationEnabled = obj["cursorAccumulationEnabled"].toBool(cfg.cursorAccumulationEnabled);

        if (obj.contains("accumulationHeightLimit")) {
            float ahl = static_cast<float>(obj["accumulationHeightLimit"].toDouble(cfg.accumulationHeightLimit));
            if (version < 8 && (std::abs(ahl - 18.0f) < 0.5f || std::abs(ahl - 36.0f) < 0.5f)) {
                ahl = cfg.accumulationHeightLimit;
            }
            cfg.accumulationHeightLimit = ahl;
        }
        if (obj.contains("autoDetectTaskbar")) cfg.autoDetectTaskbar = obj["autoDetectTaskbar"].toBool(cfg.autoDetectTaskbar);
        if (obj.contains("meltRate")) {
            float mr = static_cast<float>(obj["meltRate"].toDouble(cfg.meltRate));
            if (version < 3 && std::abs(mr - 0.09f) < 0.005f) {
                mr = cfg.meltRate;
            } else if (version < 8 && (std::abs(mr - 0.045f) < 0.002f || std::abs(mr - 0.022f) < 0.001f)) {
                mr = cfg.meltRate;
            }
            cfg.meltRate = mr;
        }
        if (obj.contains("linkMeltToFallRate")) cfg.linkMeltToFallRate = obj["linkMeltToFallRate"].toBool(cfg.linkMeltToFallRate);
        if (obj.contains("maxFps")) cfg.maxFps = obj["maxFps"].toInt(cfg.maxFps);
    }
    if (obj.contains("seasonalScheduleEnabled")) {
        cfg.seasonalScheduleEnabled = obj["seasonalScheduleEnabled"].toBool(cfg.seasonalScheduleEnabled);
    }
    if (obj.contains("scheduleStartMonth")) {
        cfg.scheduleStartMonth = obj["scheduleStartMonth"].toInt(cfg.scheduleStartMonth);
    }
    if (obj.contains("scheduleStartDay")) {
        cfg.scheduleStartDay = obj["scheduleStartDay"].toInt(cfg.scheduleStartDay);
    }
    if (obj.contains("scheduleEndMonth")) {
        cfg.scheduleEndMonth = obj["scheduleEndMonth"].toInt(cfg.scheduleEndMonth);
    }
    if (obj.contains("scheduleEndDay")) {
        cfg.scheduleEndDay = obj["scheduleEndDay"].toInt(cfg.scheduleEndDay);
    }

    if (obj.contains("vsyncEnabled")) cfg.vsyncEnabled = obj["vsyncEnabled"].toBool(cfg.vsyncEnabled);
    if (obj.contains("computeShaderEnabled")) cfg.computeShaderEnabled = obj["computeShaderEnabled"].toBool(cfg.computeShaderEnabled);
    if (obj.contains("perfDebugEnabled")) cfg.perfDebugEnabled = obj["perfDebugEnabled"].toBool(cfg.perfDebugEnabled);
    if (obj.contains("behindWindows")) cfg.behindWindows = obj["behindWindows"].toBool(cfg.behindWindows);
    if (obj.contains("decorPrimaryOnly")) cfg.decorPrimaryOnly = obj["decorPrimaryOnly"].toBool(cfg.decorPrimaryOnly);
    if (obj.contains("taskbarOffset")) cfg.taskbarOffset = obj["taskbarOffset"].toInt(cfg.taskbarOffset);
    if (obj.contains("windowSnowEnabled")) cfg.windowSnowEnabled = obj["windowSnowEnabled"].toBool(cfg.windowSnowEnabled);
    if (obj.contains("windowShakeAvalanche")) cfg.windowShakeAvalanche = obj["windowShakeAvalanche"].toBool(cfg.windowShakeAvalanche);
    if (obj.contains("iciclesEnabled")) cfg.iciclesEnabled = obj["iciclesEnabled"].toBool(cfg.iciclesEnabled);
    if (obj.contains("topIciclesEnabled")) cfg.topIciclesEnabled = obj["topIciclesEnabled"].toBool(cfg.topIciclesEnabled);
    if (obj.contains("windowIciclesEnabled")) cfg.windowIciclesEnabled = obj["windowIciclesEnabled"].toBool(cfg.windowIciclesEnabled);
    if (obj.contains("icicleScale")) cfg.icicleScale = static_cast<float>(obj["icicleScale"].toDouble(cfg.icicleScale));

    if (obj.contains("lightsTop")) {
        cfg.lightsTop = obj["lightsTop"].toBool(cfg.lightsTop);
    } else if (obj.contains("lightsEnabled")) {
        cfg.lightsTop = obj["lightsEnabled"].toBool(cfg.lightsTop);
    }
    if (obj.contains("lightsBottom")) cfg.lightsBottom = obj["lightsBottom"].toBool(cfg.lightsBottom);
    if (obj.contains("lightsLeft")) cfg.lightsLeft = obj["lightsLeft"].toBool(cfg.lightsLeft);
    if (obj.contains("lightsRight")) cfg.lightsRight = obj["lightsRight"].toBool(cfg.lightsRight);
    if (obj.contains("activeWindowLightsEnabled")) cfg.activeWindowLightsEnabled = obj["activeWindowLightsEnabled"].toBool(cfg.activeWindowLightsEnabled);
    if (obj.contains("lightsTheme")) cfg.lightsTheme = obj["lightsTheme"].toInt(cfg.lightsTheme);
    if (obj.contains("lightsPattern")) cfg.lightsPattern = obj["lightsPattern"].toInt(cfg.lightsPattern);
    if (obj.contains("audioReactiveLightsEnabled")) {
        cfg.audioReactiveLightsEnabled = obj["audioReactiveLightsEnabled"].toBool(cfg.audioReactiveLightsEnabled);
    }
    if (obj.contains("audioReactiveSensitivity")) {
        cfg.audioReactiveSensitivity =
            static_cast<float>(obj["audioReactiveSensitivity"].toDouble(cfg.audioReactiveSensitivity));
    }
    if (obj.contains("lightsScale")) cfg.lightsScale = static_cast<float>(obj["lightsScale"].toDouble(cfg.lightsScale));
    if (obj.contains("twinkleSpeed")) cfg.twinkleSpeed = static_cast<float>(obj["twinkleSpeed"].toDouble(cfg.twinkleSpeed));
    if (obj.contains("lightsWindEnabled")) cfg.lightsWindEnabled = obj["lightsWindEnabled"].toBool(cfg.lightsWindEnabled);
    if (obj.contains("cornerFrostOpacity")) {
        float cf = static_cast<float>(obj["cornerFrostOpacity"].toDouble(cfg.cornerFrostOpacity));
        if (version < 4 && std::abs(cf - 0.22f) < 0.005f) {
            // The pre-v4 default (0.22) must not carry forward as an explicit value;
            // fall back to the CURRENT default instead of a hardcoded one.
            cf = SnowConfig{}.cornerFrostOpacity;
        }
        cfg.cornerFrostOpacity = cf;
    }
    if (obj.contains("reindeerEnabled")) cfg.reindeerEnabled = obj["reindeerEnabled"].toBool(cfg.reindeerEnabled);
    if (obj.contains("reindeerIntervalSec")) cfg.reindeerIntervalSec = static_cast<float>(obj["reindeerIntervalSec"].toDouble(cfg.reindeerIntervalSec));
    if (obj.contains("sleighGiftDropEnabled")) cfg.sleighGiftDropEnabled = obj["sleighGiftDropEnabled"].toBool(cfg.sleighGiftDropEnabled);
    if (obj.contains("giftMaxCount")) cfg.giftMaxCount = obj["giftMaxCount"].toInt(cfg.giftMaxCount);
    if (obj.contains("giftScale")) cfg.giftScale = static_cast<float>(obj["giftScale"].toDouble(cfg.giftScale));
    if (obj.contains("giftFallSpeed")) cfg.giftFallSpeed = static_cast<float>(obj["giftFallSpeed"].toDouble(cfg.giftFallSpeed));
    if (obj.contains("giftClickEnabled")) cfg.giftClickEnabled = obj["giftClickEnabled"].toBool(cfg.giftClickEnabled);
    if (obj.contains("treeEnabled")) cfg.treeEnabled = obj["treeEnabled"].toBool(cfg.treeEnabled);
    if (obj.contains("treeWindEnabled")) cfg.treeWindEnabled = obj["treeWindEnabled"].toBool(cfg.treeWindEnabled);
    if (obj.contains("treeScale")) {
        float ts = static_cast<float>(obj["treeScale"].toDouble(cfg.treeScale));
        if (version < 5 && std::abs(ts - 1.0f) < 0.005f) {
            ts = cfg.treeScale;
        }
        cfg.treeScale = ts;
    }
    if (obj.contains("sleighScale")) {
        cfg.sleighScale = static_cast<float>(obj["sleighScale"].toDouble(cfg.sleighScale));
    }
    if (obj.contains("treeOnLeft")) cfg.treeOnLeft = obj["treeOnLeft"].toBool(cfg.treeOnLeft);
    if (obj.contains("snowmanEnabled")) cfg.snowmanEnabled = obj["snowmanEnabled"].toBool(cfg.snowmanEnabled);
    if (obj.contains("snowmanWindEnabled")) cfg.snowmanWindEnabled = obj["snowmanWindEnabled"].toBool(cfg.snowmanWindEnabled);
    if (obj.contains("snowmanCorner")) cfg.snowmanCorner = obj["snowmanCorner"].toInt(cfg.snowmanCorner);
    if (obj.contains("overlayBrightness")) cfg.overlayBrightness = static_cast<float>(obj["overlayBrightness"].toDouble(cfg.overlayBrightness));

    if (obj.contains("powerAwareThrottling")) cfg.powerAwareThrottling = obj["powerAwareThrottling"].toBool(cfg.powerAwareThrottling);
    if (obj.contains("pauseOnScreenLock")) cfg.pauseOnScreenLock = obj["pauseOnScreenLock"].toBool(cfg.pauseOnScreenLock);
    if (obj.contains("idleThrottleEnabled")) cfg.idleThrottleEnabled = obj["idleThrottleEnabled"].toBool(cfg.idleThrottleEnabled);
    if (obj.contains("idleTimeoutSec")) cfg.idleTimeoutSec = obj["idleTimeoutSec"].toInt(cfg.idleTimeoutSec);
    if (obj.contains("idleFpsCap")) {
        int cap = obj["idleFpsCap"].toInt(cfg.idleFpsCap);
        if (version < 12 && cap == 20) {
            cap = cfg.idleFpsCap; // v11 default 20 -> v12 default 30
        }
        cfg.idleFpsCap = cap;
    }
    if (obj.contains("autoPauseOnMedia")) cfg.autoPauseOnMedia = obj["autoPauseOnMedia"].toBool(cfg.autoPauseOnMedia);
    if (obj.contains("nightLightSync")) cfg.nightLightSync = obj["nightLightSync"].toBool(cfg.nightLightSync);
    if (obj.contains("customAccentColor")) cfg.customAccentColor = obj["customAccentColor"].toString(cfg.customAccentColor);
    if (obj.contains("accentColorSync")) {
        bool ac = obj["accentColorSync"].toBool(cfg.accentColorSync);
        if (version < 9 && !ac &&
            cfg.customAccentColor.trimmed().compare(QStringLiteral("#3daee9"), Qt::CaseInsensitive) == 0) {
            ac = cfg.accentColorSync;
        }
        cfg.accentColorSync = ac;
    }
    if (obj.contains("tintDecorWithAccent")) {
        cfg.tintDecorWithAccent = obj["tintDecorWithAccent"].toBool(cfg.tintDecorWithAccent);
    }
    if (obj.contains("batteryPreset")) cfg.batteryPreset = obj["batteryPreset"].toString(cfg.batteryPreset);
    if (obj.contains("excludedAppClasses")) cfg.excludedAppClasses = obj["excludedAppClasses"].toString(cfg.excludedAppClasses);
    if (obj.contains("activeWindowDimmingEnabled")) {
        cfg.activeWindowDimmingEnabled = obj["activeWindowDimmingEnabled"].toBool(cfg.activeWindowDimmingEnabled);
    }
    if (obj.contains("dimmedOverlayBrightness")) {
        cfg.dimmedOverlayBrightness = static_cast<float>(obj["dimmedOverlayBrightness"].toDouble(cfg.dimmedOverlayBrightness));
    }
    if (obj.contains("dimmedAppClasses")) {
        if (obj["dimmedAppClasses"].isArray()) {
            cfg.dimmedAppClasses.clear();
            for (const QJsonValue &val : obj["dimmedAppClasses"].toArray()) {
                if (val.isString()) {
                    cfg.dimmedAppClasses.push_back(val.toString());
                }
            }
        } else if (obj["dimmedAppClasses"].isString()) {
            cfg.dimmedAppClasses = obj["dimmedAppClasses"].toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
        }
    }
    if (obj.contains("disabledMonitors") && obj["disabledMonitors"].isArray()) {
        cfg.disabledMonitors.clear();
        for (const QJsonValue &val : obj["disabledMonitors"].toArray()) {
            if (val.isString()) {
                cfg.disabledMonitors.push_back(val.toString());
            }
        }
    }
    if (obj.contains("monitorOverrides") && obj["monitorOverrides"].isObject()) {
        cfg.monitorOverrides.clear();
        const QJsonObject monObj = obj["monitorOverrides"].toObject();
        for (auto it = monObj.cbegin(); it != monObj.cend(); ++it) {
            if (!it.value().isObject()) {
                continue;
            }
            const QJsonObject entry = it.value().toObject();
            MonitorOverride ov;
            if (entry.contains("enabled")) ov.enabled = entry["enabled"].toBool(ov.enabled);
            if (entry.contains("behindWindowsMode")) ov.behindWindowsMode = entry["behindWindowsMode"].toInt(ov.behindWindowsMode);
            if (entry.contains("decorationsMode")) ov.decorationsMode = entry["decorationsMode"].toInt(ov.decorationsMode);
            cfg.monitorOverrides.insert(it.key(), ov);
        }
    }
    for (const QString &disabledName : cfg.disabledMonitors) {
        const QString trimmed = disabledName.trimmed();
        if (!trimmed.isEmpty() && !cfg.monitorOverrides.contains(trimmed)) {
            MonitorOverride ov;
            ov.enabled = false;
            cfg.monitorOverrides.insert(trimmed, ov);
        }
    }

    // Config v12 feature keys (missing keys on older files fall back to defaults).
    if (obj.contains("weatherCycleEnabled")) cfg.weatherCycleEnabled = obj["weatherCycleEnabled"].toBool(cfg.weatherCycleEnabled);
    if (obj.contains("weatherCyclePeriodMin")) cfg.weatherCyclePeriodMin = obj["weatherCyclePeriodMin"].toInt(cfg.weatherCyclePeriodMin);
    if (obj.contains("weatherIntensityScale")) cfg.weatherIntensityScale = static_cast<float>(obj["weatherIntensityScale"].toDouble(cfg.weatherIntensityScale));
    if (obj.contains("weatherAllowBlizzard")) cfg.weatherAllowBlizzard = obj["weatherAllowBlizzard"].toBool(cfg.weatherAllowBlizzard);

    if (obj.contains("cursorShoveEnabled")) cfg.cursorShoveEnabled = obj["cursorShoveEnabled"].toBool(cfg.cursorShoveEnabled);
    if (obj.contains("cursorShoveForce")) cfg.cursorShoveForce = static_cast<float>(obj["cursorShoveForce"].toDouble(cfg.cursorShoveForce));
    if (obj.contains("cursorMeltEnabled")) cfg.cursorMeltEnabled = obj["cursorMeltEnabled"].toBool(cfg.cursorMeltEnabled);

    if (obj.contains("windowSnowBoost")) cfg.windowSnowBoost = static_cast<float>(obj["windowSnowBoost"].toDouble(cfg.windowSnowBoost));
    if (obj.contains("windowMeltScale")) cfg.windowMeltScale = static_cast<float>(obj["windowMeltScale"].toDouble(cfg.windowMeltScale));
    if (obj.contains("windowGustRetention")) cfg.windowGustRetention = static_cast<float>(obj["windowGustRetention"].toDouble(cfg.windowGustRetention));
    if (obj.contains("windowSlideEnabled")) cfg.windowSlideEnabled = obj["windowSlideEnabled"].toBool(cfg.windowSlideEnabled);
    if (obj.contains("windowSlideScale")) cfg.windowSlideScale = static_cast<float>(obj["windowSlideScale"].toDouble(cfg.windowSlideScale));

    if (obj.contains("snowballEnabled")) cfg.snowballEnabled = obj["snowballEnabled"].toBool(cfg.snowballEnabled);
    if (obj.contains("snowballScale")) cfg.snowballScale = static_cast<float>(obj["snowballScale"].toDouble(cfg.snowballScale));
    if (obj.contains("snowballThrowSpeed")) cfg.snowballThrowSpeed = static_cast<float>(obj["snowballThrowSpeed"].toDouble(cfg.snowballThrowSpeed));
    if (obj.contains("snowballCooldownMs")) cfg.snowballCooldownMs = obj["snowballCooldownMs"].toInt(cfg.snowballCooldownMs);
    if (obj.contains("snowballArmTimeoutSec")) cfg.snowballArmTimeoutSec = obj["snowballArmTimeoutSec"].toInt(cfg.snowballArmTimeoutSec);

    if (obj.contains("adaptiveQualityEnabled")) cfg.adaptiveQualityEnabled = obj["adaptiveQualityEnabled"].toBool(cfg.adaptiveQualityEnabled);
    if (obj.contains("adaptiveQualityMinScale")) cfg.adaptiveQualityMinScale = static_cast<float>(obj["adaptiveQualityMinScale"].toDouble(cfg.adaptiveQualityMinScale));
    if (obj.contains("adaptiveQualitySensitivity")) cfg.adaptiveQualitySensitivity = static_cast<float>(obj["adaptiveQualitySensitivity"].toDouble(cfg.adaptiveQualitySensitivity));

    if (obj.contains("weatherSyncEnabled")) cfg.weatherSyncEnabled = obj["weatherSyncEnabled"].toBool(cfg.weatherSyncEnabled);
    if (obj.contains("weatherLatitude")) cfg.weatherLatitude = obj["weatherLatitude"].toString(cfg.weatherLatitude);
    if (obj.contains("weatherLongitude")) cfg.weatherLongitude = obj["weatherLongitude"].toString(cfg.weatherLongitude);
    if (obj.contains("weatherAutoLocate")) cfg.weatherAutoLocate = obj["weatherAutoLocate"].toBool(cfg.weatherAutoLocate);
    if (obj.contains("weatherSyncIntervalMin")) cfg.weatherSyncIntervalMin = obj["weatherSyncIntervalMin"].toInt(cfg.weatherSyncIntervalMin);
    if (obj.contains("weatherInfluence")) cfg.weatherInfluence = static_cast<float>(obj["weatherInfluence"].toDouble(cfg.weatherInfluence));

    // Config v13 feature keys (missing keys on older files fall back to defaults; neutral defaults
    // reproduce prior behavior except persistAccumulation which enables snow persistence).
    if (obj.contains("accumulationGain")) cfg.accumulationGain = static_cast<float>(obj["accumulationGain"].toDouble(cfg.accumulationGain));
    if (obj.contains("persistAccumulation")) cfg.persistAccumulation = obj["persistAccumulation"].toBool(cfg.persistAccumulation);
    if (obj.contains("autoGustStrength")) cfg.autoGustStrength = static_cast<float>(obj["autoGustStrength"].toDouble(cfg.autoGustStrength));
    if (obj.contains("autoGustCooldownSec")) cfg.autoGustCooldownSec = static_cast<float>(obj["autoGustCooldownSec"].toDouble(cfg.autoGustCooldownSec));
    if (obj.contains("autoGustDurationSec")) cfg.autoGustDurationSec = static_cast<float>(obj["autoGustDurationSec"].toDouble(cfg.autoGustDurationSec));
    if (obj.contains("windowPileHeightLimit")) cfg.windowPileHeightLimit = static_cast<float>(obj["windowPileHeightLimit"].toDouble(cfg.windowPileHeightLimit));
}

} // namespace

SnowConfig SnowConfig::fromJsonObject(const QJsonObject &obj)
{
    SnowConfig cfg;
    applyJsonObjectToConfig(obj, cfg, 1);
    // Legacy configs before sleighScale existed used treeScale for the sleigh too.
    if (!obj.contains("sleighScale") && obj.contains("treeScale")) {
        cfg.sleighScale = cfg.treeScale;
    }
    cfg.clamp();
    return cfg;
}

SnowConfig SnowConfig::fromJsonObjectCurrentSchema(const QJsonObject &obj)
{
    SnowConfig cfg;
    // A missing configVersion means "current schema" for imports (matching the
    // custom-preset overlay semantics); fromJsonObject's v1 fallback silently
    // ignored every v2+ key in such files.
    applyJsonObjectToConfig(obj, cfg, kConfigVersion);
    if (!obj.contains("sleighScale") && obj.contains("treeScale")) {
        cfg.sleighScale = cfg.treeScale;
    }
    cfg.clamp();
    return cfg;
}

QJsonObject SnowConfig::toJsonObject() const
{
    QJsonObject obj;
    obj["configVersion"] = kConfigVersion;
    obj["flakeDensity"] = flakeDensity;
    obj["flakeScale"] = static_cast<double>(flakeScale);
    obj["snowflakeStyle"] = snowflakeStyle;
    obj["fallSpeed"] = static_cast<double>(fallSpeed);
    obj["windStrength"] = static_cast<double>(windStrength);
    obj["windMode"] = windMode;
    obj["autoGustsEnabled"] = autoGustsEnabled;
    obj["autoGustStrength"] = static_cast<double>(autoGustStrength);
    obj["autoGustCooldownSec"] = static_cast<double>(autoGustCooldownSec);
    obj["autoGustDurationSec"] = static_cast<double>(autoGustDurationSec);
    obj["parallaxDepth"] = static_cast<double>(parallaxDepth);

    obj["weatherCycleEnabled"] = weatherCycleEnabled;
    obj["weatherCyclePeriodMin"] = weatherCyclePeriodMin;
    obj["weatherIntensityScale"] = static_cast<double>(weatherIntensityScale);
    obj["weatherAllowBlizzard"] = weatherAllowBlizzard;

    obj["mouseRepulsionRadius"] = static_cast<double>(mouseRepulsionRadius);
    obj["mouseRepulsionForce"] = static_cast<double>(mouseRepulsionForce);
    obj["cursorAccumulationEnabled"] = cursorAccumulationEnabled;
    obj["cursorShoveEnabled"] = cursorShoveEnabled;
    obj["cursorShoveForce"] = static_cast<double>(cursorShoveForce);
    obj["cursorMeltEnabled"] = cursorMeltEnabled;

    obj["accumulationHeightLimit"] = static_cast<double>(accumulationHeightLimit);
    obj["accumulationGain"] = static_cast<double>(accumulationGain);
    obj["windowPileHeightLimit"] = static_cast<double>(windowPileHeightLimit);
    obj["persistAccumulation"] = persistAccumulation;
    obj["taskbarOffset"] = taskbarOffset;
    obj["autoDetectTaskbar"] = autoDetectTaskbar;
    obj["meltRate"] = static_cast<double>(meltRate);
    obj["linkMeltToFallRate"] = linkMeltToFallRate;
    obj["windowSnowEnabled"] = windowSnowEnabled;
    obj["windowShakeAvalanche"] = windowShakeAvalanche;
    obj["windowSnowBoost"] = static_cast<double>(windowSnowBoost);
    obj["windowMeltScale"] = static_cast<double>(windowMeltScale);
    obj["windowGustRetention"] = static_cast<double>(windowGustRetention);
    obj["windowSlideEnabled"] = windowSlideEnabled;
    obj["windowSlideScale"] = static_cast<double>(windowSlideScale);
    obj["iciclesEnabled"] = iciclesEnabled;
    obj["topIciclesEnabled"] = topIciclesEnabled;
    obj["windowIciclesEnabled"] = windowIciclesEnabled;
    obj["icicleScale"] = static_cast<double>(icicleScale);

    obj["lightsTop"] = lightsTop;
    obj["lightsBottom"] = lightsBottom;
    obj["lightsLeft"] = lightsLeft;
    obj["lightsRight"] = lightsRight;
    obj["activeWindowLightsEnabled"] = activeWindowLightsEnabled;
    obj["lightsTheme"] = lightsTheme;
    obj["lightsPattern"] = lightsPattern;
    obj["audioReactiveLightsEnabled"] = audioReactiveLightsEnabled;
    obj["audioReactiveSensitivity"] = static_cast<double>(audioReactiveSensitivity);
    obj["lightsScale"] = static_cast<double>(lightsScale);
    obj["twinkleSpeed"] = static_cast<double>(twinkleSpeed);
    obj["lightsWindEnabled"] = lightsWindEnabled;
    obj["cornerFrostOpacity"] = static_cast<double>(cornerFrostOpacity);
    obj["reindeerEnabled"] = reindeerEnabled;
    obj["reindeerIntervalSec"] = static_cast<double>(reindeerIntervalSec);
    obj["sleighScale"] = static_cast<double>(sleighScale);
    obj["sleighGiftDropEnabled"] = sleighGiftDropEnabled;
    obj["giftMaxCount"] = giftMaxCount;
    obj["giftScale"] = static_cast<double>(giftScale);
    obj["giftFallSpeed"] = static_cast<double>(giftFallSpeed);
    obj["giftClickEnabled"] = giftClickEnabled;
    obj["snowballEnabled"] = snowballEnabled;
    obj["snowballScale"] = static_cast<double>(snowballScale);
    obj["snowballThrowSpeed"] = static_cast<double>(snowballThrowSpeed);
    obj["snowballCooldownMs"] = snowballCooldownMs;
    obj["snowballArmTimeoutSec"] = snowballArmTimeoutSec;
    obj["treeEnabled"] = treeEnabled;
    obj["treeWindEnabled"] = treeWindEnabled;
    obj["treeScale"] = static_cast<double>(treeScale);
    obj["treeOnLeft"] = treeOnLeft;
    obj["snowmanEnabled"] = snowmanEnabled;
    obj["snowmanWindEnabled"] = snowmanWindEnabled;
    obj["snowmanCorner"] = snowmanCorner;
    obj["overlayBrightness"] = static_cast<double>(overlayBrightness);

    obj["seasonalScheduleEnabled"] = seasonalScheduleEnabled;
    obj["scheduleStartMonth"] = scheduleStartMonth;
    obj["scheduleStartDay"] = scheduleStartDay;
    obj["scheduleEndMonth"] = scheduleEndMonth;
    obj["scheduleEndDay"] = scheduleEndDay;

    obj["maxFps"] = maxFps;
    obj["vsyncEnabled"] = vsyncEnabled;
    obj["computeShaderEnabled"] = computeShaderEnabled;
    obj["perfDebugEnabled"] = perfDebugEnabled;
    obj["behindWindows"] = behindWindows;
    obj["decorPrimaryOnly"] = decorPrimaryOnly;
    obj["powerAwareThrottling"] = powerAwareThrottling;
    obj["pauseOnScreenLock"] = pauseOnScreenLock;
    obj["idleThrottleEnabled"] = idleThrottleEnabled;
    obj["idleTimeoutSec"] = idleTimeoutSec;
    obj["idleFpsCap"] = idleFpsCap;
    obj["autoPauseOnMedia"] = autoPauseOnMedia;
    obj["nightLightSync"] = nightLightSync;
    obj["accentColorSync"] = accentColorSync;
    obj["customAccentColor"] = customAccentColor;
    obj["tintDecorWithAccent"] = tintDecorWithAccent;
    obj["batteryPreset"] = batteryPreset;
    obj["excludedAppClasses"] = excludedAppClasses;
    obj["adaptiveQualityEnabled"] = adaptiveQualityEnabled;
    obj["adaptiveQualityMinScale"] = static_cast<double>(adaptiveQualityMinScale);
    obj["adaptiveQualitySensitivity"] = static_cast<double>(adaptiveQualitySensitivity);
    obj["weatherSyncEnabled"] = weatherSyncEnabled;
    obj["weatherLatitude"] = weatherLatitude;
    obj["weatherLongitude"] = weatherLongitude;
    obj["weatherAutoLocate"] = weatherAutoLocate;
    obj["weatherSyncIntervalMin"] = weatherSyncIntervalMin;
    obj["weatherInfluence"] = static_cast<double>(weatherInfluence);
    obj["activeWindowDimmingEnabled"] = activeWindowDimmingEnabled;
    obj["dimmedAppClasses"] = QJsonArray::fromStringList(dimmedAppClasses);
    obj["dimmedOverlayBrightness"] = static_cast<double>(dimmedOverlayBrightness);
    obj["disabledMonitors"] = QJsonArray::fromStringList(disabledMonitors);
    QJsonObject monOverridesObj;
    for (auto it = monitorOverrides.cbegin(); it != monitorOverrides.cend(); ++it) {
        QJsonObject entry;
        entry["enabled"] = it.value().enabled;
        entry["behindWindowsMode"] = it.value().behindWindowsMode;
        entry["decorationsMode"] = it.value().decorationsMode;
        monOverridesObj.insert(it.key(), entry);
    }
    obj["monitorOverrides"] = monOverridesObj;
    return obj;
}

SnowConfig SnowConfig::load(bool *ok)
{
    if (ok) {
        *ok = true;
    }
    SnowConfig cfg;
    QFile file(configFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        // No config file yet (fresh install) is not an error.
        cfg.clamp();
        return cfg;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        // Corrupt config: keep a timestamped backup before falling back to defaults so
        // the user can recover their settings, and prune old backups (keep the newest).
        const QString corruptPath = configFilePath();
        const QString backupPath =
            corruptPath + QStringLiteral(".bak-") +
            QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmss"));
        if (QFile::copy(corruptPath, backupPath)) {
            qWarning() << "[linux-snow] config file is corrupt; backed up to" << backupPath;
            const QFileInfo corruptInfo(corruptPath);
            QStringList backups =
                QDir(corruptInfo.absolutePath())
                    .entryList({QStringLiteral("config.json.bak-*")}, QDir::Files, QDir::Name);
            while (backups.size() > 2) {
                QDir(corruptInfo.absolutePath()).remove(backups.front());
                backups.pop_front();
            }
        } else {
            qWarning() << "[linux-snow] config file is corrupt; backup attempt failed at"
                       << backupPath;
        }
        if (ok) {
            *ok = false;
        }
        cfg.clamp();
        return cfg;
    }

    const QJsonObject obj = doc.object();
    const int version = obj.value("configVersion").toInt(1);
    cfg = fromJsonObject(obj);
    if (version < 2 && file.exists()) {
        cfg.save();
    }
    return cfg;
}

bool SnowConfig::save() const
{
    const QString path = configFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write(QJsonDocument(toJsonObject()).toJson(QJsonDocument::Indented));
    return file.commit();
}

namespace {
QString sanitizePresetName(const QString &name)
{
    QString clean = name.trimmed();
    clean.replace(QLatin1Char('/'), QLatin1Char('_'));
    clean.replace(QLatin1Char('\\'), QLatin1Char('_'));
    clean.replace(QStringLiteral(".."), QStringLiteral("_"));
    return clean;
}
} // namespace

QStringList SnowConfig::builtInPresetNames()
{
    return {
        QStringLiteral("Light Flurry"),
        QStringLiteral("Classic Snowfall"),
        QStringLiteral("Blizzard"),
        QStringLiteral("Cozy Cabin"),
    };
}

bool SnowConfig::resolvePreset(const QString &name, SnowConfig &outCfg, bool *outIsBuiltIn)
{
    const QString key = name.trimmed();
    if (key.isEmpty()) {
        return false;
    }
    SnowConfig cfg;
    bool builtIn = true;
    // Every built-in preset explicitly sets the complete preset-owned whitelist
    // used by mergeWeatherPreset() (see the comment there).
    if (key.compare(QStringLiteral("Light Flurry"), Qt::CaseInsensitive) == 0) {
        cfg.flakeDensity = 300;
        cfg.fallSpeed = 0.75f;
        cfg.windStrength = 0.45f;
        cfg.parallaxDepth = 0.90f;
        cfg.accumulationHeightLimit = 18.0f;
        cfg.meltRate = 0.08f;
        cfg.lightsTop = true;
        cfg.lightsTheme = 0;
        cfg.twinkleSpeed = 2.4f;
    } else if (key.compare(QStringLiteral("Classic Snowfall"), Qt::CaseInsensitive) == 0 ||
               key.compare(QStringLiteral("Classic"), Qt::CaseInsensitive) == 0 ||
               key.compare(QStringLiteral("Default"), Qt::CaseInsensitive) == 0) {
        // Classic Snowfall / Classic / Default: classic baseline values.
        cfg.flakeDensity = 750;
        cfg.fallSpeed = 1.0f;
        cfg.windStrength = 1.0f;
        cfg.parallaxDepth = 1.0f;
        cfg.accumulationHeightLimit = 24.0f;
        cfg.meltRate = 0.012f;
        cfg.lightsTop = true;
        cfg.lightsTheme = 0;
        cfg.twinkleSpeed = 2.4f;
    } else if (key.compare(QStringLiteral("Blizzard"), Qt::CaseInsensitive) == 0) {
        cfg.flakeDensity = 2400;
        cfg.fallSpeed = 1.95f;
        cfg.windStrength = 2.40f;
        cfg.parallaxDepth = 1.35f;
        cfg.accumulationHeightLimit = 64.0f;
        cfg.meltRate = 0.04f;
        cfg.lightsTop = true;
        cfg.lightsTheme = 0;
        cfg.twinkleSpeed = 4.2f;
    } else if (key.compare(QStringLiteral("Cozy Cabin"), Qt::CaseInsensitive) == 0) {
        cfg.flakeDensity = 420;
        cfg.fallSpeed = 0.60f;
        cfg.windStrength = 0.25f;
        cfg.parallaxDepth = 1.25f;
        cfg.accumulationHeightLimit = 0.0f;
        cfg.meltRate = 0.012f;
        cfg.lightsTop = true;
        cfg.lightsTheme = 1; // Warm White
        cfg.twinkleSpeed = 1.4f;
    } else {
        builtIn = false;
        if (!loadCustomPreset(key, cfg)) {
            return false;
        }
    }
    cfg.clamp();
    outCfg = cfg;
    if (outIsBuiltIn) {
        *outIsBuiltIn = builtIn;
    }
    return true;
}

QStringList SnowConfig::listCustomPresets()
{
    QDir dir(customPresetsDir());
    if (!dir.exists()) {
        return {};
    }
    QStringList names;
    const QFileInfoList files = dir.entryInfoList(QStringList{QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QFileInfo &fi : files) {
        names << fi.completeBaseName();
    }
    return names;
}

bool SnowConfig::isBuiltInPresetName(const QString &name, QString *canonicalOut)
{
    const QString key = name.trimmed();
    if (key.isEmpty()) {
        return false;
    }
    QString canonical;
    if (key.compare(QStringLiteral("Light Flurry"), Qt::CaseInsensitive) == 0) {
        canonical = QStringLiteral("Light Flurry");
    } else if (key.compare(QStringLiteral("Classic Snowfall"), Qt::CaseInsensitive) == 0 ||
               key.compare(QStringLiteral("Classic"), Qt::CaseInsensitive) == 0 ||
               key.compare(QStringLiteral("Default"), Qt::CaseInsensitive) == 0) {
        canonical = QStringLiteral("Classic Snowfall");
    } else if (key.compare(QStringLiteral("Blizzard"), Qt::CaseInsensitive) == 0) {
        canonical = QStringLiteral("Blizzard");
    } else if (key.compare(QStringLiteral("Cozy Cabin"), Qt::CaseInsensitive) == 0) {
        canonical = QStringLiteral("Cozy Cabin");
    } else {
        return false;
    }
    if (canonicalOut) {
        *canonicalOut = canonical;
    }
    return true;
}

bool SnowConfig::saveCustomPreset(const QString &name, const SnowConfig &cfg)
{
    const QString clean = sanitizePresetName(name);
    if (clean.isEmpty()) {
        return false;
    }
    // Custom presets must never shadow built-in names/aliases: resolvePreset()
    // matches built-ins first, so a colliding custom preset would be unreachable
    // from Settings/tray selection and --preset.
    if (isBuiltInPresetName(clean)) {
        return false;
    }
    QDir().mkpath(customPresetsDir());
    const QString path = customPresetsDir() + QLatin1Char('/') + clean + QStringLiteral(".json");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write(QJsonDocument(cfg.toJsonObject()).toJson(QJsonDocument::Indented));
    return file.commit();
}

bool SnowConfig::loadCustomPresetJson(const QString &name, QJsonObject *out)
{
    if (!out) {
        return false;
    }
    const QString clean = sanitizePresetName(name);
    if (clean.isEmpty()) {
        return false;
    }
    QFile file(customPresetsDir() + QLatin1Char('/') + clean + QStringLiteral(".json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        return false;
    }
    *out = doc.object();
    return true;
}

bool SnowConfig::loadCustomPreset(const QString &name, SnowConfig &outCfg)
{
    QJsonObject obj;
    if (!loadCustomPresetJson(name, &obj)) {
        return false;
    }
    outCfg = fromJsonObject(obj);
    return true;
}

SnowConfig SnowConfig::overlayCustomPresetJson(const SnowConfig &current, const QJsonObject &json)
{
    // Start from the user's current config and apply only keys present in the
    // preset file, so older/partial custom presets never reset absent values
    // (including schedule and Config v12 keys) to defaults.
    SnowConfig merged = current;
    // A preset without a configVersion is parsed with the current schema so
    // every explicitly present key is applied without legacy migrations.
    applyJsonObjectToConfig(json, merged, kConfigVersion);
    merged.clamp();
    return merged;
}

bool SnowConfig::deleteCustomPreset(const QString &name)
{
    const QString clean = sanitizePresetName(name);
    if (clean.isEmpty()) {
        return false;
    }
    return QFile::remove(customPresetsDir() + QLatin1Char('/') + clean + QStringLiteral(".json"));
}

SnowConfig SnowConfig::mergeWeatherPreset(const SnowConfig &preset, const SnowConfig &current)
{
    // Preset-owned whitelist: the ONLY fields a built-in weather preset owns.
    // Every built-in preset in resolvePreset() (including the Classic/Default
    // aliases) explicitly writes every field below.
    //   Physics:    flakeDensity, fallSpeed, windStrength, parallaxDepth,
    //               accumulationHeightLimit, meltRate
    //   Decoration: lightsTop, lightsTheme, twinkleSpeed
    // Start from the user's current config so every field outside this
    // whitelist is preserved verbatim; there is no hand-maintained copy-back
    // list to keep in sync.
    SnowConfig merged = current;
    merged.flakeDensity = preset.flakeDensity;
    merged.fallSpeed = preset.fallSpeed;
    merged.windStrength = preset.windStrength;
    merged.parallaxDepth = preset.parallaxDepth;
    merged.accumulationHeightLimit = preset.accumulationHeightLimit;
    merged.meltRate = preset.meltRate;
    merged.lightsTop = preset.lightsTop;
    merged.lightsTheme = preset.lightsTheme;
    merged.twinkleSpeed = preset.twinkleSpeed;
    return merged;
}

KWinButtonLayout loadKWinButtonLayout(const QString &kwinrcPath)
{
    KWinButtonLayout layout;
    const QString path = kwinrcPath.isEmpty()
                             ? (qEnvironmentVariable("XDG_CONFIG_HOME",
                                                     QDir::homePath() + QStringLiteral("/.config")) +
                                QStringLiteral("/kwinrc"))
                             : kwinrcPath;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return layout;
    }

    bool inDecorSection = false;
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1Char(';'))) {
            continue;
        }
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            inDecorSection = (line == QLatin1String("[org.kde.kdecoration2]"));
            continue;
        }
        if (!inDecorSection) {
            continue;
        }
        if (line.startsWith(QLatin1String("ButtonsOnLeft="))) {
            layout.left = line.mid(14).trimmed();
        } else if (line.startsWith(QLatin1String("ButtonsOnRight="))) {
            layout.right = line.mid(15).trimmed();
        }
    }
    return layout;
}

void computeTitlebarButtonReserves(const KWinButtonLayout &layout,
                                   int titlebarMask,
                                   float &outLeftReservePx,
                                   float &outRightReservePx)
{
    outLeftReservePx = 2.0f;
    outRightReservePx = 2.0f;
    if (titlebarMask == 0 ||
        (titlebarMask > 0 && (titlebarMask & 1) == 0 && (titlebarMask & 16) == 0)) {
        return;
    }

    auto measureSide = [titlebarMask](const QString &buttons) -> float {
        float w = 0.0f;
        int spacers = 0;
        const bool hasSsd = (titlebarMask < 0 || (titlebarMask & 1) != 0);
        for (const QChar ch : buttons) {
            switch (ch.toLatin1()) {
            case 'X':
                if (titlebarMask < 0 || (titlebarMask & 2) != 0) w += 24.0f;
                break;
            case 'I':
                if (titlebarMask < 0 || (titlebarMask & 4) != 0) w += 24.0f;
                break;
            case 'A':
                if (titlebarMask < 0 || (titlebarMask & 8) != 0) w += 24.0f;
                break;
            case 'H':
                if (titlebarMask < 0 || (titlebarMask & 32) != 0) w += 22.0f;
                break;
            case 'F':
            case 'B':
            case 'S':
            case 'L':
            case 'N':
                if (hasSsd) w += 22.0f;
                break;
            case '_':
                ++spacers;
                break;
            default:
                break;
            }
        }
        if (w <= 0.0f) {
            return 2.0f;
        }
        return w + static_cast<float>(spacers) * 8.0f + 4.0f;
    };

    outLeftReservePx = measureSide(layout.left);
    outRightReservePx = measureSide(layout.right);
}
