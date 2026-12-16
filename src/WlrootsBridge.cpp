#include "WlrootsBridge.h"

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

int wlrootsTitlebarMaskForClass(const QString &cls)
{
    static constexpr const char *kCsdHints[] = {
        "firefox", "chromium", "chrome", "brave", "vivaldi", "librewolf", "zen",
        "thunderbird", "code", "discord", "vesktop", "obsidian", "spotify",
        "slack", "telegram", "steam", "gnome", "nautilus", "gimp"
    };
    for (const char *hint : kCsdHints) {
        if (cls.contains(QLatin1String(hint))) {
            return 16 | 2 | 4 | 8;
        }
    }
    return 0;
}

int connectUnixSocket(const QString &path, int timeoutMs = 40)
{
    const QByteArray encoded = path.toUtf8();
    sockaddr_un addr{};
    if (encoded.isEmpty() || static_cast<size_t>(encoded.size()) >= sizeof(addr.sun_path)) {
        return -1;
    }
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, encoded.constData(), static_cast<size_t>(encoded.size()) + 1);
    if (::connect(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

QByteArray queryUnixCommand(const QString &path, const QByteArray &request)
{
    const int fd = connectUnixSocket(path);
    if (fd < 0) {
        return {};
    }
    ssize_t written = 0;
    while (written < request.size()) {
        const ssize_t n = ::write(fd, request.constData() + written,
                                  static_cast<size_t>(request.size() - written));
        if (n <= 0) {
            ::close(fd);
            return {};
        }
        written += n;
    }
    QByteArray out;
    std::array<char, 8192> buf{};
    for (;;) {
        const ssize_t n = ::read(fd, buf.data(), buf.size());
        if (n <= 0) {
            break;
        }
        out.append(buf.data(), static_cast<qsizetype>(n));
        if (out.size() > 2 * 1024 * 1024) {
            break;
        }
    }
    ::close(fd);
    return out;
}

QByteArray querySwayIpc(const QString &path, uint32_t msgType, const QByteArray &payload = {})
{
    const int fd = connectUnixSocket(path);
    if (fd < 0) {
        return {};
    }
    constexpr std::array<char, 6> kMagic = {'i', '3', '-', 'i', 'p', 'c'};
    const uint32_t len = static_cast<uint32_t>(payload.size());
    QByteArray pkt;
    pkt.reserve(14 + payload.size());
    pkt.append(kMagic.data(), 6);
    pkt.append(reinterpret_cast<const char *>(&len), 4);
    pkt.append(reinterpret_cast<const char *>(&msgType), 4);
    if (!payload.isEmpty()) {
        pkt.append(payload);
    }
    if (::write(fd, pkt.constData(), static_cast<size_t>(pkt.size())) != pkt.size()) {
        ::close(fd);
        return {};
    }
    std::array<char, 14> hdr{};
    ssize_t got = 0;
    while (got < 14) {
        const ssize_t n = ::read(fd, hdr.data() + got, static_cast<size_t>(14 - got));
        if (n <= 0) {
            ::close(fd);
            return {};
        }
        got += n;
    }
    if (std::memcmp(hdr.data(), kMagic.data(), 6) != 0) {
        ::close(fd);
        return {};
    }
    uint32_t respLen = 0;
    std::memcpy(&respLen, hdr.data() + 6, 4);
    if (respLen > 4u * 1024u * 1024u) {
        ::close(fd);
        return {};
    }
    QByteArray body(static_cast<qsizetype>(respLen), '\0');
    uint32_t readTotal = 0;
    while (readTotal < respLen) {
        const ssize_t n = ::read(fd, body.data() + readTotal, respLen - readTotal);
        if (n <= 0) {
            ::close(fd);
            return {};
        }
        readTotal += static_cast<uint32_t>(n);
    }
    ::close(fd);
    return body;
}

void collectSwayNodes(const QJsonObject &node,
                      bool workspaceVisible,
                      int &stackCounter,
                      QVector<WindowSurfaceInfo> &windows,
                      QVector<QRectF> &docks,
                      QString *outActiveClass,
                      bool *outActiveFullScreen,
                      QRectF *outActiveRect)
{
    const QString nodeType = node.value(QStringLiteral("type")).toString();
    bool currentWsVisible = workspaceVisible;
    if (nodeType == QStringLiteral("workspace")) {
        currentWsVisible = node.value(QStringLiteral("visible")).toBool(true);
    }

    const bool hasRect = node.contains(QStringLiteral("rect"));
    const QJsonObject rObj = node.value(QStringLiteral("rect")).toObject();
    const QRectF rect(rObj.value(QStringLiteral("x")).toDouble(),
                      rObj.value(QStringLiteral("y")).toDouble(),
                      rObj.value(QStringLiteral("width")).toDouble(),
                      rObj.value(QStringLiteral("height")).toDouble());

    if (nodeType == QStringLiteral("dockarea") && rect.width() >= 40.0 && rect.height() >= 8.0) {
        docks.push_back(rect);
    }

    const bool isLeafWin = (nodeType == QStringLiteral("con") || nodeType == QStringLiteral("floating_con")) &&
                           node.contains(QStringLiteral("pid")) &&
                           node.value(QStringLiteral("pid")).toInt() > 0;
    if (isLeafWin && currentWsVisible && node.value(QStringLiteral("visible")).toBool(true) && hasRect) {
        const QString cls = node.value(QStringLiteral("app_id")).toString(
                                    node.value(QStringLiteral("window_properties")).toObject().value(QStringLiteral("class")).toString())
                                .trimmed()
                                .toLower();
        const int fsMode = node.value(QStringLiteral("fullscreen_mode")).toInt(0);
        const bool isFocused = node.value(QStringLiteral("focused")).toBool(false);
        if (isFocused) {
            if (outActiveClass) *outActiveClass = cls;
            if (outActiveFullScreen) *outActiveFullScreen = (fsMode != 0);
            if (outActiveRect) *outActiveRect = rect;
        }
        if (fsMode == 0 && cls != QStringLiteral("linux-snow") &&
            rect.width() >= 60.0 && rect.height() >= 40.0) {
            WindowSurfaceInfo info;
            info.id = QString::number(node.value(QStringLiteral("id")).toInteger());
            info.resourceClass = cls;
            info.rect = rect;
            info.stackingOrder = (nodeType == QStringLiteral("floating_con"))
                                     ? (100000 + stackCounter)
                                     : stackCounter;
            info.isActive = isFocused;
            info.titlebarMask = wlrootsTitlebarMaskForClass(cls);
            ++stackCounter;
            windows.push_back(std::move(info));
        }
    }

    const QJsonArray nodes = node.value(QStringLiteral("nodes")).toArray();
    for (const auto &child : nodes) {
        if (child.isObject()) {
            collectSwayNodes(child.toObject(), currentWsVisible, stackCounter, windows, docks,
                             outActiveClass, outActiveFullScreen, outActiveRect);
        }
    }
    const QJsonArray floating = node.value(QStringLiteral("floating_nodes")).toArray();
    for (const auto &child : floating) {
        if (child.isObject()) {
            collectSwayNodes(child.toObject(), currentWsVisible, stackCounter, windows, docks,
                             outActiveClass, outActiveFullScreen, outActiveRect);
        }
    }
}

} // namespace

WlrootsBridge::WlrootsBridge(QObject *parent)
    : QObject(parent)
{
    m_pollTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_pollTimer, &QTimer::timeout, this, &WlrootsBridge::pollCompositorState);
}

