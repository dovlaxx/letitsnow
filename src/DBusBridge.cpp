#include "DBusBridge.h"

#include <QDBusConnection>
#include <QDBusError>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <utility>

DBusBridge::DBusBridge(QObject *parent)
    : QObject(parent)
{
    m_flushTimer.setSingleShot(true);
    m_flushTimer.setInterval(0);
    connect(&m_flushTimer, &QTimer::timeout, this, &DBusBridge::flushPendingUpdates);
}

bool DBusBridge::registerService()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        qWarning() << "[linux-snow] Session D-Bus is not connected; KWin bridge disabled.";
        return false;
    }

    if (!bus.registerService(QStringLiteral("org.linuxsnow.Overlay"))) {
        qWarning() << "[linux-snow] Failed to register D-Bus service org.linuxsnow.Overlay:"
                   << bus.lastError().message();
        return false;
    }

    if (!bus.registerObject(QStringLiteral("/Bridge"),
                            this,
                            QDBusConnection::ExportAllSlots)) {
        qWarning() << "[linux-snow] Failed to register D-Bus object /Bridge:"
                   << bus.lastError().message();
        return false;
    }

    return true;
}

void DBusBridge::setTelemetryProvider(std::function<QString()> provider)
{
    m_telemetryProvider = std::move(provider);
}

void DBusBridge::setDiagnosticsProvider(std::function<QString()> provider)
{
    m_diagnosticsProvider = std::move(provider);
}

void DBusBridge::markTrafficReceived()
{
    if (!m_hasTraffic) {
        m_hasTraffic = true;
        qInfo() << "[linux-snow] KWin 6 bridge connected (cursor & window updates active).";
        Q_EMIT bridgeConnectedChanged(true);
    }
}

void DBusBridge::warnRateLimited(const QString &message)
{
    if (!m_limitWarnTimer.isValid() || m_limitWarnTimer.elapsed() >= 5000) {
        m_limitWarnTimer.restart();
        qWarning().noquote() << "[linux-snow] D-Bus bridge:" << message;
    }
}

void DBusBridge::scheduleFlush()
{
    if (!m_flushTimer.isActive()) {
        m_flushTimer.start();
    }
}

void DBusBridge::flushPendingUpdates()
{
    if (m_flushTimer.isActive()) {
        m_flushTimer.stop();
    }
    flushCursor();
    flushWindows();
    flushDocks();
}

void DBusBridge::updateCursorPos(const QString &coords)
{
    if (coords.size() > kMaxCursorChars) {
        warnRateLimited(QStringLiteral("dropped oversized cursor payload (%1 chars, limit %2)")
                            .arg(coords.size())
                            .arg(kMaxCursorChars));
        return;
    }
    const qsizetype comma = coords.indexOf(QLatin1Char(','));
    if (comma <= 0) {
        return;
    }
    bool okX = false;
    bool okY = false;
    const double x = QStringView(coords).left(comma).toDouble(&okX);
    const double y = QStringView(coords).mid(comma + 1).toDouble(&okY);
    if (!okX || !okY) {
        return;
    }
    if (!std::isfinite(x) || !std::isfinite(y)) {
        warnRateLimited(QStringLiteral("ignored non-finite cursor coordinates"));
        return;
    }
    markTrafficReceived();
    m_pendingCursorPos = QPointF(x, y);
    scheduleFlush();
}

void DBusBridge::flushCursor()
{
    if (!m_pendingCursorPos.has_value()) {
        return;
    }
    const QPointF pos = *m_pendingCursorPos;
    m_pendingCursorPos.reset();

    if (m_lastCursorPos.has_value() && *m_lastCursorPos == pos) {
        return;
    }
    m_lastCursorPos = pos;
    Q_EMIT cursorMoved(pos);
}

