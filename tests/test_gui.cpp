#include "Config.h"
#include "DesktopFileUtils.h"
#include "SettingsDialog.h"
#include "TrayController.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFrame>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QSlider>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>
#include <cmath>
#include <functional>
#include <utility>
#include <vector>

#include "TestEnvGuard.h"

namespace {
// Process-wide RAII isolation: XDG state redirects + LINUX_SNOW_TEST_ISOLATION
// so GUI tests never touch the developer's real linux-snow config or autostart.
const TestEnvGuard g_testEnvGuard;
} // namespace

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
    void testFeatureSettingsPlaceholdersAndWiring();
    void testWeatherActionsPrivacyAndStatusState();
    void testParentGatedResetButtonState();
    void testSearchEscapeEventFilter();
    void testTextFlushValidationOnHide();
    void testSetConfigRefreshesPresetCombo();
    void testHeaderButtonsAndCalmDriftGustHint();
    void testGroupGSettingsConfigHardening();
    void testConfigV13SettingsRows();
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

QFrame *findSettingRowByTitle(const SettingsDialog &dialog, const QString &title)
{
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
}

QCheckBox *findSwitchInRow(QFrame *row)
{
    if (!row) {
        return nullptr;
    }
    const QList<QCheckBox *> checks = row->findChildren<QCheckBox *>();
    return checks.isEmpty() ? nullptr : checks.first();
}

QSlider *findSliderInRow(QFrame *row)
{
    if (!row) {
        return nullptr;
    }
    const QList<QSlider *> sliders = row->findChildren<QSlider *>();
    return sliders.isEmpty() ? nullptr : sliders.first();
}

QLineEdit *findLineEditInRow(QFrame *row)
{
    if (!row) {
        return nullptr;
    }
    const QList<QLineEdit *> edits = row->findChildren<QLineEdit *>();
    return edits.isEmpty() ? nullptr : edits.first();
}

QToolButton *findResetButtonInRow(QFrame *row)
{
    if (!row) {
        return nullptr;
    }
    const QList<QToolButton *> buttons =
        row->findChildren<QToolButton *>(QStringLiteral("resetBtn"));
    return buttons.isEmpty() ? nullptr : buttons.first();
}

QLineEdit *findSearchEdit(SettingsDialog &dialog)
{
    for (QLineEdit *le : dialog.findChildren<QLineEdit *>()) {
        if (le->placeholderText().contains(QStringLiteral("Filter"), Qt::CaseInsensitive)) {
            return le;
        }
    }
    return nullptr;
}

class TestableSettingsDialog : public SettingsDialog
{
public:
    using SettingsDialog::SettingsDialog;

    bool invokeEventFilter(QObject *watched, QEvent *event)
    {
        return eventFilter(watched, event);
    }
};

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
    // meltRate (0.012, the default) must not be quantized to the slider step.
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
    cfg.activeWindowDimmingEnabled = false; // scenario starts with dimming off (v14 ships it on)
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

