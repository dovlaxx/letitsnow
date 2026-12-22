#include "TrayController.h"

#include "DesktopFileUtils.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPixmap>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <array>
#include <cmath>
#include <utility>

namespace {

class NamedSnowflakeIconEngine final : public QIconEngine
{
public:
    explicit NamedSnowflakeIconEngine(QIcon fallback)
        : m_fallback(std::move(fallback))
    {
    }

    QString iconName() override
    {
        return QStringLiteral("linux-snow");
    }

    bool isNull() override
    {
        return m_fallback.isNull();
    }

    QList<QSize> availableSizes(QIcon::Mode mode, QIcon::State state) override
    {
        return m_fallback.availableSizes(mode, state);
    }

    QSize actualSize(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return m_fallback.actualSize(size, mode, state);
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return m_fallback.pixmap(size, mode, state);
    }

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) override
    {
        m_fallback.paint(painter, rect, Qt::AlignCenter, mode, state);
    }

    QIconEngine *clone() const override
    {
        return new NamedSnowflakeIconEngine(*this);
    }

private:
    QIcon m_fallback;
};

} // namespace

TrayController::TrayController(QObject *parent)
    : QObject(parent)
{
    m_menu = std::make_unique<QMenu>();

    m_pauseAction = m_menu->addAction(QStringLiteral("Pause Snow"));
    connect(m_pauseAction, &QAction::triggered, this, &TrayController::togglePauseRequested);

    QAction *settingsAction = m_menu->addAction(QStringLiteral("Open Settings..."));
    connect(settingsAction, &QAction::triggered, this, &TrayController::openSettingsRequested);

    QAction *clearAction = m_menu->addAction(QStringLiteral("Clear Accumulated Snow"));
    connect(clearAction, &QAction::triggered, this, &TrayController::clearSnowRequested);

    QAction *clearSavedAction = m_menu->addAction(QStringLiteral("Clear Saved Snow"));
    clearSavedAction->setToolTip(
        QStringLiteral("Clear live snow and delete saved snow so old piles do not return on restart"));
    connect(clearSavedAction, &QAction::triggered, this, &TrayController::clearSavedSnowRequested);

    QAction *reindeerAction = m_menu->addAction(QStringLiteral("Fly Reindeer Now"));
    connect(reindeerAction, &QAction::triggered, this, &TrayController::triggerReindeerRequested);

    QAction *gustAction = m_menu->addAction(QStringLiteral("Blow Wind Gust Now"));
    connect(gustAction, &QAction::triggered, this, &TrayController::triggerGustRequested);

    m_snowballAction = m_menu->addAction(QStringLiteral("Arm Snowballs"));
    m_snowballAction->setCheckable(true);
    m_snowballAction->setEnabled(false);
    m_snowballAction->setToolTip(
        QStringLiteral("Arm the click catcher to throw snowballs (right-click disarms)"));
    connect(m_snowballAction, &QAction::triggered, this, [this](bool checked) {
        Q_EMIT snowballArmToggled(checked);
    });

    QMenu *presetsMenu = m_menu->addMenu(QStringLiteral("Presets"));
    for (const QString &name : SnowConfig::builtInPresetNames()) {
        QAction *act = presetsMenu->addAction(name);
        connect(act, &QAction::triggered, this, [this, name]() {
            SnowConfig cfg;
            if (SnowConfig::resolvePreset(name, cfg)) {
                Q_EMIT presetSelected(cfg);
            }
        });
    }

    presetsMenu->addSeparator();
    m_customPresetsMenu = presetsMenu->addMenu(QStringLiteral("Custom Presets"));
    reloadCustomPresets();

    QMenu *quickMenu = m_menu->addMenu(QStringLiteral("Quick Controls"));
    m_vsyncAction = quickMenu->addAction(QStringLiteral("VSync (Sync to Display)"));
    m_vsyncAction->setCheckable(true);
    m_vsyncAction->setChecked(true);
    connect(m_vsyncAction, &QAction::toggled, this, &TrayController::vsyncToggled);

    m_perfDebugAction = quickMenu->addAction(QStringLiteral("Performance Diagnostics"));
    m_perfDebugAction->setCheckable(true);
    m_perfDebugAction->setChecked(false);
    connect(m_perfDebugAction, &QAction::toggled, this, &TrayController::perfDebugToggled);

    QMenu *fpsMenu = quickMenu->addMenu(QStringLiteral("FPS Cap"));
    m_fpsMenu = fpsMenu;
    m_fpsGroup = new QActionGroup(fpsMenu);
    m_fpsGroup->setExclusive(true);
    const std::array<std::pair<const char *, int>, 6> fpsChoices = {{
        {"Screen Refresh Rate", 0},
        {"240 FPS", 240},
        {"144 FPS", 144},
        {"120 FPS", 120},
        {"90 FPS", 90},
        {"60 FPS", 60},
    }};
    for (const auto &[label, capVal] : fpsChoices) {
        QAction *fpsAct = fpsMenu->addAction(QString::fromLatin1(label));
        fpsAct->setCheckable(true);
        fpsAct->setData(capVal);
        m_fpsGroup->addAction(fpsAct);
        connect(fpsAct, &QAction::triggered, this, [this, capVal]() {
            Q_EMIT maxFpsSelected(capVal);
        });
    }
    if (!m_fpsGroup->actions().isEmpty()) {
        m_fpsGroup->actions().first()->setChecked(true);
    }

    QAction *reloadAction = m_menu->addAction(QStringLiteral("Reload Custom PNG Assets"));
    connect(reloadAction, &QAction::triggered, this, &TrayController::reloadAssetsRequested);

    m_menu->addSeparator();

    QAction *quitAction = m_menu->addAction(QStringLiteral("Quit"));
    connect(quitAction, &QAction::triggered, this, &TrayController::quitRequested);

    m_trayIcon = std::make_unique<QSystemTrayIcon>(createSnowflakeTrayIcon(), this);
    m_trayIcon->setToolTip(QStringLiteral("Linux Snow Overlay"));
    m_trayIcon->setContextMenu(m_menu.get());

    connect(m_trayIcon.get(), &QSystemTrayIcon::activated,
            this, [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                    Q_EMIT openSettingsRequested();
                }
            });
}