WlrootsBridge::~WlrootsBridge()
{
    m_pollTimer.stop();
    m_eventNotifier.reset();
    if (m_eventFd >= 0) {
        ::close(m_eventFd);
        m_eventFd = -1;
    }
}

QString WlrootsBridge::backendName() const
{
    switch (m_backend) {
    case Backend::Hyprland:
        return QStringLiteral("Hyprland");
    case Backend::Sway:
        return QStringLiteral("Sway");
    case Backend::None:
        break;
    }
    return QStringLiteral("None");
}

bool WlrootsBridge::start()
{
    if (initHyprland()) {
        m_backend = Backend::Hyprland;
        m_connected = true;
        Q_EMIT bridgeConnectedChanged(true);
        pollHyprland();
        m_pollTimer.start(16);
        return true;
    }
    if (initSway()) {
        m_backend = Backend::Sway;
        m_connected = true;
        Q_EMIT bridgeConnectedChanged(true);
        pollSway();
        m_pollTimer.start(32);
        return true;
    }
    return false;
}

bool WlrootsBridge::initHyprland()
{
    const QString sig = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    if (sig.isEmpty()) {
        return false;
    }
    const QString runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR", QStringLiteral("/tmp"));
    const QString base = runtimeDir + QStringLiteral("/hypr/") + sig;
    const QString cmdSock = base + QStringLiteral("/.socket.sock");
    if (!QFileInfo::exists(cmdSock)) {
        return false;
    }
    m_hyprCmdSocketPath = cmdSock;
    m_hyprEventSocketPath = base + QStringLiteral("/.socket2.sock");
    if (QFileInfo::exists(m_hyprEventSocketPath)) {
        m_eventFd = connectUnixSocket(m_hyprEventSocketPath, 20);
        if (m_eventFd >= 0) {
            m_eventNotifier = std::make_unique<QSocketNotifier>(m_eventFd, QSocketNotifier::Read, this);
            connect(m_eventNotifier.get(), &QSocketNotifier::activated,
                    this, &WlrootsBridge::onEventSocketActivated);
        }
    }
    return true;
}

