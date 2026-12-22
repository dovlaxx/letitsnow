#include "../SettingsDialog.h"
#include "SettingsWidgets.h"

#include <QHBoxLayout>
#include <QPushButton>
#include <QVBoxLayout>
#include <cmath>

using namespace LinuxSnowUi;

void SettingsDialog::buildSnowWindPage(QVBoxLayout *catSnowWind)
{
    QVBoxLayout *snowCard = makeSection(catSnowWind, QStringLiteral("Snowfall & Wind"));
    addSliderRow(0, snowCard,
                 QStringLiteral("Snowflakes"),
                 QStringLiteral("Base count at 1920\u00d71080; scales with monitor pixel area (4K \u2248 4\u00d7). Effective count capped at 8000."),
                 QStringLiteral("Controls the base number of active snowflakes at 1920\u00d71080 (100\u20134000). The effective count scales with monitor pixel area (4K \u2248 4\u00d7, small screens reduced down to 0.25\u00d7) and is capped at 8000. Lower values reduce GPU load."),
                 QStringLiteral("density count particles"),
                 100, 4000, &m_densitySlider, &m_densityLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.flakeDensity != d.flakeDensity; },
                 [](SnowConfig &c) { c.flakeDensity = SnowConfig{}.flakeDensity; });

    addSliderRow(0, snowCard,
                 QStringLiteral("Flake Size"),
                 QString(),
                 QStringLiteral("Scales the visual radius of both crystalline and soft-puff snowflakes (0.40x\u20132.50x)."),
                 QStringLiteral("scale radius"),
                 40, 250, &m_flakeScaleSlider, &m_flakeScaleLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.flakeScale - d.flakeScale) > 0.005f; },
                 [](SnowConfig &c) { c.flakeScale = SnowConfig{}.flakeScale; });

    addSettingRow(0, snowCard,
                  QStringLiteral("Flake Style"),
                  QString(),
                  QStringLiteral("Choose between mixed shapes, sharp hexagonal ice crystals only, or soft blurred snow puffs."),
                  QStringLiteral("crystals puffs mixed shape"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_flakeStyleCombo = new SelectionComboBox(row);
                      m_flakeStyleCombo->setMinimumWidth(185);
                      m_flakeStyleCombo->addItem(QStringLiteral("Auto (Mixed)"), 0);
                      m_flakeStyleCombo->addItem(QStringLiteral("Crystals Only"), 1);
                      m_flakeStyleCombo->addItem(QStringLiteral("Soft Puffs Only"), 2);
                      layout->addWidget(m_flakeStyleCombo);
                      connect(m_flakeStyleCombo, &QComboBox::currentIndexChanged, this, [this]() {
                          if (!m_updatingUi) {
                              emitUpdatedConfig();
                          }
                      });
                  },
                  [](const SnowConfig &c, const SnowConfig &d) { return c.snowflakeStyle != d.snowflakeStyle; },
                  [](SnowConfig &c) { c.snowflakeStyle = SnowConfig{}.snowflakeStyle; });

    addSliderRow(0, snowCard,
                 QStringLiteral("Fall Speed"),
                 QString(),
                 QStringLiteral("Adjusts vertical terminal velocity of falling snow (0.20x\u20133.00x)."),
                 QStringLiteral("gravity velocity"),
                 20, 300, &m_speedSlider, &m_speedLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.fallSpeed - d.fallSpeed) > 0.005f; },
                 [](SnowConfig &c) { c.fallSpeed = SnowConfig{}.fallSpeed; });

    addSliderRow(0, snowCard,
                 QStringLiteral("Wind Strength"),
                 QString(),
                 QStringLiteral("Sets horizontal wind force pushing flakes and drifting snow piles (0.00x\u20133.00x)."),
                 QStringLiteral("breeze force"),
                 0, 300, &m_windSlider, &m_windLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.windStrength - d.windStrength) > 0.005f; },
                 [](SnowConfig &c) { c.windStrength = SnowConfig{}.windStrength; });

    m_gustsRow = addSettingRow(
        0, snowCard,
        QStringLiteral("Auto gusts"),
        QStringLiteral("Periodically sweep strong clearing gusts across snow piles"),
        QStringLiteral("Periodically sweeps strong clearing gusts across accumulated snow piles when wind is active."),
        QStringLiteral("blow gust sweep"),
        [this](QWidget *row, QHBoxLayout *layout) {
            auto *gustBtn = new QPushButton(QStringLiteral("Blow Gust"), row);
            gustBtn->setFixedWidth(108);
            gustBtn->setToolTip(QStringLiteral("Trigger a strong wind gust across the screen right now."));
            m_autoGustsCheck = new BreezeSwitch(row);
            m_autoGustsCheck->setAccessibleName(QStringLiteral("Auto gusts"));
            layout->addWidget(gustBtn);
            layout->addWidget(m_autoGustsCheck);
            connect(gustBtn, &QPushButton::clicked, this, &SettingsDialog::triggerGustRequested);
            connect(m_autoGustsCheck, &QCheckBox::toggled, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig();
                }
            });
        },
        [](const SnowConfig &c, const SnowConfig &d) { return c.autoGustsEnabled != d.autoGustsEnabled; },
        [](SnowConfig &c) { c.autoGustsEnabled = SnowConfig{}.autoGustsEnabled; },
        false, true);

    m_autoGustStrengthRow = addSliderRow(
        0, snowCard,
        QStringLiteral("Gust strength"),
        QStringLiteral("Scales how strong automatic gusts are (25\u2013200%)"),
        QStringLiteral("Multiplier for the intensity of automatic clearing gusts (0.25x\u20132.00x)."),
        QStringLiteral("auto gust strength intensity force multiplier"),
        25, 200, &m_autoGustStrengthSlider, &m_autoGustStrengthLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.autoGustStrength - d.autoGustStrength) > 0.005f; },
        [](SnowConfig &c) { c.autoGustStrength = SnowConfig{}.autoGustStrength; },
        false, true);

    m_autoGustCooldownRow = addSliderRow(
        0, snowCard,
        QStringLiteral("Gust cooldown"),
        QStringLiteral("Base time between automatic gusts in seconds (8\u2013180 s, \u00b16 s random spread)"),
        QStringLiteral("Base cooldown in seconds between automatic gusts (8\u2013180 s). Each interval varies by plus or minus 6 seconds."),
        QStringLiteral("auto gust cooldown interval delay seconds frequency"),
        8, 180, &m_autoGustCooldownSlider, &m_autoGustCooldownLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.autoGustCooldownSec - d.autoGustCooldownSec) > 0.05f; },
        [](SnowConfig &c) { c.autoGustCooldownSec = SnowConfig{}.autoGustCooldownSec; },
        false, true);

    m_autoGustDurationRow = addSliderRow(
        0, snowCard,
        QStringLiteral("Gust duration"),
        QStringLiteral("How long each automatic gust lasts in seconds (1.0\u201310.0 s)"),
        QStringLiteral("Duration of each automatic clearing gust in seconds (1.0\u201310.0 s)."),
        QStringLiteral("auto gust duration length seconds time"),
        10, 100, &m_autoGustDurationSlider, &m_autoGustDurationLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.autoGustDurationSec - d.autoGustDurationSec) > 0.05f; },
        [](SnowConfig &c) { c.autoGustDurationSec = SnowConfig{}.autoGustDurationSec; },
        false, true);

    addSettingRow(0, snowCard,
                  QStringLiteral("Wind Pattern"),
                  QString(),
                  QStringLiteral("Auto Swirl alternates gentle eddies; Left/Right forces steady directional wind; Calm Drift disables gusts."),
                  QStringLiteral("direction swirl calm drift"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_windModeCombo = new SelectionComboBox(row);
                      m_windModeCombo->setMinimumWidth(185);
                      m_windModeCombo->addItem(QStringLiteral("Auto Swirl"), 0);
                      m_windModeCombo->addItem(QStringLiteral("Left -> Right"), 1);
                      m_windModeCombo->addItem(QStringLiteral("Right -> Left"), 2);
                      m_windModeCombo->addItem(QStringLiteral("Calm Drift"), 3);
                      layout->addWidget(m_windModeCombo);
                      connect(m_windModeCombo, &QComboBox::currentIndexChanged, this, [this]() {
                          if (!m_updatingUi) {
                              emitUpdatedConfig();
                          }
                      });
                  },
                  [](const SnowConfig &c, const SnowConfig &d) { return c.windMode != d.windMode; },
                  [](SnowConfig &c) { c.windMode = SnowConfig{}.windMode; });

    addSliderRow(0, snowCard,
                 QStringLiteral("Depth Blur"),
                 QString(),
                 QStringLiteral("Applies parallax depth-of-field scaling and bokeh blur between foreground and background layers."),
                 QStringLiteral("parallax bokeh"),
                 0, 200, &m_parallaxSlider, &m_parallaxLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.parallaxDepth - d.parallaxDepth) > 0.005f; },
                 [](SnowConfig &c) { c.parallaxDepth = SnowConfig{}.parallaxDepth; },
                 true);

    QVBoxLayout *dynamicWeatherCard = makeSection(catSnowWind, QStringLiteral("Dynamic Weather"));
    addSwitchRow(
        0, dynamicWeatherCard,
        QStringLiteral("Dynamic weather"),
        QStringLiteral("Slowly cycle between calm, steady, flurry, and blizzard conditions"),
        QStringLiteral("Rotates dynamic weather states over time and scales snow density, fall speed, wind, and gust frequency."),
        QStringLiteral("dynamic weather cycle storm blizzard flurry calm"),
        &m_weatherCycleCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.weatherCycleEnabled != d.weatherCycleEnabled; },
        [](SnowConfig &c) { c.weatherCycleEnabled = SnowConfig{}.weatherCycleEnabled; });


    m_weatherCyclePeriodRow = addSliderRow(
        0, dynamicWeatherCard,
        QStringLiteral("Cycle period"),
        QStringLiteral("Minutes for one full weather cycle (5\u201360 min)"),
        QStringLiteral("Length in minutes of one complete dynamic weather cycle (5\u201360 minutes)."),
        QStringLiteral("dynamic weather cycle period minutes duration time"),
        5, 60, &m_weatherCyclePeriodSlider, &m_weatherCyclePeriodLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return c.weatherCyclePeriodMin != d.weatherCyclePeriodMin; },
        [](SnowConfig &c) { c.weatherCyclePeriodMin = SnowConfig{}.weatherCyclePeriodMin; },
        false, true);


    m_weatherIntensityScaleRow = addSliderRow(
        0, dynamicWeatherCard,
        QStringLiteral("Weather intensity"),
        QStringLiteral("Scales how strongly dynamic weather affects the snow"),
        QStringLiteral("Multiplier for density, wind, fall speed, and gust changes produced by dynamic weather (0.50x\u20132.00x)."),
        QStringLiteral("dynamic weather intensity strength scale multiplier"),
        50, 200, &m_weatherIntensityScaleSlider, &m_weatherIntensityScaleLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.weatherIntensityScale - d.weatherIntensityScale) > 0.005f; },
        [](SnowConfig &c) { c.weatherIntensityScale = SnowConfig{}.weatherIntensityScale; },
        false, true);


    m_weatherAllowBlizzardRow = addSwitchRow(
        0, dynamicWeatherCard,
        QStringLiteral("Allow blizzard"),
        QStringLiteral("Let dynamic weather escalate to full blizzard conditions"),
        QStringLiteral("When disabled, the dynamic weather cycle is capped at Flurry and never reaches Blizzard."),
        QStringLiteral("dynamic weather blizzard storm severe cap"),
        &m_weatherAllowBlizzardCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.weatherAllowBlizzard != d.weatherAllowBlizzard; },
        [](SnowConfig &c) { c.weatherAllowBlizzard = SnowConfig{}.weatherAllowBlizzard; },
        true, true);


    QVBoxLayout *mouseCard = makeSection(catSnowWind, QStringLiteral("Mouse Interaction"));
    addSliderRow(0, mouseCard,
                 QStringLiteral("Swirl Radius"),
                 QString(),
                 QStringLiteral("Distance in pixels around your cursor where snowflakes are pushed and swirled."),
                 QStringLiteral("cursor repulsion"),
                 20, 300, &m_repulsionRadiusSlider, &m_repulsionRadiusLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.mouseRepulsionRadius - d.mouseRepulsionRadius) > 0.5f; },
                 [](SnowConfig &c) { c.mouseRepulsionRadius = SnowConfig{}.mouseRepulsionRadius; });

    addSliderRow(0, mouseCard,
                 QStringLiteral("Swirl Force"),
                 QString(),
                 QStringLiteral("Strength of the cursor vortex impulse applied to nearby snowflakes."),
                 QStringLiteral("cursor repulsion"),
                 0, 1200, &m_repulsionForceSlider, &m_repulsionForceLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.mouseRepulsionForce - d.mouseRepulsionForce) > 0.5f; },
                 [](SnowConfig &c) { c.mouseRepulsionForce = SnowConfig{}.mouseRepulsionForce; });

    addSwitchRow(0, mouseCard,
                 QStringLiteral("Collect snow on mouse when still (15s)"),
                 QString(),
                 QStringLiteral("Allows a tiny snow cap to accumulate on your cursor if it stays stationary for 15 seconds."),
                 QStringLiteral("cursor accumulation idle"),
                 &m_cursorAccumCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.cursorAccumulationEnabled != d.cursorAccumulationEnabled; },
                 [](SnowConfig &c) { c.cursorAccumulationEnabled = SnowConfig{}.cursorAccumulationEnabled; });

    addSwitchRow(
        0, mouseCard,
        QStringLiteral("Shovel with cursor"),
        QStringLiteral("Moving the cursor through snow piles shoves snow aside into drifts"),
        QStringLiteral("Cursor motion across accumulated snow pushes height from behind to ahead of the cursor when enabled."),
        QStringLiteral("cursor shovel push drift shove mouse pile"),
        &m_cursorShoveCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.cursorShoveEnabled != d.cursorShoveEnabled; },
        [](SnowConfig &c) {
            c.cursorShoveEnabled = SnowConfig{}.cursorShoveEnabled;
            if (c.cursorShoveEnabled) {
                c.cursorMeltEnabled = false;
            }
        });


    m_cursorShoveForceRow = addSliderRow(
        0, mouseCard,
        QStringLiteral("Shovel strength"),
        QString(),
        QStringLiteral("Multiplier for how strongly cursor movement shoves accumulated snow piles (0.20x\u20132.00x)."),
        QStringLiteral("cursor shovel push strength force"),
        20, 200, &m_cursorShoveForceSlider, &m_cursorShoveForceLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.cursorShoveForce - d.cursorShoveForce) > 0.005f; },
        [](SnowConfig &c) { c.cursorShoveForce = SnowConfig{}.cursorShoveForce; },
        true, true);

    addSwitchRow(
        0, mouseCard,
        QStringLiteral("Melt snow under cursor"),
        QStringLiteral("Cannot be enabled at the same time as Shovel with cursor"),
        QStringLiteral("Melts accumulated snow near the cursor instead of shoveling it into drifts. Enabling this turns off Shovel with cursor."),
        QStringLiteral("cursor melt warm heat thaw mouse"),
        &m_cursorMeltCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.cursorMeltEnabled != d.cursorMeltEnabled; },
        [](SnowConfig &c) { c.cursorMeltEnabled = SnowConfig{}.cursorMeltEnabled; });

    catSnowWind->addStretch(1);
}