void TestLinuxSnowGui::testFeatureSettingsPlaceholdersAndWiring()
{
    SnowConfig defaults;
    SettingsDialog dialog(defaults);

    // Wave 5/6: every feature row is live; Snowball rows follow snowballEnabled.
    const QStringList liveSwitchRows = {
        QStringLiteral("Dynamic weather"),
        QStringLiteral("Shovel with cursor"),
        QStringLiteral("Slide off when overfull"),
        QStringLiteral("Throw snowballs"),
        QStringLiteral("Adaptive quality"),
        QStringLiteral("Sync with real weather")};
    const QStringList dependencySwitchRows = {
        QStringLiteral("Allow blizzard"),
        QStringLiteral("Auto-locate (IP lookup)")};
    const QStringList liveSliderRows = {
        QStringLiteral("Shovel strength"),
        QStringLiteral("Window pile amount"),
        QStringLiteral("Window melt speed"),
        QStringLiteral("Window gust retention"),
        QStringLiteral("Clump size")};
    const QStringList snowballSliderRows = {
        QStringLiteral("Snowball size"),
        QStringLiteral("Throw speed"),
        QStringLiteral("Cooldown"),
        QStringLiteral("Auto-disarm after")};
    const QStringList dependencySliderRows = {
        QStringLiteral("Cycle period"),
        QStringLiteral("Weather intensity"),
        QStringLiteral("Minimum detail"),
        QStringLiteral("Reaction speed"),
        QStringLiteral("Sync interval"),
        QStringLiteral("Weather influence")};
    const QStringList textRowTitles = {
        QStringLiteral("Latitude"),
        QStringLiteral("Longitude")};
    const QStringList allConfigRowTitles =
        liveSwitchRows + dependencySwitchRows + liveSliderRows +
        dependencySliderRows + snowballSliderRows + textRowTitles;

    // Top-level implemented switches are enabled at defaults.
    for (const QString &title : liveSwitchRows) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QVERIFY2(row != nullptr, qPrintable(QStringLiteral("Missing row: ") + title));
        QVERIFY2(row->isEnabled(), qPrintable(QStringLiteral("Live row disabled: ") + title));
        QCheckBox *sw = findSwitchInRow(row);
        QVERIFY2(sw != nullptr, qPrintable(QStringLiteral("Missing switch: ") + title));
        QVERIFY2(sw->isEnabled(), qPrintable(QStringLiteral("Live switch disabled: ") + title));
    }
    // Parent-linked switches are live but disabled while their parent toggle is off (default).
    for (const QString &title : dependencySwitchRows) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QVERIFY2(row != nullptr, qPrintable(QStringLiteral("Missing row: ") + title));
        QVERIFY2(!row->isEnabled(), qPrintable(QStringLiteral("Dependent row should be disabled at defaults: ") + title));
        QCheckBox *sw = findSwitchInRow(row);
        QVERIFY2(sw != nullptr, qPrintable(QStringLiteral("Missing switch: ") + title));
        QVERIFY2(!sw->isEnabled(), qPrintable(QStringLiteral("Dependent switch should be disabled at defaults: ") + title));
    }
    // Live sliders whose parent toggle is on by default are enabled.
    for (const QString &title : liveSliderRows) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QVERIFY2(row != nullptr, qPrintable(QStringLiteral("Missing row: ") + title));
        QVERIFY2(row->isEnabled(), qPrintable(QStringLiteral("Live slider row disabled: ") + title));
        QSlider *slider = findSliderInRow(row);
        QVERIFY2(slider != nullptr, qPrintable(QStringLiteral("Missing slider: ") + title));
        QVERIFY2(slider->isEnabled(), qPrintable(QStringLiteral("Live slider disabled: ") + title));
    }
    // Live sliders whose parent toggle is off by default are disabled until enabled.
    for (const QString &title : dependencySliderRows) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QVERIFY2(row != nullptr, qPrintable(QStringLiteral("Missing row: ") + title));
        QVERIFY2(!row->isEnabled(), qPrintable(QStringLiteral("Dependent slider row should be disabled at defaults: ") + title));
        QSlider *slider = findSliderInRow(row);
        QVERIFY2(slider != nullptr, qPrintable(QStringLiteral("Missing slider: ") + title));
        QVERIFY2(!slider->isEnabled(), qPrintable(QStringLiteral("Dependent slider should be disabled at defaults: ") + title));
    }
    // Snowball sliders are live but disabled while snowballEnabled is off (default).
    for (const QString &title : snowballSliderRows) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QVERIFY2(row != nullptr, qPrintable(QStringLiteral("Missing row: ") + title));
        QVERIFY2(!row->isEnabled(), qPrintable(QStringLiteral("Snowball slider row should be disabled while off: ") + title));
        QVERIFY2(!row->property("placeholderDisabled").toBool(), qPrintable(title));
        QSlider *slider = findSliderInRow(row);
        QVERIFY2(slider != nullptr, qPrintable(QStringLiteral("Missing slider: ") + title));
        QVERIFY2(!slider->isEnabled(), qPrintable(QStringLiteral("Snowball slider should be disabled while off: ") + title));
    }
    // Coordinate edits are live but disabled while real-weather sync is off (default).
    for (const QString &title : textRowTitles) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QVERIFY2(row != nullptr, qPrintable(QStringLiteral("Missing row: ") + title));
        QVERIFY2(!row->isEnabled(), qPrintable(QStringLiteral("Coordinate row should be disabled at defaults: ") + title));
        QLineEdit *edit = findLineEditInRow(row);
        QVERIFY2(edit != nullptr, qPrintable(QStringLiteral("Missing text edit: ") + title));
        QVERIFY2(!edit->isEnabled(), qPrintable(QStringLiteral("Coordinate edit should be disabled at defaults: ") + title));
    }
    // Read-only weather status row is live and connected to WeatherService::statusText() by AppController.
    {
        QFrame *statusRow = findSettingRowByTitle(dialog, QStringLiteral("Weather status"));
        QVERIFY(statusRow != nullptr);
        QVERIFY2(statusRow->isEnabled(), "Weather status row must be live");
        QLabel *statusLabel = nullptr;
        for (QLabel *label : statusRow->findChildren<QLabel *>()) {
            if (label->objectName() == QStringLiteral("statusPill")) {
                statusLabel = label;
                break;
            }
        }
        QVERIFY(statusLabel != nullptr);
        QVERIFY(statusLabel->text().contains(QStringLiteral("Not fetched"), Qt::CaseInsensitive));
        dialog.setWeatherStatusText(QStringLiteral("Live: Light snow, -2 C (cache warm)"));
        QCOMPARE(statusLabel->text(), QStringLiteral("Live: Light snow, -2 C (cache warm)"));
        dialog.setWeatherStatusText(QString());
        QVERIFY(statusLabel->text().contains(QStringLiteral("Not fetched"), Qt::CaseInsensitive));
    }

    // Every config-backed new row has a reset button, hidden at defaults.
    for (const QString &title : allConfigRowTitles) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QToolButton *resetBtn = findResetButtonInRow(row);
        QVERIFY2(resetBtn != nullptr, qPrintable(QStringLiteral("Missing reset button: ") + title));
        QVERIFY2(resetBtn->isHidden(), qPrintable(QStringLiteral("Reset visible at defaults: ") + title));
    }

    SnowConfig modified = defaults;
    modified.weatherCycleEnabled = true;
    modified.weatherCyclePeriodMin = 47;
    modified.weatherIntensityScale = 1.35f;
    modified.weatherAllowBlizzard = false;
    modified.cursorShoveEnabled = false;
    modified.cursorShoveForce = 1.65f;
    modified.windowSnowBoost = 2.25f;
    modified.windowMeltScale = 0.55f;
    modified.windowGustRetention = 0.42f;
    modified.windowSlideEnabled = false;
    modified.windowSlideScale = 1.45f;
    modified.snowballEnabled = true;
    modified.snowballScale = 1.3f;
    modified.snowballThrowSpeed = 1.7f;
    modified.snowballCooldownMs = 850;
    modified.snowballArmTimeoutSec = 24;
    modified.adaptiveQualityEnabled = true;
    modified.adaptiveQualityMinScale = 0.62f;
    modified.adaptiveQualitySensitivity = 1.4f;
    modified.weatherSyncEnabled = true;
    modified.weatherLatitude = QStringLiteral("52.5200");
    modified.weatherLongitude = QStringLiteral("13.4050");
    modified.weatherAutoLocate = true;
    modified.weatherSyncIntervalMin = 75;
    modified.weatherInfluence = 1.55f;
    dialog.setConfig(modified);

    // Widgets read from config; every isModified callback un-hides its reset button.
    for (const QString &title : allConfigRowTitles) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QToolButton *resetBtn = findResetButtonInRow(row);
        QVERIFY2(resetBtn != nullptr, qPrintable(title));
        QVERIFY2(!resetBtn->isHidden(), qPrintable(QStringLiteral("Reset hidden while modified: ") + title));
    }

    // With parent toggles on, every implemented row becomes enabled (including Snowball
    // sliders, since snowballEnabled is true in modified).
    // Shovel strength follows cursorShoveEnabled (false in modified); Clump size follows
    // windowSlideEnabled (false in modified).
    for (const QString &title : liveSwitchRows + dependencySwitchRows + liveSliderRows +
                                    dependencySliderRows + snowballSliderRows + textRowTitles) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QVERIFY2(row != nullptr, qPrintable(title));
        if (title == QStringLiteral("Clump size") || title == QStringLiteral("Shovel strength")) {
            QVERIFY2(!row->isEnabled(),
                     qPrintable(QStringLiteral("Child row must follow its disabled parent: ") + title));
        } else {
            QVERIFY2(row->isEnabled(), qPrintable(QStringLiteral("Implemented row stayed disabled: ") + title));
        }
    }

    auto checkSwitch = [&](const QString &title, bool expected) {
        QCheckBox *sw = findSwitchInRow(findSettingRowByTitle(dialog, title));
        QVERIFY2(sw != nullptr, qPrintable(title));
        QCOMPARE(sw->isChecked(), expected);
    };
    checkSwitch(QStringLiteral("Dynamic weather"), true);
    checkSwitch(QStringLiteral("Allow blizzard"), false);
    checkSwitch(QStringLiteral("Shovel with cursor"), false);
    checkSwitch(QStringLiteral("Slide off when overfull"), false);
    checkSwitch(QStringLiteral("Throw snowballs"), true);
    checkSwitch(QStringLiteral("Adaptive quality"), true);
    checkSwitch(QStringLiteral("Sync with real weather"), true);
    checkSwitch(QStringLiteral("Auto-locate (IP lookup)"), true);

    auto checkSlider = [&](const QString &title, int expected, int minVal, int maxVal) {
        QSlider *slider = findSliderInRow(findSettingRowByTitle(dialog, title));
        QVERIFY2(slider != nullptr, qPrintable(title));
        QCOMPARE(slider->minimum(), minVal);
        QCOMPARE(slider->maximum(), maxVal);
        QCOMPARE(slider->value(), expected);
    };
    checkSlider(QStringLiteral("Cycle period"), 47, 5, 60);
    checkSlider(QStringLiteral("Weather intensity"), 135, 50, 200);
    checkSlider(QStringLiteral("Shovel strength"), 165, 20, 200);
    checkSlider(QStringLiteral("Window pile amount"), 225, 50, 300);
    checkSlider(QStringLiteral("Window melt speed"), 55, 30, 100);
    checkSlider(QStringLiteral("Window gust retention"), 42, 0, 100);
    checkSlider(QStringLiteral("Clump size"), 145, 50, 200);
    checkSlider(QStringLiteral("Snowball size"), 130, 50, 200);
    checkSlider(QStringLiteral("Throw speed"), 170, 50, 200);
    checkSlider(QStringLiteral("Cooldown"), 850, 100, 2000);
    checkSlider(QStringLiteral("Auto-disarm after"), 24, 5, 60);
    checkSlider(QStringLiteral("Minimum detail"), 62, 30, 100);
    checkSlider(QStringLiteral("Reaction speed"), 140, 50, 200);
    checkSlider(QStringLiteral("Sync interval"), 75, 15, 180);
    checkSlider(QStringLiteral("Weather influence"), 155, 20, 200);

    QLineEdit *latEdit = findLineEditInRow(findSettingRowByTitle(dialog, QStringLiteral("Latitude")));
    QLineEdit *lonEdit = findLineEditInRow(findSettingRowByTitle(dialog, QStringLiteral("Longitude")));
    QVERIFY(latEdit != nullptr);
    QVERIFY(lonEdit != nullptr);
    QCOMPARE(latEdit->text(), QStringLiteral("52.5200"));
    QCOMPARE(lonEdit->text(), QStringLiteral("13.4050"));

    QSignalSpy spy(&dialog, &SettingsDialog::configChanged);

    // Programmatic write-back for every switch (do not mouseClick disabled placeholders).
    auto toggleSwitchAndExpect = [&](const QString &title,
                                     std::function<void(const SnowConfig &, bool)> verify) {
        dialog.setConfig(defaults);
        spy.clear();
        QCheckBox *sw = findSwitchInRow(findSettingRowByTitle(dialog, title));
        QVERIFY2(sw != nullptr, qPrintable(title));
        const bool next = !sw->isChecked();
        sw->setChecked(next);
        QCOMPARE(spy.count(), 1);
        const SnowConfig emitted = spy.takeFirst().at(0).value<SnowConfig>();
        verify(emitted, next);
    };
    toggleSwitchAndExpect(QStringLiteral("Dynamic weather"),
                          [](const SnowConfig &c, bool v) { QCOMPARE(c.weatherCycleEnabled, v); });
    toggleSwitchAndExpect(QStringLiteral("Allow blizzard"),
                          [](const SnowConfig &c, bool v) { QCOMPARE(c.weatherAllowBlizzard, v); });
    toggleSwitchAndExpect(QStringLiteral("Shovel with cursor"),
                          [](const SnowConfig &c, bool v) { QCOMPARE(c.cursorShoveEnabled, v); });
    toggleSwitchAndExpect(QStringLiteral("Slide off when overfull"),
                          [](const SnowConfig &c, bool v) { QCOMPARE(c.windowSlideEnabled, v); });
    toggleSwitchAndExpect(QStringLiteral("Throw snowballs"),
                          [](const SnowConfig &c, bool v) { QCOMPARE(c.snowballEnabled, v); });
    toggleSwitchAndExpect(QStringLiteral("Adaptive quality"),
                          [](const SnowConfig &c, bool v) { QCOMPARE(c.adaptiveQualityEnabled, v); });
    toggleSwitchAndExpect(QStringLiteral("Sync with real weather"),
                          [](const SnowConfig &c, bool v) { QCOMPARE(c.weatherSyncEnabled, v); });
    toggleSwitchAndExpect(QStringLiteral("Auto-locate (IP lookup)"),
                          [](const SnowConfig &c, bool v) { QCOMPARE(c.weatherAutoLocate, v); });

    // Parent toggle linkage now drives live dependent rows (no placeholder lock).
    {
        dialog.setConfig(defaults);
        QCheckBox *dynSwitch = findSwitchInRow(findSettingRowByTitle(dialog, QStringLiteral("Dynamic weather")));
        QVERIFY(dynSwitch != nullptr);
        dynSwitch->setChecked(true);
        QFrame *periodRow = findSettingRowByTitle(dialog, QStringLiteral("Cycle period"));
        QVERIFY(periodRow != nullptr);
        QVERIFY(periodRow->isEnabled());
        QSlider *periodSlider = findSliderInRow(periodRow);
        QVERIFY(periodSlider != nullptr);
        QVERIFY(periodSlider->isEnabled());
    }
    {
        dialog.setConfig(defaults);
        QCheckBox *syncSwitch = findSwitchInRow(findSettingRowByTitle(dialog, QStringLiteral("Sync with real weather")));
        QVERIFY(syncSwitch != nullptr);
        syncSwitch->setChecked(true);
        QFrame *latRow = findSettingRowByTitle(dialog, QStringLiteral("Latitude"));
        QVERIFY(latRow != nullptr);
        QVERIFY(latRow->isEnabled());
        QLineEdit *latField = findLineEditInRow(latRow);
        QVERIFY(latField != nullptr);
        QVERIFY(latField->isEnabled());
    }
    {
        dialog.setConfig(defaults);
        QCheckBox *windowSnowSwitch =
            findSwitchInRow(findSettingRowByTitle(dialog, QStringLiteral("Window snow")));
        QVERIFY(windowSnowSwitch != nullptr);
        windowSnowSwitch->setChecked(false);
        QFrame *boostRow = findSettingRowByTitle(dialog, QStringLiteral("Window pile amount"));
        QVERIFY(boostRow != nullptr);
        QVERIFY(!boostRow->isEnabled());
    }
    {
        dialog.setConfig(defaults);
        QFrame *scaleRow = findSettingRowByTitle(dialog, QStringLiteral("Snowball size"));
        QVERIFY(scaleRow != nullptr);
        QVERIFY(!scaleRow->isEnabled());
        QCheckBox *snowballSwitch =
            findSwitchInRow(findSettingRowByTitle(dialog, QStringLiteral("Throw snowballs")));
        QVERIFY(snowballSwitch != nullptr);
        QVERIFY(snowballSwitch->isEnabled());
        snowballSwitch->setChecked(true);
        QVERIFY(scaleRow->isEnabled());
        QSlider *scaleSlider = findSliderInRow(scaleRow);
        QVERIFY(scaleSlider != nullptr);
        QVERIFY(scaleSlider->isEnabled());
    }

    // Programmatic write-back for every slider.
    auto setSliderAndExpect = [&](const QString &title, int nextValue,
                                  std::function<void(const SnowConfig &)> verify) {
        dialog.setConfig(defaults);
        spy.clear();
        QSlider *slider = findSliderInRow(findSettingRowByTitle(dialog, title));
        QVERIFY2(slider != nullptr, qPrintable(title));
        slider->setValue(nextValue);
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 500);
        const SnowConfig emitted = spy.takeFirst().at(0).value<SnowConfig>();
        verify(emitted);
    };
    setSliderAndExpect(QStringLiteral("Cycle period"), 47, [](const SnowConfig &c) {
        QCOMPARE(c.weatherCyclePeriodMin, 47);
    });
    setSliderAndExpect(QStringLiteral("Weather intensity"), 135, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.weatherIntensityScale - 1.35f) < 1e-4f);
    });
    setSliderAndExpect(QStringLiteral("Shovel strength"), 165, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.cursorShoveForce - 1.65f) < 1e-4f);
    });
    setSliderAndExpect(QStringLiteral("Window pile amount"), 225, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.windowSnowBoost - 2.25f) < 1e-4f);
    });
    setSliderAndExpect(QStringLiteral("Window melt speed"), 55, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.windowMeltScale - 0.55f) < 1e-4f);
    });
    setSliderAndExpect(QStringLiteral("Window gust retention"), 42, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.windowGustRetention - 0.42f) < 1e-4f);
    });
    setSliderAndExpect(QStringLiteral("Clump size"), 145, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.windowSlideScale - 1.45f) < 1e-4f);
    });
    setSliderAndExpect(QStringLiteral("Snowball size"), 130, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.snowballScale - 1.3f) < 1e-4f);
    });
    setSliderAndExpect(QStringLiteral("Throw speed"), 170, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.snowballThrowSpeed - 1.7f) < 1e-4f);
    });
    setSliderAndExpect(QStringLiteral("Cooldown"), 850, [](const SnowConfig &c) {
        QCOMPARE(c.snowballCooldownMs, 850);
    });
    setSliderAndExpect(QStringLiteral("Auto-disarm after"), 24, [](const SnowConfig &c) {
        QCOMPARE(c.snowballArmTimeoutSec, 24);
    });
    setSliderAndExpect(QStringLiteral("Minimum detail"), 62, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.adaptiveQualityMinScale - 0.62f) < 1e-4f);
    });
    setSliderAndExpect(QStringLiteral("Reaction speed"), 140, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.adaptiveQualitySensitivity - 1.4f) < 1e-4f);
    });
    setSliderAndExpect(QStringLiteral("Sync interval"), 75, [](const SnowConfig &c) {
        QCOMPARE(c.weatherSyncIntervalMin, 75);
    });
    setSliderAndExpect(QStringLiteral("Weather influence"), 155, [](const SnowConfig &c) {
        QVERIFY(std::abs(c.weatherInfluence - 1.55f) < 1e-4f);
    });

    // Programmatic write-back for text coordinate rows.
    {
        dialog.setConfig(defaults);
        spy.clear();
        latEdit->setText(QStringLiteral("48.8566"));
        Q_EMIT latEdit->editingFinished();
        QCOMPARE(spy.count(), 1);
        const SnowConfig emitted = spy.takeFirst().at(0).value<SnowConfig>();
        QCOMPARE(emitted.weatherLatitude, QStringLiteral("48.8566"));
    }
    {
        dialog.setConfig(defaults);
        spy.clear();
        lonEdit->setText(QStringLiteral("2.3522"));
        Q_EMIT lonEdit->editingFinished();
        QCOMPARE(spy.count(), 1);
        const SnowConfig emitted = spy.takeFirst().at(0).value<SnowConfig>();
        QCOMPARE(emitted.weatherLongitude, QStringLiteral("2.3522"));
    }

    // Every per-row resetFn restores only its own config field(s).
    using FieldReset = std::function<void(SnowConfig &)>;
    const std::vector<std::pair<QString, FieldReset>> resetSpecs = {
        {QStringLiteral("Dynamic weather"), [](SnowConfig &c) { c.weatherCycleEnabled = false; }},
        {QStringLiteral("Cycle period"), [](SnowConfig &c) { c.weatherCyclePeriodMin = 20; }},
        {QStringLiteral("Weather intensity"), [](SnowConfig &c) { c.weatherIntensityScale = 1.0f; }},
        {QStringLiteral("Allow blizzard"), [](SnowConfig &c) { c.weatherAllowBlizzard = true; }},
        {QStringLiteral("Shovel with cursor"), [](SnowConfig &c) { c.cursorShoveEnabled = true; }},
        {QStringLiteral("Shovel strength"), [](SnowConfig &c) { c.cursorShoveForce = 1.0f; }},
        {QStringLiteral("Window pile amount"), [](SnowConfig &c) { c.windowSnowBoost = 1.0f; }},
        {QStringLiteral("Window melt speed"), [](SnowConfig &c) { c.windowMeltScale = 0.65f; }},
        {QStringLiteral("Window gust retention"), [](SnowConfig &c) { c.windowGustRetention = 0.75f; }},
        {QStringLiteral("Slide off when overfull"), [](SnowConfig &c) { c.windowSlideEnabled = true; }},
        {QStringLiteral("Clump size"), [](SnowConfig &c) { c.windowSlideScale = 1.0f; }},
        {QStringLiteral("Throw snowballs"), [](SnowConfig &c) { c.snowballEnabled = false; }},
        {QStringLiteral("Snowball size"), [](SnowConfig &c) { c.snowballScale = 1.0f; }},
        {QStringLiteral("Throw speed"), [](SnowConfig &c) { c.snowballThrowSpeed = 1.0f; }},
        {QStringLiteral("Cooldown"), [](SnowConfig &c) { c.snowballCooldownMs = 400; }},
        {QStringLiteral("Auto-disarm after"), [](SnowConfig &c) { c.snowballArmTimeoutSec = 10; }},
        {QStringLiteral("Adaptive quality"), [](SnowConfig &c) { c.adaptiveQualityEnabled = false; }},
        {QStringLiteral("Minimum detail"), [](SnowConfig &c) { c.adaptiveQualityMinScale = 0.45f; }},
        {QStringLiteral("Reaction speed"), [](SnowConfig &c) { c.adaptiveQualitySensitivity = 1.0f; }},
        {QStringLiteral("Sync with real weather"), [](SnowConfig &c) { c.weatherSyncEnabled = false; }},
        {QStringLiteral("Latitude"), [](SnowConfig &c) { c.weatherLatitude.clear(); }},
        {QStringLiteral("Longitude"), [](SnowConfig &c) { c.weatherLongitude.clear(); }},
        {QStringLiteral("Auto-locate (IP lookup)"), [](SnowConfig &c) { c.weatherAutoLocate = false; }},
        {QStringLiteral("Sync interval"), [](SnowConfig &c) { c.weatherSyncIntervalMin = 30; }},
        {QStringLiteral("Weather influence"), [](SnowConfig &c) { c.weatherInfluence = 1.0f; }}};
    for (const auto &spec : resetSpecs) {
        dialog.setConfig(modified);
        QFrame *row = findSettingRowByTitle(dialog, spec.first);
        QToolButton *resetBtn = findResetButtonInRow(row);
        QVERIFY2(resetBtn != nullptr, qPrintable(spec.first));
        QVERIFY2(!resetBtn->isHidden(), qPrintable(QStringLiteral("Reset hidden: ") + spec.first));
        spy.clear();
        Q_EMIT resetBtn->clicked(false);
        QCOMPARE(spy.count(), 1);
        const SnowConfig after = spy.takeFirst().at(0).value<SnowConfig>();
        SnowConfig expected = modified;
        spec.second(expected);
        QVERIFY2(after == expected,
                 qPrintable(QStringLiteral("Reset did not target only its own field: ") + spec.first));
    }
}

