#include "../SettingsDialog.h"

#include <QVBoxLayout>
#include <cmath>

void SettingsDialog::buildPilingIciclesPage(QVBoxLayout *catPilingIcicles)
{
    QVBoxLayout *pilingCard = makeSection(catPilingIcicles, QStringLiteral("Snow Piling & Melting"));
    addSliderRow(1, pilingCard,
                 QStringLiteral("Max Depth"),
                 QString(),
                 QStringLiteral("Maximum height in pixels that snow piles can reach on the taskbar and window tops (0 disables piling)."),
                 QStringLiteral("accumulation height pile limit"),
                 0, 120, &m_accumLimitSlider, &m_accumLimitLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.accumulationHeightLimit - d.accumulationHeightLimit) > 0.5f; },
                 [](SnowConfig &c) { c.accumulationHeightLimit = SnowConfig{}.accumulationHeightLimit; });

    m_accumulationGainRow = addSliderRow(
        1, pilingCard,
        QStringLiteral("Snow pile amount"),
        QStringLiteral("Heavier or lighter flakes: scales how much snow each flake adds to piles (0.35x\u20132.50x)"),
        QStringLiteral("Scales the deposit gain of every falling flake. Higher values make heavier flakes that build piles faster; lower values make lighter flakes that build piles more slowly."),
        QStringLiteral("accumulation gain deposit multiplier heavier lighter flakes pile amount"),
        35, 250, &m_accumulationGainSlider, &m_accumulationGainLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.accumulationGain - d.accumulationGain) > 0.005f; },
        [](SnowConfig &c) { c.accumulationGain = SnowConfig{}.accumulationGain; },
        false, true);

    addSwitchRow(1, pilingCard,
                 QStringLiteral("Remember snow between restarts"),
                 QStringLiteral("Restore accumulated snow when Linux Snow starts again"),
                 QStringLiteral("Saves accumulated snow and snowpiles to disk when Linux Snow exits or periodically, and restores them on the next start."),
                 QStringLiteral("persist accumulation save restore restart snow state"),
                 &m_persistAccumulationCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.persistAccumulation != d.persistAccumulation; },
                 [](SnowConfig &c) { c.persistAccumulation = SnowConfig{}.persistAccumulation; },
                 false, true);

    m_windowSnowRow = addSwitchRow(
        1, pilingCard,
        QStringLiteral("Window snow"),
        QStringLiteral("Accumulate snow on open windows (taskbar snow remains active when off)"),
        QStringLiteral("Allows snow to accumulate along the top titlebar edge of open windows via the KWin bridge."),
        QStringLiteral("top edge titlebar"),
        &m_windowSnowCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.windowSnowEnabled != d.windowSnowEnabled; },
        [](SnowConfig &c) { c.windowSnowEnabled = SnowConfig{}.windowSnowEnabled; },
        false, true);

    m_windowShakeRow = addSwitchRow(
        1, pilingCard,
        QStringLiteral("Shake avalanche"),
        QStringLiteral("Rapidly shaking a window slides snow off its top edge"),
        QStringLiteral("Rapidly shaking an open window side-to-side slides accumulated snow off its top edge."),
        QStringLiteral("slide clear"),
        &m_windowShakeCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.windowShakeAvalanche != d.windowShakeAvalanche; },
        [](SnowConfig &c) { c.windowShakeAvalanche = SnowConfig{}.windowShakeAvalanche; },
        false, true);

    m_windowSnowBoostRow = addSliderRow(
        1, pilingCard,
        QStringLiteral("Window pile amount"),
        QString(),
        QStringLiteral("Multiplier for how much snow accumulates on window tops (0.50x\u20133.00x)."),
        QStringLiteral("window snow pile amount boost multiplier"),
        50, 300, &m_windowSnowBoostSlider, &m_windowSnowBoostLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.windowSnowBoost - d.windowSnowBoost) > 0.005f; },
        [](SnowConfig &c) { c.windowSnowBoost = SnowConfig{}.windowSnowBoost; },
        false, true);

    m_windowPileHeightLimitRow = addSliderRow(
        1, pilingCard,
        QStringLiteral("Window pile limit"),
        QStringLiteral("Cap window-top snow height in pixels (0 = Follow Max Depth)"),
        QStringLiteral("Maximum height in pixels that snow can accumulate on open window tops (0\u2013120px). Set to 0 to follow Max Depth."),
        QStringLiteral("window pile height limit cap follow max depth"),
        0, 120, &m_windowPileHeightLimitSlider, &m_windowPileHeightLimitLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.windowPileHeightLimit - d.windowPileHeightLimit) > 0.5f; },
        [](SnowConfig &c) { c.windowPileHeightLimit = SnowConfig{}.windowPileHeightLimit; },
        false, true);


    m_windowMeltScaleRow = addSliderRow(
        1, pilingCard,
        QStringLiteral("Window melt speed"),
        QString(),
        QStringLiteral("Scales how quickly snow melts from the tops of open windows (0.30x\u20131.00x)."),
        QStringLiteral("window snow melt speed rate thaw scale"),
        30, 100, &m_windowMeltScaleSlider, &m_windowMeltScaleLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.windowMeltScale - d.windowMeltScale) > 0.005f; },
        [](SnowConfig &c) { c.windowMeltScale = SnowConfig{}.windowMeltScale; },
        false, true);


    m_windowGustRetentionRow = addSliderRow(
        1, pilingCard,
        QStringLiteral("Window gust retention"),
        QString(),
        QStringLiteral("Percentage of window-top snow that survives wind gusts (0\u2013100%). 100% keeps window snow through gusts; lower values let gusts blow it down to the taskbar."),
        QStringLiteral("window snow gust retention blow off wind erosion survive"),
        0, 100, &m_windowGustRetentionSlider, &m_windowGustRetentionLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.windowGustRetention - d.windowGustRetention) > 0.005f; },
        [](SnowConfig &c) { c.windowGustRetention = SnowConfig{}.windowGustRetention; },
        false, true);


    m_windowSlideEnabledRow = addSwitchRow(
        1, pilingCard,
        QStringLiteral("Slide off when overfull"),
        QStringLiteral("Heavy window-top snow slides off as falling snow clumps"),
        QStringLiteral("Converts excess snow on overfull window tops into visible falling clumps that land on surfaces below."),
        QStringLiteral("window slide clump fall off overfull avalanche"),
        &m_windowSlideCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.windowSlideEnabled != d.windowSlideEnabled; },
        [](SnowConfig &c) { c.windowSlideEnabled = SnowConfig{}.windowSlideEnabled; },
        false, true);


    m_windowSlideScaleRow = addSliderRow(
        1, pilingCard,
        QStringLiteral("Clump size"),
        QString(),
        QStringLiteral("Controls the size of snow clumps that slide off overfull windows (0.50x\u20132.00x)."),
        QStringLiteral("window slide clump size scale"),
        50, 200, &m_windowSlideScaleSlider, &m_windowSlideScaleLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.windowSlideScale - d.windowSlideScale) > 0.005f; },
        [](SnowConfig &c) { c.windowSlideScale = SnowConfig{}.windowSlideScale; },
        false, true);


    addSliderRow(1, pilingCard,
                 QStringLiteral("Melt Speed"),
                 QString(),
                 QStringLiteral("Base rate in pixels per second at which accumulated snow gradually melts away."),
                 QStringLiteral("rate thaw"),
                 0, 10000, &m_meltRateSlider, &m_meltRateLabel,
                 [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.meltRate - d.meltRate) > 0.0005f; },
                 [](SnowConfig &c) { c.meltRate = SnowConfig{}.meltRate; });

    addSwitchRow(1, pilingCard,
                 QStringLiteral("Match fall rate"),
                 QStringLiteral("Keeps the same pile height even when you lower snowflake count or speed"),
                 QStringLiteral("Automatically scales melt speed with snowflake count and fall speed so pile height stays consistent."),
                 QStringLiteral("link melt pile height"),
                 &m_linkMeltCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.linkMeltToFallRate != d.linkMeltToFallRate; },
                 [](SnowConfig &c) { c.linkMeltToFallRate = SnowConfig{}.linkMeltToFallRate; });

    addSwitchRow(1, pilingCard,
                 QStringLiteral("Auto-snap taskbar"),
                 QString(),
                 QStringLiteral("Automatically detects your Plasma panel height so snow settles cleanly on top of the taskbar."),
                 QStringLiteral("panel detect bottom"),
                 &m_autoTaskbarCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.autoDetectTaskbar != d.autoDetectTaskbar; },
                 [](SnowConfig &c) { c.autoDetectTaskbar = SnowConfig{}.autoDetectTaskbar; });

    m_taskbarOffsetRow = addSliderRow(
        1, pilingCard,
        QStringLiteral("Taskbar Height"),
        QStringLiteral("Manual offset when Auto-snap taskbar is disabled"),
        QStringLiteral("Manual bottom offset in pixels used when Auto-snap taskbar is turned off."),
        QStringLiteral("panel offset"),
        0, 200, &m_taskbarOffsetSlider, &m_taskbarOffsetLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return c.taskbarOffset != d.taskbarOffset; },
        [](SnowConfig &c) { c.taskbarOffset = SnowConfig{}.taskbarOffset; },
        true, true);

    QVBoxLayout *iciclesCard = makeSection(catPilingIcicles, QStringLiteral("Icicles"));
    addSwitchRow(1, iciclesCard,
                 QStringLiteral("Enable icicles"),
                 QString(),
                 QStringLiteral("Grows translucent animated icicles along screen and window edges."),
                 QStringLiteral("ice"),
                 &m_iciclesCheck,
                 [](const SnowConfig &c, const SnowConfig &d) { return c.iciclesEnabled != d.iciclesEnabled; },
                 [](SnowConfig &c) { c.iciclesEnabled = SnowConfig{}.iciclesEnabled; });

    m_topIciclesRow = addSwitchRow(
        1, iciclesCard,
        QStringLiteral("Top edge"),
        QStringLiteral("Grow icicles along top of screen"),
        QStringLiteral("Grows a row of icicles hanging from the top edge of your monitor."),
        QStringLiteral("monitor ceiling"),
        &m_topIciclesCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.topIciclesEnabled != d.topIciclesEnabled; },
        [](SnowConfig &c) { c.topIciclesEnabled = SnowConfig{}.topIciclesEnabled; },
        false, true);

    m_windowIciclesRow = addSwitchRow(
        1, iciclesCard,
        QStringLiteral("Windows"),
        QStringLiteral("Grow icicles along bottom of open windows"),
        QStringLiteral("Grows icicles along the bottom border of open desktop windows."),
        QStringLiteral("bottom border"),
        &m_windowIciclesCheck,
        [](const SnowConfig &c, const SnowConfig &d) { return c.windowIciclesEnabled != d.windowIciclesEnabled; },
        [](SnowConfig &c) { c.windowIciclesEnabled = SnowConfig{}.windowIciclesEnabled; },
        false, true);

    m_icicleScaleRow = addSliderRow(
        1, iciclesCard,
        QStringLiteral("Icicle Size"),
        QString(),
        QStringLiteral("Scales the maximum length and thickness of hanging icicles (0.50x\u20132.20x)."),
        QStringLiteral("scale length"),
        50, 220, &m_icicleScaleSlider, &m_icicleScaleLabel,
        [](const SnowConfig &c, const SnowConfig &d) { return std::abs(c.icicleScale - d.icicleScale) > 0.005f; },
        [](SnowConfig &c) { c.icicleScale = SnowConfig{}.icicleScale; },
        true, true);
    catPilingIcicles->addStretch(1);
}
