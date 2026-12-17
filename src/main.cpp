#include "AppController.h"
#include "GpuEnv.h"
#include "PlatformSupport.h"
#include "SnowSimulation.h"
#include "TrayController.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMessageBox>
#include <QSocketNotifier>
#include <QSurfaceFormat>
#include <QTextStream>
#include <csignal>
#include <sys/socket.h>
#include <unistd.h>

namespace {

int g_signalFds[2] = {-1, -1};

void posixSignalHandler(int /*sig*/)
{
    char byte = 1;
    if (g_signalFds[0] >= 0) {
        const ssize_t ignored = ::write(g_signalFds[0], &byte, sizeof(byte));
        (void)ignored;
    }
}

void installSignalHandlers(QObject *parent)
{
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, g_signalFds) != 0) {
        return;
    }

    auto *notifier = new QSocketNotifier(g_signalFds[1], QSocketNotifier::Read, parent);
    QObject::connect(notifier, &QSocketNotifier::activated, parent, [notifier]() {
        notifier->setEnabled(false);
        char tmp = 0;
        const ssize_t ignored = ::read(g_signalFds[1], &tmp, sizeof(tmp));
        (void)ignored;
        QCoreApplication::quit();
    });

    struct sigaction sa {};
    sa.sa_handler = posixSignalHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
}

bool forwardToExistingInstance(const QString &method, const QVariantList &args = {})
{
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.linuxsnow.Overlay"),
        QStringLiteral("/Bridge"),
        QStringLiteral("org.linuxsnow.Bridge"),
        method);
    if (!args.isEmpty()) {
        msg.setArguments(args);
    }
    const QDBusMessage reply = QDBusConnection::sessionBus().call(msg, QDBus::Block, 1500);
    return reply.type() != QDBusMessage::ErrorMessage;
}