void TestLinuxSnowGui::testWeatherActionsPrivacyAndStatusState()
{
    SnowConfig defaults;
    SettingsDialog dialog(defaults);

    // Refresh Now / Clear Cache buttons emit the new SettingsDialog signals.
    QPushButton *refreshBtn = dialog.findChild<QPushButton *>(QStringLiteral("weatherRefreshNowBtn"));
    QPushButton *clearBtn = dialog.findChild<QPushButton *>(QStringLiteral("weatherClearCacheBtn"));
    QVERIFY(refreshBtn != nullptr);
    QVERIFY(clearBtn != nullptr);
    QCOMPARE(refreshBtn->text(), QStringLiteral("Refresh Now"));
    QCOMPARE(clearBtn->text(), QStringLiteral("Clear Cache"));
    QSignalSpy refreshSpy(&dialog, &SettingsDialog::refreshWeatherRequested);
    QSignalSpy clearSpy(&dialog, &SettingsDialog::clearWeatherCacheRequested);
    refreshBtn->click();
    clearBtn->click();
    QCOMPARE(refreshSpy.count(), 1);
    QCOMPARE(clearSpy.count(), 1);

    // Privacy note mentions both endpoints and auto-locate condition.
    QFrame *privacyRow = findSettingRowByTitle(dialog, QStringLiteral("Weather privacy"));
    QVERIFY(privacyRow != nullptr);
    QString privacyText;
    for (QLabel *label : privacyRow->findChildren<QLabel *>()) {
        privacyText += label->text() + QLatin1Char('\n');
    }
    QVERIFY(privacyText.contains(QStringLiteral("api.open-meteo.com")));
    QVERIFY(privacyText.contains(QStringLiteral("get.geojs.io")));
    QVERIFY(privacyText.contains(QStringLiteral("Auto-locate"), Qt::CaseInsensitive));

    // Coordinate hints mention both blank and Auto-locate.
    for (const QString &title : {QStringLiteral("Latitude"), QStringLiteral("Longitude")}) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QVERIFY2(row != nullptr, qPrintable(title));
        QString hintText;
        for (QLabel *label : row->findChildren<QLabel *>()) {
            if (label->objectName() == QStringLiteral("rowHint")) {
                hintText += label->text();
            }
        }
        QVERIFY2(hintText.contains(QStringLiteral("leave blank and enable Auto-locate")),
                 qPrintable(title + QStringLiteral(": ") + hintText));
    }

    // Weather status state: validation sets warn, later weather updates clear it.
    QFrame *statusRow = findSettingRowByTitle(dialog, QStringLiteral("Weather status"));
    QVERIFY(statusRow != nullptr);
    QLabel *statusLabel = nullptr;
    for (QLabel *label : statusRow->findChildren<QLabel *>()) {
        if (label->objectName() == QStringLiteral("statusPill")) {
            statusLabel = label;
            break;
        }
    }
    QVERIFY(statusLabel != nullptr);

    dialog.setWeatherStatusText(QStringLiteral("Live: Light snow, -2 C"));
    QCOMPARE(statusLabel->text(), QStringLiteral("Live: Light snow, -2 C"));
    QCOMPARE(statusLabel->property("statusState").toString(), QStringLiteral("ok"));
    dialog.setWeatherStatusText(QString());
    QVERIFY(statusLabel->text().contains(QStringLiteral("Not fetched"), Qt::CaseInsensitive));
    QVERIFY(statusLabel->property("statusState").toString().isEmpty());

    SnowConfig cfg = defaults;
    cfg.weatherSyncEnabled = true;
    cfg.weatherLatitude = QStringLiteral("52.5200");
    cfg.weatherLongitude = QStringLiteral("13.4050");
    dialog.setConfig(cfg);

    // Simulate AppController::configureWeatherService() updating the weather status label
    // synchronously from configChanged.
    QObject::connect(&dialog, &SettingsDialog::configChanged, &dialog,
                     [&dialog](const SnowConfig &) {
                         dialog.setWeatherStatusText(
                             QStringLiteral("Live: simulated controller status"));
                     });

    QFrame *latRow = findSettingRowByTitle(dialog, QStringLiteral("Latitude"));
    QFrame *lonRow = findSettingRowByTitle(dialog, QStringLiteral("Longitude"));
    QVERIFY(latRow != nullptr);
    QVERIFY(lonRow != nullptr);
    QLineEdit *latEdit = findLineEditInRow(latRow);
    QLineEdit *lonEdit = findLineEditInRow(lonRow);
    QVERIFY(latEdit != nullptr);
    QVERIFY(lonEdit != nullptr);

    // Malformed coordinate: validation feedback survives the synchronous configChanged
    // status update and uses warn styling.
    latEdit->setText(QStringLiteral("45."));
    Q_EMIT latEdit->editingFinished();
    QVERIFY2(statusLabel->text().contains(QStringLiteral("Invalid Latitude"), Qt::CaseInsensitive),
             qPrintable(statusLabel->text()));
    QCOMPARE(statusLabel->property("statusState").toString(), QStringLiteral("warn"));
    QCOMPARE(latEdit->text(), QStringLiteral("52.5200"));

    // Out-of-range coordinate uses the canonical parser too.
    lonEdit->setText(QStringLiteral("999.0"));
    Q_EMIT lonEdit->editingFinished();
    QVERIFY2(statusLabel->text().contains(QStringLiteral("Invalid Longitude"), Qt::CaseInsensitive),
             qPrintable(statusLabel->text()));
    QVERIFY(statusLabel->text().contains(QStringLiteral("must be between")));
    QCOMPARE(statusLabel->property("statusState").toString(), QStringLiteral("warn"));
    QCOMPARE(lonEdit->text(), QStringLiteral("13.4050"));

    // Scientific notation / trailing dot are rejected consistently with parseCoordinate.
    latEdit->setText(QStringLiteral("1e2"));
    Q_EMIT latEdit->editingFinished();
    QVERIFY2(statusLabel->text().contains(QStringLiteral("Invalid Latitude"), Qt::CaseInsensitive),
             qPrintable(statusLabel->text()));
    QCOMPARE(latEdit->text(), QStringLiteral("52.5200"));

    // A later normal weather status update clears the warn styling.
    dialog.setWeatherStatusText(QStringLiteral("Live: Light snow, -2 C"));
    QCOMPARE(statusLabel->text(), QStringLiteral("Live: Light snow, -2 C"));
    QCOMPARE(statusLabel->property("statusState").toString(), QStringLiteral("ok"));
}

