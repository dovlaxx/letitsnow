#include "../SettingsDialog.h"
#include "SettingsWidgets.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QPushButton>
#include <QVBoxLayout>
#include <cmath>

using namespace LinuxSnowUi;

void SettingsDialog::buildDecorLightsPage(QVBoxLayout *catDecorLights)
{
    QVBoxLayout *decorCard = makeSection(catDecorLights, QStringLiteral("Winter Scene & Atmosphere"));
    addSwitchRow(2, decorCard,
                 QStringLiteral("Corner tree"),
                 QString(),
                 QStringLiteral("Displays an illuminated festive pine tree in the bottom corner of your primary screen."),
                 QStringLiteral("pine christmas"),
                 &m_treeCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.treeEnabled != d.treeEnabled; },
                 [](SnowConfig &c) { c.treeEnabled = SnowConfig{}.treeEnabled; });

    addSwitchRow(2, decorCard,
                 QStringLiteral("Snowman"),
                 QString(),
                 QStringLiteral("Places a cozy animated snowman near the bottom edge of your screen."),
                 QStringLiteral("winter character"),
                 &m_snowmanCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.snowmanEnabled != d.snowmanEnabled; },
                 [](SnowConfig &c) { c.snowmanEnabled = SnowConfig{}.snowmanEnabled; });

    m_treeLeftRow = addSwitchRow(
        2, decorCard,
        QStringLiteral("Tree on left side"),
        QString(),
        QStringLiteral("Anchors the corner tree (and snowman when set to With tree) to the bottom-left instead of bottom-right."),
        QStringLiteral("left corner position"),
        &m_treeLeftCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.treeOnLeft != d.treeOnLeft; },
        [](SnowConfig &c) { c.treeOnLeft = SnowConfig{}.treeOnLeft; },
        false, true);

    m_treeWindRow = addSwitchRow(
        2, decorCard,
        QStringLiteral("Tree sways in wind"),
        QString(),
        QStringLiteral("Lets strong winds and gusts gently flex the corner Christmas tree."),
        QStringLiteral("wind bend sway tree"),
        &m_treeWindCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.treeWindEnabled != d.treeWindEnabled; },
        [](SnowConfig &c) { c.treeWindEnabled = SnowConfig{}.treeWindEnabled; },
        false, true);

    m_snowmanWindRow = addSwitchRow(
        2, decorCard,
        QStringLiteral("Snowman reacts to wind"),
        QString(),
        QStringLiteral("Lets winds and gusts flutter the snowman's scarf and tilt its hat."),
        QStringLiteral("wind scarf hat sway snowman"),
        &m_snowmanWindCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.snowmanWindEnabled != d.snowmanWindEnabled; },
        [](SnowConfig &c) { c.snowmanWindEnabled = SnowConfig{}.snowmanWindEnabled; },
        false, true);

    m_snowmanCornerRow = addSettingRow(
        2, decorCard,
        QStringLiteral("Snowman Side"),
        QString(),
        QStringLiteral("Position the snowman alongside the tree or pin it independently to the bottom-left or bottom-right corner."),
        QStringLiteral("corner bottom left right"),
        [this](QWidget *row, QHBoxLayout *layout) {
            m_snowmanCornerCombo = new SelectionComboBox(row);
            m_snowmanCornerCombo->setMinimumWidth(185);
            m_snowmanCornerCombo->addItem(QStringLiteral("With tree"), 0);
            m_snowmanCornerCombo->addItem(QStringLiteral("Bottom Left"), 1);
            m_snowmanCornerCombo->addItem(QStringLiteral("Bottom Right"), 2);
            layout->addWidget(m_snowmanCornerCombo);
            connect(m_snowmanCornerCombo, &QComboBox::currentIndexChanged, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig();
                }
            });
        },
        [](const SnowConfig &c, const SnowConfig &d) { return c.snowmanCorner != d.snowmanCorner; },
        [](SnowConfig &c) { c.snowmanCorner = SnowConfig{}.snowmanCorner; },
        false, true);

    m_treeScaleRow = addSliderRow(
        2, decorCard,
        QStringLiteral("Tree/Snowman Scale"),
        QString(),
        QStringLiteral("Scales the size of the corner tree and snowman decorations (0.50x\u20134.00x)."),
        QStringLiteral("size"),
        50, 400, &m_treeScaleSlider, &m_treeScaleLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.treeScale - d.treeScale) > 0.005f; },
        [](SnowConfig &c) { c.treeScale = SnowConfig{}.treeScale; },
        false, true);

    m_tintDecorAccentRow = addSwitchRow(
        2, decorCard,
        QStringLiteral("Tint tree & snowman with accent"),
        QStringLiteral("Uses the active Plasma or custom accent color; off keeps classic holiday red"),
        QStringLiteral("Blends the active accent color into the snowman scarf, mittens, hat band, and selected tree ornaments/gift."),
        QStringLiteral("accent color tint scarf red snowman tree ornament"),
        &m_tintDecorAccentCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.tintDecorWithAccent != d.tintDecorWithAccent; },
        [](SnowConfig &c) { c.tintDecorWithAccent = SnowConfig{}.tintDecorWithAccent; },
        false, true);

    addSliderRow(2, decorCard,
                 QStringLiteral("Corner Frost"),
                 QString(),
                 QStringLiteral("Adds a subtle crystalline frost vignette around the corners of your screen."),
                 QStringLiteral("vignette ice opacity"),
                 0, 80, &m_frostSlider, &m_frostLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.cornerFrostOpacity - d.cornerFrostOpacity) > 0.005f; },
                 [](SnowConfig &c) { c.cornerFrostOpacity = SnowConfig{}.cornerFrostOpacity; });

    addSliderRow(2, decorCard,
                 QStringLiteral("Overlay Brightness"),
                 QString(),
                 QStringLiteral("Adjusts overall opacity and glow intensity of the entire snow and lights overlay."),
                 QStringLiteral("dim opacity"),
                 30, 100, &m_brightnessSlider, &m_brightnessLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.overlayBrightness - d.overlayBrightness) > 0.005f; },
                 [](SnowConfig &c) { c.overlayBrightness = SnowConfig{}.overlayBrightness; },
                 true);

    QVBoxLayout *lightsCard = makeSection(catDecorLights, QStringLiteral("Christmas Lights"));
    addSettingRow(2, lightsCard,
                  QStringLiteral("Edges"),
                  QString(),
                  QStringLiteral("Toggle festive string lights independently along the Top, Bottom, Left, and Right edges of the screen."),
                  QStringLiteral("top bottom left right border"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      auto *segFrame = new QFrame(row);
                      segFrame->setObjectName(QStringLiteral("segGroup"));
                      auto *segLayout = new QHBoxLayout(segFrame);
                      segLayout->setContentsMargins(2, 2, 2, 2);
                      segLayout->setSpacing(2);

                      auto makeSegPill = [&](const QString &label, QPushButton **outBtn) {
                          auto *btn = new QPushButton(label, segFrame);
                          btn->setObjectName(QStringLiteral("segPill"));
                          btn->setCheckable(true);
                          btn->setAutoDefault(false);
                          btn->setDefault(false);
                          btn->setFixedWidth(64);
                          btn->setCursor(Qt::PointingHandCursor);
                          segLayout->addWidget(btn);
                          connect(btn, &QPushButton::toggled, this, [this]() {
                              if (!m_updatingUi) {
                                  emitUpdatedConfig();
                              }
                          });
                          *outBtn = btn;
                      };

                      makeSegPill(QStringLiteral("Top"), &m_lightsTopCheck);
                      makeSegPill(QStringLiteral("Bottom"), &m_lightsBottomCheck);
                      makeSegPill(QStringLiteral("Left"), &m_lightsLeftCheck);
                      makeSegPill(QStringLiteral("Right"), &m_lightsRightCheck);
                      layout->addWidget(segFrame);
                  },
                  [](const SnowConfig &c, const SnowConfig &d) {
                      return c.lightsTop != d.lightsTop || c.lightsBottom != d.lightsBottom ||
                             c.lightsLeft != d.lightsLeft || c.lightsRight != d.lightsRight;
                  },
                  [](SnowConfig &c) {
                      const SnowConfig d{};
                      c.lightsTop = d.lightsTop;
                      c.lightsBottom = d.lightsBottom;
                      c.lightsLeft = d.lightsLeft;
                      c.lightsRight = d.lightsRight;
                  });

    addSwitchRow(
        2, lightsCard,
        QStringLiteral("Active Window Top Edge"),
        QStringLiteral("Drapes glowing lights across the focused window's exposed top edge"),
        QStringLiteral("Draws festive lights along the top edge of your active window, automatically clipping around overlapping windows."),
        QStringLiteral("active window top edge lights focus"),
        &m_lightsActiveWindowCheck,
        [](const SnowConfig &c, const SnowConfig &d) {
            return c.activeWindowLightsEnabled != d.activeWindowLightsEnabled;
        },
        [](SnowConfig &c) {
            c.activeWindowLightsEnabled = SnowConfig{}.activeWindowLightsEnabled;
        });

    m_lightsThemeRow = addSettingRow(
        2, lightsCard,
        QStringLiteral("Theme & Motion"),
        QString(),
        QStringLiteral("Pick a bulb color palette (including live KDE Plasma accent sync) and animation style."),
        QStringLiteral("classic warm white ice blue candy cane kde accent pattern twinkle chase wave steady glow"),
        [this](QWidget *row, QHBoxLayout *layout) {
            m_lightsThemeCombo = new SelectionComboBox(row);
            m_lightsThemeCombo->setMinimumWidth(145);
            m_lightsThemeCombo->addItem(QStringLiteral("Classic Colors"), 0);
            m_lightsThemeCombo->addItem(QStringLiteral("Warm White"), 1);
            m_lightsThemeCombo->addItem(QStringLiteral("Ice Blue & Silver"), 2);
            m_lightsThemeCombo->addItem(QStringLiteral("Candy Cane"), 3);
            m_lightsThemeCombo->addItem(QStringLiteral("Accent Color"), 4);

            m_lightsPatternCombo = new SelectionComboBox(row);
            m_lightsPatternCombo->setMinimumWidth(130);
            m_lightsPatternCombo->addItem(QStringLiteral("Twinkle"), 0);
            m_lightsPatternCombo->addItem(QStringLiteral("Chase Wave"), 1);
            m_lightsPatternCombo->addItem(QStringLiteral("Steady Glow"), 2);
            m_lightsPatternCombo->addItem(QStringLiteral("Audio Pulse"), 3);

            layout->addWidget(m_lightsThemeCombo);
            layout->addWidget(m_lightsPatternCombo);
            for (QComboBox *combo : {m_lightsThemeCombo, m_lightsPatternCombo}) {
                connect(combo, &QComboBox::currentIndexChanged, this, [this]() {
                    if (!m_updatingUi) {
                        emitUpdatedConfig();
                    }
                });
            }
        },
        [](const SnowConfig &c, const SnowConfig &d) {
            return c.lightsTheme != d.lightsTheme || c.lightsPattern != d.lightsPattern;
        },
        [](SnowConfig &c) {
            const SnowConfig d{};
            c.lightsTheme = d.lightsTheme;
            c.lightsPattern = d.lightsPattern;
        },
        false, true);

    m_lightsScaleRow = addSliderRow(
        2, lightsCard,
        QStringLiteral("Lights Size"),
        QString(),
        QStringLiteral("Scales the bulb and wire size for all active screen-edge light strands (0.50x\u20132.00x)."),
        QStringLiteral("bulb scale"),
        50, 200, &m_lightsScaleSlider, &m_lightsScaleLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.lightsScale - d.lightsScale) > 0.005f; },
        [](SnowConfig &c) { c.lightsScale = SnowConfig{}.lightsScale; },
        false, true);

    m_twinkleRow = addSliderRow(
        2, lightsCard,
        QStringLiteral("Twinkle Speed"),
        QString(),
        QStringLiteral("Controls how fast bulbs twinkle or chase along the light strand."),
        QStringLiteral("blink rate"),
        2, 80, &m_twinkleSlider, &m_twinkleLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.twinkleSpeed - d.twinkleSpeed) > 0.05f; },
        [](SnowConfig &c) { c.twinkleSpeed = SnowConfig{}.twinkleSpeed; },
        false, true);

    m_lightsWindRow = addSwitchRow(
        2, lightsCard,
        QStringLiteral("Lights sway in wind"),
        QString(),
        QStringLiteral("Gently sways the hanging light strand and swings individual bulbs in wind gusts."),
        QStringLiteral("wind sway swing bulbs string lights"),
        &m_lightsWindCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.lightsWindEnabled != d.lightsWindEnabled; },
        [](SnowConfig &c) { c.lightsWindEnabled = SnowConfig{}.lightsWindEnabled; },
        false, true);

    m_audioReactiveRow = addSwitchRow(
        2, lightsCard,
        QStringLiteral("Audio-Reactive Lights (PipeWire)"),
        QStringLiteral("Pulses bulb brightness and halo bloom to desktop audio output"),
        QStringLiteral("Captures desktop audio output via PipeWire when lights are active; zero background overhead when disabled."),
        QStringLiteral("audio music pipewire bass pulse reactive lights"),
        &m_audioReactiveCheck,
        [](const SnowConfig &c, const SnowConfig &d) {
            return c.audioReactiveLightsEnabled != d.audioReactiveLightsEnabled;
        },
        [](SnowConfig &c) {
            c.audioReactiveLightsEnabled = SnowConfig{}.audioReactiveLightsEnabled;
        },
        false, true);
#if !LINUX_SNOW_HAS_PIPEWIRE
    m_audioReactiveCheck->setEnabled(false);
    m_audioReactiveCheck->setToolTip(
        QStringLiteral("PipeWire development libraries were not present at build time."));
#endif

    m_audioSensitivityRow = addSliderRow(
        2, lightsCard,
        QStringLiteral("Audio Sensitivity"),
        QString(),
        QStringLiteral("Adjusts how strongly bulb brightness and bloom react to music and bass (0.25x\u20132.50x)."),
        QStringLiteral("audio sensitivity gain music bass pulse"),
        25, 250, &m_audioSensitivitySlider, &m_audioSensitivityLabel,
        [](const SnowConfig &c, const SnowConfig &d) {
            return std::abs(c.audioReactiveSensitivity - d.audioReactiveSensitivity) > 0.005f;
        },
        [](SnowConfig &c) {
            c.audioReactiveSensitivity = SnowConfig{}.audioReactiveSensitivity;
        },
        true, true);
    catDecorLights->addStretch(1);
}
