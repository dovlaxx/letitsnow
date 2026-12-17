#include "Config.h"
#include "SettingsDialog.h"
#include "TrayController.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>
#include <cmath>

class TestLinuxSnowGui : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testPerSettingResetAndPresetLifecycle();
    void testMeltRateSliderPrecisionAndRange();
    void testGiftClickToggle();
    void testPerformanceAndAccentSettingsReset();
    void testActiveDimmingAndHealthHintUi();
    void testIdleMonitorAndActiveWindowLightsUi();
    void testTrayErrorNotificationAndRendererErrorText();
    void testSeasonalScheduleUi();
    void testDiagnosticsCopyUi();
};

namespace {

QCheckBox *findSettingSwitch(const SettingsDialog &dialog, const QString &title)
{
    for (QCheckBox *cb : dialog.findChildren<QCheckBox *>()) {
        if (cb->text() == title || cb->accessibleName() == title) {
            return cb;
        }
    }
    return nullptr;
}

} // namespace

void TestLinuxSnowGui::testPerSettingResetAndPresetLifecycle()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QByteArray oldXdg = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());

    SnowConfig defaults;
    SettingsDialog dialog(defaults);

    const QList<QToolButton *> resetButtons =
        dialog.findChildren<QToolButton *>(QStringLiteral("resetBtn"));
    QVERIFY(resetButtons.size() >= 15);
    for (QToolButton *btn : resetButtons) {
        QVERIFY2(btn->isHidden(),
                 "Reset button must be hidden when config matches defaults");
    }

    // Modify two distinct settings (across different categories) and verify both reset buttons unhide
    SnowConfig modified = defaults;
    modified.flakeDensity = 2400;
    modified.lightsTheme = 3;
    dialog.setConfig(modified);

    QList<QToolButton *> visibleResets;
    for (QToolButton *btn : resetButtons) {
        if (!btn->isHidden()) {
            visibleResets.push_back(btn);
        }
    }
    QCOMPARE(visibleResets.size(), 2);

    // Search filter exposes matching rows across all categories simultaneously
    QLineEdit *searchEdit = nullptr;
    for (QLineEdit *le : dialog.findChildren<QLineEdit *>()) {
        if (le->placeholderText().contains(QStringLiteral("Filter"), Qt::CaseInsensitive)) {
            searchEdit = le;
            break;
        }
    }
    QVERIFY(searchEdit != nullptr);
    searchEdit->setText(QStringLiteral("snowflakes"));
    QVERIFY(visibleResets.first()->isVisibleTo(&dialog));
    searchEdit->clear();

    // Click the first reset button (Snowflakes) -> restores flakeDensity, keeps lightsTheme
    QSignalSpy cfgSpy(&dialog, &SettingsDialog::configChanged);
    visibleResets.first()->click();
    QCOMPARE(cfgSpy.count(), 1);
    const SnowConfig afterSingleReset = cfgSpy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(afterSingleReset.flakeDensity, defaults.flakeDensity);
    QCOMPARE(afterSingleReset.lightsTheme, 3);

    int remainingActive = 0;
    for (QToolButton *btn : resetButtons) {
        if (!btn->isHidden()) {
            ++remainingActive;
        }
    }
    QCOMPARE(remainingActive, 1);

    // Verify Delete Preset button tracks disk custom presets
    QPushButton *deleteBtn = nullptr;
    for (QPushButton *pb : dialog.findChildren<QPushButton *>()) {
        if (pb->text() == QStringLiteral("Delete Preset...")) {
            deleteBtn = pb;
            break;
        }
    }
    QVERIFY(deleteBtn != nullptr);
    QVERIFY(!deleteBtn->isEnabled());

    QVERIFY(SnowConfig::saveCustomPreset(QStringLiteral("TestWinter"), afterSingleReset));
    dialog.setConfig(afterSingleReset);
    QVERIFY(deleteBtn->isEnabled());

    TrayController tray;
    tray.reloadCustomPresets();
    QVERIFY(SnowConfig::deleteCustomPreset(QStringLiteral("TestWinter")));
    dialog.setConfig(afterSingleReset);
    QVERIFY(!deleteBtn->isEnabled());

    if (oldXdg.isEmpty()) {
        qunsetenv("XDG_CONFIG_HOME");
    } else {
        qputenv("XDG_CONFIG_HOME", oldXdg);
    }
}

