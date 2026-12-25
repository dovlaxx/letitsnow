#pragma once

#include "Config.h"
#include "DBusBridge.h"
#include "Snowball.h"
#include "WeatherModifiers.h"

#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <array>
#include <chrono>
#include <cstdint>
#include <random>
#include <vector>

struct SnowInstanceData {
    float x;
    float y;
    float size;
    float rotation;
    float alpha;
    float softness;
    float spriteIndex;
    float depth;
};

struct GpuParticleData {
    float x, y, vx, vy;
    float baseSpeed, size, rotation, rotSpeed;
    float alpha, softness, phase, flutterFreq;
    float flutterAmp, depth, layer, spriteIndex;
};

enum class SurfaceKind : uint8_t {
    Bottom = 0,
    Window = 1,
    CursorCap = 2
};

struct ExposedSpan {
    float x1 = 0.0f;
    float x2 = 0.0f;
};

struct PendingGpuDeposit {
    int row = 0; // Home surface row (0 = bottom taskbar)
    int bin = 0;
    uint32_t fixedAmount = 0;
};

struct SnowClump {
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float size = 6.0f;
    float rotation = 0.0f;
    float spin = 0.0f;
    float mass = 0.0f; // Snow height-sum units (px per 2 px bin row), conserved on landing
    int sourceSurface = -1;
    float spriteIndex = 0.0f;
};

struct GpuSlideEvent {
    int surfaceIdx = 0;
    int bin = 0;
    float mass = 0.0f;
};

// Coarse local-X bucket for parked window slide-off overflow. Mirrored by the
// CPU/GPU slide buffering path in SnowSimulation.
inline constexpr int kSlideBucketBins = 32;

struct SlideOverflowBucket {
    float mass = 0.0f;
    float localXMoment = 0.0f; // sum(localOffsetX * mass), relative to surf.localX
    float topH = 0.0f;
};

struct AccumSurface {
    QString id;
    SurfaceKind kind = SurfaceKind::Window;
    float localX = 0.0f;
    float localY = 0.0f;
    float prevLocalY = 0.0f;
    float bottomLocalY = 0.0f;
    float width = 0.0f;
    float unclippedLocalX = 0.0f;
    float unclippedWidth = 0.0f;
    int clipBinOffset = 0;
    int stackingOrder = 0;
    int titlebarMask = -1;
    bool hasSnow = false;
    bool bottomVisible = true;
    bool isActive = false;
    bool pendingGpuAvalanche = false;
    float pendingAvalancheVx = 0.0f;
    bool pendingGpuHeightWrite = false;
    float pendingGpuDragShedSigned = 0.0f;
    bool hasMoveTime = false;
    float lastVx = 0.0f;
    float lastVy = 0.0f;
    float lastNonZeroVx = 0.0f;
    float lastNonZeroVy = 0.0f;
    std::chrono::steady_clock::time_point lastMoveTime{};
    float shakeEnergy = 0.0f;
    float shakeCooldown = 0.0f;
    float icicleGrowth = 0.0f;
    float leftSpillAccum = 0.0f;
    float rightSpillAccum = 0.0f;
    std::array<SlideOverflowBucket, kSlideBucketBins> slideBuckets{};
    std::vector<ExposedSpan> topExposedSpans;
    std::vector<ExposedSpan> bottomExposedSpans;
    std::vector<float> heights;    // px per bin
    std::vector<float> visibility; // 0.0 (occluded) or 1.0 (exposed)
    uint32_t textureRevision = 1;  // bumped on any heights/visibility mutation
};

struct GiftDrop {
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    bool landed = false;
    float life = 0.0f;
    float maxLife = 9.0f;
    float sizeScale = 1.0f;
    int style = 0;
    int ribbonStyle = 0;
    int chuteStyle = 0;
    int chuteColor = 0;
    bool opening = false;
    float openElapsed = 0.0f;
};

struct GlobalSleighState {
    bool active = false;
    float globalX = 0.0f;
    float globalY = 0.0f;
    float rotation = 0.0f;
    float scale = 1.0f;
    bool flipX = false;
};

