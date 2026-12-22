#pragma once

#include "Config.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QString>
#include <QStringList>
#include <QToolButton>
#include <functional>
#include <vector>

class QCloseEvent;
class QHBoxLayout;
class QHideEvent;
class QTimer;
class QVBoxLayout;

class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SettingsDialog(const SnowConfig &initialConfig, QWidget *parent = nullptr);

    void setConfig(const SnowConfig &config);
    void setPaused(bool paused);
    void refreshMonitorChoices();
    void setKWinBridgeConnected(bool connected);
    void setAssetsStatusText(const QString &statusText);
    void setRendererInfoText(const QString &rendererText);
    void setPowerStatusText(const QString &powerText);
    void setWeatherStatusText(const QString &statusText);
    void setPerfStatsText(const QString &perfText);
    void setPerfHealthHint(bool hasWarning, const QString &hintText, int recommendedHz);
    void setDiagnosticsProvider(std::function<QString()> provider);
    // Reflects active CLI overrides (--compute/--no-compute, --perf-debug) so the
    // Settings controls can show why they cannot change the value this run.
    // computeOverride: -1 follow config, 0 forced off, 1 forced on.
    void setCliOverrides(int computeOverride, bool perfDebugOverride);
    // Test seams for preset interaction prompts. The default implementations show
    // QMessageBox dialogs; tests install deterministic handlers instead.
    void setPresetConfirmHandler(std::function<bool(const QString &title, const QString &text)> handler);
    void setPresetWarningHandler(std::function<void(const QString &title, const QString &text)> handler);
    // Test/refresh hook: rebuilds both preset choice lists (main + battery) exactly
    // as the save/delete handlers do, without their interactive dialogs.
    void refreshPresetLists();
    QString buildDiagnosticsText() const;

    Q_SIGNALS:
    void configChanged(const SnowConfig &config);
    void clearSnowRequested();
    void reloadAssetsRequested();
    void refreshWeatherRequested();
    void clearWeatherCacheRequested();
    void triggerReindeerRequested();
    void triggerGustRequested();
    void armSnowballRequested();
    void presetSelected(const QString &name);
    void togglePauseRequested();
    void quitRequested();
    void customPresetsChanged();