int runSimulationBenchmark()
{
    SnowSimulation sim;
    sim.resize(QRectF(0.0, 0.0, 2560.0, 1440.0));

    SnowConfig cfg;
    cfg.flakeDensity = 2000;
    cfg.accumulationHeightLimit = 48.0f;
    sim.applyConfig(cfg);

    QVector<WindowSurfaceInfo> windows;
    for (int i = 0; i < 10; ++i) {
        WindowSurfaceInfo w;
        w.id = QStringLiteral("bench-%1").arg(i);
        w.rect = QRectF(120.0 + i * 95.0, 180.0 + (i % 4) * 140.0, 720.0, 460.0);
        w.stackingOrder = i;
        windows.push_back(w);
    }
    sim.setWindowsGlobal(windows);

    GlobalSleighState sleigh;
    sleigh.active = true;
    sleigh.globalX = 1280.0f;
    sleigh.globalY = 300.0f;

    constexpr int kFrames = 1000;
    constexpr float kDt = 1.0f / 120.0f;

    QElapsedTimer timer;
    timer.start();
    for (int f = 0; f < kFrames; ++f) {
        sim.setCursorGlobal(QPointF(600.0 + (f % 800), 400.0 + (f % 400)));
        sim.step(kDt, sleigh);
    }
    const qint64 elapsedNs = timer.nsecsElapsed();
    const double totalMs = static_cast<double>(elapsedNs) * 1e-6;
    const double msPerFrame = totalMs / static_cast<double>(kFrames);
    const int effectiveFlakes = sim.effectiveFlakeCount();
    const double flakesPerSec = (static_cast<double>(effectiveFlakes) * kFrames) / (totalMs * 1e-3);

    QTextStream out(stdout);
    out << "Linux Snow CPU Physics Benchmark (2560x1440, 2000 base flakes, " << effectiveFlakes
        << " effective flakes, 10 windows, 1000 frames @ 120Hz dt)\n";
    out << "  Total time : " << QString::number(totalMs, 'f', 2) << " ms\n";
    out << "  Frame time : " << QString::number(msPerFrame, 'f', 4) << " ms/frame\n";
    out << "  Throughput : " << QString::number(flakesPerSec / 1e6, 'f', 2) << " M flakes/sec\n";
    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
    for (int i = 1; i < argc; ++i) {
        if (qstrcmp(argv[i], "--benchmark") == 0) {
            QCoreApplication benchApp(argc, argv);
            return runSimulationBenchmark();
        }
    }

    // Pin Mesa via GLVND on hybrid iGPU+NVIDIA systems unless the user supplied GPU overrides
    LinuxSnowGpu::configureHybridGpuEnvironment();

    QSurfaceFormat defaultFormat;
    defaultFormat.setVersion(3, 3);
    defaultFormat.setProfile(QSurfaceFormat::CoreProfile);
    defaultFormat.setRenderableType(QSurfaceFormat::OpenGL);
    defaultFormat.setRedBufferSize(8);
    defaultFormat.setGreenBufferSize(8);
    defaultFormat.setBlueBufferSize(8);
    defaultFormat.setAlphaBufferSize(8);
    defaultFormat.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    defaultFormat.setSwapInterval(0);
    QSurfaceFormat::setDefaultFormat(defaultFormat);

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("linux-snow"));
    app.setApplicationDisplayName(QStringLiteral("Linux Snow"));
    app.setDesktopFileName(QStringLiteral("linux-snow"));
    app.setOrganizationName(QStringLiteral("linux-snow"));
    app.setApplicationVersion(QStringLiteral("1.0.0"));
    app.setWindowIcon(TrayController::appWindowIcon());
    app.setQuitOnLastWindowClosed(false);

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Hardware-accelerated Wayland snow & festive overlay for KDE Plasma 6."));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption pausedOpt(
        QStringList{QStringLiteral("p"), QStringLiteral("paused")},
        QStringLiteral("Start paused (or pause an already-running instance)."));
    const QCommandLineOption settingsOpt(
        QStringList{QStringLiteral("s"), QStringLiteral("settings")},
        QStringLiteral("Open the Settings dialog."));
    const QCommandLineOption toggleOpt(
        QStringList{QStringLiteral("t"), QStringLiteral("toggle")},
        QStringLiteral("Toggle pause on an already-running instance."));
    const QCommandLineOption clearOpt(
        QStringList{QStringLiteral("c"), QStringLiteral("clear")},
        QStringLiteral("Clear accumulated snow on an already-running instance."));
    const QCommandLineOption reindeerOpt(
        QStringList{QStringLiteral("r"), QStringLiteral("reindeer")},
        QStringLiteral("Trigger a flying reindeer pass on an already-running instance."));
    const QCommandLineOption gustOpt(
        QStringList{QStringLiteral("g"), QStringLiteral("gust")},
        QStringLiteral("Trigger a wind gust sweep on an already-running instance."));
    const QCommandLineOption presetOpt(
        QStringLiteral("preset"),
        QStringLiteral("Apply a built-in or custom preset by name."),
        QStringLiteral("name"));
    const QCommandLineOption quitOpt(
        QStringList{QStringLiteral("q"), QStringLiteral("quit")},
        QStringLiteral("Quit an already-running instance."));
    const QCommandLineOption benchOpt(
        QStringLiteral("benchmark"),
        QStringLiteral("Run a headless 1000-frame physics throughput benchmark and exit."));
    const QCommandLineOption computeOpt(
        QStringLiteral("compute"),
        QStringLiteral("Enable experimental OpenGL 4.3 compute shader GPU simulation."));
    const QCommandLineOption noComputeOpt(
        QStringLiteral("no-compute"),
        QStringLiteral("Force OpenGL 3.3 CPU simulation (default)."));
    const QCommandLineOption perfDebugOpt(
        QStringLiteral("perf-debug"),
        QStringLiteral("Enable per-frame GPU/CPU/swap lag diagnostics logging."));

    parser.addOption(pausedOpt);
    parser.addOption(settingsOpt);
    parser.addOption(toggleOpt);
    parser.addOption(clearOpt);
    parser.addOption(reindeerOpt);
    parser.addOption(gustOpt);
    parser.addOption(presetOpt);
    parser.addOption(quitOpt);
    parser.addOption(benchOpt);
    parser.addOption(computeOpt);
    parser.addOption(noComputeOpt);
    parser.addOption(perfDebugOpt);
    parser.process(app);

    // Single-instance check via session D-Bus
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected() && bus.interface() &&
        bus.interface()->isServiceRegistered(QStringLiteral("org.linuxsnow.Overlay"))) {
        if (parser.isSet(quitOpt)) {
            forwardToExistingInstance(QStringLiteral("quit"));
            return 0;
        }
        bool forwardedAny = false;
        if (parser.isSet(pausedOpt)) {
            forwardToExistingInstance(QStringLiteral("setPaused"), {true});
            forwardedAny = true;
        } else if (parser.isSet(toggleOpt)) {
            forwardToExistingInstance(QStringLiteral("togglePause"));
            forwardedAny = true;
        }
        if (parser.isSet(clearOpt)) {
            forwardToExistingInstance(QStringLiteral("clearSnow"));
            forwardedAny = true;
        }
        if (parser.isSet(reindeerOpt)) {
            forwardToExistingInstance(QStringLiteral("triggerReindeer"));
            forwardedAny = true;
        }
        if (parser.isSet(gustOpt)) {
            forwardToExistingInstance(QStringLiteral("triggerGust"));
            forwardedAny = true;
        }
        if (parser.isSet(presetOpt)) {
            forwardToExistingInstance(QStringLiteral("applyPreset"), {parser.value(presetOpt)});
            forwardedAny = true;
        }
        if (parser.isSet(settingsOpt) || !forwardedAny) {
            forwardToExistingInstance(QStringLiteral("openSettings"));
        }
        return 0;
    }

    if (parser.isSet(quitOpt)) {
        return 0;
    }

    // Linux Snow is a Wayland layer-shell overlay; refuse to start on unsupported
    // platforms (e.g. X11/xcb) instead of silently creating a normal always-on-top window.
    // CLI forwarding above still works from XWayland terminals.
    const QString platformName = QGuiApplication::platformName();
    if (!LinuxSnowPlatform::isSupportedOverlayPlatform(platformName)) {
        const QString message = LinuxSnowPlatform::unsupportedPlatformMessage(platformName);
        qCritical().noquote() << "[linux-snow]" << message;
        const bool headlessPlatform = platformName == QLatin1String("minimal") ||
                                      platformName == QLatin1String("offscreen") ||
                                      platformName == QLatin1String("vnc");
        if (!headlessPlatform && !qEnvironmentVariableIsSet("LINUX_SNOW_NO_DIALOG")) {
            QMessageBox::critical(nullptr, QStringLiteral("Linux Snow — Unsupported Platform"), message);
        }
        return 1;
    }

    installSignalHandlers(&app);

    const int computeOverride = parser.isSet(computeOpt)
                                      ? 1
                                      : (parser.isSet(noComputeOpt) ? 0 : -1);
    AppController controller;
    controller.start(parser.isSet(pausedOpt),
                     parser.isSet(settingsOpt),
                     computeOverride,
                     parser.isSet(presetOpt) ? parser.value(presetOpt) : QString(),
                     parser.isSet(perfDebugOpt));

    return app.exec();
}