struct SleighFlightSpec {
    bool active = false;
    bool flipX = false;
    float elapsedAtStartSec = 0.0f;
    qint64 startTimeNs = 0;
    float durationSec = 12.0f;
    float startX = 0.0f;
    float endX = 0.0f;
    float baseY = 180.0f;
};

class SnowSimulation
{
public:
    static constexpr int kBinWidthPx = 2;
    static constexpr int kMaxSurfaces = 24;
    static constexpr size_t kMaxPendingGpuDeposits = 32;
    // Bounded window slide-off clump pool. Mirrored by the GPU slide event tail
    // (count word + 64 * 3 event words + overflow mass word) in snow_accum.comp.
    static constexpr size_t kMaxSnowClumps = 64;
    static constexpr size_t kSlideEventTailWords = 1 + kMaxSnowClumps * 3 + 1;
    static constexpr int kSlideBucketBins = ::kSlideBucketBins;
    // Internal DPI-scaled slide-off calibration: overflow/clump spawn threshold and
    // per-clump mass cap, both multiplied by clamp(windowSlideScale, 0.5, 2.0).
    static constexpr float kBaseSlideSpawnThreshold = 3.0f;
    static constexpr float kBaseMaxClumpMass = 12.0f;
    // Parallax layers accepted by window tops: layers 2 and 3 (layer 1 keeps falling through
    // to the taskbar so depth still reads). Mirrored by uWindowDepositLayerMask in snow_sim.comp.
    static constexpr uint32_t kWindowDepositLayerMask = (1u << 2) | (1u << 3);
    // Internal calibration so window-top equilibrium pile height matches the taskbar at
    // config.windowSnowBoost == 1.0 (tuned empirically with --pile-parity). This is NOT a
    // user-facing default; effective boost = kBaseWindowDepositBoost * windowSnowBoost.
    static constexpr float kBaseWindowDepositBoost = 0.72f;

    SnowSimulation();

    void resize(const QRectF &globalScreenRect);
    void applyConfig(const SnowConfig &config);
    // Power-profile density scale (clamped [0.2, 1.0]). Updates the active particle cursor in O(1)
    // without reallocating or rebuilding the particle pool.
    void setDensityScale(float scale);
    // Composed dynamic/real/adaptive weather modifiers. Density changes move the active particle
    // cursor in O(1) (pool is fixed at max size); fall/wind/gust/accumulation/decor detail are
    // applied in simulation/render paths.
    void setWeatherModifiers(const WeatherModifiers &modifiers);
    WeatherModifiers weatherModifiers() const { return m_weatherModifiers; }
    void setSpriteCount(int count);
    void setSeed(uint32_t seed);

