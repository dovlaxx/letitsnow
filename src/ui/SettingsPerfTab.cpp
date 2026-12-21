#include "../SettingsDialog.h"
#include "SettingsWidgets.h"

#include <QClipboard>
#include <QColorDialog>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>

using namespace LinuxSnowUi;

void SettingsDialog::buildPerfSystemPage(QVBoxLayout *catPerfSystem)
{
    const QStringList monthNames = {
        QStringLiteral("Jan"), QStringLiteral("Feb"), QStringLiteral("Mar"),
        QStringLiteral("Apr"), QStringLiteral("May"), QStringLiteral("Jun"),
        QStringLiteral("Jul"), QStringLiteral("Aug"), QStringLiteral("Sep"),
        QStringLiteral("Oct"), QStringLiteral("Nov"), QStringLiteral("Dec")};
    auto populateMonthCombo = [&monthNames](QComboBox *combo) {
        for (int m = 1; m <= 12; ++m) {
            combo->addItem(monthNames.at(m - 1), m);
        }
    };
    auto populateDayCombo = [](QComboBox *combo) {
        for (int d = 1; d <= 31; ++d) {
            combo->addItem(QString::number(d), d);
        }
    };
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

    QVBoxLayout *scheduleCard =
        makeSection(catPerfSystem, QStringLiteral("Seasonal Schedule"));

    addSwitchRow(4, scheduleCard,
                 QStringLiteral("Enable seasonal schedule"),
                 QStringLiteral("Automatically pause snow outside the configured start and end dates"),
                 QStringLiteral("Pauses the overlay outside the configured date window; the window may wrap across New Year."),
                 QStringLiteral("season schedule christmas november january december dates winter auto pause"),
                 &m_scheduleCheck,
                 [](const SnowConfig &c, const SnowConfig &d) {
                     return c.seasonalScheduleEnabled != d.seasonalScheduleEnabled;
                 },
                 [](SnowConfig &c) {
                     c.seasonalScheduleEnabled = SnowConfig{}.seasonalScheduleEnabled;
                 });

    m_scheduleStartRow = addSettingRow(
        4, scheduleCard,
        QStringLiteral("Start date"),
        QStringLiteral("Overlay becomes active from this date"),
        QStringLiteral("Start of the active seasonal date window (inclusive)."),
        QStringLiteral("season schedule start month day november december winter dates"),
        [this, populateMonthCombo, populateDayCombo, maxDayForMonth](QWidget *row, QHBoxLayout *layout) {
            m_scheduleStartMonthCombo = new SelectionComboBox(row);
            m_scheduleStartMonthCombo->setObjectName(QStringLiteral("scheduleStartMonthCombo"));
            m_scheduleStartMonthCombo->setAccessibleName(QStringLiteral("Start month"));
            populateMonthCombo(m_scheduleStartMonthCombo);
            m_scheduleStartMonthCombo->setMinimumWidth(96);

            m_scheduleStartDayCombo = new SelectionComboBox(row);
            m_scheduleStartDayCombo->setObjectName(QStringLiteral("scheduleStartDayCombo"));
            m_scheduleStartDayCombo->setAccessibleName(QStringLiteral("Start day"));
            populateDayCombo(m_scheduleStartDayCombo);
            m_scheduleStartDayCombo->setMinimumWidth(72);

            layout->addWidget(m_scheduleStartMonthCombo);
            layout->addWidget(m_scheduleStartDayCombo);

            connect(m_scheduleStartMonthCombo, &QComboBox::currentIndexChanged, this,
                    [this, maxDayForMonth]() {
                        if (m_updatingUi) {
                            return;
                        }
                        const int month = m_scheduleStartMonthCombo
                                              ? m_scheduleStartMonthCombo->currentData().toInt()
                                              : 1;
                        const int maxDay = maxDayForMonth(month);
                        if (m_scheduleStartDayCombo &&
                            m_scheduleStartDayCombo->currentData().toInt() > maxDay) {
                            const bool wasUpdating = m_updatingUi;
                            m_updatingUi = true;
                            const int idx = m_scheduleStartDayCombo->findData(maxDay);
                            m_scheduleStartDayCombo->setCurrentIndex(idx >= 0 ? idx : 0);
                            m_updatingUi = wasUpdating;
                        }
                        emitUpdatedConfig();
                    });
            connect(m_scheduleStartDayCombo, &QComboBox::currentIndexChanged, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig();
                }
            });
        },
        [](const SnowConfig &c, const SnowConfig &d) {
            return c.scheduleStartMonth != d.scheduleStartMonth ||
                   c.scheduleStartDay != d.scheduleStartDay;
        },
        [](SnowConfig &c) {
            const SnowConfig d{};
            c.scheduleStartMonth = d.scheduleStartMonth;
            c.scheduleStartDay = d.scheduleStartDay;
        });

    m_scheduleEndRow = addSettingRow(
        4, scheduleCard,
        QStringLiteral("End date"),
        QStringLiteral("Overlay pauses again after this date"),
        QStringLiteral("End of the active seasonal date window (inclusive)."),
        QStringLiteral("season schedule end month day january december winter dates"),
        [this, populateMonthCombo, populateDayCombo, maxDayForMonth](QWidget *row, QHBoxLayout *layout) {
            m_scheduleEndMonthCombo = new SelectionComboBox(row);
            m_scheduleEndMonthCombo->setObjectName(QStringLiteral("scheduleEndMonthCombo"));
            m_scheduleEndMonthCombo->setAccessibleName(QStringLiteral("End month"));
            populateMonthCombo(m_scheduleEndMonthCombo);
            m_scheduleEndMonthCombo->setMinimumWidth(96);

            m_scheduleEndDayCombo = new SelectionComboBox(row);
            m_scheduleEndDayCombo->setObjectName(QStringLiteral("scheduleEndDayCombo"));
            m_scheduleEndDayCombo->setAccessibleName(QStringLiteral("End day"));
            populateDayCombo(m_scheduleEndDayCombo);
            m_scheduleEndDayCombo->setMinimumWidth(72);

            layout->addWidget(m_scheduleEndMonthCombo);
            layout->addWidget(m_scheduleEndDayCombo);

            connect(m_scheduleEndMonthCombo, &QComboBox::currentIndexChanged, this,
                    [this, maxDayForMonth]() {
                        if (m_updatingUi) {
                            return;
                        }
                        const int month = m_scheduleEndMonthCombo
                                              ? m_scheduleEndMonthCombo->currentData().toInt()
                                              : 1;
                        const int maxDay = maxDayForMonth(month);
                        if (m_scheduleEndDayCombo &&
                            m_scheduleEndDayCombo->currentData().toInt() > maxDay) {
                            const bool wasUpdating = m_updatingUi;
                            m_updatingUi = true;
                            const int idx = m_scheduleEndDayCombo->findData(maxDay);
                            m_scheduleEndDayCombo->setCurrentIndex(idx >= 0 ? idx : 0);
                            m_updatingUi = wasUpdating;
                        }
                        emitUpdatedConfig();
                    });
            connect(m_scheduleEndDayCombo, &QComboBox::currentIndexChanged, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig();
                }
            });
        },
        [](const SnowConfig &c, const SnowConfig &d) {
            return c.scheduleEndMonth != d.scheduleEndMonth ||
                   c.scheduleEndDay != d.scheduleEndDay;
        },
        [](SnowConfig &c) {
            const SnowConfig d{};
            c.scheduleEndMonth = d.scheduleEndMonth;
            c.scheduleEndDay = d.scheduleEndDay;
        });

    QVBoxLayout *perfCard = makeSection(catPerfSystem, QStringLiteral("Performance, Power & KDE Sync"));
    addSettingRow(4, perfCard,
                  QStringLiteral("Frame Rate Limit"),
                  QString(),
                  QStringLiteral("Caps overlay rendering FPS to match your monitor or save GPU/battery power."),
                  QStringLiteral("fps refresh rate"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_maxFpsCombo = new SelectionComboBox(row);
                      m_maxFpsCombo->setMinimumWidth(210);
                      m_maxFpsCombo->addItem(QStringLiteral("Screen Refresh Rate"), 0);
                      m_maxFpsCombo->addItem(QStringLiteral("240 FPS"), 240);
                      m_maxFpsCombo->addItem(QStringLiteral("144 FPS"), 144);
                      m_maxFpsCombo->addItem(QStringLiteral("120 FPS"), 120);
                      m_maxFpsCombo->addItem(QStringLiteral("90 FPS (Smooth & Light)"), 90);
                      m_maxFpsCombo->addItem(QStringLiteral("60 FPS (Battery Saver)"), 60);
                      layout->addWidget(m_maxFpsCombo);
                      connect(m_maxFpsCombo, &QComboBox::currentIndexChanged, this, [this]() {
                          if (!m_updatingUi) {
                              emitUpdatedConfig();
                          }
                      });
                  },
                  [](const SnowConfig &c, const SnowConfig &d) { return c.maxFps != d.maxFps; },
                  [](SnowConfig &c) { c.maxFps = SnowConfig{}.maxFps; });

    addSwitchRow(4, perfCard,
                 QStringLiteral("VSync (Sync to display refresh)"),
                 QStringLiteral("Wait for compositor VSync; turn off to pace with Frame Rate Limit or Screen Refresh Rate"),
                 QStringLiteral("Synchronizes frames to Wayland/display VSync. Turn off to bypass compositor frame callbacks and pace to Frame Rate Limit (or Screen Refresh Rate)."),
                 QStringLiteral("vsync tear refresh frame sync unlock 60fps"),
                 &m_vsyncCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.vsyncEnabled != d.vsyncEnabled; },
                 [](SnowConfig &c) { c.vsyncEnabled = SnowConfig{}.vsyncEnabled; });

    addSwitchRow(4, perfCard,
                 QStringLiteral("OpenGL 4.3 GPU compute simulation"),
                 QStringLiteral("Uses compute shaders for snow simulation when supported by your GPU driver"),
                 QStringLiteral("Runs particle simulation and surface accumulation on the GPU via OpenGL 4.3 compute shaders instead of CPU."),
                 QStringLiteral("gpu compute shader pipeline"),
                 &m_computeShaderCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.computeShaderEnabled != d.computeShaderEnabled; },
                 [](SnowConfig &c) { c.computeShaderEnabled = SnowConfig{}.computeShaderEnabled; });

    addSettingRow(4, perfCard,
                  QStringLiteral("KDE Sync"),
                  QString(),
                  QStringLiteral("Dims overlay brightness with KDE Night Light and syncs festive colors with your Plasma accent color."),
                  QStringLiteral("night light dim plasma accent color"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      auto *nlLabel = new QLabel(QStringLiteral("Night Light dim"), row);
                      nlLabel->setStyleSheet(QStringLiteral("font-size: 9pt;"));
                      m_nightLightCheck = new BreezeSwitch(row);
                      m_nightLightCheck->setAccessibleName(QStringLiteral("Night Light dim"));

                      auto *acLabel = new QLabel(QStringLiteral("Plasma accent color"), row);
                      acLabel->setStyleSheet(QStringLiteral("font-size: 9pt; margin-left: 8px;"));
                      m_accentSyncCheck = new BreezeSwitch(row);
                      m_accentSyncCheck->setAccessibleName(QStringLiteral("Plasma accent color"));

                      layout->addWidget(nlLabel);
                      layout->addWidget(m_nightLightCheck);
                      layout->addWidget(acLabel);
                      layout->addWidget(m_accentSyncCheck);

                      for (QCheckBox *cb : {m_nightLightCheck, m_accentSyncCheck}) {
                          connect(cb, &QCheckBox::toggled, this, [this]() {
                              if (!m_updatingUi) {
                                  emitUpdatedConfig();
                              }
                          });
                      }
                  },
                  [](const SnowConfig &c, const SnowConfig &d) {
                      return c.nightLightSync != d.nightLightSync ||
                             c.accentColorSync != d.accentColorSync;
                  },
                  [](SnowConfig &c) {
                      const SnowConfig d{};
                      c.nightLightSync = d.nightLightSync;
                      c.accentColorSync = d.accentColorSync;
                  });

    m_customAccentRow = addSettingRow(
        4, perfCard,
        QStringLiteral("Custom Accent Color"),
        QStringLiteral("Used for settings UI and accent-synced effects when Plasma accent sync is off"),
        QStringLiteral("Pick any custom accent color when Plasma accent color sync is disabled."),
        QStringLiteral("theme palette color picker custom accent"),
        [this](QWidget *row, QHBoxLayout *layout) {
            m_customAccentBtn = new QPushButton(QStringLiteral("Choose Color..."), row);
            m_customAccentBtn->setMinimumWidth(175);
            layout->addWidget(m_customAccentBtn);
            connect(m_customAccentBtn, &QPushButton::clicked, this, [this]() {
                const QColor initial(m_config.customAccentColor);
                const QColor chosen = QColorDialog::getColor(
                    initial.isValid() ? initial : QColor(61, 174, 233),
                    this,
                    QStringLiteral("Choose Accent Color"));
                if (chosen.isValid()) {
                    m_config.customAccentColor = chosen.name(QColor::HexRgb);
                    syncWidgetsFromConfig();
                    Q_EMIT configChanged(m_config);
                }
            });
        },
        [](const SnowConfig &c, const SnowConfig &d) { return c.customAccentColor != d.customAccentColor; },
        [](SnowConfig &c) { c.customAccentColor = SnowConfig{}.customAccentColor; },
        false, true);

    addSwitchRow(4, perfCard,
                 QStringLiteral("Save battery (60 FPS unplugged)"),
                 QString(),
                 QStringLiteral("Automatically throttles rendering when running on laptop battery power."),
                 QStringLiteral("power throttling unplugged"),
                 &m_powerAwareCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.powerAwareThrottling != d.powerAwareThrottling; },
                 [](SnowConfig &c) { c.powerAwareThrottling = SnowConfig{}.powerAwareThrottling; });

    m_batteryPresetRow = addSettingRow(
        4, perfCard,
        QStringLiteral("Battery Preset"),
        QStringLiteral("Preset activated automatically on battery power"),
        QStringLiteral("Selects which preset profile is automatically applied while unplugged on battery."),
        QStringLiteral("unplugged profile"),
        [this](QWidget *row, QHBoxLayout *layout) {
            m_batteryPresetCombo = new SelectionComboBox(row);
            m_batteryPresetCombo->setMinimumWidth(235);
            refreshBatteryPresetChoices();
            layout->addWidget(m_batteryPresetCombo);
            connect(m_batteryPresetCombo, &QComboBox::currentIndexChanged, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig();
                }
            });
        },
        [](const SnowConfig &c, const SnowConfig &d) { return c.batteryPreset != d.batteryPreset; },
        [](SnowConfig &c) { c.batteryPreset = SnowConfig{}.batteryPreset; },
        false, true);

    addSwitchRow(4, perfCard,
                 QStringLiteral("Pause on screen lock"),
                 QStringLiteral("Automatically pauses animations while KDE Plasma screen locker is active"),
                 QStringLiteral("Monitors org.freedesktop.ScreenSaver so GPU/CPU work pauses while locked."),
                 QStringLiteral("screen lock locker pause screensaver"),
                 &m_pauseScreenLockCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.pauseOnScreenLock != d.pauseOnScreenLock; },
                 [](SnowConfig &c) { c.pauseOnScreenLock = SnowConfig{}.pauseOnScreenLock; });

    addSwitchRow(4, perfCard,
                 QStringLiteral("Throttle when idle"),
                 QStringLiteral("Lowers FPS cap automatically after user inactivity"),
                 QStringLiteral("Uses Wayland ext-idle-notify-v1 (or cursor/window inactivity) to drop FPS when you step away."),
                 QStringLiteral("idle throttle inactive fps power save"),
                 &m_idleThrottleCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.idleThrottleEnabled != d.idleThrottleEnabled; },
                 [](SnowConfig &c) { c.idleThrottleEnabled = SnowConfig{}.idleThrottleEnabled; });

    m_idleTimeoutRow = addSliderRow(
        4, perfCard,
        QStringLiteral("Idle Timeout (sec)"),
        QString(),
        QStringLiteral("Seconds without input before idle FPS throttling engages (30\u2013900 s)."),
        QStringLiteral("idle timeout seconds delay"),
        30, 900, &m_idleTimeoutSlider, &m_idleTimeoutLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return c.idleTimeoutSec != d.idleTimeoutSec; },
        [](SnowConfig &c) { c.idleTimeoutSec = SnowConfig{}.idleTimeoutSec; },
        false, true);

    m_idleFpsCapRow = addSliderRow(
        4, perfCard,
        QStringLiteral("Idle FPS Cap"),
        QString(),
        QStringLiteral("Maximum overlay frame rate while idle (10\u201360 FPS). Simulation speed is unaffected by the cap."),
        QStringLiteral("idle fps cap limit"),
        10, 60, &m_idleFpsCapSlider, &m_idleFpsCapLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return c.idleFpsCap != d.idleFpsCap; },
        [](SnowConfig &c) { c.idleFpsCap = SnowConfig{}.idleFpsCap; },
        false, true);

    addSwitchRow(4, perfCard,
                 QStringLiteral("Hide over fullscreen apps & media"),
                 QString(),
                 QStringLiteral("Pauses and hides the overlay when a fullscreen game, video, or excluded app is active."),
                 QStringLiteral("fullscreen video game pause"),
                 &m_autoPauseMediaCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.autoPauseOnMedia != d.autoPauseOnMedia; },
                 [](SnowConfig &c) { c.autoPauseOnMedia = SnowConfig{}.autoPauseOnMedia; });

    m_excludedAppsRow = addSettingRow(
        4, perfCard,
        QStringLiteral("Always Hide For"),
        QStringLiteral("Comma-separated window classes or wildcards"),
        QStringLiteral("Comma-separated list of X11/Wayland window classes (supports * wildcards) that always hide the overlay."),
        QStringLiteral("excluded apps mpv vlc kodi steam"),
        [this](QWidget *row, QHBoxLayout *layout) {
            m_excludedAppsEdit = new QLineEdit(row);
            m_excludedAppsEdit->setMinimumWidth(235);
            m_excludedAppsEdit->setPlaceholderText(QStringLiteral("mpv, vlc, kodi, steam_app_*"));
            layout->addWidget(m_excludedAppsEdit);
            connect(m_excludedAppsEdit, &QLineEdit::editingFinished, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig();
                }
            });
        },
        [](const SnowConfig &c, const SnowConfig &d) { return c.excludedAppClasses != d.excludedAppClasses; },
        [](SnowConfig &c) { c.excludedAppClasses = SnowConfig{}.excludedAppClasses; },
        false, true);

    addSwitchRow(4, perfCard,
                 QStringLiteral("Dim over focused coding/terminal apps"),
                 QStringLiteral("Smoothly fades snow brightness when working inside terminals or IDEs"),
                 QStringLiteral("Smoothly fades overlay brightness while a matching window is focused instead of hiding completely."),
                 QStringLiteral("active window focus dim coding ide terminal"),
                 &m_activeDimmingCheck,
                 [](const SnowConfig &c, const SnowConfig &d) {
                     return c.activeWindowDimmingEnabled != d.activeWindowDimmingEnabled;
                 },
                 [](SnowConfig &c) {
                     c.activeWindowDimmingEnabled = SnowConfig{}.activeWindowDimmingEnabled;
                 });

    m_dimmedAppsRow = addSettingRow(
        4, perfCard,
        QStringLiteral("Dimmed Apps"),
        QStringLiteral("Comma-separated window classes or wildcards"),
        QStringLiteral("Window classes (e.g. konsole, alacritty, kitty, code, kdevelop, jetbrains-*) that gently dim the overlay when focused."),
        QStringLiteral("konsole alacritty kitty code kdevelop jetbrains dim class"),
        [this](QWidget *row, QHBoxLayout *layout) {
            m_dimmedAppsEdit = new QLineEdit(row);
            m_dimmedAppsEdit->setMinimumWidth(235);
            m_dimmedAppsEdit->setPlaceholderText(QStringLiteral("konsole, alacritty, kitty, code, kdevelop, jetbrains-*"));
            layout->addWidget(m_dimmedAppsEdit);
            connect(m_dimmedAppsEdit, &QLineEdit::editingFinished, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig();
                }
            });
        },
        [](const SnowConfig &c, const SnowConfig &d) { return c.dimmedAppClasses != d.dimmedAppClasses; },
        [](SnowConfig &c) { c.dimmedAppClasses = SnowConfig{}.dimmedAppClasses; },
        false, true);

    m_dimmedBrightnessRow = addSliderRow(
        4, perfCard,
        QStringLiteral("Dimmed Brightness"),
        QStringLiteral("Overlay opacity multiplier while a dimmed app is focused"),
        QStringLiteral("Target brightness factor applied when a matching coding/terminal window has focus (15%\u2013100%)."),
        QStringLiteral("focus dim opacity brightness fade"),
        15, 100, &m_dimmedBrightnessSlider, &m_dimmedBrightnessLabel,
        [](const SnowConfig &c, const SnowConfig &d) {
            return std::abs(c.dimmedOverlayBrightness - d.dimmedOverlayBrightness) > 0.005f;
        },
        [](SnowConfig &c) { c.dimmedOverlayBrightness = SnowConfig{}.dimmedOverlayBrightness; },
        true, true);

    QVBoxLayout *adaptiveQualityCard = makeSection(catPerfSystem, QStringLiteral("Adaptive Quality"));
    addSwitchRow(
        4, adaptiveQualityCard,
        QStringLiteral("Adaptive quality"),
        QStringLiteral("Automatically lower detail when frame times exceed budget"),
        QStringLiteral("Steps density and decoration detail down while frames run over budget, then recovers after sustained headroom."),
        QStringLiteral("adaptive quality performance detail resolution fps budget"),
        &m_adaptiveQualityCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.adaptiveQualityEnabled != d.adaptiveQualityEnabled; },
        [](SnowConfig &c) { c.adaptiveQualityEnabled = SnowConfig{}.adaptiveQualityEnabled; });


    m_adaptiveQualityMinScaleRow = addSliderRow(
        4, adaptiveQualityCard,
        QStringLiteral("Minimum detail"),
        QString(),
        QStringLiteral("Lowest density scale adaptive quality may drop to (0.30x\u20131.00x)."),
        QStringLiteral("adaptive quality minimum detail scale floor"),
        30, 100, &m_adaptiveQualityMinScaleSlider, &m_adaptiveQualityMinScaleLabel,
        [](const SnowConfig &c, const SnowConfig &d) {
            return std::abs(c.adaptiveQualityMinScale - d.adaptiveQualityMinScale) > 0.005f;
        },
        [](SnowConfig &c) { c.adaptiveQualityMinScale = SnowConfig{}.adaptiveQualityMinScale; },
        false, true);


    m_adaptiveQualitySensitivityRow = addSliderRow(
        4, adaptiveQualityCard,
        QStringLiteral("Reaction speed"),
        QString(),
        QStringLiteral("How quickly adaptive quality reacts to frame-time changes (0.50x\u20132.00x)."),
        QStringLiteral("adaptive quality sensitivity reaction speed"),
        50, 200, &m_adaptiveQualitySensitivitySlider, &m_adaptiveQualitySensitivityLabel,
        [](const SnowConfig &c, const SnowConfig &d) {
            return std::abs(c.adaptiveQualitySensitivity - d.adaptiveQualitySensitivity) > 0.005f;
        },
        [](SnowConfig &c) { c.adaptiveQualitySensitivity = SnowConfig{}.adaptiveQualitySensitivity; },
        true, true);


    QVBoxLayout *realWeatherCard = makeSection(catPerfSystem, QStringLiteral("Real Weather"));
    addSwitchRow(
        4, realWeatherCard,
        QStringLiteral("Sync with real weather"),
        QStringLiteral("Use live local weather conditions to modulate snowfall"),
        QStringLiteral("Opt-in Open-Meteo weather sync. Makes no network calls unless explicitly enabled."),
        QStringLiteral("weather sync real live network forecast open-meteo"),
        &m_weatherSyncCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.weatherSyncEnabled != d.weatherSyncEnabled; },
        [](SnowConfig &c) { c.weatherSyncEnabled = SnowConfig{}.weatherSyncEnabled; });


    m_weatherLatitudeRow = addSettingRow(
        4, realWeatherCard,
        QStringLiteral("Latitude"),
        QStringLiteral("Decimal degrees (for example 52.52); leave blank and enable Auto-locate to auto-locate"),
        QStringLiteral("Latitude in decimal degrees (-90 to 90) used for real-weather sync."),
        QStringLiteral("weather latitude coordinate location degrees"),
        [this](QWidget *row, QHBoxLayout *layout) {
            m_weatherLatitudeEdit = new QLineEdit(row);
            m_weatherLatitudeEdit->setObjectName(QStringLiteral("weatherLatitudeEdit"));
            m_weatherLatitudeEdit->setMinimumWidth(235);
            m_weatherLatitudeEdit->setPlaceholderText(QStringLiteral("52.5200"));
            layout->addWidget(m_weatherLatitudeEdit);
            connect(m_weatherLatitudeEdit, &QLineEdit::editingFinished, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig();
                }
            });
        },
        [](const SnowConfig &c, const SnowConfig &d) { return c.weatherLatitude != d.weatherLatitude; },
        [](SnowConfig &c) { c.weatherLatitude = SnowConfig{}.weatherLatitude; },
        false, true);


    m_weatherLongitudeRow = addSettingRow(
        4, realWeatherCard,
        QStringLiteral("Longitude"),
        QStringLiteral("Decimal degrees (for example 13.41); leave blank and enable Auto-locate to auto-locate"),
        QStringLiteral("Longitude in decimal degrees (-180 to 180) used for real-weather sync."),
        QStringLiteral("weather longitude coordinate location degrees"),
        [this](QWidget *row, QHBoxLayout *layout) {
            m_weatherLongitudeEdit = new QLineEdit(row);
            m_weatherLongitudeEdit->setObjectName(QStringLiteral("weatherLongitudeEdit"));
            m_weatherLongitudeEdit->setMinimumWidth(235);
            m_weatherLongitudeEdit->setPlaceholderText(QStringLiteral("13.4100"));
            layout->addWidget(m_weatherLongitudeEdit);
            connect(m_weatherLongitudeEdit, &QLineEdit::editingFinished, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig();
                }
            });
        },
        [](const SnowConfig &c, const SnowConfig &d) { return c.weatherLongitude != d.weatherLongitude; },
        [](SnowConfig &c) { c.weatherLongitude = SnowConfig{}.weatherLongitude; },
        false, true);


    m_weatherAutoLocateRow = addSwitchRow(
        4, realWeatherCard,
        QStringLiteral("Auto-locate (IP lookup)"),
        QStringLiteral("Look up approximate coordinates from your public IP address"),
        QStringLiteral("When enabled with real-weather sync, performs an HTTPS IP geolocation lookup to find approximate coordinates."),
        QStringLiteral("weather auto locate geolocation ip lookup location"),
        &m_weatherAutoLocateCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.weatherAutoLocate != d.weatherAutoLocate; },
        [](SnowConfig &c) { c.weatherAutoLocate = SnowConfig{}.weatherAutoLocate; },
        false, true);


    m_weatherSyncIntervalRow = addSliderRow(
        4, realWeatherCard,
        QStringLiteral("Sync interval"),
        QString(),
        QStringLiteral("Minutes between real-weather updates (15\u2013180 min)."),
        QStringLiteral("weather sync interval refresh minutes update"),
        15, 180, &m_weatherSyncIntervalMinSlider, &m_weatherSyncIntervalMinLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return c.weatherSyncIntervalMin != d.weatherSyncIntervalMin; },
        [](SnowConfig &c) { c.weatherSyncIntervalMin = SnowConfig{}.weatherSyncIntervalMin; },
        false, true);


    m_weatherInfluenceRow = addSliderRow(
        4, realWeatherCard,
        QStringLiteral("Weather influence"),
        QString(),
        QStringLiteral("Scales how strongly real weather affects snow density, wind, and accumulation (0.20x\u20132.00x)."),
        QStringLiteral("weather influence strength intensity multiplier"),
        20, 200, &m_weatherInfluenceSlider, &m_weatherInfluenceLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.weatherInfluence - d.weatherInfluence) > 0.005f; },
        [](SnowConfig &c) { c.weatherInfluence = SnowConfig{}.weatherInfluence; },
        false, true);


    addSettingRow(
        4, realWeatherCard,
        QStringLiteral("Weather status"),
        QStringLiteral("Last fetch, conditions, and cache state (read-only)"),
        QStringLiteral("Read-only status line showing the last fetch time, current conditions, and cache state for real-weather sync."),
        QStringLiteral("weather status cache conditions fetch last updated read-only"),
        [this](QWidget *row, QHBoxLayout *layout) {
            m_weatherStatusLabel = new QLabel(QStringLiteral("Not fetched yet \u2014 cache empty"), row);
            m_weatherStatusLabel->setObjectName(QStringLiteral("statusPill"));
            m_weatherStatusLabel->setWordWrap(true);
            m_weatherStatusLabel->setAccessibleName(QStringLiteral("Weather status"));
            layout->addWidget(m_weatherStatusLabel);
        },
        nullptr, nullptr, false, true);

    addSettingRow(
        4, realWeatherCard,
        QStringLiteral("Weather actions"),
        QStringLiteral("Fetch weather immediately or clear the cached reading"),
        QStringLiteral("Manually refresh live weather now, or delete the cached weather reading and return to neutral conditions. Refresh requires Sync with real weather to be enabled."),
        QStringLiteral("weather refresh now clear cache manual update reset"),
        [this](QWidget *row, QHBoxLayout *layout) {
            auto *refreshBtn = new QPushButton(QStringLiteral("Refresh Now"), row);
            refreshBtn->setObjectName(QStringLiteral("weatherRefreshNowBtn"));
            refreshBtn->setAutoDefault(false);
            refreshBtn->setDefault(false);
            refreshBtn->setToolTip(QStringLiteral("Fetch current weather immediately (requires Sync with real weather)."));
            connect(refreshBtn, &QPushButton::clicked, this,
                    &SettingsDialog::refreshWeatherRequested);
            layout->addWidget(refreshBtn);

            auto *clearBtn = new QPushButton(QStringLiteral("Clear Cache"), row);
            clearBtn->setObjectName(QStringLiteral("weatherClearCacheBtn"));
            clearBtn->setAutoDefault(false);
            clearBtn->setDefault(false);
            clearBtn->setToolTip(QStringLiteral("Delete cached weather data and reset the reading to neutral."));
            connect(clearBtn, &QPushButton::clicked, this,
                    &SettingsDialog::clearWeatherCacheRequested);
            layout->addWidget(clearBtn);
        },
        nullptr, nullptr, false, true);

    addSettingRow(
        4, realWeatherCard,
        QStringLiteral("Weather privacy"),
        QStringLiteral("Weather sync contacts api.open-meteo.com for conditions and, only when Auto-locate is enabled, get.geojs.io for IP-based coordinates. No requests are made unless Sync with real weather is enabled."),
        QStringLiteral("Network endpoints used by real-weather sync: api.open-meteo.com (weather data) and get.geojs.io (IP geolocation only when Auto-locate is enabled)."),
        QStringLiteral("weather privacy network endpoint open-meteo geojs location data"),
        [](QWidget *, QHBoxLayout *) {},
        nullptr, nullptr, true, true);


    m_installBridgeBtn = new QPushButton(QStringLiteral("Install / Reload KWin 6 Bridge"), this);
    m_installBridgeBtn->setAutoDefault(false);
    m_installBridgeBtn->setDefault(false);
    m_installBridgeBtn->setToolTip(QStringLiteral("Install or reload the KWin 6 script required for cursor tracking and window-top snow piling."));
    connect(m_installBridgeBtn, &QPushButton::clicked, this, &SettingsDialog::installOrReloadKWinBridge);

    QVBoxLayout *sysCard = makeSection(catPerfSystem, QStringLiteral("System & Compositor Bridge"), m_installBridgeBtn);
    addSettingRow(4, sysCard,
                  QStringLiteral("Start automatically on login"),
                  QString(),
                  QStringLiteral("Creates or removes ~/.config/autostart/linux-snow.desktop for automatic KDE Plasma startup."),
                  QStringLiteral("autostart login boot"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_autostartCheck = new BreezeSwitch(row);
                      m_autostartCheck->setAccessibleName(QStringLiteral("Start automatically on login"));
                      layout->addWidget(m_autostartCheck);
                      connect(m_autostartCheck, &QCheckBox::toggled, this, [this](bool checked) {
                          if (m_updatingUi) {
                              return;
                          }
                          if (setAutostartEnabled(checked)) {
                              m_autostartEnabledCached = checked;
                          } else {
                              m_updatingUi = true;
                              m_autostartCheck->setChecked(!checked);
                              m_updatingUi = false;
                          }
                      });
                  });

    addSettingRow(4, sysCard,
                  QStringLiteral("Compositor Bridge"),
                  QString(),
                  QStringLiteral("Shows live connection status with the KWin 6 script providing cursor coordinates and window geometry."),
                  QStringLiteral("kwin status cursor swirl window-top"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_bridgeStatusLabel = new QLabel(
                          QStringLiteral("Waiting for updates (bottom-only snow active)"), row);
                      m_bridgeStatusLabel->setObjectName(QStringLiteral("statusPill"));
                      m_bridgeStatusLabel->setProperty("statusState", QStringLiteral("warn"));
                      m_bridgeStatusLabel->setWordWrap(true);
                      layout->addWidget(m_bridgeStatusLabel);
                  });

    addSettingRow(4, sysCard,
                  QStringLiteral("OpenGL Renderer"),
                  QString(),
                  QStringLiteral("Active hardware-accelerated graphics backend used for rendering particles and shaders."),
                  QStringLiteral("graphics gpu mesa egl"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_rendererStatusLabel = new QLabel(QStringLiteral("Initializing..."), row);
                      m_rendererStatusLabel->setObjectName(QStringLiteral("statusPill"));
                      m_rendererStatusLabel->setWordWrap(true);
                      layout->addWidget(m_rendererStatusLabel);
                  });

    addSettingRow(4, sysCard,
                  QStringLiteral("Power Profile"),
                  QString(),
                  QStringLiteral("Current system AC/Battery state detected via UPower / systemd."),
                  QStringLiteral("ac battery balanced status"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_powerStatusLabel = new QLabel(QStringLiteral("AC / Balanced"), row);
                      m_powerStatusLabel->setObjectName(QStringLiteral("statusPill"));
                      m_powerStatusLabel->setWordWrap(true);
                      layout->addWidget(m_powerStatusLabel);
                  });

    addSwitchRow(4, sysCard,
                 QStringLiteral("Performance diagnostics"),
                 QStringLiteral("Logs 2s frame breakdowns and [SLOW] spikes to terminal/journal and shows live telemetry"),
                 QStringLiteral("Measures frame interval, GPU shader time, CPU physics, individual passes, swap wait, and Wayland presentation gaps to pinpoint lag."),
                 QStringLiteral("debug perf fps lag timing profiler bottleneck telemetry"),
                 &m_perfDebugCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.perfDebugEnabled != d.perfDebugEnabled; },
                 [](SnowConfig &c) { c.perfDebugEnabled = SnowConfig{}.perfDebugEnabled; });

    addSettingRow(4, sysCard,
                  QStringLiteral("Frame Telemetry"),
                  QString(),
                  QStringLiteral("Live readout when Performance diagnostics is enabled (updates every 2s)."),
                  QStringLiteral("fps gpu cpu swap lag telemetry profiler"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      auto *col = new QVBoxLayout();
                      col->setContentsMargins(0, 0, 0, 0);
                      col->setSpacing(6);

                      m_perfStatsLabel = new QLabel(
                          QStringLiteral("Off (enable Performance diagnostics to measure frame, GPU, CPU & swap timings)"),
                          row);
                      m_perfStatsLabel->setObjectName(QStringLiteral("statusPill"));
                      m_perfStatsLabel->setWordWrap(true);
                      col->addWidget(m_perfStatsLabel);

                      m_perfHealthBox = new QWidget(row);
                      m_perfHealthBox->setVisible(false);
                      auto *healthLayout = new QHBoxLayout(m_perfHealthBox);
                      healthLayout->setContentsMargins(0, 0, 0, 0);
                      healthLayout->setSpacing(6);

                      m_perfHealthLabel = new QLabel(m_perfHealthBox);
                      m_perfHealthLabel->setObjectName(QStringLiteral("statusPill"));
                      m_perfHealthLabel->setProperty("statusState", QStringLiteral("warn"));
                      m_perfHealthLabel->setWordWrap(true);

                      m_matchHzBtn = new QPushButton(QStringLiteral("Match Display Hz"), m_perfHealthBox);
                      m_matchHzBtn->setAutoDefault(false);
                      m_matchHzBtn->setDefault(false);
                      connect(m_matchHzBtn, &QPushButton::clicked, this, [this]() {
                          // Set the display's exact refresh rate, clamped to the valid
                          // cap range, instead of snapping to the nearest preset value
                          // (a 165 Hz display should set 165, not 240).
                          m_config.maxFps = std::clamp(m_recommendedHz, 30, 240);
                          syncWidgetsFromConfig();
                          Q_EMIT configChanged(m_config);
                      });

                      m_enableVsyncBtn = new QPushButton(QStringLiteral("Enable VSync"), m_perfHealthBox);
                      m_enableVsyncBtn->setAutoDefault(false);
                      m_enableVsyncBtn->setDefault(false);
                      connect(m_enableVsyncBtn, &QPushButton::clicked, this, [this]() {
                          m_config.vsyncEnabled = true;
                          syncWidgetsFromConfig();
                          Q_EMIT configChanged(m_config);
                      });

                      healthLayout->addWidget(m_perfHealthLabel, 1);
                      healthLayout->addWidget(m_matchHzBtn);
                      healthLayout->addWidget(m_enableVsyncBtn);
                      col->addWidget(m_perfHealthBox);

                      layout->addLayout(col);
                  });

    addSettingRow(4, sysCard,
                  QStringLiteral("Active Monitors"),
                  QStringLiteral("Per-display enable, layer, and decorations overrides"),
                  QStringLiteral("Configure enabled state, window stacking layer, and decorations independently for each connected display."),
                  QStringLiteral("screen display output multi-monitor override layer decor"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_monitorsSegGroup = new QFrame(row);
                      m_monitorsSegGroup->setObjectName(QStringLiteral("segGroup"));
                      auto *monLayout = new QVBoxLayout(m_monitorsSegGroup);
                      monLayout->setContentsMargins(8, 6, 8, 6);
                      monLayout->setSpacing(6);
                      layout->addWidget(m_monitorsSegGroup, 1);
                      refreshMonitorChoices();
                  },
                  [](const SnowConfig &c, const SnowConfig &d) {
                      return c.monitorOverrides != d.monitorOverrides ||
                             c.disabledMonitors != d.disabledMonitors;
                  },
                  [](SnowConfig &c) {
                      c.monitorOverrides.clear();
                      c.disabledMonitors.clear();
                  });

    addSwitchRow(4, sysCard,
                 QStringLiteral("Primary display decor only"),
                 QStringLiteral("Show lights, tree, snowman, and corner frost only on the primary screen"),
                 QStringLiteral("Limits festive decorations to your primary display while keeping snowfall on all active screens."),
                 QStringLiteral("multi-monitor primary screen decor"),
                 &m_decorPrimaryOnlyCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.decorPrimaryOnly != d.decorPrimaryOnly; },
                 [](SnowConfig &c) { c.decorPrimaryOnly = SnowConfig{}.decorPrimaryOnly; });

    addSettingRow(4, sysCard,
                  QStringLiteral("Display Layer"),
                  QString(),
                  QStringLiteral("Choose whether snow floats above open desktop windows or stays behind windows over your wallpaper."),
                  QStringLiteral("wallpaper behind above windows layer"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_overlayLayerCombo = new SelectionComboBox(row);
                      m_overlayLayerCombo->setMinimumWidth(220);
                      m_overlayLayerCombo->addItem(QStringLiteral("Above Windows (Overlay)"), false);
                      m_overlayLayerCombo->addItem(QStringLiteral("Behind Windows (Desktop)"), true);
                      layout->addWidget(m_overlayLayerCombo);
                      connect(m_overlayLayerCombo, &QComboBox::currentIndexChanged, this, [this]() {
                          if (!m_updatingUi) {
                              emitUpdatedConfig();
                          }
                      });
                  },
                  [](const SnowConfig &c, const SnowConfig &d) { return c.behindWindows != d.behindWindows; },
                  [](SnowConfig &c) { c.behindWindows = SnowConfig{}.behindWindows; });

    addSettingRow(4, sysCard,
                  QStringLiteral("Custom Art Assets"),
                  QString(),
                  QStringLiteral("Shows whether built-in GLSL shaders or custom PNG overrides from ~/.config/linux-snow/assets are active."),
                  QStringLiteral("shaders png glsl open folder assets"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_assetsStatusLabel = new QLabel(QStringLiteral("Built-in shaders"), row);
                      m_assetsStatusLabel->setObjectName(QStringLiteral("statusPill"));
                      m_assetsStatusLabel->setWordWrap(true);
                      auto *openAssetsBtn = new QPushButton(QStringLiteral("Open Folder"), row);
                      openAssetsBtn->setFixedWidth(116);
                      openAssetsBtn->setToolTip(QStringLiteral("Open ~/.config/linux-snow/assets to add custom PNG overrides."));
                      layout->addWidget(m_assetsStatusLabel);
                      layout->addWidget(openAssetsBtn);
                      connect(openAssetsBtn, &QPushButton::clicked, this, []() {
                          const QString xdgConfig = qEnvironmentVariable(
                              "XDG_CONFIG_HOME",
                              QDir::homePath() + QStringLiteral("/.config"));
                          const QString dir = xdgConfig + QStringLiteral("/linux-snow/assets");
                          QDir().mkpath(dir);
                          QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
                      });
                  });

    addSettingRow(4, sysCard,
                  QStringLiteral("Configuration File"),
                  QString(),
                  QStringLiteral("Export or import your full configuration as a portable JSON file."),
                  QStringLiteral("export import backup json share config"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      auto *exportBtn = new QPushButton(QStringLiteral("Export..."), row);
                      exportBtn->setFixedWidth(106);
                      exportBtn->setToolTip(QStringLiteral("Save all current settings to a JSON file."));
                      auto *importBtn = new QPushButton(QStringLiteral("Import..."), row);
                      importBtn->setFixedWidth(106);
                      importBtn->setToolTip(QStringLiteral("Load settings from a previously exported JSON file."));
                      layout->addWidget(exportBtn);
                      layout->addWidget(importBtn);
                      connect(exportBtn, &QPushButton::clicked, this, [this]() {
                          const QString path = QFileDialog::getSaveFileName(
                              this,
                              QStringLiteral("Export Configuration"),
                              QDir::homePath() + QStringLiteral("/linux-snow-config.json"),
                              QStringLiteral("JSON Files (*.json)"));
                          if (path.isEmpty()) {
                              return;
                          }
                          QSaveFile file(path);
                          if (!file.open(QIODevice::WriteOnly)) {
                              QMessageBox::warning(this, QStringLiteral("Export Failed"),
                                                   QStringLiteral("Could not write to the selected file."));
                              return;
                          }
                          file.write(QJsonDocument(m_config.toJsonObject()).toJson(QJsonDocument::Indented));
                          if (!file.commit()) {
                              QMessageBox::warning(this, QStringLiteral("Export Failed"),
                                                   QStringLiteral("Could not save the exported file."));
                          }
                      });
                      connect(importBtn, &QPushButton::clicked, this, [this]() {
                          const QString path = QFileDialog::getOpenFileName(
                              this,
                              QStringLiteral("Import Configuration"),
                              QDir::homePath(),
                              QStringLiteral("JSON Files (*.json);;All Files (*)"));
                          if (path.isEmpty()) {
                              return;
                          }
                          QFile file(path);
                          if (!file.open(QIODevice::ReadOnly)) {
                              QMessageBox::warning(this, QStringLiteral("Import Failed"),
                                                   QStringLiteral("Could not open the selected file."));
                              return;
                          }
                          // Reject implausibly large files before parsing.
                          if (file.size() > 1024 * 1024) {
                              QMessageBox::warning(this, QStringLiteral("Import Failed"),
                                                   QStringLiteral("The selected file is too large to be a configuration."));
                              return;
                          }
                          const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
                          if (!doc.isObject()) {
                              QMessageBox::warning(this, QStringLiteral("Invalid Configuration"),
                                                   QStringLiteral("The selected file does not contain a valid JSON object."));
                              return;
                          }
                          // Version-less imports parse with the current schema instead of
                          // legacy v1 semantics, which silently dropped every v2+ key.
                          m_config = SnowConfig::fromJsonObjectCurrentSchema(doc.object());
                          syncWidgetsFromConfig();
                          Q_EMIT configChanged(m_config);
                      });
                  },
                  nullptr, nullptr, true);
    addSettingRow(4, sysCard,
                  QStringLiteral("Diagnostics"),
                  QStringLiteral("Copy a diagnostic report (GPU, renderer, bridges, telemetry, config summary) for bug reports."),
                  QStringLiteral("Copy a diagnostic report (GPU, renderer, bridges, telemetry, config summary) for bug reports."),
                  QStringLiteral("copy diagnostics report bug clipboard telemetry"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      auto *button = new QPushButton(QStringLiteral("Copy Diagnostics"), row);
                      button->setToolTip(QStringLiteral("Copy a diagnostic report (GPU, renderer, bridges, telemetry, config summary) for bug reports."));
                      layout->addWidget(button);
                      connect(button, &QPushButton::clicked, this, [this, button]() {
                          const QString text = buildDiagnosticsText();
                          QGuiApplication::clipboard()->setText(text);
                          QPointer<QPushButton> btn(button);
                          button->setText(QStringLiteral("Copied!"));
                          QTimer::singleShot(1500, this, [btn]() {
                              if (btn) {
                                  btn->setText(QStringLiteral("Copy Diagnostics"));
                              }
                          });
                      });
                  });

    catPerfSystem->addStretch(1);
}