// Legacy/deprecated JSON window-list entry point (see header); kept unchanged for
// external D-Bus callers. The in-tree KWin bridge sends updateWindowsCompact().
void DBusBridge::updateWindowsJson(const QString &json)
{
    markTrafficReceived();
    if (json.size() > kMaxWindowsPayloadChars) {
        warnRateLimited(QStringLiteral("dropped oversized window JSON payload (%1 chars, limit %2)")
                            .arg(json.size())
                            .arg(kMaxWindowsPayloadChars));
        return;
    }
    m_pendingWindowsJson = json;
    m_pendingWindowsIsCompact = false;
    scheduleFlush();
}

void DBusBridge::updateWindowsCompact(const QString &payload)
{
    markTrafficReceived();
    if (payload.size() > kMaxWindowsPayloadChars) {
        warnRateLimited(QStringLiteral("dropped oversized compact window payload (%1 chars, limit %2)")
                            .arg(payload.size())
                            .arg(kMaxWindowsPayloadChars));
        return;
    }
    m_pendingWindowsJson = payload;
    m_pendingWindowsIsCompact = true;
    scheduleFlush();
}

void DBusBridge::commitWindows(QVector<WindowSurfaceInfo> &&windows)
{
    QHash<QString, QRectF> nextWindowRects;
    nextWindowRects.reserve(windows.size());
    for (WindowSurfaceInfo &info : windows) {
        if (!info.id.isEmpty()) {
            const auto prevIt = m_prevWindowRects.constFind(info.id);
            if (prevIt != m_prevWindowRects.cend()) {
                info.delta = info.rect.topLeft() - prevIt.value().topLeft();
                info.hasPrevious = true;
            }
            nextWindowRects.insert(info.id, info.rect);
        }
    }
    m_prevWindowRects = std::move(nextWindowRects);

    std::sort(windows.begin(), windows.end(), [](const WindowSurfaceInfo &a, const WindowSurfaceInfo &b) {
        return a.stackingOrder < b.stackingOrder;
    });

    const bool hasExplicitActive = std::any_of(windows.cbegin(), windows.cend(),
                                               [](const WindowSurfaceInfo &w) { return w.isActive; });
    if (!hasExplicitActive && m_hasLastActive && !m_lastActiveFullScreen && m_lastActiveRect.isValid()) {
        for (qsizetype i = windows.size() - 1; i >= 0; --i) {
            WindowSurfaceInfo &w = windows[i];
            const bool rectMatch =
                std::abs(w.rect.x() - m_lastActiveRect.x()) < 2.0 &&
                std::abs(w.rect.y() - m_lastActiveRect.y()) < 2.0 &&
                std::abs(w.rect.width() - m_lastActiveRect.width()) < 2.0 &&
                std::abs(w.rect.height() - m_lastActiveRect.height()) < 2.0;
            const bool classMatch = m_lastActiveClass.isEmpty() || w.resourceClass == m_lastActiveClass;
            if (rectMatch && classMatch) {
                w.isActive = true;
                break;
            }
        }
    }

    if (windows == m_lastWindows) {
        return;
    }
    m_lastWindows = windows;
    Q_EMIT windowsChanged(windows);
}

