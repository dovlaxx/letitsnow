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
                 [](SnowConfig &c) { c.cursorAccumulationEnabled = SnowConfig{}.cursorAccumulationEnabled; },
                 true);
    catSnowWind->addStretch(1);
}