void TestLinuxSnowGui::testMeltRateSliderPrecisionAndRange()
{
    SnowConfig defaults;
    SettingsDialog dialog(defaults);
    QSignalSpy spy(&dialog, &SettingsDialog::configChanged);

    QCheckBox *shakeCheck = findSettingSwitch(dialog, QStringLiteral("Shake avalanche"));
    QVERIFY(shakeCheck != nullptr);

    // Toggling an unrelated setting rebuilds the full config from widgets; the default
    // meltRate (0.045) must not be quantized to the slider step.
    shakeCheck->setChecked(!shakeCheck->isChecked());
    QCOMPARE(spy.count(), 1);
    SnowConfig emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QVERIFY2(std::abs(emitted.meltRate - defaults.meltRate) < 1e-6f,
             "Editing another setting must not alter the default melt rate");
    QCOMPARE(emitted.windowShakeAvalanche, !defaults.windowShakeAvalanche);

    // Values above the old 5.0 slider cap must survive a round-trip (clamp allows up to 10.0).
    SnowConfig highMelt = defaults;
    highMelt.meltRate = 7.5f;
    highMelt.windowShakeAvalanche = true;
    dialog.setConfig(highMelt);
    shakeCheck->setChecked(!shakeCheck->isChecked());
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QVERIFY(std::abs(emitted.meltRate - 7.5f) < 1e-4f);
}

void TestLinuxSnowGui::testGiftClickToggle()
{
    SnowConfig defaults;
    SettingsDialog dialog(defaults);
    QCheckBox *giftClickCheck = findSettingSwitch(dialog, QStringLiteral("Click gifts to open"));
    QVERIFY(giftClickCheck != nullptr);
    QVERIFY(giftClickCheck->isChecked());
    QVERIFY(giftClickCheck->isEnabled());

    QSignalSpy spy(&dialog, &SettingsDialog::configChanged);
    // Click near the right edge of the pill switch to ensure the full 38x22 track is clickable
    const QSize swSize = giftClickCheck->sizeHint();
    giftClickCheck->resize(swSize);
    QTest::mouseClick(giftClickCheck, Qt::LeftButton, Qt::NoModifier,
                      QPoint(swSize.width() - 4, swSize.height() / 2));
    QCOMPARE(spy.count(), 1);
    const SnowConfig emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QVERIFY(!emitted.giftClickEnabled);
    QVERIFY(emitted.sleighGiftDropEnabled);

    SnowConfig noGifts = defaults;
    noGifts.reindeerEnabled = false;
    dialog.setConfig(noGifts);
    QVERIFY(!giftClickCheck->isEnabled());

    SnowConfig disabled = defaults;
    disabled.giftClickEnabled = false;
    dialog.setConfig(disabled);
    QVERIFY(!giftClickCheck->isChecked());

    // Help '?' badges must keep normal cursor shape (no WhatsThisCursor)
    const QList<QLabel *> badges = dialog.findChildren<QLabel *>(QStringLiteral("infoBadge"));
    QVERIFY(!badges.isEmpty());
    for (QLabel *badge : badges) {
        QVERIFY(badge->cursor().shape() != Qt::WhatsThisCursor);
    }
}