protected:
    void hideEvent(QHideEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    std::function<QString()> m_diagnosticsProvider;
    int m_cliComputeOverride = -1;
    bool m_cliPerfDebugOverride = false;
    void commitConfigImmediately();
    std::function<bool(const QString &, const QString &)> m_presetConfirmHandler;
    std::function<void(const QString &, const QString &)> m_presetWarningHandler;
    bool confirmPreset(const QString &title, const QString &text);
    void warnPreset(const QString &title, const QString &text);
    void buildUi();
    void buildSnowWindPage(QVBoxLayout *page);
    void buildPilingIciclesPage(QVBoxLayout *page);
    void buildDecorLightsPage(QVBoxLayout *page);
    void buildSleighGiftsPage(QVBoxLayout *page);
    void buildPerfSystemPage(QVBoxLayout *page);
    QVBoxLayout *makeSection(QVBoxLayout *targetCol, const QString &title, QWidget *headerRightWidget = nullptr);
    void addResetButton(QHBoxLayout *rowLayout,
                        std::function<bool(const SnowConfig &, const SnowConfig &)> isModified,
                        std::function<void(SnowConfig &)> resetFn);
    QFrame *addSettingRow(int catIndex,
                          QVBoxLayout *containerLayout,
                          const QString &title,
                          const QString &hint,
                          const QString &tooltip,
                          const QString &extraKeywords,
                          std::function<void(QWidget *, QHBoxLayout *)> buildControls,
                          std::function<bool(const SnowConfig &, const SnowConfig &)> isModified = nullptr,
                          std::function<void(SnowConfig &)> resetFn = nullptr,
                          bool isLastRow = false,
                          bool indented = false);
    QFrame *addSliderRow(int catIndex,
                         QVBoxLayout *containerLayout,
                         const QString &title,
                         const QString &hint,
                         const QString &tooltip,
                         const QString &keywords,
                         int minVal,
                         int maxVal,
                         QSlider **outSlider,
                         QLabel **outLabel,
                         std::function<bool(const SnowConfig &, const SnowConfig &)> isModified,
                         std::function<void(SnowConfig &)> resetFn,
                         bool isLastRow = false,
                         bool indented = false);
    QFrame *addSwitchRow(int catIndex,
                         QVBoxLayout *containerLayout,
                         const QString &title,
                         const QString &hint,
                         const QString &tooltip,
                         const QString &keywords,
                         QCheckBox **outCheck,
                         std::function<bool(const SnowConfig &, const SnowConfig &)> isModified,
                         std::function<void(SnowConfig &)> resetFn,
                         bool isLastRow = false,
                         bool indented = false);
    void setFeatureRowEnabled(QFrame *row, bool parentEnabled);
    void applyTheme();
    void updateNavIcons();
    void selectCategory(int index);
    void applySearchFilter(const QString &query);
    void updateResetButtons();
    void refreshPresetChoices();
    void refreshBatteryPresetChoices();
    void syncWidgetsFromConfig();
    void emitUpdatedConfig(bool immediate = true);
    void flushPendingTextInputs();
    void flushDirtyConfig();
    void showWeatherValidationStatus(const QString &message);

    static QString autostartFilePath();
    static bool isAutostartEnabled();
    static bool setAutostartEnabled(bool enabled);
    static QString findKWinBridgeInstaller();
    void installOrReloadKWinBridge();

    SnowConfig m_config;
    bool m_updatingUi = false;
    bool m_applyingTheme = false;
    bool m_appliedAccentSync = false;
    QString m_appliedCustomAccent;
    bool m_configDirty = false;
    int m_activeCategory = 0;
    QTimer *m_updateTimer = nullptr;
    QStringList m_cachedPresets;
    bool m_autostartEnabledCached = false;

    struct ResetBinding {
        QToolButton *button = nullptr;
        std::function<bool(const SnowConfig &, const SnowConfig &)> isModified;
        std::function<void(SnowConfig &)> reset;
    };
    std::vector<ResetBinding> m_resetBindings;

    struct SearchableRow {
        int categoryIndex = 0;
        QWidget *rowWidget = nullptr;
        QString searchText;
    };
    std::vector<SearchableRow> m_searchableRows;

    struct CategoryNavEntry {
        QPushButton *navButton = nullptr;
        QLabel *iconLabel = nullptr;
        QLabel *badgeLabel = nullptr;
        QWidget *pageWidget = nullptr;
        QLabel *searchHeaderLabel = nullptr;
        int iconKind = 0;
    };
    std::vector<CategoryNavEntry> m_categories;
    std::vector<QWidget *> m_sections;

    // Header & Footer Controls
    QLineEdit *m_searchEdit = nullptr;
    QScrollArea *m_scrollArea = nullptr;
    QFrame *m_searchBanner = nullptr;
    QLabel *m_searchBannerLabel = nullptr;
    QLabel *m_emptySearchLabel = nullptr;
    QPushButton *m_deletePresetBtn = nullptr;
    QComboBox *m_loadPresetCombo = nullptr;
    QPushButton *m_pauseBtn = nullptr;
    QPushButton *m_resetDefaultsBtn = nullptr;

    // Dependent Rows (indented & enabled/disabled cleanly without nested boxes)
    QFrame *m_gustsRow = nullptr;
    QFrame *m_windowSnowRow = nullptr;
    QFrame *m_windowShakeRow = nullptr;
    QFrame *m_taskbarOffsetRow = nullptr;
    QFrame *m_topIciclesRow = nullptr;
    QFrame *m_windowIciclesRow = nullptr;
    QFrame *m_icicleScaleRow = nullptr;
    QFrame *m_treeLeftRow = nullptr;
    QFrame *m_treeWindRow = nullptr;
    QFrame *m_snowmanCornerRow = nullptr;
    QFrame *m_snowmanWindRow = nullptr;
    QFrame *m_treeScaleRow = nullptr;
    QFrame *m_tintDecorAccentRow = nullptr;
    QFrame *m_lightsThemeRow = nullptr;
    QFrame *m_lightsScaleRow = nullptr;
    QFrame *m_twinkleRow = nullptr;
    QFrame *m_lightsWindRow = nullptr;
    QFrame *m_audioReactiveRow = nullptr;
    QFrame *m_audioSensitivityRow = nullptr;
    QFrame *m_sleighIntervalRow = nullptr;
    QFrame *m_sleighScaleRow = nullptr;
    QFrame *m_giftDropRow = nullptr;
    QFrame *m_giftClickRow = nullptr;
    QFrame *m_giftMaxCountRow = nullptr;
    QFrame *m_giftScaleRow = nullptr;
    QFrame *m_giftFallSpeedRow = nullptr;
    QFrame *m_batteryPresetRow = nullptr;
    QFrame *m_customAccentRow = nullptr;
    QFrame *m_excludedAppsRow = nullptr;
    QFrame *m_dimmedAppsRow = nullptr;
    QFrame *m_dimmedBrightnessRow = nullptr;
    QFrame *m_idleTimeoutRow = nullptr;
    QFrame *m_idleFpsCapRow = nullptr;
    QFrame *m_scheduleStartRow = nullptr;
    QFrame *m_scheduleEndRow = nullptr;
    QFrame *m_weatherCyclePeriodRow = nullptr;
    QFrame *m_weatherIntensityScaleRow = nullptr;
    QFrame *m_weatherAllowBlizzardRow = nullptr;
    QFrame *m_cursorShoveForceRow = nullptr;
    QFrame *m_autoGustStrengthRow = nullptr;
    QFrame *m_autoGustCooldownRow = nullptr;
    QFrame *m_autoGustDurationRow = nullptr;
    QFrame *m_accumulationGainRow = nullptr;
    QFrame *m_windowPileHeightLimitRow = nullptr;
    QFrame *m_windowSnowBoostRow = nullptr;
    QFrame *m_windowMeltScaleRow = nullptr;
    QFrame *m_windowGustRetentionRow = nullptr;
    QFrame *m_windowSlideEnabledRow = nullptr;
    QFrame *m_windowSlideScaleRow = nullptr;
    QFrame *m_snowballScaleRow = nullptr;
    QFrame *m_snowballThrowSpeedRow = nullptr;
    QFrame *m_snowballCooldownMsRow = nullptr;
    QFrame *m_snowballArmTimeoutSecRow = nullptr;
    QFrame *m_adaptiveQualityMinScaleRow = nullptr;
    QFrame *m_adaptiveQualitySensitivityRow = nullptr;
    QFrame *m_weatherLatitudeRow = nullptr;
    QFrame *m_weatherLongitudeRow = nullptr;
    QFrame *m_weatherAutoLocateRow = nullptr;
    QFrame *m_weatherSyncIntervalRow = nullptr;
    QFrame *m_weatherInfluenceRow = nullptr;

    // Category 1: Snow & Wind
    QSlider *m_densitySlider = nullptr;
    QLabel *m_densityLabel = nullptr;

    QSlider *m_flakeScaleSlider = nullptr;
    QLabel *m_flakeScaleLabel = nullptr;
    QComboBox *m_flakeStyleCombo = nullptr;

    QSlider *m_speedSlider = nullptr;
    QLabel *m_speedLabel = nullptr;

    QSlider *m_windSlider = nullptr;
    QLabel *m_windLabel = nullptr;
    QComboBox *m_windModeCombo = nullptr;
    QCheckBox *m_autoGustsCheck = nullptr;
    QSlider *m_autoGustStrengthSlider = nullptr;
    QLabel *m_autoGustStrengthLabel = nullptr;
    QSlider *m_autoGustCooldownSlider = nullptr;
    QLabel *m_autoGustCooldownLabel = nullptr;
    QSlider *m_autoGustDurationSlider = nullptr;
    QLabel *m_autoGustDurationLabel = nullptr;

    QSlider *m_parallaxSlider = nullptr;
    QLabel *m_parallaxLabel = nullptr;

    QSlider *m_repulsionRadiusSlider = nullptr;
    QLabel *m_repulsionRadiusLabel = nullptr;

    QSlider *m_repulsionForceSlider = nullptr;
    QLabel *m_repulsionForceLabel = nullptr;
    QCheckBox *m_cursorAccumCheck = nullptr;

    // Dynamic Weather (Snow & Wind)
    QCheckBox *m_weatherCycleCheck = nullptr;
    QSlider *m_weatherCyclePeriodSlider = nullptr;
    QLabel *m_weatherCyclePeriodLabel = nullptr;
    QSlider *m_weatherIntensityScaleSlider = nullptr;
    QLabel *m_weatherIntensityScaleLabel = nullptr;
    QCheckBox *m_weatherAllowBlizzardCheck = nullptr;

    // Mouse shovel (Snow & Wind)
    QCheckBox *m_cursorShoveCheck = nullptr;
    QSlider *m_cursorShoveForceSlider = nullptr;
    QLabel *m_cursorShoveForceLabel = nullptr;
    QCheckBox *m_cursorMeltCheck = nullptr;

    // Category 2: Piling & Icicles
    QSlider *m_accumLimitSlider = nullptr;
    QLabel *m_accumLimitLabel = nullptr;
    QSlider *m_accumulationGainSlider = nullptr;
    QLabel *m_accumulationGainLabel = nullptr;
    QSlider *m_windowPileHeightLimitSlider = nullptr;
    QLabel *m_windowPileHeightLimitLabel = nullptr;
    QCheckBox *m_persistAccumulationCheck = nullptr;

    QSlider *m_taskbarOffsetSlider = nullptr;
    QLabel *m_taskbarOffsetLabel = nullptr;
    QCheckBox *m_autoTaskbarCheck = nullptr;

    QSlider *m_meltRateSlider = nullptr;
    QLabel *m_meltRateLabel = nullptr;
    QCheckBox *m_linkMeltCheck = nullptr;
    QCheckBox *m_windowSnowCheck = nullptr;
    QCheckBox *m_windowShakeCheck = nullptr;
    QSlider *m_windowSnowBoostSlider = nullptr;
    QLabel *m_windowSnowBoostLabel = nullptr;
    QSlider *m_windowMeltScaleSlider = nullptr;
    QLabel *m_windowMeltScaleLabel = nullptr;
    QSlider *m_windowGustRetentionSlider = nullptr;
    QLabel *m_windowGustRetentionLabel = nullptr;
    QCheckBox *m_windowSlideCheck = nullptr;
    QSlider *m_windowSlideScaleSlider = nullptr;
    QLabel *m_windowSlideScaleLabel = nullptr;
    QCheckBox *m_iciclesCheck = nullptr;
    QCheckBox *m_topIciclesCheck = nullptr;
    QCheckBox *m_windowIciclesCheck = nullptr;
    QSlider *m_icicleScaleSlider = nullptr;
    QLabel *m_icicleScaleLabel = nullptr;

    // Category 3: Decor & Lights
    QPushButton *m_lightsTopCheck = nullptr;
    QPushButton *m_lightsBottomCheck = nullptr;
    QPushButton *m_lightsLeftCheck = nullptr;
    QPushButton *m_lightsRightCheck = nullptr;
    QCheckBox *m_lightsActiveWindowCheck = nullptr;
    QComboBox *m_lightsThemeCombo = nullptr;
    QComboBox *m_lightsPatternCombo = nullptr;
    QSlider *m_lightsScaleSlider = nullptr;
    QLabel *m_lightsScaleLabel = nullptr;
    QCheckBox *m_lightsWindCheck = nullptr;
    QCheckBox *m_audioReactiveCheck = nullptr;
    QSlider *m_audioSensitivitySlider = nullptr;
    QLabel *m_audioSensitivityLabel = nullptr;
    QSlider *m_twinkleSlider = nullptr;
    QLabel *m_twinkleLabel = nullptr;
    QSlider *m_frostSlider = nullptr;
    QLabel *m_frostLabel = nullptr;
    QSlider *m_brightnessSlider = nullptr;
    QLabel *m_brightnessLabel = nullptr;

    QCheckBox *m_treeCheck = nullptr;
    QCheckBox *m_treeWindCheck = nullptr;
    QSlider *m_treeScaleSlider = nullptr;
    QLabel *m_treeScaleLabel = nullptr;
    QCheckBox *m_treeLeftCheck = nullptr;
    QCheckBox *m_snowmanCheck = nullptr;
    QCheckBox *m_snowmanWindCheck = nullptr;
    QComboBox *m_snowmanCornerCombo = nullptr;
    QCheckBox *m_tintDecorAccentCheck = nullptr;

    // Category 4: Sleigh & Gifts
    QCheckBox *m_reindeerCheck = nullptr;
    QCheckBox *m_giftDropCheck = nullptr;
    QCheckBox *m_giftClickCheck = nullptr;
    QPushButton *m_flyReindeerBtn = nullptr;
    QSlider *m_reindeerIntervalSlider = nullptr;
    QLabel *m_reindeerIntervalLabel = nullptr;
    QSlider *m_sleighScaleSlider = nullptr;
    QLabel *m_sleighScaleLabel = nullptr;
    QSlider *m_giftMaxCountSlider = nullptr;
    QLabel *m_giftMaxCountLabel = nullptr;
    QSlider *m_giftScaleSlider = nullptr;
    QLabel *m_giftScaleLabel = nullptr;
    QSlider *m_giftFallSpeedSlider = nullptr;
    QLabel *m_giftFallSpeedLabel = nullptr;

    // Snowball (Sleigh & Gifts)
    QCheckBox *m_snowballCheck = nullptr;
    QSlider *m_snowballScaleSlider = nullptr;
    QLabel *m_snowballScaleLabel = nullptr;
    QSlider *m_snowballThrowSpeedSlider = nullptr;
    QLabel *m_snowballThrowSpeedLabel = nullptr;
    QSlider *m_snowballCooldownMsSlider = nullptr;
    QLabel *m_snowballCooldownMsLabel = nullptr;
    QSlider *m_snowballArmTimeoutSecSlider = nullptr;
    QLabel *m_snowballArmTimeoutSecLabel = nullptr;

    // Category 5: Performance & System
    QCheckBox *m_scheduleCheck = nullptr;
    QComboBox *m_scheduleStartMonthCombo = nullptr;
    QComboBox *m_scheduleStartDayCombo = nullptr;
    QComboBox *m_scheduleEndMonthCombo = nullptr;
    QComboBox *m_scheduleEndDayCombo = nullptr;
    QComboBox *m_maxFpsCombo = nullptr;
    QCheckBox *m_vsyncCheck = nullptr;
    QCheckBox *m_computeShaderCheck = nullptr;
    QComboBox *m_overlayLayerCombo = nullptr;
    QCheckBox *m_decorPrimaryOnlyCheck = nullptr;
    QCheckBox *m_powerAwareCheck = nullptr;
    QCheckBox *m_pauseScreenLockCheck = nullptr;
    QCheckBox *m_idleThrottleCheck = nullptr;
    QSlider *m_idleTimeoutSlider = nullptr;
    QLabel *m_idleTimeoutLabel = nullptr;
    QSlider *m_idleFpsCapSlider = nullptr;
    QLabel *m_idleFpsCapLabel = nullptr;
    QComboBox *m_batteryPresetCombo = nullptr;
    QCheckBox *m_autoPauseMediaCheck = nullptr;
    QCheckBox *m_nightLightCheck = nullptr;
    QCheckBox *m_accentSyncCheck = nullptr;
    QPushButton *m_customAccentBtn = nullptr;
    QLineEdit *m_excludedAppsEdit = nullptr;
    QCheckBox *m_activeDimmingCheck = nullptr;
    QLineEdit *m_dimmedAppsEdit = nullptr;
    QSlider *m_dimmedBrightnessSlider = nullptr;
    QLabel *m_dimmedBrightnessLabel = nullptr;

    // Adaptive Quality & Real Weather (Performance & System)
    QCheckBox *m_adaptiveQualityCheck = nullptr;
    QSlider *m_adaptiveQualityMinScaleSlider = nullptr;
    QLabel *m_adaptiveQualityMinScaleLabel = nullptr;
    QSlider *m_adaptiveQualitySensitivitySlider = nullptr;
    QLabel *m_adaptiveQualitySensitivityLabel = nullptr;
    QCheckBox *m_weatherSyncCheck = nullptr;
    QLineEdit *m_weatherLatitudeEdit = nullptr;
    QLineEdit *m_weatherLongitudeEdit = nullptr;
    QCheckBox *m_weatherAutoLocateCheck = nullptr;
    QSlider *m_weatherSyncIntervalMinSlider = nullptr;
    QLabel *m_weatherSyncIntervalMinLabel = nullptr;
    QSlider *m_weatherInfluenceSlider = nullptr;
    QLabel *m_weatherInfluenceLabel = nullptr;
    QLabel *m_weatherStatusLabel = nullptr;

    QCheckBox *m_autostartCheck = nullptr;
    QFrame *m_monitorsSegGroup = nullptr;
    struct MonitorRowWidgets {
        QString screenName;
        QCheckBox *enabledCheck = nullptr;
        QComboBox *layerCombo = nullptr;
        QComboBox *decorCombo = nullptr;
    };
    std::vector<MonitorRowWidgets> m_monitorRows;
    QStringList m_cachedMonitorSignatures;
    QLabel *m_bridgeStatusLabel = nullptr;
    QPushButton *m_armSnowballBtn = nullptr;
    QPushButton *m_installBridgeBtn = nullptr;
    QLabel *m_rendererStatusLabel = nullptr;
    QLabel *m_powerStatusLabel = nullptr;
    QLabel *m_assetsStatusLabel = nullptr;
    QCheckBox *m_perfDebugCheck = nullptr;
    QLabel *m_perfStatsLabel = nullptr;
    QWidget *m_perfHealthBox = nullptr;
    QLabel *m_perfHealthLabel = nullptr;
    QPushButton *m_matchHzBtn = nullptr;
    QPushButton *m_enableVsyncBtn = nullptr;
    int m_recommendedHz = 0;
};