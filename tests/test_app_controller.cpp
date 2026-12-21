#include "AppController.h"
#include "Config.h"
#include "DBusBridge.h"
#include "TrayController.h"

#include <QAction>
#include <QColor>
#include <QGuiApplication>
#include <QMenu>
#include <QRectF>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QtTest>

#include "TestEnvGuard.h"

namespace {
// Process-wide RAII isolation: XDG state redirects + LINUX_SNOW_TEST_ISOLATION
// so AppController tests never touch the real config, D-Bus, KWin or weather.
const TestEnvGuard g_testEnvGuard;
} // namespace

class TestAppController : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void testStartupPauseAndScreenLock()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);
        QVERIFY(!ctrl.m_overlays.empty());
        QVERIFY(!ctrl.m_effectivePaused);

        ctrl.onTogglePause();
        QVERIFY(ctrl.m_manualPaused);
        QVERIFY(ctrl.m_effectivePaused);

        ctrl.onScreenLockChanged(true);
        QVERIFY(ctrl.m_screenLocked);
        QVERIFY(ctrl.m_effectivePaused);

        ctrl.onScreenLockChanged(false);
        QVERIFY(!ctrl.m_screenLocked);
        QVERIFY(ctrl.m_manualPaused);
        QVERIFY(ctrl.m_effectivePaused);

        ctrl.onTogglePause();
        QVERIFY(!ctrl.m_manualPaused);
        QVERIFY(!ctrl.m_effectivePaused);
    }

    void testMediaAutoPauseAndActiveWindowDimming()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);

        SnowConfig cfg = ctrl.m_config;
        cfg.autoPauseOnMedia = true;
        cfg.activeWindowDimmingEnabled = true;
        cfg.dimmedAppClasses = {QStringLiteral("konsole")};
        cfg.dimmedOverlayBrightness = 0.40f;
        ctrl.onConfigChanged(cfg);

        QVERIFY(ctrl.isClassDimmed(QStringLiteral("org.kde.konsole")));
        QVERIFY(!ctrl.isClassDimmed(QStringLiteral("dolphin")));

        ctrl.onActiveWindowRectChanged(QStringLiteral("vlc"), true, QRectF(0, 0, 1920, 1080));
        QVERIFY(ctrl.m_autoPausedByMedia);
        QVERIFY(ctrl.m_effectivePaused);

        ctrl.onActiveWindowRectChanged(QStringLiteral("org.kde.konsole"), false, QRectF(10, 10, 800, 600));
        QVERIFY(!ctrl.m_autoPausedByMedia);
        QVERIFY(!ctrl.m_effectivePaused);
    }

    void testIdleThrottleAndPresetMerge()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);

        SnowConfig cfg = ctrl.m_config;
        cfg.idleThrottleEnabled = true;
        cfg.idleFpsCap = 25;
        cfg.customAccentColor = QStringLiteral("#ff5500");
        ctrl.onConfigChanged(cfg);

        ctrl.m_userIdle = true;
        ctrl.applyPowerProfileToOverlays();
        QVERIFY(ctrl.formatPowerStatus().contains(QStringLiteral("Idle"), Qt::CaseInsensitive));

        ctrl.m_userIdle = false;
        ctrl.applyPowerProfileToOverlays();

        SnowConfig preset;
        preset.flakeDensity = 2.0f;
        ctrl.applyWeatherPresetMerged(preset);
        QCOMPARE(ctrl.m_config.customAccentColor, QStringLiteral("#ff5500"));
    }

    void testDumpDiagnosticsReturnsFullReport()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);

        const QString report = ctrl.m_dbusBridge.dumpDiagnostics();
        QCOMPARE(report, ctrl.buildDiagnosticsReport());
        QVERIFY(report.contains(QStringLiteral("Linux Snow")));
        QVERIFY(report.contains(QStringLiteral("Qt platform:")));
        QVERIFY(report.contains(QStringLiteral("GPU:")));
        QVERIFY(report.contains(QStringLiteral("Config:")));
        QVERIFY(report.contains(QStringLiteral("Telemetry:")));

        // Standalone bridge falls back cleanly when no provider is wired.
        DBusBridge bareBridge;
        QVERIFY(!bareBridge.dumpDiagnostics().isEmpty());
    }

    void testTrayFpsMenuIncludes90And240()
    {
        TrayController tray;
        QSystemTrayIcon *icon = tray.findChild<QSystemTrayIcon *>();
        QVERIFY(icon != nullptr);
        QMenu *rootMenu = icon->contextMenu();
        QVERIFY(rootMenu != nullptr);

        QMenu *fpsMenu = nullptr;
        for (QMenu *sub : rootMenu->findChildren<QMenu *>()) {
            if (sub->title() == QStringLiteral("FPS Cap")) {
                fpsMenu = sub;
                break;
            }
        }
        QVERIFY(fpsMenu != nullptr);

        QMap<int, QAction *> fpsActions;
        for (QAction *act : fpsMenu->actions()) {
            if (!act->isSeparator()) {
                fpsActions.insert(act->data().toInt(), act);
            }
        }
        const QList<int> expectedChoices = {0, 240, 144, 120, 90, 60};
        QCOMPARE(static_cast<int>(fpsActions.size()),
                 static_cast<int>(expectedChoices.size()));
        for (int cap : expectedChoices) {
            QVERIFY2(fpsActions.contains(cap), qPrintable(QString::number(cap)));
            QVERIFY(fpsActions.value(cap)->isCheckable());
        }
        QVERIFY(fpsActions.value(90)->text().contains(QStringLiteral("90")));
        QVERIFY(fpsActions.value(240)->text().contains(QStringLiteral("240")));

        // Checked-state sync reflects every offered FPS value.
        for (int cap : expectedChoices) {
            SnowConfig cfg;
            cfg.maxFps = cap;
            tray.syncConfig(cfg);
            int checkedCount = 0;
            for (QAction *act : fpsMenu->actions()) {
                if (act->isSeparator()) {
                    continue;
                }
                const bool shouldCheck = act->data().toInt() == cap;
                QCOMPARE(act->isChecked(), shouldCheck);
                if (act->isChecked()) {
                    ++checkedCount;
                }
            }
            QCOMPARE(checkedCount, 1);
        }
    }

    void testTrayClearError()
    {
        TrayController tray;
        QSystemTrayIcon *icon = tray.findChild<QSystemTrayIcon *>();
        QVERIFY(icon != nullptr);

        tray.showErrorNotification(QStringLiteral("Linux Snow — OpenGL Unavailable"),
                                   QStringLiteral("OpenGL initialization failed: test"));
        QVERIFY(icon->toolTip().contains(QStringLiteral("Error:")));
        QVERIFY(icon->toolTip().contains(QStringLiteral("OpenGL initialization failed: test")));

        tray.clearError();
        QVERIFY(!icon->toolTip().contains(QStringLiteral("Error:")));
        QVERIFY(!icon->toolTip().contains(QStringLiteral("OpenGL initialization failed: test")));
        QCOMPARE(icon->toolTip(), QStringLiteral("Linux Snow Overlay"));

        // Later state changes must not resurrect the cleared error.
        tray.setPaused(true);
        QVERIFY(icon->toolTip().contains(QStringLiteral("Paused")));
        QVERIFY(!icon->toolTip().contains(QStringLiteral("Error:")));
        tray.setPaused(false);
        QCOMPARE(icon->toolTip(), QStringLiteral("Linux Snow Overlay"));

        // Clearing an error restores the normal status summary tooltip.
        tray.setStatusSummary(QStringLiteral("Live 1.2 mm/h"));
        tray.showErrorNotification(QStringLiteral("Error"), QStringLiteral("boom"));
        QVERIFY(icon->toolTip().contains(QStringLiteral("boom")));
        tray.clearError();
        QVERIFY(!icon->toolTip().contains(QStringLiteral("boom")));
        QVERIFY(icon->toolTip().contains(QStringLiteral("Live 1.2 mm/h")));
    }

    void testTrayErrorClearedAfterRendererInit()
    {
        AppController ctrl;
        ctrl.start(false, false, 0, QString(), false);
        QVERIFY(!ctrl.m_overlays.empty());
        QSystemTrayIcon *icon = ctrl.m_tray.findChild<QSystemTrayIcon *>();
        QVERIFY(icon != nullptr);

        ctrl.m_tray.showErrorNotification(
            QStringLiteral("Linux Snow — OpenGL Unavailable"),
            QStringLiteral("OpenGL initialization failed: transient"));
        QVERIFY(icon->toolTip().contains(QStringLiteral("Error:")));

        Q_EMIT ctrl.m_overlays.front()->rendererIdentified(
            QStringLiteral("Test Renderer — GL 3.3 CPU Sim"));
        QVERIFY(!icon->toolTip().contains(QStringLiteral("Error:")));
        QVERIFY(!icon->toolTip().contains(QStringLiteral("transient")));
        QCOMPARE(ctrl.m_gpuRendererInfo, QStringLiteral("Test Renderer — GL 3.3 CPU Sim"));
    }
};

QTEST_MAIN(TestAppController)
#include "test_app_controller.moc"