void DBusBridge::flushWindows()
{
    if (!m_pendingWindowsJson.has_value()) {
        return;
    }
    const QString raw = std::move(*m_pendingWindowsJson);
    const bool compact = m_pendingWindowsIsCompact;
    m_pendingWindowsJson.reset();
    m_pendingWindowsIsCompact = false;

    QVector<WindowSurfaceInfo> windows;
    if (compact) {
        const QStringView rawView(raw);
        qsizetype pos = 0;
        while (pos <= rawView.size()) {
            if (windows.size() >= kMaxWindowCount) {
                warnRateLimited(QStringLiteral("truncated compact window list to %1 windows")
                                    .arg(kMaxWindowCount));
                break;
            }
            qsizetype end = rawView.indexOf(QLatin1Char('\n'), pos);
            if (end < 0) {
                end = rawView.size();
            }
            const QStringView line = rawView.mid(pos, end - pos);
            pos = end + 1;
            if (line.isEmpty()) {
                continue;
            }
            // Tab-separated fields: id \t cls \t x \t y \t w \t h \t stack [\t isActive [\t titlebarMask]]
            qsizetype cols[8]{};
            int found = 0;
            qsizetype cur = 0;
            while (found < 8) {
                const qsizetype sep = line.indexOf(QLatin1Char('\t'), cur);
                if (sep < 0) {
                    break;
                }
                cols[found++] = sep;
                cur = sep + 1;
            }
            if (found < 6) {
                continue;
            }
            bool okX = false, okY = false, okW = false, okH = false, okS = false;
            const double x = line.mid(cols[1] + 1, cols[2] - cols[1] - 1).toDouble(&okX);
            const double y = line.mid(cols[2] + 1, cols[3] - cols[2] - 1).toDouble(&okY);
            const double w = line.mid(cols[3] + 1, cols[4] - cols[3] - 1).toDouble(&okW);
            const double h = line.mid(cols[4] + 1, cols[5] - cols[4] - 1).toDouble(&okH);
            const QStringView stackView = (found >= 7)
                                              ? line.mid(cols[5] + 1, cols[6] - cols[5] - 1)
                                              : line.mid(cols[5] + 1);
            const double stackD = stackView.toDouble(&okS);
            const int stack = qRound(stackD);
            if (!okX || !okY || !okW || !okH || !okS || w < 40.0 || h < 20.0) {
                continue;
            }
            WindowSurfaceInfo info;
            info.id = line.left(cols[0]).toString();
            info.resourceClass = line.mid(cols[0] + 1, cols[1] - cols[0] - 1).toString();
            info.rect = QRectF(x, y, w, h);
            info.stackingOrder = stack;
            if (found >= 7) {
                const QStringView actView = (found >= 8)
                                                ? line.mid(cols[6] + 1, cols[7] - cols[6] - 1)
                                                : line.mid(cols[6] + 1);
                info.isActive = (actView.toInt() != 0);
            }
            if (found >= 8) {
                bool okMask = false;
                const int maskVal = line.mid(cols[7] + 1).toInt(&okMask);
                if (okMask) {
                    info.titlebarMask = maskVal;
                }
            }
            windows.push_back(std::move(info));
        }
        commitWindows(std::move(windows));
        return;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
    if (!doc.isArray()) {
        return;
    }

    const QJsonArray arr = doc.array();
    const qsizetype windowLimit = std::min<qsizetype>(arr.size(), kMaxWindowCount);
    if (arr.size() > kMaxWindowCount) {
        warnRateLimited(QStringLiteral("truncated JSON window list from %1 to %2 windows")
                            .arg(arr.size())
                            .arg(kMaxWindowCount));
    }
    windows.reserve(windowLimit);

    for (qsizetype i = 0; i < windowLimit; ++i) {
        const auto val = arr.at(i);
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        const double w = obj[QStringLiteral("w")].toDouble();
        const double h = obj[QStringLiteral("h")].toDouble();
        if (w < 40.0 || h < 20.0) {
            continue;
        }

        WindowSurfaceInfo info;
        info.id = obj[QStringLiteral("id")].toString();
        info.resourceClass = obj[QStringLiteral("cls")].toString();
        info.rect = QRectF(obj[QStringLiteral("x")].toDouble(),
                           obj[QStringLiteral("y")].toDouble(),
                           w,
                           h);
        info.stackingOrder = obj[QStringLiteral("stack")].toInt();
        info.isActive = obj[QStringLiteral("active")].toBool(false);
        info.titlebarMask = obj[QStringLiteral("btns")].toInt(-1);
        windows.push_back(std::move(info));
    }

    commitWindows(std::move(windows));
}

void DBusBridge::updateDocksJson(const QString &json)
{
    markTrafficReceived();
    if (json.size() > kMaxDocksPayloadChars) {
        warnRateLimited(QStringLiteral("dropped oversized docks payload (%1 chars, limit %2)")
                            .arg(json.size())
                            .arg(kMaxDocksPayloadChars));
        return;
    }
    m_pendingDocksJson = json;
    scheduleFlush();
}

void DBusBridge::flushDocks()
{
    if (!m_pendingDocksJson.has_value()) {
        return;
    }
    const QString json = std::move(*m_pendingDocksJson);
    m_pendingDocksJson.reset();

    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isArray()) {
        return;
    }

    QVector<QRectF> docks;
    const QJsonArray arr = doc.array();
    const qsizetype dockLimit = std::min<qsizetype>(arr.size(), kMaxDockCount);
    if (arr.size() > kMaxDockCount) {
        warnRateLimited(QStringLiteral("truncated docks list from %1 to %2 docks")
                            .arg(arr.size())
                            .arg(kMaxDockCount));
    }
    docks.reserve(dockLimit);

    for (qsizetype i = 0; i < dockLimit; ++i) {
        const auto val = arr.at(i);
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        const double w = obj[QStringLiteral("w")].toDouble();
        const double h = obj[QStringLiteral("h")].toDouble();
        if (w < 40.0 || h < 8.0) {
            continue;
        }
        docks.push_back(QRectF(obj[QStringLiteral("x")].toDouble(),
                               obj[QStringLiteral("y")].toDouble(),
                               w,
                               h));
    }

    if (docks == m_lastDocks) {
        return;
    }
    m_lastDocks = docks;
    Q_EMIT docksChanged(docks);
}