bool WlrootsBridge::initSway()
{
    const QString sock = qEnvironmentVariable("SWAYSOCK");
    if (sock.isEmpty() || !QFileInfo::exists(sock)) {
        return false;
    }
    m_swaySocketPath = sock;
    return true;
}

void WlrootsBridge::onEventSocketActivated()
{
    if (m_eventFd < 0) {
        return;
    }
    std::array<char, 4096> buf{};
    const ssize_t n = ::read(m_eventFd, buf.data(), buf.size());
    if (n <= 0) {
        m_eventNotifier.reset();
        ::close(m_eventFd);
        m_eventFd = -1;
        return;
    }
    m_dirtyWindows = true;
}

void WlrootsBridge::pollCompositorState()
{
    if (m_backend == Backend::Hyprland) {
        pollHyprland();
    } else if (m_backend == Backend::Sway) {
        pollSway();
    }
}

void WlrootsBridge::pollHyprland()
{
    QPointF cursorPos;
    const QByteArray cursorRaw = queryUnixCommand(m_hyprCmdSocketPath, QByteArrayLiteral("cursorpos"));
    if (parseHyprlandCursorText(cursorRaw, cursorPos) && cursorPos != m_lastCursor) {
        m_lastCursor = cursorPos;
        Q_EMIT cursorMoved(cursorPos);
    }

    ++m_ticksSinceFullPoll;
    if (!m_dirtyWindows && m_ticksSinceFullPoll < 2) {
        return;
    }
    m_dirtyWindows = false;
    m_ticksSinceFullPoll = 0;

    QString activeCls;
    bool activeFs = false;
    QRectF activeRect;
    const QByteArray clientsRaw = queryUnixCommand(m_hyprCmdSocketPath, QByteArrayLiteral("j/clients"));
    if (!clientsRaw.isEmpty()) {
        QVector<WindowSurfaceInfo> wins = parseHyprlandClientsJson(
            clientsRaw, &m_prevRects, &activeCls, &activeFs, &activeRect);
        applyWindows(std::move(wins));
        if (!activeCls.isEmpty() || activeRect.isValid()) {
            applyActiveWindow(activeCls, activeFs, activeRect);
        }
    }

    const QByteArray layersRaw = queryUnixCommand(m_hyprCmdSocketPath, QByteArrayLiteral("j/layers"));
    if (!layersRaw.isEmpty()) {
        applyDocks(parseHyprlandLayersJson(layersRaw));
    }
}

