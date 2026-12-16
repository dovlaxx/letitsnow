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
    void showErrorNotification(const QString &title, const QString &message);
    void syncConfig(const SnowConfig &config);
    void reloadCustomPresets();
    static void ensureDesktopIconRegistered();
    static QIcon createSnowflakeTrayIcon();
    static QIcon appWindowIcon();

Q_SIGNALS:
    void togglePauseRequested();
    void openSettingsRequested();
    void clearSnowRequested();
    void triggerReindeerRequested();
    void triggerGustRequested();
    void reloadAssetsRequested();
    void presetSelected(const SnowConfig &preset);
    void customPresetSelected(const QString &name);
    void vsyncToggled(bool enabled);
    void perfDebugToggled(bool enabled);
    void maxFpsSelected(int maxFps);
    void quitRequested();

private:
    QString m_errorText;
    std::unique_ptr<QSystemTrayIcon> m_trayIcon;
    std::unique_ptr<QMenu> m_menu;
    QAction *m_pauseAction = nullptr;
    QAction *m_vsyncAction = nullptr;
    QAction *m_perfDebugAction = nullptr;
    QActionGroup *m_fpsGroup = nullptr;
    QMenu *m_customPresetsMenu = nullptr;
};