void TestLinuxSnowGui::testPerformanceAndAccentSettingsReset()
{
    SnowConfig defaults;
    SnowConfig modified = defaults;
    modified.vsyncEnabled = false;
    modified.perfDebugEnabled = true;
    modified.accentColorSync = false;
    modified.customAccentColor = QStringLiteral("#ff5500");

    SettingsDialog dialog(modified);
    QCheckBox *vsyncCheck = findSettingSwitch(dialog, QStringLiteral("VSync (Sync to display refresh)"));
    QCheckBox *perfCheck = findSettingSwitch(dialog, QStringLiteral("Performance diagnostics"));
    QCheckBox *accentSyncCheck = findSettingSwitch(dialog, QStringLiteral("Plasma accent color"));
    QVERIFY(vsyncCheck != nullptr);
    QVERIFY(perfCheck != nullptr);
    QVERIFY(accentSyncCheck != nullptr);
    QVERIFY(!vsyncCheck->isChecked());
    QVERIFY(perfCheck->isChecked());
    QVERIFY(!accentSyncCheck->isChecked());

    QPushButton *customAccentBtn = nullptr;
    for (QPushButton *pb : dialog.findChildren<QPushButton *>()) {
        if (pb->text().contains(QStringLiteral("#FF5500"))) {
            customAccentBtn = pb;
            break;
        }
    }
    QVERIFY(customAccentBtn != nullptr);
    QVERIFY(customAccentBtn->isEnabled());

    QSignalSpy spy(&dialog, &SettingsDialog::configChanged);
    vsyncCheck->setChecked(true);
    perfCheck->setChecked(false);
    accentSyncCheck->setChecked(true);
    QCOMPARE(spy.count(), 3);
    const SnowConfig afterToggles = spy.last().at(0).value<SnowConfig>();
    QCOMPARE(afterToggles.vsyncEnabled, true);
    QCOMPARE(afterToggles.perfDebugEnabled, false);
    QCOMPARE(afterToggles.accentColorSync, true);

    spy.clear();
    dialog.setConfig(modified);
    QPushButton *resetAllBtn = nullptr;
    for (QPushButton *pb : dialog.findChildren<QPushButton *>()) {
        if (pb->text().startsWith(QStringLiteral("Reset Defaults"))) {
            resetAllBtn = pb;
            break;
        }
    }
    QVERIFY(resetAllBtn != nullptr);
    QVERIFY(resetAllBtn->isEnabled());
    resetAllBtn->click();
    QCOMPARE(spy.count(), 1);
    const SnowConfig afterReset = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(afterReset.vsyncEnabled, defaults.vsyncEnabled);
    QCOMPARE(afterReset.perfDebugEnabled, defaults.perfDebugEnabled);
    QCOMPARE(afterReset.accentColorSync, defaults.accentColorSync);
    QCOMPARE(afterReset.customAccentColor, defaults.customAccentColor);
}

void TestLinuxSnowGui::testActiveDimmingAndHealthHintUi()
{
    SnowConfig cfg;
    cfg.vsyncEnabled = false;
    cfg.maxFps = 144;
    SettingsDialog dialog(cfg);

    QCheckBox *dimCheck = findSettingSwitch(dialog, QStringLiteral("Dim over focused coding/terminal apps"));
    QVERIFY(dimCheck != nullptr);
    QVERIFY(!dimCheck->isChecked());

    QSignalSpy spy(&dialog, &SettingsDialog::configChanged);
    dimCheck->setChecked(true);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.last().at(0).value<SnowConfig>().activeWindowDimmingEnabled, true);

    dialog.setPerfHealthHint(true, QStringLiteral("eDP-1: FPS cap (144) exceeds 60 Hz"), 60);
    QPushButton *matchBtn = nullptr;
    QPushButton *vsyncBtn = nullptr;
    for (QPushButton *pb : dialog.findChildren<QPushButton *>()) {
        if (pb->text().startsWith(QStringLiteral("Match Display"))) {
            matchBtn = pb;
        } else if (pb->text() == QStringLiteral("Enable VSync")) {
            vsyncBtn = pb;
        }
    }
    QVERIFY(matchBtn != nullptr);
    QVERIFY(vsyncBtn != nullptr);
    QVERIFY(!matchBtn->isHidden());

    matchBtn->click();
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.last().at(0).value<SnowConfig>().maxFps, 60);

    vsyncBtn->click();
    QCOMPARE(spy.count(), 3);
    QCOMPARE(spy.last().at(0).value<SnowConfig>().vsyncEnabled, true);
}