void TestLinuxSnowGui::testParentGatedResetButtonState()
{
    SnowConfig defaults;
    SettingsDialog dialog(defaults);

    const QStringList gatedRowTitles = {
        QStringLiteral("Snowball size"),
        QStringLiteral("Shovel strength"),
        QStringLiteral("Cycle period"),
        QStringLiteral("Latitude")};

    SnowConfig modified = defaults;
    modified.snowballEnabled = false;
    modified.snowballScale = 1.55f;
    modified.cursorShoveEnabled = false;
    modified.cursorShoveForce = 1.65f;
    modified.weatherCycleEnabled = false;
    modified.weatherCyclePeriodMin = 42;
    modified.weatherSyncEnabled = false;
    modified.weatherLatitude = QStringLiteral("45.5000");
    dialog.setConfig(modified);

    for (const QString &title : gatedRowTitles) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QVERIFY2(row != nullptr, qPrintable(title));
        QToolButton *resetBtn = findResetButtonInRow(row);
        QVERIFY2(resetBtn != nullptr, qPrintable(title));
        QVERIFY2(!row->isEnabled(), qPrintable(QStringLiteral("Gated row should be disabled: ") + title));
        QVERIFY2(!resetBtn->isHidden(),
                 qPrintable(QStringLiteral("Modified reset should remain visible: ") + title));
        QVERIFY2(!resetBtn->isEnabled(),
                 qPrintable(QStringLiteral("Reset must be disabled while parent is off: ") + title));
    }

    SnowConfig parentsOn = modified;
    parentsOn.snowballEnabled = true;
    parentsOn.cursorShoveEnabled = true;
    parentsOn.weatherCycleEnabled = true;
    parentsOn.weatherSyncEnabled = true;
    dialog.setConfig(parentsOn);

    for (const QString &title : gatedRowTitles) {
        QFrame *row = findSettingRowByTitle(dialog, title);
        QVERIFY2(row != nullptr, qPrintable(title));
        QToolButton *resetBtn = findResetButtonInRow(row);
        QVERIFY2(resetBtn != nullptr, qPrintable(title));
        QVERIFY2(row->isEnabled(), qPrintable(QStringLiteral("Gated row should be enabled: ") + title));
        QVERIFY2(!resetBtn->isHidden(),
                 qPrintable(QStringLiteral("Modified reset should remain visible: ") + title));
        QVERIFY2(resetBtn->isEnabled(),
                 qPrintable(QStringLiteral("Reset must be enabled while parent is on: ") + title));
    }
}