void TrayController::show()
{
    if (QSystemTrayIcon::isSystemTrayAvailable()) {
        m_trayIcon->show();
    }
}

void TrayController::reloadCustomPresets()
{
    if (!m_customPresetsMenu) {
        return;
    }
    m_customPresetsMenu->clear();
    const QStringList names = SnowConfig::listCustomPresets();
    if (names.isEmpty()) {
        QAction *empty = m_customPresetsMenu->addAction(QStringLiteral("No Saved Presets"));
        empty->setEnabled(false);
        return;
    }
    for (const QString &name : names) {
        QAction *act = m_customPresetsMenu->addAction(name);
        connect(act, &QAction::triggered, this, [this, name]() {
            Q_EMIT customPresetSelected(name);
        });
    }
}

void TrayController::updateToolTip()
{
    if (!m_trayIcon) {
        return;
    }
    if (!m_errorText.isEmpty()) {
        m_trayIcon->setToolTip(QStringLiteral("Linux Snow Overlay (Error: %1)").arg(m_errorText));
        return;
    }
    QStringList tags;
    if (m_paused) {
        tags << QStringLiteral("Paused");
    }
    if (m_snowballArmed) {
        tags << QStringLiteral("Snowballs Armed");
    }
    if (!m_statusSummary.isEmpty()) {
        tags << m_statusSummary;
    }
    if (tags.isEmpty()) {
        m_trayIcon->setToolTip(QStringLiteral("Linux Snow Overlay"));
    } else {
        m_trayIcon->setToolTip(
            QStringLiteral("Linux Snow Overlay (%1)").arg(tags.join(QStringLiteral(" \u2022 "))));
    }
}

