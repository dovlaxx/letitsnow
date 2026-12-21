#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QTimer>
#include <QVector>
#include <QtDBus/qtdbusglobal.h>
#include <functional>
#include <optional>

struct WindowSurfaceInfo {
    QString id;
    QString resourceClass;
    QRectF rect;       // Global logical coordinates
    QPointF delta;     // Per-update movement delta in logical coordinates
    int stackingOrder = 0;
    bool hasPrevious = false;
    bool isActive = false;
    int titlebarMask = -1; // -1 = unknown; bit0=SSD, bit1=close, bit2=min, bit3=max, bit4=CSD, bit5=help

    bool operator==(const WindowSurfaceInfo &other) const
    {
        return id == other.id &&
               resourceClass == other.resourceClass &&
               rect == other.rect &&
               stackingOrder == other.stackingOrder &&
               isActive == other.isActive &&
               titlebarMask == other.titlebarMask;
    }
};

class DBusBridge : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.linuxsnow.Bridge")

public:
    // Defensive limits for untrusted session-bus payloads. KWin bridge traffic is
    // throttled and tiny, so these caps never affect normal operation.
    static constexpr qsizetype kMaxWindowsPayloadChars = 64 * 1024;
    static constexpr qsizetype kMaxDocksPayloadChars = 16 * 1024;
    static constexpr qsizetype kMaxCursorChars = 64;
    static constexpr int kMaxWindowCount = 128;
    static constexpr int kMaxDockCount = 32;
    static constexpr double kMaxCoordinateAbs = 100000.0;
    static constexpr double kMaxDimension = 50000.0;
    static constexpr int kMaxStackingOrder = 100000;
    static constexpr double kMaxCursorAbs = 1000000.0;
    static constexpr qsizetype kMaxResourceClassChars = 128;
    static constexpr qsizetype kMaxWindowIdChars = 128;
    static constexpr qsizetype kMaxPresetNameChars = 64;
    // The KWin bridge sends a keepalive forceResync every 30 s; 90 s (three missed
    // keepalives) is treated as a disconnected/stale bridge.
    static constexpr int kBridgeHeartbeatTimeoutMs = 90000;

    explicit DBusBridge(QObject *parent = nullptr);

    bool registerService();
    bool hasKWinBridgeTraffic() const { return m_hasTraffic; }
    qint64 msSinceLastTraffic() const
    {
        return m_lastTrafficTimer.isValid() ? m_lastTrafficTimer.elapsed() : -1;
    }
    // Test/tuning seam for the heartbeat timer (defaults to kBridgeHeartbeatTimeoutMs).
    void setBridgeHeartbeatTimeoutMs(int ms);
    void setTelemetryProvider(std::function<QString()> provider);
    void setDiagnosticsProvider(std::function<QString()> provider);
    // Optional synchronous preset applier (used by AppController so the D-Bus
    // applyPreset method can report validation errors back to CLI callers).
    void setPresetHandler(std::function<QString(const QString &)> handler);

    // Call at the start of your render/physics tick to consume the newest D-Bus packet immediately
    void flushPendingUpdates();

public Q_SLOTS:
    void updateCursorPos(const QString &coords);
    // Legacy/deprecated: the in-tree KWin bridge uses updateWindowsCompact(); this
    // JSON entry point is retained unchanged for backwards compatibility and external callers.
    void updateWindowsJson(const QString &json);
    void updateWindowsCompact(const QString &payload);
    void updateDocksJson(const QString &json);
    void updateActiveWindowRect(const QString &resourceClass, bool isFullScreen,
                                int x, int y, int width, int height);

    void togglePause();
    void setPaused(bool paused);
    void clearSnow();
    void triggerReindeer();
    void triggerSleigh();
    void triggerGust();
    void toggleSnowballArm();
    void setSnowballArmed(bool armed);
    QString dumpTelemetrySnapshot();
    QString dumpDiagnostics();
    // Returns an empty string on success or a human-readable error message.
    QString applyPreset(const QString &name);
    void openSettings();
    void quit();

Q_SIGNALS:
    void cursorMoved(const QPointF &globalPos);
    void windowsChanged(const QVector<WindowSurfaceInfo> &windows);
    void docksChanged(const QVector<QRectF> &docks);
    void activeWindowRectChanged(const QString &resourceClass, bool isFullScreen, const QRectF &rect);
    void fullscreenWindowsChanged(const QVector<QRectF> &rects);
    void bridgeConnectedChanged(bool connected);
    void togglePauseRequested();
    void setPausedRequested(bool paused);
    void clearSnowRequested();
    void triggerReindeerRequested();
    void triggerGustRequested();
    void snowballArmToggleRequested();
    void snowballArmedSetRequested(bool armed);
    void presetRequested(const QString &name);
    void openSettingsRequested();
    void quitRequested();

private:
    void markTrafficReceived();
    void onBridgeHeartbeatTimeout();
    void warnRateLimited(const QString &message);
    void scheduleFlush();
    void flushCursor();
    void flushWindows();
    void flushDocks();
    void commitWindows(QVector<WindowSurfaceInfo> &&windows);

    struct PendingWindowsUpdate {
        QVector<WindowSurfaceInfo> windows;
        QVector<QRectF> fullscreenRects;
    };

    bool m_hasTraffic = false;
    QTimer m_flushTimer;
    QTimer m_heartbeatTimer;
    int m_bridgeHeartbeatTimeoutMs = kBridgeHeartbeatTimeoutMs;
    QElapsedTimer m_lastTrafficTimer;
    QElapsedTimer m_limitWarnTimer;

    std::optional<QPointF> m_pendingCursorPos;
    std::optional<PendingWindowsUpdate> m_pendingWindows;
    std::optional<QVector<QRectF>> m_pendingDocks;

    std::optional<QPointF> m_lastCursorPos;
    QVector<WindowSurfaceInfo> m_lastWindows;
    QVector<QRectF> m_lastDocks;
    QVector<QRectF> m_lastFullscreenRects;
    QHash<QString, QRectF> m_prevWindowRects;

    QString m_lastActiveClass;
    bool m_lastActiveFullScreen = false;
    QRectF m_lastActiveRect;
    bool m_hasLastActive = false;
    std::function<QString()> m_telemetryProvider;
    std::function<QString()> m_diagnosticsProvider;
    std::function<QString(const QString &)> m_presetHandler;
};
