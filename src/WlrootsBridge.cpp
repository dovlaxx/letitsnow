#include "WlrootsBridge.h"

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMetaObject>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

constexpr double kMaxAbsCoordinate = 1000000.0;
constexpr double kMaxAbsDimension = 1000000.0;
constexpr qsizetype kMaxQueryResponseBytes = 2 * 1024 * 1024;
constexpr uint32_t kMaxSwayPayloadBytes = 4u * 1024u * 1024u;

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

bool finiteInRange(double value, double limit)
{
    return std::isfinite(value) && value >= -limit && value <= limit;
}

bool jsonFiniteValue(const QJsonValue &value, double limit, double &out)
{
    if (!value.isDouble()) {
        return false;
    }
    const double parsed = value.toDouble();
    if (!finiteInRange(parsed, limit)) {
        return false;
    }
    out = parsed;
    return true;
}

// Panels/docks are thin bars along a monitor edge: accept horizontal bars
// (wide + short) and vertical bars (tall + narrow), never full-screen surfaces.
bool isDockGeometry(double w, double h)
{
    if (!std::isfinite(w) || !std::isfinite(h) || w <= 0.0 || h <= 0.0) {
        return false;
    }
    const bool horizontal = (w >= 40.0 && h >= 8.0 && h <= 180.0);
    const bool vertical = (h >= 40.0 && w >= 8.0 && w <= 180.0);
    return horizontal || vertical;
}

bool isNotificationNamespace(const QString &ns)
{
    if (ns.isEmpty()) {
        return false;
    }
    static constexpr const char *kNotificationTokens[] = {
        "notification", "notify", "dunst", "mako", "swaync", "osd", "avizo", "wob",
    };
    for (const char *token : kNotificationTokens) {
        if (ns.contains(QLatin1String(token))) {
            return true;
        }
    }
    return false;
}

bool socketIdentity(const QString &path, quint64 &outInode, quint64 &outDev)
{
    struct stat st{};
    if (path.isEmpty() || ::stat(path.toUtf8().constData(), &st) != 0) {
        return false;
    }
    outInode = static_cast<quint64>(st.st_ino);
    outDev = static_cast<quint64>(st.st_dev);
    return true;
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
        const ssize_t n = ::send(fd, request.constData() + written,
                                 static_cast<size_t>(request.size() - written), MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) {
            continue;
        }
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
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            break;
        }
        out.append(buf.data(), static_cast<qsizetype>(n));
        if (out.size() > kMaxQueryResponseBytes) {
            ::close(fd);
            return {};
        }
    }
    ::close(fd);
    return out;
}

bool readExactFd(int fd, char *dst, size_t len)
{
    size_t got = 0;
    while (got < len) {
        const ssize_t n = ::read(fd, dst + got, len - got);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        got += static_cast<size_t>(n);
    }
    return true;
}

QByteArray querySwayIpc(const QString &path, uint32_t msgType, const QByteArray &payload = {})
{
    const int fd = connectUnixSocket(path);
    if (fd < 0) {
        return {};
    }
    const QByteArray pkt = WlrootsBridge::buildSwayIpcRequest(msgType, payload);
    ssize_t written = 0;
    while (written < pkt.size()) {
        const ssize_t n = ::send(fd, pkt.constData() + written,
                                 static_cast<size_t>(pkt.size() - written), MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            ::close(fd);
            return {};
        }
        written += n;
    }
    std::array<char, 14> hdr{};
    if (!readExactFd(fd, hdr.data(), hdr.size())) {
        ::close(fd);
        return {};
    }
    uint32_t respLen = 0;
    if (!WlrootsBridge::parseSwayIpcReplyHeader(
            QByteArray(hdr.data(), static_cast<qsizetype>(hdr.size())), msgType, &respLen)) {
        ::close(fd);
        return {};
    }
    QByteArray body(static_cast<qsizetype>(respLen), '\0');
    if (respLen > 0 && !readExactFd(fd, body.data(), static_cast<size_t>(respLen))) {
        ::close(fd);
        return {};
    }
    ::close(fd);
    return body;
}

