#include "DBusBridge.h"

#include <QDBusConnection>
#include <QDBusError>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {

bool parseFiniteDouble(QStringView view, double *out)
{
    bool ok = false;
    const double value = view.trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(value)) {
        return false;
    }
    *out = value;
    return true;
}

bool isValidCoordinate(double value)
{
    return std::isfinite(value) && std::abs(value) <= DBusBridge::kMaxCoordinateAbs;
}

bool isValidDimension(double value)
{
    return std::isfinite(value) && value >= 0.0 && value <= DBusBridge::kMaxDimension;
}

bool isValidStacking(double value)
{
    return std::isfinite(value) && value >= 0.0 && value <= DBusBridge::kMaxStackingOrder;
}

bool isValidWindowId(const QString &id)
{
    return !id.isEmpty() && id.size() <= DBusBridge::kMaxWindowIdChars;
}

bool isValidResourceClass(const QString &resourceClass)
{
    return resourceClass.size() <= DBusBridge::kMaxResourceClassChars;
}

bool parseBoolFlag(QStringView view, bool *out)
{
    const QStringView trimmed = view.trimmed();
    if (trimmed == QLatin1String("0")) {
        *out = false;
        return true;
    }
    if (trimmed == QLatin1String("1")) {
        *out = true;
        return true;
    }
    return false;
}

bool readJsonNumber(const QJsonObject &obj, const QString &key, double *out)
{
    const QJsonValue value = obj.value(key);
    if (!value.isDouble()) {
        return false;
    }
    const double number = value.toDouble();
    if (!std::isfinite(number)) {
        return false;
    }
    *out = number;
    return true;
}

bool readJsonInteger(const QJsonObject &obj, const QString &key, int minValue, int maxValue,
                     bool required, int *out)
{
    const QJsonValue value = obj.value(key);
    if (value.isUndefined()) {
        return !required;
    }
    if (!value.isDouble()) {
        return false;
    }
    const double number = value.toDouble();
    if (!std::isfinite(number) || number != std::floor(number)) {
        return false;
    }
    if (number < static_cast<double>(minValue) || number > static_cast<double>(maxValue)) {
        return false;
    }
    *out = static_cast<int>(number);
    return true;
}

bool readJsonBool(const QJsonObject &obj, const QString &key, bool defaultValue, bool *out)
{
    const QJsonValue value = obj.value(key);
    if (value.isUndefined()) {
        *out = defaultValue;
        return true;
    }
    if (!value.isBool()) {
        return false;
    }
    *out = value.toBool();
    return true;
}

struct ParsedWindowsPayload {
    QVector<WindowSurfaceInfo> windows;
    QVector<QRectF> fullscreenRects;
    QStringList warnings;
    bool valid = false;
};

