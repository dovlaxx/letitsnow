#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QtGlobal>

namespace LinuxSnowGpu {

inline bool isGpuOverrideSet()
{
    static constexpr const char *kOverrideVars[] = {
        "DRI_PRIME",
        "__NV_PRIME_RENDER_OFFLOAD",
        "__EGL_VENDOR_LIBRARY_FILENAMES",
        "__EGL_VENDOR_LIBRARY_DIRS",
        "__GLX_VENDOR_LIBRARY_NAME",
    };
    for (const char *var : kOverrideVars) {
        if (qEnvironmentVariableIsSet(var)) {
            return true;
        }
    }
    return false;
}

inline QString readTrimmedSysfsFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.read(128)).trimmed();
}

inline bool isBaseDrmCardName(const QString &name)
{
    if (!name.startsWith(QLatin1String("card")) || name.size() <= 4 || name.contains(QLatin1Char('-'))) {
        return false;
    }
    for (qsizetype i = 4; i < name.size(); ++i) {
        if (!name[i].isDigit()) {
            return false;
        }
    }
    return true;
}

inline QString findMesaEglVendorJson(
    const QStringList &searchPaths = {
        QStringLiteral("/etc/glvnd/egl_vendor.d/50_mesa.json"),
        QStringLiteral("/usr/share/glvnd/egl_vendor.d/50_mesa.json"),
    })
{
    for (const QString &path : searchPaths) {
        const QFileInfo info(path);
        if (info.exists() && info.isFile()) {
            return path;
        }
    }
    return {};
}

// Returns true when an integrated AMD/Intel GPU drives at least one connected display alongside an NVIDIA GPU.
inline bool detectHybridIgpuWithNvidia(const QString &drmSysfsRoot = QStringLiteral("/sys/class/drm"))
{
    QDir drmDir(drmSysfsRoot);
    if (!drmDir.exists()) {
        return false;
    }
    const QStringList entries = drmDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    bool hasNvidia = false;
    bool hasConnectedIgpu = false;

    for (const QString &entry : entries) {
        if (!isBaseDrmCardName(entry)) {
            continue;
        }
        const QString vendor = readTrimmedSysfsFile(drmDir.filePath(entry) + QStringLiteral("/device/vendor")).toLower();
        if (vendor == QLatin1String("0x10de")) {
            hasNvidia = true;
        } else if (vendor == QLatin1String("0x1002") || vendor == QLatin1String("0x8086")) {
            const QString prefix = entry + QLatin1Char('-');
            for (const QString &conn : entries) {
                if (!conn.startsWith(prefix)) {
                    continue;
                }
                const QString status = readTrimmedSysfsFile(
                    drmDir.filePath(conn) + QStringLiteral("/status")).toLower();
                if (status == QLatin1String("connected")) {
                    hasConnectedIgpu = true;
                    break;
                }
            }
        }
    }
    return hasConnectedIgpu && hasNvidia;
}

// Pin GLVND to Mesa in hybrid iGPU+NVIDIA setups so NVIDIA stays in D3cold without touching DRI_PRIME or /dev/nvidia*.
inline bool configureHybridGpuEnvironment(
    const QString &drmSysfsRoot = QStringLiteral("/sys/class/drm"),
    const QStringList &mesaSearchPaths = {
        QStringLiteral("/etc/glvnd/egl_vendor.d/50_mesa.json"),
        QStringLiteral("/usr/share/glvnd/egl_vendor.d/50_mesa.json"),
    })
{
    if (isGpuOverrideSet()) {
        return false;
    }
    if (!detectHybridIgpuWithNvidia(drmSysfsRoot)) {
        return false;
    }
    const QString mesaJson = findMesaEglVendorJson(mesaSearchPaths);
    if (mesaJson.isEmpty()) {
        return false;
    }
    qputenv("__EGL_VENDOR_LIBRARY_FILENAMES", mesaJson.toUtf8());
    qputenv("__GLX_VENDOR_LIBRARY_NAME", "mesa");
    return true;
}

} // namespace LinuxSnowGpu
