#pragma once

#include <QString>
#include <QStringList>

// Pure CLI argument/validation helpers shared by src/main.cpp and tests/test_cli.cpp.
namespace CliValidation {

// Process exit codes used by linux-snow. Also documented at the top of src/main.cpp.
enum class ExitCode {
    Success = 0,
    StartupFailure = 1,    // Unsupported platform or fatal startup error
    UsageError = 2,        // Invalid usage: conflicting flags, startup-only flag with a
                           // running instance, unknown/invalid preset name
    ForwardingFailure = 3  // D-Bus forwarding to an already-running instance failed
};

inline QStringList rawArguments(int argc, char *argv[])
{
    QStringList args;
    if (argc > 1) {
        args.reserve(argc - 1);
    }
    for (int i = 1; i < argc; ++i) {
        args.push_back(QString::fromLocal8Bit(argv[i]));
    }
    return args;
}

inline QStringList optionsBeforeDoubleDash(const QStringList &args)
{
    QStringList result;
    for (const QString &arg : args) {
        if (arg == QStringLiteral("--")) {
            break;
        }
        result.push_back(arg);
    }
    return result;
}

inline bool isHelpRequested(const QStringList &args)
{
    for (const QString &arg : optionsBeforeDoubleDash(args)) {
        if (arg == QStringLiteral("-h") || arg == QStringLiteral("--help") ||
            arg == QStringLiteral("--help-all")) {
            return true;
        }
    }
    return false;
}

enum class RawHeadlessMode { None, Benchmark, PileParity };

inline RawHeadlessMode detectHeadlessMode(const QStringList &args)
{
    for (const QString &arg : optionsBeforeDoubleDash(args)) {
        if (arg == QStringLiteral("--benchmark")) {
            return RawHeadlessMode::Benchmark;
        }
        if (arg == QStringLiteral("--pile-parity")) {
            return RawHeadlessMode::PileParity;
        }
    }
    return RawHeadlessMode::None;
}

inline bool hasComputeConflict(bool computeSet, bool noComputeSet)
{
    return computeSet && noComputeSet;
}

inline QStringList startupOnlyFlags(bool computeSet, bool noComputeSet, bool perfDebugSet)
{
    QStringList flags;
    if (computeSet) {
        flags << QStringLiteral("--compute");
    }
    if (noComputeSet) {
        flags << QStringLiteral("--no-compute");
    }
    if (perfDebugSet) {
        flags << QStringLiteral("--perf-debug");
    }
    return flags;
}

inline QString startupOnlyFlagsMessage(const QStringList &flags)
{
    if (flags.isEmpty()) {
        return {};
    }
    return QStringLiteral(
               "linux-snow: %1 %2 startup-only and ignored because an instance is already running.\n"
               "Quit the running instance (linux-snow --quit) and start it again with the flag.")
        .arg(flags.join(QStringLiteral(", ")),
             flags.size() == 1 ? QStringLiteral("is") : QStringLiteral("are"));
}

inline QString computeConflictMessage()
{
    return QStringLiteral(
        "linux-snow: --compute and --no-compute cannot be combined. Choose one.");
}

inline QString presetNameValidationError(const QString &name)
{
    if (name.trimmed().isEmpty()) {
        return QStringLiteral("preset name must not be empty");
    }
    if (name.size() > 64) {
        return QStringLiteral("preset name is too long (max 64 characters)");
    }
    return {};
}

// Control-only flags that are only meaningful when forwarded to a running instance.
inline QStringList forwardOnlyFlagsSpecified(bool toggle, bool clear, bool reindeer, bool gust)
{
    QStringList flags;
    if (toggle) {
        flags << QStringLiteral("--toggle");
    }
    if (clear) {
        flags << QStringLiteral("--clear");
    }
    if (reindeer) {
        flags << QStringLiteral("--reindeer");
    }
    if (gust) {
        flags << QStringLiteral("--gust");
    }
    return flags;
}

inline QString ignoredForwardOnlyFlagsMessage(const QStringList &flags)
{
    if (flags.isEmpty()) {
        return {};
    }
    return QStringLiteral(
               "linux-snow: no running instance; %1 %2 only to an already-running instance "
               "and will be ignored for this new instance.")
        .arg(flags.join(QStringLiteral(", ")),
             flags.size() == 1 ? QStringLiteral("applies") : QStringLiteral("apply"));
}

} // namespace CliValidation
