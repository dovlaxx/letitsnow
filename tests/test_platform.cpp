#include "PlatformSupport.h"

#include <QtTest/QtTest>

#include "TestEnvGuard.h"

namespace {
const TestEnvGuard g_testEnvGuard;
} // namespace

class TestPlatformSupport : public QObject {
    Q_OBJECT

  private Q_SLOTS:
    void testSupportedPlatformMatrix();
    void testUnsupportedPlatformMessage();
    void testEnvOverride();
};

void TestPlatformSupport::testSupportedPlatformMatrix() {
    qunsetenv("LINUX_SNOW_ALLOW_UNSUPPORTED_PLATFORM");
    QVERIFY(LinuxSnowPlatform::isSupportedOverlayPlatform(QStringLiteral("wayland")));
    QVERIFY(LinuxSnowPlatform::isSupportedOverlayPlatform(QStringLiteral("wayland-egl")));
    QVERIFY(LinuxSnowPlatform::isSupportedOverlayPlatform(QStringLiteral("offscreen")));
    QVERIFY(!LinuxSnowPlatform::isSupportedOverlayPlatform(QStringLiteral("xcb")));
    QVERIFY(!LinuxSnowPlatform::isSupportedOverlayPlatform(QStringLiteral("vnc")));
    QVERIFY(!LinuxSnowPlatform::isSupportedOverlayPlatform(QString()));
}

void TestPlatformSupport::testUnsupportedPlatformMessage() {
    const QString xcbMessage = LinuxSnowPlatform::unsupportedPlatformMessage(QStringLiteral("xcb"));
    QVERIFY(xcbMessage.contains(QStringLiteral("Wayland")));
    QVERIFY(xcbMessage.contains(QStringLiteral("xcb")));
    QVERIFY(LinuxSnowPlatform::unsupportedPlatformMessage(QString()).contains(
        QStringLiteral("unknown")));
}

void TestPlatformSupport::testEnvOverride() {
    qputenv("LINUX_SNOW_ALLOW_UNSUPPORTED_PLATFORM", "1");
    QVERIFY(LinuxSnowPlatform::isSupportedOverlayPlatform(QStringLiteral("xcb")));
    qunsetenv("LINUX_SNOW_ALLOW_UNSUPPORTED_PLATFORM");
    QVERIFY(!LinuxSnowPlatform::isSupportedOverlayPlatform(QStringLiteral("xcb")));
}

QTEST_GUILESS_MAIN(TestPlatformSupport)
#include "test_platform.moc"
