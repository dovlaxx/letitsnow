#include "CliValidation.h"

#include <QtTest>

class TestCli : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testExitCodeValues()
    {
        QCOMPARE(static_cast<int>(CliValidation::ExitCode::Success), 0);
        QCOMPARE(static_cast<int>(CliValidation::ExitCode::StartupFailure), 1);
        QCOMPARE(static_cast<int>(CliValidation::ExitCode::UsageError), 2);
        QCOMPARE(static_cast<int>(CliValidation::ExitCode::ForwardingFailure), 3);
    }

    void testRawArguments()
    {
        char arg0[] = "linux-snow";
        char arg1[] = "--benchmark";
        char arg2[] = "--preset";
        char arg3[] = "Blizzard";
        char *argv[] = {arg0, arg1, arg2, arg3};
        const QStringList args = CliValidation::rawArguments(4, argv);
        QCOMPARE(args, QStringList({QStringLiteral("--benchmark"),
                                    QStringLiteral("--preset"),
                                    QStringLiteral("Blizzard")}));

        char *onlyProgram[] = {arg0};
        QVERIFY(CliValidation::rawArguments(1, onlyProgram).isEmpty());
    }

    void testHelpWinsOverHeadlessPreScan()
    {
        QVERIFY(CliValidation::isHelpRequested({QStringLiteral("--help")}));
        QVERIFY(CliValidation::isHelpRequested({QStringLiteral("-h")}));
        QVERIFY(CliValidation::isHelpRequested({QStringLiteral("--benchmark"),
                                                QStringLiteral("--help")}));
        QVERIFY(CliValidation::isHelpRequested({QStringLiteral("--pile-parity"),
                                                QStringLiteral("--help-all")}));
        QVERIFY(!CliValidation::isHelpRequested({QStringLiteral("--benchmark")}));
        QVERIFY(!CliValidation::isHelpRequested({QStringLiteral("--"),
                                                 QStringLiteral("--help")}));
        // The same raw scan still recognizes headless modes when help is absent.
        QCOMPARE(CliValidation::detectHeadlessMode({QStringLiteral("--help"),
                                                    QStringLiteral("--benchmark")}),
                 CliValidation::RawHeadlessMode::Benchmark);
    }

    void testHeadlessModeDetection()
    {
        QCOMPARE(CliValidation::detectHeadlessMode({}),
                 CliValidation::RawHeadlessMode::None);
        QCOMPARE(CliValidation::detectHeadlessMode({QStringLiteral("--benchmark")}),
                 CliValidation::RawHeadlessMode::Benchmark);
        QCOMPARE(CliValidation::detectHeadlessMode({QStringLiteral("--pile-parity")}),
                 CliValidation::RawHeadlessMode::PileParity);
        QCOMPARE(CliValidation::detectHeadlessMode({QStringLiteral("--pile-parity"),
                                                    QStringLiteral("--benchmark")}),
                 CliValidation::RawHeadlessMode::PileParity);
        QCOMPARE(CliValidation::detectHeadlessMode({QStringLiteral("--"),
                                                    QStringLiteral("--benchmark")}),
                 CliValidation::RawHeadlessMode::None);
        QCOMPARE(CliValidation::detectHeadlessMode({QStringLiteral("--clear"),
                                                    QStringLiteral("--benchmark")}),
                 CliValidation::RawHeadlessMode::Benchmark);
    }

    void testComputeConflict()
    {
        QVERIFY(CliValidation::hasComputeConflict(true, true));
        QVERIFY(!CliValidation::hasComputeConflict(true, false));
        QVERIFY(!CliValidation::hasComputeConflict(false, true));
        QVERIFY(!CliValidation::hasComputeConflict(false, false));
        QVERIFY(CliValidation::computeConflictMessage().contains(QStringLiteral("--compute")));
        QVERIFY(CliValidation::computeConflictMessage().contains(QStringLiteral("--no-compute")));
    }

    void testStartupOnlyFlagsAndMessage()
    {
        QCOMPARE(CliValidation::startupOnlyFlags(false, false, false), QStringList());
        QCOMPARE(CliValidation::startupOnlyFlags(true, false, true),
                 QStringList({QStringLiteral("--compute"), QStringLiteral("--perf-debug")}));
        const QString single =
            CliValidation::startupOnlyFlagsMessage({QStringLiteral("--compute")});
        QVERIFY(single.contains(QStringLiteral("--compute")));
        QVERIFY(single.contains(QStringLiteral(" is startup-only")));
        const QString multiple = CliValidation::startupOnlyFlagsMessage(
            {QStringLiteral("--compute"), QStringLiteral("--no-compute")});
        QVERIFY(multiple.contains(QStringLiteral(" are startup-only")));
        QVERIFY(CliValidation::startupOnlyFlagsMessage({}).isEmpty());
    }

    void testPresetNameValidation()
    {
        QVERIFY(CliValidation::presetNameValidationError(QStringLiteral("Blizzard")).isEmpty());
        QVERIFY(CliValidation::presetNameValidationError(QStringLiteral("Classic Snowfall")).isEmpty());
        QVERIFY(CliValidation::presetNameValidationError(QString(64, QLatin1Char('a'))).isEmpty());
        QVERIFY(!CliValidation::presetNameValidationError(QStringLiteral(" ")).isEmpty());
        QVERIFY(!CliValidation::presetNameValidationError(QString()).isEmpty());
        QVERIFY(!CliValidation::presetNameValidationError(QString(65, QLatin1Char('a'))).isEmpty());
        QVERIFY(CliValidation::presetNameValidationError(QString(65, QLatin1Char('a')))
                    .contains(QStringLiteral("64")));
    }

    void testForwardOnlyFlagsWithNoInstance()
    {
        QCOMPARE(CliValidation::forwardOnlyFlagsSpecified(false, false, false, false),
                 QStringList());
        QCOMPARE(CliValidation::forwardOnlyFlagsSpecified(true, true, false, true),
                 QStringList({QStringLiteral("--toggle"), QStringLiteral("--clear"),
                              QStringLiteral("--gust")}));

        const QString single =
            CliValidation::ignoredForwardOnlyFlagsMessage({QStringLiteral("--clear")});
        QVERIFY(single.contains(QStringLiteral("no running instance")));
        QVERIFY(single.contains(QStringLiteral("--clear")));
        QVERIFY(single.contains(QStringLiteral(" applies ")));
        QVERIFY(single.contains(QStringLiteral("ignored")));

        const QString multiple = CliValidation::ignoredForwardOnlyFlagsMessage(
            {QStringLiteral("--toggle"), QStringLiteral("--gust")});
        QVERIFY(multiple.contains(QStringLiteral("--toggle, --gust")));
        QVERIFY(multiple.contains(QStringLiteral(" apply ")));
        QVERIFY(CliValidation::ignoredForwardOnlyFlagsMessage({}).isEmpty());
    }

    void testOptionsBeforeDoubleDash()
    {
        QCOMPARE(CliValidation::optionsBeforeDoubleDash(
                     {QStringLiteral("--clear"), QStringLiteral("--"),
                      QStringLiteral("--benchmark")}),
                 QStringList({QStringLiteral("--clear")}));
        QCOMPARE(CliValidation::optionsBeforeDoubleDash({QStringLiteral("--clear")}),
                 QStringList({QStringLiteral("--clear")}));
    }
};

QTEST_MAIN(TestCli)
#include "test_cli.moc"
