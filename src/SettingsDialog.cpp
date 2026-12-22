#include "SettingsDialog.h"
#include "DesktopFileUtils.h"
#include "TrayController.h"
#include "WeatherService.h"
#include "ui/SettingsTheme.h"
#include "ui/SettingsWidgets.h"

#include <QAbstractButton>
#include <QSlider>
#include <QSpinBox>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QIcon>
#include <QInputDialog>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLocale>
#include <QMessageBox>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScreen>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStandardPaths>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariant>
#include <cmath>

using namespace LinuxSnowUi;

namespace {

struct CoordinateValidation {
    bool valid = true;
    QString normalized;
    QString error;
};

CoordinateValidation validateCoordinateText(const QString &rawText,
                                             const QString &label,
                                             double minValue,
                                             double maxValue)
{
    const QString trimmed = rawText.trimmed();
    if (trimmed.isEmpty()) {
        return CoordinateValidation{true, QString(), QString()};
    }
    const QString rangeText = QStringLiteral("%1 to %2")
                                  .arg(QString::number(minValue), QString::number(maxValue));
    // Use the canonical WeatherService parser (C locale, strict decimal grammar, finite,
    // range-checked) so the dialog and the service accept exactly the same inputs.
    double value = 0.0;
    if (parseCoordinate(trimmed, &value, minValue, maxValue)) {
        return CoordinateValidation{true, trimmed, QString()};
    }
    double syntaxProbe = 0.0;
    const bool wellFormed = parseCoordinate(trimmed, &syntaxProbe, -1e308, 1e308);
    if (!wellFormed) {
        return CoordinateValidation{
            false,
            QString(),
            QStringLiteral("Invalid %1 value: enter a complete decimal number from %2, "
                           "or leave blank and enable Auto-locate.")
                .arg(label, rangeText)};
    }
    return CoordinateValidation{
        false,
        QString(),
        QStringLiteral("Invalid %1 value: must be between %2 degrees "
                       "(or leave blank and enable Auto-locate).")
            .arg(label, rangeText)};
}

} // namespace

SettingsDialog::SettingsDialog(const SnowConfig &initialConfig, QWidget *parent)
    : QDialog(parent)
    , m_config(initialConfig)
{
    setWindowTitle(QStringLiteral("Linux Snow Settings"));
    setWindowIcon(TrayController::appWindowIcon());
    setMinimumSize(760, 540);
    m_cachedPresets = SnowConfig::listCustomPresets();
    m_autostartEnabledCached = isAutostartEnabled();
    m_updateTimer = new QTimer(this);
    m_updateTimer->setSingleShot(true);
    connect(m_updateTimer, &QTimer::timeout, this, [this]() {
        if (m_configDirty) {
            m_configDirty = false;
            Q_EMIT configChanged(m_config);
        }
    });

    buildUi();
    applyTheme();
    syncWidgetsFromConfig();
    selectCategory(0);

    // Compact 920 x 660 default footprint clamped to screen available geometry
    if (QScreen *scr = QGuiApplication::primaryScreen()) {
        const QSize avail = scr->availableGeometry().size();
        resize(std::min(920, qRound(avail.width() * 0.92)),
               std::min(660, qRound(avail.height() * 0.92)));
    } else {
        resize(920, 660);
    }
}

void SettingsDialog::applyTheme()
{
    if (m_applyingTheme) {
        return;
    }
    m_applyingTheme = true;
    QPalette effectivePal = QGuiApplication::palette();
    if (!m_config.accentColorSync) {
        const QColor customCol(m_config.customAccentColor);
        if (customCol.isValid()) {
            effectivePal.setColor(QPalette::Highlight, customCol);
            effectivePal.setColor(QPalette::HighlightedText,
                                  customCol.lightness() > 145 ? QColor(20, 22, 26) : QColor(255, 255, 255));
        }
    }
    m_appliedAccentSync = m_config.accentColorSync;
    m_appliedCustomAccent = m_config.customAccentColor;
    const QColor disabledText = effectivePal.color(QPalette::Disabled, QPalette::WindowText);
    const QString resetDisabledRule = QStringLiteral(
        "\nQToolButton#resetBtn:disabled {\n"
        "    color: rgba(%1, %2, %3, 115);\n"
        "    background-color: transparent;\n"
        "    border-color: transparent;\n"
        "}\n"
        "QToolButton#resetBtn:hover:disabled {\n"
        "    color: rgba(%1, %2, %3, 115);\n"
        "    background-color: transparent;\n"
        "    border-color: transparent;\n"
        "}\n")
        .arg(disabledText.red())
        .arg(disabledText.green())
        .arg(disabledText.blue());
    setStyleSheet(buildThemeStyleSheet(effectivePal) + resetDisabledRule);
    setPalette(effectivePal);
    const QColor accentCol = effectivePal.color(QPalette::Highlight);
    const QColor accentText = effectivePal.color(QPalette::HighlightedText);
    for (QCheckBox *cb : findChildren<QCheckBox *>()) {
        if (auto *sw = dynamic_cast<BreezeSwitch *>(cb)) {
            sw->setAccentColors(accentCol, accentText);
        }
    }
    updateNavIcons();
    m_applyingTheme = false;
}

void SettingsDialog::updateNavIcons()
{
    const QPalette pal = QGuiApplication::palette();
    const QColor normalCol = pal.color(QPalette::WindowText);
    for (const CategoryNavEntry &cat : m_categories) {
        if (cat.iconLabel) {
            cat.iconLabel->setPixmap(
                makeVectorIcon(static_cast<NavIconKind>(cat.iconKind), normalCol, 16)
                    .pixmap(16, 16));
        }
    }
}

void SettingsDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange) {
        applyTheme();
    }
}

QVBoxLayout *SettingsDialog::makeSection(QVBoxLayout *targetCol, const QString &title, QWidget *headerRightWidget)
{
    auto *section = new QWidget(this);
    auto *sectionLayout = new QVBoxLayout(section);
    sectionLayout->setContentsMargins(0, 0, 0, 0);
    sectionLayout->setSpacing(6);

    auto *hdrLayout = new QHBoxLayout();
    hdrLayout->setContentsMargins(2, 2, 2, 0);
    hdrLayout->setSpacing(8);
    auto *titleLbl = new QLabel(title, section);
    titleLbl->setObjectName(QStringLiteral("sectionTitle"));
    hdrLayout->addWidget(titleLbl, 1);
    if (headerRightWidget) {
        hdrLayout->addWidget(headerRightWidget);
    }
    sectionLayout->addLayout(hdrLayout);

    auto *listFrame = new QFrame(section);
    listFrame->setObjectName(QStringLiteral("settingsList"));
    auto *listLayout = new QVBoxLayout(listFrame);
    listLayout->setContentsMargins(0, 0, 0, 0);
    listLayout->setSpacing(0);
    sectionLayout->addWidget(listFrame);

    targetCol->addWidget(section);
    m_sections.push_back(section);
    return listLayout;
}

void SettingsDialog::addResetButton(QHBoxLayout *rowLayout,
                                    std::function<bool(const SnowConfig &, const SnowConfig &)> isModified,
                                    std::function<void(SnowConfig &)> resetFn)
{
    auto *btn = new QToolButton(rowLayout->parentWidget());
    btn->setObjectName(QStringLiteral("resetBtn"));
    btn->setAutoRaise(true);
    btn->setFixedSize(26, 26);
    btn->setText(QStringLiteral("\u21BA"));
    btn->setToolTip(QStringLiteral("Restore this setting to default"));
    QSizePolicy sp = btn->sizePolicy();
    sp.setRetainSizeWhenHidden(true);
    btn->setSizePolicy(sp);
    btn->setVisible(false);
    rowLayout->addWidget(btn);

    connect(btn, &QToolButton::clicked, this, [this, resetFn]() {
        resetFn(m_config);
        m_config.clamp();
        commitConfigImmediately();
    });

    m_resetBindings.push_back(ResetBinding{btn, std::move(isModified), std::move(resetFn)});
}

QFrame *SettingsDialog::addSettingRow(int catIndex,
                                      QVBoxLayout *containerLayout,
                                      const QString &title,
                                      const QString &hint,
                                      const QString &tooltip,
                                      const QString &extraKeywords,
                                      std::function<void(QWidget *, QHBoxLayout *)> buildControls,
                                      std::function<bool(const SnowConfig &, const SnowConfig &)> isModified,
                                      std::function<void(SnowConfig &)> resetFn,
                                      bool isLastRow,
                                      bool indented)
{
    auto *row = new QFrame(this);
    row->setObjectName(QStringLiteral("settingRow"));
    row->setAttribute(Qt::WA_Hover, true);
    if (containerLayout->count() == 0) {
        row->setProperty("firstRow", true);
    }
    if (isLastRow) {
        row->setProperty("lastRow", true);
    }

    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(indented ? 32 : 14, 8, 14, 8);
    rowLayout->setSpacing(12);

    auto *labelCol = new QVBoxLayout();
    labelCol->setContentsMargins(0, 0, 0, 0);
    labelCol->setSpacing(2);

    auto *titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(6);
    auto *titleLbl = new QLabel(title, row);
    titleLbl->setObjectName(QStringLiteral("rowTitle"));
    titleRow->addWidget(titleLbl);

    if (!tooltip.isEmpty()) {
        auto *infoBadge = new InfoBadge(row);
        infoBadge->setHelpText(tooltip);
        titleRow->addWidget(infoBadge);
    }
    titleRow->addStretch(1);
    labelCol->addLayout(titleRow);

    if (!hint.isEmpty()) {
        auto *hintLbl = new QLabel(hint, row);
        hintLbl->setObjectName(QStringLiteral("rowHint"));
        hintLbl->setWordWrap(true);
        labelCol->addWidget(hintLbl);
    }

    auto *labelHolder = new QWidget(row);
    labelHolder->setLayout(labelCol);
    labelHolder->setMinimumWidth(175);
    rowLayout->addWidget(labelHolder, 1);

    buildControls(row, rowLayout);

    if (isModified && resetFn) {
        addResetButton(rowLayout, std::move(isModified), std::move(resetFn));
    } else {
        auto *resetSpacer = new QWidget(row);
        resetSpacer->setFixedSize(26, 26);
        rowLayout->addWidget(resetSpacer);
    }

    containerLayout->addWidget(row);
    m_searchableRows.push_back(SearchableRow{
        catIndex,
        row,
        (title + QLatin1Char(' ') + hint + QLatin1Char(' ') + extraKeywords).toLower()});

    // Accessibility: every interactive control in the row gets an accessible name
    // derived from the row title (plus the tooltip as description) so screen
    // readers announce rows meaningfully instead of unnamed widgets.
    const QString accessibleTitle = title + (hint.isEmpty() ? QString() : QStringLiteral(" — ") + hint);
    for (QWidget *control : row->findChildren<QWidget *>()) {
        if (qobject_cast<QAbstractButton *>(control) || qobject_cast<QComboBox *>(control) ||
            qobject_cast<QSlider *>(control) || qobject_cast<QLineEdit *>(control) ||
            qobject_cast<QSpinBox *>(control)) {
            if (control->accessibleName().isEmpty()) {
                control->setAccessibleName(accessibleTitle);
            }
            if (!tooltip.isEmpty() && control->accessibleDescription().isEmpty()) {
                control->setAccessibleDescription(tooltip);
            }
        }
    }
    if (!tooltip.isEmpty()) {
        row->setToolTip(tooltip);
        row->setAccessibleDescription(tooltip);
    }
    return row;
}

QFrame *SettingsDialog::addSliderRow(int catIndex,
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
                                     bool isLastRow,
                                     bool indented)
{
    return addSettingRow(
        catIndex, containerLayout, title, hint, tooltip, keywords,
        [this, minVal, maxVal, outSlider, outLabel](QWidget *row, QHBoxLayout *layout) {
            auto *slider = new QSlider(Qt::Horizontal, row);
            slider->setRange(minVal, maxVal);
            slider->setMinimumWidth(160);
            slider->setMaximumWidth(240);

            auto *valLabel = new QLabel(row);
            valLabel->setObjectName(QStringLiteral("valuePill"));
            valLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

            layout->addWidget(slider);
            layout->addWidget(valLabel);

            connect(slider, &QSlider::valueChanged, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig(false);
                }
            });

            *outSlider = slider;
            *outLabel = valLabel;
        },
        std::move(isModified), std::move(resetFn), isLastRow, indented);
}