void TestLinuxSnowGui::testIdleMonitorAndActiveWindowLightsUi()
{
    SnowConfig defaults;
    SnowConfig cfg = defaults;
    cfg.pauseOnScreenLock = false;
    cfg.idleThrottleEnabled = false;
    cfg.idleTimeoutSec = 300;
    cfg.idleFpsCap = 15;
    cfg.activeWindowLightsEnabled = true;

    SettingsDialog dialog(cfg);
    QCheckBox *lockCheck = findSettingSwitch(dialog, QStringLiteral("Pause on screen lock"));
    QCheckBox *idleCheck = findSettingSwitch(dialog, QStringLiteral("Throttle when idle"));
    QCheckBox *actLightsCheck = findSettingSwitch(dialog, QStringLiteral("Active Window Top Edge"));
    QVERIFY(lockCheck != nullptr);
    QVERIFY(idleCheck != nullptr);
    QVERIFY(actLightsCheck != nullptr);
    QVERIFY(!lockCheck->isChecked());
    QVERIFY(!idleCheck->isChecked());
    QVERIFY(actLightsCheck->isChecked());

    QSignalSpy spy(&dialog, &SettingsDialog::configChanged);
    idleCheck->setChecked(true);
    QCOMPARE(spy.count(), 1);
    const SnowConfig updated = spy.last().at(0).value<SnowConfig>();
    QCOMPARE(updated.idleThrottleEnabled, true);
    QCOMPARE(updated.idleTimeoutSec, 300);
    QCOMPARE(updated.idleFpsCap, 15);
    QCOMPARE(updated.activeWindowLightsEnabled, true);

    QPushButton *resetAllBtn = nullptr;
    for (QPushButton *pb : dialog.findChildren<QPushButton *>()) {
        if (pb->text().startsWith(QStringLiteral("Reset Defaults"))) {
            resetAllBtn = pb;
            break;
        }
    }
    QVERIFY(resetAllBtn != nullptr);
    resetAllBtn->click();
    const SnowConfig afterReset = spy.last().at(0).value<SnowConfig>();
    QCOMPARE(afterReset.pauseOnScreenLock, defaults.pauseOnScreenLock);
    QCOMPARE(afterReset.idleThrottleEnabled, defaults.idleThrottleEnabled);
    QCOMPARE(afterReset.idleTimeoutSec, defaults.idleTimeoutSec);
    QCOMPARE(afterReset.idleFpsCap, defaults.idleFpsCap);
    QCOMPARE(afterReset.activeWindowLightsEnabled, defaults.activeWindowLightsEnabled);
    QCOMPARE(afterReset.monitorOverrides, defaults.monitorOverrides);

    // Audio-reactive lights UI & Audio Pulse pattern (3)
    SnowConfig audioCfg = defaults;
    audioCfg.lightsPattern = 3;
    audioCfg.audioReactiveLightsEnabled = (LINUX_SNOW_HAS_PIPEWIRE != 0);
    audioCfg.audioReactiveSensitivity = 1.75f;
    dialog.setConfig(audioCfg);
    QCheckBox *audioCheck = findSettingSwitch(dialog, QStringLiteral("Audio-Reactive Lights (PipeWire)"));
    QVERIFY(audioCheck != nullptr);
    QCOMPARE(audioCheck->isChecked(), (LINUX_SNOW_HAS_PIPEWIRE != 0));
    if (LINUX_SNOW_HAS_PIPEWIRE != 0) {
        QVERIFY(audioCheck->isEnabled());
        spy.clear();
        audioCheck->setChecked(false);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.last().at(0).value<SnowConfig>().audioReactiveLightsEnabled, false);
        QCOMPARE(spy.last().at(0).value<SnowConfig>().lightsPattern, 3);
    } else {
        QVERIFY(!audioCheck->isEnabled());
    }
    spy.clear();
    dialog.setConfig(audioCfg);
    resetAllBtn->click();
    const SnowConfig afterAudioReset = spy.last().at(0).value<SnowConfig>();
    QCOMPARE(afterAudioReset.lightsPattern, defaults.lightsPattern);
    QCOMPARE(afterAudioReset.audioReactiveLightsEnabled, defaults.audioReactiveLightsEnabled);
    QVERIFY(std::abs(afterAudioReset.audioReactiveSensitivity - defaults.audioReactiveSensitivity) < 1e-4f);
}

