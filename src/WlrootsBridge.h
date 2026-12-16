#pragma once

#include "DBusBridge.h"

#include <QHash>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QSocketNotifier>
#include <QString>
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

    explicit WlrootsBridge(QObject *parent = nullptr);
    ~WlrootsBridge() override;

    bool start();
    Backend backend() const { return m_backend; }
    bool isConnected() const { return m_connected; }
    QString backendName() const;

    static QVector<WindowSurfaceInfo> parseHyprlandClientsJson(
        const QByteArray &json,
        const QHash<QString, QRectF> *prevRects = nullptr,
        QString *outActiveClass = nullptr,
        bool *outActiveFullScreen = nullptr,
        QRectF *outActiveRect = nullptr);
    static QVector<QRectF> parseHyprlandLayersJson(const QByteArray &json);
    static bool parseHyprlandCursorText(const QByteArray &text, QPointF &outPos);
    static QVector<WindowSurfaceInfo> parseSwayTreeJson(
        const QByteArray &json,
        QVector<QRectF> *outDocks = nullptr,
        QString *outActiveClass = nullptr,
        bool *outActiveFullScreen = nullptr,
        QRectF *outActiveRect = nullptr);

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
    void applyWindows(QVector<WindowSurfaceInfo> &&windows);
    void applyDocks(QVector<QRectF> &&docks);
    void applyActiveWindow(const QString &cls, bool fs, const QRectF &rect);

    Backend m_backend = Backend::None;
    bool m_connected = false;

    QString m_hyprCmdSocketPath;
    QString m_hyprEventSocketPath;
    QString m_swaySocketPath;

    int m_eventFd = -1;
    std::unique_ptr<QSocketNotifier> m_eventNotifier;
    QTimer m_pollTimer;
    bool m_dirtyWindows = true;
    int m_ticksSinceFullPoll = 0;

    QHash<QString, QRectF> m_prevRects;
    QVector<WindowSurfaceInfo> m_lastWindows;
    QVector<QRectF> m_lastDocks;
    QPointF m_lastCursor{-99999.0, -99999.0};
    QString m_lastActiveClass;
    bool m_lastActiveFs = false;
    QRectF m_lastActiveRect;
    bool m_hasActive = false;
};
