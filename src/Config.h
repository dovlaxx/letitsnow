#pragma once

#include <QDate>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>

struct MonitorOverride {
    bool enabled = true;
    int behindWindowsMode = 0; // 0 = Follow Global, 1 = Above Windows, 2 = Behind Windows
    int decorationsMode = 0;   // 0 = Follow Global, 1 = Always Show, 2 = Always Hide
    bool operator==(const MonitorOverride &other) const = default;
};

struct SnowConfig {
    // Snow physics & visuals
    int flakeDensity = 750;             // Flakes per monitor (100 - 4000)
    float flakeScale = 1.0f;            // Multiplier (0.4 - 2.5)
    int snowflakeStyle = 0;             // 0 = Auto (Mixed), 1 = Crystals Only, 2 = Soft Puffs Only
    float fallSpeed = 1.0f;             // Multiplier (0.2 - 3.0)
    float windStrength = 1.0f;          // Multiplier (0.0 - 3.0)
    int windMode = 0;                   // 0 = Auto, 1 = Left->Right, 2 = Right->Left, 3 = Calm
    bool autoGustsEnabled = true;       // Periodic automatic clearing gusts & melt boost
    float autoGustStrength = 1.0f;      // Auto-gust intensity multiplier (0.25 - 2.0)
    float autoGustCooldownSec = 45.0f;  // Base auto-gust cooldown in seconds (8 - 180)
    float autoGustDurationSec = 4.2f;   // Auto-gust duration in seconds (1.0 - 10.0)
    float parallaxDepth = 1.0f;         // Multiplier (0.0 - 2.0)

    // Dynamic weather cycle
    bool weatherCycleEnabled = false;      // Rotate calm/steady/flurry/blizzard states (off by default)
    int weatherCyclePeriodMin = 20;        // Minutes per full weather cycle (5 - 60)
    float weatherIntensityScale = 1.0f;    // Multiplier for dynamic weather strength (0.5 - 2.0)
    bool weatherAllowBlizzard = true;      // Allow cycle to escalate to Blizzard state

    // Mouse interactivity
    float mouseRepulsionRadius = 84.0f;      // px (20 - 300)
    float mouseRepulsionForce = 860.0f;      // px/s^2 impulse scale (0 - 1200)
    bool cursorAccumulationEnabled = true;   // Pile snow on cursor after 15s still
    bool cursorShoveEnabled = true;          // Shovel / push piles while moving cursor through snow
    float cursorShoveForce = 1.0f;           // Multiplier for cursor shove strength (0.2 - 2.0)
    bool cursorMeltEnabled = false;          // Warm-cursor melt (mutually exclusive with cursorShoveEnabled)

    // Accumulation & weather interactions
    float accumulationHeightLimit = 24.0f; // Max snow pile height in px (0 - 120)
    float accumulationGain = 1.0f;         // Snow deposit gain multiplier (0.35 - 2.50)
    float windowPileHeightLimit = 18.0f;   // Window pile cap in px (0 = inherit accumulationHeightLimit)
    bool persistAccumulation = true;       // Restore accumulated snow across restarts
    int taskbarOffset = 44;                // Bottom panel height offset in px (0 - 200)
    bool autoDetectTaskbar = true;         // Optional KWin MaximizeArea panel snap
    float meltRate = 0.012f;               // Equilibrium melt rate in px/s (0.0 - 10.0)
    bool linkMeltToFallRate = false;       // Scale melt speed with density & fall speed
    bool windowSnowEnabled = true;         // Accumulate snow on top of open windows
    bool windowShakeAvalanche = true;      // Shake windows to shed snow
    float windowSnowBoost = 1.0f;          // Multiplier for window-top snow accumulation (0.5 - 3.0)
    float windowMeltScale = 0.65f;         // Multiplier for window-top melt speed (0.3 - 1.0)
    float windowGustRetention = 0.75f;     // Fraction of window-top snow surviving wind gusts (0.0 - 1.0)
    bool windowSlideEnabled = true;        // Slide overfull window snow off as falling clumps
    float windowSlideScale = 1.0f;         // Multiplier for window slide-off clump size (0.5 - 2.0)
    bool iciclesEnabled = true;            // Translucent icicles on screen top / window bottoms
    bool topIciclesEnabled = true;         // Icicles along top screen edge
    bool windowIciclesEnabled = true;      // Icicles along bottom edges of open windows
    float icicleScale = 1.0f;              // Multiplier for icicle height (0.5 - 2.2)

