#pragma once

#include <QString>
#include <QtGlobal>

namespace LinuxSnowPlatform {

// Linux Snow relies on Wayland layer-shell (LayerShellQt). Only Wayland sessions
// (and the headless offscreen platform used for tests) are supported.
inline bool isSupportedOverlayPlatform(const QString &platformName) {
    if (qEnvironmentVariableIntValue("LINUX_SNOW_ALLOW_UNSUPPORTED_PLATFORM") != 0) {
        return true;
    }
    return platformName.startsWith(QLatin1String("wayland")) ||
           platformName == QLatin1String("offscreen");
}

inline QString unsupportedPlatformMessage(const QString &platformName) {
    const QString detected = platformName.isEmpty() ? QStringLiteral("unknown") : platformName;
    return QStringLiteral("Linux Snow requires a Wayland session (KDE Plasma 6 with layer-shell). "
                          "Detected Qt platform \"%1\". Start it inside a Wayland session, or set "
                          "LINUX_SNOW_ALLOW_UNSUPPORTED_PLATFORM=1 to override.")
        .arg(detected);
}

} // namespace LinuxSnowPlatform
