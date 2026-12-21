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

struct IdleMonitor::WaylandRegistryData {
    explicit WaylandRegistryData(IdleMonitor *monitor)
        : owner(monitor)
    {
    }

    IdleMonitor *owner = nullptr;
    uint32_t notifierName = 0;
    uint32_t fallbackSeatName = 0;
    uint32_t qtSeatName = 0;
    bool hasNotifierName = false;
    bool hasFallbackSeatName = false;
    bool hasQtSeatName = false;
};

#if LINUX_SNOW_HAS_WAYLAND_IDLE

void IdleMonitor::onRegistryGlobal(void *data,
                                   wl_registry *registry,
                                   uint32_t name,
                                   const char *interface,
                                   uint32_t version)
{
    auto *ctx = static_cast<WaylandRegistryData *>(data);
    if (!ctx || !ctx->owner || !registry || !interface) {
        return;
    }
    IdleMonitor *self = ctx->owner;
    if (!self->m_notifier && !ctx->hasNotifierName &&
        std::strcmp(interface, ext_idle_notifier_v1_interface.name) == 0) {
        self->m_notifier = static_cast<ext_idle_notifier_v1 *>(
            wl_registry_bind(registry, name, &ext_idle_notifier_v1_interface,
                             std::min(version, 1u)));
        if (self->m_notifier) {
            ctx->notifierName = name;
            ctx->hasNotifierName = true;
        }
    } else if (std::strcmp(interface, wl_seat_interface.name) == 0) {
        if (!self->m_seat && !self->m_ownsFallbackSeat) {
            self->m_seat = static_cast<wl_seat *>(
                wl_registry_bind(registry, name, &wl_seat_interface, std::min(version, 1u)));
            if (self->m_seat) {
                self->m_ownsFallbackSeat = true;
                ctx->fallbackSeatName = name;
                ctx->hasFallbackSeatName = true;
            }
        } else if (self->m_seat && !self->m_ownsFallbackSeat && !ctx->hasQtSeatName) {
            // Seat provided by Qt/Wayland: record its global name so
            // global_remove can invalidate our pointer without destroying it.
            ctx->qtSeatName = name;
            ctx->hasQtSeatName = true;
        }
    }
}

void IdleMonitor::onRegistryGlobalRemove(void *data, wl_registry *registry, uint32_t name)
{
    (void)registry;
    auto *ctx = static_cast<WaylandRegistryData *>(data);
    if (!ctx || !ctx->owner) {
        return;
    }
    IdleMonitor *self = ctx->owner;
    if (ctx->hasNotifierName && name == ctx->notifierName) {
        self->destroyWaylandNotification();
        if (self->m_notifier) {
            ext_idle_notifier_v1_destroy(self->m_notifier);
            self->m_notifier = nullptr;
        }
        ctx->hasNotifierName = false;
        ctx->notifierName = 0;
        self->m_usingWayland = false;
    }
    const bool isFallbackSeat = ctx->hasFallbackSeatName && name == ctx->fallbackSeatName;
    const bool isQtSeat = ctx->hasQtSeatName && name == ctx->qtSeatName;
    if (isFallbackSeat || isQtSeat) {
        self->destroyWaylandNotification();
        if (isFallbackSeat) {
            if (self->m_seat && self->m_ownsFallbackSeat) {
                wl_seat_destroy(self->m_seat);
            }
            self->m_ownsFallbackSeat = false;
            ctx->hasFallbackSeatName = false;
            ctx->fallbackSeatName = 0;
        } else {
            // Qt owns its wl_seat proxy; never destroy it here.
            ctx->hasQtSeatName = false;
            ctx->qtSeatName = 0;
        }
        self->m_seat = nullptr;
        self->m_usingWayland = false;
    }
}

#else

void IdleMonitor::onRegistryGlobal(void *, wl_registry *, uint32_t, const char *, uint32_t)
{
}

void IdleMonitor::onRegistryGlobalRemove(void *, wl_registry *, uint32_t)
{
}

#endif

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
    m_ownsFallbackSeat = false;
    if (!m_display) {
        return;
    }
    m_registry = wl_display_get_registry(m_display);
    if (!m_registry) {
        return;
    }
    if (!m_registryData) {
        m_registryData = new WaylandRegistryData(this);
    }
    static const wl_registry_listener kRegistryListener = {
        &IdleMonitor::onRegistryGlobal,
        &IdleMonitor::onRegistryGlobalRemove,
    };
    wl_registry_add_listener(m_registry, &kRegistryListener, m_registryData);
    wl_display_roundtrip(m_display);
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
    if (m_ownsFallbackSeat && m_seat) {
        // Only destroy the fallback seat bound by this class; a seat owned by Qt
        // must never be destroyed here.
        wl_seat_destroy(m_seat);
    }
    m_seat = nullptr;
    m_ownsFallbackSeat = false;
    if (m_registry) {
        // Detach our callback data before destroying the registry proxy so no
        // later callback can observe a dangling pointer. Older libwayland
        // versions expose no wl_proxy_remove_listener; destroying the proxy
        // releases the listener table.
        if (m_registryData) {
            m_registryData->owner = nullptr;
        }
        wl_registry_destroy(m_registry);
        m_registry = nullptr;
    }
    delete m_registryData;
    m_registryData = nullptr;
    m_display = nullptr;
    m_usingWayland = false;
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