void TrayController::setPaused(bool paused)
{
    m_paused = paused;
    if (m_pauseAction) {
        m_pauseAction->setText(paused ? QStringLiteral("Resume Snow") : QStringLiteral("Pause Snow"));
    }
    updateToolTip();
}

void TrayController::setStatusSummary(const QString &summary)
{
    if (m_statusSummary == summary) {
        return;
    }
    m_statusSummary = summary;
    updateToolTip();
}

void TrayController::showErrorNotification(const QString &title, const QString &message)
{
    m_errorText = message;
    if (!m_trayIcon) {
        return;
    }
    updateToolTip();
    if (QSystemTrayIcon::isSystemTrayAvailable() && QSystemTrayIcon::supportsMessages()) {
        m_trayIcon->showMessage(title, message, QSystemTrayIcon::Critical, 8000);
    }
}

void TrayController::clearError()
{
    if (m_errorText.isEmpty()) {
        return;
    }
    m_errorText.clear();
    updateToolTip();
}

void TrayController::syncConfig(const SnowConfig &config)
{
    if (m_snowballAction) {
        m_snowballAction->setEnabled(config.snowballEnabled);
        if (!config.snowballEnabled) {
            const QSignalBlocker b(m_snowballAction);
            m_snowballAction->setChecked(false);
        }
    }
    if (m_vsyncAction) {
        const QSignalBlocker b(m_vsyncAction);
        m_vsyncAction->setChecked(config.vsyncEnabled);
    }
    if (m_perfDebugAction) {
        const QSignalBlocker b(m_perfDebugAction);
        m_perfDebugAction->setChecked(config.perfDebugEnabled);
        // A --perf-debug CLI override wins for this run; keep the action visible but
        // disabled with an explanatory tooltip so it cannot silently do nothing.
        m_perfDebugAction->setEnabled(!m_cliPerfDebugOverride);
        m_perfDebugAction->setText(m_cliPerfDebugOverride
                                       ? QStringLiteral("Performance Diagnostics "
                                                         "(overridden by --perf-debug)")
                                       : QStringLiteral("Performance Diagnostics"));
    }
    if (m_fpsGroup) {
        const QSignalBlocker b(m_fpsGroup);
        // A config cap outside the preset list (clamp allows 30-240) gets a dynamic
        // "Custom (N FPS)" action so the tray reflects and can re-emit the exact value
        // instead of showing no checked entry.
        static constexpr std::array<int, 6> kPresetCaps = {0, 60, 90, 120, 144, 240};
        const bool isPresetCap = std::find(kPresetCaps.begin(), kPresetCaps.end(), config.maxFps)
                                 != kPresetCaps.end();
        if (!isPresetCap && config.maxFps > 0) {
            if (!m_fpsCustomAction && m_fpsMenu) {
                m_fpsCustomAction = m_fpsMenu->addAction(QString());
                m_fpsCustomAction->setCheckable(true);
                m_fpsGroup->addAction(m_fpsCustomAction);
                connect(m_fpsCustomAction, &QAction::triggered, this, [this]() {
                    if (m_fpsCustomAction) {
                        Q_EMIT maxFpsSelected(m_fpsCustomAction->data().toInt());
                    }
                });
            }
            if (m_fpsCustomAction) {
                m_fpsCustomAction->setText(
                    QStringLiteral("Custom (%1 FPS)").arg(config.maxFps));
                m_fpsCustomAction->setData(config.maxFps);
            }
        } else if (m_fpsCustomAction) {
            if (m_fpsMenu) {
                m_fpsMenu->removeAction(m_fpsCustomAction);
            }
            m_fpsGroup->removeAction(m_fpsCustomAction);
            m_fpsCustomAction->deleteLater();
            m_fpsCustomAction = nullptr;
        }
        for (QAction *act : m_fpsGroup->actions()) {
            act->setChecked(act->data().toInt() == config.maxFps);
        }
    }
}