ParsedWindowsPayload parseCompactWindowsPayload(const QString &raw)
{
    // Tab-separated fields:
    // id \t cls \t x \t y \t w \t h [\t stack [\t isActive [\t titlebarMask [\t fullscreen]]]]
    ParsedWindowsPayload parsed;
    const QStringView rawView(raw);
    qsizetype pos = 0;
    bool anyNonEmptyLine = false;
    bool anyValidEntry = false;
    bool truncated = false;
    while (pos <= rawView.size()) {
        qsizetype end = rawView.indexOf(QLatin1Char('\n'), pos);
        if (end < 0) {
            end = rawView.size();
        }
        const QStringView line = rawView.mid(pos, end - pos);
        pos = end + 1;
        if (line.isEmpty()) {
            continue;
        }
        anyNonEmptyLine = true;
        if (parsed.windows.size() + parsed.fullscreenRects.size() >= DBusBridge::kMaxWindowCount) {
            truncated = true;
            break;
        }

        QStringView tokens[11];
        int tokenCount = 0;
        qsizetype cur = 0;
        bool tooManyTokens = false;
        while (true) {
            const qsizetype sep = line.indexOf(QLatin1Char('\t'), cur);
            if (sep < 0) {
                if (tokenCount < 11) {
                    tokens[tokenCount++] = line.mid(cur);
                } else {
                    tooManyTokens = true;
                }
                break;
            }
            if (tokenCount < 11) {
                tokens[tokenCount++] = line.mid(cur, sep - cur);
            } else {
                tooManyTokens = true;
                break;
            }
            cur = sep + 1;
        }
        if (tooManyTokens || tokenCount < 6 || tokenCount > 10) {
            continue;
        }

        const QString id = tokens[0].toString();
        const QString cls = tokens[1].toString();
        if (!isValidWindowId(id) || !isValidResourceClass(cls)) {
            continue;
        }
        double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
        if (!parseFiniteDouble(tokens[2], &x) || !parseFiniteDouble(tokens[3], &y) ||
            !parseFiniteDouble(tokens[4], &w) || !parseFiniteDouble(tokens[5], &h)) {
            continue;
        }
        if (!isValidCoordinate(x) || !isValidCoordinate(y) ||
            !isValidDimension(w) || !isValidDimension(h)) {
            continue;
        }
        if (w < 40.0 || h < 20.0) {
            continue;
        }

        int stack = static_cast<int>(parsed.windows.size() + parsed.fullscreenRects.size());
        if (tokenCount >= 7) {
            double stackD = 0.0;
            if (!parseFiniteDouble(tokens[6], &stackD) || !isValidStacking(stackD)) {
                continue;
            }
            stack = qRound(stackD);
        }
        bool isActive = false;
        if (tokenCount >= 8 && !parseBoolFlag(tokens[7], &isActive)) {
            continue;
        }
        int titlebarMask = -1;
        if (tokenCount >= 9) {
            bool okMask = false;
            const int maskVal = tokens[8].trimmed().toInt(&okMask);
            if (!okMask || maskVal < -1 || maskVal > 255) {
                continue;
            }
            titlebarMask = maskVal;
        }
        bool fullscreen = false;
        if (tokenCount >= 10 && !parseBoolFlag(tokens[9], &fullscreen)) {
            continue;
        }

        anyValidEntry = true;
        const QRectF rect(x, y, w, h);
        if (fullscreen) {
            parsed.fullscreenRects.push_back(rect);
            continue;
        }
        WindowSurfaceInfo info;
        info.id = id;
        info.resourceClass = cls;
        info.rect = rect;
        info.stackingOrder = stack;
        info.isActive = isActive;
        info.titlebarMask = titlebarMask;
        parsed.windows.push_back(std::move(info));
    }
    if (truncated) {
        parsed.warnings << QStringLiteral("truncated compact window list to %1 entries")
                               .arg(DBusBridge::kMaxWindowCount);
    }
    if (anyNonEmptyLine && !anyValidEntry) {
        parsed.warnings << QStringLiteral("dropped compact window payload with no valid entries");
        parsed.valid = false;
        return parsed;
    }
    parsed.valid = anyValidEntry || !anyNonEmptyLine;
    return parsed;
}

