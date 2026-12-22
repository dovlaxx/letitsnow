#include "Snowball.h"

#include "ConfigLimits.h"

#include <algorithm>
#include <cmath>

namespace {

float clampf(float value, float lo, float hi)
{
    return std::max(lo, std::min(hi, value));
}

} // namespace

namespace SnowballPhysics {

void clampLaunchSpeed(float &vx, float &vy)
{
    const float speed = std::hypot(vx, vy);
    if (speed > kMaxLaunchSpeed) {
        const float k = kMaxLaunchSpeed / speed;
        vx *= k;
        vy *= k;
    }
}

SnowballVec2 slingshotVelocity(float dragX, float dragY, float throwSpeed)
{
    const float scale = kSlingshotSpeedPerPixel * throwSpeed;
    float vx = dragX * scale;
    float vy = dragY * scale;
    clampLaunchSpeed(vx, vy);
    return {vx, vy};
}

SnowballVec2 ballisticPoint(float startX, float startY, float vx, float vy, float t)
{
    return {startX + vx * t, startY + vy * t + 0.5f * kGravity * t * t};
}

void integrate(Snowball &ball, float dt, float windX)
{
    if (dt <= 0.0f) {
        return;
    }
    dt = std::min(dt, 0.1f);
    // Wind acts as a light horizontal push on the snowball; vertical motion is
    // pure ballistic gravity.
    ball.vx += windX * kWindCoupling * dt;
    ball.vy += kGravity * dt;
    ball.x += ball.vx * dt;
    ball.y += ball.vy * dt;
    ball.rotation += ball.spin * dt;
    ball.age += dt;
}

int simulatePreviewArc(float startX,
                       float startY,
                       float vx,
                       float vy,
                       float radius,
                       float windX,
                       int sampleCount,
                       float sampleIntervalSec,
                       SnowballPreviewPoint *outPoints)
{
    if (!outPoints || sampleCount <= 0) {
        return 0;
    }
    if (!std::isfinite(startX) || !std::isfinite(startY) || !std::isfinite(vx) ||
        !std::isfinite(vy) || !std::isfinite(radius) || !std::isfinite(windX)) {
        return 0;
    }
    if (!std::isfinite(sampleIntervalSec) || sampleIntervalSec <= 0.0f) {
        sampleIntervalSec = 0.042f;
    }
    sampleCount = std::min(sampleCount, 64);

    Snowball ball;
    ball.x = startX;
    ball.y = startY;
    ball.vx = vx;
    ball.vy = vy;
    ball.radius = radius;

    constexpr float kPreviewSubstepSec = 1.0f / 240.0f;
    float simulatedSec = 0.0f;
    int written = 0;
    for (int i = 0; i < sampleCount; ++i) {
        const float targetSec = static_cast<float>(i + 1) * sampleIntervalSec;
        while (simulatedSec < targetSec - 1e-6f) {
            const float step = std::min(kPreviewSubstepSec, targetSec - simulatedSec);
            integrate(ball, step, windX);
            simulatedSec += step;
        }
        outPoints[written++] = SnowballPreviewPoint{ball.x, ball.y, ball.radius};
    }
    return written;
}

SnowballCraterResult carveCrater(float *heights,
                                 const float *visibility,
                                 int binCount,
                                 int centerBin,
                                 int radiusBins,
                                 float depthFactor)
{
    SnowballCraterResult result;
    if (!heights || binCount <= 0 || radiusBins <= 0) {
        return result;
    }
    centerBin = std::clamp(centerBin, 0, binCount - 1);
    depthFactor = clampf(depthFactor, 0.0f, 1.0f);
    if (depthFactor <= 0.0f) {
        return result;
    }
    const int lo = std::max(0, centerBin - radiusBins);
    const int hi = std::min(binCount - 1, centerBin + radiusBins);
    const float denom = static_cast<float>(radiusBins + 1);
    for (int b = lo; b <= hi; ++b) {
        if (visibility && visibility[b] < 0.5f) {
            continue;
        }
        const float h = heights[b];
        if (h <= 0.0f) {
            continue;
        }
        const float d = static_cast<float>(std::abs(b - centerBin)) / denom;
        const float bowl = std::max(0.0f, 1.0f - d * d);
        const float targetRemove = h * depthFactor * bowl;
        const float newH = std::max(0.0f, h - targetRemove);
        const float removed = h - newH;
        if (removed <= 0.0f) {
            continue;
        }
        heights[b] = newH;
        result.massRemoved += removed;
        if (b == centerBin) {
            result.centerRemoved = removed;
        }
    }
    return result;
}

} // namespace SnowballPhysics