void TestLinuxSnowGui::testSearchEscapeEventFilter()
{
    SnowConfig defaults;
    TestableSettingsDialog dialog(defaults);
    QLineEdit *searchEdit = findSearchEdit(dialog);
    QVERIFY(searchEdit != nullptr);

    searchEdit->setText(QStringLiteral("wind"));
    QKeyEvent clearEvent(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QVERIFY(dialog.invokeEventFilter(searchEdit, &clearEvent));
    QVERIFY(searchEdit->text().isEmpty());

    QKeyEvent propagateEvent(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QVERIFY(!dialog.invokeEventFilter(searchEdit, &propagateEvent));
    QVERIFY(searchEdit->text().isEmpty());
}

void TestLinuxSnowGui::testTextFlushValidationOnHide()
{
    SnowConfig cfg;
    cfg.weatherSyncEnabled = true;
    cfg.weatherLatitude = QStringLiteral("52.5200");
    cfg.weatherLongitude = QStringLiteral("13.4050");
    SettingsDialog dialog(cfg);

    QFrame *latRow = findSettingRowByTitle(dialog, QStringLiteral("Latitude"));
    QFrame *lonRow = findSettingRowByTitle(dialog, QStringLiteral("Longitude"));
    QFrame *statusRow = findSettingRowByTitle(dialog, QStringLiteral("Weather status"));
    QVERIFY(latRow != nullptr);
    QVERIFY(lonRow != nullptr);
    QVERIFY(statusRow != nullptr);
    QLineEdit *latEdit = findLineEditInRow(latRow);
    QLineEdit *lonEdit = findLineEditInRow(lonRow);
    QVERIFY(latEdit != nullptr);
    QVERIFY(lonEdit != nullptr);
    QLabel *statusLabel = nullptr;
    for (QLabel *label : statusRow->findChildren<QLabel *>()) {
        if (label->objectName() == QStringLiteral("statusPill")) {
            statusLabel = label;
            break;
        }
    }
    QVERIFY(statusLabel != nullptr);

    QSignalSpy spy(&dialog, &SettingsDialog::configChanged);

    dialog.show();
    QCoreApplication::processEvents();
    latEdit->setText(QStringLiteral("45."));
    lonEdit->setText(QStringLiteral("999.0"));
    dialog.hide();
    QCoreApplication::processEvents();

    QCOMPARE(spy.count(), 0);
    QCOMPARE(latEdit->text(), QStringLiteral("52.5200"));
    QCOMPARE(lonEdit->text(), QStringLiteral("13.4050"));
    QVERIFY(statusLabel->text().contains(QStringLiteral("Invalid"), Qt::CaseInsensitive));
    QVERIFY(statusLabel->text().contains(QStringLiteral("Latitude"), Qt::CaseInsensitive));
    QVERIFY(statusLabel->text().contains(QStringLiteral("Longitude"), Qt::CaseInsensitive));

    QCheckBox *perfCheck = findSettingSwitch(dialog, QStringLiteral("Performance diagnostics"));
    QVERIFY(perfCheck != nullptr);
    perfCheck->setChecked(true);
    QCOMPARE(spy.count(), 1);
    const SnowConfig afterInvalid = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(afterInvalid.weatherLatitude, QStringLiteral("52.5200"));
    QCOMPARE(afterInvalid.weatherLongitude, QStringLiteral("13.4050"));
    QVERIFY(afterInvalid.perfDebugEnabled);

    dialog.setConfig(cfg);
    spy.clear();
    dialog.show();
    QCoreApplication::processEvents();
    latEdit->setText(QStringLiteral("48.8566"));
    lonEdit->setText(QStringLiteral("2.3522"));
    dialog.close();
    QCoreApplication::processEvents();

    QCOMPARE(spy.count(), 1);
    const SnowConfig afterValid = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(afterValid.weatherLatitude, QStringLiteral("48.8566"));
    QCOMPARE(afterValid.weatherLongitude, QStringLiteral("2.3522"));
}

void TestLinuxSnowGui::testSetConfigRefreshesPresetCombo()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QByteArray oldXdg = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());

    SnowConfig defaults;
    SettingsDialog dialog(defaults);

    QComboBox *presetCombo = nullptr;
    for (QComboBox *combo : dialog.findChildren<QComboBox *>()) {
        if (combo->count() > 0 && combo->itemText(0) == QStringLiteral("Apply Preset...")) {
            presetCombo = combo;
            break;
        }
    }
    QVERIFY(presetCombo != nullptr);
    auto hasPresetData = [presetCombo](const QString &name) {
        for (int i = 0; i < presetCombo->count(); ++i) {
            if (presetCombo->itemData(i).toString() == name) {
                return true;
            }
        }
        return false;
    };

    const QString presetName = QStringLiteral("ExternalP1APreset");
    QVERIFY(!hasPresetData(presetName));
    QVERIFY(SnowConfig::saveCustomPreset(presetName, defaults));
    dialog.setConfig(defaults);
    QVERIFY(hasPresetData(presetName));

    QVERIFY(SnowConfig::deleteCustomPreset(presetName));
    dialog.setConfig(defaults);
    QVERIFY(!hasPresetData(presetName));

    if (oldXdg.isEmpty()) {
        qunsetenv("XDG_CONFIG_HOME");
    } else {
        qputenv("XDG_CONFIG_HOME", oldXdg);
    }
}