ParsedWindowsPayload parseJsonWindowsPayload(const QString &raw)
{
    ParsedWindowsPayload parsed;
    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
    if (!doc.isArray()) {
        parsed.warnings << QStringLiteral("dropped non-array window JSON payload");
        return parsed;
    }
    const QJsonArray arr = doc.array();
    const qsizetype windowLimit = std::min<qsizetype>(arr.size(), DBusBridge::kMaxWindowCount);
    if (arr.size() > DBusBridge::kMaxWindowCount) {
        parsed.warnings << QStringLiteral("truncated JSON window list from %1 to %2 entries")
                               .arg(arr.size())
                               .arg(DBusBridge::kMaxWindowCount);
    }
    bool anyValidEntry = arr.isEmpty();
    parsed.windows.reserve(windowLimit);

    for (qsizetype i = 0; i < windowLimit; ++i) {
        const auto val = arr.at(i);
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        const QJsonValue idVal = obj.value(QStringLiteral("id"));
        const QJsonValue clsVal = obj.value(QStringLiteral("cls"));
        if (!idVal.isUndefined() && !idVal.isString()) {
            continue;
        }
        if (!clsVal.isUndefined() && !clsVal.isString()) {
            continue;
        }
        const QString id = idVal.toString();
        const QString cls = clsVal.toString();
        if (id.size() > DBusBridge::kMaxWindowIdChars || !isValidResourceClass(cls)) {
            continue;
        }

        double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
        if (!readJsonNumber(obj, QStringLiteral("x"), &x) ||
            !readJsonNumber(obj, QStringLiteral("y"), &y) ||
            !readJsonNumber(obj, QStringLiteral("w"), &w) ||
            !readJsonNumber(obj, QStringLiteral("h"), &h)) {
            continue;
        }
        if (!isValidCoordinate(x) || !isValidCoordinate(y) ||
            !isValidDimension(w) || !isValidDimension(h)) {
            continue;
        }
        if (w < 40.0 || h < 20.0) {
            continue;
        }
        int stack = 0;
        if (!readJsonInteger(obj, QStringLiteral("stack"), 0, DBusBridge::kMaxStackingOrder,
                             false, &stack)) {
            continue;
        }
        bool isActive = false;
        if (!readJsonBool(obj, QStringLiteral("active"), false, &isActive)) {
            continue;
        }
        int titlebarMask = -1;
        if (!readJsonInteger(obj, QStringLiteral("btns"), -1, 255, false, &titlebarMask)) {
            continue;
        }
        bool fullscreen = false;
        if (!readJsonBool(obj, QStringLiteral("fs"), false, &fullscreen)) {
            continue;
        }

        anyValidEntry = true;
        const QRectF rect(x, y, w, h);
        if (fullscreen) {
            parsed.fullscreenRects.push_back(rect);
            continue;
        }
        WindowSurfaceInfo info;
        info.id = id;
        info.resourceClass = cls;
        info.rect = rect;
        info.stackingOrder = stack;
        info.isActive = isActive;
        info.titlebarMask = titlebarMask;
        parsed.windows.push_back(std::move(info));
    }
    if (!anyValidEntry) {
        parsed.warnings << QStringLiteral("dropped window JSON payload with no valid entries");
        return parsed;
    }
    parsed.valid = true;
    return parsed;
}

struct ParsedDocksPayload {
    QVector<QRectF> docks;
    QStringList warnings;
    bool valid = false;
};

ParsedDocksPayload parseDocksJsonPayload(const QString &json)
{
    ParsedDocksPayload parsed;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isArray()) {
        parsed.warnings << QStringLiteral("dropped non-array docks JSON payload");
        return parsed;
    }
    const QJsonArray arr = doc.array();
    const qsizetype dockLimit = std::min<qsizetype>(arr.size(), DBusBridge::kMaxDockCount);
    if (arr.size() > DBusBridge::kMaxDockCount) {
        parsed.warnings << QStringLiteral("truncated docks list from %1 to %2 docks")
                               .arg(arr.size())
                               .arg(DBusBridge::kMaxDockCount);
    }
    bool anyValidEntry = arr.isEmpty();
    parsed.docks.reserve(dockLimit);

    for (qsizetype i = 0; i < dockLimit; ++i) {
        const auto val = arr.at(i);
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
        if (!readJsonNumber(obj, QStringLiteral("x"), &x) ||
            !readJsonNumber(obj, QStringLiteral("y"), &y) ||
            !readJsonNumber(obj, QStringLiteral("w"), &w) ||
            !readJsonNumber(obj, QStringLiteral("h"), &h)) {
            continue;
        }
        if (!isValidCoordinate(x) || !isValidCoordinate(y) ||
            !isValidDimension(w) || !isValidDimension(h)) {
            continue;
        }
        if (w < 40.0 || h < 8.0) {
            continue;
        }
        anyValidEntry = true;
        parsed.docks.push_back(QRectF(x, y, w, h));
    }
    if (!anyValidEntry) {
        parsed.warnings << QStringLiteral("dropped docks payload with no valid entries");
        return parsed;
    }
    parsed.valid = true;
    return parsed;
}

} // namespace

