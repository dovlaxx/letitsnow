#pragma once

#include "Config.h"

#include <QAction>
#include <QActionGroup>
#include <QMenu>
#include <QObject>
#include <QSystemTrayIcon>
#include <memory>

class TrayController : public QObject
{
    Q_OBJECT

public:
    explicit TrayController(QObject *parent = nullptr);

    void show();
    void setPaused(bool paused);
    void setStatusSummary(const QString &summary);
    void showErrorNotification(const QString &title, const QString &message);
    void clearError();
    void syncConfig(const SnowConfig &config);
    void setSnowballState(bool enabled, bool armed);
    // Reflects an active --perf-debug CLI override: the tray action stays visible
    // but disabled (with an explanatory label) since it cannot change this run.
    void setCliOverrides(bool perfDebugOverride);
    void reloadCustomPresets();
    static void ensureDesktopIconRegistered();
    static QIcon createSnowflakeTrayIcon();
    static QIcon appWindowIcon();

Q_SIGNALS:
    void togglePauseRequested();
    void openSettingsRequested();
    void clearSnowRequested();
    void clearSavedSnowRequested();
    void triggerReindeerRequested();
    void triggerGustRequested();
    void reloadAssetsRequested();
    void snowballArmToggled(bool armed);
    void presetSelected(const SnowConfig &preset);
    void customPresetSelected(const QString &name);
    void vsyncToggled(bool enabled);
    void perfDebugToggled(bool enabled);
    void maxFpsSelected(int maxFps);
    void quitRequested();

private:
    void updateToolTip();

    QString m_errorText;
    QString m_statusSummary;
    bool m_paused = false;
    bool m_snowballArmed = false;
    std::unique_ptr<QSystemTrayIcon> m_trayIcon;
    std::unique_ptr<QMenu> m_menu;
    QAction *m_pauseAction = nullptr;
    QAction *m_snowballAction = nullptr;
    QAction *m_vsyncAction = nullptr;
    QAction *m_perfDebugAction = nullptr;
    bool m_cliPerfDebugOverride = false;
    QActionGroup *m_fpsGroup = nullptr;
    QMenu *m_fpsMenu = nullptr;
    QAction *m_fpsCustomAction = nullptr;
    QMenu *m_customPresetsMenu = nullptr;
};