void collectSwayNodes(const QJsonObject &node,
                      bool workspaceVisible,
                      bool outputActive,
                      bool floatingAncestor,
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
    bool currentOutputActive = outputActive;
    if (nodeType == QStringLiteral("output")) {
        currentOutputActive = node.value(QStringLiteral("active")).toBool(true);
    }
    // Sway wraps floating windows in a `floating_con` container: propagate the
    // floating flag down so the leaf `con` carrying the pid gets the stacking bonus.
    const bool isFloating = floatingAncestor ||
                            nodeType == QStringLiteral("floating_con") ||
                            node.value(QStringLiteral("floating")).toBool(false);

    double rx = 0.0;
    double ry = 0.0;
    double rw = 0.0;
    double rh = 0.0;
    const bool hasRect = node.contains(QStringLiteral("rect")) &&
                         jsonFiniteValue(node.value(QStringLiteral("rect")).toObject().value(QStringLiteral("x")),
                                         kMaxAbsCoordinate, rx) &&
                         jsonFiniteValue(node.value(QStringLiteral("rect")).toObject().value(QStringLiteral("y")),
                                         kMaxAbsCoordinate, ry) &&
                         jsonFiniteValue(node.value(QStringLiteral("rect")).toObject().value(QStringLiteral("width")),
                                         kMaxAbsDimension, rw) &&
                         jsonFiniteValue(node.value(QStringLiteral("rect")).toObject().value(QStringLiteral("height")),
                                         kMaxAbsDimension, rh) &&
                         rw > 0.0 && rh > 0.0;
    const QRectF rect(rx, ry, rw, rh);

    if (nodeType == QStringLiteral("dockarea") && currentWsVisible && currentOutputActive &&
        hasRect && isDockGeometry(rw, rh)) {
        docks.push_back(rect);
    }

    double pidRaw = 0.0;
    const bool hasValidPid = node.contains(QStringLiteral("pid")) &&
                             jsonFiniteValue(node.value(QStringLiteral("pid")), 1000000000.0, pidRaw) &&
                             pidRaw >= 1.0 && std::floor(pidRaw) == pidRaw;
    const bool isLeafWin = (nodeType == QStringLiteral("con") || nodeType == QStringLiteral("floating_con")) &&
                           hasValidPid;
    if (isLeafWin && currentWsVisible && currentOutputActive &&
        node.value(QStringLiteral("visible")).toBool(true) && hasRect) {
        double fsRaw = 0.0;
        const bool fsValid = !node.contains(QStringLiteral("fullscreen_mode")) ||
                             (jsonFiniteValue(node.value(QStringLiteral("fullscreen_mode")),
                                              10.0, fsRaw) &&
                              fsRaw >= 0.0 && std::floor(fsRaw) == fsRaw);
        double idRaw = 0.0;
        const bool idValid = !node.contains(QStringLiteral("id")) ||
                             (jsonFiniteValue(node.value(QStringLiteral("id")),
                                              9007199254740992.0, idRaw) &&
                              std::floor(idRaw) == idRaw);
        if (fsValid && idValid) {
            const int fsMode = static_cast<int>(fsRaw);
            const QString cls = node.value(QStringLiteral("app_id")).toString(
                                        node.value(QStringLiteral("window_properties")).toObject().value(QStringLiteral("class")).toString())
                                    .trimmed()
                                    .toLower();
            const bool isFocused = node.value(QStringLiteral("focused")).toBool(false);
            if (isFocused) {
                if (outActiveClass) *outActiveClass = cls;
                if (outActiveFullScreen) *outActiveFullScreen = (fsMode != 0);
                if (outActiveRect) *outActiveRect = rect;
            }
            if (fsMode == 0 && cls != QStringLiteral("linux-snow") &&
                rw >= 60.0 && rh >= 40.0) {
                WindowSurfaceInfo info;
                info.id = QString::number(node.value(QStringLiteral("id")).toInteger());
                info.resourceClass = cls;
                info.rect = rect;
                info.stackingOrder = isFloating ? (100000 + stackCounter) : stackCounter;
                info.isActive = isFocused;
                info.titlebarMask = wlrootsTitlebarMaskForClass(cls);
                ++stackCounter;
                windows.push_back(std::move(info));
            }
        }
    }

    const QJsonArray nodes = node.value(QStringLiteral("nodes")).toArray();
    for (const auto &child : nodes) {
        if (child.isObject()) {
            collectSwayNodes(child.toObject(), currentWsVisible, currentOutputActive, isFloating,
                             stackCounter, windows, docks,
                             outActiveClass, outActiveFullScreen, outActiveRect);
        }
    }
    const QJsonArray floating = node.value(QStringLiteral("floating_nodes")).toArray();
    for (const auto &child : floating) {
        if (child.isObject()) {
            collectSwayNodes(child.toObject(), currentWsVisible, currentOutputActive, isFloating,
                             stackCounter, windows, docks,
                             outActiveClass, outActiveFullScreen, outActiveRect);
        }
    }
}

} // namespace