    // Festive decorations
    bool lightsTop = true;
    bool lightsBottom = false;
    bool lightsLeft = false;
    bool lightsRight = false;
    bool activeWindowLightsEnabled = false; // Drape lights across the active window's top edge
    int lightsTheme = 0;                // 0 = Classic, 1 = Warm White, 2 = Ice Blue, 3 = Candy Cane, 4 = KDE Accent
    int lightsPattern = 0;              // 0 = Twinkle, 1 = Chase Wave, 2 = Steady Glow, 3 = Audio Pulse
    bool audioReactiveLightsEnabled = false; // React lights to desktop audio via PipeWire
    float audioReactiveSensitivity = 1.0f;   // 0.25 - 2.5 sensitivity multiplier
    float lightsScale = 1.0f;           // Multiplier for string lights thickness (0.5 - 2.0)
    float twinkleSpeed = 2.4f;          // rad/s (0.2 - 8.0)
    bool lightsWindEnabled = true;      // Sway string light strands & bulbs in wind
    float cornerFrostOpacity = 0.12f;   // 0.0 - 0.8 subtle corner frost (subtle vignette by default)
    bool reindeerEnabled = true;
    float reindeerIntervalSec = 105.0f; // seconds between flights (10 - 300)
    float sleighScale = 1.15f;          // Multiplier (0.5 - 4.0) for flying sleigh & reindeer
    bool sleighGiftDropEnabled = true;  // Sleigh drops tiny glowing gift box onto taskbar snow
    int giftMaxCount = 4;               // Max gifts dropped per Santa pass (1 - 8)
    float giftScale = 1.0f;             // Multiplier for gift & parachute size (0.5 - 2.5)
    float giftFallSpeed = 1.0f;         // Multiplier for gift descent speed (0.4 - 2.2)
    bool giftClickEnabled = true;       // Click falling or landed gifts to open them

    // Snowball throwing
    bool snowballEnabled = false;       // Arm slingshot snowball mode (off by default)
    float snowballScale = 1.0f;         // Multiplier for snowball radius (0.5 - 2.0)
    float snowballThrowSpeed = 1.0f;    // Multiplier for launch velocity (0.5 - 2.0)
    int snowballCooldownMs = 400;       // Minimum delay between throws in ms (100 - 2000)
    int snowballArmTimeoutSec = 10;     // Auto-disarm timeout in seconds (5 - 60)

    bool treeEnabled = true;
    bool treeWindEnabled = true;        // Flex corner tree gently in wind
    float treeScale = 1.15f;            // Multiplier (0.5 - 4.0) for corner tree & snowman
    bool treeOnLeft = false;
    bool snowmanEnabled = true;         // Tiny companion snowman beside corner tree
    bool snowmanWindEnabled = true;     // Sway snowman scarf & hat in wind
    int snowmanCorner = 0;              // 0 = Beside tree, 1 = Bottom Left, 2 = Bottom Right
    float overlayBrightness = 1.0f;     // Master overlay brightness (0.3 - 1.0)

    // Seasonal / scheduled activation
    bool seasonalScheduleEnabled = false; // Pause overlay outside the configured date window
    int scheduleStartMonth = 11;          // Start month (1 - 12)
    int scheduleStartDay = 1;             // Start day (clamped to month length; Feb allows 29)
    int scheduleEndMonth = 1;             // End month (1 - 12)
    int scheduleEndDay = 31;              // End day (clamped to month length; Feb allows 29)

    // Power, KDE Plasma sync & media awareness
    int maxFps = 0;                     // 0 = native VSync refresh rate, 30..240 FPS cap
    bool vsyncEnabled = true;           // Sync presentation to Wayland/display VSync (wl_surface.frame)
    bool computeShaderEnabled = false;  // Use OpenGL 4.3 GPU compute shader pipeline when available
    bool perfDebugEnabled = false;      // Log frame timing breakdown and GPU/CPU bottlenecks
    bool behindWindows = false;         // Render overlay behind desktop windows (LayerBottom vs LayerOverlay)
    bool decorPrimaryOnly = false;      // Draw lights, tree, snowman, and frost on primary display only
    bool powerAwareThrottling = true;
    bool pauseOnScreenLock = true;
    bool idleThrottleEnabled = true;
    int idleTimeoutSec = 120;           // 30..900 seconds before idle throttle kicks in
    int idleFpsCap = 30;                // 10..60 FPS cap while idle
    bool autoPauseOnMedia = true;
    bool nightLightSync = true;         // Soften snow & light brightness during KDE Night Light
    bool accentColorSync = true;        // Sync bulb/ornament palette with KDE Plasma accent color
    QString customAccentColor = QStringLiteral("#3daee9"); // Custom accent color when Plasma sync is off
    bool tintDecorWithAccent = false;   // Blend active accent into snowman scarf/mittens/hat and tree ornaments/gift
    bool activeWindowDimmingEnabled = true; // Fade brightness when focused on coding/terminal apps
    QStringList dimmedAppClasses = {
        QStringLiteral("konsole"),
        QStringLiteral("alacritty"),
        QStringLiteral("kitty"),
        QStringLiteral("code"),
        QStringLiteral("kdevelop"),
        QStringLiteral("jetbrains-*")};
    float dimmedOverlayBrightness = 0.55f; // Multiplier (0.15 - 1.0) while focused on dimmed apps
    QString batteryPreset;              // Optional preset name applied on battery (empty = default scale)
    QString excludedAppClasses = QStringLiteral("mpv, vlc, kodi, steam_app_*");