QFrame *SettingsDialog::addSwitchRow(int catIndex,
                                     QVBoxLayout *containerLayout,
                                     const QString &title,
                                     const QString &hint,
                                     const QString &tooltip,
                                     const QString &keywords,
                                     QCheckBox **outCheck,
                                     std::function<bool(const SnowConfig &, const SnowConfig &)> isModified,
                                     std::function<void(SnowConfig &)> resetFn,
                                     bool isLastRow,
                                     bool indented)
{
    return addSettingRow(
        catIndex, containerLayout, title, hint, tooltip, keywords,
        [this, title, outCheck](QWidget *row, QHBoxLayout *layout) {
            auto *sw = new BreezeSwitch(row);
            sw->setAccessibleName(title);
            layout->addWidget(sw, 0, Qt::AlignVCenter);
            connect(sw, &QCheckBox::toggled, this, [this]() {
                if (!m_updatingUi) {
                    emitUpdatedConfig();
                }
            });
            *outCheck = sw;
        },
        std::move(isModified), std::move(resetFn), isLastRow, indented);
}

void SettingsDialog::setFeatureRowEnabled(QFrame *row, bool parentEnabled)
{
    if (!row) {
        return;
    }
    row->setEnabled(parentEnabled);
}

void SettingsDialog::buildUi()
{
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    const QColor iconTint = palette().color(QPalette::WindowText);

    // =========================================================================
    // 1. BODY SPLIT (Left Sidebar w/ Filter + Categories + Presets | Content)
    // =========================================================================
    auto *bodyLayout = new QHBoxLayout();
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    auto *sidebar = new QFrame(this);
    sidebar->setObjectName(QStringLiteral("sidebar"));
    sidebar->setFixedWidth(218);
    auto *sidebarLayout = new QVBoxLayout(sidebar);
    sidebarLayout->setContentsMargins(10, 12, 10, 12);
    sidebarLayout->setSpacing(5);

    m_searchEdit = new QLineEdit(sidebar);
    m_searchEdit->setPlaceholderText(QStringLiteral("Filter settings... (Ctrl+F)"));
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setToolTip(QStringLiteral("Search settings across all categories in real time."));
    m_searchEdit->installEventFilter(this);
    sidebarLayout->addWidget(m_searchEdit);
    sidebarLayout->addSpacing(4);

    auto *focusSearchShortcut = new QShortcut(QKeySequence::Find, this);
    connect(focusSearchShortcut, &QShortcut::activated, this, [this]() {
        m_searchEdit->setFocus(Qt::ShortcutFocusReason);
        m_searchEdit->selectAll();
    });

    auto *navGroup = new QButtonGroup(this);
    navGroup->setExclusive(true);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->viewport()->setObjectName(QStringLiteral("scrollViewport"));
    auto *scrollContent = new QWidget(m_scrollArea);
    scrollContent->setObjectName(QStringLiteral("scrollContent"));
    auto *scrollLayout = new QVBoxLayout(scrollContent);
    scrollLayout->setContentsMargins(16, 14, 16, 20);
    scrollLayout->setSpacing(12);

    // Search Banner & Empty State
    m_searchBanner = new QFrame(scrollContent);
    m_searchBanner->setObjectName(QStringLiteral("searchBanner"));
    m_searchBanner->setVisible(false);
    auto *bannerLayout = new QHBoxLayout(m_searchBanner);
    bannerLayout->setContentsMargins(12, 7, 12, 7);
    m_searchBannerLabel = new QLabel(m_searchBanner);
    auto *exitSearchBtn = new QPushButton(QStringLiteral("Exit Search"), m_searchBanner);
    exitSearchBtn->setFlat(true);
    connect(exitSearchBtn, &QPushButton::clicked, m_searchEdit, &QLineEdit::clear);
    bannerLayout->addWidget(m_searchBannerLabel, 1);
    bannerLayout->addWidget(exitSearchBtn);
    scrollLayout->addWidget(m_searchBanner);

    m_emptySearchLabel = new QLabel(
        QStringLiteral("No matching settings found.\nTry searching for \"wind\", \"icicles\", \"fps\", \"sleigh\", or \"kwin\"."),
        scrollContent);
    m_emptySearchLabel->setAlignment(Qt::AlignCenter);
    m_emptySearchLabel->setWordWrap(true);
    m_emptySearchLabel->setVisible(false);
    m_emptySearchLabel->setMinimumHeight(180);
    scrollLayout->addWidget(m_emptySearchLabel);

    auto addCategory = [&](const QString &name, NavIconKind iconKind) -> QVBoxLayout * {
        const int catIndex = static_cast<int>(m_categories.size());

        auto *navBtn = new QPushButton(sidebar);
        navBtn->setObjectName(QStringLiteral("navBtn"));
        navBtn->setCheckable(true);
        navBtn->setAutoDefault(false);
        navBtn->setDefault(false);
        navBtn->setMinimumHeight(34);
        navBtn->setCursor(Qt::PointingHandCursor);

        auto *btnInnerLayout = new QHBoxLayout(navBtn);
        btnInnerLayout->setContentsMargins(10, 6, 10, 6);
        btnInnerLayout->setSpacing(10);
        auto *navIcon = new QLabel(navBtn);
        navIcon->setFixedSize(16, 16);
        navIcon->setAlignment(Qt::AlignCenter);
        navIcon->setPixmap(makeVectorIcon(iconKind, iconTint, 16).pixmap(16, 16));
        navIcon->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *navText = new QLabel(name, navBtn);
        navText->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *badge = new QLabel(QStringLiteral("0"), navBtn);
        badge->setObjectName(QStringLiteral("navBadge"));
        badge->setAlignment(Qt::AlignCenter);
        badge->setAttribute(Qt::WA_TransparentForMouseEvents);
        badge->setVisible(false);
        btnInnerLayout->addWidget(navIcon);
        btnInnerLayout->addWidget(navText, 1);
        btnInnerLayout->addWidget(badge);

        navGroup->addButton(navBtn, catIndex);
        sidebarLayout->addWidget(navBtn);

        connect(navBtn, &QPushButton::clicked, this, [this, catIndex]() {
            if (!m_searchEdit->text().isEmpty()) {
                m_searchEdit->clear();
            }
            selectCategory(catIndex);
        });

        auto *pageWidget = new QWidget(scrollContent);
        auto *pageLayout = new QVBoxLayout(pageWidget);
        pageLayout->setContentsMargins(0, 0, 0, 0);
        pageLayout->setSpacing(12);

        auto *searchHeader = new QLabel(name.toUpper(), pageWidget);
        searchHeader->setObjectName(QStringLiteral("searchCatHeader"));
        searchHeader->setVisible(false);
        pageLayout->addWidget(searchHeader);

        scrollLayout->addWidget(pageWidget);
        m_categories.push_back(CategoryNavEntry{navBtn, navIcon, badge, pageWidget, searchHeader, static_cast<int>(iconKind)});
        return pageLayout;
    };

    QVBoxLayout *catSnowWind = addCategory(QStringLiteral("Snow & Wind"), NavIconKind::Wind);
    QVBoxLayout *catPilingIcicles = addCategory(QStringLiteral("Piling & Icicles"), NavIconKind::Icicles);
    QVBoxLayout *catDecorLights = addCategory(QStringLiteral("Decor & Lights"), NavIconKind::Tree);
    QVBoxLayout *catSleighGifts = addCategory(QStringLiteral("Sleigh & Gifts"), NavIconKind::Gift);
    QVBoxLayout *catPerfSystem = addCategory(QStringLiteral("Performance & System"), NavIconKind::System);

    sidebarLayout->addStretch(1);

    auto *presetsLabel = new QLabel(QStringLiteral("PRESETS"), sidebar);
    presetsLabel->setObjectName(QStringLiteral("sidebarSection"));
    sidebarLayout->addWidget(presetsLabel);

    m_loadPresetCombo = new SelectionComboBox(sidebar);
    m_loadPresetCombo->setToolTip(QStringLiteral("Apply a built-in weather preset or load one of your saved custom presets."));
    refreshPresetChoices();
    sidebarLayout->addWidget(m_loadPresetCombo);

    auto *savePresetBtn = new QPushButton(QStringLiteral("Save Preset..."), sidebar);
    savePresetBtn->setAutoDefault(false);
    savePresetBtn->setDefault(false);
    savePresetBtn->setToolTip(QStringLiteral("Save the current configuration as a reusable custom preset."));
    m_deletePresetBtn = new QPushButton(QStringLiteral("Delete Preset..."), sidebar);
    m_deletePresetBtn->setAutoDefault(false);
    m_deletePresetBtn->setDefault(false);
    m_deletePresetBtn->setToolTip(QStringLiteral("Delete one of your saved custom presets."));
    m_deletePresetBtn->setEnabled(!m_cachedPresets.isEmpty());
    sidebarLayout->addWidget(savePresetBtn);
    sidebarLayout->addWidget(m_deletePresetBtn);

    sidebarLayout->addSpacing(6);
    auto *overlayLabel = new QLabel(QStringLiteral("OVERLAY"), sidebar);
    overlayLabel->setObjectName(QStringLiteral("sidebarSection"));
    sidebarLayout->addWidget(overlayLabel);

    m_pauseBtn = new QPushButton(QStringLiteral("Pause Snow"), sidebar);
    m_pauseBtn->setAutoDefault(false);
    m_pauseBtn->setDefault(false);
    m_pauseBtn->setCheckable(true);
    m_pauseBtn->setToolTip(QStringLiteral("Pause or resume all snow rendering and animations."));
    auto *quitBtn = new QPushButton(QStringLiteral("Quit"), sidebar);
    quitBtn->setAutoDefault(false);
    quitBtn->setDefault(false);
    quitBtn->setToolTip(QStringLiteral("Close Linux Snow and exit the background overlay."));
    sidebarLayout->addWidget(m_pauseBtn);
    sidebarLayout->addWidget(quitBtn);

    buildSnowWindPage(catSnowWind);
    buildPilingIciclesPage(catPilingIcicles);
    buildDecorLightsPage(catDecorLights);
    buildSleighGiftsPage(catSleighGifts);
    buildPerfSystemPage(catPerfSystem);

    scrollLayout->addStretch(1);
    m_scrollArea->setWidget(scrollContent);

    bodyLayout->addWidget(sidebar);
    bodyLayout->addWidget(m_scrollArea, 1);
    rootLayout->addLayout(bodyLayout, 1);

    // =========================================================================
    // 3. FOOTER ACTION BAR
    // =========================================================================
    auto *footerBar = new QFrame(this);
    footerBar->setObjectName(QStringLiteral("footerBar"));
    auto *footerLayout = new QHBoxLayout(footerBar);
    footerLayout->setContentsMargins(14, 9, 14, 9);
    footerLayout->setSpacing(8);

    auto *clearBtn = new QPushButton(QStringLiteral("Clear Snow"), footerBar);
    clearBtn->setFixedWidth(144);
    clearBtn->setToolTip(QStringLiteral("Immediately clear all accumulated snow piles and icicles."));
    auto *reloadBtn = new QPushButton(QStringLiteral("Reload PNGs"), footerBar);
    reloadBtn->setFixedWidth(144);
    reloadBtn->setToolTip(QStringLiteral("Reload custom PNG textures from your local assets folder."));
    m_resetDefaultsBtn = new QPushButton(QStringLiteral("Reset Defaults"), footerBar);
    m_resetDefaultsBtn->setFixedWidth(144);
    m_resetDefaultsBtn->setToolTip(QStringLiteral("Restore all settings back to their default values."));
    auto *closeBtn = new QPushButton(QStringLiteral("Close"), footerBar);
    closeBtn->setObjectName(QStringLiteral("primaryBtn"));
    closeBtn->setFixedWidth(144);

    footerLayout->addWidget(clearBtn);
    footerLayout->addWidget(reloadBtn);
    footerLayout->addWidget(m_resetDefaultsBtn);
    footerLayout->addStretch(1);
    footerLayout->addWidget(closeBtn);
    rootLayout->addWidget(footerBar);

    // Connections
    connect(m_searchEdit, &QLineEdit::textChanged, this, &SettingsDialog::applySearchFilter);
    connect(clearBtn, &QPushButton::clicked, this, &SettingsDialog::clearSnowRequested);
    connect(reloadBtn, &QPushButton::clicked, this, &SettingsDialog::reloadAssetsRequested);
    connect(m_pauseBtn, &QPushButton::clicked, this, &SettingsDialog::togglePauseRequested);
    connect(quitBtn, &QPushButton::clicked, this, &SettingsDialog::quitRequested);

    connect(m_loadPresetCombo, &QComboBox::activated, this, [this](int index) {
        if (m_updatingUi || !m_loadPresetCombo) {
            return;
        }
        const QString name = m_loadPresetCombo->itemData(index).toString();
        m_updatingUi = true;
        m_loadPresetCombo->setCurrentIndex(0);
        m_updatingUi = false;
        if (!name.isEmpty()) {
            Q_EMIT presetSelected(name);
        }
    });

    connect(savePresetBtn, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        const QString name = QInputDialog::getText(
            this,
            QStringLiteral("Save Snow Preset"),
            QStringLiteral("Preset name:"),
            QLineEdit::Normal,
            QString(),
            &ok);
        if (ok && !name.trimmed().isEmpty()) {
            const QString presetName = name.trimmed();
            QString canonicalBuiltIn;
            if (SnowConfig::isBuiltInPresetName(presetName, &canonicalBuiltIn)) {
                warnPreset(QStringLiteral("Save Snow Preset"),
                           QStringLiteral("'%1' shadows the built-in preset '%2'. "
                                          "Choose a different name.")
                               .arg(presetName, canonicalBuiltIn));
            } else if (m_cachedPresets.contains(presetName)
                       && !confirmPreset(QStringLiteral("Save Snow Preset"),
                                         QStringLiteral("Preset '%1' already exists. Overwrite?")
                                             .arg(presetName))) {
                // Overwrite declined; keep the existing preset untouched.
            } else if (!SnowConfig::saveCustomPreset(presetName, m_config)) {
                warnPreset(QStringLiteral("Save Snow Preset"),
                           QStringLiteral("Could not save preset '%1' (check that the "
                                          "config directory is writable).")
                               .arg(presetName));
            } else {
                m_cachedPresets = SnowConfig::listCustomPresets();
                m_deletePresetBtn->setEnabled(!m_cachedPresets.isEmpty());
                refreshPresetChoices();
                refreshBatteryPresetChoices();
                Q_EMIT customPresetsChanged();
            }
        }
    });

    connect(m_deletePresetBtn, &QPushButton::clicked, this, [this]() {
        if (m_cachedPresets.isEmpty()) {
            m_deletePresetBtn->setEnabled(false);
            return;
        }
        bool ok = false;
        const QString picked = QInputDialog::getItem(
            this,
            QStringLiteral("Delete Snow Preset"),
            QStringLiteral("Select custom preset to delete:"),
            m_cachedPresets,
            0,
            false,
            &ok);
        if (ok && !picked.isEmpty() && SnowConfig::deleteCustomPreset(picked)) {
            // A deleted custom preset must not linger as the configured battery
            // preset (it would never resolve again, silently skipping the battery
            // density reduction).
            const bool wasBatteryPreset = (m_config.batteryPreset == picked);
            if (wasBatteryPreset) {
                m_config.batteryPreset.clear();
            }
            m_cachedPresets = SnowConfig::listCustomPresets();
            m_deletePresetBtn->setEnabled(!m_cachedPresets.isEmpty());
            refreshPresetChoices();
            refreshBatteryPresetChoices();
            Q_EMIT customPresetsChanged();
            if (wasBatteryPreset) {
                // Persist the cleared battery preset immediately.
                Q_EMIT configChanged(m_config);
            }
        } else if (ok && !picked.isEmpty()) {
            warnPreset(QStringLiteral("Delete Snow Preset"),
                       QStringLiteral("Could not delete preset '%1'.").arg(picked));
        }
    });

    connect(m_resetDefaultsBtn, &QPushButton::clicked, this, [this]() {
        m_config = SnowConfig{};
        commitConfigImmediately();
    });

    connect(closeBtn, &QPushButton::clicked, this, &QDialog::hide);
}