void DBusBridge::updateActiveWindowRect(const QString &resourceClass, bool isFullScreen,
                                        int x, int y, int width, int height)
{
    markTrafficReceived();
    const QRectF rect(x, y, width, height);
    if (m_hasLastActive &&
        m_lastActiveClass == resourceClass &&
        m_lastActiveFullScreen == isFullScreen &&
        m_lastActiveRect == rect) {
        return;
    }
    m_hasLastActive = true;
    m_lastActiveClass = resourceClass;
    m_lastActiveFullScreen = isFullScreen;
    m_lastActiveRect = rect;
    Q_EMIT activeWindowRectChanged(resourceClass, isFullScreen, rect);
}

void DBusBridge::togglePause()
{
    Q_EMIT togglePauseRequested();
}

void DBusBridge::setPaused(bool paused)
{
    Q_EMIT setPausedRequested(paused);
}

void DBusBridge::clearSnow()
{
    Q_EMIT clearSnowRequested();
}

void DBusBridge::triggerReindeer()
{
    Q_EMIT triggerReindeerRequested();
}

void DBusBridge::triggerSleigh()
{
    Q_EMIT triggerReindeerRequested();
}

void DBusBridge::triggerGust()
{
    Q_EMIT triggerGustRequested();
}

void DBusBridge::toggleSnowballArm()
{
    Q_EMIT snowballArmToggleRequested();
}

void DBusBridge::setSnowballArmed(bool armed)
{
    Q_EMIT snowballArmedSetRequested(armed);
}

QString DBusBridge::dumpTelemetrySnapshot()
{
    const QString snapshot = m_telemetryProvider
                                 ? m_telemetryProvider()
                                 : QStringLiteral("No active overlay telemetry available.");
    qInfo().noquote() << "[linux-snow][telemetry]" << snapshot;
    return snapshot;
}

QString DBusBridge::dumpDiagnostics()
{
    return m_diagnosticsProvider
               ? m_diagnosticsProvider()
               : QStringLiteral("No diagnostics provider available.");
}

void DBusBridge::applyPreset(const QString &name)
{
    Q_EMIT presetRequested(name);
}

void DBusBridge::openSettings()
{
    Q_EMIT openSettingsRequested();
}

void DBusBridge::quit()
{
    Q_EMIT quitRequested();
}