    void setCursorGlobal(const QPointF &globalPos);
    void setWindowsGlobal(const QVector<WindowSurfaceInfo> &windows);
    void setDocksGlobal(const QVector<QRectF> &docks);
    void clearAccumulation();
    static void resampleHeights(const std::vector<float> &src, std::vector<float> &dst);
    void triggerGust();
    void spawnDecorPuff(float x, float y, float width, int count);
    bool findHoveredGiftRect(float giftScale, QRectF &outBoxRect, int *outGiftIndex = nullptr) const;
    bool triggerGiftClick(float localX, float localY, float giftScale);
    void setComputeMode(bool enabled)
    {
        if (m_computeMode == enabled) {
            return;
        }
        m_computeMode = enabled;
        if (enabled) {
            m_particlePoolDirty = true;
            m_surfacesDirty = true;
        } else {
            syncCpuInstances();
            m_accumulationDirty = true;
        }
    }
    bool isComputeMode() const { return m_computeMode; }
    // Shared compute-mode accumulation clock rule: a paused frame never contributes
    // accumulation time, so a paused overlay cannot dispatch drift/melt with stale state.
    static float resolveComputeAccumDt(bool paused, float accumDtAccum, float stepDt)
    {
        if (paused) {
            return 0.0f;
        }
        if (accumDtAccum > 0.0f) {
            return accumDtAccum;
        }
        return (stepDt > 0.0f) ? stepDt : 0.0f;
    }
    uint32_t consumeGpuAvalancheMask();
    void applyGpuAvalancheHeights(int surfaceIdx, const float *rowHeights, int binCount);
    void syncGpuHeights(int surfaceIdx, const float *rowHeights, int binCount);
    uint32_t consumeGpuHeightWriteMask();
    void consumeGpuDragShed(std::array<float, kMaxSurfaces> &outSignedShed);
    void applyGpuSlideEvents(const std::vector<GpuSlideEvent> &events, float overflowMass);
    // Compute-mode clipped-edge loss route: height mass clipped off a window edge is sent
    // to the slide-overflow buffers (slide on) or queued as bottom-row GPU deposits (slide off).
    void routeGpuClippedEdgeLoss(int surfaceIdx, int newBins, float leftMassPx, float rightMassPx);
    std::vector<PendingGpuDeposit> consumePendingGpuDeposits();
    // Compute->CPU handoff helpers: drain every pending GPU deposit (including the overflow
    // carry) into CPU heights, restore the GPU particle pool, and mark all surface textures
    // dirty so the CPU accumulation texture does a full re-upload.
    void flushPendingGpuDepositsToCpu();
    void importGpuParticlePool(const std::vector<GpuParticleData> &pool, int activeCount);
    void markAllSurfaceTexturesDirty();
    // Advances each surface's prevLocalY to its current localY after the compute backend has
    // uploaded the pre-move surface snapshot. Marks surfaces dirty when an updated snapshot is
    // needed so the next dispatch sees prevLocalY == localY until the next window move.
    void advanceGpuPrevLocalY();
    // Test seam: lets tests queue deposits for arbitrary surface rows, mirroring the existing
    // test-seam accessors such as bufferedSlideMass().
    void enqueueGpuDeposit(int bin, float gainPx, int surfaceRow = 0);

    void step(float dt, const GlobalSleighState &sleigh);
    void stepGpuAux(float dt, const GlobalSleighState &sleigh);

    // Test seam
    float elapsedTime() const { return static_cast<float>(m_time); }
    float shaderTime() const;
    float currentTimeWindBase() const { return sampleTimeWindBase(m_time); }
    float currentGustFactor() const { return m_gustFactor; }
    float topIcicleGrowth() const { return m_topIcicleGrowth; }
    float postGustMeltMultiplier() const;
    float effectiveMeltMultiplier() const;
    float cursorMotionStrength() const { return m_cursorMotionStrength; }
    float warmCursorRadius() const;
    bool hasCursorOnScreen() const;
    float bottomSurfaceY() const;
    const QRectF &screenRect() const { return m_screenRect; }