void SettingsDialog::selectCategory(int index)
{
    if (index < 0 || index >= static_cast<int>(m_categories.size())) {
        return;
    }
    m_activeCategory = index;

    if (m_searchBanner) {
        m_searchBanner->setVisible(false);
    }
    if (m_emptySearchLabel) {
        m_emptySearchLabel->setVisible(false);
    }

    for (const SearchableRow &sr : m_searchableRows) {
        if (sr.rowWidget) {
            sr.rowWidget->setVisible(true);
        }
    }
    for (QWidget *section : m_sections) {
        if (section) {
            section->setVisible(true);
        }
    }

    for (int i = 0; i < static_cast<int>(m_categories.size()); ++i) {
        const auto &cat = m_categories[i];
        if (cat.navButton) {
            cat.navButton->setChecked(i == index);
        }
        if (cat.badgeLabel) {
            cat.badgeLabel->setVisible(false);
        }
        if (cat.searchHeaderLabel) {
            cat.searchHeaderLabel->setVisible(false);
        }
        if (cat.pageWidget) {
            cat.pageWidget->setVisible(i == index);
        }
    }
    updateNavIcons();
}

void SettingsDialog::applySearchFilter(const QString &query)
{
    const QString needle = query.trimmed().toLower();
    if (needle.isEmpty()) {
        selectCategory(m_activeCategory);
        return;
    }

    std::vector<int> matchCounts(m_categories.size(), 0);
    int totalMatches = 0;

    for (const SearchableRow &sr : m_searchableRows) {
        const bool matches = sr.searchText.contains(needle);
        if (sr.rowWidget) {
            sr.rowWidget->setVisible(matches);
        }
        if (matches && sr.categoryIndex >= 0 && sr.categoryIndex < static_cast<int>(matchCounts.size())) {
            matchCounts[sr.categoryIndex]++;
            totalMatches++;
        }
    }

    for (int i = 0; i < static_cast<int>(m_categories.size()); ++i) {
        const auto &cat = m_categories[i];
        const int count = matchCounts[i];
        if (cat.navButton) {
            cat.navButton->setChecked(false);
        }
        if (cat.badgeLabel) {
            cat.badgeLabel->setText(QString::number(count));
            cat.badgeLabel->setProperty("zero", count == 0);
            cat.badgeLabel->style()->unpolish(cat.badgeLabel);
            cat.badgeLabel->style()->polish(cat.badgeLabel);
            cat.badgeLabel->setVisible(true);
        }
        if (cat.searchHeaderLabel) {
            cat.searchHeaderLabel->setVisible(count > 0);
        }
        if (cat.pageWidget) {
            cat.pageWidget->setVisible(count > 0);
        }
    }

    if (m_searchBanner && m_searchBannerLabel) {
        m_searchBannerLabel->setText(
            QStringLiteral("Found %1 matching %2 across all categories")
                .arg(totalMatches)
                .arg(totalMatches == 1 ? QStringLiteral("setting") : QStringLiteral("settings")));
        m_searchBanner->setVisible(true);
    }
    if (m_emptySearchLabel) {
        m_emptySearchLabel->setVisible(totalMatches == 0);
    }

    auto hasVisibleRowIn = [this](QWidget *container) {
        for (const SearchableRow &sr : m_searchableRows) {
            if (sr.rowWidget && !sr.rowWidget->isHidden() && container->isAncestorOf(sr.rowWidget)) {
                return true;
            }
        }
        return false;
    };
    for (QWidget *section : m_sections) {
        if (section) {
            section->setVisible(hasVisibleRowIn(section));
        }
    }
    updateNavIcons();
}

void SettingsDialog::updateResetButtons()
{
    const SnowConfig defaults{};
    int modifiedCount = 0;

    for (const ResetBinding &rb : m_resetBindings) {
        const bool modified = rb.isModified(m_config, defaults);
        if (rb.button) {
            rb.button->setVisible(modified);
            const QWidget *row = rb.button->parentWidget();
            const bool rowEnabled = !row || row->isEnabled();
            rb.button->setEnabled(rowEnabled);
        }
        if (modified) {
            modifiedCount++;
        }
    }

    if (m_resetDefaultsBtn) {
        m_resetDefaultsBtn->setEnabled(modifiedCount > 0);
        m_resetDefaultsBtn->setText(
            modifiedCount > 0
                ? QStringLiteral("Reset Defaults (%1)").arg(modifiedCount)
                : QStringLiteral("Reset Defaults"));
    }
}

void SettingsDialog::refreshPresetChoices()
{
    if (!m_loadPresetCombo) {
        return;
    }
    const bool prevUpdating = m_updatingUi;
    m_updatingUi = true;
    m_loadPresetCombo->clear();
    m_loadPresetCombo->addItem(QStringLiteral("Apply Preset..."), QString());
    for (const QString &name : SnowConfig::builtInPresetNames()) {
        m_loadPresetCombo->addItem(name, name);
    }
    for (const QString &name : m_cachedPresets) {
        m_loadPresetCombo->addItem(QStringLiteral("%1 (Custom)").arg(name), name);
    }
    m_loadPresetCombo->setCurrentIndex(0);
    m_updatingUi = prevUpdating;
}

void SettingsDialog::setPaused(bool paused)
{
    if (!m_pauseBtn) {
        return;
    }
    const bool prevUpdating = m_updatingUi;
    m_updatingUi = true;
    m_pauseBtn->setChecked(paused);
    m_pauseBtn->setText(paused ? QStringLiteral("Resume Snow") : QStringLiteral("Pause Snow"));
    m_updatingUi = prevUpdating;
}

void SettingsDialog::refreshMonitorChoices()
{
    if (!m_monitorsSegGroup || !m_monitorsSegGroup->layout()) {
        return;
    }
    auto *monLayout = qobject_cast<QVBoxLayout *>(m_monitorsSegGroup->layout());
    if (!monLayout) {
        return;
    }

    const QList<QScreen *> screens = QGuiApplication::screens();
    QStringList signatures;
    signatures.reserve(screens.size());
    for (int i = 0; i < screens.size(); ++i) {
        QScreen *scr = screens.at(i);
        const QString name = scr ? scr->name() : QString();
        const QRect geo = scr ? scr->geometry() : QRect();
        const int hz = scr ? qRound(scr->refreshRate()) : 60;
        signatures.push_back(QStringLiteral("%1|%2x%3@%4").arg(name).arg(geo.width()).arg(geo.height()).arg(hz));
    }

    const bool prevUpdating = m_updatingUi;
    m_updatingUi = true;

    if (signatures != m_cachedMonitorSignatures) {
        m_cachedMonitorSignatures = signatures;
        m_monitorRows.clear();
        while (QLayoutItem *item = monLayout->takeAt(0)) {
            if (QWidget *w = item->widget()) {
                w->deleteLater();
            }
            delete item;
        }

        if (screens.isEmpty()) {
            auto *noneLbl = new QLabel(QStringLiteral("None"), m_monitorsSegGroup);
            noneLbl->setObjectName(QStringLiteral("rowHint"));
            monLayout->addWidget(noneLbl);
            m_updatingUi = prevUpdating;
            return;
        }

        for (int i = 0; i < screens.size(); ++i) {
            QScreen *scr = screens.at(i);
            const QString screenName = scr ? scr->name() : QString();
            const QString displayLabel = screenName.isEmpty()
                                             ? QStringLiteral("Display %1").arg(i + 1)
                                             : screenName;
            const QRect geo = scr ? scr->geometry() : QRect();
            const int hz = scr ? qRound(scr->refreshRate()) : 60;

            auto *itemWidget = new QWidget(m_monitorsSegGroup);
            auto *rowL = new QHBoxLayout(itemWidget);
            rowL->setContentsMargins(0, 2, 0, 2);
            rowL->setSpacing(6);

            auto *nameLbl = new QLabel(displayLabel, itemWidget);
            nameLbl->setStyleSheet(QStringLiteral("font-weight: 600;"));
            auto *specBadge = new QLabel(
                QStringLiteral("%1\u00d7%2 @ %3 Hz").arg(geo.width()).arg(geo.height()).arg(hz),
                itemWidget);
            specBadge->setObjectName(QStringLiteral("rowHint"));

            auto *enSwitch = new LinuxSnowUi::BreezeSwitch(itemWidget);
            enSwitch->setAccessibleName(QStringLiteral("Monitor %1 Enabled").arg(displayLabel));
            enSwitch->setToolTip(QStringLiteral("Enable or disable overlay on %1.").arg(displayLabel));

            auto *layerCombo = new LinuxSnowUi::SelectionComboBox(itemWidget);
            layerCombo->setAccessibleName(QStringLiteral("Monitor %1 Layer").arg(displayLabel));
            layerCombo->setMinimumWidth(98);
            layerCombo->addItem(QStringLiteral("Global"), 0);
            layerCombo->addItem(QStringLiteral("Above"), 1);
            layerCombo->addItem(QStringLiteral("Behind"), 2);

            auto *decorCombo = new LinuxSnowUi::SelectionComboBox(itemWidget);
            decorCombo->setAccessibleName(QStringLiteral("Monitor %1 Decorations").arg(displayLabel));
            decorCombo->setMinimumWidth(98);
            decorCombo->addItem(QStringLiteral("Global"), 0);
            decorCombo->addItem(QStringLiteral("Show"), 1);
            decorCombo->addItem(QStringLiteral("Hide"), 2);

            const bool validName = !screenName.isEmpty();
            enSwitch->setEnabled(validName);
            layerCombo->setEnabled(validName);
            decorCombo->setEnabled(validName);

            rowL->addWidget(nameLbl);
            rowL->addWidget(specBadge);
            rowL->addStretch(1);
            rowL->addWidget(enSwitch);
            rowL->addWidget(layerCombo);
            rowL->addWidget(decorCombo);
            monLayout->addWidget(itemWidget);

            if (validName) {
                auto applyMonitorRow = [this, screenName, enSwitch, layerCombo, decorCombo]() {
                    if (m_updatingUi) {
                        return;
                    }
                    MonitorOverride ov;
                    ov.enabled = enSwitch->isChecked();
                    ov.behindWindowsMode = layerCombo->currentData().toInt();
                    ov.decorationsMode = decorCombo->currentData().toInt();
                    if (ov.enabled) {
                        m_config.disabledMonitors.removeAll(screenName);
                    } else if (!m_config.disabledMonitors.contains(screenName)) {
                        m_config.disabledMonitors.push_back(screenName);
                    }
                    m_config.monitorOverrides.insert(screenName, ov);
                    m_config.clamp();
                    commitConfigImmediately();
                };
                connect(enSwitch, &QCheckBox::toggled, this, applyMonitorRow);
                connect(layerCombo, &QComboBox::currentIndexChanged, this, applyMonitorRow);
                connect(decorCombo, &QComboBox::currentIndexChanged, this, applyMonitorRow);
            }

            m_monitorRows.push_back(MonitorRowWidgets{screenName, enSwitch, layerCombo, decorCombo});
        }
    }

    for (const MonitorRowWidgets &rw : m_monitorRows) {
        MonitorOverride ov;
        if (!rw.screenName.isEmpty()) {
            const auto it = m_config.monitorOverrides.constFind(rw.screenName);
            if (it != m_config.monitorOverrides.constEnd()) {
                ov = it.value();
            } else if (m_config.disabledMonitors.contains(rw.screenName)) {
                ov.enabled = false;
            }
        }
        if (rw.enabledCheck) {
            rw.enabledCheck->setChecked(ov.enabled);
        }
        if (rw.layerCombo) {
            const int idx = rw.layerCombo->findData(ov.behindWindowsMode);
            rw.layerCombo->setCurrentIndex(idx >= 0 ? idx : 0);
            rw.layerCombo->setEnabled(!rw.screenName.isEmpty() && ov.enabled);
        }
        if (rw.decorCombo) {
            const int idx = rw.decorCombo->findData(ov.decorationsMode);
            rw.decorCombo->setCurrentIndex(idx >= 0 ? idx : 0);
            rw.decorCombo->setEnabled(!rw.screenName.isEmpty() && ov.enabled);
        }
    }

    m_updatingUi = prevUpdating;
}

