#include "IdleMonitor.h"

#include <QGuiApplication>
#include <algorithm>

#if LINUX_SNOW_HAS_WAYLAND_IDLE
#include <wayland-client.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include "wayland-ext-idle-notify-v1-client-protocol.h"
#pragma GCC diagnostic pop
#include <cstring>
#endif

namespace {

#if LINUX_SNOW_HAS_WAYLAND_IDLE
struct IdleRegistryData {
    ext_idle_notifier_v1 **notifierOut = nullptr;
    wl_seat **fallbackSeatOut = nullptr;
};

void onRegistryGlobal(void *data,
                      wl_registry *registry,
                      uint32_t name,
                      const char *interface,
                      uint32_t version)
{
    auto *ctx = static_cast<IdleRegistryData *>(data);
    if (!ctx || !interface) {
        return;
    }
    if (ctx->notifierOut && !*ctx->notifierOut &&
        std::strcmp(interface, ext_idle_notifier_v1_interface.name) == 0) {
        *ctx->notifierOut = static_cast<ext_idle_notifier_v1 *>(
            wl_registry_bind(registry, name, &ext_idle_notifier_v1_interface, std::min(version, 1u)));
    } else if (ctx->fallbackSeatOut && !*ctx->fallbackSeatOut &&
               std::strcmp(interface, wl_seat_interface.name) == 0) {
        *ctx->fallbackSeatOut = static_cast<wl_seat *>(
            wl_registry_bind(registry, name, &wl_seat_interface, std::min(version, 1u)));
    }
}

void onRegistryGlobalRemove(void *, wl_registry *, uint32_t)
{
}

const wl_registry_listener kRegistryListener = {
    onRegistryGlobal,
    onRegistryGlobalRemove,
};
#endif

} // namespace

IdleMonitor::IdleMonitor(QObject *parent)
    : QObject(parent)
{
    m_fallbackTimer.setSingleShot(true);
    connect(&m_fallbackTimer, &QTimer::timeout, this, [this]() {
        if (!m_enabled || m_usingWayland) {
            return;
        }
        const qint64 timeoutMs = static_cast<qint64>(m_timeoutSec) * 1000LL;
        const qint64 elapsedMs = m_activityTimer.isValid() ? m_activityTimer.elapsed() : 0LL;
        if (elapsedMs >= timeoutMs) {
            setIdle(true);
        } else {
            m_fallbackTimer.start(static_cast<int>(std::max<qint64>(500, timeoutMs - elapsedMs)));
        }
    });
}

IdleMonitor::~IdleMonitor()
{
    destroyWaylandObjects();
}

void IdleMonitor::setIdle(bool idle)
{
    if (m_idle == idle) {
        return;
    }
    m_idle = idle;
    Q_EMIT idleChanged(m_idle);
}

void IdleMonitor::ensureWaylandNotifier()
{
#if LINUX_SNOW_HAS_WAYLAND_IDLE
    if (m_waylandChecked) {
        return;
    }
    m_waylandChecked = true;
    auto *waylandApp = qGuiApp ? qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() : nullptr;
    if (!waylandApp) {
        return;
    }
    m_display = waylandApp->display();
    m_seat = waylandApp->seat();
    if (!m_display) {
        return;
    }
    m_registry = wl_display_get_registry(m_display);
    if (!m_registry) {
        return;
    }
    wl_seat *boundSeat = nullptr;
    IdleRegistryData regData{&m_notifier, m_seat ? nullptr : &boundSeat};
    wl_registry_add_listener(m_registry, &kRegistryListener, &regData);
    wl_display_roundtrip(m_display);
    if (!m_seat && boundSeat) {
        m_seat = boundSeat;
    }
    m_usingWayland = (m_notifier != nullptr && m_seat != nullptr);
#else
    m_waylandChecked = true;
    m_usingWayland = false;
#endif
}

void IdleMonitor::destroyWaylandNotification()
{
#if LINUX_SNOW_HAS_WAYLAND_IDLE
    if (m_notification) {
        ext_idle_notification_v1_destroy(m_notification);
        m_notification = nullptr;
        if (m_display) {
            wl_display_flush(m_display);
        }
    }
#endif
}

void IdleMonitor::destroyWaylandObjects()
{
#if LINUX_SNOW_HAS_WAYLAND_IDLE
    destroyWaylandNotification();
    if (m_notifier) {
        ext_idle_notifier_v1_destroy(m_notifier);
        m_notifier = nullptr;
    }
    if (m_registry) {
        wl_registry_destroy(m_registry);
        m_registry = nullptr;
    }
    m_seat = nullptr;
    m_display = nullptr;
#endif
}

void IdleMonitor::recreateWaylandNotification()
{
#if LINUX_SNOW_HAS_WAYLAND_IDLE
    destroyWaylandNotification();
    if (!m_usingWayland || !m_notifier || !m_seat || !m_enabled) {
        return;
    }
    static const ext_idle_notification_v1_listener kNotifyListener = {
        [](void *data, ext_idle_notification_v1 *) {
            static_cast<IdleMonitor *>(data)->setIdle(true);
        },
        [](void *data, ext_idle_notification_v1 *) {
            static_cast<IdleMonitor *>(data)->setIdle(false);
        },
    };
    const uint32_t timeoutMs = static_cast<uint32_t>(std::clamp(m_timeoutSec, 30, 900)) * 1000u;
    m_notification = ext_idle_notifier_v1_get_idle_notification(m_notifier, timeoutMs, m_seat);
    if (m_notification) {
        ext_idle_notification_v1_add_listener(m_notification, &kNotifyListener, this);
        if (m_display) {
            wl_display_flush(m_display);
        }
    } else {
        m_usingWayland = false;
    }
#endif
}

void IdleMonitor::armFallbackTimer()
{
    m_activityTimer.restart();
    m_fallbackTimer.start(std::clamp(m_timeoutSec, 30, 900) * 1000);
}

void IdleMonitor::configure(bool enabled, int timeoutSec)
{
    const int clampedSec = std::clamp(timeoutSec, 30, 900);
    const bool changed = (m_enabled != enabled || m_timeoutSec != clampedSec);
    m_enabled = enabled;
    m_timeoutSec = clampedSec;

    if (!m_enabled) {
        m_fallbackTimer.stop();
        destroyWaylandNotification();
        setIdle(false);
        return;
    }

    ensureWaylandNotifier();
    if (m_usingWayland) {
        m_fallbackTimer.stop();
        if (changed || !m_notification) {
            setIdle(false);
            recreateWaylandNotification();
        }
    } else if (changed || !m_fallbackTimer.isActive()) {
        setIdle(false);
        armFallbackTimer();
    }
}

void IdleMonitor::reportActivity()
{
    if (!m_enabled || m_usingWayland) {
        return;
    }
    m_activityTimer.restart();
    if (m_idle) {
        setIdle(false);
        m_fallbackTimer.start(m_timeoutSec * 1000);
    }
}
