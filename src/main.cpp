#include "AppController.h"
#include "CliValidation.h"
#include "GpuEnv.h"
#include "PlatformSupport.h"
#include "SnowSimulation.h"
#include "TrayController.h"
#include "Version.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QSocketNotifier>
#include <QSurfaceFormat>
#include <QTextStream>
#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

// Exit codes:
//   0  success (help/version, headless reports, normal run, or a forwarded command)
//   1  startup failure (for example an unsupported Wayland platform)
//   2  usage / precondition error (conflicting flags, startup-only flags with a
//      running instance, empty/oversized/unknown preset name)
//   3  D-Bus forwarding to an already-running instance failed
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

bool forwardToExistingInstance(const QString &method,
                               const QVariantList &args = {},
                               QString *outError = nullptr,
                               QVariantList *outReplyArgs = nullptr)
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
    if (reply.type() == QDBusMessage::ErrorMessage) {
        if (outError) {
            *outError = reply.errorMessage();
        }
        return false;
    }
    if (outReplyArgs) {
        *outReplyArgs = reply.arguments();
    }
    return true;
}

int runSimulationBenchmark()
{
    SnowSimulation sim;
    sim.resize(QRectF(0.0, 0.0, 2560.0, 1440.0));

    SnowConfig cfg;
    cfg.flakeDensity = 2000;
    cfg.accumulationHeightLimit = 48.0f;
    sim.applyConfig(cfg);
    // Seeded simulation + warm-up + median of 3 timed passes keeps the benchmark
    // reproducible between runs without reporting cold-start jitter.
    sim.setSeed(12345);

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
    constexpr int kWarmupFrames = 100;
    constexpr int kPasses = 3;
    constexpr float kDt = 1.0f / 120.0f;

    auto stepFrame = [&](int frameIndex) {
        sim.setCursorGlobal(QPointF(600.0 + (frameIndex % 800), 400.0 + (frameIndex % 400)));
        sim.step(kDt, sleigh);
    };

    for (int f = 0; f < kWarmupFrames; ++f) {
        stepFrame(f);
    }

    std::array<double, kPasses> passTotalMs{};
    for (int pass = 0; pass < kPasses; ++pass) {
        QElapsedTimer timer;
        timer.start();
        for (int f = 0; f < kFrames; ++f) {
            stepFrame(f);
        }
        passTotalMs[static_cast<size_t>(pass)] = static_cast<double>(timer.nsecsElapsed()) * 1e-6;
    }
    std::sort(passTotalMs.begin(), passTotalMs.end());
    const double totalMs = passTotalMs[static_cast<size_t>(kPasses / 2)];
    const double msPerFrame = totalMs / static_cast<double>(kFrames);
    const int effectiveFlakes = sim.effectiveFlakeCount();
    const double flakesPerSec = (static_cast<double>(effectiveFlakes) * kFrames) / (totalMs * 1e-3);

    QTextStream out(stdout);
    out << "Linux Snow CPU Physics Benchmark (2560x1440, 2000 base flakes, " << effectiveFlakes
        << " effective flakes, 10 windows, 1000 frames @ 120Hz dt, median of 3 seeded passes)\n";
    out << "  Total time : " << QString::number(totalMs, 'f', 2) << " ms\n";
    out << "  Frame time : " << QString::number(msPerFrame, 'f', 4) << " ms/frame\n";
    out << "  Throughput : " << QString::number(flakesPerSec / 1e6, 'f', 2) << " M flakes/sec\n";
    return 0;
}

float medianExposedHeight(const AccumSurface &surface)
{
    std::vector<float> heights;
    heights.reserve(surface.heights.size());
    const size_t count = std::min(surface.heights.size(), surface.visibility.size());
    for (size_t i = 0; i < count; ++i) {
        if (surface.visibility[i] > 0.5f) {
            heights.push_back(surface.heights[i]);
        }
    }
    if (heights.empty()) {
        return 0.0f;
    }
    const size_t mid = heights.size() / 2;
    std::nth_element(heights.begin(), heights.begin() + static_cast<std::ptrdiff_t>(mid), heights.end());
    const float upper = heights[mid];
    if ((heights.size() & 1u) != 0u) {
        return upper;
    }
    const float lower = *std::max_element(
        heights.begin(), heights.begin() + static_cast<std::ptrdiff_t>(mid));
    return 0.5f * (lower + upper);
}