WlrootsBridge::WlrootsBridge(QObject *parent)
    : QObject(parent)
{
    m_pollTimer.setSingleShot(true);
    m_pollTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_pollTimer, &QTimer::timeout, this, &WlrootsBridge::pollCompositorState);
}

WlrootsBridge::~WlrootsBridge()
{
    m_pollTimer.stop();
    ++m_pollGeneration;
    m_pollInFlight = false;
    closeEventSocket();
    stopWorkerThread();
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

QByteArray WlrootsBridge::buildSwayIpcRequest(uint32_t msgType, const QByteArray &payload)
{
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
    return pkt;
}

bool WlrootsBridge::parseSwayIpcReplyHeader(const QByteArray &header,
                                            uint32_t expectedMsgType,
                                            uint32_t *outPayloadLen)
{
    constexpr std::array<char, 6> kMagic = {'i', '3', '-', 'i', 'p', 'c'};
    if (header.size() < 14 || std::memcmp(header.constData(), kMagic.data(), 6) != 0) {
        return false;
    }
    uint32_t respLen = 0;
    uint32_t respType = 0;
    std::memcpy(&respLen, header.constData() + 6, 4);
    std::memcpy(&respType, header.constData() + 10, 4);
    if (respType != expectedMsgType || respLen > kMaxSwayPayloadBytes) {
        return false;
    }
    if (outPayloadLen) {
        *outPayloadLen = respLen;
    }
    return true;
}

void WlrootsBridge::startWorkerThread()
{
    if (m_workerRunning) {
        return;
    }
    m_workerContext = new QObject();
    m_workerContext->moveToThread(&m_workerThread);
    connect(&m_workerThread, &QThread::finished, m_workerContext, &QObject::deleteLater);
    m_workerThread.start();
    m_workerRunning = true;
}

void WlrootsBridge::stopWorkerThread()
{
    if (!m_workerRunning) {
        return;
    }
    m_workerThread.quit();
    m_workerThread.wait();
    m_workerRunning = false;
    m_workerContext = nullptr;
}

bool WlrootsBridge::start()
{
    if (m_started) {
        return m_backend != Backend::None;
    }
    m_connected = false;
    m_consecutiveFailures = 0;
    m_dirtyWindows = true;
    m_ticksSinceFullPoll = 0;
    m_pollInFlight = false;
    ++m_pollGeneration;
    if (initHyprland()) {
        m_backend = Backend::Hyprland;
    } else if (initSway()) {
        m_backend = Backend::Sway;
    } else {
        m_backend = Backend::None;
        return false;
    }
    m_started = true;
    startWorkerThread();
    // Do not block startup or claim connected yet: the first poll performs a real
    // IPC probe asynchronously on the worker thread.
    scheduleNextPoll(0);
    return true;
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
    quint64 inode = 0;
    quint64 dev = 0;
    if (!socketIdentity(cmdSock, inode, dev)) {
        return false;
    }
    m_hyprCmdSocketPath = cmdSock;
    m_hyprEventSocketPath = base + QStringLiteral("/.socket2.sock");
    m_hyprCmdInode = inode;
    m_hyprCmdDev = dev;
    return true;
}

bool WlrootsBridge::initSway()
{
    const QString sock = qEnvironmentVariable("SWAYSOCK");
    quint64 inode = 0;
    quint64 dev = 0;
    if (!socketIdentity(sock, inode, dev)) {
        return false;
    }
    m_swaySocketPath = sock;
    m_swayInode = inode;
    m_swayDev = dev;
    return true;
}

void WlrootsBridge::setSuspended(bool suspended)
{
    if (m_suspended == suspended) {
        return;
    }
    m_suspended = suspended;
    if (m_backend == Backend::None) {
        return;
    }
    ++m_pollGeneration;
    m_pollInFlight = false;
    if (suspended) {
        m_pollTimer.stop();
    } else if (m_started) {
        m_dirtyWindows = true;
        m_ticksSinceFullPoll = 0;
        scheduleNextPoll(0);
    }
}

void WlrootsBridge::closeEventSocket()
{
    if (m_eventNotifier) {
        m_eventNotifier->setEnabled(false);
        m_eventNotifier.reset();
    }
    if (m_eventFd >= 0) {
        ::close(m_eventFd);
        m_eventFd = -1;
    }
}

void WlrootsBridge::ensureEventSocket()
{
    if (m_backend != Backend::Hyprland || m_suspended || m_eventFd >= 0) {
        return;
    }
    if (m_hyprEventSocketPath.isEmpty() || !QFileInfo::exists(m_hyprEventSocketPath)) {
        return;
    }
    const int fd = connectUnixSocket(m_hyprEventSocketPath, 20);
    if (fd < 0) {
        return;
    }
    m_eventFd = fd;
    m_eventNotifier = std::make_unique<QSocketNotifier>(m_eventFd, QSocketNotifier::Read, this);
    connect(m_eventNotifier.get(), &QSocketNotifier::activated,
            this, &WlrootsBridge::onEventSocketActivated);
}

void WlrootsBridge::onEventSocketActivated()
{
    if (m_eventFd < 0) {
        return;
    }
    std::array<char, 4096> buf{};
    const ssize_t n = ::read(m_eventFd, buf.data(), buf.size());
    if (n > 0) {
        m_dirtyWindows = true;
        return;
    }
    if (n < 0 && errno == EINTR) {
        return;
    }
    // Event socket EOF/error: the compositor likely restarted. Drop the stale
    // connection, report disconnected and probe again with backoff.
    closeEventSocket();
    const bool wasConnected = m_connected;
    m_connected = false;
    if (wasConnected) {
        Q_EMIT bridgeConnectedChanged(false);
    }
    m_dirtyWindows = true;
    m_ticksSinceFullPoll = 0;
    m_consecutiveFailures = std::max(m_consecutiveFailures, kMaxConsecutiveFailures);
    ++m_pollGeneration;
    m_pollInFlight = false;
    scheduleNextPoll(pollIntervalMs());
}

void WlrootsBridge::refreshEndpointPaths()
{
    if (m_backend == Backend::Hyprland) {
        const QString sig = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
        const QString runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR", QStringLiteral("/tmp"));
        const QString base = runtimeDir + QStringLiteral("/hypr/") + sig;
        const QString cmdSock = sig.isEmpty() ? QString() : base + QStringLiteral("/.socket.sock");
        const QString eventSock = sig.isEmpty() ? QString() : base + QStringLiteral("/.socket2.sock");
        quint64 inode = 0;
        quint64 dev = 0;
        const bool exists = socketIdentity(cmdSock, inode, dev);
        bool changed = (cmdSock != m_hyprCmdSocketPath);
        if (!changed && exists && m_hyprCmdInode != 0 &&
            (inode != m_hyprCmdInode || dev != m_hyprCmdDev)) {
            changed = true;
        }
        if (!changed) {
            return;
        }
        closeEventSocket();
        const bool wasConnected = m_connected;
        m_hyprCmdSocketPath = cmdSock;
        m_hyprEventSocketPath = eventSock;
        m_hyprCmdInode = exists ? inode : 0;
        m_hyprCmdDev = exists ? dev : 0;
        m_dirtyWindows = true;
        m_ticksSinceFullPoll = 0;
        m_consecutiveFailures = 0;
        ++m_pollGeneration;
        m_pollInFlight = false;
        if (wasConnected) {
            m_connected = false;
            Q_EMIT bridgeConnectedChanged(false);
        }
    } else if (m_backend == Backend::Sway) {
        const QString sock = qEnvironmentVariable("SWAYSOCK");
        quint64 inode = 0;
        quint64 dev = 0;
        const bool exists = socketIdentity(sock, inode, dev);
        bool changed = (sock != m_swaySocketPath);
        if (!changed && exists && m_swayInode != 0 &&
            (inode != m_swayInode || dev != m_swayDev)) {
            changed = true;
        }
        if (!changed) {
            return;
        }
        const bool wasConnected = m_connected;
        m_swaySocketPath = sock;
        m_swayInode = exists ? inode : 0;
        m_swayDev = exists ? dev : 0;
        m_dirtyWindows = true;
        m_ticksSinceFullPoll = 0;
        m_consecutiveFailures = 0;
        ++m_pollGeneration;
        m_pollInFlight = false;
        if (wasConnected) {
            m_connected = false;
            Q_EMIT bridgeConnectedChanged(false);
        }
    }
}

int WlrootsBridge::pollIntervalMs() const
{
    if (m_consecutiveFailures >= kMaxConsecutiveFailures) {
        const int extra = std::min(m_consecutiveFailures - kMaxConsecutiveFailures, 3);
        return std::min(kDisconnectedBackoffMs * (1 << extra), kDisconnectedBackoffMs * 8);
    }
    return m_backend == Backend::Sway ? kSwayPollIntervalMs : kHyprlandPollIntervalMs;
}

void WlrootsBridge::scheduleNextPoll(int delayMs)
{
    if (!m_started || m_suspended || m_backend == Backend::None) {
        return;
    }
    m_pollTimer.start(std::max(0, delayMs));
}

void WlrootsBridge::pollCompositorState()
{
    if (!m_started || m_suspended || m_pollInFlight || m_backend == Backend::None) {
        return;
    }
    refreshEndpointPaths();
    if (m_suspended) {
        return;
    }
    if (m_backend == Backend::Hyprland) {
        pollHyprland();
    } else if (m_backend == Backend::Sway) {
        pollSway();
    }
}

void WlrootsBridge::pollHyprland()
{
    if (!m_workerContext || m_hyprCmdSocketPath.isEmpty() ||
        !QFileInfo::exists(m_hyprCmdSocketPath)) {
        handlePollFailure();
        return;
    }
    const bool fullPoll = m_dirtyWindows || m_ticksSinceFullPoll >= 1;
    const quint64 generation = ++m_pollGeneration;
    m_pollInFlight = true;
    const QString path = m_hyprCmdSocketPath;
    QObject *context = m_workerContext;
    QMetaObject::invokeMethod(context, [this, path, fullPoll, generation]() {
        const QByteArray cursorRaw = queryUnixCommand(path, QByteArrayLiteral("cursorpos"));
        QByteArray clientsRaw;
        QByteArray layersRaw;
        bool queryOk = !cursorRaw.isEmpty();
        if (fullPoll) {
            clientsRaw = queryUnixCommand(path, QByteArrayLiteral("j/clients"));
            layersRaw = queryUnixCommand(path, QByteArrayLiteral("j/layers"));
            queryOk = queryOk && !clientsRaw.isEmpty() && !layersRaw.isEmpty();
        }
        QMetaObject::invokeMethod(this, [this, generation, queryOk, cursorRaw, clientsRaw, layersRaw, fullPoll]() {
            handleHyprlandResult(generation, queryOk, cursorRaw, clientsRaw, layersRaw, fullPoll);
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void WlrootsBridge::pollSway()
{
    if (!m_workerContext || m_swaySocketPath.isEmpty() ||
        !QFileInfo::exists(m_swaySocketPath)) {
        handlePollFailure();
        return;
    }
    const quint64 generation = ++m_pollGeneration;
    m_pollInFlight = true;
    const QString path = m_swaySocketPath;
    QObject *context = m_workerContext;
    QMetaObject::invokeMethod(context, [this, path, generation]() {
        const QByteArray treeRaw = querySwayIpc(path, 4u /* GET_TREE */);
        QMetaObject::invokeMethod(this, [this, generation, treeRaw]() {
            handleSwayResult(generation, !treeRaw.isEmpty(), treeRaw);
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void WlrootsBridge::handleHyprlandResult(quint64 generation,
                                         bool queryOk,
                                         const QByteArray &cursorRaw,
                                         const QByteArray &clientsRaw,
                                         const QByteArray &layersRaw,
                                         bool fullPoll)
{
    if (generation != m_pollGeneration) {
        return;
    }
    m_pollInFlight = false;
    if (m_backend != Backend::Hyprland || m_suspended) {
        return;
    }
    if (!queryOk) {
        handlePollFailure();
        return;
    }
    if (fullPoll) {
        bool clientsValid = false;
        bool layersValid = false;
        QString activeCls;
        bool activeFs = false;
        QRectF activeRect;
        QVector<WindowSurfaceInfo> wins = parseHyprlandClientsJson(
            clientsRaw, &m_prevRects, &activeCls, &activeFs, &activeRect, &clientsValid);
        QVector<QRectF> docks = parseHyprlandLayersJson(layersRaw, &layersValid);
        if (!clientsValid || !layersValid) {
            // Malformed/truncated reply: keep previous state and count a failure.
            handlePollFailure();
            return;
        }
        // Always apply on a successful parse, including empty results, so stale
        // windows/docks/active state is cleared when the last one disappears.
        applyWindows(std::move(wins));
        applyActiveWindow(activeCls, activeFs, activeRect);
        applyDocks(std::move(docks));
        m_dirtyWindows = false;
        m_ticksSinceFullPoll = 0;
    } else {
        ++m_ticksSinceFullPoll;
    }
    QPointF cursorPos;
    if (parseHyprlandCursorText(cursorRaw, cursorPos) && cursorPos != m_lastCursor) {
        m_lastCursor = cursorPos;
        Q_EMIT cursorMoved(cursorPos);
    }
    handlePollSuccess();
}

void WlrootsBridge::handleSwayResult(quint64 generation, bool queryOk, const QByteArray &treeRaw)
{
    if (generation != m_pollGeneration) {
        return;
    }
    m_pollInFlight = false;
    if (m_backend != Backend::Sway || m_suspended) {
        return;
    }
    if (!queryOk) {
        handlePollFailure();
        return;
    }
    QVector<QRectF> docks;
    QString activeCls;
    bool activeFs = false;
    QRectF activeRect;
    bool valid = false;
    QVector<WindowSurfaceInfo> wins = parseSwayTreeJson(
        treeRaw, &docks, &activeCls, &activeFs, &activeRect, &valid);
    if (!valid) {
        handlePollFailure();
        return;
    }
    for (WindowSurfaceInfo &w : wins) {
        const auto it = m_prevRects.constFind(w.id);
        if (it != m_prevRects.cend()) {
            w.delta = w.rect.topLeft() - it.value().topLeft();
            w.hasPrevious = true;
        }
    }
    applyWindows(std::move(wins));
    applyActiveWindow(activeCls, activeFs, activeRect);
    applyDocks(std::move(docks));
    handlePollSuccess();
}

void WlrootsBridge::handlePollSuccess()
{
    m_consecutiveFailures = 0;
    if (m_backend == Backend::Hyprland) {
        ensureEventSocket();
    }
    if (!m_connected) {
        m_connected = true;
        Q_EMIT bridgeConnectedChanged(true);
    }
    scheduleNextPoll(m_backend == Backend::Sway ? kSwayPollIntervalMs : kHyprlandPollIntervalMs);
}

void WlrootsBridge::handlePollFailure()
{
    if (m_consecutiveFailures < std::numeric_limits<int>::max()) {
        ++m_consecutiveFailures;
    }
    if (m_consecutiveFailures >= kMaxConsecutiveFailures && m_connected) {
        m_connected = false;
        closeEventSocket();
        Q_EMIT bridgeConnectedChanged(false);
    }
    scheduleNextPoll(pollIntervalMs());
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
    const bool hasActive = !cls.isEmpty() || rect.isValid();
    if (!m_hasActive && !hasActive) {
        return;
    }
    if (m_hasActive == hasActive && m_lastActiveClass == cls &&
        m_lastActiveFs == fs && m_lastActiveRect == rect) {
        return;
    }
    m_hasActive = hasActive;
    m_lastActiveClass = cls;
    m_lastActiveFs = hasActive ? fs : false;
    m_lastActiveRect = rect;
    Q_EMIT activeWindowRectChanged(cls, hasActive ? fs : false, rect);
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
    if (!okX || !okY || !finiteInRange(x, kMaxAbsCoordinate) ||
        !finiteInRange(y, kMaxAbsCoordinate)) {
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
    QRectF *outActiveRect,
    bool *outValid)
{
    if (outValid) {
        *outValid = false;
    }
    if (outActiveClass) {
        outActiveClass->clear();
    }
    if (outActiveFullScreen) {
        *outActiveFullScreen = false;
    }
    if (outActiveRect) {
        *outActiveRect = QRectF();
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isArray()) {
        return {};
    }
    const QJsonArray arr = doc.array();
    QVector<WindowSurfaceInfo> windows;
    windows.reserve(arr.size());

    int bestFocusHistory = 1 << 29;
    qsizetype bestActiveWinIdx = -1;
    QString activeCls;
    bool activeFs = false;
    QRectF activeRect;

    for (int i = 0; i < arr.size(); ++i) {
        if (!arr.at(i).isObject()) {
            if (outValid) {
                *outValid = false;
            }
            if (outActiveClass) {
                outActiveClass->clear();
            }
            if (outActiveFullScreen) {
                *outActiveFullScreen = false;
            }
            if (outActiveRect) {
                *outActiveRect = QRectF();
            }
            return {};
        }
        const QJsonObject obj = arr.at(i).toObject();
        if (!obj.value(QStringLiteral("mapped")).toBool(true) ||
            obj.value(QStringLiteral("hidden")).toBool(false)) {
            continue;
        }
        const QJsonArray at = obj.value(QStringLiteral("at")).toArray();
        const QJsonArray sz = obj.value(QStringLiteral("size")).toArray();
        if (at.size() < 2 || sz.size() < 2) {
            continue;
        }
        double x = 0.0;
        double y = 0.0;
        double w = 0.0;
        double h = 0.0;
        if (!jsonFiniteValue(at.at(0), kMaxAbsCoordinate, x) ||
            !jsonFiniteValue(at.at(1), kMaxAbsCoordinate, y) ||
            !jsonFiniteValue(sz.at(0), kMaxAbsDimension, w) ||
            !jsonFiniteValue(sz.at(1), kMaxAbsDimension, h) ||
            w <= 0.0 || h <= 0.0) {
            continue;
        }
        // Hyprland fullscreen enum: 0 = none, 1 = fullscreen, 2 = fullscreen
        // (maximized/no-gaps variant). Any non-zero value means fullscreen:
        // it marks the active window fullscreen and suppresses window snow.
        double fsRaw = 0.0;
        if (obj.contains(QStringLiteral("fullscreen")) &&
            (!jsonFiniteValue(obj.value(QStringLiteral("fullscreen")), 2.0, fsRaw) ||
             fsRaw < 0.0)) {
            continue;
        }
        const int fsMode = static_cast<int>(std::floor(fsRaw));
        double focusRaw = static_cast<double>(i);
        if (obj.contains(QStringLiteral("focusHistoryID")) &&
            !jsonFiniteValue(obj.value(QStringLiteral("focusHistoryID")), kMaxAbsCoordinate, focusRaw)) {
            continue;
        }
        const int focusHistory = static_cast<int>(std::clamp(focusRaw, -1000000.0, 1000000.0));
        const QRectF rect(x, y, w, h);
        const QString cls = obj.value(QStringLiteral("class")).toString().trimmed().toLower();
        const bool isFocusedCandidate = (focusHistory == 0 || focusHistory < bestFocusHistory);
        if (isFocusedCandidate) {
            bestFocusHistory = focusHistory;
            activeCls = cls;
            activeFs = (fsMode != 0);
            activeRect = rect;
        }
        if (fsMode != 0 || cls == QStringLiteral("linux-snow") ||
            w < 60.0 || h < 40.0) {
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
    if (outActiveClass) {
        *outActiveClass = activeCls;
    }
    if (outActiveFullScreen) {
        *outActiveFullScreen = activeFs;
    }
    if (outActiveRect) {
        *outActiveRect = activeRect;
    }
    if (outValid) {
        *outValid = true;
    }
    return windows;
}

QVector<QRectF> WlrootsBridge::parseHyprlandLayersJson(const QByteArray &json, bool *outValid)
{
    if (outValid) {
        *outValid = false;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return {};
    }
    QVector<QRectF> docks;
    const QJsonObject root = doc.object();
    for (auto monIt = root.begin(); monIt != root.end(); ++monIt) {
        if (!monIt.value().isObject()) {
            if (outValid) {
                *outValid = false;
            }
            return {};
        }
        const QJsonObject levels = monIt.value().toObject().value(QStringLiteral("levels")).toObject();
        for (auto lvlIt = levels.begin(); lvlIt != levels.end(); ++lvlIt) {
            bool levelIsInt = false;
            const int level = lvlIt.key().toInt(&levelIsInt);
            if (levelIsInt) {
                // Hyprland layer levels: 0 = background, 1 = bottom, 2 = top,
                // 3 = overlay (notifications/OSD/lockscreen). Skip overlay.
                if (level < 0 || level > 2) {
                    continue;
                }
            } else {
                const QString levelName = lvlIt.key().trimmed().toLower();
                if (levelName == QStringLiteral("overlay") || levelName == QStringLiteral("3")) {
                    continue;
                }
            }
            const QJsonArray arr = lvlIt.value().toArray();
            for (const auto &val : arr) {
                if (!val.isObject()) {
                    continue;
                }
                const QJsonObject lObj = val.toObject();
                const QString ns = lObj.value(QStringLiteral("namespace")).toString().trimmed().toLower();
                if (ns.startsWith(QStringLiteral("linux-snow")) || isNotificationNamespace(ns)) {
                    continue;
                }
                double x = 0.0;
                double y = 0.0;
                double w = 0.0;
                double h = 0.0;
                if (!jsonFiniteValue(lObj.value(QStringLiteral("x")), kMaxAbsCoordinate, x) ||
                    !jsonFiniteValue(lObj.value(QStringLiteral("y")), kMaxAbsCoordinate, y) ||
                    !jsonFiniteValue(lObj.value(QStringLiteral("w")), kMaxAbsDimension, w) ||
                    !jsonFiniteValue(lObj.value(QStringLiteral("h")), kMaxAbsDimension, h) ||
                    w <= 0.0 || h <= 0.0) {
                    continue;
                }
                if (isDockGeometry(w, h)) {
                    docks.push_back(QRectF(x, y, w, h));
                }
            }
        }
    }
    if (outValid) {
        *outValid = true;
    }
    return docks;
}

QVector<WindowSurfaceInfo> WlrootsBridge::parseSwayTreeJson(
    const QByteArray &json,
    QVector<QRectF> *outDocks,
    QString *outActiveClass,
    bool *outActiveFullScreen,
    QRectF *outActiveRect,
    bool *outValid)
{
    if (outValid) {
        *outValid = false;
    }
    if (outDocks) {
        outDocks->clear();
    }
    if (outActiveClass) {
        outActiveClass->clear();
    }
    if (outActiveFullScreen) {
        *outActiveFullScreen = false;
    }
    if (outActiveRect) {
        *outActiveRect = QRectF();
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return {};
    }
    QVector<WindowSurfaceInfo> windows;
    QVector<QRectF> docks;
    int stackCounter = 0;
    collectSwayNodes(doc.object(), true, true, false, stackCounter, windows, docks,
                     outActiveClass, outActiveFullScreen, outActiveRect);
    if (outDocks) {
        *outDocks = std::move(docks);
    }
    if (outValid) {
        *outValid = true;
    }
    return windows;
}