void WlrootsBridge::pollSway()
{
    const QByteArray treeRaw = querySwayIpc(m_swaySocketPath, 4u /* GET_TREE */);
    if (treeRaw.isEmpty()) {
        return;
    }
    QVector<QRectF> docks;
    QString activeCls;
    bool activeFs = false;
    QRectF activeRect;
    QVector<WindowSurfaceInfo> wins = parseSwayTreeJson(
        treeRaw, &docks, &activeCls, &activeFs, &activeRect);
    for (WindowSurfaceInfo &w : wins) {
        const auto it = m_prevRects.constFind(w.id);
        if (it != m_prevRects.cend()) {
            w.delta = w.rect.topLeft() - it.value().topLeft();
            w.hasPrevious = true;
        }
    }
    applyWindows(std::move(wins));
    if (!docks.isEmpty()) {
        applyDocks(std::move(docks));
    }
    if (!activeCls.isEmpty() || activeRect.isValid()) {
        applyActiveWindow(activeCls, activeFs, activeRect);
    }
}

void WlrootsBridge::applyWindows(QVector<WindowSurfaceInfo> &&windows)
{
    QHash<QString, QRectF> nextRects;
    nextRects.reserve(windows.size());
    for (const WindowSurfaceInfo &w : windows) {
        if (!w.id.isEmpty()) {
            nextRects.insert(w.id, w.rect);
        }
    }
    m_prevRects = std::move(nextRects);
    std::sort(windows.begin(), windows.end(), [](const WindowSurfaceInfo &a, const WindowSurfaceInfo &b) {
        return a.stackingOrder < b.stackingOrder;
    });
    if (windows == m_lastWindows) {
        return;
    }
    m_lastWindows = windows;
    Q_EMIT windowsChanged(windows);
}

void WlrootsBridge::applyDocks(QVector<QRectF> &&docks)
{
    if (docks == m_lastDocks) {
        return;
    }
    m_lastDocks = docks;
    Q_EMIT docksChanged(docks);
}

void WlrootsBridge::applyActiveWindow(const QString &cls, bool fs, const QRectF &rect)
{
    if (m_hasActive && m_lastActiveClass == cls &&
        m_lastActiveFs == fs && m_lastActiveRect == rect) {
        return;
    }
    m_hasActive = true;
    m_lastActiveClass = cls;
    m_lastActiveFs = fs;
    m_lastActiveRect = rect;
    Q_EMIT activeWindowRectChanged(cls, fs, rect);
}

bool WlrootsBridge::parseHyprlandCursorText(const QByteArray &text, QPointF &outPos)
{
    const qsizetype comma = text.indexOf(',');
    if (comma <= 0) {
        return false;
    }
    bool okX = false;
    bool okY = false;
    const double x = text.left(comma).trimmed().toDouble(&okX);
    const double y = text.mid(comma + 1).trimmed().toDouble(&okY);
    if (!okX || !okY) {
        return false;
    }
    outPos = QPointF(x, y);
    return true;
}