DBusBridge::DBusBridge(QObject *parent)
    : QObject(parent)
{
    m_flushTimer.setSingleShot(true);
    m_flushTimer.setInterval(0);
    connect(&m_flushTimer, &QTimer::timeout, this, &DBusBridge::flushPendingUpdates);

    m_heartbeatTimer.setSingleShot(true);
    m_heartbeatTimer.setInterval(kBridgeHeartbeatTimeoutMs);
    connect(&m_heartbeatTimer, &QTimer::timeout, this, &DBusBridge::onBridgeHeartbeatTimeout);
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

void DBusBridge::setBridgeHeartbeatTimeoutMs(int ms)
{
    if (ms <= 0) {
        return;
    }
    m_bridgeHeartbeatTimeoutMs = ms;
    m_heartbeatTimer.setInterval(ms);
    if (m_heartbeatTimer.isActive()) {
        m_heartbeatTimer.start(ms);
    }
}

void DBusBridge::setTelemetryProvider(std::function<QString()> provider)
{
    m_telemetryProvider = std::move(provider);
}

void DBusBridge::setDiagnosticsProvider(std::function<QString()> provider)
{
    m_diagnosticsProvider = std::move(provider);
}

void DBusBridge::setPresetHandler(std::function<QString(const QString &)> handler)
{
    m_presetHandler = std::move(handler);
}

void DBusBridge::markTrafficReceived()
{
    m_lastTrafficTimer.restart();
    m_heartbeatTimer.start(m_bridgeHeartbeatTimeoutMs);
    if (!m_hasTraffic) {
        m_hasTraffic = true;
        qInfo() << "[linux-snow] KWin 6 bridge connected (cursor & window updates active).";
        Q_EMIT bridgeConnectedChanged(true);
    }
}

void DBusBridge::onBridgeHeartbeatTimeout()
{
    const bool hadTraffic = m_hasTraffic;
    const bool hadWindows = !m_lastWindows.isEmpty();
    const bool hadDocks = !m_lastDocks.isEmpty();
    const bool hadFullscreen = !m_lastFullscreenRects.isEmpty();
    const bool hadActiveState =
        m_hasLastActive &&
        (!m_lastActiveClass.isEmpty() || m_lastActiveFullScreen || !m_lastActiveRect.isEmpty());

    m_hasTraffic = false;
    m_pendingWindows.reset();
    m_pendingDocks.reset();
    m_pendingCursorPos.reset();

    m_lastWindows.clear();
    m_prevWindowRects.clear();
    m_lastDocks.clear();
    m_lastFullscreenRects.clear();
    m_lastCursorPos.reset();

    m_hasLastActive = false;
    m_lastActiveClass.clear();
    m_lastActiveFullScreen = false;
    m_lastActiveRect = QRectF();

    if (hadTraffic) {
        qInfo() << "[linux-snow] KWin 6 bridge heartbeat lost (no valid traffic within"
                << m_bridgeHeartbeatTimeoutMs << "ms); clearing stale bridge state.";
        Q_EMIT bridgeConnectedChanged(false);
    }
    if (hadWindows) {
        Q_EMIT windowsChanged(QVector<WindowSurfaceInfo>{});
    }
    if (hadDocks) {
        Q_EMIT docksChanged(QVector<QRectF>{});
    }
    if (hadFullscreen) {
        Q_EMIT fullscreenWindowsChanged(QVector<QRectF>{});
    }
    if (hadActiveState) {
        Q_EMIT activeWindowRectChanged(QString(), false, QRectF());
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
    if (std::abs(x) > kMaxCursorAbs || std::abs(y) > kMaxCursorAbs) {
        warnRateLimited(QStringLiteral("ignored out-of-range cursor coordinates"));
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
    if (json.size() > kMaxWindowsPayloadChars) {
        warnRateLimited(QStringLiteral("dropped oversized window JSON payload (%1 chars, limit %2)")
                            .arg(json.size())
                            .arg(kMaxWindowsPayloadChars));
        return;
    }
    ParsedWindowsPayload parsed = parseJsonWindowsPayload(json);
    for (const QString &warning : parsed.warnings) {
        warnRateLimited(warning);
    }
    if (!parsed.valid) {
        return;
    }
    // Mark traffic only after payload validation succeeded.
    markTrafficReceived();
    m_pendingWindows = PendingWindowsUpdate{std::move(parsed.windows),
                                            std::move(parsed.fullscreenRects)};
    scheduleFlush();
}

void DBusBridge::updateWindowsCompact(const QString &payload)
{
    if (payload.size() > kMaxWindowsPayloadChars) {
        warnRateLimited(QStringLiteral("dropped oversized compact window payload (%1 chars, limit %2)")
                            .arg(payload.size())
                            .arg(kMaxWindowsPayloadChars));
        return;
    }
    ParsedWindowsPayload parsed = parseCompactWindowsPayload(payload);
    for (const QString &warning : parsed.warnings) {
        warnRateLimited(warning);
    }
    if (!parsed.valid) {
        return;
    }
    // Mark traffic only after payload validation succeeded.
    markTrafficReceived();
    m_pendingWindows = PendingWindowsUpdate{std::move(parsed.windows),
                                            std::move(parsed.fullscreenRects)};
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
    if (!m_pendingWindows.has_value()) {
        return;
    }
    PendingWindowsUpdate pending = std::move(*m_pendingWindows);
    m_pendingWindows.reset();

    commitWindows(std::move(pending.windows));
    if (pending.fullscreenRects != m_lastFullscreenRects) {
        m_lastFullscreenRects = std::move(pending.fullscreenRects);
        Q_EMIT fullscreenWindowsChanged(m_lastFullscreenRects);
    }
}

void DBusBridge::updateDocksJson(const QString &json)
{
    if (json.size() > kMaxDocksPayloadChars) {
        warnRateLimited(QStringLiteral("dropped oversized docks payload (%1 chars, limit %2)")
                            .arg(json.size())
                            .arg(kMaxDocksPayloadChars));
        return;
    }
    ParsedDocksPayload parsed = parseDocksJsonPayload(json);
    for (const QString &warning : parsed.warnings) {
        warnRateLimited(warning);
    }
    if (!parsed.valid) {
        return;
    }
    // Mark traffic only after payload validation succeeded.
    markTrafficReceived();
    m_pendingDocks = std::move(parsed.docks);
    scheduleFlush();
}

void DBusBridge::flushDocks()
{
    if (!m_pendingDocks.has_value()) {
        return;
    }
    QVector<QRectF> docks = std::move(*m_pendingDocks);
    m_pendingDocks.reset();

    if (docks == m_lastDocks) {
        return;
    }
    m_lastDocks = docks;
    Q_EMIT docksChanged(docks);
}

void DBusBridge::updateActiveWindowRect(const QString &resourceClass, bool isFullScreen,
                                        int x, int y, int width, int height)
{
    if (!isValidResourceClass(resourceClass)) {
        warnRateLimited(QStringLiteral("dropped active window update with oversized resource class (%1 chars, limit %2)")
                            .arg(resourceClass.size())
                            .arg(kMaxResourceClassChars));
        return;
    }
    if (!isValidCoordinate(static_cast<double>(x)) ||
        !isValidCoordinate(static_cast<double>(y)) ||
        !isValidDimension(static_cast<double>(width)) ||
        !isValidDimension(static_cast<double>(height))) {
        warnRateLimited(QStringLiteral("dropped active window update with out-of-range geometry"));
        return;
    }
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

QString DBusBridge::applyPreset(const QString &name)
{
    if (name.trimmed().isEmpty()) {
        warnRateLimited(QStringLiteral("rejected empty preset name"));
        return QStringLiteral("Preset name is empty.");
    }
    if (name.size() > kMaxPresetNameChars) {
        warnRateLimited(QStringLiteral("rejected oversized preset name (%1 chars, limit %2)")
                            .arg(name.size())
                            .arg(kMaxPresetNameChars));
        return QStringLiteral("Preset name is too long (max 64 characters).");
    }
    if (m_presetHandler) {
        return m_presetHandler(name);
    }
    Q_EMIT presetRequested(name);
    return {};
}

void DBusBridge::openSettings()
{
    Q_EMIT openSettingsRequested();
}

void DBusBridge::quit()
{
    Q_EMIT quitRequested();
}
