#pragma once

#include <algorithm>
#include <cmath>

// Asymmetric frame-rate cap ramp used by the overlay's idle throttle.
//
//  * Tightening the cap (entering idle) ramps the effective FPS cap down
//    smoothly over ~kRampDownSec so the frame rate steps down gradually.
//  * Loosening the cap (user activity) snaps the cap up immediately so
//    cursor / shovel interaction stays responsive on wake-up.
//  * effectiveCapFps() returns 0 (uncapped) at or above the native refresh rate.
//
// Pure logic: no Qt dependency so it can be unit-tested in isolation.
class FpsCapRamp
{
public:
    static constexpr double kRampDownSec = 2.0;

    // Discard all state; the next update() initializes directly to its target.
    void reset()
    {
        m_initialized = false;
        m_nativeHz = 60.0;
        m_targetCapFps = 0;
        m_desiredHz = 60.0;
        m_currentHz = 60.0;
        m_rampStartHz = 60.0;
        m_rampTargetHz = 60.0;
        m_rampElapsedSec = 0.0;
        m_rampDurationSec = 0.0;
        m_ramping = false;
    }

    // Advance the ramp by dt seconds toward targetCapFps (0 = uncapped) at
    // nativeRefreshHz. Passing dt = 0 applies immediate changes (wake-up snap
    // or starting a down-ramp) without advancing time.
    int update(double dt, int targetCapFps, double nativeRefreshHz)
    {
        if (!std::isfinite(dt) || dt < 0.0) {
            dt = 0.0;
        }
        if (!std::isfinite(nativeRefreshHz) || nativeRefreshHz <= 0.0) {
            nativeRefreshHz = 60.0;
        }
        const int cap = std::max(0, targetCapFps);
        const double desiredHz = (cap <= 0)
                                     ? nativeRefreshHz
                                     : std::min(static_cast<double>(cap), nativeRefreshHz);

        if (!m_initialized) {
            m_initialized = true;
            m_nativeHz = nativeRefreshHz;
            m_targetCapFps = cap;
            m_desiredHz = desiredHz;
            m_currentHz = desiredHz;
            m_rampStartHz = desiredHz;
            m_rampTargetHz = desiredHz;
            m_rampElapsedSec = kRampDownSec;
            m_rampDurationSec = kRampDownSec;
            m_ramping = false;
            return effectiveCapFps();
        }

        const bool targetChanged = (cap != m_targetCapFps) ||
                                   (std::abs(desiredHz - m_desiredHz) > 1e-6);
        m_nativeHz = nativeRefreshHz;
        m_targetCapFps = cap;

        if (desiredHz >= nativeRefreshHz - 1e-6) {
            // Uncapped target (or cap at/above native): snap to native immediately.
            m_desiredHz = desiredHz;
            m_currentHz = nativeRefreshHz;
            m_rampStartHz = m_currentHz;
            m_rampTargetHz = desiredHz;
            m_rampElapsedSec = kRampDownSec;
            m_rampDurationSec = kRampDownSec;
            m_ramping = false;
            return effectiveCapFps();
        }

        if (desiredHz > m_currentHz + 1e-6) {
            // Loosening the cap (wake-up): snap up immediately.
            m_desiredHz = desiredHz;
            m_currentHz = desiredHz;
            m_rampStartHz = desiredHz;
            m_rampTargetHz = desiredHz;
            m_rampElapsedSec = kRampDownSec;
            m_rampDurationSec = kRampDownSec;
            m_ramping = false;
            return effectiveCapFps();
        }

        if (desiredHz < m_currentHz - 1e-6) {
            // Tightening the cap (entering idle): ramp down smoothly.
            if (!m_ramping || targetChanged ||
                std::abs(desiredHz - m_rampTargetHz) > 1e-6) {
                m_rampStartHz = m_currentHz;
                m_rampTargetHz = desiredHz;
                m_rampElapsedSec = 0.0;
                m_rampDurationSec = kRampDownSec;
                m_ramping = true;
            }
            m_desiredHz = desiredHz;
            if (dt > 0.0) {
                m_rampElapsedSec += dt;
                if (m_rampElapsedSec >= m_rampDurationSec) {
                    m_rampElapsedSec = m_rampDurationSec;
                    m_currentHz = m_rampTargetHz;
                    m_ramping = false;
                } else {
                    const double t = m_rampElapsedSec / m_rampDurationSec;
                    m_currentHz = m_rampStartHz + (m_rampTargetHz - m_rampStartHz) * t;
                }
            }
            return effectiveCapFps();
        }

        // Already at the desired cap.
        m_desiredHz = desiredHz;
        if (m_ramping && std::abs(desiredHz - m_rampTargetHz) <= 1e-6) {
            m_currentHz = desiredHz;
            m_ramping = false;
        }
        return effectiveCapFps();
    }

    // Effective integer FPS cap, or 0 when uncapped (at/above native refresh).
    int effectiveCapFps() const
    {
        if (!m_initialized) {
            return 0;
        }
        if (m_currentHz >= m_nativeHz - 1e-6) {
            return 0;
        }
        const int rounded = static_cast<int>(std::lround(m_currentHz));
        if (rounded <= 0) {
            return 1;
        }
        if (rounded >= static_cast<int>(std::lround(m_nativeHz))) {
            return 0;
        }
        return rounded;
    }

    bool isRamping() const { return m_ramping; }
    double currentCapHz() const { return m_currentHz; }

private:
    bool m_initialized = false;
    double m_nativeHz = 60.0;
    int m_targetCapFps = 0;
    double m_desiredHz = 60.0;
    double m_currentHz = 60.0;
    double m_rampStartHz = 60.0;
    double m_rampTargetHz = 60.0;
    double m_rampElapsedSec = 0.0;
    double m_rampDurationSec = 0.0;
    bool m_ramping = false;
};