QVector<WindowSurfaceInfo> WlrootsBridge::parseHyprlandClientsJson(
    const QByteArray &json,
    const QHash<QString, QRectF> *prevRects,
    QString *outActiveClass,
    bool *outActiveFullScreen,
    QRectF *outActiveRect)
{
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isArray()) {
        return {};
    }
    const QJsonArray arr = doc.array();
    QVector<WindowSurfaceInfo> windows;
    windows.reserve(arr.size());

    int bestFocusHistory = 1 << 29;
    qsizetype bestActiveWinIdx = -1;
    for (int i = 0; i < arr.size(); ++i) {
        const QJsonObject obj = arr[i].toObject();
        if (!obj.value(QStringLiteral("mapped")).toBool(true) ||
            obj.value(QStringLiteral("hidden")).toBool(false)) {
            continue;
        }
        const QJsonArray at = obj.value(QStringLiteral("at")).toArray();
        const QJsonArray sz = obj.value(QStringLiteral("size")).toArray();
        if (at.size() < 2 || sz.size() < 2) {
            continue;
        }
        const QRectF rect(at[0].toDouble(), at[1].toDouble(), sz[0].toDouble(), sz[1].toDouble());
        const QString cls = obj.value(QStringLiteral("class")).toString().trimmed().toLower();
        const int fsMode = obj.value(QStringLiteral("fullscreen")).toInt(0);
        const int focusHistory = obj.value(QStringLiteral("focusHistoryID")).toInt(i);
        const bool isFocusedCandidate = (focusHistory == 0 || focusHistory < bestFocusHistory);
        if (isFocusedCandidate) {
            bestFocusHistory = focusHistory;
            if (outActiveClass) *outActiveClass = cls;
            if (outActiveFullScreen) *outActiveFullScreen = (fsMode != 0);
            if (outActiveRect) *outActiveRect = rect;
        }
        if (fsMode != 0 || cls == QStringLiteral("linux-snow") ||
            rect.width() < 60.0 || rect.height() < 40.0) {
            if (isFocusedCandidate) {
                bestActiveWinIdx = -1;
            }
            continue;
        }
        WindowSurfaceInfo info;
        info.id = obj.value(QStringLiteral("address")).toString(QStringLiteral("hypr-%1").arg(i));
        info.resourceClass = cls;
        info.rect = rect;
        info.stackingOrder = (obj.value(QStringLiteral("floating")).toBool(false) ? 10000 : 0) +
                             (1000 - std::clamp(focusHistory, 0, 1000));
        info.titlebarMask = wlrootsTitlebarMaskForClass(cls);
        if (isFocusedCandidate) {
            bestActiveWinIdx = windows.size();
        }
        if (prevRects && !info.id.isEmpty()) {
            const auto it = prevRects->constFind(info.id);
            if (it != prevRects->cend()) {
                info.delta = info.rect.topLeft() - it.value().topLeft();
                info.hasPrevious = true;
            }
        }
        windows.push_back(std::move(info));
    }
    if (bestActiveWinIdx >= 0 && bestActiveWinIdx < windows.size()) {
        windows[bestActiveWinIdx].isActive = true;
    }
    return windows;
}

QVector<QRectF> WlrootsBridge::parseHyprlandLayersJson(const QByteArray &json)
{
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject()) {
        return {};
    }
    QVector<QRectF> docks;
    const QJsonObject root = doc.object();
    for (auto monIt = root.begin(); monIt != root.end(); ++monIt) {
        const QJsonObject levels = monIt.value().toObject().value(QStringLiteral("levels")).toObject();
        for (auto lvlIt = levels.begin(); lvlIt != levels.end(); ++lvlIt) {
            const QJsonArray arr = lvlIt.value().toArray();
            for (const auto &val : arr) {
                const QJsonObject lObj = val.toObject();
                const QString ns = lObj.value(QStringLiteral("namespace")).toString().toLower();
                if (ns.startsWith(QStringLiteral("linux-snow"))) {
                    continue;
                }
                const double x = lObj.value(QStringLiteral("x")).toDouble();
                const double y = lObj.value(QStringLiteral("y")).toDouble();
                const double w = lObj.value(QStringLiteral("w")).toDouble();
                const double h = lObj.value(QStringLiteral("h")).toDouble();
                // Typical panels/docks sit along an edge and occupy thin bars rather than full monitor
                if (w >= 40.0 && h >= 8.0 && h <= 180.0) {
                    docks.push_back(QRectF(x, y, w, h));
                }
            }
        }
    }
    return docks;
}

QVector<WindowSurfaceInfo> WlrootsBridge::parseSwayTreeJson(
    const QByteArray &json,
    QVector<QRectF> *outDocks,
    QString *outActiveClass,
    bool *outActiveFullScreen,
    QRectF *outActiveRect)
{
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject()) {
        return {};
    }
    QVector<WindowSurfaceInfo> windows;
    QVector<QRectF> docks;
    int stackCounter = 0;
    collectSwayNodes(doc.object(), true, stackCounter, windows, docks,
                     outActiveClass, outActiveFullScreen, outActiveRect);
    if (outDocks) {
        *outDocks = std::move(docks);
    }
    return windows;
}