float maxExposedHeight(const AccumSurface &surface)
{
    float maxH = 0.0f;
    const size_t count = std::min(surface.heights.size(), surface.visibility.size());
    for (size_t i = 0; i < count; ++i) {
        if (surface.visibility[i] > 0.5f) {
            maxH = std::max(maxH, surface.heights[i]);
        }
    }
    return maxH;
}

double roundTo3Decimals(float value)
{
    return std::round(static_cast<double>(value) * 1000.0) / 1000.0;
}

int runPileParityReport(bool jsonOutput)
{
    QTextStream out(stdout);
    constexpr float kDt = 1.0f / 60.0f;
    constexpr float kDurationSec = 120.0f;
    constexpr int kReportEverySec = 10;

    QJsonArray jsonScenarios;

    auto runScenario = [&](const char *label, const char *jsonLabel, bool autoGustsEnabled) {
        SnowSimulation sim;
        sim.setSeed(12345u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

        SnowConfig cfg; // defaults: windowSnowBoost = 1.0, windowMeltScale = 0.75
        cfg.autoGustsEnabled = autoGustsEnabled;
        sim.applyConfig(cfg);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("parity-window");
        win.rect = QRectF(480.0, 260.0, 960.0, 520.0); // spans half the screen width
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});

        GlobalSleighState sleigh;
        QJsonArray jsonRows;
        if (!jsonOutput) {
            out << "\nLinux Snow window/bottom pile parity — " << label
                << " (1920x1080, boost=" << QString::number(cfg.windowSnowBoost, 'f', 2)
                << ", windowMeltScale=" << QString::number(cfg.windowMeltScale, 'f', 2)
                << ", 1 window spanning half the screen, " << QString::number(kDurationSec, 'f', 0)
                << " s)\n";
            out << "  time(s)  bottom_med  window_med  ratio    bottom_max  window_max\n";
        }

        auto printRow = [&](float timeSec) {
            const AccumSurface &bottom = sim.surfaces()[0];
            const AccumSurface &window = sim.surfaces()[1];
            const float bMed = medianExposedHeight(bottom);
            const float wMed = medianExposedHeight(window);
            const float ratio = (bMed > 1e-4f) ? (wMed / bMed) : 0.0f;
            const float bMax = maxExposedHeight(bottom);
            const float wMax = maxExposedHeight(window);
            if (jsonOutput) {
                QJsonObject row;
                row.insert(QStringLiteral("t"), roundTo3Decimals(timeSec));
                row.insert(QStringLiteral("bottom_med"), roundTo3Decimals(bMed));
                row.insert(QStringLiteral("window_med"), roundTo3Decimals(wMed));
                row.insert(QStringLiteral("ratio"), roundTo3Decimals(ratio));
                row.insert(QStringLiteral("bottom_max"), roundTo3Decimals(bMax));
                row.insert(QStringLiteral("window_max"), roundTo3Decimals(wMax));
                jsonRows.append(row);
                return;
            }
            out << QStringLiteral("  %1        %2        %3       %4      %5        %6\n")
                       .arg(timeSec, 7, 'f', 1)
                       .arg(QString::number(bMed, 'f', 3), 9)
                       .arg(QString::number(wMed, 'f', 3), 9)
                       .arg(QString::number(ratio, 'f', 3), 7)
                       .arg(QString::number(bMax, 'f', 3), 9)
                       .arg(QString::number(wMax, 'f', 3), 9);
            out.flush();
        };

        printRow(0.0f);
        const int totalSteps = static_cast<int>(std::lround(kDurationSec / kDt));
        for (int stepIdx = 1; stepIdx <= totalSteps; ++stepIdx) {
            sim.step(kDt, sleigh);
            if (stepIdx % (60 * kReportEverySec) == 0) {
                printRow(static_cast<float>(stepIdx) * kDt);
            }
        }

        if (jsonOutput) {
            QJsonObject scenario;
            scenario.insert(QStringLiteral("label"), QString::fromLatin1(jsonLabel));
            scenario.insert(QStringLiteral("auto_gusts"), autoGustsEnabled);
            scenario.insert(QStringLiteral("rows"), jsonRows);
            jsonScenarios.append(scenario);
        }
    };

    runScenario("default config (auto gusts on)", "default", true);
    runScenario("quiescent equilibrium (auto gusts off)", "quiescent", false);

    if (jsonOutput) {
        QJsonObject root;
        root.insert(QStringLiteral("scenarios"), jsonScenarios);
        out << QJsonDocument(root).toJson(QJsonDocument::Compact);
        out.flush();
    }
    return 0;
}