void TrayController::setCliOverrides(bool perfDebugOverride)
{
    m_cliPerfDebugOverride = perfDebugOverride;
}

void TrayController::setSnowballState(bool enabled, bool armed)
{
    m_snowballArmed = (enabled && armed);
    if (m_snowballAction) {
        const QSignalBlocker b(m_snowballAction);
        m_snowballAction->setEnabled(enabled);
        m_snowballAction->setChecked(m_snowballArmed);
    }
    updateToolTip();
}

QIcon TrayController::createSnowflakeTrayIcon()
{
    QIcon icon;
    for (int sz : {16, 22, 24, 32, 48, 64, 128}) {
        QPixmap pm(sz, sz);
        pm.fill(Qt::transparent);

        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);

        const qreal c = sz * 0.5;
        const qreal r = sz * 0.40;

        p.setPen(Qt::NoPen);
        p.setBrush(QColor(135, 206, 250, 75));
        p.drawEllipse(QPointF(c, c), r * 1.05, r * 1.05);

        QPen pen(QColor(242, 248, 255), std::max(1.5, sz * 0.08), Qt::SolidLine, Qt::RoundCap);
        p.setPen(pen);

        for (int i = 0; i < 6; ++i) {
            const qreal angle = i * (M_PI / 3.0);
            const qreal dx = std::cos(angle);
            const qreal dy = std::sin(angle);
            const qreal px = -dy;
            const qreal py = dx;

            p.drawLine(QPointF(c, c), QPointF(c + dx * r, c + dy * r));

            const qreal bDist = r * 0.58;
            const qreal bLen = r * 0.28;
            const QPointF base(c + dx * bDist, c + dy * bDist);
            p.drawLine(base, QPointF(base.x() + (dx * 0.65 + px * 0.75) * bLen,
                                     base.y() + (dy * 0.65 + py * 0.75) * bLen));
            p.drawLine(base, QPointF(base.x() + (dx * 0.65 - px * 0.75) * bLen,
                                     base.y() + (dy * 0.65 - py * 0.75) * bLen));
        }

        icon.addPixmap(pm);
    }
    return icon;
}

void TrayController::ensureDesktopIconRegistered()
{
    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
        return;
    }
    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (dataDir.isEmpty()) {
        return;
    }

    const QIcon icon = createSnowflakeTrayIcon();
    for (int sz : {16, 22, 24, 32, 48, 64, 128}) {
        const QString iconDir = QStringLiteral("%1/icons/hicolor/%2x%2/apps").arg(dataDir).arg(sz);
        QDir().mkpath(iconDir);
        const QString iconPath = iconDir + QStringLiteral("/linux-snow.png");
        if (!QFileInfo::exists(iconPath)) {
            icon.pixmap(sz, sz).save(iconPath, "PNG");
        }
    }

    const QString existingDesktop = QStandardPaths::locate(
        QStandardPaths::ApplicationsLocation, QStringLiteral("linux-snow.desktop"));
    if (existingDesktop.isEmpty()) {
        const QString appsDir = dataDir + QStringLiteral("/applications");
        QDir().mkpath(appsDir);
        const QString desktopPath = appsDir + QStringLiteral("/linux-snow.desktop");
        QSaveFile out(desktopPath);
        if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
            const QByteArray entry = QStringLiteral(
                "[Desktop Entry]\n"
                "Type=Application\n"
                "Name=Linux Snow\n"
                "Exec=%1\n"
                "Icon=linux-snow\n"
                "NoDisplay=true\n")
                                         .arg(quoteDesktopExecArg(QCoreApplication::applicationFilePath()))
                                         .toUtf8();
            out.write(entry);
            out.commit();
        }
    }
}

QIcon TrayController::appWindowIcon()
{
    ensureDesktopIconRegistered();
    return QIcon(new NamedSnowflakeIconEngine(createSnowflakeTrayIcon()));
}
