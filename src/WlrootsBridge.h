#pragma once

#include "DBusBridge.h"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QSocketNotifier>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QVector>
#include <memory>

class WlrootsBridge : public QObject
{
    Q_OBJECT

public:
    enum class Backend {
        None,
        Hyprland,
        Sway,
    };

    // Poll cadence and failure handling. After kMaxConsecutiveFailures failed
    // poll cycles the bridge reports disconnected and backs off polling.
    static constexpr int kHyprlandPollIntervalMs = 16;
    static constexpr int kSwayPollIntervalMs = 32;
    static constexpr int kMaxConsecutiveFailures = 10;
    static constexpr int kDisconnectedBackoffMs = 1000;

    explicit WlrootsBridge(QObject *parent = nullptr);
    ~WlrootsBridge() override;

    bool start();
    bool isConnected() const { return m_connected; }
    QString backendName() const;

    // Stops/resumes compositor polling (e.g. while the snow overlay is paused).
    void setSuspended(bool suspended);
    bool isSuspended() const { return m_suspended; }
    int consecutiveFailures() const { return m_consecutiveFailures; }

    // Pure protocol helpers, exposed for unit tests.
    static QByteArray buildSwayIpcRequest(uint32_t msgType, const QByteArray &payload = {});
    static bool parseSwayIpcReplyHeader(const QByteArray &header,
                                        uint32_t expectedMsgType,
                                        uint32_t *outPayloadLen = nullptr);

    static QVector<WindowSurfaceInfo> parseHyprlandClientsJson(
        const QByteArray &json,
        const QHash<QString, QRectF> *prevRects = nullptr,
        QString *outActiveClass = nullptr,
        bool *outActiveFullScreen = nullptr,
        QRectF *outActiveRect = nullptr,
        bool *outValid = nullptr);
    static QVector<QRectF> parseHyprlandLayersJson(const QByteArray &json,
                                                   bool *outValid = nullptr);
    static bool parseHyprlandCursorText(const QByteArray &text, QPointF &outPos);
    static QVector<WindowSurfaceInfo> parseSwayTreeJson(
        const QByteArray &json,
        QVector<QRectF> *outDocks = nullptr,
        QString *outActiveClass = nullptr,
        bool *outActiveFullScreen = nullptr,
        QRectF *outActiveRect = nullptr,
        bool *outValid = nullptr);

Q_SIGNALS:
    void cursorMoved(const QPointF &globalPos);
    void windowsChanged(const QVector<WindowSurfaceInfo> &windows);
    void docksChanged(const QVector<QRectF> &docks);
    void activeWindowRectChanged(const QString &resourceClass, bool isFullScreen, const QRectF &rect);
    void bridgeConnectedChanged(bool connected);

private Q_SLOTS:
    void onEventSocketActivated();
    void pollCompositorState();

private:
    bool initHyprland();
    bool initSway();
    void pollHyprland();
    void pollSway();
    void handleHyprlandResult(quint64 generation,
                              bool queryOk,
                              const QByteArray &cursorRaw,
                              const QByteArray &clientsRaw,
                              const QByteArray &layersRaw,
                              bool fullPoll);
    void handleSwayResult(quint64 generation, bool queryOk, const QByteArray &treeRaw);
    void handlePollSuccess();
    void handlePollFailure();
    void scheduleNextPoll(int delayMs);
    void refreshEndpointPaths();
    void ensureEventSocket();
    void closeEventSocket();
    void startWorkerThread();
    void stopWorkerThread();
    int pollIntervalMs() const;

    void applyWindows(QVector<WindowSurfaceInfo> &&windows);
    void applyDocks(QVector<QRectF> &&docks);
    void applyActiveWindow(const QString &cls, bool fs, const QRectF &rect);

    Backend m_backend = Backend::None;
    bool m_connected = false;
    bool m_suspended = false;
    bool m_started = false;

    QString m_hyprCmdSocketPath;
    QString m_hyprEventSocketPath;
    QString m_swaySocketPath;
    quint64 m_hyprCmdInode = 0;
    quint64 m_hyprCmdDev = 0;
    quint64 m_swayInode = 0;
    quint64 m_swayDev = 0;

    int m_eventFd = -1;
    std::unique_ptr<QSocketNotifier> m_eventNotifier;
    QTimer m_pollTimer;
    bool m_dirtyWindows = true;
    int m_ticksSinceFullPoll = 0;
    bool m_pollInFlight = false;
    quint64 m_pollGeneration = 0;
    int m_consecutiveFailures = 0;

    QThread m_workerThread;
    QObject *m_workerContext = nullptr;
    bool m_workerRunning = false;

    QHash<QString, QRectF> m_prevRects;
    QVector<WindowSurfaceInfo> m_lastWindows;
    QVector<QRectF> m_lastDocks;
    QPointF m_lastCursor{-99999.0, -99999.0};
    QString m_lastActiveClass;
    bool m_lastActiveFs = false;
    QRectF m_lastActiveRect;
    bool m_hasActive = false;
};