    const std::vector<SnowInstanceData> &instances() const { return m_instances; }
    const std::vector<SnowInstanceData> &sparkleInstances() const { return m_sparkleInstances; }
    const std::vector<GiftDrop> &giftDrops() const { return m_gifts; }
    const std::vector<SnowClump> &clumps() const { return m_clumps; }
    // Test seam
    float totalClumpMassSpawned() const { return m_totalClumpMassSpawned; }
    // Mass parked in the per-window slide overflow buffers (edge accumulators + buckets),
    // outside surface heights and active clumps. Lets conservation tests account for it.
    float bufferedSlideMass() const;
    bool throwSnowball(const SnowballLaunch &launch);
    const std::vector<Snowball> &snowballs() const { return m_snowballs; }
    // Test seam
    float totalSnowballCraterMass() const { return m_totalSnowballCraterMass; }
    // Full pre-allocated particle pool for the GPU storage buffer; compute dispatch/draw is
    // still gated by activeParticleCount().
    std::vector<GpuParticleData> exportGpuParticlePool() const;
    const std::vector<AccumSurface> &surfaces() const { return m_surfaces; }
    int maxBins() const { return m_maxBins; }
    // Resolution-aware active flake count used for simulation, rendering and telemetry:
    // round(flakeDensity * powerDensityScale * weatherDensityScale *
    //       clamp((w*h)/(1920*1080), 0.25, 4.0)), clamped to [50, 8000].
    // Base density is defined at 1920x1080; e.g. 4K yields ~4x flakes.
    int effectiveFlakeCount() const;
    // Active particle cursor: first N particles of the fixed pool are simulated and drawn.
    int activeParticleCount() const { return m_activeParticleCount; }
    // Allocated pool size (max particle count for the current config/screen). Constant across
    // density/weather/adaptive ramps; only config base density or screen resize rebuilds it.
    // Test seam
    int particlePoolSize() const { return static_cast<int>(m_particles.size()); }
    float effectiveFallSpeed() const;
    float effectiveWindStrength() const;
    bool accumulationDirty() const { return m_accumulationDirty; }
    bool consumeAccumulationDirty();
    bool consumeParticlePoolDirty();
    bool consumeSurfacesDirty();
    bool consumeClearAccumRequested();
    bool hasAnyAccumulatedSnow() const { return m_hasAccumulatedSnow; }
    uint32_t cpuInstancesRevision() const { return m_cpuInstancesRevision; }
    uint32_t surfaceLayoutRevision() const { return m_surfaceLayoutRevision; }
    uint32_t visibilityRevision() const { return m_visibilityRevision; }
    void queryCursorState(bool &active, float &x, float &y, float &vx, float &vy) const;

private:
    struct Particle {
        float x = 0.0f;
        float y = 0.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float baseSpeed = 60.0f;
        float size = 6.0f;
        float rotation = 0.0f;
        float rotSpeed = 0.0f;
        float alpha = 0.8f;
        float softness = 0.5f;
        float phase = 0.0f;
        float flutterFreq = 1.5f;
        float flutterAmp = 15.0f;
        float depth = 0.5f;
        int layer = 1;
        float spriteIndex = 0.0f;
        float swirlSign = 1.0f;
    };

    struct SparkleParticle {
        float x = 0.0f;
        float y = 0.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float size = 6.0f;
        float rotation = 0.0f;
        float life = 0.0f;
        float maxLife = 1.0f;
        float phase = 0.0f;
        float phaseSin = 0.0f;
        bool isSnowClump = false;
        bool depositsOnBottom = false;
        bool fallsToGround = false; // falls under gravity until it lands (no mid-air fade)
        float depositGain = 1.0f;
        int confettiType = 0; // 0 = snow/gold sparkle, 1..5 = Christmas confetti strip
        int avalancheSurfaceIdx = -1;
    };

    struct PrevSurfState {
        QString id;
        float localX = 0.0f;
        float localY = 0.0f;
        float prevLocalY = 0.0f;
        float width = 0.0f;
        float unclippedLocalX = 0.0f;
        float unclippedWidth = 0.0f;
        int clipBinOffset = 0;
        float lastVx = 0.0f;
        float lastVy = 0.0f;
        float lastNonZeroVx = 0.0f;
        float lastNonZeroVy = 0.0f;
        std::chrono::steady_clock::time_point lastMoveTime{};
        bool hasMoveTime = false;
        float shakeEnergy = 0.0f;
        float shakeCooldown = 0.0f;
        float icicleGrowth = 0.0f;
        bool pendingGpuAvalanche = false;
        float pendingAvalancheVx = 0.0f;
        bool pendingGpuHeightWrite = false;
        float pendingGpuDragShedSigned = 0.0f;
        float leftSpillAccum = 0.0f;
        float rightSpillAccum = 0.0f;
        std::array<SlideOverflowBucket, kSlideBucketBins> slideBuckets{};
        std::vector<float> heights;
    };

    struct HiddenWindowSnow {
        QString id;
        float width = 0.0f;
        float unclippedWidth = 0.0f;
        int clipBinOffset = 0;
        float icicleGrowth = 0.0f;
        std::vector<float> heights;
    };
    static constexpr size_t kMaxHiddenWindowCache = 64;