struct CliOptions {
    QCommandLineOption paused{
        QStringList{QStringLiteral("p"), QStringLiteral("paused")},
        QStringLiteral("Start paused (or pause an already-running instance).")};
    QCommandLineOption settings{
        QStringList{QStringLiteral("s"), QStringLiteral("settings")},
        QStringLiteral("Open the Settings dialog.")};
    QCommandLineOption toggle{
        QStringList{QStringLiteral("t"), QStringLiteral("toggle")},
        QStringLiteral("Toggle pause on an already-running instance.")};
    QCommandLineOption clear{
        QStringList{QStringLiteral("c"), QStringLiteral("clear")},
        QStringLiteral("Clear accumulated snow on an already-running instance.")};
    QCommandLineOption reindeer{
        QStringList{QStringLiteral("r"), QStringLiteral("reindeer")},
        QStringLiteral("Trigger a flying reindeer pass on an already-running instance.")};
    QCommandLineOption gust{
        QStringList{QStringLiteral("g"), QStringLiteral("gust")},
        QStringLiteral("Trigger a wind gust sweep on an already-running instance.")};
    QCommandLineOption preset{
        QStringLiteral("preset"),
        QStringLiteral("Apply a built-in or custom preset by name."),
        QStringLiteral("name")};
    QCommandLineOption quit{
        QStringList{QStringLiteral("q"), QStringLiteral("quit")},
        QStringLiteral("Quit an already-running instance.")};
    QCommandLineOption benchmark{
        QStringLiteral("benchmark"),
        QStringLiteral("Run a headless 1000-frame physics throughput benchmark and exit.")};
    QCommandLineOption pileParity{
        QStringLiteral("pile-parity"),
        QStringLiteral(
            "Run a headless window/bottom pile parity report and exit "
            "(add --json for machine-readable output).")};
    QCommandLineOption json{
        QStringLiteral("json"),
        QStringLiteral("Format --pile-parity output as JSON.")};
    QCommandLineOption compute{
        QStringLiteral("compute"),
        QStringLiteral("Enable experimental OpenGL 4.3 compute shader GPU simulation.")};
    QCommandLineOption noCompute{
        QStringLiteral("no-compute"),
        QStringLiteral("Force OpenGL 3.3 CPU simulation (default).")};
    QCommandLineOption perfDebug{
        QStringLiteral("perf-debug"),
        QStringLiteral("Enable per-frame GPU/CPU/swap lag diagnostics logging.")};
};

