#pragma once

#include <cstddef>

// Snowball gameplay simulation logic. Deliberately free of rendering/Qt GUI
// dependencies so the ballistic arc, crater carving and arm/input state machine
// can be unit tested headlessly.
struct Snowball {
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float radius = 12.0f;
    float rotation = 0.0f;
    float spin = 0.0f;
    float age = 0.0f;
    float spriteIndex = 0.0f;
};

struct SnowballLaunch {
    bool valid = false;
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float radius = 12.0f;
};

struct SnowballCraterResult {
    float massRemoved = 0.0f;
    float centerRemoved = 0.0f;
};

struct SnowballGestureConfig {
    bool enabled = false;
    float snowballScale = 1.0f;
    float throwSpeed = 1.0f;
    float cooldownMs = 400.0f;
    float armTimeoutSec = 10.0f;
};

namespace SnowballPhysics {

constexpr float kGravity = 900.0f;
constexpr float kWindCoupling = 0.85f;
constexpr float kSlingshotSpeedPerPixel = 5.0f;
constexpr float kClickLaunchSpeed = 1200.0f;
constexpr float kClickDragThresholdPx = 8.0f;
constexpr float kBaseRadiusPx = 12.0f;
constexpr float kMaxLaunchSpeed = 3200.0f;
constexpr std::size_t kMaxSnowballs = 32;

struct SnowballVec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct SnowballPreviewPoint {
    float x = 0.0f;
    float y = 0.0f;
    float radius = 0.0f;
};

// Clamps the velocity magnitude to kMaxLaunchSpeed without changing its direction.
void clampLaunchSpeed(float &vx, float &vy);

// Drag-slingshot launch velocity: drag vector * kSlingshotSpeedPerPixel * throwSpeed,
// clamped to kMaxLaunchSpeed. Shared by the arm controller and the trajectory preview.
SnowballVec2 slingshotVelocity(float dragX, float dragY, float throwSpeed);

// Ideal wind-free ballistic position at time t (seconds) under kGravity.
SnowballVec2 ballisticPoint(float startX, float startY, float vx, float vy, float t);

// Semi-implicit ballistic step with wind drag toward the local wind velocity.
void integrate(Snowball &ball, float dt, float windX);

// Trajectory preview sampled through the same wind-coupled integrator as live throws
// (SnowballPhysics::integrate), carrying the snowball radius alongside each sample so the
// catcher preview matches the real launch arc and size. windX is the local wind velocity
// passed to integrate (px/s), radius is the launch radius in px. Writes up to sampleCount
// points spaced sampleIntervalSec apart (defaults to 42 ms when non-positive) and returns
// the number written (0 on invalid input).
int simulatePreviewArc(float startX,
                       float startY,
                       float vx,
                       float vy,
                       float radius,
                       float windX,
                       int sampleCount,
                       float sampleIntervalSec,
                       SnowballPreviewPoint *outPoints);

// Carves a bowl-shaped crater centred on centerBin and returns the exact mass
// (height-sum) removed. The caller owns that mass and must move it somewhere
// else (knocked-off clumps / deposits) to keep total mass conserved.
SnowballCraterResult carveCrater(float *heights,
                                 const float *visibility,
                                 int binCount,
                                 int centerBin,
                                 int radiusBins,
                                 float depthFactor);

} // namespace SnowballPhysics

// Headless-testable arming state machine + slingshot gesture recognition.
// The overlay's SnowballCatcherWindow is only allowed to accept pointer events
// while acceptsInput() is true (armed && enabled); all pointer methods return
// false without mutating gesture state when not accepting input.
class SnowballArmController
{
public:
    void setConfig(const SnowballGestureConfig &config);
    const SnowballGestureConfig &config() const { return m_config; }

    // Test seam
    bool isEnabled() const { return m_config.enabled; }
    bool isArmed() const { return m_armed; }
    bool acceptsInput() const { return m_armed && m_config.enabled; }

    bool arm();
    bool disarm();

    // Advances the auto-disarm timeout and throw cooldown. Call with real
    // elapsed seconds at runtime; tests drive it with synthetic dt.
    void update(float dt);

    bool pointerPress(float x, float y, float viewWidth, float viewHeight);
    bool pointerMove(float x, float y);
    bool pointerRelease(float x, float y, SnowballLaunch *outLaunch = nullptr);
    // Cancels an in-progress drag without launching (button released outside, focus lost,
    // window hidden/recreated, or a non-left release while pressed). Keeps armed state.
    void pointerCancel();
    bool rightClick();

    // Test seam
    bool isPressed() const { return m_pressed; }
    // Test seam
    float cooldownRemaining() const { return m_cooldownRemaining; }
    // Test seam
    float timeUntilAutoDisarm() const;
    // Test seam
    int launchCount() const { return m_launchCount; }

private:
    SnowballGestureConfig m_config;
    bool m_armed = false;
    bool m_pressed = false;
    float m_pressX = 0.0f;
    float m_pressY = 0.0f;
    float m_viewWidth = 1.0f;
    float m_viewHeight = 1.0f;
    float m_armedElapsed = 0.0f;
    float m_cooldownRemaining = 0.0f;
    int m_launchCount = 0;
};