void TestLinuxSnowGui::testTrayErrorNotificationAndRendererErrorText()
{
    SnowConfig defaults;
    SettingsDialog dialog(defaults);
    const QString errorText =
        QStringLiteral("OpenGL initialization failed: OpenGL 3.3 Core is required, but the context is 2.1");
    dialog.setRendererInfoText(errorText);

    bool foundRendererError = false;
    for (QLabel *label : dialog.findChildren<QLabel *>()) {
        if (label->text() == errorText) {
            foundRendererError = true;
            break;
        }
    }
    QVERIFY(foundRendererError);

    TrayController tray;
    tray.showErrorNotification(QStringLiteral("Linux Snow — OpenGL Unavailable"), errorText);
    tray.setPaused(true);
    tray.setPaused(false);
}

void TestLinuxSnowGui::testSeasonalScheduleUi()
{
    SnowConfig defaults;
    SettingsDialog dialog(defaults);

    auto findRowByTitle = [&dialog](const QString &title) -> QFrame * {
        for (QLabel *label : dialog.findChildren<QLabel *>()) {
            if (label->text() != title) {
                continue;
            }
            QWidget *widget = label->parentWidget();
            while (widget) {
                if (widget->objectName() == QStringLiteral("settingRow")) {
                    return qobject_cast<QFrame *>(widget);
                }
                if (widget == &dialog) {
                    break;
                }
                widget = widget->parentWidget();
            }
        }
        return nullptr;
    };

    auto resetButtonForRow = [](QFrame *row) -> QToolButton * {
        if (!row) {
            return nullptr;
        }
        const QList<QToolButton *> buttons =
            row->findChildren<QToolButton *>(QStringLiteral("resetBtn"));
        return buttons.isEmpty() ? nullptr : buttons.first();
    };

    auto splitDateCombos = [](QFrame *row, QComboBox *&monthCombo, QComboBox *&dayCombo) {
        monthCombo = nullptr;
        dayCombo = nullptr;
        if (!row) {
            return;
        }
        for (QComboBox *combo : row->findChildren<QComboBox *>()) {
            if (!monthCombo && combo->count() == 12) {
                monthCombo = combo;
            } else if (!dayCombo && combo->count() >= 28) {
                dayCombo = combo;
            }
        }
    };

    auto selectMonth = [](QComboBox *combo, int month) {
        int index = combo->findData(month);
        if (index < 0) {
            index = month - 1;
        }
        combo->setCurrentIndex(index);
    };

    auto selectDay = [](QComboBox *combo, int day) {
        int index = combo->findData(day);
        if (index < 0) {
            index = combo->findText(QString::number(day));
        }
        if (index < 0) {
            index = day - 1;
        }
        combo->setCurrentIndex(index);
    };

    QCheckBox *scheduleCheck = findSettingSwitch(dialog, QStringLiteral("Enable seasonal schedule"));
    QFrame *switchRow = findRowByTitle(QStringLiteral("Enable seasonal schedule"));
    QFrame *startRow = findRowByTitle(QStringLiteral("Start date"));
    QFrame *endRow = findRowByTitle(QStringLiteral("End date"));
    QVERIFY(scheduleCheck != nullptr);
    QVERIFY(switchRow != nullptr);
    QVERIFY(startRow != nullptr);
    QVERIFY(endRow != nullptr);
    QVERIFY(!scheduleCheck->isChecked());

    QToolButton *switchReset = resetButtonForRow(switchRow);
    QToolButton *startReset = resetButtonForRow(startRow);
    QToolButton *endReset = resetButtonForRow(endRow);
    QVERIFY(switchReset != nullptr);
    QVERIFY(startReset != nullptr);
    QVERIFY(endReset != nullptr);

    QComboBox *startMonthCombo = nullptr;
    QComboBox *startDayCombo = nullptr;
    QComboBox *endMonthCombo = nullptr;
    QComboBox *endDayCombo = nullptr;
    splitDateCombos(startRow, startMonthCombo, startDayCombo);
    splitDateCombos(endRow, endMonthCombo, endDayCombo);
    QVERIFY(startMonthCombo != nullptr);
    QVERIFY(startDayCombo != nullptr);
    QVERIFY(endMonthCombo != nullptr);
    QVERIFY(endDayCombo != nullptr);

    // Default config matches defaults: no visible reset buttons and date rows are disabled.
    for (QToolButton *btn : dialog.findChildren<QToolButton *>(QStringLiteral("resetBtn"))) {
        QVERIFY2(btn->isHidden(), "Default config must not show any reset buttons");
    }
    QVERIFY(switchReset->isHidden());
    QVERIFY(startReset->isHidden());
    QVERIFY(endReset->isHidden());
    QVERIFY(!startRow->isEnabled());
    QVERIFY(!endRow->isEnabled());
    QVERIFY(!startMonthCombo->isEnabled());
    QVERIFY(!startDayCombo->isEnabled());
    QVERIFY(!endMonthCombo->isEnabled());
    QVERIFY(!endDayCombo->isEnabled());

    QSignalSpy spy(&dialog, &SettingsDialog::configChanged);
    scheduleCheck->setChecked(true);
    QCOMPARE(spy.count(), 1);
    SnowConfig emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.seasonalScheduleEnabled, true);
    QCOMPARE(emitted.scheduleStartMonth, 11);
    QCOMPARE(emitted.scheduleStartDay, 1);
    QCOMPARE(emitted.scheduleEndMonth, 1);
    QCOMPARE(emitted.scheduleEndDay, 31);
    QVERIFY(startRow->isEnabled());
    QVERIFY(endRow->isEnabled());
    QVERIFY(startMonthCombo->isEnabled());
    QVERIFY(startDayCombo->isEnabled());
    QVERIFY(endMonthCombo->isEnabled());
    QVERIFY(endDayCombo->isEnabled());

    // Setting non-default dates emits the matching schedule fields.
    selectMonth(startMonthCombo, 12);
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.seasonalScheduleEnabled, true);
    QCOMPARE(emitted.scheduleStartMonth, 12);
    QCOMPARE(emitted.scheduleStartDay, 1);
    QCOMPARE(emitted.scheduleEndMonth, 1);
    QCOMPARE(emitted.scheduleEndDay, 31);

    selectDay(startDayCombo, 25);
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.seasonalScheduleEnabled, true);
    QCOMPARE(emitted.scheduleStartMonth, 12);
    QCOMPARE(emitted.scheduleStartDay, 25);
    QCOMPARE(emitted.scheduleEndMonth, 1);
    QCOMPARE(emitted.scheduleEndDay, 31);

    selectDay(endDayCombo, 15);
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.seasonalScheduleEnabled, true);
    QCOMPARE(emitted.scheduleStartMonth, 12);
    QCOMPARE(emitted.scheduleStartDay, 25);
    QCOMPARE(emitted.scheduleEndMonth, 1);
    QCOMPARE(emitted.scheduleEndDay, 15);

    selectMonth(endMonthCombo, 6);
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.seasonalScheduleEnabled, true);
    QCOMPARE(emitted.scheduleStartMonth, 12);
    QCOMPARE(emitted.scheduleStartDay, 25);
    QCOMPARE(emitted.scheduleEndMonth, 6);
    QCOMPARE(emitted.scheduleEndDay, 15);

    QVERIFY(!switchReset->isHidden());
    QVERIFY(!startReset->isHidden());
    QVERIFY(!endReset->isHidden());

    // Per-row reset restores only that row's defaults.
    spy.clear();
    startReset->click();
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.seasonalScheduleEnabled, true);
    QCOMPARE(emitted.scheduleStartMonth, 11);
    QCOMPARE(emitted.scheduleStartDay, 1);
    QCOMPARE(emitted.scheduleEndMonth, 6);
    QCOMPARE(emitted.scheduleEndDay, 15);
    QVERIFY(startReset->isHidden());
    QVERIFY(!endReset->isHidden());
    QVERIFY(!switchReset->isHidden());

    spy.clear();
    endReset->click();
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.seasonalScheduleEnabled, true);
    QCOMPARE(emitted.scheduleStartMonth, 11);
    QCOMPARE(emitted.scheduleStartDay, 1);
    QCOMPARE(emitted.scheduleEndMonth, 1);
    QCOMPARE(emitted.scheduleEndDay, 31);
    QVERIFY(endReset->isHidden());
    QVERIFY(!switchReset->isHidden());

    spy.clear();
    switchReset->click();
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.seasonalScheduleEnabled, false);
    QCOMPARE(emitted.scheduleStartMonth, 11);
    QCOMPARE(emitted.scheduleStartDay, 1);
    QCOMPARE(emitted.scheduleEndMonth, 1);
    QCOMPARE(emitted.scheduleEndDay, 31);
    QVERIFY(!scheduleCheck->isChecked());
    QVERIFY(switchReset->isHidden());
    QVERIFY(startReset->isHidden());
    QVERIFY(endReset->isHidden());
    QVERIFY(!startMonthCombo->isEnabled());
    QVERIFY(!startDayCombo->isEnabled());
    QVERIFY(!endMonthCombo->isEnabled());
    QVERIFY(!endDayCombo->isEnabled());

    // Toggling the switch back off also emits configChanged with the updated flag.
    spy.clear();
    scheduleCheck->setChecked(true);
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.seasonalScheduleEnabled, true);
    spy.clear();
    scheduleCheck->setChecked(false);
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.seasonalScheduleEnabled, false);
}