void SnowballArmController::setConfig(const SnowballGestureConfig &config)
{
    m_config = config;
    m_config.snowballScale = clampf(m_config.snowballScale, config_limits::kSnowballScaleMin,
                                    config_limits::kSnowballScaleMax);
    m_config.throwSpeed = clampf(m_config.throwSpeed, config_limits::kSnowballThrowSpeedMin,
                                 config_limits::kSnowballThrowSpeedMax);
    m_config.cooldownMs = clampf(m_config.cooldownMs,
                                 static_cast<float>(config_limits::kSnowballCooldownMsMin),
                                 static_cast<float>(config_limits::kSnowballCooldownMsMax));
    m_config.armTimeoutSec =
        clampf(m_config.armTimeoutSec,
               static_cast<float>(config_limits::kSnowballArmTimeoutSecMin),
               static_cast<float>(config_limits::kSnowballArmTimeoutSecMax));
    if (!m_config.enabled) {
        disarm();
    }
}

bool SnowballArmController::arm()
{
    if (!m_config.enabled) {
        disarm();
        return false;
    }
    m_armed = true;
    m_armedElapsed = 0.0f;
    m_pressed = false;
    return true;
}

bool SnowballArmController::disarm()
{
    const bool wasArmed = m_armed;
    m_armed = false;
    m_pressed = false;
    m_armedElapsed = 0.0f;
    return wasArmed;
}

void SnowballArmController::update(float dt)
{
    if (dt <= 0.0f) {
        return;
    }
    if (m_cooldownRemaining > 0.0f) {
        m_cooldownRemaining = std::max(0.0f, m_cooldownRemaining - dt);
    }
    if (!m_armed) {
        return;
    }
    m_armedElapsed += dt;
    if (m_armedElapsed >= m_config.armTimeoutSec - 1e-5f) {
        disarm();
    }
}

bool SnowballArmController::pointerPress(float x, float y, float viewWidth, float viewHeight)
{
    if (!acceptsInput()) {
        return false;
    }
    m_pressX = x;
    m_pressY = y;
    m_viewWidth = std::max(1.0f, viewWidth);
    m_viewHeight = std::max(1.0f, viewHeight);
    m_pressed = true;
    return true;
}

bool SnowballArmController::pointerMove(float /*x*/, float /*y*/)
{
    if (!acceptsInput() || !m_pressed) {
        return false;
    }
    return true;
}

bool SnowballArmController::pointerRelease(float x, float y, SnowballLaunch *outLaunch)
{
    if (outLaunch) {
        *outLaunch = SnowballLaunch{};
    }
    if (!acceptsInput() || !m_pressed) {
        return false;
    }
    m_pressed = false;
    if (m_cooldownRemaining > 0.0f) {
        return false;
    }

    const float dragX = x - m_pressX;
    const float dragY = y - m_pressY;
    const float dragLen = std::hypot(dragX, dragY);
    const float radius = SnowballPhysics::kBaseRadiusPx * m_config.snowballScale;
    float originX = m_pressX;
    float originY = m_pressY;
    float vx = 0.0f;
    float vy = 0.0f;

    if (dragLen < SnowballPhysics::kClickDragThresholdPx) {
        // Short click: launch upward from bottom-centre toward the cursor.
        originX = m_viewWidth * 0.5f;
        originY = m_viewHeight - radius - 2.0f;
        float dirX = x - originX;
        float dirY = y - originY;
        if (dirY >= -1.0f) {
            dirY = -1.0f;
        }
        const float dirLen = std::hypot(dirX, dirY);
        if (dirLen < 1e-4f) {
            dirX = 0.0f;
            dirY = -1.0f;
        } else {
            dirX /= dirLen;
            dirY /= dirLen;
        }
        const float speed = SnowballPhysics::kClickLaunchSpeed * m_config.throwSpeed;
        vx = dirX * speed;
        vy = dirY * speed;
        SnowballPhysics::clampLaunchSpeed(vx, vy);
    } else {
        // Drag slingshot: launch from the press point with the drag vector
        // scaled by snowballThrowSpeed.
        const SnowballPhysics::SnowballVec2 velocity =
            SnowballPhysics::slingshotVelocity(dragX, dragY, m_config.throwSpeed);
        vx = velocity.x;
        vy = velocity.y;
    }

    m_cooldownRemaining = m_config.cooldownMs / 1000.0f;
    ++m_launchCount;
    if (outLaunch) {
        outLaunch->valid = true;
        outLaunch->x = originX;
        outLaunch->y = originY;
        outLaunch->vx = vx;
        outLaunch->vy = vy;
        outLaunch->radius = radius;
    }
    return true;
}

void SnowballArmController::pointerCancel()
{
    m_pressed = false;
}

bool SnowballArmController::rightClick()
{
    if (!acceptsInput()) {
        return false;
    }
    disarm();
    return true;
}

float SnowballArmController::timeUntilAutoDisarm() const
{
    if (!m_armed) {
        return 0.0f;
    }
    return std::max(0.0f, m_config.armTimeoutSec - m_armedElapsed);
}