    int maxParticlePoolCount() const;
    float effectiveWindowPileHeightLimit() const;
    float surfacePileLimit(const AccumSurface &surf) const;
    void updateActiveParticleCount();
    void rebuildParticlePool();
    void seedInitialSurfaceSnow(AccumSurface &surf, float avgFraction, float maxBasePx, float phaseSeed);
    void seedInitialBottomIfNeeded();
    void syncCpuInstances();
    void packSparkleInstance(const SparkleParticle &s, SnowInstanceData &out) const;
    int findGiftAt(float localX, float localY, float giftScale, QRectF *outRect = nullptr) const;
    Particle spawnParticle(bool randomY);
    void resetParticleToTop(Particle &p, float timeWindBase);
    void updateWeatherGust(float dt);
    float sampleTimeWindBase(double t) const;
    float sampleWindAt(float y, float timeWindBase) const;
    float sampleWind(double t, float y) const;
    float random01();
    void recomputeOcclusion();
    void updateBottomSurface();
    void updateMinSurfaceBound();
    void applyWindowMoveShake(AccumSurface &surf, int surfaceIdx, float dx, float dy);
    void spawnAvalancheFromHeights(AccumSurface &surf,
                                   int surfaceIdx,
                                   const float *heightsData,
                                   int heightCount,
                                   float vx,
                                   bool useFallbackIfEmpty);
    void spawnSnowClump(float x, float y, float mass, float vx, float vy, int sourceSurfaceIdx);
    void spawnSnowClumpInternal(float x,
                                float y,
                                float mass,
                                float vx,
                                float vy,
                                int sourceSurfaceIdx);
    float slideSpawnThreshold() const;
    float clumpSizeForMass(float mass, float scale) const;
    void spawnSnowClumpRespectingCap(float x,
                                     float y,
                                     float mass,
                                     float vx,
                                     float vy,
                                     int sourceSurfaceIdx);
    void accumulateSurfaceSlideOverflow(AccumSurface &surf,
                                        int surfIdx,
                                        int bin,
                                        float mass,
                                        float topH);
    void accumulateEdgeSpill(AccumSurface &surf,
                             int surfIdx,
                             bool rightEdge,
                             float mass,
                             float topH);
    void flushEdgeSpillAccumulators(AccumSurface &surf, int surfIdx);
    void flushSurfaceSlideBuffers(AccumSurface &surf, int surfIdx);
    void spawnCraterKnockoff(const AccumSurface &surf,
                             float impactX,
                             float impactY,
                             float mass,
                             const Snowball &ball);
    void updateSnowballs(float dt);
    void spawnClumpsFromWindowRow(const AccumSurface &surf,
                                 int surfaceIdx,
                                 const float *heightsData,
                                 int heightCount,
                                 float yBase);
    void spawnResizeLossClumps(const AccumSurface &surf, int surfaceIdx, float lostMass);
    void updateSnowClumps(float dt);
    float depositClumpMassToSurface(AccumSurface &surf, float worldX, float mass);
    int surfaceIndex(const AccumSurface &surf) const;
    void relaxSurfaces(float dt);
    bool tryDepositFlake(const Particle &p, float prevY);
    void depositToSurface(AccumSurface &surf, int bin, float gain, float surfLimit);
    bool depositLossToBottom(float worldX, float amount);
    void enqueueGpuDepositCarry(int bin, uint32_t fixed, int surfaceRow);
    void updateSparkles(float dt, const GlobalSleighState &sleigh, bool allowCpuSurfaceDeposit = true);
    void updateGiftDrops(float dt, const GlobalSleighState &sleigh);
    void updateCursorStillAndShed(float dt);
    void spawnBurstFlakes(float x, float y, float width, int count, float speedScale,
                          bool depositsOnBottom = false, float depositGain = 1.0f);
    bool appendCursorSurface();
    void removeCursorSurface();