void TestLinuxSnowGui::testHeaderButtonsAndCalmDriftGustHint()
{
    SnowConfig defaults;
    SettingsDialog dialog(defaults);

    QPushButton *armBtn = nullptr;
    QPushButton *installBtn = nullptr;
    for (QPushButton *pb : dialog.findChildren<QPushButton *>()) {
        if (pb->text() == QStringLiteral("Arm Now")) {
            armBtn = pb;
        } else if (pb->text() == QStringLiteral("Install / Reload KWin 6 Bridge")) {
            installBtn = pb;
        }
    }
    QVERIFY(armBtn != nullptr);
    QVERIFY(installBtn != nullptr);
    QVERIFY(!armBtn->autoDefault());
    QVERIFY(!armBtn->isDefault());
    QVERIFY(!installBtn->autoDefault());
    QVERIFY(!installBtn->isDefault());

    QFrame *gustRow = findSettingRowByTitle(dialog, QStringLiteral("Auto gusts"));
    QVERIFY(gustRow != nullptr);
    QPushButton *gustBtn = nullptr;
    for (QPushButton *pb : gustRow->findChildren<QPushButton *>()) {
        if (pb->text() == QStringLiteral("Blow Gust")) {
            gustBtn = pb;
            break;
        }
    }
    QVERIFY(gustBtn != nullptr);
    QVERIFY(gustRow->isEnabled());
    QVERIFY(gustBtn->isEnabled());

    SnowConfig calm = defaults;
    calm.windMode = 3;
    dialog.setConfig(calm);
    QVERIFY(!gustRow->isEnabled());
    QVERIFY(!gustBtn->isEnabled());
    QVERIFY(gustBtn->toolTip().contains(QStringLiteral("Calm Drift")));
    QVERIFY(gustRow->toolTip().contains(QStringLiteral("Calm Drift")));
    QLabel *hint = gustRow->findChild<QLabel *>(QStringLiteral("rowHint"));
    QVERIFY(hint != nullptr);
    QVERIFY(hint->text().contains(QStringLiteral("Calm Drift")));
}