    // Adaptive quality
    bool adaptiveQualityEnabled = false;      // Automatically lower detail over frame budget (off by default)
    float adaptiveQualityMinScale = 0.45f;   // Lowest density scale adaptive quality may pick (0.3 - 1.0)
    float adaptiveQualitySensitivity = 1.0f;  // Reaction speed multiplier (0.5 - 2.0)

    // Real-weather sync (Open-Meteo)
    bool weatherSyncEnabled = false;          // Opt-in live weather sync (off by default)
    QString weatherLatitude;                  // Decimal degrees (-90..90), empty = unset
    QString weatherLongitude;                 // Decimal degrees (-180..180), empty = unset
    bool weatherAutoLocate = false;           // Opt-in IP geolocation when sync is enabled
    int weatherSyncIntervalMin = 30;          // Minutes between weather updates (15 - 180)
    float weatherInfluence = 1.0f;            // Strength of real weather effect (0.2 - 2.0)

    QStringList disabledMonitors;       // Legacy screen names where overlay rendering is disabled
    QMap<QString, MonitorOverride> monitorOverrides; // Per-monitor enabled/layer/decor overrides

    bool operator==(const SnowConfig &other) const = default;

    static QString configFilePath();
    static QString customPresetsDir();
    static SnowConfig load(bool *ok = nullptr);
    static SnowConfig fromJsonObject(const QJsonObject &obj);
    // Parses a JSON object with the CURRENT schema when configVersion is absent
    // (Settings Import semantics, matching the custom-preset overlay path) instead
    // of the legacy v1 fallback, which silently dropped every v2+ key.
    static SnowConfig fromJsonObjectCurrentSchema(const QJsonObject &obj);
    QJsonObject toJsonObject() const;

    // Current config schema version; bumped when keys are added.
    static constexpr int kConfigVersion = 14;
    bool save() const;
    static QStringList builtInPresetNames();

    // True when name (case-insensitive) matches a built-in preset name or alias;
    // canonicalOut (optional) receives the canonical built-in name. Used to reject
    // custom presets that would shadow a built-in (resolvePreset matches built-ins
    // first, so such a custom preset could never be selected).
    static bool isBuiltInPresetName(const QString &name, QString *canonicalOut = nullptr);
    static bool resolvePreset(const QString &name, SnowConfig &outCfg, bool *outIsBuiltIn = nullptr);
    static QStringList listCustomPresets();
    static bool saveCustomPreset(const QString &name, const SnowConfig &cfg);
    static bool loadCustomPreset(const QString &name, SnowConfig &outCfg);
    static bool loadCustomPresetJson(const QString &name, QJsonObject *out);
    static SnowConfig overlayCustomPresetJson(const SnowConfig &current, const QJsonObject &json);
    static bool deleteCustomPreset(const QString &name);
    static SnowConfig mergeWeatherPreset(const SnowConfig &preset, const SnowConfig &current);
    void clamp();
};

// Returns true when the seasonal schedule is disabled or the given date falls
// inside the configured inclusive start/end window (supports year wrap).
bool isWithinSeasonWindow(const SnowConfig &cfg, const QDate &today);

struct KWinButtonLayout {
    QString left;
    QString right = QStringLiteral("IAX");
};

KWinButtonLayout loadKWinButtonLayout(const QString &kwinrcPath = QString());
void computeTitlebarButtonReserves(const KWinButtonLayout &layout,
                                   int titlebarMask,
                                   float &outLeftReservePx,
                                   float &outRightReservePx);
