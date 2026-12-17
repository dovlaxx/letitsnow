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
    int flakeDensity = 600;             // Flakes per monitor (100 - 4000)
    float flakeScale = 1.0f;            // Multiplier (0.4 - 2.5)
    int snowflakeStyle = 0;             // 0 = Auto (Mixed), 1 = Crystals Only, 2 = Soft Puffs Only
    float fallSpeed = 1.0f;             // Multiplier (0.2 - 3.0)
    float windStrength = 1.0f;          // Multiplier (0.0 - 3.0)
    int windMode = 0;                   // 0 = Auto, 1 = Left->Right, 2 = Right->Left, 3 = Calm
    bool autoGustsEnabled = true;       // Periodic automatic clearing gusts & melt boost
    float parallaxDepth = 1.0f;         // Multiplier (0.0 - 2.0)

    // Mouse interactivity
    float mouseRepulsionRadius = 84.0f;      // px (20 - 300)
    float mouseRepulsionForce = 860.0f;      // px/s^2 impulse scale (0 - 1200)
    bool cursorAccumulationEnabled = true;   // Pile snow on cursor after 15s still

    // Accumulation & weather interactions
    float accumulationHeightLimit = 24.0f; // Max snow pile height in px (0 - 120)
    int taskbarOffset = 44;                // Bottom panel height offset in px (0 - 200)
    bool autoDetectTaskbar = false;        // Optional KWin MaximizeArea panel snap
    float meltRate = 0.012f;               // Equilibrium melt rate in px/s (0.0 - 10.0)
    bool linkMeltToFallRate = false;       // Scale melt speed with density & fall speed
    bool windowSnowEnabled = true;         // Accumulate snow on top of open windows
    bool windowShakeAvalanche = true;      // Shake windows to shed snow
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
    float cornerFrostOpacity = 0.0f;    // 0.0 - 0.8 subtle corner frost (disabled by default)
    bool reindeerEnabled = true;
    float reindeerIntervalSec = 45.0f;  // seconds between flights (10 - 300)
    float sleighScale = 1.15f;          // Multiplier (0.5 - 4.0) for flying sleigh & reindeer
    bool sleighGiftDropEnabled = true;  // Sleigh drops tiny glowing gift box onto taskbar snow
    int giftMaxCount = 4;               // Max gifts dropped per Santa pass (1 - 8)
    float giftScale = 1.0f;             // Multiplier for gift & parachute size (0.5 - 2.5)
    float giftFallSpeed = 1.0f;         // Multiplier for gift descent speed (0.4 - 2.2)
    bool giftClickEnabled = true;       // Click falling or landed gifts to open them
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
    int idleFpsCap = 20;                // 10..60 FPS cap while idle
    bool autoPauseOnMedia = true;
    bool nightLightSync = true;         // Soften snow & light brightness during KDE Night Light
    bool accentColorSync = true;        // Sync bulb/ornament palette with KDE Plasma accent color
    QString customAccentColor = QStringLiteral("#3daee9"); // Custom accent color when Plasma sync is off
    bool activeWindowDimmingEnabled = false; // Fade brightness when focused on coding/terminal apps
    QStringList dimmedAppClasses = {
        QStringLiteral("konsole"),
        QStringLiteral("alacritty"),
        QStringLiteral("kitty"),
        QStringLiteral("code"),
        QStringLiteral("kdevelop"),
        QStringLiteral("jetbrains-*")};
    float dimmedOverlayBrightness = 0.35f; // Multiplier (0.15 - 1.0) while focused on dimmed apps
    QString batteryPreset;              // Optional preset name applied on battery (empty = default scale)
    QString excludedAppClasses = QStringLiteral("mpv, vlc, kodi, steam_app_*");
    QStringList disabledMonitors;       // Legacy screen names where overlay rendering is disabled
    QMap<QString, MonitorOverride> monitorOverrides; // Per-monitor enabled/layer/decor overrides

    bool operator==(const SnowConfig &other) const = default;

    static QString configFilePath();
    static QString customPresetsDir();
    static SnowConfig load();
    static SnowConfig fromJsonObject(const QJsonObject &obj);
    QJsonObject toJsonObject() const;
    bool save() const;
    static QStringList builtInPresetNames();
    static bool resolvePreset(const QString &name, SnowConfig &outCfg, bool *outIsBuiltIn = nullptr);
    static QStringList listCustomPresets();
    static bool saveCustomPreset(const QString &name, const SnowConfig &cfg);
    static bool loadCustomPreset(const QString &name, SnowConfig &outCfg);
    static bool deleteCustomPreset(const QString &name);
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