CliOptions addCliOptions(QCommandLineParser &parser)
{
    CliOptions opts;
    parser.setApplicationDescription(
        QStringLiteral("Hardware-accelerated Wayland snow & festive overlay for KDE Plasma 6."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption(opts.paused);
    parser.addOption(opts.settings);
    parser.addOption(opts.toggle);
    parser.addOption(opts.clear);
    parser.addOption(opts.reindeer);
    parser.addOption(opts.gust);
    parser.addOption(opts.preset);
    parser.addOption(opts.quit);
    parser.addOption(opts.benchmark);
    parser.addOption(opts.pileParity);
    parser.addOption(opts.json);
    parser.addOption(opts.compute);
    parser.addOption(opts.noCompute);
    parser.addOption(opts.perfDebug);
    return opts;
}

} // namespace

int main(int argc, char *argv[])
{
    const QStringList rawArgs = CliValidation::rawArguments(argc, argv);

    // --help must win over the raw headless pre-scan (e.g. `linux-snow --benchmark --help`)
    // and must work without a display, so handle it before constructing QApplication.
    if (CliValidation::isHelpRequested(rawArgs)) {
        QCoreApplication helpApp(argc, argv);
        QCommandLineParser parser;
        addCliOptions(parser);
        parser.process(helpApp);
        return static_cast<int>(CliValidation::ExitCode::Success);
    }

    const CliValidation::RawHeadlessMode headlessMode =
        CliValidation::detectHeadlessMode(rawArgs);
    if (headlessMode != CliValidation::RawHeadlessMode::None) {
        // Keep the early raw-argv pre-check so headless modes never construct a QApplication
        // (or need a display). The QCommandLineParser options are then consulted for the
        // actual dispatch, and the raw scan remains the fallback for malformed/unknown args
        // whose historical behaviour was to run the requested mode anyway.
        QCoreApplication headlessApp(argc, argv);
        QCommandLineParser parser;
        const CliOptions opts = addCliOptions(parser);
        const bool parsed = parser.parse(headlessApp.arguments());
        if (parsed &&
            CliValidation::hasComputeConflict(parser.isSet(opts.compute), parser.isSet(opts.noCompute))) {
            QTextStream err(stderr);
            err << CliValidation::computeConflictMessage() << "\n";
            err.flush();
            return static_cast<int>(CliValidation::ExitCode::UsageError);
        }
        if (parsed) {
            const bool benchmarkSet = parser.isSet(opts.benchmark);
            const bool pileParitySet = parser.isSet(opts.pileParity);
            if (benchmarkSet && !pileParitySet) {
                return runSimulationBenchmark();
            }
            if (pileParitySet && !benchmarkSet) {
                return runPileParityReport(parser.isSet(opts.json));
            }
            // Both set: fall through to the argv-order choice from detectHeadlessMode().
        }
        return headlessMode == CliValidation::RawHeadlessMode::Benchmark
                   ? runSimulationBenchmark()
                   : runPileParityReport(parsed ? parser.isSet(opts.json)
                                                : rawArgs.contains(QStringLiteral("--json")));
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
    app.setDesktopFileName(QStringLiteral("io.github.linuxsnow.Overlay"));
    app.setOrganizationName(QStringLiteral("linux-snow"));
    app.setApplicationVersion(QStringLiteral(LINUX_SNOW_VERSION_STRING));
    app.setWindowIcon(TrayController::appWindowIcon());
    app.setQuitOnLastWindowClosed(false);

    QCommandLineParser parser;
    const CliOptions opts = addCliOptions(parser);
    parser.process(app);

    if (CliValidation::hasComputeConflict(parser.isSet(opts.compute), parser.isSet(opts.noCompute))) {
        QTextStream err(stderr);
        err << CliValidation::computeConflictMessage() << "\n";
        err.flush();
        return static_cast<int>(CliValidation::ExitCode::UsageError);
    }

    // Single-instance check via session D-Bus
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected() && bus.interface() &&
        bus.interface()->isServiceRegistered(QStringLiteral("org.linuxsnow.Overlay"))) {
        // Startup-only flags cannot be applied to an already-running instance. Refuse the whole
        // invocation (even when combined with forwardable flags) instead of silently doing
        // something else such as opening Settings.
        const QStringList startupOnly = CliValidation::startupOnlyFlags(
            parser.isSet(opts.compute), parser.isSet(opts.noCompute), parser.isSet(opts.perfDebug));
        if (!startupOnly.isEmpty()) {
            QTextStream err(stderr);
            err << CliValidation::startupOnlyFlagsMessage(startupOnly) << "\n";
            err.flush();
            return static_cast<int>(CliValidation::ExitCode::UsageError);
        }

        auto forwardOrFail = [](const QString &method, const QVariantList &args,
                                const QString &label, QVariantList *replyArgs) -> int {
            QString error;
            if (!forwardToExistingInstance(method, args, &error, replyArgs)) {
                QTextStream err(stderr);
                err << QStringLiteral(
                           "linux-snow: failed to forward %1 to the running instance: %2\n")
                           .arg(label, error.isEmpty() ? QStringLiteral("D-Bus call failed") : error);
                err.flush();
                return static_cast<int>(CliValidation::ExitCode::ForwardingFailure);
            }
            return static_cast<int>(CliValidation::ExitCode::Success);
        };

        if (parser.isSet(opts.quit)) {
            const int code = forwardOrFail(QStringLiteral("quit"), {}, QStringLiteral("--quit"), nullptr);
            if (code != 0) {
                return code;
            }
            return static_cast<int>(CliValidation::ExitCode::Success);
        }
        bool forwardedAny = false;
        if (parser.isSet(opts.paused)) {
            const int code = forwardOrFail(QStringLiteral("setPaused"), {true},
                                           QStringLiteral("--paused"), nullptr);
            if (code != 0) {
                return code;
            }
            forwardedAny = true;
        } else if (parser.isSet(opts.toggle)) {
            const int code = forwardOrFail(QStringLiteral("togglePause"), {},
                                           QStringLiteral("--toggle"), nullptr);
            if (code != 0) {
                return code;
            }
            forwardedAny = true;
        }
        if (parser.isSet(opts.clear)) {
            const int code = forwardOrFail(QStringLiteral("clearSnow"), {},
                                           QStringLiteral("--clear"), nullptr);
            if (code != 0) {
                return code;
            }
            forwardedAny = true;
        }
        if (parser.isSet(opts.reindeer)) {
            const int code = forwardOrFail(QStringLiteral("triggerReindeer"), {},
                                           QStringLiteral("--reindeer"), nullptr);
            if (code != 0) {
                return code;
            }
            forwardedAny = true;
        }
        if (parser.isSet(opts.gust)) {
            const int code = forwardOrFail(QStringLiteral("triggerGust"), {},
                                           QStringLiteral("--gust"), nullptr);
            if (code != 0) {
                return code;
            }
            forwardedAny = true;
        }
        if (parser.isSet(opts.preset)) {
            const QString presetName = parser.value(opts.preset);
            const QString basicError = CliValidation::presetNameValidationError(presetName);
            if (!basicError.isEmpty()) {
                QTextStream err(stderr);
                err << QStringLiteral("linux-snow: %1\n").arg(basicError);
                err.flush();
                return static_cast<int>(CliValidation::ExitCode::UsageError);
            }
            QVariantList replyArgs;
            const int code = forwardOrFail(QStringLiteral("applyPreset"), {presetName},
                                           QStringLiteral("--preset"), &replyArgs);
            if (code != 0) {
                return code;
            }
            const QString presetError =
                replyArgs.isEmpty() ? QString() : replyArgs.constFirst().toString();
            if (!presetError.isEmpty()) {
                QTextStream err(stderr);
                err << QStringLiteral("linux-snow: %1\n").arg(presetError);
                err.flush();
                return static_cast<int>(CliValidation::ExitCode::UsageError);
            }
            forwardedAny = true;
        }
        if (parser.isSet(opts.settings) || !forwardedAny) {
            const int code = forwardOrFail(
                QStringLiteral("openSettings"), {},
                parser.isSet(opts.settings) ? QStringLiteral("--settings")
                                            : QStringLiteral("openSettings"),
                nullptr);
            if (code != 0) {
                return code;
            }
        }
        return static_cast<int>(CliValidation::ExitCode::Success);
    }

    if (parser.isSet(opts.quit)) {
        return static_cast<int>(CliValidation::ExitCode::Success);
    }

    if (parser.isSet(opts.preset)) {
        const QString presetName = parser.value(opts.preset);
        const QString basicError = CliValidation::presetNameValidationError(presetName);
        if (!basicError.isEmpty()) {
            QTextStream err(stderr);
            err << QStringLiteral("linux-snow: %1\n").arg(basicError);
            err.flush();
            return static_cast<int>(CliValidation::ExitCode::UsageError);
        }
        SnowConfig resolvedPreset;
        if (!SnowConfig::resolvePreset(presetName, resolvedPreset)) {
            QTextStream err(stderr);
            err << QStringLiteral("linux-snow: unknown preset '%1'\n").arg(presetName);
            err.flush();
            return static_cast<int>(CliValidation::ExitCode::UsageError);
        }
    }

    // Semantics for --toggle/--clear/--reindeer/--gust with no running instance:
    // these are forward-only control commands. We start a fresh overlay and print
    // an informational notice that the flags were ignored for the new instance
    // (preserving historical start-then-ignore behaviour, but no longer silently).
    const QStringList ignoredForwardFlags = CliValidation::forwardOnlyFlagsSpecified(
        parser.isSet(opts.toggle), parser.isSet(opts.clear),
        parser.isSet(opts.reindeer), parser.isSet(opts.gust));
    if (!ignoredForwardFlags.isEmpty()) {
        QTextStream err(stderr);
        err << CliValidation::ignoredForwardOnlyFlagsMessage(ignoredForwardFlags) << "\n";
        err.flush();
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
        return static_cast<int>(CliValidation::ExitCode::StartupFailure);
    }

    installSignalHandlers(&app);

    const int computeOverride = parser.isSet(opts.compute)
                                      ? 1
                                      : (parser.isSet(opts.noCompute) ? 0 : -1);
    AppController controller;
    controller.start(parser.isSet(opts.paused),
                     parser.isSet(opts.settings),
                     computeOverride,
                     parser.isSet(opts.preset) ? parser.value(opts.preset) : QString(),
                     parser.isSet(opts.perfDebug));

    return app.exec();
}