void TestLinuxSnowGui::testDiagnosticsCopyUi()
{
    SnowConfig defaults;
    SettingsDialog dialog(defaults);

    // Without a provider, buildDiagnosticsText() falls back to current status labels.
    const QString rendererMarker = QStringLiteral("TestRendererMarker-OpenGL 3.3");
    dialog.setRendererInfoText(rendererMarker);
    QString rendererLabelText;
    for (QLabel *label : dialog.findChildren<QLabel *>()) {
        if (label->text() == rendererMarker) {
            rendererLabelText = label->text();
            break;
        }
    }
    QVERIFY(!rendererLabelText.isEmpty());
    const QString fallbackText = dialog.buildDiagnosticsText();
    QVERIFY(!fallbackText.isEmpty());
    QVERIFY(fallbackText.contains(rendererLabelText));

    // With a provider, buildDiagnosticsText() returns its exact output.
    const QString providerSentinel = QStringLiteral("DIAGNOSTICS_PROVIDER_SENTINEL_12345");
    dialog.setDiagnosticsProvider([providerSentinel]() { return providerSentinel; });
    QCOMPARE(dialog.buildDiagnosticsText(), providerSentinel);

    // Copy Diagnostics button exists and is enabled. Do not assert clipboard under offscreen.
    QPushButton *copyBtn = nullptr;
    for (QPushButton *pb : dialog.findChildren<QPushButton *>()) {
        if (pb->text() == QStringLiteral("Copy Diagnostics")) {
            copyBtn = pb;
            break;
        }
    }
    QVERIFY(copyBtn != nullptr);
    QVERIFY(copyBtn->isEnabled());
}

QTEST_MAIN(TestLinuxSnowGui)
#include "test_gui.moc"