void TestLinuxSnowGui::testGroupGSettingsConfigHardening()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QByteArray oldXdg = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());

    // 1. Custom presets cannot shadow built-in names/aliases (resolvePreset matches
    //    built-ins first, so such a preset would be unreachable).
    QString canonical;
    QVERIFY(SnowConfig::isBuiltInPresetName(QStringLiteral("default"), &canonical));
    QCOMPARE(canonical, QStringLiteral("Classic Snowfall"));
    QVERIFY(SnowConfig::isBuiltInPresetName(QStringLiteral("BLIZZARD")));
    QVERIFY(!SnowConfig::isBuiltInPresetName(QStringLiteral("My Winter")));
    QVERIFY(!SnowConfig::saveCustomPreset(QStringLiteral("blizzard"), SnowConfig{}));
    QVERIFY(SnowConfig::saveCustomPreset(QStringLiteral("My Winter"), SnowConfig{}));
    QVERIFY(SnowConfig::deleteCustomPreset(QStringLiteral("My Winter")));

    // 2. The configured battery preset survives a preset-list refresh (the old code
    //    left the combo on Auto, which the next unrelated edit persisted as "").
    SnowConfig defaults;
    defaults.batteryPreset = QStringLiteral("Blizzard");
    SettingsDialog dialog(defaults);
    QComboBox *batteryCombo = nullptr;
    for (QComboBox *combo : dialog.findChildren<QComboBox *>()) {
        if (combo->count() > 0 &&
            combo->itemText(0) == QStringLiteral("Auto (Reduced Density & 60 FPS)")) {
            batteryCombo = combo;
            break;
        }
    }
    QVERIFY(batteryCombo != nullptr);
    QCOMPARE(batteryCombo->currentData().toString(), QStringLiteral("Blizzard"));
    QVERIFY(SnowConfig::saveCustomPreset(QStringLiteral("Zz Winter"), SnowConfig{}));
    dialog.refreshPresetLists();
    QCOMPARE(batteryCombo->currentData().toString(), QStringLiteral("Blizzard"));
    QVERIFY(SnowConfig::deleteCustomPreset(QStringLiteral("Zz Winter")));

    // 3. Arbitrary maxFps caps keep a dynamic Custom entry through sync.
    SnowConfig cfg75 = defaults;
    cfg75.maxFps = 75;
    dialog.setConfig(cfg75);
    QComboBox *fpsCombo = nullptr;
    for (QComboBox *combo : dialog.findChildren<QComboBox *>()) {
        if (combo->findData(75) >= 0 && combo->itemData(combo->findData(75)).toInt() == 75) {
            fpsCombo = combo;
            break;
        }
    }
    QVERIFY(fpsCombo != nullptr);
    QCOMPARE(fpsCombo->currentData().toInt(), 75);
    SnowConfig cfg120 = defaults;
    cfg120.maxFps = 120;
    dialog.setConfig(cfg120);
    QCOMPARE(fpsCombo->currentData().toInt(), 120);
    QCOMPARE(fpsCombo->findData(75), -1);

    // 4. Version-less imports parse with the CURRENT schema instead of v1 (which
    //    silently dropped every v2+ key).
    QJsonObject versionless;
    versionless["accumulationHeightLimit"] = 57.0;
    versionless["meltRate"] = 0.02;
    versionless["maxFps"] = 75;
    const SnowConfig currentParsed = SnowConfig::fromJsonObjectCurrentSchema(versionless);
    QCOMPARE(currentParsed.accumulationHeightLimit, 57.0f);
    QCOMPARE(currentParsed.meltRate, 0.02f);
    QCOMPARE(currentParsed.maxFps, 75);
    const SnowConfig legacyParsed = SnowConfig::fromJsonObject(versionless);
    QCOMPARE(legacyParsed.accumulationHeightLimit, SnowConfig{}.accumulationHeightLimit);
    QCOMPARE(legacyParsed.meltRate, SnowConfig{}.meltRate);
    QCOMPARE(legacyParsed.maxFps, SnowConfig{}.maxFps);

    // 5. A corrupt config file is backed up and load() reports failure while
    //    returning defaults.
    QDir().mkpath(tempDir.path() + QStringLiteral("/linux-snow"));
    {
        QFile bad(tempDir.path() + QStringLiteral("/linux-snow/config.json"));
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("this is not json");
    }
    bool loadOk = true;
    const SnowConfig loaded = SnowConfig::load(&loadOk);
    QVERIFY(!loadOk);
    QCOMPARE(loaded, SnowConfig{});
    const QStringList backups =
        QDir(tempDir.path() + QStringLiteral("/linux-snow"))
            .entryList({QStringLiteral("config.json.bak-*")}, QDir::Files);
    QCOMPARE(backups.size(), 1);

    // 6. Desktop-entry Exec quoting.
    QCOMPARE(quoteDesktopExecArg(QStringLiteral("/usr/bin/linux-snow")),
             QStringLiteral("/usr/bin/linux-snow"));
    QCOMPARE(quoteDesktopExecArg(QStringLiteral("/opt/My Apps/linux snow")),
             QStringLiteral("\"/opt/My Apps/linux snow\""));
    QCOMPARE(quoteDesktopExecArg(QStringLiteral("/opt/a\"b/linux-snow")),
             QStringLiteral("\"/opt/a\\\"b/linux-snow\""));

    // 7. CLI overrides disable the affected Settings controls with an explanation.
    dialog.setCliOverrides(0, true);
    dialog.setConfig(cfg75);
    QCheckBox *computeCheck = nullptr;
    QCheckBox *perfDebugCheck = nullptr;
    for (QCheckBox *cb : dialog.findChildren<QCheckBox *>()) {
        if (cb->toolTip().contains(QStringLiteral("--no-compute"))) {
            computeCheck = cb;
        } else if (cb->toolTip().contains(QStringLiteral("--perf-debug"))) {
            perfDebugCheck = cb;
        }
    }
    QVERIFY(computeCheck != nullptr);
    QVERIFY(perfDebugCheck != nullptr);
    QVERIFY(!computeCheck->isEnabled());
    QVERIFY(!perfDebugCheck->isEnabled());
    QVERIFY(!computeCheck->toolTip().isEmpty());
    QVERIFY(!perfDebugCheck->toolTip().isEmpty());
    // Clearing the overrides re-enables the controls.
    dialog.setCliOverrides(-1, false);
    dialog.setConfig(cfg75);
    QVERIFY(computeCheck->isEnabled());
    QVERIFY(perfDebugCheck->isEnabled());
    QVERIFY(computeCheck->toolTip().isEmpty());

    // 8. Accessibility: interactive row controls carry accessible names.
    const QList<QSlider *> sliders = dialog.findChildren<QSlider *>();
    QVERIFY(!sliders.isEmpty());
    for (const QSlider *slider : sliders) {
        QVERIFY2(!slider->accessibleName().isEmpty(),
                 qPrintable(QStringLiteral("slider without accessibleName: %1")
                                .arg(slider->objectName())));
    }

    if (oldXdg.isEmpty()) {
        qunsetenv("XDG_CONFIG_HOME");
    } else {
        qputenv("XDG_CONFIG_HOME", oldXdg);
    }
}

