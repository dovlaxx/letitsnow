#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

struct wl_display;
struct wl_registry;
struct wl_seat;
struct ext_idle_notifier_v1;
struct ext_idle_notification_v1;

class IdleMonitor : public QObject
{
    Q_OBJECT

public:
    explicit IdleMonitor(QObject *parent = nullptr);
    ~IdleMonitor() override;

    void configure(bool enabled, int timeoutSec);
    void reportActivity();

    bool isIdle() const { return m_idle; }
    bool usingWaylandProtocol() const { return m_usingWayland; }

Q_SIGNALS:
    void idleChanged(bool idle);

private:
    void setIdle(bool idle);
    void ensureWaylandNotifier();
    void recreateWaylandNotification();
    void destroyWaylandNotification();
    void destroyWaylandObjects();
    void armFallbackTimer();

    bool m_enabled = false;
    int m_timeoutSec = 120;
    bool m_idle = false;
    bool m_usingWayland = false;
    bool m_waylandChecked = false;

    wl_display *m_display = nullptr;
    wl_registry *m_registry = nullptr;
    wl_seat *m_seat = nullptr;
    ext_idle_notifier_v1 *m_notifier = nullptr;
    ext_idle_notification_v1 *m_notification = nullptr;

    QTimer m_fallbackTimer;
    QElapsedTimer m_activityTimer;
};