void SettingsDialog::refreshBatteryPresetChoices()
{
    if (!m_batteryPresetCombo) {
        return;
    }
    const bool prevUpdating = m_updatingUi;
    m_updatingUi = true;
    m_batteryPresetCombo->clear();
    m_batteryPresetCombo->addItem(QStringLiteral("Auto (Reduced Density & 60 FPS)"), QString());
    for (const QString &name : SnowConfig::builtInPresetNames()) {
        m_batteryPresetCombo->addItem(name, name);
    }
    for (const QString &name : m_cachedPresets) {
        m_batteryPresetCombo->addItem(QStringLiteral("%1 (Custom)").arg(name), name);
    }
    // Re-select the configured battery preset: refreshing the choice list (e.g. after
    // saving/deleting an unrelated custom preset) must not silently fall back to Auto,
    // which emitUpdatedConfig would then persist as an empty batteryPreset.
    const int configuredIdx = m_batteryPresetCombo->findData(m_config.batteryPreset);
    m_batteryPresetCombo->setCurrentIndex(configuredIdx >= 0 ? configuredIdx : 0);
    m_updatingUi = prevUpdating;
}

void SettingsDialog::refreshPresetLists()
{
    refreshPresetChoices();
    refreshBatteryPresetChoices();
}

void SettingsDialog::setCliOverrides(int computeOverride, bool perfDebugOverride)
{
    m_cliComputeOverride = computeOverride;
    m_cliPerfDebugOverride = perfDebugOverride;
}

void SettingsDialog::commitConfigImmediately()
{
    // Direct commit paths (reset buttons, Reset Defaults, custom accent, Match
    // Display, Enable VSync, Import, monitor apply) must cancel any pending slider
    // debounce so a stale 60 ms emit cannot follow this commit with a duplicate
    // reconfiguration.
    m_configDirty = false;
    if (m_updateTimer) {
        m_updateTimer->stop();
    }
    syncWidgetsFromConfig();
    Q_EMIT configChanged(m_config);
}

void SettingsDialog::setConfig(const SnowConfig &config)
{
    m_config = config;
    m_config.clamp();
    m_configDirty = false;
    if (m_updateTimer) {
        m_updateTimer->stop();
    }
    m_cachedPresets = SnowConfig::listCustomPresets();
    m_autostartEnabledCached = isAutostartEnabled();
    refreshPresetChoices();
    refreshBatteryPresetChoices();
    syncWidgetsFromConfig();
}

bool SettingsDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_searchEdit && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Escape) {
            if (!m_searchEdit->text().isEmpty()) {
                m_searchEdit->clear();
                return true;
            }
        }
    }
    return QDialog::eventFilter(watched, event);
}

void SettingsDialog::flushDirtyConfig()
{
    if (m_configDirty) {
        m_configDirty = false;
        if (m_updateTimer) {
            m_updateTimer->stop();
        }
        Q_EMIT configChanged(m_config);
    }
}

void SettingsDialog::showWeatherValidationStatus(const QString &message)
{
    if (!m_weatherStatusLabel) {
        return;
    }
    m_weatherStatusLabel->setText(message);
    m_weatherStatusLabel->setProperty("statusState", QStringLiteral("warn"));
    m_weatherStatusLabel->style()->unpolish(m_weatherStatusLabel);
    m_weatherStatusLabel->style()->polish(m_weatherStatusLabel);
}

void SettingsDialog::setWeatherStatusText(const QString &statusText)
{
    if (!m_weatherStatusLabel) {
        return;
    }
    const bool empty = statusText.isEmpty();
    m_weatherStatusLabel->setText(empty
                                      ? QStringLiteral("Not fetched yet \u2014 cache empty")
                                      : statusText);
    // Reset validation warn styling on every weather status update; empty status drops the
    // dynamic property entirely, non-empty status uses the normal "ok" pill state.
    m_weatherStatusLabel->setProperty(
        "statusState", empty ? QVariant() : QVariant(QStringLiteral("ok")));
    m_weatherStatusLabel->style()->unpolish(m_weatherStatusLabel);
    m_weatherStatusLabel->style()->polish(m_weatherStatusLabel);
}

void SettingsDialog::flushPendingTextInputs()
{
    if (m_updatingUi) {
        return;
    }

    bool changed = false;
    QStringList validationErrors;

    if (m_excludedAppsEdit) {
        const QString next = m_excludedAppsEdit->text().trimmed();
        if (next != m_config.excludedAppClasses) {
            m_config.excludedAppClasses = next;
            changed = true;
        }
    }
    if (m_dimmedAppsEdit) {
        const QStringList parts =
            m_dimmedAppsEdit->text().split(QLatin1Char(','), Qt::SkipEmptyParts);
        QStringList cleaned;
        for (const QString &part : parts) {
            const QString trimmed = part.trimmed().toLower();
            if (!trimmed.isEmpty() && !cleaned.contains(trimmed)) {
                cleaned.push_back(trimmed);
            }
        }
        if (cleaned != m_config.dimmedAppClasses) {
            m_config.dimmedAppClasses = cleaned;
            changed = true;
        }
    }
    if (m_weatherLatitudeEdit) {
        const CoordinateValidation lat =
            validateCoordinateText(m_weatherLatitudeEdit->text(),
                                   QStringLiteral("Latitude"),
                                   -90.0,
                                   90.0);
        if (!lat.valid) {
            validationErrors.push_back(lat.error);
        } else if (lat.normalized != m_config.weatherLatitude) {
            m_config.weatherLatitude = lat.normalized;
            changed = true;
        }
    }
    if (m_weatherLongitudeEdit) {
        const CoordinateValidation lon =
            validateCoordinateText(m_weatherLongitudeEdit->text(),
                                   QStringLiteral("Longitude"),
                                   -180.0,
                                   180.0);
        if (!lon.valid) {
            validationErrors.push_back(lon.error);
        } else if (lon.normalized != m_config.weatherLongitude) {
            m_config.weatherLongitude = lon.normalized;
            changed = true;
        }
    }

    if (changed) {
        m_config.clamp();
        syncWidgetsFromConfig();
        m_configDirty = true;
    } else if (!validationErrors.isEmpty()) {
        const bool prevUpdating = m_updatingUi;
        m_updatingUi = true;
        if (m_weatherLatitudeEdit &&
            m_weatherLatitudeEdit->text() != m_config.weatherLatitude) {
            m_weatherLatitudeEdit->setText(m_config.weatherLatitude);
        }
        if (m_weatherLongitudeEdit &&
            m_weatherLongitudeEdit->text() != m_config.weatherLongitude) {
            m_weatherLongitudeEdit->setText(m_config.weatherLongitude);
        }
        m_updatingUi = prevUpdating;
    }

    if (!validationErrors.isEmpty()) {
        // Emit any pending config change first so listeners' weather status updates cannot
        // overwrite the validation feedback.
        if (m_configDirty) {
            flushDirtyConfig();
        }
        showWeatherValidationStatus(validationErrors.join(QLatin1Char(' ')));
    }
}

void SettingsDialog::hideEvent(QHideEvent *event)
{
    flushPendingTextInputs();
    flushDirtyConfig();
    QDialog::hideEvent(event);
}

void SettingsDialog::closeEvent(QCloseEvent *event)
{
    flushPendingTextInputs();
    flushDirtyConfig();
    QDialog::closeEvent(event);
}

void SettingsDialog::setKWinBridgeConnected(bool connected)
{
    if (!m_bridgeStatusLabel) {
        return;
    }
    m_bridgeStatusLabel->setText(
        connected
            ? QStringLiteral("Connected (cursor swirl & window-top accumulation active)")
            : QStringLiteral("Waiting for updates (bottom-only accumulation active)"));
    m_bridgeStatusLabel->setProperty("statusState", connected ? QStringLiteral("ok") : QStringLiteral("warn"));
    m_bridgeStatusLabel->style()->unpolish(m_bridgeStatusLabel);
    m_bridgeStatusLabel->style()->polish(m_bridgeStatusLabel);
}

void SettingsDialog::setAssetsStatusText(const QString &statusText)
{
    if (m_assetsStatusLabel) {
        m_assetsStatusLabel->setText(statusText);
    }
}

void SettingsDialog::setRendererInfoText(const QString &rendererText)
{
    if (m_rendererStatusLabel) {
        m_rendererStatusLabel->setText(rendererText);
    }
}

void SettingsDialog::setPowerStatusText(const QString &powerText)
{
    if (m_powerStatusLabel) {
        // formatPowerStatus() prefixes with "Power State: "; older builds used
        // "Power: ", so keep both strip candidates and fall back to the raw text.
        const QString prefix = QStringLiteral("Power State: ");
        const QString legacyPrefix = QStringLiteral("Power: ");
        QString stripped = powerText;
        if (stripped.startsWith(prefix)) {
            stripped = stripped.mid(prefix.size());
        } else if (stripped.startsWith(legacyPrefix)) {
            stripped = stripped.mid(legacyPrefix.size());
        }
        m_powerStatusLabel->setText(stripped);
    }
}

void SettingsDialog::setPerfStatsText(const QString &perfText)
{
    if (m_perfStatsLabel) {
        m_perfStatsLabel->setText(perfText);
    }
}

void SettingsDialog::setPerfHealthHint(bool hasWarning, const QString &hintText, int recommendedHz)
{
    m_recommendedHz = recommendedHz;
    if (m_perfHealthLabel) {
        m_perfHealthLabel->setText(hintText);
    }
    if (m_matchHzBtn) {
        if (recommendedHz > 0) {
            m_matchHzBtn->setText(QStringLiteral("Match Display (%1 Hz)").arg(recommendedHz));
            m_matchHzBtn->setVisible(true);
        } else {
            m_matchHzBtn->setVisible(false);
        }
    }
    if (m_perfHealthBox) {
        m_perfHealthBox->setVisible(hasWarning);
    }
}

void SettingsDialog::setDiagnosticsProvider(std::function<QString()> provider)
{
    m_diagnosticsProvider = std::move(provider);
}

void SettingsDialog::setPresetConfirmHandler(
    std::function<bool(const QString &, const QString &)> handler)
{
    m_presetConfirmHandler = std::move(handler);
}

void SettingsDialog::setPresetWarningHandler(
    std::function<void(const QString &, const QString &)> handler)
{
    m_presetWarningHandler = std::move(handler);
}

bool SettingsDialog::confirmPreset(const QString &title, const QString &text)
{
    if (m_presetConfirmHandler) {
        return m_presetConfirmHandler(title, text);
    }
    return QMessageBox::question(this, title, text) == QMessageBox::Yes;
}

