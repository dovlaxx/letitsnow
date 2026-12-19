#include "../SettingsDialog.h"
#include "SettingsWidgets.h"

#include <QHBoxLayout>
#include <QPushButton>
#include <QVBoxLayout>
#include <cmath>

using namespace LinuxSnowUi;

void SettingsDialog::buildSleighGiftsPage(QVBoxLayout *catSleighGifts)
{
    QVBoxLayout *sleighCard = makeSection(catSleighGifts, QStringLiteral("Santa's Sleigh"));
    addSettingRow(3, sleighCard,
                  QStringLiteral("Flying reindeer"),
                  QString(),
                  QStringLiteral("Periodically flies Santa's animated sleigh and reindeer team across the upper screen."),
                  QStringLiteral("santa sleigh fly now"),
                  [this](QWidget *row, QHBoxLayout *layout) {
                      m_flyReindeerBtn = new QPushButton(QStringLiteral("Fly Now"), row);
                      m_flyReindeerBtn->setFixedWidth(108);
                      m_flyReindeerBtn->setToolTip(QStringLiteral("Launch Santa's sleigh across the screen immediately."));
                      m_reindeerCheck = new BreezeSwitch(row);
                      m_reindeerCheck->setAccessibleName(QStringLiteral("Flying reindeer"));
                      layout->addWidget(m_flyReindeerBtn);
                      layout->addWidget(m_reindeerCheck);
                      connect(m_flyReindeerBtn, &QPushButton::clicked,
                              this, &SettingsDialog::triggerReindeerRequested);
                      connect(m_reindeerCheck, &QCheckBox::toggled, this, [this]() {
                          if (!m_updatingUi) {
                              emitUpdatedConfig();
                          }
                      });
                  },
                  [](const SnowConfig &c, const SnowConfig &d) { return c.reindeerEnabled != d.reindeerEnabled; },
                  [](SnowConfig &c) { c.reindeerEnabled = SnowConfig{}.reindeerEnabled; });

    m_sleighIntervalRow = addSliderRow(
        3, sleighCard,
        QStringLiteral("Sleigh Every"),
        QString(),
        QStringLiteral("Time interval in seconds between scheduled sleigh passes (10s\u2013300s)."),
        QStringLiteral("interval seconds frequency"),
        10, 300, &m_reindeerIntervalSlider, &m_reindeerIntervalLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.reindeerIntervalSec - d.reindeerIntervalSec) > 0.5f; },
        [](SnowConfig &c) { c.reindeerIntervalSec = SnowConfig{}.reindeerIntervalSec; },
        false, true);

    m_sleighScaleRow = addSliderRow(
        3, sleighCard,
        QStringLiteral("Sleigh Size"),
        QString(),
        QStringLiteral("Scales the size of Santa's sleigh and reindeer team (0.50x\u20134.00x)."),
        QStringLiteral("scale"),
        50, 400, &m_sleighScaleSlider, &m_sleighScaleLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.sleighScale - d.sleighScale) > 0.005f; },
        [](SnowConfig &c) { c.sleighScale = SnowConfig{}.sleighScale; },
        false, true);

    m_giftDropRow = addSwitchRow(
        3, sleighCard,
        QStringLiteral("Drop sleigh gifts"),
        QString(),
        QStringLiteral("Parachutes wrapped holiday gifts down from the sleigh as it flies across the screen."),
        QStringLiteral("presents parachute"),
        &m_giftDropCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.sleighGiftDropEnabled != d.sleighGiftDropEnabled; },
        [](SnowConfig &c) { c.sleighGiftDropEnabled = SnowConfig{}.sleighGiftDropEnabled; },
        true, true);

    QVBoxLayout *giftsCard = makeSection(catSleighGifts, QStringLiteral("Gift Drops"));
    m_giftClickRow = addSwitchRow(
        3, giftsCard,
        QStringLiteral("Click gifts to open"),
        QStringLiteral("Click a falling or landed gift to open it. Turn off to let clicks pass through gifts"),
        QStringLiteral("Lets you click falling or landed gifts to pop them open; turn off to keep clicks 100% pass-through."),
        QStringLiteral("interactive pass through"),
        &m_giftClickCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.giftClickEnabled != d.giftClickEnabled; },
        [](SnowConfig &c) { c.giftClickEnabled = SnowConfig{}.giftClickEnabled; });

    m_giftMaxCountRow = addSliderRow(
        3, giftsCard,
        QStringLiteral("Max Gifts/Pass"),
        QString(),
        QStringLiteral("Maximum number of gift boxes dropped during a single sleigh flyby (1\u20138)."),
        QStringLiteral("count"),
        1, 8, &m_giftMaxCountSlider, &m_giftMaxCountLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return c.giftMaxCount != d.giftMaxCount; },
        [](SnowConfig &c) { c.giftMaxCount = SnowConfig{}.giftMaxCount; });

    m_giftScaleRow = addSliderRow(
        3, giftsCard,
        QStringLiteral("Gift Size"),
        QString(),
        QStringLiteral("Scales the size of parachuting and landed gift boxes (0.50x\u20132.50x)."),
        QStringLiteral("scale"),
        50, 250, &m_giftScaleSlider, &m_giftScaleLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.giftScale - d.giftScale) > 0.005f; },
        [](SnowConfig &c) { c.giftScale = SnowConfig{}.giftScale; });

    m_giftFallSpeedRow = addSliderRow(
        3, giftsCard,
        QStringLiteral("Gift Speed"),
        QString(),
        QStringLiteral("Controls how quickly parachuting gifts descend toward the taskbar or windows."),
        QStringLiteral("fall parachute"),
        40, 220, &m_giftFallSpeedSlider, &m_giftFallSpeedLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.giftFallSpeed - d.giftFallSpeed) > 0.005f; },
        [](SnowConfig &c) { c.giftFallSpeed = SnowConfig{}.giftFallSpeed; },
        true);

    m_armSnowballBtn = new QPushButton(QStringLiteral("Arm Now"), this);
    m_armSnowballBtn->setAutoDefault(false);
    m_armSnowballBtn->setDefault(false);
    m_armSnowballBtn->setToolTip(QStringLiteral("Arm snowball throwing right now (right-click anywhere on screen to disarm)."));
    connect(m_armSnowballBtn, &QPushButton::clicked, this, &SettingsDialog::armSnowballRequested);

    QVBoxLayout *snowballCard = makeSection(catSleighGifts, QStringLiteral("Snowball"), m_armSnowballBtn);
    addSwitchRow(
        3, snowballCard,
        QStringLiteral("Throw snowballs"),
        QStringLiteral("Arm slingshot snowball throwing from the tray menu or D-Bus action"),
        QStringLiteral("Enables armed snowball throwing via the tray toggle or D-Bus action; overlay stays click-through while disarmed."),
        QStringLiteral("snowball throw slingshot arm projectile"),
        &m_snowballCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.snowballEnabled != d.snowballEnabled; },
        [](SnowConfig &c) { c.snowballEnabled = SnowConfig{}.snowballEnabled; });

    m_snowballScaleRow = addSliderRow(
        3, snowballCard,
        QStringLiteral("Snowball size"),
        QString(),
        QStringLiteral("Scales the radius of thrown snowballs (0.50x\u20132.00x)."),
        QStringLiteral("snowball size scale radius"),
        50, 200, &m_snowballScaleSlider, &m_snowballScaleLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.snowballScale - d.snowballScale) > 0.005f; },
        [](SnowConfig &c) { c.snowballScale = SnowConfig{}.snowballScale; },
        false, true);

    m_snowballThrowSpeedRow = addSliderRow(
        3, snowballCard,
        QStringLiteral("Throw speed"),
        QString(),
        QStringLiteral("Scales the launch velocity of slingshot snowballs (0.50x\u20132.00x)."),
        QStringLiteral("snowball throw speed velocity launch"),
        50, 200, &m_snowballThrowSpeedSlider, &m_snowballThrowSpeedLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.snowballThrowSpeed - d.snowballThrowSpeed) > 0.005f; },
        [](SnowConfig &c) { c.snowballThrowSpeed = SnowConfig{}.snowballThrowSpeed; },
        false, true);

    m_snowballCooldownMsRow = addSliderRow(
        3, snowballCard,
        QStringLiteral("Cooldown"),
        QString(),
        QStringLiteral("Minimum delay between consecutive snowball throws in milliseconds (100\u20132000 ms)."),
        QStringLiteral("snowball cooldown delay milliseconds rate"),
        100, 2000, &m_snowballCooldownMsSlider, &m_snowballCooldownMsLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return c.snowballCooldownMs != d.snowballCooldownMs; },
        [](SnowConfig &c) { c.snowballCooldownMs = SnowConfig{}.snowballCooldownMs; },
        false, true);

    m_snowballArmTimeoutSecRow = addSliderRow(
        3, snowballCard,
        QStringLiteral("Auto-disarm after"),
        QString(),
        QStringLiteral("Seconds before armed snowball mode disarms automatically (5\u201360 s)."),
        QStringLiteral("snowball disarm timeout seconds auto"),
        5, 60, &m_snowballArmTimeoutSecSlider, &m_snowballArmTimeoutSecLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return c.snowballArmTimeoutSec != d.snowballArmTimeoutSec; },
        [](SnowConfig &c) { c.snowballArmTimeoutSec = SnowConfig{}.snowballArmTimeoutSec; },
        true, true);
    catSleighGifts->addStretch(1);
}