void TestLinuxSnowGui::testConfigV13SettingsRows()
{
    SnowConfig defaults;
    SettingsDialog dialog(defaults);
    QSignalSpy spy(&dialog, &SettingsDialog::configChanged);

    auto rowFor = [&](const QString &title) -> QFrame * {
        QFrame *row = findSettingRowByTitle(dialog, title);
        if (!row) {
            QTest::qFail(qPrintable(QStringLiteral("Missing row: ") + title), __FILE__, __LINE__);
        }
        return row;
    };
    auto sliderFor = [&](const QString &title) -> QSlider * {
        QSlider *slider = findSliderInRow(rowFor(title));
        if (!slider) {
            QTest::qFail(qPrintable(QStringLiteral("Missing slider: ") + title), __FILE__, __LINE__);
        }
        return slider;
    };

    // New v13 rows exist with expected ranges/defaults and hidden reset buttons.
    struct SliderSpec {
        QString title;
        int minVal;
        int maxVal;
        int value;
    };
    const std::vector<SliderSpec> specs = {
        {QStringLiteral("Snow pile amount"), 35, 250, 100},
        {QStringLiteral("Window pile limit"), 0, 120, 18},
        {QStringLiteral("Gust strength"), 25, 200, 100},
        {QStringLiteral("Gust cooldown"), 8, 180, 45},
        {QStringLiteral("Gust duration"), 10, 100, 42}};
    for (const SliderSpec &spec : specs) {
        QFrame *row = rowFor(spec.title);
        QVERIFY2(row->isEnabled(), qPrintable(QStringLiteral("Row disabled at defaults: ") + spec.title));
        QSlider *slider = sliderFor(spec.title);
        QCOMPARE(slider->minimum(), spec.minVal);
        QCOMPARE(slider->maximum(), spec.maxVal);
        QCOMPARE(slider->value(), spec.value);
        QVERIFY(!slider->accessibleName().isEmpty());
        QToolButton *reset = findResetButtonInRow(row);
        QVERIFY2(reset != nullptr, qPrintable(spec.title));
        QVERIFY2(reset->isHidden(), qPrintable(QStringLiteral("Reset visible at defaults: ") + spec.title));
    }
    QFrame *persistRow = rowFor(QStringLiteral("Remember snow between restarts"));
    QCheckBox *persistSwitch = findSwitchInRow(persistRow);
    QVERIFY(persistSwitch != nullptr);
    QVERIFY(persistSwitch->isChecked());
    QVERIFY(findResetButtonInRow(persistRow) != nullptr);
    QVERIFY(findResetButtonInRow(persistRow)->isHidden());

    auto valueLabelFor = [&](const QString &title) -> QLabel * {
        QFrame *row = rowFor(title);
        QList<QLabel *> labels = row->findChildren<QLabel *>(QStringLiteral("valuePill"));
        return labels.isEmpty() ? static_cast<QLabel *>(nullptr) : labels.first();
    };
    QVERIFY(valueLabelFor(QStringLiteral("Snow pile amount")) != nullptr);
    QCOMPARE(valueLabelFor(QStringLiteral("Snow pile amount"))->text(), QStringLiteral("1.00x"));
    QVERIFY(valueLabelFor(QStringLiteral("Window pile limit")) != nullptr);
    QCOMPARE(valueLabelFor(QStringLiteral("Window pile limit"))->text(), QStringLiteral("18 px"));
    QCOMPARE(valueLabelFor(QStringLiteral("Gust strength"))->text(), QStringLiteral("100%"));
    QCOMPARE(valueLabelFor(QStringLiteral("Gust cooldown"))->text(), QStringLiteral("45 s"));
    QCOMPARE(valueLabelFor(QStringLiteral("Gust duration"))->text(), QStringLiteral("4.2 s"));

    // setConfig reflects non-default values and exposes per-row resets.
    SnowConfig modified = defaults;
    modified.accumulationGain = 1.75f;
    modified.windowPileHeightLimit = 22.0f;
    modified.persistAccumulation = false;
    modified.autoGustStrength = 1.5f;
    modified.autoGustCooldownSec = 60.0f;
    modified.autoGustDurationSec = 3.5f;
    dialog.setConfig(modified);
    QCOMPARE(sliderFor(QStringLiteral("Snow pile amount"))->value(), 175);
    QCOMPARE(sliderFor(QStringLiteral("Window pile limit"))->value(), 22);
    QCOMPARE(sliderFor(QStringLiteral("Gust strength"))->value(), 150);
    QCOMPARE(sliderFor(QStringLiteral("Gust cooldown"))->value(), 60);
    QCOMPARE(sliderFor(QStringLiteral("Gust duration"))->value(), 35);
    QCOMPARE(valueLabelFor(QStringLiteral("Window pile limit"))->text(), QStringLiteral("22 px"));
    QVERIFY(!findSwitchInRow(persistRow)->isChecked());
    for (const QString &title : {QStringLiteral("Snow pile amount"),
                                 QStringLiteral("Window pile limit"),
                                 QStringLiteral("Gust strength"),
                                 QStringLiteral("Gust cooldown"),
                                 QStringLiteral("Gust duration"),
                                 QStringLiteral("Remember snow between restarts")}) {
        QToolButton *reset = findResetButtonInRow(rowFor(title));
        QVERIFY2(reset != nullptr && !reset->isHidden(),
                 qPrintable(QStringLiteral("Reset hidden while modified: ") + title));
    }

    // Slider/switch write-back maps ranges and round-trips through configChanged.
    dialog.setConfig(defaults);
    spy.clear();
    sliderFor(QStringLiteral("Snow pile amount"))->setValue(175);
    QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 500);
    SnowConfig emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QVERIFY(std::abs(emitted.accumulationGain - 1.75f) < 1e-4f);

    dialog.setConfig(defaults);
    spy.clear();
    sliderFor(QStringLiteral("Window pile limit"))->setValue(22);
    QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 500);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QVERIFY(std::abs(emitted.windowPileHeightLimit - 22.0f) < 1e-4f);

    dialog.setConfig(defaults);
    spy.clear();
    sliderFor(QStringLiteral("Gust strength"))->setValue(150);
    QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 500);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QVERIFY(std::abs(emitted.autoGustStrength - 1.5f) < 1e-4f);
    dialog.setConfig(defaults);
    spy.clear();
    sliderFor(QStringLiteral("Gust cooldown"))->setValue(60);
    QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 500);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QVERIFY(std::abs(emitted.autoGustCooldownSec - 60.0f) < 1e-4f);
    dialog.setConfig(defaults);
    spy.clear();
    sliderFor(QStringLiteral("Gust duration"))->setValue(35);
    QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 500);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QVERIFY(std::abs(emitted.autoGustDurationSec - 3.5f) < 1e-4f);

    dialog.setConfig(defaults);
    spy.clear();
    QCheckBox *persist = findSwitchInRow(rowFor(QStringLiteral("Remember snow between restarts")));
    QVERIFY(persist != nullptr);
    persist->setChecked(false);
    QCOMPARE(spy.count(), 1);
    emitted = spy.takeFirst().at(0).value<SnowConfig>();
    QCOMPARE(emitted.persistAccumulation, false);
    dialog.setConfig(modified);
    QVERIFY(!findSwitchInRow(rowFor(QStringLiteral("Remember snow between restarts")))->isChecked());
    dialog.setConfig(defaults);
    QVERIFY(findSwitchInRow(rowFor(QStringLiteral("Remember snow between restarts")))->isChecked());

    // Enable gating: auto-gust rows follow autoGustsEnabled; window pile limit follows window snow.
    SnowConfig gustsOff = defaults;
    gustsOff.autoGustsEnabled = false;
    dialog.setConfig(gustsOff);
    for (const QString &title : {QStringLiteral("Gust strength"),
                                 QStringLiteral("Gust cooldown"),
                                 QStringLiteral("Gust duration")}) {
        QVERIFY2(!rowFor(title)->isEnabled(),
                 qPrintable(QStringLiteral("Gust row should be disabled: ") + title));
    }
    SnowConfig windowOff = defaults;
    windowOff.windowSnowEnabled = false;
    dialog.setConfig(windowOff);
    QVERIFY(!rowFor(QStringLiteral("Window pile limit"))->isEnabled());

    // Per-row resets restore only their own config field.
    using FieldReset = std::function<void(SnowConfig &)>;
    const std::vector<std::pair<QString, FieldReset>> resetSpecs = {
        {QStringLiteral("Snow pile amount"), [](SnowConfig &c) { c.accumulationGain = 1.0f; }},
        {QStringLiteral("Window pile limit"), [](SnowConfig &c) { c.windowPileHeightLimit = 18.0f; }},
        {QStringLiteral("Remember snow between restarts"),
         [](SnowConfig &c) { c.persistAccumulation = true; }},
        {QStringLiteral("Gust strength"), [](SnowConfig &c) { c.autoGustStrength = 1.0f; }},
        {QStringLiteral("Gust cooldown"), [](SnowConfig &c) { c.autoGustCooldownSec = 45.0f; }},
        {QStringLiteral("Gust duration"), [](SnowConfig &c) { c.autoGustDurationSec = 4.2f; }}};
    for (const auto &spec : resetSpecs) {
        dialog.setConfig(modified);
        QFrame *row = rowFor(spec.first);
        QToolButton *reset = findResetButtonInRow(row);
        QVERIFY2(reset != nullptr, qPrintable(spec.first));
        QVERIFY2(!reset->isHidden(), qPrintable(QStringLiteral("Reset hidden: ") + spec.first));
        spy.clear();
        Q_EMIT reset->clicked(false);
        QCOMPARE(spy.count(), 1);
        const SnowConfig after = spy.takeFirst().at(0).value<SnowConfig>();
        SnowConfig expected = modified;
        spec.second(expected);
        QVERIFY2(after == expected,
                 qPrintable(QStringLiteral("Reset did not target only its own field: ") + spec.first));
    }

    dialog.setConfig(defaults);
    spy.clear();
    QFrame *tintRow = rowFor(QStringLiteral("Tint tree & snowman with accent"));
    QCheckBox *tintSwitch = findSwitchInRow(tintRow);
    QVERIFY(tintSwitch != nullptr);
    QVERIFY(!tintSwitch->isChecked());
    QVERIFY(tintRow->isEnabled());
    QVERIFY(findResetButtonInRow(tintRow)->isHidden());
    tintSwitch->setChecked(true);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).value<SnowConfig>().tintDecorWithAccent, true);

    SnowConfig noScene = defaults;
    noScene.treeEnabled = false;
    noScene.snowmanEnabled = false;
    dialog.setConfig(noScene);
    QVERIFY(!tintRow->isEnabled());

    SnowConfig tinted = defaults;
    tinted.tintDecorWithAccent = true;
    dialog.setConfig(tinted);
    QToolButton *tintReset = findResetButtonInRow(tintRow);
    QVERIFY(tintReset != nullptr && !tintReset->isHidden());
    spy.clear();
    Q_EMIT tintReset->clicked(false);
    QCOMPARE(spy.count(), 1);
    QVERIFY(spy.takeFirst().at(0).value<SnowConfig>() == defaults);

    dialog.setConfig(defaults);
    spy.clear();
    QCheckBox *shoveSw = findSwitchInRow(rowFor(QStringLiteral("Shovel with cursor")));
    QCheckBox *meltSw = findSwitchInRow(rowFor(QStringLiteral("Melt snow under cursor")));
    QVERIFY(shoveSw != nullptr && meltSw != nullptr);
    QVERIFY(shoveSw->isChecked() && !meltSw->isChecked());
    meltSw->setChecked(true);
    QCOMPARE(spy.count(), 1);
    SnowConfig afterMelt = spy.takeFirst().at(0).value<SnowConfig>();
    QVERIFY(afterMelt.cursorMeltEnabled && !afterMelt.cursorShoveEnabled);
    QVERIFY(!shoveSw->isChecked() && meltSw->isChecked());
    shoveSw->setChecked(true);
    QCOMPARE(spy.count(), 1);
    SnowConfig afterShove = spy.takeFirst().at(0).value<SnowConfig>();
    QVERIFY(afterShove.cursorShoveEnabled && !afterShove.cursorMeltEnabled);
    QVERIFY(shoveSw->isChecked() && !meltSw->isChecked());
}

QTEST_MAIN(TestLinuxSnowGui)
#include "test_gui.moc"