void SettingsDialog::warnPreset(const QString &title, const QString &text)
{
    if (m_presetWarningHandler) {
        m_presetWarningHandler(title, text);
        return;
    }
    QMessageBox::warning(this, title, text);
}

QString SettingsDialog::buildDiagnosticsText() const
{
    if (m_diagnosticsProvider) {
        return m_diagnosticsProvider();
    }
    QStringList lines;
    const auto appendLabel = [&lines](const QLabel *label) {
        if (label) {
            const QString text = label->text().trimmed();
            if (!text.isEmpty()) {
                lines << text;
            }
        }
    };
    appendLabel(m_rendererStatusLabel);
    appendLabel(m_powerStatusLabel);
    appendLabel(m_assetsStatusLabel);
    appendLabel(m_perfStatsLabel);
    if (lines.isEmpty()) {
        lines << QStringLiteral("No diagnostics available.");
    }
    return lines.join(QStringLiteral("\n"));
}

void SettingsDialog::syncWidgetsFromConfig()
{
    m_updatingUi = true;

    // Snowfall & Wind
    m_densitySlider->setValue(m_config.flakeDensity);
    m_densityLabel->setText(QString::number(m_config.flakeDensity));

    m_flakeScaleSlider->setValue(qRound(m_config.flakeScale * 100.0f));
    m_flakeScaleLabel->setText(QString::number(m_config.flakeScale, 'f', 2) + QStringLiteral("x"));
    if (m_flakeStyleCombo) {
        const int idx = m_flakeStyleCombo->findData(m_config.snowflakeStyle);
        m_flakeStyleCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }

    m_speedSlider->setValue(qRound(m_config.fallSpeed * 100.0f));
    m_speedLabel->setText(QString::number(m_config.fallSpeed, 'f', 2) + QStringLiteral("x"));

    m_windSlider->setValue(qRound(m_config.windStrength * 100.0f));
    m_windLabel->setText(QString::number(m_config.windStrength, 'f', 2) + QStringLiteral("x"));
    if (m_windModeCombo) {
        const int idx = m_windModeCombo->findData(m_config.windMode);
        m_windModeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    const bool gustsActive = m_config.windStrength > 0.05f && m_config.windMode != 3;
    m_autoGustsCheck->setChecked(m_config.autoGustsEnabled);
    if (m_gustsRow) {
        m_gustsRow->setEnabled(gustsActive);
        QString gustReason;
        if (!gustsActive) {
            gustReason = (m_config.windMode == 3)
                             ? QStringLiteral("Wind is set to Calm Drift \u2014 choose a wind pattern to blow a gust.")
                             : QStringLiteral("Wind strength is 0 \u2014 raise Wind Strength to enable gusts.");
        }
        const QString gustTip =
            gustsActive
                ? QStringLiteral("Trigger a strong wind gust across the screen right now.")
                : gustReason;
        if (auto *gustBtn = m_gustsRow->findChild<QPushButton *>()) {
            gustBtn->setToolTip(gustTip);
        }
        m_gustsRow->setToolTip(gustsActive ? QString() : gustReason);
        if (auto *hintLbl = m_gustsRow->findChild<QLabel *>(QStringLiteral("rowHint"))) {
            hintLbl->setText(gustsActive
                                 ? QStringLiteral("Periodically sweep strong clearing gusts across snow piles")
                                 : gustReason);
        }
    }
    m_autoGustStrengthSlider->setValue(qRound(m_config.autoGustStrength * 100.0f));
    m_autoGustStrengthLabel->setText(
        QString::number(qRound(m_config.autoGustStrength * 100.0f)) + QStringLiteral("%"));
    m_autoGustCooldownSlider->setValue(qRound(m_config.autoGustCooldownSec));
    m_autoGustCooldownLabel->setText(
        QString::number(qRound(m_config.autoGustCooldownSec)) + QStringLiteral(" s"));
    m_autoGustDurationSlider->setValue(qRound(m_config.autoGustDurationSec * 10.0f));
    m_autoGustDurationLabel->setText(
        QString::number(m_config.autoGustDurationSec, 'f', 1) + QStringLiteral(" s"));
    setFeatureRowEnabled(m_autoGustStrengthRow, m_config.autoGustsEnabled);
    setFeatureRowEnabled(m_autoGustCooldownRow, m_config.autoGustsEnabled);
    setFeatureRowEnabled(m_autoGustDurationRow, m_config.autoGustsEnabled);

    m_parallaxSlider->setValue(qRound(m_config.parallaxDepth * 100.0f));
    m_parallaxLabel->setText(QString::number(m_config.parallaxDepth, 'f', 2) + QStringLiteral("x"));

    // Dynamic Weather
    m_weatherCycleCheck->setChecked(m_config.weatherCycleEnabled);
    m_weatherCyclePeriodSlider->setValue(m_config.weatherCyclePeriodMin);
    m_weatherCyclePeriodLabel->setText(QString::number(m_config.weatherCyclePeriodMin) + QStringLiteral(" min"));
    m_weatherIntensityScaleSlider->setValue(qRound(m_config.weatherIntensityScale * 100.0f));
    m_weatherIntensityScaleLabel->setText(QString::number(m_config.weatherIntensityScale, 'f', 2) + QStringLiteral("x"));
    m_weatherAllowBlizzardCheck->setChecked(m_config.weatherAllowBlizzard);
    setFeatureRowEnabled(m_weatherCyclePeriodRow, m_config.weatherCycleEnabled);
    setFeatureRowEnabled(m_weatherIntensityScaleRow, m_config.weatherCycleEnabled);
    setFeatureRowEnabled(m_weatherAllowBlizzardRow, m_config.weatherCycleEnabled);

    // Mouse Interaction
    m_repulsionRadiusSlider->setValue(qRound(m_config.mouseRepulsionRadius));
    m_repulsionRadiusLabel->setText(QString::number(qRound(m_config.mouseRepulsionRadius)) + QStringLiteral(" px"));

    m_repulsionForceSlider->setValue(qRound(m_config.mouseRepulsionForce));
    m_repulsionForceLabel->setText(QString::number(qRound(m_config.mouseRepulsionForce)));
    m_cursorAccumCheck->setChecked(m_config.cursorAccumulationEnabled);
    m_cursorShoveCheck->setChecked(m_config.cursorShoveEnabled);
    m_cursorShoveForceSlider->setValue(qRound(m_config.cursorShoveForce * 100.0f));
    m_cursorShoveForceLabel->setText(QString::number(m_config.cursorShoveForce, 'f', 2) + QStringLiteral("x"));
    setFeatureRowEnabled(m_cursorShoveForceRow, m_config.cursorShoveEnabled);
    if (m_cursorMeltCheck) {
        m_cursorMeltCheck->setChecked(m_config.cursorMeltEnabled);
    }

    // Piling & Melting
    m_accumLimitSlider->setValue(qRound(m_config.accumulationHeightLimit));
    m_accumLimitLabel->setText(QString::number(qRound(m_config.accumulationHeightLimit)) + QStringLiteral(" px"));

    m_accumulationGainSlider->setValue(qRound(m_config.accumulationGain * 100.0f));
    m_accumulationGainLabel->setText(QString::number(m_config.accumulationGain, 'f', 2) +
                                     QStringLiteral("x"));
    m_windowPileHeightLimitSlider->setValue(qRound(m_config.windowPileHeightLimit));
    if (m_config.windowPileHeightLimit > 0.5f) {
        m_windowPileHeightLimitLabel->setText(
            QString::number(qRound(m_config.windowPileHeightLimit)) + QStringLiteral(" px"));
    } else {
        m_windowPileHeightLimitLabel->setText(QStringLiteral("Follow Max Depth"));
    }
    m_persistAccumulationCheck->setChecked(m_config.persistAccumulation);

    const bool pilingActive = m_config.accumulationHeightLimit > 0.5f;
    m_windowSnowCheck->setChecked(m_config.windowSnowEnabled);
    if (m_windowSnowRow) {
        m_windowSnowRow->setEnabled(pilingActive);
    }
    m_windowShakeCheck->setChecked(m_config.windowShakeAvalanche);
    if (m_windowShakeRow) {
        m_windowShakeRow->setEnabled(m_config.windowSnowEnabled && pilingActive);
    }
    m_windowSnowBoostSlider->setValue(qRound(m_config.windowSnowBoost * 100.0f));
    m_windowSnowBoostLabel->setText(QString::number(m_config.windowSnowBoost, 'f', 2) + QStringLiteral("x"));
    m_windowMeltScaleSlider->setValue(qRound(m_config.windowMeltScale * 100.0f));
    m_windowMeltScaleLabel->setText(QString::number(m_config.windowMeltScale, 'f', 2) + QStringLiteral("x"));
    m_windowGustRetentionSlider->setValue(qRound(m_config.windowGustRetention * 100.0f));
    m_windowGustRetentionLabel->setText(QString::number(qRound(m_config.windowGustRetention * 100.0f)) + QStringLiteral("%"));
    m_windowSlideCheck->setChecked(m_config.windowSlideEnabled);
    m_windowSlideScaleSlider->setValue(qRound(m_config.windowSlideScale * 100.0f));
    m_windowSlideScaleLabel->setText(QString::number(m_config.windowSlideScale, 'f', 2) + QStringLiteral("x"));
    const bool windowPilingActive = m_config.windowSnowEnabled && pilingActive;
    setFeatureRowEnabled(m_windowPileHeightLimitRow, windowPilingActive);
    setFeatureRowEnabled(m_windowSnowBoostRow, windowPilingActive);
    setFeatureRowEnabled(m_windowMeltScaleRow, windowPilingActive);
    setFeatureRowEnabled(m_windowGustRetentionRow, windowPilingActive);
    setFeatureRowEnabled(m_windowSlideEnabledRow, windowPilingActive);
    setFeatureRowEnabled(m_windowSlideScaleRow, windowPilingActive && m_config.windowSlideEnabled);

    m_meltRateSlider->setValue(qRound(m_config.meltRate * 1000.0f));
    m_linkMeltCheck->setChecked(m_config.linkMeltToFallRate);
    if (m_config.linkMeltToFallRate) {
        const float baseDensity = static_cast<float>(SnowConfig{}.flakeDensity);
        const float eff = m_config.meltRate * (static_cast<float>(m_config.flakeDensity) / baseDensity) * m_config.fallSpeed;
        m_meltRateLabel->setText(QStringLiteral("%1 (%2 eff)").arg(formatMeltRate(m_config.meltRate),
                                                                    formatMeltRate(eff)));
    } else {
        m_meltRateLabel->setText(formatMeltRate(m_config.meltRate) + QStringLiteral(" px/s"));
    }

    m_autoTaskbarCheck->setChecked(m_config.autoDetectTaskbar);
    m_taskbarOffsetSlider->setValue(m_config.taskbarOffset);
    m_taskbarOffsetLabel->setText(QString::number(m_config.taskbarOffset) + QStringLiteral(" px"));
    if (m_taskbarOffsetRow) {
        m_taskbarOffsetRow->setEnabled(!m_config.autoDetectTaskbar);
    }

    // Icicles
    m_iciclesCheck->setChecked(m_config.iciclesEnabled);
    m_topIciclesCheck->setChecked(m_config.topIciclesEnabled);
    if (m_topIciclesRow) {
        m_topIciclesRow->setEnabled(m_config.iciclesEnabled);
    }
    m_windowIciclesCheck->setChecked(m_config.windowIciclesEnabled);
    if (m_windowIciclesRow) {
        m_windowIciclesRow->setEnabled(m_config.iciclesEnabled);
    }
    const bool anyIcicles = m_config.iciclesEnabled && (m_config.topIciclesEnabled || m_config.windowIciclesEnabled);
    m_icicleScaleSlider->setValue(qRound(m_config.icicleScale * 100.0f));
    m_icicleScaleLabel->setText(QString::number(m_config.icicleScale, 'f', 2) + QStringLiteral("x"));
    if (m_icicleScaleRow) {
        m_icicleScaleRow->setEnabled(anyIcicles);
    }

    // Corner Decor & Atmosphere
    m_treeCheck->setChecked(m_config.treeEnabled);
    if (m_treeWindCheck) {
        m_treeWindCheck->setChecked(m_config.treeWindEnabled);
    }
    if (m_treeWindRow) {
        m_treeWindRow->setEnabled(m_config.treeEnabled);
    }
    m_snowmanCheck->setChecked(m_config.snowmanEnabled);
    if (m_snowmanWindCheck) {
        m_snowmanWindCheck->setChecked(m_config.snowmanWindEnabled);
    }
    if (m_snowmanWindRow) {
        m_snowmanWindRow->setEnabled(m_config.snowmanEnabled);
    }
    const bool anySceneDecor = m_config.treeEnabled || m_config.snowmanEnabled;
    m_treeLeftCheck->setChecked(m_config.treeOnLeft);
    if (m_treeLeftRow) {
        m_treeLeftRow->setEnabled(m_config.treeEnabled || (m_config.snowmanEnabled && m_config.snowmanCorner == 0));
    }
    if (m_snowmanCornerCombo) {
        const int idx = m_snowmanCornerCombo->findData(m_config.snowmanCorner);
        m_snowmanCornerCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_snowmanCornerRow) {
        m_snowmanCornerRow->setEnabled(m_config.snowmanEnabled);
    }
    m_treeScaleSlider->setValue(qRound(m_config.treeScale * 100.0f));
    m_treeScaleLabel->setText(QString::number(m_config.treeScale, 'f', 2) + QStringLiteral("x"));
    if (m_treeScaleRow) {
        m_treeScaleRow->setEnabled(anySceneDecor);
    }
    if (m_tintDecorAccentCheck) {
        m_tintDecorAccentCheck->setChecked(m_config.tintDecorWithAccent);
    }
    if (m_tintDecorAccentRow) {
        m_tintDecorAccentRow->setEnabled(anySceneDecor);
    }

    m_frostSlider->setValue(qRound(m_config.cornerFrostOpacity * 100.0f));
    m_frostLabel->setText(QString::number(qRound(m_config.cornerFrostOpacity * 100.0f)) + QStringLiteral("%"));

    m_brightnessSlider->setValue(qRound(m_config.overlayBrightness * 100.0f));
    m_brightnessLabel->setText(QString::number(qRound(m_config.overlayBrightness * 100.0f)) + QStringLiteral("%"));

    // Christmas Lights
    m_lightsTopCheck->setChecked(m_config.lightsTop);
    m_lightsBottomCheck->setChecked(m_config.lightsBottom);
    m_lightsLeftCheck->setChecked(m_config.lightsLeft);
    m_lightsRightCheck->setChecked(m_config.lightsRight);
    if (m_lightsActiveWindowCheck) {
        m_lightsActiveWindowCheck->setChecked(m_config.activeWindowLightsEnabled);
    }
    const bool anyLights = m_config.lightsTop || m_config.lightsBottom ||
                           m_config.lightsLeft || m_config.lightsRight ||
                           m_config.activeWindowLightsEnabled;
    if (m_lightsThemeCombo) {
        const int idx = m_lightsThemeCombo->findData(m_config.lightsTheme);
        m_lightsThemeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_lightsPatternCombo) {
        const int idx = m_lightsPatternCombo->findData(m_config.lightsPattern);
        m_lightsPatternCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_lightsThemeRow) {
        m_lightsThemeRow->setEnabled(anyLights);
    }
    m_lightsScaleSlider->setValue(qRound(m_config.lightsScale * 100.0f));
    m_lightsScaleLabel->setText(QString::number(m_config.lightsScale, 'f', 2) + QStringLiteral("x"));
    if (m_lightsScaleRow) {
        m_lightsScaleRow->setEnabled(anyLights);
    }
    m_twinkleSlider->setValue(qRound(m_config.twinkleSpeed * 10.0f));
    m_twinkleLabel->setText(QString::number(m_config.twinkleSpeed, 'f', 1));
    if (m_twinkleRow) {
        m_twinkleRow->setEnabled(anyLights);
    }
    if (m_lightsWindCheck) {
        m_lightsWindCheck->setChecked(m_config.lightsWindEnabled);
    }
    if (m_lightsWindRow) {
        m_lightsWindRow->setEnabled(anyLights);
    }
    if (m_audioReactiveCheck) {
        m_audioReactiveCheck->setChecked(m_config.audioReactiveLightsEnabled);
    }
    if (m_audioReactiveRow) {
        m_audioReactiveRow->setEnabled(anyLights && (LINUX_SNOW_HAS_PIPEWIRE != 0));
    }
    if (m_audioSensitivitySlider && m_audioSensitivityLabel) {
        m_audioSensitivitySlider->setValue(qRound(m_config.audioReactiveSensitivity * 100.0f));
        m_audioSensitivityLabel->setText(
            QString::number(m_config.audioReactiveSensitivity, 'f', 2) + QStringLiteral("x"));
    }
    if (m_audioSensitivityRow) {
        m_audioSensitivityRow->setEnabled(
            anyLights && m_config.audioReactiveLightsEnabled && (LINUX_SNOW_HAS_PIPEWIRE != 0));
    }

    // Santa's Sleigh & Gift Drops
    m_reindeerCheck->setChecked(m_config.reindeerEnabled);
    if (m_flyReindeerBtn) {
        m_flyReindeerBtn->setEnabled(m_config.reindeerEnabled);
    }
    m_reindeerIntervalSlider->setValue(qRound(m_config.reindeerIntervalSec));
    m_reindeerIntervalLabel->setText(QString::number(qRound(m_config.reindeerIntervalSec)) + QStringLiteral(" s"));
    if (m_sleighIntervalRow) {
        m_sleighIntervalRow->setEnabled(m_config.reindeerEnabled);
    }
    m_sleighScaleSlider->setValue(qRound(m_config.sleighScale * 100.0f));
    m_sleighScaleLabel->setText(QString::number(m_config.sleighScale, 'f', 2) + QStringLiteral("x"));
    if (m_sleighScaleRow) {
        m_sleighScaleRow->setEnabled(m_config.reindeerEnabled);
    }
    m_giftDropCheck->setChecked(m_config.sleighGiftDropEnabled);
    if (m_giftDropRow) {
        m_giftDropRow->setEnabled(m_config.reindeerEnabled);
    }

    const bool giftsActive = m_config.reindeerEnabled && m_config.sleighGiftDropEnabled;
    m_giftClickCheck->setChecked(m_config.giftClickEnabled);
    if (m_giftClickRow) {
        m_giftClickRow->setEnabled(giftsActive);
    }
    m_giftMaxCountSlider->setValue(m_config.giftMaxCount);
    m_giftMaxCountLabel->setText(QString::number(m_config.giftMaxCount) +
                                   (m_config.giftMaxCount == 1 ? QStringLiteral(" gift") : QStringLiteral(" gifts")));
    if (m_giftMaxCountRow) {
        m_giftMaxCountRow->setEnabled(giftsActive);
    }
    m_giftScaleSlider->setValue(qRound(m_config.giftScale * 100.0f));
    m_giftScaleLabel->setText(QString::number(m_config.giftScale, 'f', 2) + QStringLiteral("x"));
    if (m_giftScaleRow) {
        m_giftScaleRow->setEnabled(giftsActive);
    }
    m_giftFallSpeedSlider->setValue(qRound(m_config.giftFallSpeed * 100.0f));
    m_giftFallSpeedLabel->setText(QString::number(m_config.giftFallSpeed, 'f', 2) + QStringLiteral("x"));
    if (m_giftFallSpeedRow) {
        m_giftFallSpeedRow->setEnabled(giftsActive);
    }

    // Snowball
    m_snowballCheck->setChecked(m_config.snowballEnabled);
    m_snowballScaleSlider->setValue(qRound(m_config.snowballScale * 100.0f));
    m_snowballScaleLabel->setText(QString::number(m_config.snowballScale, 'f', 2) + QStringLiteral("x"));
    m_snowballThrowSpeedSlider->setValue(qRound(m_config.snowballThrowSpeed * 100.0f));
    m_snowballThrowSpeedLabel->setText(QString::number(m_config.snowballThrowSpeed, 'f', 2) + QStringLiteral("x"));
    m_snowballCooldownMsSlider->setValue(m_config.snowballCooldownMs);
    m_snowballCooldownMsLabel->setText(QString::number(m_config.snowballCooldownMs) + QStringLiteral(" ms"));
    m_snowballArmTimeoutSecSlider->setValue(m_config.snowballArmTimeoutSec);
    m_snowballArmTimeoutSecLabel->setText(QString::number(m_config.snowballArmTimeoutSec) + QStringLiteral(" s"));
    setFeatureRowEnabled(m_snowballScaleRow, m_config.snowballEnabled);
    setFeatureRowEnabled(m_snowballThrowSpeedRow, m_config.snowballEnabled);
    setFeatureRowEnabled(m_snowballCooldownMsRow, m_config.snowballEnabled);
    setFeatureRowEnabled(m_snowballArmTimeoutSecRow, m_config.snowballEnabled);
    if (m_armSnowballBtn) {
        m_armSnowballBtn->setEnabled(m_config.snowballEnabled);
    }

    // Performance & System
    if (m_scheduleCheck) {
        m_scheduleCheck->setChecked(m_config.seasonalScheduleEnabled);
    }
    if (m_scheduleStartMonthCombo) {
        const int idx = m_scheduleStartMonthCombo->findData(m_config.scheduleStartMonth);
        m_scheduleStartMonthCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_scheduleStartDayCombo) {
        const int idx = m_scheduleStartDayCombo->findData(m_config.scheduleStartDay);
        m_scheduleStartDayCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_scheduleEndMonthCombo) {
        const int idx = m_scheduleEndMonthCombo->findData(m_config.scheduleEndMonth);
        m_scheduleEndMonthCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_scheduleEndDayCombo) {
        const int idx = m_scheduleEndDayCombo->findData(m_config.scheduleEndDay);
        m_scheduleEndDayCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_scheduleStartRow) {
        m_scheduleStartRow->setEnabled(m_config.seasonalScheduleEnabled);
    }
    if (m_scheduleEndRow) {
        m_scheduleEndRow->setEnabled(m_config.seasonalScheduleEnabled);
    }
    if (m_maxFpsCombo) {
        // Prune stale dynamic "Custom" entries first so the combo never accumulates.
        for (int i = m_maxFpsCombo->count() - 1; i >= 0; --i) {
            const int v = m_maxFpsCombo->itemData(i).toInt();
            if (v != 0 && v != 60 && v != 90 && v != 120 && v != 144 && v != 240) {
                m_maxFpsCombo->removeItem(i);
            }
        }
        const int idx = m_maxFpsCombo->findData(m_config.maxFps);
        if (idx >= 0) {
            m_maxFpsCombo->setCurrentIndex(idx);
        } else if (m_config.maxFps > 0) {
            // Arbitrary caps (clamp allows 30-240) keep a dynamic "Custom" entry so
            // sync no longer collapses them to "Screen Refresh Rate" (0), which the
            // next edit would then persist.
            m_maxFpsCombo->addItem(QStringLiteral("Custom (%1 FPS)").arg(m_config.maxFps),
                                   m_config.maxFps);
            m_maxFpsCombo->setCurrentIndex(m_maxFpsCombo->count() - 1);
        } else {
            m_maxFpsCombo->setCurrentIndex(0);
        }
    }
    if (m_vsyncCheck) {
        m_vsyncCheck->setChecked(m_config.vsyncEnabled);
    }
    if (m_computeShaderCheck) {
        m_computeShaderCheck->setChecked(m_config.computeShaderEnabled);
        const bool computeOverridden = (m_cliComputeOverride != -1);
        m_computeShaderCheck->setEnabled(!computeOverridden);
        m_computeShaderCheck->setToolTip(
            computeOverridden
                ? QStringLiteral("Overridden by the %1 command-line flag for this run; "
                                  "the setting applies to future launches.")
                      .arg(m_cliComputeOverride == 0 ? QStringLiteral("--no-compute")
                                                    : QStringLiteral("--compute"))
                : QString());
        m_computeShaderCheck->setAccessibleDescription(m_computeShaderCheck->toolTip());
    }
    if (m_perfDebugCheck) {
        m_perfDebugCheck->setChecked(m_config.perfDebugEnabled);
        const bool perfDebugOverridden = m_cliPerfDebugOverride;
        m_perfDebugCheck->setEnabled(!perfDebugOverridden);
        m_perfDebugCheck->setToolTip(
            perfDebugOverridden
                ? QStringLiteral("Overridden by the --perf-debug command-line flag "
                                 "for this run; the setting applies to future launches.")
                : QString());
        m_perfDebugCheck->setAccessibleDescription(m_perfDebugCheck->toolTip());
    }
    if (m_overlayLayerCombo) {
        const int idx = m_overlayLayerCombo->findData(m_config.behindWindows);
        m_overlayLayerCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_decorPrimaryOnlyCheck) {
        m_decorPrimaryOnlyCheck->setChecked(m_config.decorPrimaryOnly);
    }
    m_nightLightCheck->setChecked(m_config.nightLightSync);
    m_accentSyncCheck->setChecked(m_config.accentColorSync);
    if (m_customAccentRow) {
        m_customAccentRow->setEnabled(!m_config.accentColorSync);
    }
    if (m_customAccentBtn) {
        const QPalette sysPal = QGuiApplication::palette();
        const QColor activeCol = m_config.accentColorSync
                                     ? sysPal.color(QPalette::Highlight)
                                     : QColor(m_config.customAccentColor);
        const QColor swatchBorder(sysPal.color(QPalette::WindowText).red(),
                                  sysPal.color(QPalette::WindowText).green(),
                                  sysPal.color(QPalette::WindowText).blue(),
                                  120);
        m_customAccentBtn->setIcon(makeColorSwatchIcon(activeCol, swatchBorder));
        m_customAccentBtn->setText(
            m_config.accentColorSync
                ? QStringLiteral("Plasma Accent  ") + activeCol.name().toUpper()
                : QStringLiteral("Choose Color  ") + activeCol.name().toUpper());
    }
    if (m_config.accentColorSync != m_appliedAccentSync ||
        m_config.customAccentColor != m_appliedCustomAccent) {
        applyTheme();
    }
    m_powerAwareCheck->setChecked(m_config.powerAwareThrottling);
    if (m_batteryPresetCombo) {
        const int bIdx = m_batteryPresetCombo->findData(m_config.batteryPreset);
        m_batteryPresetCombo->setCurrentIndex(bIdx >= 0 ? bIdx : 0);
    }
    if (m_batteryPresetRow) {
        m_batteryPresetRow->setEnabled(m_config.powerAwareThrottling);
    }
    if (m_pauseScreenLockCheck) {
        m_pauseScreenLockCheck->setChecked(m_config.pauseOnScreenLock);
    }
    if (m_idleThrottleCheck) {
        m_idleThrottleCheck->setChecked(m_config.idleThrottleEnabled);
    }
    if (m_idleTimeoutSlider && m_idleTimeoutLabel) {
        m_idleTimeoutSlider->setValue(m_config.idleTimeoutSec);
        m_idleTimeoutLabel->setText(QString::number(m_config.idleTimeoutSec) + QStringLiteral(" s"));
    }
    if (m_idleTimeoutRow) {
        m_idleTimeoutRow->setEnabled(m_config.idleThrottleEnabled);
    }
    if (m_idleFpsCapSlider && m_idleFpsCapLabel) {
        m_idleFpsCapSlider->setValue(m_config.idleFpsCap);
        m_idleFpsCapLabel->setText(QString::number(m_config.idleFpsCap) + QStringLiteral(" FPS"));
    }
    if (m_idleFpsCapRow) {
        m_idleFpsCapRow->setEnabled(m_config.idleThrottleEnabled);
    }
    // Adaptive Quality
    m_adaptiveQualityCheck->setChecked(m_config.adaptiveQualityEnabled);
    m_adaptiveQualityMinScaleSlider->setValue(qRound(m_config.adaptiveQualityMinScale * 100.0f));
    m_adaptiveQualityMinScaleLabel->setText(
        QString::number(m_config.adaptiveQualityMinScale, 'f', 2) + QStringLiteral("x"));
    m_adaptiveQualitySensitivitySlider->setValue(qRound(m_config.adaptiveQualitySensitivity * 100.0f));
    m_adaptiveQualitySensitivityLabel->setText(
        QString::number(m_config.adaptiveQualitySensitivity, 'f', 2) + QStringLiteral("x"));
    setFeatureRowEnabled(m_adaptiveQualityMinScaleRow, m_config.adaptiveQualityEnabled);
    setFeatureRowEnabled(m_adaptiveQualitySensitivityRow, m_config.adaptiveQualityEnabled);

    // Real Weather
    m_weatherSyncCheck->setChecked(m_config.weatherSyncEnabled);
    if (m_weatherLatitudeEdit->text() != m_config.weatherLatitude) {
        m_weatherLatitudeEdit->setText(m_config.weatherLatitude);
    }
    if (m_weatherLongitudeEdit->text() != m_config.weatherLongitude) {
        m_weatherLongitudeEdit->setText(m_config.weatherLongitude);
    }
    m_weatherAutoLocateCheck->setChecked(m_config.weatherAutoLocate);
    m_weatherSyncIntervalMinSlider->setValue(m_config.weatherSyncIntervalMin);
    m_weatherSyncIntervalMinLabel->setText(
        QString::number(m_config.weatherSyncIntervalMin) + QStringLiteral(" min"));
    m_weatherInfluenceSlider->setValue(qRound(m_config.weatherInfluence * 100.0f));
    m_weatherInfluenceLabel->setText(
        QString::number(m_config.weatherInfluence, 'f', 2) + QStringLiteral("x"));
    setFeatureRowEnabled(m_weatherLatitudeRow, m_config.weatherSyncEnabled);
    setFeatureRowEnabled(m_weatherLongitudeRow, m_config.weatherSyncEnabled);
    setFeatureRowEnabled(m_weatherAutoLocateRow, m_config.weatherSyncEnabled);
    setFeatureRowEnabled(m_weatherSyncIntervalRow, m_config.weatherSyncEnabled);
    setFeatureRowEnabled(m_weatherInfluenceRow, m_config.weatherSyncEnabled);

    m_autoPauseMediaCheck->setChecked(m_config.autoPauseOnMedia);
    if (m_excludedAppsEdit->text() != m_config.excludedAppClasses) {
        m_excludedAppsEdit->setText(m_config.excludedAppClasses);
    }
    if (m_excludedAppsRow) {
        m_excludedAppsRow->setEnabled(m_config.autoPauseOnMedia);
    }
    if (m_activeDimmingCheck) {
        m_activeDimmingCheck->setChecked(m_config.activeWindowDimmingEnabled);
    }
    const QString dimmedJoined = m_config.dimmedAppClasses.join(QStringLiteral(", "));
    if (m_dimmedAppsEdit && m_dimmedAppsEdit->text() != dimmedJoined) {
        m_dimmedAppsEdit->setText(dimmedJoined);
    }
    if (m_dimmedAppsRow) {
        m_dimmedAppsRow->setEnabled(m_config.activeWindowDimmingEnabled);
    }
    if (m_dimmedBrightnessSlider && m_dimmedBrightnessLabel) {
        m_dimmedBrightnessSlider->setValue(qRound(m_config.dimmedOverlayBrightness * 100.0f));
        m_dimmedBrightnessLabel->setText(
            QString::number(qRound(m_config.dimmedOverlayBrightness * 100.0f)) + QStringLiteral("%"));
    }
    if (m_dimmedBrightnessRow) {
        m_dimmedBrightnessRow->setEnabled(m_config.activeWindowDimmingEnabled);
    }

    if (m_autostartCheck) {
        m_autostartCheck->setChecked(m_autostartEnabledCached);
    }
    if (m_deletePresetBtn) {
        m_deletePresetBtn->setEnabled(!m_cachedPresets.isEmpty());
    }

    updateResetButtons();
    refreshMonitorChoices();
    m_updatingUi = false;
}

void SettingsDialog::emitUpdatedConfig(bool immediate)
{
    m_config.flakeDensity = m_densitySlider->value();
    m_config.flakeScale = static_cast<float>(m_flakeScaleSlider->value()) / 100.0f;
    if (m_flakeStyleCombo) {
        m_config.snowflakeStyle = m_flakeStyleCombo->currentData().toInt();
    }
    m_config.fallSpeed = static_cast<float>(m_speedSlider->value()) / 100.0f;
    m_config.windStrength = static_cast<float>(m_windSlider->value()) / 100.0f;
    if (m_windModeCombo) {
        m_config.windMode = m_windModeCombo->currentData().toInt();
    }
    m_config.autoGustsEnabled = m_autoGustsCheck->isChecked();
    m_config.autoGustStrength = static_cast<float>(m_autoGustStrengthSlider->value()) / 100.0f;
    m_config.autoGustCooldownSec = static_cast<float>(m_autoGustCooldownSlider->value());
    m_config.autoGustDurationSec = static_cast<float>(m_autoGustDurationSlider->value()) / 10.0f;
    m_config.parallaxDepth = static_cast<float>(m_parallaxSlider->value()) / 100.0f;

    m_config.weatherCycleEnabled = m_weatherCycleCheck->isChecked();
    m_config.weatherCyclePeriodMin = m_weatherCyclePeriodSlider->value();
    m_config.weatherIntensityScale = static_cast<float>(m_weatherIntensityScaleSlider->value()) / 100.0f;
    m_config.weatherAllowBlizzard = m_weatherAllowBlizzardCheck->isChecked();

    m_config.mouseRepulsionRadius = static_cast<float>(m_repulsionRadiusSlider->value());
    m_config.mouseRepulsionForce = static_cast<float>(m_repulsionForceSlider->value());
    m_config.cursorAccumulationEnabled = m_cursorAccumCheck->isChecked();
    const bool prevShove = m_config.cursorShoveEnabled;
    const bool prevMelt = m_config.cursorMeltEnabled;
    m_config.cursorShoveEnabled = m_cursorShoveCheck->isChecked();
    if (m_cursorMeltCheck) {
        m_config.cursorMeltEnabled = m_cursorMeltCheck->isChecked();
    }
    if (m_config.cursorShoveEnabled && m_config.cursorMeltEnabled) {
        if (!prevShove) {
            m_config.cursorMeltEnabled = false;
        } else if (!prevMelt) {
            m_config.cursorShoveEnabled = false;
        } else {
            m_config.cursorMeltEnabled = false;
        }
        const QSignalBlocker b1(m_cursorShoveCheck);
        if (m_cursorMeltCheck) {
            const QSignalBlocker b2(m_cursorMeltCheck);
            m_cursorMeltCheck->setChecked(m_config.cursorMeltEnabled);
        }
        m_cursorShoveCheck->setChecked(m_config.cursorShoveEnabled);
    }
    m_config.cursorShoveForce = static_cast<float>(m_cursorShoveForceSlider->value()) / 100.0f;

    m_config.accumulationHeightLimit = static_cast<float>(m_accumLimitSlider->value());
    m_config.accumulationGain = static_cast<float>(m_accumulationGainSlider->value()) / 100.0f;
    m_config.windowPileHeightLimit = static_cast<float>(m_windowPileHeightLimitSlider->value());
    m_config.persistAccumulation = m_persistAccumulationCheck->isChecked();
    m_config.autoDetectTaskbar = m_autoTaskbarCheck->isChecked();
    m_config.taskbarOffset = m_taskbarOffsetSlider->value();
    m_config.meltRate = static_cast<float>(m_meltRateSlider->value()) / 1000.0f;
    m_config.windowSnowEnabled = m_windowSnowCheck->isChecked();
    m_config.linkMeltToFallRate = m_linkMeltCheck->isChecked();
    m_config.windowShakeAvalanche = m_windowShakeCheck->isChecked();
    m_config.windowSnowBoost = static_cast<float>(m_windowSnowBoostSlider->value()) / 100.0f;
    m_config.windowMeltScale = static_cast<float>(m_windowMeltScaleSlider->value()) / 100.0f;
    m_config.windowGustRetention = static_cast<float>(m_windowGustRetentionSlider->value()) / 100.0f;
    m_config.windowSlideEnabled = m_windowSlideCheck->isChecked();
    m_config.windowSlideScale = static_cast<float>(m_windowSlideScaleSlider->value()) / 100.0f;
    m_config.iciclesEnabled = m_iciclesCheck->isChecked();
    m_config.topIciclesEnabled = m_topIciclesCheck->isChecked();
    m_config.windowIciclesEnabled = m_windowIciclesCheck->isChecked();
    m_config.icicleScale = static_cast<float>(m_icicleScaleSlider->value()) / 100.0f;

    m_config.lightsTop = m_lightsTopCheck->isChecked();
    m_config.lightsBottom = m_lightsBottomCheck->isChecked();
    m_config.lightsLeft = m_lightsLeftCheck->isChecked();
    m_config.lightsRight = m_lightsRightCheck->isChecked();
    if (m_lightsActiveWindowCheck) {
        m_config.activeWindowLightsEnabled = m_lightsActiveWindowCheck->isChecked();
    }
    if (m_lightsThemeCombo) {
        m_config.lightsTheme = m_lightsThemeCombo->currentData().toInt();
    }
    if (m_lightsPatternCombo) {
        m_config.lightsPattern = m_lightsPatternCombo->currentData().toInt();
    }
    m_config.lightsScale = static_cast<float>(m_lightsScaleSlider->value()) / 100.0f;
    m_config.twinkleSpeed = static_cast<float>(m_twinkleSlider->value()) / 10.0f;
    if (m_lightsWindCheck) {
        m_config.lightsWindEnabled = m_lightsWindCheck->isChecked();
    }
    if (m_audioReactiveCheck) {
        m_config.audioReactiveLightsEnabled = m_audioReactiveCheck->isChecked();
    }
    if (m_audioSensitivitySlider) {
        m_config.audioReactiveSensitivity =
            static_cast<float>(m_audioSensitivitySlider->value()) / 100.0f;
    }
    m_config.cornerFrostOpacity = static_cast<float>(m_frostSlider->value()) / 100.0f;
    m_config.overlayBrightness = static_cast<float>(m_brightnessSlider->value()) / 100.0f;

    m_config.reindeerEnabled = m_reindeerCheck->isChecked();
    m_config.sleighGiftDropEnabled = m_giftDropCheck->isChecked();
    m_config.reindeerIntervalSec = static_cast<float>(m_reindeerIntervalSlider->value());
    m_config.sleighScale = static_cast<float>(m_sleighScaleSlider->value()) / 100.0f;
    m_config.giftMaxCount = m_giftMaxCountSlider->value();
    m_config.giftScale = static_cast<float>(m_giftScaleSlider->value()) / 100.0f;
    m_config.giftFallSpeed = static_cast<float>(m_giftFallSpeedSlider->value()) / 100.0f;
    m_config.giftClickEnabled = m_giftClickCheck->isChecked();

    m_config.snowballEnabled = m_snowballCheck->isChecked();
    m_config.snowballScale = static_cast<float>(m_snowballScaleSlider->value()) / 100.0f;
    m_config.snowballThrowSpeed = static_cast<float>(m_snowballThrowSpeedSlider->value()) / 100.0f;
    m_config.snowballCooldownMs = m_snowballCooldownMsSlider->value();
    m_config.snowballArmTimeoutSec = m_snowballArmTimeoutSecSlider->value();

    m_config.treeEnabled = m_treeCheck->isChecked();
    if (m_treeWindCheck) {
        m_config.treeWindEnabled = m_treeWindCheck->isChecked();
    }
    m_config.treeScale = static_cast<float>(m_treeScaleSlider->value()) / 100.0f;
    m_config.treeOnLeft = m_treeLeftCheck->isChecked();
    m_config.snowmanEnabled = m_snowmanCheck->isChecked();
    if (m_snowmanWindCheck) {
        m_config.snowmanWindEnabled = m_snowmanWindCheck->isChecked();
    }
    if (m_snowmanCornerCombo) {
        m_config.snowmanCorner = m_snowmanCornerCombo->currentData().toInt();
    }
    if (m_tintDecorAccentCheck) {
        m_config.tintDecorWithAccent = m_tintDecorAccentCheck->isChecked();
    }

    if (m_scheduleCheck) {
        m_config.seasonalScheduleEnabled = m_scheduleCheck->isChecked();
    }
    if (m_scheduleStartMonthCombo) {
        m_config.scheduleStartMonth = m_scheduleStartMonthCombo->currentData().toInt();
    }
    if (m_scheduleStartDayCombo) {
        m_config.scheduleStartDay = m_scheduleStartDayCombo->currentData().toInt();
    }
    if (m_scheduleEndMonthCombo) {
        m_config.scheduleEndMonth = m_scheduleEndMonthCombo->currentData().toInt();
    }
    if (m_scheduleEndDayCombo) {
        m_config.scheduleEndDay = m_scheduleEndDayCombo->currentData().toInt();
    }

    if (m_maxFpsCombo) {
        m_config.maxFps = m_maxFpsCombo->currentData().toInt();
    }
    if (m_vsyncCheck) {
        m_config.vsyncEnabled = m_vsyncCheck->isChecked();
    }
    if (m_computeShaderCheck) {
        m_config.computeShaderEnabled = m_computeShaderCheck->isChecked();
    }
    if (m_perfDebugCheck) {
        m_config.perfDebugEnabled = m_perfDebugCheck->isChecked();
    }
    if (m_overlayLayerCombo) {
        m_config.behindWindows = m_overlayLayerCombo->currentData().toBool();
    }
    if (m_decorPrimaryOnlyCheck) {
        m_config.decorPrimaryOnly = m_decorPrimaryOnlyCheck->isChecked();
    }

    m_config.nightLightSync = m_nightLightCheck->isChecked();
    m_config.accentColorSync = m_accentSyncCheck->isChecked();
    m_config.powerAwareThrottling = m_powerAwareCheck->isChecked();
    if (m_pauseScreenLockCheck) {
        m_config.pauseOnScreenLock = m_pauseScreenLockCheck->isChecked();
    }
    if (m_idleThrottleCheck) {
        m_config.idleThrottleEnabled = m_idleThrottleCheck->isChecked();
    }
    if (m_idleTimeoutSlider) {
        m_config.idleTimeoutSec = m_idleTimeoutSlider->value();
    }
    if (m_idleFpsCapSlider) {
        m_config.idleFpsCap = m_idleFpsCapSlider->value();
    }
    if (m_batteryPresetCombo) {
        m_config.batteryPreset = m_batteryPresetCombo->currentData().toString();
    }
    m_config.autoPauseOnMedia = m_autoPauseMediaCheck->isChecked();
    m_config.excludedAppClasses = m_excludedAppsEdit->text();
    if (m_activeDimmingCheck) {
        m_config.activeWindowDimmingEnabled = m_activeDimmingCheck->isChecked();
    }
    if (m_dimmedAppsEdit) {
        m_config.dimmedAppClasses =
            m_dimmedAppsEdit->text().split(QLatin1Char(','), Qt::SkipEmptyParts);
    }
    if (m_dimmedBrightnessSlider) {
        m_config.dimmedOverlayBrightness =
            static_cast<float>(m_dimmedBrightnessSlider->value()) / 100.0f;
    }

    m_config.adaptiveQualityEnabled = m_adaptiveQualityCheck->isChecked();
    m_config.adaptiveQualityMinScale =
        static_cast<float>(m_adaptiveQualityMinScaleSlider->value()) / 100.0f;
    m_config.adaptiveQualitySensitivity =
        static_cast<float>(m_adaptiveQualitySensitivitySlider->value()) / 100.0f;
    m_config.weatherSyncEnabled = m_weatherSyncCheck->isChecked();
    QStringList coordinateErrors;
    if (m_weatherLatitudeEdit) {
        const CoordinateValidation lat =
            validateCoordinateText(m_weatherLatitudeEdit->text(),
                                   QStringLiteral("Latitude"),
                                   -90.0,
                                   90.0);
        if (lat.valid) {
            m_config.weatherLatitude = lat.normalized;
        } else {
            coordinateErrors.push_back(lat.error);
        }
    }
    if (m_weatherLongitudeEdit) {
        const CoordinateValidation lon =
            validateCoordinateText(m_weatherLongitudeEdit->text(),
                                   QStringLiteral("Longitude"),
                                   -180.0,
                                   180.0);
        if (lon.valid) {
            m_config.weatherLongitude = lon.normalized;
        } else {
            coordinateErrors.push_back(lon.error);
        }
    }
    m_config.weatherAutoLocate = m_weatherAutoLocateCheck->isChecked();
    m_config.weatherSyncIntervalMin = m_weatherSyncIntervalMinSlider->value();
    m_config.weatherInfluence = static_cast<float>(m_weatherInfluenceSlider->value()) / 100.0f;

    m_config.clamp();
    syncWidgetsFromConfig();
    if (immediate) {
        m_configDirty = false;
        if (m_updateTimer) {
            m_updateTimer->stop();
        }
        Q_EMIT configChanged(m_config);
    } else {
        m_configDirty = true;
        if (m_updateTimer && !m_updateTimer->isActive()) {
            m_updateTimer->start(60);
        }
    }
    // Coordinate validation feedback is applied after configChanged has been delivered so
    // synchronous AppController weather-status updates cannot immediately overwrite it.
    if (!coordinateErrors.isEmpty()) {
        showWeatherValidationStatus(coordinateErrors.join(QLatin1Char(' ')));
    }
}

QString SettingsDialog::autostartFilePath()
{
    const QString xdgConfig = qEnvironmentVariable("XDG_CONFIG_HOME",
                                                   QDir::homePath() + QStringLiteral("/.config"));
    return xdgConfig + QStringLiteral("/autostart/linux-snow.desktop");
}

bool SettingsDialog::isAutostartEnabled()
{
    return QFileInfo::exists(autostartFilePath());
}

bool SettingsDialog::setAutostartEnabled(bool enabled)
{
    const QString path = autostartFilePath();
    if (!enabled) {
        return !QFileInfo::exists(path) || QFile::remove(path);
    }

    QDir().mkpath(QFileInfo(path).absolutePath());
    const QString appPath = QCoreApplication::applicationFilePath();
    const bool systemInstall = appPath.startsWith(QStringLiteral("/usr/bin/")) ||
                                appPath.startsWith(QStringLiteral("/usr/local/bin/"));
    const QString execLine = systemInstall
                                 ? QStringLiteral("linux-snow")
                                 : quoteDesktopExecArg(appPath);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }

    const QByteArray content = QStringLiteral(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=Linux Snow\n"
        "Comment=Wayland snow and festive lights overlay\n"
        "Exec=%1\n"
        "Icon=linux-snow\n"
        "Terminal=false\n"
        "X-KDE-autostart-after=panel\n")
                                   .arg(execLine)
                                   .toUtf8();
    file.write(content);
    return file.commit();
}