    SnowConfig m_config;
    float m_densityScale = 1.0f;
    WeatherModifiers m_weatherModifiers;
    int m_activeParticleCount = 0;
    QRectF m_screenRect{0.0, 0.0, 1920.0, 1080.0};
    int m_maxBins = 960;
    int m_spriteCount = 1;
    double m_time = 0.0;
    bool m_initialAccumSeeded = false;
    bool m_initialWindowsSeeded = false;
    float m_minSurfaceY = 1080.0f;
    bool m_accumulationDirty = true;
    bool m_particlePoolDirty = true;
    bool m_surfacesDirty = true;
    bool m_clearAccumRequested = false;
    uint32_t m_surfaceLayoutRevision = 1;
    uint32_t m_visibilityRevision = 1;
    uint32_t m_cpuInstancesRevision = 1;
    bool m_hasAccumulatedSnow = false;
    bool m_computeMode = false;

    std::mt19937 m_rng;
    std::vector<Particle> m_particles;
    std::vector<SparkleParticle> m_sparkles;
    std::vector<GiftDrop> m_gifts;
    std::vector<SnowClump> m_clumps;
    float m_totalClumpMassSpawned = 0.0f;
    std::vector<Snowball> m_snowballs;
    float m_totalSnowballCraterMass = 0.0f;
    std::vector<PendingGpuDeposit> m_pendingGpuDeposits;
    // Bounded carry for GPU deposits that overflow the 32-slot uniform queue. At most one
    // coalesced entry per surface row is kept and flushed on a later frame.
    std::vector<PendingGpuDeposit> m_gpuDepositCarry;
    bool m_giftPassInitialized = false;
    int m_giftsRemainingThisPass = 0;
    float m_nextGiftCooldown = 0.0f;
    float m_topIcicleGrowth = 0.0f;
    float m_sparkleSpawnAccum = 0.0f;
    float m_giftSparkleAccum = 0.0f;
    float m_landedGiftSparkleAccum = 0.0f;
    float m_relaxDtAccum = 0.0f;
    float m_gustCooldown = 38.0f;
    float m_gustTimer = 0.0f;
    float m_gustDuration = 4.2f;
    float m_gustDir = 1.0f;
    float m_gustFactor = 0.0f;
    float m_activeGustStrength = 1.0f;
    float m_postGustMeltTimer = 0.0f;
    std::vector<SnowInstanceData> m_instances;
    std::vector<SnowInstanceData> m_sparkleInstances;

    // Cursor state (monitor-local coordinates)
    bool m_hasCursor = false;
    bool m_hasCursorTimestamp = false;
    std::chrono::steady_clock::time_point m_lastCursorTimestamp{};
    float m_cursorX = 0.0f;
    float m_cursorY = 0.0f;
    float m_cursorAnchorX = 0.0f;
    float m_cursorAnchorY = 0.0f;
    float m_cursorVx = 0.0f;
    float m_cursorVy = 0.0f;
    float m_cursorMotionStrength = 0.0f;
    float m_cursorShoveSprayAccum = 0.0f;
    float m_cursorStillTime = 0.0f;
    float m_cursorIdleSec = 0.0f;
    bool m_cursorCapActive = false;

    // Last global windows & docks reported by KWin
    QVector<WindowSurfaceInfo> m_lastWindows;
    QVector<QRectF> m_lastDocks;
    bool m_hasDetectedTaskbar = false;
    float m_detectedTaskbarY = 1036.0f;

    // Surfaces[0] is always the screen bottom; [1..N] are visible windows
    std::vector<AccumSurface> m_surfaces;
    std::vector<HiddenWindowSnow> m_hiddenWindowCache;
    std::vector<PrevSurfState> m_prevSurfacesScratch;
    std::vector<float> m_savedCursorHeightsScratch;
    std::vector<ExposedSpan> m_occlusionScratch;
    std::vector<float> m_visScratch;
    std::vector<float> m_relaxScratch;
    std::vector<int> m_avalancheBinsScratch;
};