QString SettingsDialog::findKWinBridgeInstaller()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList candidates = {
        appDir + QStringLiteral("/kwin-bridge/install.sh"),
        appDir + QStringLiteral("/../kwin-bridge/install.sh"),
        appDir + QStringLiteral("/../share/linux-snow/kwin-bridge/install.sh"),
        QStringLiteral("/usr/share/linux-snow/kwin-bridge/install.sh"),
        QStringLiteral("/usr/local/share/linux-snow/kwin-bridge/install.sh"),
    };
    const QString dataLoc = QStandardPaths::locate(
        QStandardPaths::GenericDataLocation, QStringLiteral("linux-snow/kwin-bridge/install.sh"));
    if (!dataLoc.isEmpty()) {
        candidates.prepend(dataLoc);
    }
    for (const QString &path : candidates) {
        const QFileInfo fi(path);
        if (fi.exists() && fi.isFile()) {
            return fi.absoluteFilePath();
        }
    }
    return {};
}

void SettingsDialog::installOrReloadKWinBridge()
{
    const QString scriptPath = findKWinBridgeInstaller();
    if (scriptPath.isEmpty()) {
        if (m_bridgeStatusLabel) {
            m_bridgeStatusLabel->setText(
                QStringLiteral("Could not locate kwin-bridge/install.sh."));
            m_bridgeStatusLabel->setProperty("statusState", QStringLiteral("warn"));
            m_bridgeStatusLabel->style()->unpolish(m_bridgeStatusLabel);
            m_bridgeStatusLabel->style()->polish(m_bridgeStatusLabel);
        }
        return;
    }

    if (m_installBridgeBtn) {
        m_installBridgeBtn->setEnabled(false);
    }
    if (m_bridgeStatusLabel) {
        m_bridgeStatusLabel->setText(QStringLiteral("Installing and reloading..."));
        m_bridgeStatusLabel->setProperty("statusState", QStringLiteral("warn"));
        m_bridgeStatusLabel->style()->unpolish(m_bridgeStatusLabel);
        m_bridgeStatusLabel->style()->polish(m_bridgeStatusLabel);
    }

    auto *proc = new QProcess(this);
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
        if (m_installBridgeBtn) {
            m_installBridgeBtn->setEnabled(true);
        }
        if (m_bridgeStatusLabel) {
            m_bridgeStatusLabel->setText(
                QStringLiteral("Install failed: %1").arg(proc->errorString()));
            m_bridgeStatusLabel->setProperty("statusState", QStringLiteral("warn"));
            m_bridgeStatusLabel->style()->unpolish(m_bridgeStatusLabel);
            m_bridgeStatusLabel->style()->polish(m_bridgeStatusLabel);
        }
        if (error == QProcess::FailedToStart) {
            proc->deleteLater();
        }
    });
    connect(proc, &QProcess::finished, this,
            [this, proc](int exitCode, QProcess::ExitStatus exitStatus) {
                if (m_installBridgeBtn) {
                    m_installBridgeBtn->setEnabled(true);
                }
                const QString errText = QString::fromUtf8(proc->readAllStandardError()).trimmed();
                if (m_bridgeStatusLabel) {
                    if (exitStatus == QProcess::NormalExit && exitCode == 0) {
                        m_bridgeStatusLabel->setText(
                            QStringLiteral("Installed and reloaded \u2014 move mouse or open a window to activate."));
                        m_bridgeStatusLabel->setProperty("statusState", QStringLiteral("ok"));
                    } else {
                        m_bridgeStatusLabel->setText(
                            QStringLiteral("Install failed (exit %1)%2")
                                .arg(exitCode)
                                .arg(errText.isEmpty() ? QString() : QStringLiteral(": ") + errText));
                        m_bridgeStatusLabel->setProperty("statusState", QStringLiteral("warn"));
                    }
                    m_bridgeStatusLabel->style()->unpolish(m_bridgeStatusLabel);
                    m_bridgeStatusLabel->style()->polish(m_bridgeStatusLabel);
                }
                proc->deleteLater();
            });
    proc->start(QStringLiteral("/usr/bin/env"), {QStringLiteral("bash"), scriptPath});
}