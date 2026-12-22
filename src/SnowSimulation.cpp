#include "SnowSimulation.h"

#include "ConfigLimits.h"

#include <QJsonArray>
#include <QJsonValue>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace {

constexpr double kTwoPi = 6.28318530717958647692;

// Cursor shovel / drift tuning. Mirrored in resources/shaders/snow_accum.comp.
constexpr float kCursorShoveMinSpeed = 90.0f;
constexpr float kCursorShoveMinMotionStrength = 0.04f;
constexpr float kCursorShoveRatePerPx = 0.04f;
constexpr float kCursorShoveMaxRate = 0.75f;
constexpr int kCursorShoveHalfWidthBins = 20; // 40 px at kBinWidthPx == 2
constexpr float kCursorShoveMinHeight = 0.05f;
constexpr float kCursorShoveAbovePx = 18.0f;
constexpr float kCursorShoveBelowPx = 22.0f;

float fastSin(float x)
{
    constexpr float kInvTwoPi = 1.0f / 6.28318530718f;
    constexpr float kTwoPiF = 6.28318530718f;
    constexpr float kPi = 3.14159265359f;
    x -= std::floor((x + kPi) * kInvTwoPi) * kTwoPiF;
    constexpr float B = 4.0f / kPi;
    constexpr float C = -4.0f / (kPi * kPi);
    const float y = B * x + C * x * std::abs(x);
    return 0.225f * (y * std::abs(y) - y) + y;
}

float sinOfDouble(double rad)
{
    const double wrapped = std::fmod(rad, kTwoPi);
    return fastSin(static_cast<float>(wrapped));
}

float hash1D(int n)
{
    uint32_t x = static_cast<uint32_t>(n);
    x = (x ^ 61u) ^ (x >> 16u);
    x *= 9u;
    x = x ^ (x >> 4u);
    x *= 0x27d4eb2du;
    x = x ^ (x >> 15u);
    return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

// Deterministic per-clump noise so slide-off spawning never perturbs the shared particle RNG stream.
float clumpHash(float x, float y, double t, int salt)
{
    uint32_t h = static_cast<uint32_t>(static_cast<int32_t>(std::lround(x * 17.0f))) * 73856093u;
    h ^= static_cast<uint32_t>(static_cast<int32_t>(std::lround(y * 13.0f))) * 19349663u;
    h ^= static_cast<uint32_t>(static_cast<int32_t>(std::lround(t * 61.0))) * 83492791u;
    h ^= static_cast<uint32_t>(salt + 1) * 2654435761u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return static_cast<float>(h & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

float smoothValueNoise1D(double t)
{
    const double fl = std::floor(t);
    const int i = static_cast<int>(fl);
    const float f = static_cast<float>(t - fl);
    const float u = f * f * (3.0f - 2.0f * f);
    const float a = hash1D(i) * 2.0f - 1.0f;
    const float b = hash1D(i + 1) * 2.0f - 1.0f;
    return a + (b - a) * u;
}

void resampleHeights(const std::vector<float> &src, std::vector<float> &dst)
{
    const int srcCount = static_cast<int>(src.size());
    const int dstCount = static_cast<int>(dst.size());
    if (srcCount <= 0 || dstCount <= 0) {
        return;
    }
    if (srcCount == dstCount) {
        std::copy_n(src.begin(), dstCount, dst.begin());
        return;
    }
    if (srcCount == 1 || dstCount == 1) {
        std::fill(dst.begin(), dst.end(), src[0]);
        return;
    }
    const float scale = static_cast<float>(srcCount - 1) / static_cast<float>(dstCount - 1);
    for (int i = 0; i < dstCount; ++i) {
        const float pos = static_cast<float>(i) * scale;
        const int idx0 = std::min(srcCount - 1, static_cast<int>(pos));
        const int idx1 = std::min(srcCount - 1, idx0 + 1);
        const float frac = pos - static_cast<float>(idx0);
        dst[i] = src[idx0] * (1.0f - frac) + src[idx1] * frac;
    }
    // Endpoint-preserving interpolation creates mass when widening (a uniform row grows by
    // ~dstCount/srcCount): proportionally clamp the resampled row back to the source total so
    // height mass is conserved across resizes. Shrinking keeps its loss for the caller to
    // convert into clumps or taskbar snow.
    double srcTotal = 0.0;
    for (float v : src) {
        srcTotal += static_cast<double>(v);
    }
    double dstTotal = 0.0;
    int maxIdx = 0;
    for (int i = 0; i < dstCount; ++i) {
        dstTotal += static_cast<double>(dst[i]);
        if (dst[i] > dst[static_cast<size_t>(maxIdx)]) {
            maxIdx = i;
        }
    }
    if (dstTotal > srcTotal && dstTotal > 1e-12) {
        const float f = static_cast<float>(srcTotal / dstTotal);
        double scaledTotal = 0.0;
        for (int i = 0; i < dstCount; ++i) {
            dst[i] *= f;
            scaledTotal += static_cast<double>(dst[i]);
        }
        // Fold the float rounding residual into the tallest bin so the row total matches closely.
        const float residual = static_cast<float>(srcTotal - scaledTotal);
        dst[static_cast<size_t>(maxIdx)] = std::max(0.0f, dst[static_cast<size_t>(maxIdx)] + residual);
    }
}

// Tight clickable area matching the rendered gift box (plus a few px of padding),
// instead of a broad circle that makes clicks far from the gift open it.
QRectF computeGiftHitRect(const GiftDrop &g, float baseGiftSize)
{
    const float giftSize = baseGiftSize * std::clamp(g.sizeScale, 0.50f, 1.80f);
    const float boxW = std::max(26.0f, giftSize * 0.72f + 8.0f);
    const float boxH = std::max(28.0f, giftSize * 0.80f + 8.0f);
    const float cx = g.x;
    const float cy = g.y - giftSize * 0.27f;
    return QRectF(cx - boxW * 0.5f, cy - boxH * 0.5f, boxW, boxH);
}

} // namespace

SnowSimulation::SnowSimulation()
    : m_rng(std::random_device{}())
{
    m_sparkles.reserve(260);
    m_sparkleInstances.reserve(260);
    m_gifts.reserve(16);
    m_clumps.reserve(kMaxSnowClumps);
    m_snowballs.reserve(SnowballPhysics::kMaxSnowballs);
    m_pendingGpuDeposits.reserve(kMaxPendingGpuDeposits);
    m_gpuDepositCarry.reserve(kMaxSurfaces);
    updateBottomSurface();
    rebuildParticlePool();
}

int SnowSimulation::effectiveFlakeCount() const
{
    constexpr double kRefArea = 1920.0 * 1080.0;
    const double area = m_screenRect.width() * m_screenRect.height();
    const float areaFactor = std::clamp(static_cast<float>(area / kRefArea), 0.25f, 4.0f);
    const float densityScale = m_densityScale * m_weatherModifiers.densityScale;
    const int count = qRound(static_cast<float>(m_config.flakeDensity) * densityScale * areaFactor);
    return std::clamp(count, 50, 8000);
}

int SnowSimulation::maxParticlePoolCount() const
{
    constexpr double kRefArea = 1920.0 * 1080.0;
    const double area = m_screenRect.width() * m_screenRect.height();
    const float areaFactor = std::clamp(static_cast<float>(area / kRefArea), 0.25f, 4.0f);
    const float maxDensityScale = std::max(weather_modifier_bounds::kMaxDensityScale,
                                           m_weatherModifiers.densityScale);
    const int count = qRound(static_cast<float>(m_config.flakeDensity) * maxDensityScale * areaFactor);
    return std::clamp(count, 50, 8000);
}

float SnowSimulation::effectiveFallSpeed() const
{
    return m_config.fallSpeed * m_weatherModifiers.fallSpeedScale;
}

float SnowSimulation::effectiveWindStrength() const
{
    return m_config.windStrength * m_weatherModifiers.windScale;
}

float SnowSimulation::effectiveWindowPileHeightLimit() const
{
    return (m_config.windowPileHeightLimit > 0.5f)
               ? m_config.windowPileHeightLimit
               : m_config.accumulationHeightLimit;
}

float SnowSimulation::surfacePileLimit(const AccumSurface &surf) const
{
    switch (surf.kind) {
    case SurfaceKind::Window:
        return effectiveWindowPileHeightLimit();
    case SurfaceKind::CursorCap:
        return std::min(m_config.accumulationHeightLimit, 12.0f);
    case SurfaceKind::Bottom:
    default:
        return m_config.accumulationHeightLimit;
    }
}

bool SnowSimulation::consumeAccumulationDirty()
{
    const bool dirty = m_accumulationDirty;
    m_accumulationDirty = false;
    return dirty;
}

bool SnowSimulation::consumeParticlePoolDirty()
{
    const bool dirty = m_particlePoolDirty;
    m_particlePoolDirty = false;
    return dirty;
}

bool SnowSimulation::consumeSurfacesDirty()
{
    const bool dirty = m_surfacesDirty;
    m_surfacesDirty = false;
    return dirty;
}

bool SnowSimulation::consumeClearAccumRequested()
{
    const bool req = m_clearAccumRequested;
    m_clearAccumRequested = false;
    return req;
}

uint32_t SnowSimulation::consumeGpuAvalancheMask()
{
    uint32_t mask = 0;
    for (size_t i = 1; i < m_surfaces.size(); ++i) {
        if (m_surfaces[i].pendingGpuAvalanche) {
            if (i < 32) {
                mask |= (1u << static_cast<uint32_t>(i));
            }
            m_surfaces[i].pendingGpuAvalanche = false;
        }
    }
    return mask;
}

void SnowSimulation::syncGpuHeights(int surfaceIdx, const float *rowHeights, int binCount)
{
    if (surfaceIdx < 0 || surfaceIdx >= static_cast<int>(m_surfaces.size()) ||
        !rowHeights || binCount <= 0) {
        return;
    }
    AccumSurface &surf = m_surfaces[static_cast<size_t>(surfaceIdx)];
    const int bins = std::min(binCount, static_cast<int>(surf.heights.size()));
    bool nonZero = false;
    for (int b = 0; b < bins; ++b) {
        const float h = std::max(0.0f, rowHeights[b]);
        surf.heights[static_cast<size_t>(b)] = h;
        if (h > 0.01f) {
            nonZero = true;
        }
    }
    surf.hasSnow = nonZero;
    if (nonZero) {
        m_hasAccumulatedSnow = true;
    }
}

uint32_t SnowSimulation::consumeGpuHeightWriteMask()
{
    uint32_t mask = 0;
    const size_t limit = std::min<size_t>(32, m_surfaces.size());
    for (size_t i = 0; i < limit; ++i) {
        if (m_surfaces[i].pendingGpuHeightWrite) {
            mask |= (1u << static_cast<uint32_t>(i));
            m_surfaces[i].pendingGpuHeightWrite = false;
        }
    }
    return mask;
}

void SnowSimulation::consumeGpuDragShed(std::array<float, kMaxSurfaces> &outSignedShed)
{
    outSignedShed.fill(0.0f);
    const size_t limit = std::min<size_t>(kMaxSurfaces, m_surfaces.size());
    for (size_t i = 1; i < limit; ++i) {
        outSignedShed[i] = m_surfaces[i].pendingGpuDragShedSigned;
        m_surfaces[i].pendingGpuDragShedSigned = 0.0f;
    }
}

std::vector<PendingGpuDeposit> SnowSimulation::consumePendingGpuDeposits()
{
    std::vector<PendingGpuDeposit> out = m_pendingGpuDeposits;
    m_pendingGpuDeposits.clear();
    // Flush any carried overflow entries once the queue has drained, merging into a same-row
    // slot when the uniform array is still full. Entries that cannot fit stay carried.
    for (size_t ci = 0; ci < m_gpuDepositCarry.size();) {
        PendingGpuDeposit carry = m_gpuDepositCarry[ci];
        bool placed = false;
        for (PendingGpuDeposit &entry : out) {
            if (entry.row == carry.row && entry.bin == carry.bin) {
                entry.fixedAmount += carry.fixedAmount;
                placed = true;
                break;
            }
        }
        if (!placed && out.size() < kMaxPendingGpuDeposits) {
            out.push_back(carry);
            placed = true;
        }
        if (!placed) {
            size_t bestIdx = out.size();
            int bestDist = std::numeric_limits<int>::max();
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].row != carry.row) {
                    continue;
                }
                const int dist = std::abs(out[i].bin - carry.bin);
                if (dist < bestDist) {
                    bestDist = dist;
                    bestIdx = i;
                }
            }
            if (bestIdx < out.size()) {
                out[bestIdx].fixedAmount += carry.fixedAmount;
                placed = true;
            }
        }
        if (placed) {
            m_gpuDepositCarry.erase(m_gpuDepositCarry.begin() + static_cast<std::ptrdiff_t>(ci));
        } else {
            ++ci;
        }
    }
    return out;
}

void SnowSimulation::advanceGpuPrevLocalY()
{
    bool needsResync = false;
    for (AccumSurface &surf : m_surfaces) {
        if (surf.prevLocalY != surf.localY) {
            surf.prevLocalY = surf.localY;
            needsResync = true;
        }
    }
    if (needsResync) {
        // The backend uploaded the pre-move value this frame; refresh once more next frame so
        // static windows do not keep a stale prevLocalY in the GPU surface buffer.
        m_surfacesDirty = true;
    }
}

void SnowSimulation::enqueueGpuDepositCarry(int bin, uint32_t fixed, int surfaceRow)
{
    // Coalesce every overflow for a row into at most one carry entry so the carry stays
    // bounded by kMaxSurfaces rows and never mixes mass across surface rows.
    for (PendingGpuDeposit &entry : m_gpuDepositCarry) {
        if (entry.row == surfaceRow && entry.bin == bin) {
            entry.fixedAmount += fixed;
            return;
        }
    }
    int bestIdx = -1;
    int bestDist = std::numeric_limits<int>::max();
    for (size_t i = 0; i < m_gpuDepositCarry.size(); ++i) {
        if (m_gpuDepositCarry[i].row != surfaceRow) {
            continue;
        }
        const int dist = std::abs(m_gpuDepositCarry[i].bin - bin);
        if (dist < bestDist) {
            bestDist = dist;
            bestIdx = static_cast<int>(i);
        }
    }
    if (bestIdx >= 0) {
        m_gpuDepositCarry[static_cast<size_t>(bestIdx)].fixedAmount += fixed;
        return;
    }
    if (m_gpuDepositCarry.size() < kMaxSurfaces) {
        m_gpuDepositCarry.push_back(PendingGpuDeposit{surfaceRow, bin, fixed});
    }
    // Unreachable for valid surface rows (<= kMaxSurfaces rows, one entry per row). Never
    // cross-coalesce into another row's carry entry.
}

void SnowSimulation::enqueueGpuDeposit(int bin, float gainPx, int surfaceRow)
{
    if (gainPx <= 0.0f || bin < 0 || surfaceRow < 0) {
        return;
    }
    const uint32_t fixed = static_cast<uint32_t>(std::max(1.0f, std::round(gainPx * 1000.0f)));
    for (PendingGpuDeposit &entry : m_pendingGpuDeposits) {
        if (entry.bin == bin && entry.row == surfaceRow) {
            entry.fixedAmount += fixed;
            return;
        }
    }
    if (m_pendingGpuDeposits.size() < kMaxPendingGpuDeposits) {
        m_pendingGpuDeposits.push_back(PendingGpuDeposit{surfaceRow, bin, fixed});
        return;
    }
    // Coalesce into the nearest queued bin on the same surface if all slots are occupied in a
    // single frame. Never coalesce into a different surface row.
    int bestIdx = -1;
    int bestDist = std::numeric_limits<int>::max();
    for (size_t i = 0; i < m_pendingGpuDeposits.size(); ++i) {
        if (m_pendingGpuDeposits[i].row != surfaceRow) {
            continue;
        }
        const int dist = std::abs(m_pendingGpuDeposits[i].bin - bin);
        if (dist < bestDist) {
            bestDist = dist;
            bestIdx = static_cast<int>(i);
        }
    }
    if (bestIdx >= 0) {
        m_pendingGpuDeposits[static_cast<size_t>(bestIdx)].fixedAmount += fixed;
        return;
    }
    // No same-row slot available: park the mass rather than dropping it or crossing rows.
    // Window rows join the Option E slide-overflow buckets (or carry if slide-off is disabled);
    // the bottom row / other surfaces use a bounded next-frame carry that consumePendingGpuDeposits
    // flushes once the 32-slot uniform queue has free capacity or a same-row slot.
    if (surfaceRow > 0 && surfaceRow < static_cast<int>(m_surfaces.size())) {
        AccumSurface &surf = m_surfaces[static_cast<size_t>(surfaceRow)];
        if (surf.kind == SurfaceKind::Window && m_config.windowSlideEnabled) {
            const int clampedBin = std::clamp(bin, 0, std::max(0, static_cast<int>(surf.heights.size()) - 1));
            accumulateSurfaceSlideOverflow(surf, surfaceRow, clampedBin, gainPx,
                                           surfacePileLimit(surf));
            return;
        }
    }
    enqueueGpuDepositCarry(bin, fixed, surfaceRow);
}

float SnowSimulation::shaderTime() const
{
    constexpr double kWrapPeriod = 16384.0;
    const double wrapped = std::fmod(m_time, kWrapPeriod);
    return static_cast<float>(wrapped < 0.0 ? wrapped + kWrapPeriod : wrapped);
}

float SnowSimulation::warmCursorRadius() const
{
    return std::clamp(m_config.mouseRepulsionRadius * 0.65f, 26.0f, 88.0f);
}

void SnowSimulation::queryCursorState(bool &active, float &x, float &y, float &vx, float &vy) const
{
    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());
    const float radius = m_config.mouseRepulsionRadius;
    active = m_hasCursor &&
             !m_cursorCapActive &&
             (m_cursorMotionStrength > 0.04f) &&
             (m_cursorX >= -radius && m_cursorX <= monW + radius) &&
             (m_cursorY >= -radius && m_cursorY <= monH + radius);
    x = m_cursorX;
    y = m_cursorY;
    vx = m_cursorVx;
    vy = m_cursorVy;
}

float SnowSimulation::postGustMeltMultiplier() const
{
    return 1.0f + 1.9f * std::clamp(m_postGustMeltTimer / 9.0f, 0.0f, 1.0f);
}

float SnowSimulation::effectiveMeltMultiplier() const
{
    float mult = postGustMeltMultiplier();
    if (m_config.linkMeltToFallRate) {
        // Deliberately uses base densityScale without the area factor so linked melt speed stays
        // resolution-independent. Keep the historical minimum-50 density floor.
        const float scaledDensity = std::max(
            50.0f, static_cast<float>(m_config.flakeDensity) * m_densityScale *
                       m_weatherModifiers.densityScale);
        const float densityRatio = scaledDensity / static_cast<float>(SnowConfig{}.flakeDensity);
        mult *= std::clamp(densityRatio * effectiveFallSpeed(), 0.05f, 10.0f);
    }
    return mult;
}

bool SnowSimulation::hasCursorOnScreen() const
{
    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());
    const float radius = warmCursorRadius();
    return m_hasCursor &&
           !m_cursorCapActive &&
           (m_cursorX >= -radius && m_cursorX <= monW + radius) &&
           (m_cursorY >= -radius && m_cursorY <= monH + radius);
}

float SnowSimulation::bottomSurfaceY() const
{
    if (!m_surfaces.empty()) {
        return m_surfaces[0].localY;
    }
    return static_cast<float>(m_screenRect.height()) - static_cast<float>(m_config.taskbarOffset);
}

std::vector<GpuParticleData> SnowSimulation::exportGpuParticlePool() const
{
    std::vector<GpuParticleData> out;
    out.reserve(m_particles.size());
    for (const Particle &p : m_particles) {
        out.push_back(GpuParticleData{
            p.x, p.y, p.vx, p.vy,
            p.baseSpeed, p.size, p.rotation, p.rotSpeed,
            p.alpha, p.softness, p.phase, p.flutterFreq,
            p.flutterAmp, p.depth, static_cast<float>(p.layer), p.spriteIndex
        });
    }
    return out;
}

void SnowSimulation::resize(const QRectF &globalScreenRect)
{
    if (globalScreenRect.width() < 1.0 || globalScreenRect.height() < 1.0) {
        return;
    }

    const bool firstInit = (m_particles.empty());
    const int prevCount = effectiveFlakeCount();
    const int prevPoolSize = maxParticlePoolCount();
    const float oldW = static_cast<float>(m_screenRect.width());
    const float oldH = static_cast<float>(m_screenRect.height());

    m_screenRect = globalScreenRect;
    const float newW = static_cast<float>(m_screenRect.width());
    const float newH = static_cast<float>(m_screenRect.height());

    m_maxBins = std::max(32, static_cast<int>(std::ceil(newW / static_cast<float>(kBinWidthPx))));
    updateBottomSurface();

    if (!m_lastDocks.isEmpty()) {
        const QVector<QRectF> cachedDocks = m_lastDocks;
        m_lastDocks.clear();
        setDocksGlobal(cachedDocks);
    }

    if (!m_lastWindows.isEmpty()) {
        const QVector<WindowSurfaceInfo> cached = m_lastWindows;
        m_lastWindows.clear();
        setWindowsGlobal(cached);
    }

    if (firstInit || prevPoolSize != maxParticlePoolCount() ||
        prevCount != effectiveFlakeCount()) {
        rebuildParticlePool();
    } else if (oldW > 1.0f && oldH > 1.0f) {
        const float sx = newW / oldW;
        const float sy = newH / oldH;
        for (Particle &p : m_particles) {
            p.x *= sx;
            p.y *= sy;
        }
        syncCpuInstances();
        m_particlePoolDirty = true;
    }
    m_accumulationDirty = true;
    m_surfacesDirty = true;
}

void SnowSimulation::applyConfig(const SnowConfig &config)
{
    const int prevCount = effectiveFlakeCount();
    const int prevPoolSize = maxParticlePoolCount();
    const float prevFlakeScale = m_config.flakeScale;
    const int prevOffset = m_config.taskbarOffset;
    const bool prevAutoTaskbar = m_config.autoDetectTaskbar;
    m_config = config;
    m_config.clamp();

    if (m_particles.empty() || prevCount != effectiveFlakeCount() ||
        prevPoolSize != maxParticlePoolCount()) {
        rebuildParticlePool();
    } else if (std::abs(prevFlakeScale - m_config.flakeScale) > 0.001f) {
        syncCpuInstances();
    }
    if (prevOffset != m_config.taskbarOffset || prevAutoTaskbar != m_config.autoDetectTaskbar) {
        updateBottomSurface();
    }
    if (!m_config.snowballEnabled) {
        m_snowballs.clear();
    }
    if (!m_config.cursorAccumulationEnabled) {
        m_cursorStillTime = 0.0f;
        removeCursorSurface();
    }
    if (m_config.accumulationHeightLimit <= 0.1f) {
        clearAccumulation();
        removeCursorSurface();
    } else {
        for (AccumSurface &surf : m_surfaces) {
            if (!m_config.windowSnowEnabled && surf.kind == SurfaceKind::Window) {
                bool hadAny = surf.hasSnow;
                if (!hadAny) {
                    for (float h : surf.heights) {
                        if (h > 0.0f) {
                            hadAny = true;
                            break;
                        }
                    }
                }
                if (hadAny) {
                    std::fill(surf.heights.begin(), surf.heights.end(), 0.0f);
                    surf.hasSnow = false;
                    ++surf.textureRevision;
                }
                continue;
            }
            const float surfLimit = surfacePileLimit(surf);
            bool heightsChanged = false;
            for (float &h : surf.heights) {
                if (h > surfLimit) {
                    h = surfLimit;
                    heightsChanged = true;
                }
            }
            if (heightsChanged) {
                ++surf.textureRevision;
            }
        }
        m_accumulationDirty = true;
    }
    seedInitialBottomIfNeeded();
    updateMinSurfaceBound();
}

void SnowSimulation::setDensityScale(float scale)
{
    const float clamped = std::clamp(scale, 0.2f, 1.0f);
    if (std::abs(clamped - m_densityScale) < 0.01f) {
        return;
    }
    m_densityScale = clamped;
    // Density ramps only move the active cursor; the pool stays allocated at max size.
    updateActiveParticleCount();
}

void SnowSimulation::setWeatherModifiers(const WeatherModifiers &modifiers)
{
    const WeatherModifiers next = clampWeatherModifiers(modifiers);
    const bool densityChanged =
        std::abs(next.densityScale - m_weatherModifiers.densityScale) > 1e-6f;
    m_weatherModifiers = next;
    if (densityChanged) {
        updateActiveParticleCount();
    }
}

void SnowSimulation::updateActiveParticleCount()
{
    if (m_particles.empty()) {
        m_activeParticleCount = 0;
        return;
    }
    const int nextCount = std::clamp(effectiveFlakeCount(), 0,
                                     static_cast<int>(m_particles.size()));
    if (nextCount == m_activeParticleCount) {
        return;
    }
    m_activeParticleCount = nextCount;
    syncCpuInstances();
}

void SnowSimulation::setSpriteCount(int count)
{
    m_spriteCount = std::max(1, count);
    std::uniform_int_distribution<int> dist(0, m_spriteCount - 1);
    const int activeCount = std::clamp(m_activeParticleCount, 0,
                                       static_cast<int>(m_particles.size()));
    for (int i = 0; i < activeCount; ++i) {
        m_particles[static_cast<size_t>(i)].spriteIndex = static_cast<float>(dist(m_rng));
    }
    if (static_cast<int>(m_particles.size()) > activeCount) {
        const std::mt19937 savedRng = m_rng;
        for (int i = activeCount; i < static_cast<int>(m_particles.size()); ++i) {
            m_particles[static_cast<size_t>(i)].spriteIndex = static_cast<float>(dist(m_rng));
        }
        m_rng = savedRng;
    }
    syncCpuInstances();
    m_particlePoolDirty = true;
}

void SnowSimulation::setSeed(uint32_t seed)
{
    m_rng.seed(seed);
    rebuildParticlePool();
}

void SnowSimulation::setCursorGlobal(const QPointF &globalPos)
{
    const float localX = static_cast<float>(globalPos.x() - m_screenRect.x());
    const float localY = static_cast<float>(globalPos.y() - m_screenRect.y());

    const auto now = std::chrono::steady_clock::now();
    float cursorDt = 1.0f / 60.0f;
    if (m_hasCursorTimestamp) {
        const float rawDt = std::chrono::duration<float>(now - m_lastCursorTimestamp).count();
        cursorDt = std::clamp(rawDt, 0.004f, 0.1f);
    }
    m_lastCursorTimestamp = now;
    m_hasCursorTimestamp = true;

    if (m_hasCursor) {
        const float dx = localX - m_cursorX;
        const float dy = localY - m_cursorY;
        const float moveDist = std::hypot(dx, dy);
        const float speed = moveDist / cursorDt;
        if (speed > 25.0f || moveDist > 0.25f) {
            m_cursorIdleSec = 0.0f;
            const float targetStrength = std::clamp(speed * 0.0021f, 0.0f, 1.8f);
            m_cursorMotionStrength = std::max(m_cursorMotionStrength, targetStrength);
        }
        const float instVx = std::clamp(dx / cursorDt, -1800.0f, 1800.0f);
        const float instVy = std::clamp(dy / cursorDt, -1800.0f, 1800.0f);
        const float velBlend = 1.0f - std::exp(-24.0f * cursorDt);
        m_cursorVx += (instVx - m_cursorVx) * velBlend;
        m_cursorVy += (instVy - m_cursorVy) * velBlend;

        const float anchorDx = localX - m_cursorAnchorX;
        const float anchorDy = localY - m_cursorAnchorY;
        if (anchorDx * anchorDx + anchorDy * anchorDy > 25.0f) {
            if (m_cursorCapActive) {
                spawnBurstFlakes(m_cursorAnchorX, m_cursorAnchorY, 26.0f, 14, 1.35f);
                removeCursorSurface();
            }
            m_cursorStillTime = 0.0f;
            m_cursorAnchorX = localX;
            m_cursorAnchorY = localY;
        }
    } else {
        m_cursorIdleSec = 0.0f;
        m_cursorStillTime = 0.0f;
        m_cursorVx = 0.0f;
        m_cursorVy = 0.0f;
        m_cursorAnchorX = localX;
        m_cursorAnchorY = localY;
    }

    m_cursorX = localX;
    m_cursorY = localY;
    m_hasCursor = true;
}

void SnowSimulation::setDocksGlobal(const QVector<QRectF> &docks)
{
    if (docks == m_lastDocks) {
        return;
    }
    m_lastDocks = docks;

    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());
    bool foundBottomDock = false;
    float bestTopY = monH;

    for (const QRectF &d : docks) {
        const float x1 = std::max(0.0f, static_cast<float>(d.left() - m_screenRect.x()));
        const float x2 = std::min(monW, static_cast<float>(d.right() - m_screenRect.x()));
        const float overlapW = x2 - x1;
        const float localTop = static_cast<float>(d.top() - m_screenRect.y());
        if (overlapW >= monW * 0.25f && localTop >= monH * 0.65f && localTop <= monH - 4.0f) {
            foundBottomDock = true;
            // Plasma 6 panel frameGeometry includes top Breeze shadow/glow padding (~6px) above the visible bar
            const float topInset = std::min(6.0f, static_cast<float>(d.height()) * 0.25f);
            bestTopY = std::min(bestTopY, std::min(monH - 2.0f, localTop + topInset));
        }
    }

    if (m_hasDetectedTaskbar != foundBottomDock ||
        (foundBottomDock && std::abs(m_detectedTaskbarY - bestTopY) > 0.5f)) {
        m_hasDetectedTaskbar = foundBottomDock;
        m_detectedTaskbarY = bestTopY;
        updateBottomSurface();
    }
}

void SnowSimulation::spawnAvalancheFromHeights(AccumSurface &surf,
                                                int surfaceIdx,
                                                const float *heightsData,
                                                int heightCount,
                                                float vx,
                                                bool useFallbackIfEmpty)
{
    const int bins = std::min(static_cast<int>(surf.visibility.size()), heightCount);
    m_avalancheBinsScratch.clear();
    int exposedBins = 0;
    float sumSnowH = 0.0f;
    float maxSnowH = 0.0f;

    if (bins > 0 && heightsData) {
        for (int b = 0; b < bins; ++b) {
            const float binVis = surf.visibility[static_cast<size_t>(b)];
            if (binVis < 0.5f) {
                continue;
            }
            ++exposedBins;
            const float binH = heightsData[static_cast<size_t>(b)];
            if (binH > 0.05f) {
                m_avalancheBinsScratch.push_back(b);
                sumSnowH += binH;
                maxSnowH = std::max(maxSnowH, binH);
            }
        }
    }

    const bool usingSyntheticFallback = (maxSnowH <= 0.05f && useFallbackIfEmpty);
    if (usingSyntheticFallback) {
        m_avalancheBinsScratch.clear();
        const int visCount = static_cast<int>(surf.visibility.size());
        if (visCount > 0) {
            for (int b = 0; b < visCount; ++b) {
                if (surf.visibility[static_cast<size_t>(b)] >= 0.5f) {
                    m_avalancheBinsScratch.push_back(b);
                }
            }
            exposedBins = static_cast<int>(m_avalancheBinsScratch.size());
        } else if (surf.width > 12.0f) {
            const int synthBins = std::max(1, static_cast<int>(surf.width / static_cast<float>(kBinWidthPx)));
            for (int b = 0; b < synthBins; ++b) {
                m_avalancheBinsScratch.push_back(b);
            }
            exposedBins = synthBins;
        }
        sumSnowH = 4.0f * static_cast<float>(m_avalancheBinsScratch.size());
        maxSnowH = 4.0f;
    }

    if (m_avalancheBinsScratch.empty() || maxSnowH <= 0.05f) {
        return;
    }

    const int snowyCount = static_cast<int>(m_avalancheBinsScratch.size());
    const float avgSnowH = sumSnowH / static_cast<float>(snowyCount);
    const float coverage = static_cast<float>(snowyCount) / static_cast<float>(std::max(1, exposedBins));
    const float depthNorm = std::clamp(avgSnowH / std::max(10.0f, surfacePileLimit(surf)), 0.0f, 1.0f);
    const float widthNorm = std::max(14.0f, surf.width / 15.0f);
    const int scaledCount = static_cast<int>(std::lround(widthNorm * (0.45f + 0.85f * depthNorm) * (0.45f + 0.55f * coverage)));
    const int minClumps = (snowyCount >= 14) ? 14 : snowyCount;
    const int targetFlakes = std::clamp(scaledCount, minClumps, 72);

    const float wind = sampleWind(m_time, surf.localY);
    const float flingVx = std::clamp(vx * 0.05f, -140.0f, 140.0f);
    for (int f = 0; f < targetFlakes && m_sparkles.size() < 240; ++f) {
        const float frac = (static_cast<float>(f) + random01()) / static_cast<float>(targetFlakes);
        const int sIdx = std::clamp(static_cast<int>(frac * static_cast<float>(snowyCount)), 0, snowyCount - 1);
        const int b = m_avalancheBinsScratch[static_cast<size_t>(sIdx)];
        const float binH = usingSyntheticFallback ? 4.0f : heightsData[static_cast<size_t>(b)];
        const float baseSize = m_config.windowSlideEnabled
                                   ? std::clamp(2.0f + binH * 0.22f, 2.0f, 9.5f)
                                   : std::clamp(2.4f + binH * 0.44f, 2.5f, 34.0f);

        SparkleParticle sp;
        sp.x = std::clamp(surf.localX + (static_cast<float>(b) + random01()) * static_cast<float>(kBinWidthPx),
                          surf.localX, surf.localX + surf.width);
        sp.y = surf.localY - random01() * std::min(binH, 24.0f);
        sp.vx = wind * 0.42f + flingVx + (random01() - 0.5f) * 76.0f;
        sp.vy = 12.0f + std::min(binH, 30.0f) * 0.55f + random01() * 34.0f;
        sp.size = baseSize * (0.78f + random01() * 0.44f);
        sp.rotation = random01() * 6.2831853f;
        sp.phase = random01() * 6.2831853f;
        sp.life = 0.0f;
        sp.maxLife = 30.0f; // safety only; clumps land on the ground instead of fading out
        sp.isSnowClump = true;
        sp.depositsOnBottom = true;
        sp.fallsToGround = true;
        // When slide-off clumps carry the avalanche mass, keep these sparkles visual-only
        // so the bottom surface does not receive the same snow twice.
        sp.depositGain = m_config.windowSlideEnabled
                             ? 0.0f
                             : std::clamp(0.45f + binH * 0.12f, 0.45f, 4.5f);
        sp.avalancheSurfaceIdx = surfaceIdx;
        m_sparkles.push_back(sp);
    }
}

void SnowSimulation::applyGpuAvalancheHeights(int surfaceIdx, const float *rowHeights, int binCount)
{
    if (surfaceIdx <= 0 || surfaceIdx >= static_cast<int>(m_surfaces.size()) ||
        !rowHeights || binCount <= 0) {
        return;
    }
    for (size_t i = 0; i < m_sparkles.size();) {
        if (m_sparkles[i].avalancheSurfaceIdx == surfaceIdx) {
            m_sparkles[i] = m_sparkles.back();
            m_sparkles.pop_back();
        } else {
            ++i;
        }
    }
    AccumSurface &surf = m_surfaces[static_cast<size_t>(surfaceIdx)];
    spawnClumpsFromWindowRow(surf, surfaceIdx, rowHeights, binCount, surf.localY);
    spawnAvalancheFromHeights(surf, surfaceIdx, rowHeights, binCount, surf.pendingAvalancheVx, false);
    surf.pendingAvalancheVx = 0.0f;
}

void SnowSimulation::applyWindowMoveShake(AccumSurface &surf, int surfaceIdx, float dx, float dy)
{
    const auto now = std::chrono::steady_clock::now();
    const float dtSinceLast = surf.hasMoveTime
                                  ? std::chrono::duration<float>(now - surf.lastMoveTime).count()
                                  : 1.0f;
    const float movedDist = std::hypot(dx, dy);
    if (movedDist > 1.5f) {
        if (dtSinceLast > 0.35f) {
            // Reset stale velocities after pauses so a single move never triggers a false avalanche
            surf.shakeEnergy = 0.0f;
            surf.lastVx = 0.0f;
            surf.lastVy = 0.0f;
            surf.lastNonZeroVx = 0.0f;
            surf.lastNonZeroVy = 0.0f;
        }
        const float moveDt = std::clamp(dtSinceLast, 0.006f, 0.35f);
        const float vx = dx / moveDt;
        const float vy = dy / moveDt;
        const float decay = std::exp(-4.2f * moveDt);
        const bool reversedX = (std::abs(vx) > 140.0f) && (vx * surf.lastNonZeroVx < -140000.0f);
        const bool reversedY = (std::abs(vy) > 140.0f) && (vy * surf.lastNonZeroVy < -140000.0f);
        const float nextEnergy = (reversedX || reversedY)
                                     ? (surf.shakeEnergy * decay + 1.25f)
                                     : (surf.shakeEnergy * decay);
        surf.lastVx = vx;
        surf.lastVy = vy;
        if (std::abs(vx) > 140.0f) {
            surf.lastNonZeroVx = vx;
        }
        if (std::abs(vy) > 140.0f) {
            surf.lastNonZeroVy = vy;
        }
        surf.lastMoveTime = now;
        surf.hasMoveTime = true;
        surf.shakeEnergy = std::min(4.0f, nextEnergy);

        surf.hasSnow = false;
        for (float h : surf.heights) {
            if (h > 0.01f) {
                surf.hasSnow = true;
                break;
            }
        }
        if (m_config.windowSnowEnabled && std::abs(dx) >= 2.0f && !surf.heights.empty()) {
            const float absVx = std::abs(dx) / moveDt;
            if (absVx > 50.0f) {
                const float shedBase = std::clamp(
                    (std::abs(dx) / 110.0f) * std::clamp(absVx / 320.0f, 0.15f, 1.0f),
                    0.0f, 0.36f);
                if (m_computeMode) {
                    const float nextMag =
                        std::min(0.36f, std::abs(surf.pendingGpuDragShedSigned) + shedBase);
                    surf.pendingGpuDragShedSigned = (dx > 0.0f) ? nextMag : -nextMag;
                } else if (surf.hasSnow) {
                    const int bins = static_cast<int>(surf.heights.size());
                    const int edgeBand = std::clamp(bins / 4, 2, 14);
                    const float leftWeight = (dx > 0.0f) ? 1.0f : 0.50f;
                    const float rightWeight = (dx < 0.0f) ? 1.0f : 0.50f;
                    bool shedAny = false;
                    float leftLostMass = 0.0f;
                    float rightLostMass = 0.0f;
                    float leftTopH = 0.0f;
                    float rightTopH = 0.0f;
                    for (int d = 0; d < edgeBand; ++d) {
                        const float falloff = 1.0f - static_cast<float>(d) / static_cast<float>(edgeBand);
                        const int leftIdx = d;
                        const int rightIdx = bins - 1 - d;
                        if (surf.heights[leftIdx] > 0.02f) {
                            const float f = std::min(0.65f, shedBase * falloff * leftWeight);
                            const float loss = surf.heights[leftIdx] * f;
                            leftTopH = std::max(leftTopH, surf.heights[leftIdx]);
                            surf.heights[leftIdx] = std::max(0.0f, surf.heights[leftIdx] - loss);
                            leftLostMass += loss;
                            shedAny = true;
                        }
                        if (rightIdx != leftIdx && surf.heights[rightIdx] > 0.02f) {
                            const float f = std::min(0.65f, shedBase * falloff * rightWeight);
                            const float loss = surf.heights[rightIdx] * f;
                            rightTopH = std::max(rightTopH, surf.heights[rightIdx]);
                            surf.heights[rightIdx] = std::max(0.0f, surf.heights[rightIdx] - loss);
                            rightLostMass += loss;
                            shedAny = true;
                        }
                    }
                    if (shedAny) {
                        if (m_config.windowSlideEnabled) {
                            const float halfBin = 0.5f * static_cast<float>(kBinWidthPx);
                            const float dragBias = -std::clamp(vx * 0.12f, -60.0f, 60.0f);
                            if (leftLostMass > 0.02f) {
                                spawnSnowClump(surf.localX + halfBin,
                                               surf.localY - leftTopH - 0.5f,
                                               leftLostMass, dragBias - 18.0f, 10.0f, surfaceIdx);
                            }
                            if (rightLostMass > 0.02f) {
                                spawnSnowClump(surf.localX + surf.width - halfBin,
                                               surf.localY - rightTopH - 0.5f,
                                               rightLostMass, dragBias + 18.0f, 10.0f, surfaceIdx);
                            }
                        } else {
                            // Slide-off disabled: drag-shed loss still has to land on the taskbar.
                            const float halfBin = 0.5f * static_cast<float>(kBinWidthPx);
                            if (leftLostMass > 1e-5f) {
                                depositLossToBottom(surf.localX + halfBin, leftLostMass);
                            }
                            if (rightLostMass > 1e-5f) {
                                depositLossToBottom(surf.localX + surf.width - halfBin, rightLostMass);
                            }
                        }
                        surf.hasSnow = std::any_of(surf.heights.begin(), surf.heights.end(),
                                                   [](float h) { return h > 0.01f; });
                        ++surf.textureRevision;
                        m_accumulationDirty = true;
                    }
                }
            }
        }
        if (m_config.windowSnowEnabled && m_config.windowShakeAvalanche && (surf.hasSnow || m_computeMode) &&
            surf.shakeEnergy >= 2.2f && surf.shakeCooldown <= 0.0f) {
            // Flush parked slide-off buffers into clumps rather than clearing them so buffered
            // mass stays conserved (and never lingers under the avalanche's cleared row).
            flushSurfaceSlideBuffers(surf, surfaceIdx);
            if (m_computeMode) {
                surf.pendingAvalancheVx = vx;
                spawnAvalancheFromHeights(
                    surf,
                    surfaceIdx,
                    surf.hasSnow ? surf.heights.data() : nullptr,
                    surf.hasSnow ? static_cast<int>(surf.heights.size()) : 0,
                    vx,
                    !surf.hasSnow);
                surf.pendingGpuAvalanche = true;
            } else {
                spawnClumpsFromWindowRow(surf,
                                         surfaceIdx,
                                         surf.heights.data(),
                                         static_cast<int>(surf.heights.size()),
                                         surf.localY);
                spawnAvalancheFromHeights(
                    surf,
                    surfaceIdx,
                    surf.heights.data(),
                    static_cast<int>(surf.heights.size()),
                    vx,
                    false);
            }
            std::fill(surf.heights.begin(), surf.heights.end(), 0.0f);
            surf.hasSnow = false;
            surf.icicleGrowth = 0.0f;
            ++surf.textureRevision;
            surf.shakeEnergy = 0.0f;
            surf.shakeCooldown = 1.8f;
        }
    } else if (dtSinceLast > 0.35f) {
        // Avoid damping velocity across brief 144Hz turnaround pauses; only reset after a real pause
        surf.lastVx = 0.0f;
        surf.lastVy = 0.0f;
        surf.lastNonZeroVx = 0.0f;
        surf.lastNonZeroVy = 0.0f;
        surf.shakeEnergy = 0.0f;
    }
}

void SnowSimulation::setWindowsGlobal(const QVector<WindowSurfaceInfo> &windows)
{
    if (windows == m_lastWindows) {
        return;
    }
    m_lastWindows = windows;

    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());

    // Fast path for smooth drags: update existing surface geometry in-place without reallocating
    const size_t expectedSize = 1 + static_cast<size_t>(windows.size()) + (m_cursorCapActive ? 1 : 0);
    if (!m_surfaces.empty() && m_surfaces.size() == expectedSize &&
        windows.size() <= kMaxSurfaces - 2) {
        bool canFastUpdate = true;
        for (int i = 0; i < windows.size(); ++i) {
            const WindowSurfaceInfo &w = windows[i];
            const AccumSurface &surf = m_surfaces[1 + static_cast<size_t>(i)];
            const float unclippedX1 = static_cast<float>(w.rect.left() - m_screenRect.x());
            const float clippedX1 = std::max(0.0f, unclippedX1);
            const float clippedX2 = std::min(monW, static_cast<float>(w.rect.right() - m_screenRect.x()));
            const float clippedW = clippedX2 - clippedX1;
            const float localY = static_cast<float>(w.rect.top() - m_screenRect.y());
            const float localBottom = static_cast<float>(w.rect.bottom() - m_screenRect.y());
            if (clippedX2 <= 0.0f || clippedX1 >= monW || localBottom <= 0.0f || localY >= monH ||
                clippedW < 24.0f || localY < 2.0f || localY > monH - 6.0f) {
                canFastUpdate = false;
                break;
            }
            const int bins = std::clamp(
                static_cast<int>(std::ceil(clippedW / static_cast<float>(kBinWidthPx))),
                2,
                m_maxBins);
            const int clipBinOffset = std::max(
                0, qRound((clippedX1 - unclippedX1) / static_cast<float>(kBinWidthPx)));
            if (surf.kind != SurfaceKind::Window || surf.id != w.id ||
                bins != static_cast<int>(surf.heights.size()) ||
                clipBinOffset != surf.clipBinOffset) {
                canFastUpdate = false;
                break;
            }
        }
        if (canFastUpdate) {
            for (int i = 0; i < windows.size(); ++i) {
                const WindowSurfaceInfo &w = windows[i];
                const size_t idx = 1 + static_cast<size_t>(i);
                AccumSurface &surf = m_surfaces[idx];
                const float unclippedX1 = static_cast<float>(w.rect.left() - m_screenRect.x());
                const float unclippedW = static_cast<float>(w.rect.width());
                const float clippedX1 = std::max(0.0f, unclippedX1);
                const float clippedX2 = std::min(monW, static_cast<float>(w.rect.right() - m_screenRect.x()));
                const float localY = static_cast<float>(w.rect.top() - m_screenRect.y());
                const float dx = w.hasPrevious
                                     ? static_cast<float>(w.delta.x())
                                     : (unclippedX1 - surf.unclippedLocalX);
                const float dy = w.hasPrevious
                                     ? static_cast<float>(w.delta.y())
                                     : (localY - surf.localY);
                surf.localX = clippedX1;
                surf.localY = localY;
                surf.bottomLocalY = static_cast<float>(w.rect.bottom() - m_screenRect.y());
                surf.width = clippedX2 - clippedX1;
                surf.unclippedLocalX = unclippedX1;
                surf.unclippedWidth = unclippedW;
                surf.stackingOrder = w.stackingOrder;
                surf.isActive = w.isActive;
                surf.titlebarMask = w.titlebarMask;
                applyWindowMoveShake(surf, static_cast<int>(idx), dx, dy);
            }
            recomputeOcclusion();
            updateMinSurfaceBound();
            m_accumulationDirty = true;
            m_surfacesDirty = true;
            return;
        }
    }

    m_prevSurfacesScratch.clear();
    if (m_prevSurfacesScratch.capacity() < m_surfaces.size()) {
        m_prevSurfacesScratch.reserve(m_surfaces.size());
    }
    m_savedCursorHeightsScratch.clear();
    for (size_t i = 1; i < m_surfaces.size(); ++i) {
        if (m_surfaces[i].kind == SurfaceKind::CursorCap) {
            m_savedCursorHeightsScratch.swap(m_surfaces[i].heights);
            continue;
        }
        m_prevSurfacesScratch.emplace_back();
        PrevSurfState &prev = m_prevSurfacesScratch.back();
        prev.id = std::move(m_surfaces[i].id);
        prev.localX = m_surfaces[i].localX;
        prev.localY = m_surfaces[i].localY;
        prev.prevLocalY = m_surfaces[i].prevLocalY;
        prev.width = m_surfaces[i].width;
        prev.unclippedLocalX = m_surfaces[i].unclippedLocalX;
        prev.unclippedWidth = m_surfaces[i].unclippedWidth;
        prev.clipBinOffset = m_surfaces[i].clipBinOffset;
        prev.lastVx = m_surfaces[i].lastVx;
        prev.lastVy = m_surfaces[i].lastVy;
        prev.lastNonZeroVx = m_surfaces[i].lastNonZeroVx;
        prev.lastNonZeroVy = m_surfaces[i].lastNonZeroVy;
        prev.lastMoveTime = m_surfaces[i].lastMoveTime;
        prev.hasMoveTime = m_surfaces[i].hasMoveTime;
        prev.shakeEnergy = m_surfaces[i].shakeEnergy;
        prev.shakeCooldown = m_surfaces[i].shakeCooldown;
        prev.icicleGrowth = m_surfaces[i].icicleGrowth;
        prev.pendingGpuAvalanche = m_surfaces[i].pendingGpuAvalanche;
        prev.pendingAvalancheVx = m_surfaces[i].pendingAvalancheVx;
        prev.pendingGpuHeightWrite = m_surfaces[i].pendingGpuHeightWrite;
        prev.pendingGpuDragShedSigned = m_surfaces[i].pendingGpuDragShedSigned;
        prev.leftSpillAccum = m_surfaces[i].leftSpillAccum;
        prev.rightSpillAccum = m_surfaces[i].rightSpillAccum;
        prev.slideBuckets = m_surfaces[i].slideBuckets;
        prev.heights.swap(m_surfaces[i].heights);
    }

    if (m_surfaces.empty()) {
        updateBottomSurface();
    }
    m_surfaces.resize(1); // Keep bottom surface at index 0

    QStringList matchedWindowIds;
    matchedWindowIds.reserve(windows.size());
    for (const WindowSurfaceInfo &w : windows) {
        if (static_cast<int>(m_surfaces.size()) >= kMaxSurfaces - 1) {
            break;
        }

        const float localX1 = static_cast<float>(w.rect.left() - m_screenRect.x());
        const float localX2 = static_cast<float>(w.rect.right() - m_screenRect.x());
        const float localY = static_cast<float>(w.rect.top() - m_screenRect.y());
        const float localBottom = static_cast<float>(w.rect.bottom() - m_screenRect.y());

        if (localX2 <= 0.0f || localX1 >= monW || localBottom <= 0.0f || localY >= monH) {
            continue;
        }

        const float clippedX1 = std::max(0.0f, localX1);
        const float clippedX2 = std::min(monW, localX2);
        const float clippedW = clippedX2 - clippedX1;
        if (clippedW < 24.0f) {
            continue;
        }

        if (localY < 2.0f || localY > monH - 6.0f) {
            continue;
        }

        AccumSurface surf;
        surf.id = w.id;
        surf.kind = SurfaceKind::Window;
        surf.localX = clippedX1;
        surf.localY = localY;
        surf.prevLocalY = localY;
        surf.bottomLocalY = localBottom;
        surf.width = clippedW;
        surf.unclippedLocalX = localX1;
        surf.unclippedWidth = static_cast<float>(w.rect.width());
        surf.clipBinOffset = std::max(
            0, qRound((clippedX1 - localX1) / static_cast<float>(kBinWidthPx)));
        surf.stackingOrder = w.stackingOrder;
        surf.isActive = w.isActive;
        surf.titlebarMask = w.titlebarMask;

        const int bins = std::clamp(
            static_cast<int>(std::ceil(clippedW / static_cast<float>(kBinWidthPx))),
            2,
            m_maxBins);
        surf.heights.assign(bins, 0.0f);
        surf.visibility.assign(bins, 1.0f);

        const auto it = std::find_if(m_prevSurfacesScratch.begin(), m_prevSurfacesScratch.end(),
                                     [&w](const PrevSurfState &p) { return p.id == w.id; });
        const bool isNewWindow = (it == m_prevSurfacesScratch.end());
        if (!isNewWindow) {
            matchedWindowIds.push_back(w.id);
        }
        if (!isNewWindow && !it->heights.empty()) {
            double srcMass = 0.0;
            for (float h : it->heights) {
                srcMass += static_cast<double>(h);
            }
            const bool widthUnchanged = std::abs(surf.unclippedWidth - it->unclippedWidth) < 1.0f;
            if (widthUnchanged) {
                // Window width did not change; preserve parked slide-off buffers verbatim
                // (their local-X moments are relative to surf.localX, so moves stay aligned).
                surf.leftSpillAccum = it->leftSpillAccum;
                surf.rightSpillAccum = it->rightSpillAccum;
                surf.slideBuckets = it->slideBuckets;
            } else {
                // Width changed: flush edge accumulators into clumps at the new edge geometry,
                // and RESAMPLE the proportional 32-bucket array (same bucket indices, local-X
                // moments scaled by width ratio) instead of clearing it, so parked overflow
                // stays conserved and attached to the rescaled window.
                surf.leftSpillAccum = it->leftSpillAccum;
                surf.rightSpillAccum = it->rightSpillAccum;
                const float oldWidth = std::max(1.0f, it->width);
                const float newWidth = std::max(1.0f, surf.width);
                const float offsetScale = newWidth / oldWidth;
                for (int b = 0; b < kSlideBucketBins; ++b) {
                    surf.slideBuckets[static_cast<size_t>(b)] =
                        it->slideBuckets[static_cast<size_t>(b)];
                    surf.slideBuckets[static_cast<size_t>(b)].localXMoment *= offsetScale;
                }
                flushEdgeSpillAccumulators(surf, static_cast<int>(m_surfaces.size()));
            }
            if (widthUnchanged) {
                // Window width did not change; shift bins by integer clip offset rather than stretching
                const int binShift = surf.clipBinOffset - it->clipBinOffset;
                const int srcCount = static_cast<int>(it->heights.size());
                for (int b = 0; b < bins; ++b) {
                    const int srcBin = b + binShift;
                    if (srcBin >= 0 && srcBin < srcCount) {
                        surf.heights[static_cast<size_t>(b)] = it->heights[static_cast<size_t>(srcBin)];
                    }
                }
            } else {
                resampleHeights(it->heights, surf.heights);
            }
            double dstMass = 0.0;
            for (float h : surf.heights) {
                dstMass += static_cast<double>(h);
            }
            const double lostMass = srcMass - dstMass;
            // In compute mode the GPU owns height transforms (pass-2 resample / clipped-edge
            // routes) and the CPU heights may have just been synced from a GPU readback;
            // spawning resize-loss clumps here would double-count the lost mass.
            if (lostMass > 1e-4 && !m_computeMode) {
                const int perSurfaceIdx = static_cast<int>(m_surfaces.size());
                if (m_config.windowSlideEnabled) {
                    // A resize/move resample shrank or clipped snow off the top surface: turn the
                    // silently dropped height into visible falling clumps instead of losing it.
                    spawnResizeLossClumps(surf, perSurfaceIdx, static_cast<float>(lostMass));
                } else {
                    // Slide-off disabled: route the resampled loss onto the taskbar so it does
                    // not vanish. Spread it over the window span like the clump path does.
                    const int pieces = std::clamp(static_cast<int>(std::ceil(lostMass / 6.0)), 1, 4);
                    double remaining = lostMass;
                    for (int pi = 0; pi < pieces && remaining > 1e-6; ++pi) {
                        const double part = (pi + 1 == pieces)
                                                ? remaining
                                                : lostMass / static_cast<double>(pieces);
                        remaining -= part;
                        if (part <= 1e-6) {
                            continue;
                        }
                        const float u = (static_cast<float>(pi) + 0.5f) /
                                        static_cast<float>(pieces);
                        const float x = surf.localX + surf.width * (0.2f + 0.6f * u);
                        depositLossToBottom(x, static_cast<float>(part));
                    }
                }
            }
            surf.prevLocalY = it->prevLocalY;
            surf.hasSnow = std::any_of(surf.heights.begin(), surf.heights.end(),
                                       [](float h) { return h > 0.01f; });
            surf.icicleGrowth = it->icicleGrowth;
            surf.shakeCooldown = it->shakeCooldown;
            surf.lastVx = it->lastVx;
            surf.lastVy = it->lastVy;
            surf.lastNonZeroVx = it->lastNonZeroVx;
            surf.lastNonZeroVy = it->lastNonZeroVy;
            surf.lastMoveTime = it->lastMoveTime;
            surf.hasMoveTime = it->hasMoveTime;
            surf.shakeEnergy = it->shakeEnergy;
            surf.pendingGpuAvalanche = it->pendingGpuAvalanche;
            surf.pendingAvalancheVx = it->pendingAvalancheVx;
            surf.pendingGpuHeightWrite = it->pendingGpuHeightWrite;
            surf.pendingGpuDragShedSigned = it->pendingGpuDragShedSigned;
            const float dx = w.hasPrevious
                                 ? static_cast<float>(w.delta.x())
                                 : (localX1 - it->unclippedLocalX);
            const float dy = w.hasPrevious
                                 ? static_cast<float>(w.delta.y())
                                 : (localY - it->localY);
            applyWindowMoveShake(surf, static_cast<int>(m_surfaces.size()), dx, dy);
        } else if (isNewWindow && !m_initialWindowsSeeded && m_time < 2.5 &&
                   m_config.windowSnowEnabled && m_config.accumulationHeightLimit > 0.5f) {
            seedInitialSurfaceSnow(surf, 0.22f, 5.2f, localX1 * 0.37f);
        }

        m_surfaces.push_back(std::move(surf));
    }

    // Windows that vanished (closed, minimized or fully off-screen) must not take their
    // parked slide-off mass with them: flush their buffers as falling clumps (slide on)
    // or taskbar snow (slide off) so the mass stays conserved and visible.
    for (PrevSurfState &prev : m_prevSurfacesScratch) {
        if (prev.id.isEmpty() || matchedWindowIds.contains(prev.id)) {
            continue;
        }
        const double parkedMass = static_cast<double>(prev.leftSpillAccum + prev.rightSpillAccum);
        double bucketMass = 0.0;
        for (const SlideOverflowBucket &bucket : prev.slideBuckets) {
            bucketMass += static_cast<double>(bucket.mass);
        }
        if (parkedMass + bucketMass <= 1e-5) {
            continue;
        }
        const float surfLocalX = prev.localX;
        const float surfWidth = std::max(1.0f, prev.width);
        const float surfLocalY = prev.localY;
        if (m_config.windowSlideEnabled) {
            for (int b = 0; b < kSlideBucketBins; ++b) {
                const SlideOverflowBucket &bucket = prev.slideBuckets[static_cast<size_t>(b)];
                if (bucket.mass <= 1e-5f) {
                    continue;
                }
                float spawnOffsetX = bucket.mass > 1e-6f ? bucket.localXMoment / bucket.mass : 0.0f;
                if (!std::isfinite(spawnOffsetX)) {
                    spawnOffsetX = (static_cast<float>(b) + 0.5f) /
                                   static_cast<float>(kSlideBucketBins) * surfWidth;
                }
                const float x = std::clamp(surfLocalX + spawnOffsetX, surfLocalX,
                                           surfLocalX + surfWidth);
                const float bias = (b < kSlideBucketBins / 2) ? -18.0f : 18.0f;
                spawnSnowClumpRespectingCap(x, surfLocalY - 1.0f, bucket.mass, bias, 10.0f, -1);
            }
            if (prev.leftSpillAccum > 1e-5f) {
                const float halfBin = 0.5f * static_cast<float>(kBinWidthPx);
                spawnSnowClumpRespectingCap(surfLocalX + halfBin, surfLocalY - 0.5f,
                                            prev.leftSpillAccum, -28.0f, 10.0f, -1);
            }
            if (prev.rightSpillAccum > 1e-5f) {
                const float halfBin = 0.5f * static_cast<float>(kBinWidthPx);
                spawnSnowClumpRespectingCap(surfLocalX + surfWidth - halfBin, surfLocalY - 0.5f,
                                            prev.rightSpillAccum, 28.0f, 10.0f, -1);
            }
        } else {
            // Slide-off disabled: spread the vanished window's parked mass over its old
            // span onto the taskbar instead of silently deleting it.
            const double total = parkedMass + bucketMass;
            const int pieces = std::clamp(static_cast<int>(std::ceil(total / 6.0)), 1, 4);
            double remaining = total;
            for (int pi = 0; pi < pieces && remaining > 1e-6; ++pi) {
                const double part = (pi + 1 == pieces) ? remaining : total / static_cast<double>(pieces);
                remaining -= part;
                if (part <= 1e-6) {
                    continue;
                }
                const float u = (static_cast<float>(pi) + 0.5f) / static_cast<float>(pieces);
                const float x = surfLocalX + surfWidth * (0.2f + 0.6f * u);
                depositLossToBottom(x, static_cast<float>(part));
            }
        }
    }

    if (!m_initialWindowsSeeded && !windows.isEmpty()) {
        m_initialWindowsSeeded = true;
    }

    if (m_cursorCapActive) {
        if (appendCursorSurface()) {
            if (!m_savedCursorHeightsScratch.empty() && !m_surfaces.empty() &&
                m_surfaces.back().kind == SurfaceKind::CursorCap) {
                resampleHeights(m_savedCursorHeightsScratch, m_surfaces.back().heights);
                m_surfaces.back().hasSnow = std::any_of(m_surfaces.back().heights.begin(),
                                                         m_surfaces.back().heights.end(),
                                                         [](float h) { return h > 0.01f; });
            }
        } else {
            m_cursorCapActive = false;
        }
    }

    recomputeOcclusion();
    updateMinSurfaceBound();
    ++m_surfaceLayoutRevision;
    m_accumulationDirty = true;
    m_surfacesDirty = true;
}

void SnowSimulation::clearAccumulation()
{
    m_initialAccumSeeded = true;
    m_initialWindowsSeeded = true;
    for (AccumSurface &surf : m_surfaces) {
        std::fill(surf.heights.begin(), surf.heights.end(), 0.0f);
        surf.hasSnow = false;
        surf.icicleGrowth = 0.0f;
        surf.pendingGpuAvalanche = false;
        surf.pendingGpuHeightWrite = false;
        surf.pendingGpuDragShedSigned = 0.0f;
        surf.leftSpillAccum = 0.0f;
        surf.rightSpillAccum = 0.0f;
        for (SlideOverflowBucket &bucket : surf.slideBuckets) {
            bucket = SlideOverflowBucket{};
        }
        ++surf.textureRevision;
    }
    m_pendingGpuDeposits.clear();
    m_gpuDepositCarry.clear();
    m_clumps.clear();
    m_totalClumpMassSpawned = 0.0f;
    m_snowballs.clear();
    m_totalSnowballCraterMass = 0.0f;
    m_topIcicleGrowth = 0.0f;
    m_hasAccumulatedSnow = false;
    m_accumulationDirty = true;
    m_clearAccumRequested = true;
}

QJsonObject SnowSimulation::exportAccumulationState() const
{
    QJsonObject state;
    state[QStringLiteral("schemaVersion")] = 1;
    QJsonObject screen;
    screen[QStringLiteral("x")] = m_screenRect.x();
    screen[QStringLiteral("y")] = m_screenRect.y();
    screen[QStringLiteral("width")] = m_screenRect.width();
    screen[QStringLiteral("height")] = m_screenRect.height();
    state[QStringLiteral("screen")] = screen;

    QJsonArray surfacesArr;
    for (const AccumSurface &surf : m_surfaces) {
        QJsonObject entry;
        entry[QStringLiteral("kind")] = static_cast<int>(surf.kind);
        entry[QStringLiteral("id")] = surf.id;
        entry[QStringLiteral("localX")] = static_cast<double>(surf.localX);
        entry[QStringLiteral("localY")] = static_cast<double>(surf.localY);
        entry[QStringLiteral("width")] = static_cast<double>(surf.width);
        QJsonArray heightsArr;
        for (float h : surf.heights) {
            heightsArr.append(static_cast<double>(h));
        }
        entry[QStringLiteral("heights")] = heightsArr;
        entry[QStringLiteral("hasSnow")] = surf.hasSnow;
        entry[QStringLiteral("icicleGrowth")] = static_cast<double>(surf.icicleGrowth);
        entry[QStringLiteral("leftSpillAccum")] = static_cast<double>(surf.leftSpillAccum);
        entry[QStringLiteral("rightSpillAccum")] = static_cast<double>(surf.rightSpillAccum);
        QJsonArray bucketsArr;
        for (const SlideOverflowBucket &bucket : surf.slideBuckets) {
            QJsonObject bo;
            bo[QStringLiteral("mass")] = static_cast<double>(bucket.mass);
            bo[QStringLiteral("localXMoment")] = static_cast<double>(bucket.localXMoment);
            bo[QStringLiteral("topH")] = static_cast<double>(bucket.topH);
            bucketsArr.append(bo);
        }
        entry[QStringLiteral("slideBuckets")] = bucketsArr;
        surfacesArr.append(entry);
    }
    state[QStringLiteral("surfaces")] = surfacesArr;

    QJsonArray clumpsArr;
    for (const SnowClump &c : m_clumps) {
        QJsonObject co;
        co[QStringLiteral("x")] = static_cast<double>(c.x);
        co[QStringLiteral("y")] = static_cast<double>(c.y);
        co[QStringLiteral("vx")] = static_cast<double>(c.vx);
        co[QStringLiteral("vy")] = static_cast<double>(c.vy);
        co[QStringLiteral("mass")] = static_cast<double>(c.mass);
        co[QStringLiteral("sourceSurface")] = c.sourceSurface;
        clumpsArr.append(co);
    }
    state[QStringLiteral("clumps")] = clumpsArr;
    return state;
}

int SnowSimulation::importAccumulationState(const QJsonObject &state, const SnowConfig &cfg)
{
    if (state.isEmpty() || state.value(QStringLiteral("schemaVersion")).toInt(0) != 1) {
        return 0;
    }
    SnowConfig active = cfg;
    active.clamp();
    if (active.accumulationHeightLimit <= 0.1f) {
        return 0;
    }
    const float bottomLimit = active.accumulationHeightLimit;
    const float windowLimit = (active.windowPileHeightLimit > 0.5f)
                                  ? active.windowPileHeightLimit
                                  : active.accumulationHeightLimit;
    const QJsonArray surfacesArr = state.value(QStringLiteral("surfaces")).toArray();
    if (surfacesArr.isEmpty()) {
        return 0;
    }

    const int surfaceCount = static_cast<int>(m_surfaces.size());
    std::vector<char> matched(static_cast<size_t>(std::max(0, surfaceCount)), 0);
    int restoredSurfaces = 0;

    auto readNonNegative = [](const QJsonObject &obj, const char *key) -> float {
        const double v = obj.value(QString::fromLatin1(key)).toDouble(0.0);
        if (!std::isfinite(v) || v <= 0.0) {
            return 0.0f;
        }
        return static_cast<float>(v);
    };

    for (const QJsonValue &sv : surfacesArr) {
        if (!sv.isObject()) {
            continue;
        }
        const QJsonObject entry = sv.toObject();
        const int kindInt = entry.value(QStringLiteral("kind")).toInt(-1);
        if (kindInt < 0 || kindInt > 2) {
            continue;
        }
        const SurfaceKind kind = static_cast<SurfaceKind>(kindInt);
        if (kind == SurfaceKind::CursorCap) {
            continue; // Cursor cap is transient and never restored across restarts.
        }
        if (kind == SurfaceKind::Window && !active.windowSnowEnabled) {
            continue; // Window snow disabled: do not resurrect stale window piles.
        }
        const QString storedId = entry.value(QStringLiteral("id")).toString();
        const float storedLocalY = static_cast<float>(entry.value(QStringLiteral("localY")).toDouble(0.0));
        const float storedWidth = static_cast<float>(entry.value(QStringLiteral("width")).toDouble(0.0));
        const float lineLimit = (kind == SurfaceKind::Window) ? windowLimit : bottomLimit;
        if (lineLimit <= 0.0f) {
            continue;
        }

        int matchIdx = -1;
        if (kind == SurfaceKind::Bottom) {
            for (int i = 0; i < surfaceCount; ++i) {
                if (!matched[static_cast<size_t>(i)] &&
                    m_surfaces[static_cast<size_t>(i)].kind == SurfaceKind::Bottom) {
                    matchIdx = i;
                    break;
                }
            }
        } else {
            // Window match priority: exact window id first.
            if (!storedId.isEmpty()) {
                for (int i = 0; i < surfaceCount; ++i) {
                    const AccumSurface &candidate = m_surfaces[static_cast<size_t>(i)];
                    if (!matched[static_cast<size_t>(i)] &&
                        candidate.kind == SurfaceKind::Window && candidate.id == storedId) {
                        matchIdx = i;
                        break;
                    }
                }
            }
            // Fallback tolerance match by localY + width within 2 px (id changed/churned).
            if (matchIdx < 0) {
                float bestScore = std::numeric_limits<float>::max();
                for (int i = 0; i < surfaceCount; ++i) {
                    const AccumSurface &candidate = m_surfaces[static_cast<size_t>(i)];
                    if (matched[static_cast<size_t>(i)] || candidate.kind != SurfaceKind::Window) {
                        continue;
                    }
                    const float dy = std::abs(candidate.localY - storedLocalY);
                    const float dw = std::abs(candidate.width - storedWidth);
                    if (dy <= 2.0f && dw <= 2.0f && (dy + dw) < bestScore) {
                        bestScore = dy + dw;
                        matchIdx = i;
                    }
                }
            }
        }
        if (matchIdx < 0) {
            // Window no longer exists / layout mismatch: drop the stored snow, never route
            // it to the taskbar.
            continue;
        }

        AccumSurface &surf = m_surfaces[static_cast<size_t>(matchIdx)];
        const QJsonArray heightsArr = entry.value(QStringLiteral("heights")).toArray();
        if (heightsArr.isEmpty() || surf.heights.empty()) {
            continue;
        }
        std::vector<float> restored(heightsArr.size(), 0.0f);
        for (int b = 0; b < static_cast<int>(heightsArr.size()); ++b) {
            const double v = heightsArr.at(b).toDouble(0.0);
            restored[static_cast<size_t>(b)] =
                std::isfinite(v) ? static_cast<float>(v) : 0.0f;
        }
        if (restored.size() != surf.heights.size()) {
            std::vector<float> resampled(surf.heights.size(), 0.0f);
            resampleHeights(restored, resampled);
            restored.swap(resampled);
        }
        bool anySnow = false;
        for (size_t b = 0; b < surf.heights.size(); ++b) {
            float h = restored[b];
            if (!std::isfinite(h)) {
                h = 0.0f;
            }
            h = std::clamp(h, 0.0f, lineLimit);
            surf.heights[b] = h;
            if (h > 0.01f) {
                anySnow = true;
            }
        }
        surf.hasSnow = anySnow;
        const double icicle = entry.value(QStringLiteral("icicleGrowth")).toDouble(0.0);
        surf.icicleGrowth = std::isfinite(icicle)
                                ? std::clamp(static_cast<float>(icicle), 0.0f, 1.0f)
                                : 0.0f;
        surf.leftSpillAccum = readNonNegative(entry, "leftSpillAccum");
        surf.rightSpillAccum = readNonNegative(entry, "rightSpillAccum");

        const float widthScale =
            (storedWidth > 0.5f && surf.width > 0.5f)
                ? (surf.width / storedWidth)
                : 1.0f;
        for (SlideOverflowBucket &bucket : surf.slideBuckets) {
            bucket = SlideOverflowBucket{};
        }
        const QJsonArray bucketsArr = entry.value(QStringLiteral("slideBuckets")).toArray();
        const int bucketCount =
            std::min<int>(kSlideBucketBins, static_cast<int>(bucketsArr.size()));
        for (int b = 0; b < bucketCount; ++b) {
            if (!bucketsArr.at(b).isObject()) {
                continue;
            }
            const QJsonObject bo = bucketsArr.at(b).toObject();
            SlideOverflowBucket &bucket = surf.slideBuckets[static_cast<size_t>(b)];
            bucket.mass = readNonNegative(bo, "mass");
            const double moment = bo.value(QStringLiteral("localXMoment")).toDouble(0.0);
            bucket.localXMoment = std::isfinite(moment)
                                      ? static_cast<float>(moment) * widthScale
                                      : 0.0f;
            bucket.topH = readNonNegative(bo, "topH");
        }
        surf.pendingGpuAvalanche = false;
        surf.pendingGpuHeightWrite = m_computeMode;
        surf.pendingGpuDragShedSigned = 0.0f;
        ++surf.textureRevision;
        matched[static_cast<size_t>(matchIdx)] = 1;
        ++restoredSurfaces;
    }

    if (restoredSurfaces <= 0) {
        return 0;
    }

    m_clumps.clear();
    const QJsonArray clumpsArr = state.value(QStringLiteral("clumps")).toArray();
    const float slideScale = std::clamp(active.windowSlideScale,
                                        config_limits::kWindowSlideScaleMin,
                                        config_limits::kWindowSlideScaleMax);
    for (const QJsonValue &cv : clumpsArr) {
        if (m_clumps.size() >= kMaxSnowClumps) {
            break;
        }
        if (!cv.isObject()) {
            continue;
        }
        const QJsonObject co = cv.toObject();
        const double x = co.value(QStringLiteral("x")).toDouble(0.0);
        const double y = co.value(QStringLiteral("y")).toDouble(0.0);
        const double vx = co.value(QStringLiteral("vx")).toDouble(0.0);
        const double vy = co.value(QStringLiteral("vy")).toDouble(0.0);
        const double mass = co.value(QStringLiteral("mass")).toDouble(0.0);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(vx) ||
            !std::isfinite(vy) || !std::isfinite(mass) || mass <= 1e-5) {
            continue;
        }
        SnowClump c;
        c.x = static_cast<float>(x);
        c.y = static_cast<float>(y);
        c.vx = static_cast<float>(vx);
        c.vy = static_cast<float>(vy);
        c.mass = static_cast<float>(mass);
        c.size = clumpSizeForMass(c.mass, slideScale);
        int source = co.value(QStringLiteral("sourceSurface")).toInt(-1);
        if (source < -1 || source >= surfaceCount) {
            source = -1;
        }
        c.sourceSurface = source;
        m_clumps.push_back(c);
    }

    bool anySnow = !m_clumps.empty();
    for (const AccumSurface &surf : m_surfaces) {
        if (surf.hasSnow) {
            anySnow = true;
            break;
        }
    }
    m_hasAccumulatedSnow = anySnow;
    // Suppress the initial-seed fallback for restored surfaces.
    m_initialAccumSeeded = true;
    m_initialWindowsSeeded = true;
    m_accumulationDirty = true;
    m_surfacesDirty = true;
    ++m_surfaceLayoutRevision;
    return restoredSurfaces;
}

void SnowSimulation::spawnDecorPuff(float x, float y, float width, int count)
{
    spawnBurstFlakes(x, y, width, std::clamp(count, 1, 12), 0.75f, false, 0.0f);
}

void SnowSimulation::triggerGust()
{
    if (effectiveWindStrength() <= 0.05f || m_config.windMode == 3) {
        return;
    }
    if (m_config.windMode == 1) {
        m_gustDir = 1.0f;
    } else if (m_config.windMode == 2) {
        m_gustDir = -1.0f;
    } else {
        m_gustDir = -m_gustDir;
    }
    m_activeGustStrength = 1.0f;
    m_gustDuration = 3.8f;
    m_gustTimer = m_gustDuration;
}

void SnowSimulation::updateBottomSurface()
{
    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());
    const float bottomY = (m_config.autoDetectTaskbar && m_hasDetectedTaskbar)
                              ? std::clamp(m_detectedTaskbarY, 16.0f, monH)
                              : std::clamp(monH - static_cast<float>(m_config.taskbarOffset), 16.0f, monH);

    if (m_surfaces.empty()) {
        AccumSurface bottom;
        bottom.id = QStringLiteral("__bottom__");
        bottom.kind = SurfaceKind::Bottom;
        bottom.stackingOrder = -1000000;
        m_surfaces.push_back(std::move(bottom));
    }

    AccumSurface &bottom = m_surfaces[0];
    bottom.kind = SurfaceKind::Bottom;
    bottom.localX = 0.0f;
    bottom.localY = bottomY;
    bottom.prevLocalY = bottomY;
    bottom.width = monW;
    bottom.unclippedLocalX = 0.0f;
    bottom.unclippedWidth = monW;

    const int bins = std::max(32, m_maxBins);
    if (static_cast<int>(bottom.heights.size()) != bins) {
        std::vector<float> resized(bins, 0.0f);
        if (!bottom.heights.empty()) {
            resampleHeights(bottom.heights, resized);
        }
        bottom.heights = std::move(resized);
    }
    bottom.visibility.assign(bins, 1.0f);
    seedInitialBottomIfNeeded();
    ++bottom.textureRevision;
    ++m_surfaceLayoutRevision;
    updateMinSurfaceBound();
    m_accumulationDirty = true;
    m_surfacesDirty = true;
}

void SnowSimulation::updateMinSurfaceBound()
{
    float minY = static_cast<float>(m_screenRect.height());
    for (const AccumSurface &surf : m_surfaces) {
        minY = std::min(minY, surf.localY);
    }
    const float maxLimit =
        std::max(m_config.accumulationHeightLimit, effectiveWindowPileHeightLimit());
    m_minSurfaceY = minY - maxLimit - 4.0f;
}

void SnowSimulation::recomputeOcclusion()
{
    const float monX = static_cast<float>(m_screenRect.x());
    const float monY = static_cast<float>(m_screenRect.y());
    bool anyVisChanged = false;

    for (size_t i = 1; i < m_surfaces.size(); ++i) {
        AccumSurface &surf = m_surfaces[i];
        const int bins = static_cast<int>(surf.heights.size());
        if (bins <= 0) {
            continue;
        }
        m_visScratch.assign(static_cast<size_t>(bins), 1.0f);

        const float py = surf.localY;
        const float pBotY = surf.bottomLocalY;
        surf.topExposedSpans.clear();
        surf.bottomExposedSpans.clear();
        if (surf.kind == SurfaceKind::Window && surf.width > 12.0f) {
            if (py >= 2.0f && py < static_cast<float>(m_screenRect.height()) - 6.0f) {
                surf.topExposedSpans.push_back(ExposedSpan{surf.localX, surf.localX + surf.width});
            }
            if (pBotY > 8.0f && pBotY < static_cast<float>(m_screenRect.height()) - 24.0f) {
                surf.bottomExposedSpans.push_back(ExposedSpan{surf.localX, surf.localX + surf.width});
            }
        }
        auto clipSpans = [&](std::vector<ExposedSpan> &spans, float hx1, float hx2) {
            m_occlusionScratch.clear();
            for (const ExposedSpan &sp : spans) {
                if (hx2 <= sp.x1 || hx1 >= sp.x2) {
                    m_occlusionScratch.push_back(sp);
                } else {
                    if (hx1 - sp.x1 >= 12.0f) {
                        m_occlusionScratch.push_back(ExposedSpan{sp.x1, hx1});
                    }
                    if (sp.x2 - hx2 >= 12.0f) {
                        m_occlusionScratch.push_back(ExposedSpan{hx2, sp.x2});
                    }
                }
            }
            spans.swap(m_occlusionScratch);
        };
        const float invBinW = 1.0f / static_cast<float>(kBinWidthPx);
        for (const WindowSurfaceInfo &w : m_lastWindows) {
            if (w.stackingOrder <= surf.stackingOrder) {
                continue;
            }
            const float hy1 = static_cast<float>(w.rect.top() - monY);
            const float hy2 = static_cast<float>(w.rect.bottom() - monY);
            const float hx1 = static_cast<float>(w.rect.left() - monX);
            const float hx2 = static_cast<float>(w.rect.right() - monX);
            if (!surf.topExposedSpans.empty() && py >= hy1 - 1.0f && py <= hy2 + 1.0f && hx2 > hx1) {
                clipSpans(surf.topExposedSpans, hx1, hx2);
            }
            if (!surf.bottomExposedSpans.empty() && pBotY >= hy1 - 1.0f && pBotY <= hy2 + 1.0f && hx2 > hx1) {
                clipSpans(surf.bottomExposedSpans, hx1, hx2);
            }
            if (py < hy1 - 2.0f || py > hy2) {
                continue;
            }
            if (hx2 < surf.localX || hx1 > surf.localX + surf.width) {
                continue;
            }
            const int bStart = std::clamp(
                static_cast<int>(std::ceil((hx1 - surf.localX) * invBinW - 0.5f)),
                0, bins);
            const int bEnd = std::clamp(
                static_cast<int>(std::floor((hx2 - surf.localX) * invBinW - 0.5f)) + 1,
                0, bins);
            if (bEnd > bStart) {
                std::fill(m_visScratch.begin() + bStart, m_visScratch.begin() + bEnd, 0.0f);
            }
        }
        if (m_visScratch != surf.visibility) {
            surf.visibility.swap(m_visScratch);
            ++surf.textureRevision;
            anyVisChanged = true;
        }
        surf.bottomVisible = !surf.bottomExposedSpans.empty();
    }
    if (anyVisChanged) {
        ++m_visibilityRevision;
    }
}

void SnowSimulation::packSparkleInstance(const SparkleParticle &s, SnowInstanceData &out) const
{
    const float t = s.life / std::max(0.01f, s.maxLife);
    out.x = s.x;
    out.y = s.y;
    out.size = s.isSnowClump ? s.size : (s.size * (1.0f - 0.35f * t));
    out.rotation = s.rotation;
    out.alpha = s.fallsToGround ? 0.88f : (1.0f - t) * (s.isSnowClump ? 0.88f : 0.95f);
    out.softness = (s.confettiType > 0) ? std::cos(s.rotation * 2.7f)
                                        : (s.isSnowClump ? 0.72f : 0.5f);
    out.spriteIndex = s.isSnowClump
                          ? ((s.phase / 6.2831853f) * static_cast<float>(std::max(8, m_spriteCount)))
                          : s.phase;
    out.depth = (s.confettiType > 0) ? -static_cast<float>(s.confettiType + 1)
                                     : (s.isSnowClump ? 0.85f : -1.0f);
}

void SnowSimulation::syncCpuInstances()
{
    const size_t flakeCount = static_cast<size_t>(std::clamp(
        m_activeParticleCount, 0, static_cast<int>(m_particles.size())));
    m_instances.resize(flakeCount + m_sparkles.size());
    const float parallaxFactor = m_config.parallaxDepth;
    const float flakeScale = m_config.flakeScale;
    for (size_t i = 0; i < flakeCount; ++i) {
        const Particle &p = m_particles[i];
        SnowInstanceData &inst = m_instances[i];
        inst.x = p.x;
        inst.y = p.y;
        if (p.layer == 0) {
            inst.size = p.size * 0.78f * flakeScale;
        } else {
            const float depthScale =
                std::clamp(0.55f + (p.depth - 0.55f) * parallaxFactor, 0.20f, 1.35f);
            inst.size = p.size * (0.72f + 0.28f * depthScale) * flakeScale;
        }
        inst.rotation = p.rotation;
        inst.alpha = p.alpha;
        inst.softness = p.softness;
        inst.spriteIndex = p.spriteIndex;
        inst.depth = p.depth;
    }
    for (size_t i = 0; i < m_sparkles.size(); ++i) {
        packSparkleInstance(m_sparkles[i], m_instances[flakeCount + i]);
    }
    ++m_cpuInstancesRevision;
}

void SnowSimulation::rebuildParticlePool()
{
    const int targetCount = effectiveFlakeCount();
    const int poolCount = std::max(targetCount, maxParticlePoolCount());
    m_particles.assign(static_cast<size_t>(poolCount), Particle{});
    m_instances.reserve(static_cast<size_t>(poolCount) + 260);

    for (int i = 0; i < targetCount; ++i) {
        m_particles[static_cast<size_t>(i)] = spawnParticle(true);
    }
    // Keep microscopic layer-0 background flakes contiguous for branch-free CPU/GPU batching
    std::partition(m_particles.begin(),
                   m_particles.begin() + static_cast<std::ptrdiff_t>(targetCount),
                   [](const Particle &p) { return p.layer == 0; });

    // Pre-populate the rest of the fixed pool (for weather/adaptive density ramps) without
    // perturbing the shared RNG stream: default-config active particles must match the old
    // behavior bit-for-bit.
    if (poolCount > targetCount) {
        const std::mt19937 savedRng = m_rng;
        for (int i = targetCount; i < poolCount; ++i) {
            m_particles[static_cast<size_t>(i)] = spawnParticle(true);
        }
        m_rng = savedRng;
    }

    m_activeParticleCount = targetCount;

    // Seed the instance buffer from the initial particle state so a paused startup still renders
    // the spawned snowflakes before the first simulation step runs.
    syncCpuInstances();
    m_particlePoolDirty = true;
}

SnowSimulation::Particle SnowSimulation::spawnParticle(bool randomY)
{
    const float layerPick = random01();
    int layer = 0;
    if (layerPick < 0.34f) layer = 0;
    else if (layerPick < 0.66f) layer = 1;
    else if (layerPick < 0.88f) layer = 2;
    else layer = 3;

    const float layerBaseDepth[4] = {0.10f, 0.38f, 0.68f, 0.96f};
    const float depth = (layer == 0)
                            ? layerBaseDepth[0]
                            : std::clamp(layerBaseDepth[layer] + (random01() - 0.5f) * 0.14f, 0.05f, 1.0f);

    Particle p;
    p.layer = layer;
    p.depth = depth;

    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());

    p.x = random01() * (monW + 80.0f) - 40.0f;

    const float sizeMin[4] = {2.4f, 4.2f, 6.8f, 10.5f};
    const float sizeMax[4] = {4.2f, 6.8f, 10.2f, 16.5f};
    p.size = sizeMin[layer] + random01() * (sizeMax[layer] - sizeMin[layer]);

    // Spread spawned flakes naturally across the screen when randomY is requested
    p.y = randomY ? (random01() * monH) : (-(p.size + 2.0f + random01() * 26.0f));

    const float speedMin[4] = {28.0f, 48.0f, 72.0f, 102.0f};
    const float speedMax[4] = {44.0f, 70.0f, 98.0f, 142.0f};
    p.baseSpeed = speedMin[layer] + random01() * (speedMax[layer] - speedMin[layer]);

    const float alphaMin[4] = {0.22f, 0.40f, 0.58f, 0.76f};
    const float alphaMax[4] = {0.38f, 0.60f, 0.82f, 0.96f};
    p.alpha = alphaMin[layer] + random01() * (alphaMax[layer] - alphaMin[layer]);

    const float softBase[4] = {0.80f, 0.36f, 0.28f, 0.62f};
    p.softness = (layer == 0)
                     ? softBase[0]
                     : std::clamp(softBase[layer] + (random01() - 0.5f) * 0.18f, 0.12f, 0.95f);

    p.phase = random01() * 6.2831853f;
    p.flutterFreq = 0.9f + random01() * 1.9f;
    p.flutterAmp = (16.0f + random01() * 32.0f) * (0.5f + 0.5f * depth);

    p.rotation = random01() * 6.2831853f;
    p.rotSpeed = (layer == 0) ? 0.0f : ((random01() - 0.5f) * (0.6f + 1.2f * depth));
    p.spriteIndex = static_cast<float>(static_cast<int>(random01() * static_cast<float>(m_spriteCount)));
    p.swirlSign = (std::sin(p.phase) >= 0.0f) ? 1.0f : -1.0f;

    p.vx = sampleWind(m_time, p.y);
    p.vy = p.baseSpeed * effectiveFallSpeed();
    return p;
}

void SnowSimulation::seedInitialSurfaceSnow(AccumSurface &surf,
                                            float avgFraction,
                                            float maxBasePx,
                                            float phaseSeed)
{
    const float surfLimit = surfacePileLimit(surf);
    if (m_config.accumulationHeightLimit <= 0.5f || surfLimit <= 0.5f || surf.heights.empty()) {
        return;
    }
    const int bins = static_cast<int>(surf.heights.size());
    const float baseH = std::min(surfLimit * avgFraction,
                                 std::min(maxBasePx, surfLimit));
    if (baseH <= 0.1f) {
        return;
    }
    for (int b = 0; b < bins; ++b) {
        const float x = static_cast<float>(b) * static_cast<float>(kBinWidthPx) + phaseSeed;
        const float wave = 0.5f + 0.28f * std::sin(x * 0.011f)
                                + 0.14f * std::sin(x * 0.031f + 1.3f)
                                + 0.08f * std::cos(x * 0.071f + 2.1f);
        surf.heights[static_cast<size_t>(b)] = std::clamp(
            baseH * (0.45f + 0.90f * wave),
            0.0f,
            surfLimit);
    }
    surf.hasSnow = true;
    ++surf.textureRevision;
    m_hasAccumulatedSnow = true;
    m_accumulationDirty = true;
    m_surfacesDirty = true;
}

void SnowSimulation::seedInitialBottomIfNeeded()
{
    if (m_initialAccumSeeded || m_hasAccumulatedSnow ||
        m_surfaces.empty() || m_screenRect.width() <= 1.0 ||
        m_config.accumulationHeightLimit <= 0.5f) {
        return;
    }
    seedInitialSurfaceSnow(m_surfaces[0], 0.22f, 5.2f, 0.0f);
    m_initialAccumSeeded = true;
    ++m_surfaceLayoutRevision;
}

void SnowSimulation::resetParticleToTop(Particle &p, float timeWindBase)
{
    const float monW = static_cast<float>(m_screenRect.width());
    p.x = random01() * (monW + 80.0f) - 40.0f;
    p.y = -p.size - random01() * 26.0f;
    p.vx = sampleWindAt(p.y, timeWindBase);
    p.vy = p.baseSpeed * effectiveFallSpeed();
}

void SnowSimulation::updateWeatherGust(float dt)
{
    // Update top-edge icicle growth
    if (m_config.iciclesEnabled && m_config.topIciclesEnabled && m_config.accumulationHeightLimit > 0.5f) {
        if (m_gustFactor < 0.25f && m_postGustMeltTimer <= 0.1f) {
            m_topIcicleGrowth = std::min(1.0f, m_topIcicleGrowth + dt * 0.025f);
        } else {
            m_topIcicleGrowth = std::max(0.15f, m_topIcicleGrowth - dt * 0.08f);
        }
    } else {
        m_topIcicleGrowth = std::max(0.0f, m_topIcicleGrowth - dt * 0.25f);
    }

    if (effectiveWindStrength() <= 0.05f || m_config.windMode == 3) {
        m_gustTimer = 0.0f;
        m_gustFactor = 0.0f;
        m_postGustMeltTimer = std::max(0.0f, m_postGustMeltTimer - dt);
        return;
    }

    if (m_gustTimer > 0.0f) {
        m_gustTimer -= dt;
        const float progress = 1.0f - std::clamp(m_gustTimer / std::max(0.1f, m_gustDuration), 0.0f, 1.0f);
        m_gustFactor = std::sin(progress * 3.14159265f) * m_activeGustStrength;
        if (m_gustTimer <= 0.0f) {
            m_gustTimer = 0.0f;
            m_gustFactor = 0.0f;
            m_postGustMeltTimer = 9.0f;
        }
    } else if (m_config.autoGustsEnabled) {
        // gustScale modulates gust frequency (higher = more frequent auto gusts).
        m_gustCooldown -= dt * m_weatherModifiers.gustScale;
        if (m_gustCooldown <= 0.0f) {
            if (m_config.windMode == 1) {
                m_gustDir = 1.0f;
            } else if (m_config.windMode == 2) {
                m_gustDir = -1.0f;
            } else {
                m_gustDir = (random01() < 0.5f) ? -1.0f : 1.0f;
            }
            m_activeGustStrength = m_config.autoGustStrength;
            m_gustDuration = m_config.autoGustDurationSec;
            m_gustTimer = m_gustDuration;
            // Keep the legacy +/-6 s random spread: default cooldown 32 -> 26 + rand*12.
            m_gustCooldown = m_config.autoGustCooldownSec - 6.0f + random01() * 12.0f;
        }
    }

    if (m_postGustMeltTimer > 0.0f) {
        m_postGustMeltTimer = std::max(0.0f, m_postGustMeltTimer - dt);
    }
}

float SnowSimulation::sampleTimeWindBase(double t) const
{
    if (m_config.windMode == 3) {
        return 6.0f * sinOfDouble(t * 0.14);
    }
    // Calm prevailing breeze + smooth slow direction shifts + soft gusts + periodic clearing gust
    float prevailing = 13.0f * sinOfDouble(t * 0.055 + 0.6) + 6.0f;
    if (m_config.windMode == 1) {
        prevailing = 26.0f + 9.0f * sinOfDouble(t * 0.09);
    } else if (m_config.windMode == 2) {
        prevailing = -26.0f + 9.0f * sinOfDouble(t * 0.09);
    }
    const float baseSway = 14.0f * sinOfDouble(t * 0.20) + 8.0f * sinOfDouble(t * 0.10 + 1.5707963267948966);
    const float gustLow = 24.0f * smoothValueNoise1D(t * 0.26);
    const float gustHigh = 10.0f * smoothValueNoise1D(t * 0.72 + 31.7);
    const float gustSweep = m_gustDir * 85.0f * m_gustFactor;
    return prevailing + baseSway + gustLow + gustHigh + gustSweep;
}

float SnowSimulation::sampleWindAt(float y, float timeWindBase) const
{
    const float verticalWave = 11.0f * sinOfDouble(m_time * 0.28 + static_cast<double>(y) * 0.0038);
    return (timeWindBase + verticalWave) * effectiveWindStrength();
}

float SnowSimulation::sampleWind(double t, float y) const
{
    const float verticalWave = 11.0f * sinOfDouble(t * 0.28 + static_cast<double>(y) * 0.0038);
    return (sampleTimeWindBase(t) + verticalWave) * effectiveWindStrength();
}

float SnowSimulation::random01()
{
    return static_cast<float>(m_rng() >> 8) * (1.0f / 16777216.0f);
}

int SnowSimulation::surfaceIndex(const AccumSurface &surf) const
{
    if (m_surfaces.empty()) {
        return -1;
    }
    const AccumSurface *base = m_surfaces.data();
    const AccumSurface *ptr = &surf;
    if (ptr < base || ptr >= base + m_surfaces.size()) {
        return -1;
    }
    return static_cast<int>(ptr - base);
}

float SnowSimulation::bufferedSlideMass() const
{
    double total = 0.0;
    for (const AccumSurface &surf : m_surfaces) {
        if (surf.kind != SurfaceKind::Window) {
            continue;
        }
        total += static_cast<double>(surf.leftSpillAccum) +
                 static_cast<double>(surf.rightSpillAccum);
        for (const SlideOverflowBucket &bucket : surf.slideBuckets) {
            total += static_cast<double>(bucket.mass);
        }
    }
    return static_cast<float>(total);
}

float SnowSimulation::slideSpawnThreshold() const
{
    const float scale = std::clamp(m_config.windowSlideScale,
                                   config_limits::kWindowSlideScaleMin,
                                   config_limits::kWindowSlideScaleMax);
    return kBaseSlideSpawnThreshold * scale;
}

float SnowSimulation::clumpSizeForMass(float mass, float scale) const
{
    return std::clamp(2.8f + std::sqrt(std::max(0.0f, mass)) * 1.35f, 2.8f, 16.0f) * scale;
}

void SnowSimulation::spawnSnowClumpRespectingCap(float x,
                                                 float y,
                                                 float mass,
                                                 float vx,
                                                 float vy,
                                                 int sourceSurfaceIdx)
{
    if (!m_config.windowSlideEnabled || mass <= 1e-5f) {
        return;
    }
    const float scale = std::clamp(m_config.windowSlideScale,
                                   config_limits::kWindowSlideScaleMin,
                                   config_limits::kWindowSlideScaleMax);
    const float maxClumpMass = std::max(1e-3f, kBaseMaxClumpMass * scale);
    float remaining = mass;
    while (remaining > 1e-5f) {
        if (m_clumps.size() >= kMaxSnowClumps) {
            // Pool full: let the capped merge/all-cap relief path handle the whole remainder
            // in one pass so powder puffs stay modest instead of splitting per chunk.
            spawnSnowClumpInternal(x, y, remaining, vx, vy, sourceSurfaceIdx);
            break;
        }
        const float chunk = std::min(remaining, maxClumpMass);
        spawnSnowClump(x, y, chunk, vx, vy, sourceSurfaceIdx);
        remaining -= chunk;
    }
}

void SnowSimulation::accumulateSurfaceSlideOverflow(AccumSurface &surf,
                                                     int surfIdx,
                                                     int bin,
                                                     float mass,
                                                     float topH)
{
    if (!m_config.windowSlideEnabled || surf.kind != SurfaceKind::Window || mass <= 1e-5f) {
        return;
    }
    const int bins = static_cast<int>(surf.heights.size());
    if (bins <= 0) {
        return;
    }
    const int clampedBin = std::clamp(bin, 0, bins - 1);
    const int bucketIdx = std::clamp(
        clampedBin * kSlideBucketBins / std::max(1, bins), 0, kSlideBucketBins - 1);
    SlideOverflowBucket &bucket = surf.slideBuckets[static_cast<size_t>(bucketIdx)];
    const float localOffsetX =
        (static_cast<float>(clampedBin) + 0.5f) * static_cast<float>(kBinWidthPx);
    bucket.mass += mass;
    bucket.localXMoment += localOffsetX * mass;
    bucket.topH = std::max(bucket.topH, topH);
    if (bucket.mass < slideSpawnThreshold()) {
        return;
    }
    float spawnOffsetX = localOffsetX;
    if (bucket.mass > 1e-5f) {
        spawnOffsetX = bucket.localXMoment / bucket.mass;
    }
    if (!std::isfinite(spawnOffsetX)) {
        spawnOffsetX = localOffsetX;
    }
    const float x = surf.localX + spawnOffsetX;
    const float y = surf.localY - bucket.topH - 0.5f;
    const float bias = (clampedBin < bins / 2) ? -18.0f : 18.0f;
    spawnSnowClumpRespectingCap(x, y, bucket.mass, bias, 10.0f, surfIdx);
    bucket = SlideOverflowBucket{};
}

void SnowSimulation::accumulateEdgeSpill(AccumSurface &surf,
                                         int surfIdx,
                                         bool rightEdge,
                                         float mass,
                                         float topH)
{
    if (!m_config.windowSlideEnabled || surf.kind != SurfaceKind::Window || mass <= 1e-5f) {
        return;
    }
    float &accum = rightEdge ? surf.rightSpillAccum : surf.leftSpillAccum;
    accum += mass;
    if (accum < slideSpawnThreshold()) {
        return;
    }
    const float halfBin = 0.5f * static_cast<float>(kBinWidthPx);
    const float x = rightEdge ? (surf.localX + surf.width - halfBin) : (surf.localX + halfBin);
    const float y = surf.localY - topH - 0.5f;
    const float vx = rightEdge ? 28.0f : -28.0f;
    spawnSnowClumpRespectingCap(x, y, accum, vx, 10.0f, surfIdx);
    accum = 0.0f;
}

void SnowSimulation::flushEdgeSpillAccumulators(AccumSurface &surf, int surfIdx)
{
    if (surf.leftSpillAccum <= 1e-5f && surf.rightSpillAccum <= 1e-5f) {
        return;
    }
    const float halfBin = 0.5f * static_cast<float>(kBinWidthPx);
    if (m_config.windowSlideEnabled && surf.kind == SurfaceKind::Window) {
        if (surf.leftSpillAccum > 1e-5f) {
            spawnSnowClumpRespectingCap(surf.localX + halfBin, surf.localY - 0.5f,
                                        surf.leftSpillAccum, -28.0f, 10.0f, surfIdx);
            surf.leftSpillAccum = 0.0f;
        }
        if (surf.rightSpillAccum > 1e-5f) {
            spawnSnowClumpRespectingCap(surf.localX + surf.width - halfBin, surf.localY - 0.5f,
                                        surf.rightSpillAccum, 28.0f, 10.0f, surfIdx);
            surf.rightSpillAccum = 0.0f;
        }
    } else {
        // Slide-off disabled: transfer the parked edge mass to the taskbar (with the
        // same 10% atmospheric loss as the edge-spill policy) instead of deleting it.
        if (surf.leftSpillAccum > 1e-5f) {
            depositLossToBottom(surf.localX + halfBin, surf.leftSpillAccum * 0.9f);
            surf.leftSpillAccum = 0.0f;
        }
        if (surf.rightSpillAccum > 1e-5f) {
            depositLossToBottom(surf.localX + surf.width - halfBin, surf.rightSpillAccum * 0.9f);
            surf.rightSpillAccum = 0.0f;
        }
    }
}

void SnowSimulation::flushSurfaceSlideBuffers(AccumSurface &surf, int surfIdx)
{
    if (surf.kind != SurfaceKind::Window) {
        for (SlideOverflowBucket &bucket : surf.slideBuckets) {
            bucket = SlideOverflowBucket{};
        }
        surf.leftSpillAccum = 0.0f;
        surf.rightSpillAccum = 0.0f;
        return;
    }
    const int bins = static_cast<int>(surf.heights.size());
    for (int b = 0; b < kSlideBucketBins; ++b) {
        SlideOverflowBucket &bucket = surf.slideBuckets[static_cast<size_t>(b)];
        if (bucket.mass <= 1e-5f) {
            bucket = SlideOverflowBucket{};
            continue;
        }
        if (m_config.windowSlideEnabled) {
            const int approxBin =
                bins > 0 ? std::clamp((b * bins) / kSlideBucketBins, 0, bins - 1) : 0;
            const float fallbackOffsetX =
                (static_cast<float>(approxBin) + 0.5f) * static_cast<float>(kBinWidthPx);
            float spawnOffsetX = bucket.localXMoment / bucket.mass;
            if (!std::isfinite(spawnOffsetX)) {
                spawnOffsetX = fallbackOffsetX;
            }
            const float x = std::clamp(surf.localX + spawnOffsetX, surf.localX,
                                       surf.localX + std::max(0.0f, surf.width));
            const float y = surf.localY - bucket.topH - 0.5f;
            const float bias = (approxBin < bins / 2) ? -18.0f : 18.0f;
            spawnSnowClumpRespectingCap(x, y, bucket.mass, bias, 10.0f, surfIdx);
        } else {
            // Slide-off disabled: the parked bucket mass has nowhere to slide, so land it
            // on the taskbar under the bucket position instead of silently deleting it.
            const int approxBin =
                bins > 0 ? std::clamp((b * bins) / kSlideBucketBins, 0, bins - 1) : 0;
            const float fallbackOffsetX =
                (static_cast<float>(approxBin) + 0.5f) * static_cast<float>(kBinWidthPx);
            float spawnOffsetX = bucket.mass > 1e-6f ? bucket.localXMoment / bucket.mass
                                                     : fallbackOffsetX;
            if (!std::isfinite(spawnOffsetX)) {
                spawnOffsetX = fallbackOffsetX;
            }
            const float x = std::clamp(surf.localX + spawnOffsetX, surf.localX,
                                       surf.localX + std::max(0.0f, surf.width));
            depositLossToBottom(x, bucket.mass);
        }
        bucket = SlideOverflowBucket{};
    }
    flushEdgeSpillAccumulators(surf, surfIdx);
}

void SnowSimulation::spawnSnowClump(float x,
                                    float y,
                                    float mass,
                                    float vx,
                                    float vy,
                                    int sourceSurfaceIdx)
{
    if (!m_config.windowSlideEnabled) {
        return;
    }
    spawnSnowClumpInternal(x, y, mass, vx, vy, sourceSurfaceIdx);
}

void SnowSimulation::spawnSnowClumpInternal(float x,
                                            float y,
                                            float mass,
                                            float vx,
                                            float vy,
                                            int sourceSurfaceIdx)
{
    if (mass <= 1e-5f) {
        return;
    }
    const float scale = std::clamp(m_config.windowSlideScale, config_limits::kWindowSlideScaleMin,
                                   config_limits::kWindowSlideScaleMax);
    const float maxClumpMass = kBaseMaxClumpMass * scale;
    const float monW = static_cast<float>(m_screenRect.width());

    if (m_clumps.size() >= kMaxSnowClumps) {
        // Bounded pool: composite excess mass into under-cap clumps. Prefer clumps in a
        // vertical band near the spawn point, ranked by squared 2D distance; fall back to
        // the nearest under-cap clump anywhere if none are in-band. Candidate ranking is
        // static during the cascade (clumps only fill up), so one O(n) scan + small sort
        // handles the whole partial merge (n <= 64).
        float remainingMass = mass;
        struct Candidate {
            size_t idx = 0;
            bool inBand = false;
            float distSq = 0.0f;
        };
        std::array<Candidate, kMaxSnowClumps> candidates{};
        size_t candidateCount = 0;
        const float band = 64.0f * scale;
        for (size_t i = 0; i < m_clumps.size(); ++i) {
            const SnowClump &c = m_clumps[i];
            if (c.mass >= maxClumpMass - 1e-4f) {
                continue;
            }
            const float dx = c.x - x;
            const float dy = c.y - y;
            candidates[candidateCount++] =
                Candidate{i, std::abs(dy) <= band, dx * dx + dy * dy};
        }
        std::sort(candidates.begin(),
                  candidates.begin() + static_cast<std::ptrdiff_t>(candidateCount),
                  [](const Candidate &a, const Candidate &b) {
                      if (a.inBand != b.inBand) {
                          return a.inBand;
                      }
                      if (a.distSq != b.distSq) {
                          return a.distSq < b.distSq;
                      }
                      return a.idx < b.idx;
                  });
        for (size_t ci = 0; ci < candidateCount && remainingMass > 1e-5f; ++ci) {
            SnowClump &dst = m_clumps[candidates[ci].idx];
            const float room = maxClumpMass - dst.mass;
            if (room <= 0.0f) {
                continue;
            }
            const float add = std::min(remainingMass, room);
            if (add <= 1e-6f) {
                continue;
            }
            dst.mass += add;
            dst.size = clumpSizeForMass(dst.mass, scale);
            m_totalClumpMassSpawned += add;
            remainingMass -= add;
        }
        if (remainingMass > 1e-5f) {
            // All clumps are at the mass cap: convert the unplaceable remainder into a light
            // puff of bottom-depositing powder with its deposit gain split evenly across a
            // modest 4 flakes at low speed. Never exceed the cap and never push mass back into
            // slideBuckets (which would re-trigger every frame). Once the sparkle pool is full
            // the remainder is dropped cleanly.
            constexpr int kPressurePowderFlakeCount = 4;
            constexpr float kPressurePowderSpeedScale = 0.55f;
            constexpr float kPressurePowderWidth = 18.0f;
            constexpr size_t kSparklePoolHardCap = 240;
            const int roomInSparklePool =
                m_sparkles.size() < kSparklePoolHardCap
                    ? static_cast<int>(kSparklePoolHardCap - m_sparkles.size())
                    : 0;
            const int flakeCount = std::min(kPressurePowderFlakeCount, roomInSparklePool);
            if (flakeCount > 0) {
                const float gainPerFlake = remainingMass / static_cast<float>(flakeCount);
                // spawnBurstFlakes uses random01() (m_rng); clump logic must leave the shared
                // particle RNG stream untouched, so snapshot/restore around the relief puff.
                std::mt19937 savedRng = m_rng;
                spawnBurstFlakes(x, y, kPressurePowderWidth, flakeCount,
                                 kPressurePowderSpeedScale, true, gainPerFlake);
                m_rng = savedRng;
            }
            remainingMass = 0.0f;
        }
        return;
    }

    SnowClump c;
    c.x = std::clamp(x, 0.0f, std::max(1.0f, monW));
    c.y = y;
    c.vx = vx + (clumpHash(x, y, m_time, 0) - 0.5f) * 14.0f;
    c.vy = vy + clumpHash(x, y, m_time, 1) * 14.0f;
    c.size = clumpSizeForMass(mass, scale);
    c.rotation = clumpHash(x, y, m_time, 2) * 6.2831853f;
    c.spin = (clumpHash(x, y, m_time, 3) - 0.5f) * 4.2f;
    c.mass = mass;
    c.sourceSurface = sourceSurfaceIdx;
    c.spriteIndex = static_cast<float>(static_cast<int>(
        clumpHash(x, y, m_time, 4) * static_cast<float>(std::max(8, m_spriteCount))));
    m_clumps.push_back(c);
    m_totalClumpMassSpawned += mass;
}

void SnowSimulation::spawnClumpsFromWindowRow(const AccumSurface &surf,
                                                int surfaceIdx,
                                                const float *heightsData,
                                                int heightCount,
                                                float yBase)
{
    if (!m_config.windowSlideEnabled || !heightsData || heightCount <= 0 || surf.width <= 0.0f) {
        return;
    }
    const int bins = std::min(heightCount,
                              surf.heights.empty() ? heightCount
                                                   : static_cast<int>(surf.heights.size()));
    if (bins <= 0) {
        return;
    }
    float totalMass = 0.0f;
    int nonZero = 0;
    for (int b = 0; b < bins; ++b) {
        const float h = heightsData[b];
        if (h > 0.02f) {
            totalMass += h;
            ++nonZero;
        }
    }
    if (totalMass <= 0.02f || nonZero <= 0) {
        return;
    }

    constexpr int kMaxPieces = 16;
    const int pieces = std::clamp(nonZero, 1, kMaxPieces);
    float accMass = 0.0f;
    float accMomentX = 0.0f;
    int accSampleBin = 0;
    int emittedPieces = 0;
    for (int b = 0; b < bins; ++b) {
        const float h = heightsData[b];
        if (h <= 0.02f) {
            continue;
        }
        const float binX = surf.localX + (static_cast<float>(b) + 0.5f) * static_cast<float>(kBinWidthPx);
        accMass += h;
        accMomentX += binX * h;
        accSampleBin = b;
        const float boundary = totalMass * static_cast<float>(emittedPieces + 1) /
                               static_cast<float>(pieces);
        if (emittedPieces < pieces - 1 && accMass >= boundary) {
            const float x = accMomentX / std::max(1e-5f, accMass);
            const float sampleH = std::clamp(heightsData[accSampleBin], 1.0f,
                                             std::max(1.0f, surfacePileLimit(surf)));
            const float sideBias = (x < surf.localX + surf.width * 0.5f) ? -14.0f : 14.0f;
            spawnSnowClump(x, yBase - sampleH - 0.5f, accMass, sideBias, 8.0f, surfaceIdx);
            ++emittedPieces;
            accMass = 0.0f;
            accMomentX = 0.0f;
        }
    }
    if (accMass > 1e-5f) {
        const float x = accMomentX / std::max(1e-5f, accMass);
        const float sampleH = std::clamp(heightsData[accSampleBin], 1.0f,
                                         std::max(1.0f, surfacePileLimit(surf)));
        const float sideBias = (x < surf.localX + surf.width * 0.5f) ? -14.0f : 14.0f;
        spawnSnowClump(x, yBase - sampleH - 0.5f, accMass, sideBias, 8.0f, surfaceIdx);
    }
}

void SnowSimulation::spawnResizeLossClumps(const AccumSurface &surf, int surfaceIdx, float lostMass)
{
    if (!m_config.windowSlideEnabled || lostMass <= 1e-4f || surf.width <= 0.0f) {
        return;
    }
    const int pieces = std::clamp(static_cast<int>(std::ceil(lostMass / 6.0f)), 1, 4);
    float remainingMass = lostMass;
    const int bins = static_cast<int>(surf.heights.size());
    for (int i = 0; i < pieces; ++i) {
        const float part = (i + 1 == pieces) ? remainingMass
                                             : lostMass / static_cast<float>(pieces);
        remainingMass -= part;
        if (part <= 1e-5f) {
            continue;
        }
        const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(pieces);
        const float x = surf.localX + surf.width * (0.2f + 0.6f * u);
        const int bin = bins > 0
                            ? std::clamp(static_cast<int>((x - surf.localX) /
                                                          static_cast<float>(kBinWidthPx)),
                                         0, bins - 1)
                            : 0;
        const float h = (bins > 0) ? std::clamp(surf.heights[static_cast<size_t>(bin)], 0.5f,
                                                std::max(0.5f, surfacePileLimit(surf)))
                                   : 1.0f;
        spawnSnowClump(x, surf.localY - h - 0.5f, part, (i & 1) ? 10.0f : -10.0f, 6.0f, surfaceIdx);
    }
}

float SnowSimulation::depositClumpMassToSurface(AccumSurface &surf, float worldX, float mass)
{
    const int bins = static_cast<int>(surf.heights.size());
    if (bins <= 0 || mass <= 0.0f) {
        return mass;
    }
    const float surfLimit = surfacePileLimit(surf);
    if (surfLimit <= 0.0f) {
        return mass;
    }
    const int centerBin = std::clamp(
        static_cast<int>((worldX - surf.localX) / static_cast<float>(kBinWidthPx)), 0, bins - 1);
    const int radius = std::clamp(
        static_cast<int>(std::ceil(2.0f + std::sqrt(std::max(0.0f, mass)) * 1.2f)), 2, 10);

    // Normalized smooth (raised-cosine) weights across d in [-radius, +radius], computed
    // per call. Shares for out-of-bounds or occluded bins are NOT renormalized onto in-bounds
    // bins so overhanging snow stays accounted and cascades past the edge naturally.
    constexpr float kPi = 3.14159265358979323846f;
    const float denom = static_cast<float>(radius + 1);
    float weightSum = 0.0f;
    for (int d = -radius; d <= radius; ++d) {
        weightSum += 0.5f * (1.0f + std::cos(kPi * static_cast<float>(d) / denom));
    }
    const float invWeightSum = 1.0f / std::max(1e-6f, weightSum);
    auto binVisible = [&surf](int nb) {
        return surf.visibility.size() <= static_cast<size_t>(nb) ||
               surf.visibility[static_cast<size_t>(nb)] >= 0.5f;
    };

    float overhangRemaining = 0.0f;
    float localSaturationRemaining = 0.0f;
    bool changed = false;
    for (int d = -radius; d <= radius; ++d) {
        const int nb = centerBin + d;
        const float rawWeight = 0.5f * (1.0f + std::cos(kPi * static_cast<float>(d) / denom));
        const float share = mass * rawWeight * invWeightSum;
        if (nb < 0 || nb >= bins || !binVisible(nb)) {
            overhangRemaining += share;
            continue;
        }
        const float room = std::max(0.0f, surfLimit - surf.heights[static_cast<size_t>(nb)]);
        const float add = std::min(share, room);
        if (add > 0.0f) {
            surf.heights[static_cast<size_t>(nb)] += add;
            changed = true;
        }
        localSaturationRemaining += share - add;
    }

    // Single bounded redistribution pass strictly inside the kernel support: spread locally
    // saturated share proportionally across unsaturated visible bins in [center-radius, center+radius].
    if (localSaturationRemaining > 1e-5f) {
        const int lo = std::max(0, centerBin - radius);
        const int hi = std::min(bins - 1, centerBin + radius);
        float totalRoom = 0.0f;
        int lastEligible = -1;
        for (int nb = lo; nb <= hi; ++nb) {
            if (!binVisible(nb)) {
                continue;
            }
            const float room = std::max(0.0f, surfLimit - surf.heights[static_cast<size_t>(nb)]);
            if (room > 1e-6f) {
                totalRoom += room;
                lastEligible = nb;
            }
        }
        if (totalRoom > 0.0f && lastEligible >= 0) {
            const float distribute = std::min(localSaturationRemaining, totalRoom);
            float distributed = 0.0f;
            for (int nb = lo; nb <= hi; ++nb) {
                if (!binVisible(nb)) {
                    continue;
                }
                const float room =
                    std::max(0.0f, surfLimit - surf.heights[static_cast<size_t>(nb)]);
                if (room <= 1e-6f) {
                    continue;
                }
                float add = distribute * (room / totalRoom);
                if (nb == lastEligible) {
                    add = distribute - distributed;
                }
                add = std::clamp(add, 0.0f, room);
                if (add > 0.0f) {
                    surf.heights[static_cast<size_t>(nb)] += add;
                    distributed += add;
                    changed = true;
                }
            }
            localSaturationRemaining -= distributed;
            if (localSaturationRemaining < 0.0f) {
                localSaturationRemaining = 0.0f;
            }
        }
    }

    if (changed) {
        surf.hasSnow = true;
        ++surf.textureRevision;
        m_hasAccumulatedSnow = true;
        m_accumulationDirty = true;
        if (m_computeMode) {
            surf.pendingGpuHeightWrite = true;
        }
    }
    return overhangRemaining + localSaturationRemaining;
}

void SnowSimulation::updateSnowClumps(float dt)
{
    if (m_clumps.empty() || dt <= 0.0f) {
        return;
    }
    dt = std::min(dt, 0.1f);
    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());
    const float timeWindBase = sampleTimeWindBase(m_time);
    const float gravity = 900.0f;
    const float maxFallSpeed = 420.0f + effectiveFallSpeed() * 140.0f;
    const float windBlend = std::clamp(1.5f * dt, 0.0f, 1.0f);

    for (size_t i = 0; i < m_clumps.size();) {
        SnowClump &c = m_clumps[i];
        const float prevY = c.y;
        const float windX = sampleWindAt(c.y, timeWindBase) * 0.85f;
        c.vx += (windX - c.vx) * windBlend;
        c.vy = std::min(c.vy + gravity * dt, maxFallSpeed);
        c.x += c.vx * dt;
        c.y += c.vy * dt;
        c.rotation += c.spin * dt;
        if (c.x < 0.0f) {
            c.x = 0.0f;
            if (c.vx < 0.0f) {
                c.vx = 0.0f;
            }
        } else if (c.x > monW) {
            c.x = monW;
            if (c.vx > 0.0f) {
                c.vx = 0.0f;
            }
        }

        int hitIdx = -1;
        float hitTopY = std::numeric_limits<float>::max();
        for (size_t s = 0; s < m_surfaces.size(); ++s) {
            const AccumSurface &surf = m_surfaces[s];
            if (static_cast<int>(s) == c.sourceSurface) {
                continue;
            }
            if (surf.kind == SurfaceKind::CursorCap) {
                continue;
            }
            if (surf.kind == SurfaceKind::Window && !m_config.windowSnowEnabled) {
                continue;
            }
            const int bins = static_cast<int>(surf.heights.size());
            if (bins <= 0) {
                continue;
            }
            if (c.x < surf.localX || c.x > surf.localX + surf.width) {
                continue;
            }
            const int bin = std::clamp(
                static_cast<int>((c.x - surf.localX) / static_cast<float>(kBinWidthPx)),
                0, bins - 1);
            if (surf.visibility.size() > static_cast<size_t>(bin) &&
                surf.visibility[static_cast<size_t>(bin)] < 0.5f) {
                continue;
            }
            const float topY = surf.localY - surf.heights[static_cast<size_t>(bin)];
            if (prevY <= topY + 0.5f && c.y >= topY && topY < hitTopY) {
                hitTopY = topY;
                hitIdx = static_cast<int>(s);
            }
        }

        if (hitIdx >= 0 || c.y > monH + 60.0f) {
            if (hitIdx < 0 && !m_surfaces.empty()) {
                hitIdx = 0;
            }
            if (hitIdx >= 0) {
                AccumSurface &hitSurf = m_surfaces[static_cast<size_t>(hitIdx)];
                const float remaining = depositClumpMassToSurface(hitSurf, c.x, c.mass);
                // Saturated/overhanging landing on an intermediate window keeps the remainder
                // alive as a smaller clump. Setting sourceSurface to the hit window makes the
                // next frame's hit test skip it, so the remainder falls through to the surface
                // below instead of bouncing forever. Bottom/floor hits always terminate.
                if (remaining > 0.01f && hitSurf.kind == SurfaceKind::Window) {
                    const float scale = std::clamp(m_config.windowSlideScale,
                                                   config_limits::kWindowSlideScaleMin,
                                                   config_limits::kWindowSlideScaleMax);
                    c.sourceSurface = hitIdx;
                    c.mass = remaining;
                    c.size = clumpSizeForMass(c.mass, scale);
                    c.vy *= 0.45f;
                    c.y = hitTopY + 1.0f;
                    ++i;
                    continue;
                }
            }
            m_clumps[i] = m_clumps.back();
            m_clumps.pop_back();
            continue;
        }
        ++i;
    }
}

bool SnowSimulation::throwSnowball(const SnowballLaunch &launch)
{
    if (!m_config.snowballEnabled || !launch.valid) {
        return false;
    }
    if (!std::isfinite(launch.x) || !std::isfinite(launch.y) ||
        !std::isfinite(launch.vx) || !std::isfinite(launch.vy)) {
        return false;
    }
    if (m_snowballs.size() >= SnowballPhysics::kMaxSnowballs) {
        return false;
    }
    const float monW = static_cast<float>(m_screenRect.width());
    Snowball b;
    b.x = std::clamp(launch.x, 0.0f, std::max(1.0f, monW));
    b.y = launch.y;
    b.vx = launch.vx;
    b.vy = launch.vy;
    SnowballPhysics::clampLaunchSpeed(b.vx, b.vy);
    const float fallbackRadius =
        SnowballPhysics::kBaseRadiusPx *
        std::clamp(m_config.snowballScale, config_limits::kSnowballScaleMin,
                   config_limits::kSnowballScaleMax);
    b.radius = std::clamp(launch.radius > 0.0f ? launch.radius : fallbackRadius, 3.0f, 48.0f);
    b.spin = (b.vx >= 0.0f ? 1.0f : -1.0f) * std::clamp(4.0f + std::abs(b.vx) * 0.004f, 4.0f, 14.0f);
    b.rotation = clumpHash(b.x, b.y, m_time, 6) * 6.2831853f;
    b.spriteIndex = static_cast<float>(static_cast<int>(
        clumpHash(b.x, b.y, m_time, 7) * static_cast<float>(std::max(8, m_spriteCount))));
    m_snowballs.push_back(b);
    return true;
}

void SnowSimulation::spawnCraterKnockoff(const AccumSurface &surf,
                                         float impactX,
                                         float impactY,
                                         float mass,
                                         const Snowball &ball)
{
    if (mass <= 1e-5f || surf.width <= 0.0f) {
        return;
    }
    const int surfIdx = surfaceIndex(surf);
    const int sourceSurface =
        (surf.kind == SurfaceKind::Bottom) ? -1 : surfIdx;
    const int pieces = std::clamp(static_cast<int>(std::ceil(mass / 6.0f)), 1, 4);
    float remaining = mass;
    for (int i = 0; i < pieces; ++i) {
        const float part = (i + 1 == pieces) ? remaining : mass / static_cast<float>(pieces);
        remaining -= part;
        if (part <= 1e-6f) {
            continue;
        }
        const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(pieces);
        const float offset = (u - 0.5f) * std::max(6.0f, ball.radius * 1.6f);
        const float x = std::clamp(impactX + offset, surf.localX, surf.localX + surf.width);
        const float vx = ball.vx * 0.30f + (u - 0.5f) * 90.0f;
        const float vy = -std::abs(ball.vy) * 0.16f - 24.0f - (1.0f - std::abs(u - 0.5f) * 2.0f) * 16.0f;
        spawnSnowClumpInternal(x, std::max(0.0f, impactY - 1.0f), part, vx, vy, sourceSurface);
    }
}

void SnowSimulation::updateSnowballs(float dt)
{
    if (m_snowballs.empty() || dt <= 0.0f) {
        return;
    }
    dt = std::min(dt, 0.1f);
    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());
    const float timeWindBase = sampleTimeWindBase(m_time);
    const bool canCarve = m_config.accumulationHeightLimit > 0.5f;

    for (size_t i = 0; i < m_snowballs.size();) {
        Snowball &b = m_snowballs[i];
        const float prevBottom = b.y + b.radius;
        const float windX = sampleWindAt(b.y, timeWindBase) * 0.85f;
        SnowballPhysics::integrate(b, dt, windX);
        const float curBottom = b.y + b.radius;

        if (b.x < -b.radius * 4.0f || b.x > monW + b.radius * 4.0f ||
            b.y > monH + 120.0f || b.age > 15.0f) {
            m_snowballs[i] = m_snowballs.back();
            m_snowballs.pop_back();
            continue;
        }

        int hitIdx = -1;
        float hitTopY = std::numeric_limits<float>::max();
        for (size_t s = 0; s < m_surfaces.size(); ++s) {
            const AccumSurface &surf = m_surfaces[s];
            const int bins = static_cast<int>(surf.heights.size());
            if (bins <= 0) {
                continue;
            }
            if (b.x < surf.localX || b.x > surf.localX + surf.width) {
                continue;
            }
            const int bin = std::clamp(
                static_cast<int>((b.x - surf.localX) / static_cast<float>(kBinWidthPx)),
                0, bins - 1);
            if (surf.visibility.size() > static_cast<size_t>(bin) &&
                surf.visibility[static_cast<size_t>(bin)] < 0.5f) {
                continue;
            }
            const float topY = surf.localY - surf.heights[static_cast<size_t>(bin)];
            if (prevBottom <= topY + 0.5f && curBottom >= topY && topY < hitTopY) {
                hitTopY = topY;
                hitIdx = static_cast<int>(s);
            }
        }

        if (hitIdx >= 0) {
            AccumSurface &surf = m_surfaces[static_cast<size_t>(hitIdx)];
            const float impactX =
                std::clamp(b.x, surf.localX, surf.localX + std::max(0.0f, surf.width));
            const float impactY = hitTopY;
            const float impactSpeed = std::hypot(b.vx, b.vy);
            if (canCarve) {
                const int bins = static_cast<int>(surf.heights.size());
                if (bins > 0) {
                    const int bin = std::clamp(
                        static_cast<int>((impactX - surf.localX) / static_cast<float>(kBinWidthPx)),
                        0, bins - 1);
                    const int radiusBins = std::clamp(
                        static_cast<int>(std::lround(b.radius * 1.4f / static_cast<float>(kBinWidthPx))),
                        1, 24);
                    const float depthFactor = std::clamp(0.5f + impactSpeed / 2200.0f * 0.4f,
                                                         0.5f, 0.9f);
                    const float *visibility =
                        surf.visibility.size() == static_cast<size_t>(bins)
                            ? surf.visibility.data()
                            : nullptr;
                    const SnowballCraterResult crater = SnowballPhysics::carveCrater(
                        surf.heights.data(), visibility, bins, bin, radiusBins, depthFactor);
                    if (crater.massRemoved > 1e-6f) {
                        surf.hasSnow = std::any_of(surf.heights.begin(), surf.heights.end(),
                                                   [](float h) { return h > 0.01f; });
                        if (m_computeMode) {
                            surf.pendingGpuHeightWrite = true;
                        }
                        ++surf.textureRevision;
                        m_hasAccumulatedSnow = true;
                        m_accumulationDirty = true;
                        m_totalSnowballCraterMass += crater.massRemoved;
                        spawnCraterKnockoff(surf, impactX, impactY, crater.massRemoved, b);
                    }
                }
            }
            const int burstCount =
                std::clamp(static_cast<int>(std::lround(10.0f + b.radius * 0.75f)), 10, 30);
            const float burstSpeed = std::clamp(0.8f + impactSpeed / 1400.0f, 0.8f, 2.2f);
            spawnBurstFlakes(impactX, impactY - 2.0f, b.radius * 2.2f, burstCount, burstSpeed);
            spawnBurstFlakes(impactX, impactY - 3.0f, b.radius * 3.0f, 6, 0.45f);
            m_snowballs[i] = m_snowballs.back();
            m_snowballs.pop_back();
            continue;
        }
        ++i;
    }
}

void SnowSimulation::applyGpuSlideEvents(const std::vector<GpuSlideEvent> &events, float overflowMass)
{
    if (!m_config.windowSlideEnabled) {
        // Slide-off disabled (e.g. toggled mid-run while events were still queued): the
        // drained events are real mass, so land them on the taskbar under the event
        // position (10% atmospheric loss, consistent with the slide-off transfer policy)
        // instead of discarding them or replaying them into now-unwritable buckets.
        for (const GpuSlideEvent &ev : events) {
            if (ev.mass <= 0.0f || ev.surfaceIdx <= 0 ||
                ev.surfaceIdx >= static_cast<int>(m_surfaces.size())) {
                continue;
            }
            const AccumSurface &surf = m_surfaces[static_cast<size_t>(ev.surfaceIdx)];
            if (surf.kind != SurfaceKind::Window || surf.heights.empty()) {
                continue;
            }
            const int bins = static_cast<int>(surf.heights.size());
            const int clampedBin = std::clamp(ev.bin, 0, bins - 1);
            const float x = surf.localX +
                            (static_cast<float>(clampedBin) + 0.5f) *
                                static_cast<float>(kBinWidthPx);
            depositLossToBottom(x, ev.mass * 0.9f);
        }
        if (overflowMass > 1e-5f) {
            for (size_t s = 1; s < m_surfaces.size(); ++s) {
                const AccumSurface &surf = m_surfaces[s];
                if (surf.kind != SurfaceKind::Window || surf.heights.empty()) {
                    continue;
                }
                depositLossToBottom(surf.localX + surf.width * 0.5f, overflowMass * 0.9f);
                break;
            }
        }
        return;
    }
    int lastEventSurfIdx = -1;
    int lastEventBin = 0;
    for (const GpuSlideEvent &ev : events) {
        if (ev.mass <= 0.0f || ev.surfaceIdx <= 0 ||
            ev.surfaceIdx >= static_cast<int>(m_surfaces.size())) {
            continue;
        }
        AccumSurface &surf = m_surfaces[static_cast<size_t>(ev.surfaceIdx)];
        if (surf.kind != SurfaceKind::Window || surf.heights.empty()) {
            continue;
        }
        const int bins = static_cast<int>(surf.heights.size());
        const int clampedBin = std::clamp(ev.bin, 0, bins - 1);
        // Route GPU slide events through the same bucketed overflow buffer as CPU overflow so
        // tiny per-bin GPU events accumulate and flush at the DPI-scaled threshold together.
        accumulateSurfaceSlideOverflow(surf, ev.surfaceIdx, clampedBin, ev.mass, 0.5f);
        lastEventSurfIdx = ev.surfaceIdx;
        lastEventBin = clampedBin;
    }
    if (overflowMass > 1e-5f) {
        int targetSurfIdx = lastEventSurfIdx;
        int targetBin = lastEventBin;
        bool useEventTop = (targetSurfIdx > 0);
        if (targetSurfIdx <= 0) {
            for (size_t s = 1; s < m_surfaces.size(); ++s) {
                const AccumSurface &surf = m_surfaces[s];
                if (surf.kind != SurfaceKind::Window || surf.heights.empty()) {
                    continue;
                }
                targetSurfIdx = static_cast<int>(s);
                targetBin = static_cast<int>(surf.heights.size() / 2);
                useEventTop = false;
                break;
            }
        }
        if (targetSurfIdx > 0 && targetSurfIdx < static_cast<int>(m_surfaces.size())) {
            const AccumSurface &surf = m_surfaces[static_cast<size_t>(targetSurfIdx)];
            const int bins = static_cast<int>(surf.heights.size());
            if (bins > 0) {
                const int clampedBin = std::clamp(targetBin, 0, bins - 1);
                const float x = surf.localX +
                                (static_cast<float>(clampedBin) + 0.5f) *
                                    static_cast<float>(kBinWidthPx);
                const float topH =
                    useEventTop
                        ? 0.5f
                        : (std::clamp(surf.heights[static_cast<size_t>(clampedBin)], 1.0f,
                                      std::max(1.0f, surfacePileLimit(surf))) -
                           0.5f);
                const float y = surf.localY - topH - 0.5f;
                // Capped spawn/merge path replaces the old unbounded front-clump mutation.
                spawnSnowClumpRespectingCap(x, y, overflowMass, 0.0f, 8.0f, targetSurfIdx);
            }
        } else if (!m_clumps.empty()) {
            const SnowClump &anchor = m_clumps.front();
            spawnSnowClumpRespectingCap(anchor.x, anchor.y, overflowMass, 0.0f, 8.0f,
                                        anchor.sourceSurface);
        }
    }
}

void SnowSimulation::routeGpuClippedEdgeLoss(int surfaceIdx,
                                             int newBins,
                                             float leftMassPx,
                                             float rightMassPx)
{
    if (surfaceIdx <= 0 || surfaceIdx >= static_cast<int>(m_surfaces.size())) {
        return;
    }
    AccumSurface &surf = m_surfaces[static_cast<size_t>(surfaceIdx)];
    if (surf.kind != SurfaceKind::Window || surf.heights.empty()) {
        return;
    }
    const int bins = static_cast<int>(surf.heights.size());
    const int rightBin = std::clamp(newBins > 0 ? newBins - 1 : bins - 1, 0, bins - 1);
    auto routeSide = [&](bool right, float massPx) {
        if (massPx <= 1e-4f) {
            return;
        }
        if (m_config.windowSlideEnabled) {
            const int edgeBin = right ? rightBin : 0;
            accumulateSurfaceSlideOverflow(surf, surfaceIdx, edgeBin, massPx, 0.5f);
            return;
        }
        // Slide-off disabled: mirror the pass-2 shrink-loss path by queueing the lost mass
        // as a bottom-row GPU deposit (the compute backend consumes the queue for the next
        // accum dispatch, or the compute->CPU handoff flushes it into CPU heights).
        if (m_surfaces.empty()) {
            return;
        }
        const AccumSurface &bottom = m_surfaces[0];
        const int bBins = static_cast<int>(bottom.heights.size());
        if (bBins <= 0) {
            return;
        }
        const int edgeBin = right ? rightBin : 0;
        const float worldX =
            surf.localX + (static_cast<float>(edgeBin) + 0.5f) * static_cast<float>(kBinWidthPx);
        const int bBin = std::clamp(
            static_cast<int>((worldX - bottom.localX) / static_cast<float>(kBinWidthPx)),
            0, bBins - 1);
        enqueueGpuDeposit(bBin, massPx, 0);
    };
    routeSide(false, leftMassPx);
    routeSide(true, rightMassPx);
}

void SnowSimulation::flushPendingGpuDepositsToCpu()
{
    if (m_pendingGpuDeposits.empty() && m_gpuDepositCarry.empty()) {
        return;
    }
    std::vector<PendingGpuDeposit> entries;
    entries.reserve(m_pendingGpuDeposits.size() + m_gpuDepositCarry.size());
    entries.swap(m_pendingGpuDeposits);
    auto mergeEntry = [&entries](const PendingGpuDeposit &entry) {
        for (PendingGpuDeposit &existing : entries) {
            if (existing.row == entry.row && existing.bin == entry.bin) {
                existing.fixedAmount += entry.fixedAmount;
                return;
            }
        }
        entries.push_back(entry);
    };
    for (const PendingGpuDeposit &carry : m_gpuDepositCarry) {
        mergeEntry(carry);
    }
    m_gpuDepositCarry.clear();
    if (m_surfaces.empty()) {
        return;
    }
    for (const PendingGpuDeposit &dep : entries) {
        if (dep.fixedAmount == 0u) {
            continue;
        }
        const float gainPx = static_cast<float>(dep.fixedAmount) * 0.001f;
        if (!(gainPx > 0.0f)) {
            continue;
        }
        int targetRow = dep.row;
        if (targetRow < 0 || targetRow >= static_cast<int>(m_surfaces.size())) {
            targetRow = 0;
        }
        if (targetRow > 0 && m_surfaces[static_cast<size_t>(targetRow)].kind == SurfaceKind::Window &&
            !m_config.windowSnowEnabled) {
            targetRow = 0;
        }
        AccumSurface &surf = m_surfaces[static_cast<size_t>(targetRow)];
        if (surf.heights.empty()) {
            continue;
        }
        const int bins = static_cast<int>(surf.heights.size());
        const int bin = std::clamp(dep.bin, 0, bins - 1);
        const float surfLimit = surfacePileLimit(surf);
        if (surfLimit <= 0.1f) {
            continue;
        }
        depositToSurface(surf, bin, gainPx, surfLimit);
    }
    m_accumulationDirty = true;
}

void SnowSimulation::importGpuParticlePool(const std::vector<GpuParticleData> &pool, int activeCount)
{
    if (pool.empty() || m_particles.empty()) {
        return;
    }
    const size_t count = std::min(pool.size(), m_particles.size());
    for (size_t i = 0; i < count; ++i) {
        const GpuParticleData &g = pool[i];
        Particle &p = m_particles[i];
        p.x = g.x;
        p.y = g.y;
        p.vx = g.vx;
        p.vy = g.vy;
        p.baseSpeed = g.baseSpeed;
        p.size = g.size;
        p.rotation = g.rotation;
        p.rotSpeed = g.rotSpeed;
        p.alpha = g.alpha;
        p.softness = g.softness;
        p.phase = g.phase;
        p.flutterFreq = g.flutterFreq;
        p.flutterAmp = g.flutterAmp;
        p.depth = g.depth;
        p.layer = std::clamp(static_cast<int>(std::lround(g.layer)), 0, 3);
        p.spriteIndex = g.spriteIndex;
        p.swirlSign = (std::sin(p.phase) >= 0.0f) ? 1.0f : -1.0f;
    }
    if (activeCount >= 0) {
        m_activeParticleCount = std::clamp(activeCount, 0, static_cast<int>(m_particles.size()));
    }
    syncCpuInstances();
}

void SnowSimulation::markAllSurfaceTexturesDirty()
{
    bool anySnow = false;
    for (AccumSurface &surf : m_surfaces) {
        ++surf.textureRevision;
        if (surf.hasSnow) {
            anySnow = true;
        }
    }
    m_hasAccumulatedSnow = anySnow;
    m_accumulationDirty = true;
}

bool SnowSimulation::depositLossToBottom(float worldX, float amount)
{
    if (m_surfaces.empty() || amount <= 1e-6f) {
        return false;
    }
    AccumSurface &bottom = m_surfaces[0];
    const int bBins = static_cast<int>(bottom.heights.size());
    if (bBins <= 0 || worldX < bottom.localX || worldX >= bottom.localX + bottom.width) {
        return false;
    }
    const float surfLimit = m_config.accumulationHeightLimit;
    if (surfLimit <= 0.0f) {
        return false;
    }
    int bBin = std::clamp(
        static_cast<int>((worldX - bottom.localX) / static_cast<float>(kBinWidthPx)),
        0, bBins - 1);
    float remaining = amount;
    float added = 0.0f;
    auto addToBin = [&](int idx) {
        const float room = std::max(0.0f, surfLimit - bottom.heights[static_cast<size_t>(idx)]);
        const float add = std::min(remaining, room);
        if (add <= 0.0f) {
            return;
        }
        bottom.heights[static_cast<size_t>(idx)] += add;
        remaining -= add;
        added += add;
    };
    addToBin(bBin);
    // If the target bin is saturated, spill outward to nearest bottom bins with capacity
    // instead of silently dropping the transfer.
    for (int d = 1; d < bBins && remaining > 1e-6f; ++d) {
        if (bBin - d >= 0) {
            addToBin(bBin - d);
        }
        if (bBin + d < bBins) {
            addToBin(bBin + d);
        }
    }
    if (remaining > 1e-6f) {
        // Whole taskbar is saturated. Bottom rows are allowed above the limit after relaxation
        // (see relaxSurfaces), so keep the residual on the taskbar rather than losing mass.
        bottom.heights[static_cast<size_t>(bBin)] += remaining;
        added += remaining;
        remaining = 0.0f;
    }
    if (added <= 0.0f) {
        return false;
    }
    bottom.hasSnow = true;
    ++bottom.textureRevision;
    m_hasAccumulatedSnow = true;
    m_accumulationDirty = true;
    return true;
}

void SnowSimulation::depositToSurface(AccumSurface &surf, int bin, float gain, float surfLimit)
{
    const int bins = static_cast<int>(surf.heights.size());
    if (bins <= 0 || bin < 0 || bin >= bins) {
        return;
    }
    constexpr std::array<int, 5> kOffsets = {-2, -1, 0, 1, 2};
    constexpr std::array<float, 5> kWeights = {0.10f, 0.22f, 0.36f, 0.22f, 0.10f};
    const bool slideWindow = (surf.kind == SurfaceKind::Window && m_config.windowSlideEnabled);
    const int surfIdx = slideWindow ? surfaceIndex(surf) : -1;
    auto addToBin = [&](int nb, float add) {
        const float next = surf.heights[static_cast<size_t>(nb)] + add;
        if (next > surfLimit) {
            const float overflow = next - surfLimit;
            surf.heights[static_cast<size_t>(nb)] = surfLimit;
            if (slideWindow) {
                if (overflow > 1e-5f) {
                    accumulateSurfaceSlideOverflow(surf, surfIdx, nb, overflow, surfLimit);
                }
            } else if (surf.kind == SurfaceKind::Window && overflow > 1e-5f) {
                // Slide-off disabled: keep the over-limit share as taskbar snow (same 10%
                // atmospheric loss as the edge-spill policy) instead of dropping it.
                const float worldX =
                    surf.localX + (static_cast<float>(nb) + 0.5f) * static_cast<float>(kBinWidthPx);
                depositLossToBottom(worldX, overflow * 0.9f);
            }
        } else {
            surf.heights[static_cast<size_t>(nb)] = next;
        }
    };
    if (surf.kind == SurfaceKind::Window) {
        // Window shares for out-of-bounds or occluded bins go into the Option E slide buckets
        // so they eventually slide off, matching existing over-limit overflow handling.
        for (int k = 0; k < 5; ++k) {
            const int nb = bin + kOffsets[static_cast<size_t>(k)];
            const float share = gain * kWeights[static_cast<size_t>(k)];
            if (nb >= 0 && nb < bins && surf.visibility[static_cast<size_t>(nb)] > 0.5f) {
                addToBin(nb, share);
            } else if (slideWindow) {
                accumulateSurfaceSlideOverflow(surf, surfIdx, std::clamp(nb, 0, bins - 1), share,
                                               surfLimit);
            } else {
                // Slide-off disabled: the skipped share has no bucket, so land it on the taskbar
                // instead of silently dropping it.
                const int clampedNb = std::clamp(nb, 0, bins - 1);
                const float worldX =
                    surf.localX + (static_cast<float>(clampedNb) + 0.5f) * static_cast<float>(kBinWidthPx);
                depositLossToBottom(worldX, share);
            }
        }
    } else {
        // Bottom and cursor-cap surfaces have no slide buckets: renormalize skipped shares onto
        // visible in-bounds bins of the same 5-bin kernel so the full gain still lands.
        float visibleWeightSum = 0.0f;
        for (int k = 0; k < 5; ++k) {
            const int nb = bin + kOffsets[static_cast<size_t>(k)];
            if (nb >= 0 && nb < bins && surf.visibility[static_cast<size_t>(nb)] > 0.5f) {
                visibleWeightSum += kWeights[static_cast<size_t>(k)];
            }
        }
        if (visibleWeightSum > 1e-6f) {
            const float invVisible = gain / visibleWeightSum;
            for (int k = 0; k < 5; ++k) {
                const int nb = bin + kOffsets[static_cast<size_t>(k)];
                if (nb >= 0 && nb < bins && surf.visibility[static_cast<size_t>(nb)] > 0.5f) {
                    addToBin(nb, kWeights[static_cast<size_t>(k)] * invVisible);
                }
            }
        }
    }
    surf.hasSnow = true;
    ++surf.textureRevision;
    m_hasAccumulatedSnow = true;
    m_accumulationDirty = true;
}

bool SnowSimulation::tryDepositFlake(const Particle &p, float prevY)
{
    if (p.layer == 0 || m_config.accumulationHeightLimit <= 0.5f || p.y < m_minSurfaceY) {
        return false;
    }

    const bool windowAcceptsLayer =
        m_config.windowSnowEnabled && p.layer >= 0 && p.layer < 32 &&
        ((kWindowDepositLayerMask >> static_cast<uint32_t>(p.layer)) & 1u) != 0u;

    auto checkSurface = [&](AccumSurface &surf) -> bool {
        const bool isBottom = (surf.kind == SurfaceKind::Bottom);
        const bool isCursorCap = (surf.kind == SurfaceKind::CursorCap);
        const bool isWindow = (surf.kind == SurfaceKind::Window);
        // All parallax layers land on the taskbar & cursor cap; layers 2 and 3 land on open windows
        if (!isBottom && !isCursorCap && (!isWindow || !windowAcceptsLayer)) {
            return false;
        }
        if (p.x < surf.localX || p.x >= surf.localX + surf.width) {
            return false;
        }
        const int bins = static_cast<int>(surf.heights.size());
        if (bins <= 0) {
            return false;
        }
        const int bin = std::clamp(
            static_cast<int>((p.x - surf.localX) / static_cast<float>(kBinWidthPx)),
            0, bins - 1);

        if (surf.visibility[bin] < 0.5f) {
            return false;
        }

        const float surfLimit = surfacePileLimit(surf);
        const float hBin = surf.heights[bin];
        const float surfaceTopY = surf.localY - hBin;
        const float prevSurfaceTopY = surf.prevLocalY - hBin;
        // Include prevLocalY so windows dragged upward scoop flakes directly above the rising titlebar
        if (prevY <= prevSurfaceTopY + 3.0f && p.y >= surfaceTopY) {
            // Deposit even when the center bin is saturated: depositToSurface spreads the
            // 5-bin kernel across neighbors with room and routes overflow to slide buckets
            // or the taskbar, so a full bin no longer discards the whole flake.
            float roleBoost = 1.0f;
            if (isWindow) {
                roleBoost = kBaseWindowDepositBoost * m_config.windowSnowBoost;
            } else if (isCursorCap) {
                roleBoost = 2.0f;
            }
            const float gain = (1.00f + 0.75f * p.depth) * roleBoost *
                               m_weatherModifiers.accumScale * m_config.accumulationGain;
            depositToSurface(surf, bin, gain, surfLimit);
            return true;
        }
        return false;
    };

    if (!windowAcceptsLayer && !m_cursorCapActive) {
        return !m_surfaces.empty() && checkSurface(m_surfaces[0]);
    }

    for (size_t i = m_surfaces.size(); i > 1; --i) {
        if (checkSurface(m_surfaces[i - 1])) {
            return true;
        }
    }
    if (!m_surfaces.empty()) {
        return checkSurface(m_surfaces[0]);
    }
    return false;
}

void SnowSimulation::relaxSurfaces(float dt)
{
    const float windTimePhase = static_cast<float>(std::fmod(m_time * 0.28, kTwoPi));
    for (AccumSurface &surf : m_surfaces) {
        surf.shakeCooldown = std::max(0.0f, surf.shakeCooldown - dt);
        surf.shakeEnergy = std::max(0.0f, surf.shakeEnergy - dt * 0.75f);
        if (surf.kind == SurfaceKind::Window) {
            if (m_config.iciclesEnabled && m_config.windowIciclesEnabled &&
                (surf.hasSnow || !m_config.windowSnowEnabled) && m_gustFactor < 0.25f) {
                surf.icicleGrowth = std::min(1.0f, surf.icicleGrowth + dt * 0.03f);
            } else {
                surf.icicleGrowth = std::max(0.0f, surf.icicleGrowth - dt * 0.10f);
            }
        }
    }

    if (!m_hasAccumulatedSnow) {
        return;
    }

    const float melt = m_config.meltRate * effectiveMeltMultiplier() * dt;
    constexpr float kMaxSlopeDiff = 0.52f;
    const float relaxRate = std::clamp(12.5f * dt, 0.0f, 0.24f);
    const float timeWindBase = sampleTimeWindBase(m_time);
    const float warmRadius = warmCursorRadius();
    bool anyNonZero = false;
    bool anyChanged = false;
    bool bottomTransferred = false;

    for (AccumSurface &surf : m_surfaces) {
        const int bins = static_cast<int>(surf.heights.size());
        if (bins < 2) {
            continue;
        }

        const bool isBottom = (surf.kind == SurfaceKind::Bottom);
        const bool isCursorCap = (surf.kind == SurfaceKind::CursorCap);
        const bool isWindow = (surf.kind == SurfaceKind::Window);
        const int surfIdx = surfaceIndex(surf);
        const float surfLimit = surfacePileLimit(surf);
        bool surfChanged = false;

        if (!surf.hasSnow) {
            continue;
        }

        // Wind-driven snowdrift advection along surfaces (amplified across all surfaces during gusts)
        const float wind = (timeWindBase + 11.0f * fastSin(windTimePhase + surf.localY * 0.0038f)) *
                           effectiveWindStrength();
        const bool gustActive = (m_gustFactor > 0.08f);
        const float gustMult = gustActive
                                   ? (1.0f + (isBottom ? 2.1f : 4.0f) * m_gustFactor)
                                   : 1.0f;
        const float driftGain = gustActive ? 0.0068f : 0.0045f;
        const float driftRate = std::clamp(std::abs(wind) * driftGain * gustMult * dt, 0.0f, 0.36f);
        const float minDriftH = gustActive ? 0.15f : 0.60f;
        const float conserveRatio = gustActive ? 0.98f : 0.96f;
        if (driftRate > 0.0005f) {
            auto driftInto = [&](int dstBin, int srcBin) {
                const float shifted = surf.heights[srcBin] * driftRate;
                surf.heights[srcBin] -= shifted;
                const float want = surf.heights[dstBin] + shifted * conserveRatio;
                if (isWindow && m_config.windowSlideEnabled && want > surfLimit) {
                    const float excess = want - surfLimit;
                    surf.heights[dstBin] = surfLimit;
                    accumulateSurfaceSlideOverflow(surf, surfIdx, dstBin, excess, surfLimit);
                } else {
                    const float capped = std::min(surfLimit, want);
                    surf.heights[dstBin] = capped;
                    const float driftExcess = want - capped;
                    if (driftExcess > 1e-5f) {
                        // Near-limit drift no longer deletes mass: windows with slide-off
                        // transfer the excess to the taskbar (10% atmospheric loss, mirroring
                        // the edge-spill policy); the taskbar itself spills outward and may
                        // exceed the limit via depositLossToBottom's saturation residual.
                        const float worldX = surf.localX +
                                             (static_cast<float>(dstBin) + 0.5f) *
                                                 static_cast<float>(kBinWidthPx);
                        depositLossToBottom(worldX, driftExcess * (isWindow ? 0.9f : 1.0f));
                    }
                }
                surfChanged = true;
            };
            if (wind > 0.0f) {
                for (int i = bins - 1; i > 0; --i) {
                    if (surf.heights[i - 1] > minDriftH && surf.visibility[i - 1] > 0.5f && surf.visibility[i] > 0.5f) {
                        driftInto(i, i - 1);
                    }
                }
            } else {
                for (int i = 0; i < bins - 1; ++i) {
                    if (surf.heights[i + 1] > minDriftH && surf.visibility[i + 1] > 0.5f && surf.visibility[i] > 0.5f) {
                        driftInto(i, i + 1);
                    }
                }
            }
        }

        // During strong wind gusts, erode snow smoothly from open windows down to taskbar without spawning sudden mid-screen bursts.
        // windowGustRetention keeps a fraction of window-top snow through gusts (1.0 = no gust erosion).
        if (isWindow && m_gustFactor > 0.45f) {
            const float gustRetention =
                std::clamp(m_config.windowGustRetention, config_limits::kWindowGustRetentionMin,
                           config_limits::kWindowGustRetentionMax);
            const float blowOffScale = 1.0f - gustRetention;
            if (blowOffScale > 0.0f) {
                const float blowOffRate = std::clamp(0.27f * m_gustFactor * effectiveWindStrength() * dt, 0.0f, 0.06f) * blowOffScale;
                for (int i = 0; i < bins; ++i) {
                    if (surf.heights[i] > 0.45f && surf.visibility[i] > 0.5f) {
                        const float loss = surf.heights[i] * blowOffRate;
                        surf.heights[i] -= loss;
                        if (loss > 0.002f) {
                            const float worldX = surf.localX + (static_cast<float>(i) + 0.5f) * static_cast<float>(kBinWidthPx);
                            if (depositLossToBottom(worldX, loss * 0.85f)) {
                                bottomTransferred = true;
                            }
                        }
                        surfChanged = true;
                    }
                }
            }
        }

        // Mouse shovel / drift: a fast-moving cursor displaces snow from the paired bins
        // behind it into the mirror bins ahead, conserving the row's total height exactly.
        // Each source/destination pair is disjoint, so the in-place pairwise transfer needs
        // no snapshot and no clamp loss (capacity is baked into the transfer amount).
        // Only active while the cursor is actually moving; the still-cursor cap is untouched.
        if (!isCursorCap && m_hasCursor && !m_cursorCapActive &&
            m_config.cursorShoveEnabled && m_config.cursorShoveForce > 0.0f &&
            m_cursorMotionStrength > kCursorShoveMinMotionStrength) {
            const float speedX = std::abs(m_cursorVx);
            if (speedX >= kCursorShoveMinSpeed) {
                const float sweepPx = speedX * dt;
                const float shoveRate = std::clamp(
                    sweepPx * kCursorShoveRatePerPx * m_config.cursorShoveForce,
                    0.0f, kCursorShoveMaxRate);
                if (shoveRate > 0.0f) {
                    const int cBin = static_cast<int>(
                        std::floor((m_cursorX - surf.localX) / static_cast<float>(kBinWidthPx)));
                    const int shoveDir = (m_cursorVx >= 0.0f) ? 1 : -1;
                    float movedThisSurface = 0.0f;
                    for (int k = 1; k <= kCursorShoveHalfWidthBins; ++k) {
                        const int src = cBin - shoveDir * k;
                        const int dst = cBin + shoveDir * k;
                        if (src < 0 || src >= bins || dst < 0 || dst >= bins) {
                            continue;
                        }
                        if (surf.visibility[src] <= 0.5f || surf.visibility[dst] <= 0.5f) {
                            continue;
                        }
                        const float hSrc = surf.heights[src];
                        const float hDst = surf.heights[dst];
                        if (hSrc <= kCursorShoveMinHeight) {
                            continue;
                        }
                        if (m_cursorY < surf.localY - hSrc - kCursorShoveAbovePx ||
                            m_cursorY > surf.localY + kCursorShoveBelowPx) {
                            continue;
                        }
                        const float transfer = std::min(
                            hSrc * shoveRate, std::max(0.0f, surfLimit - hDst));
                        if (transfer > 0.0f) {
                            surf.heights[src] = std::max(0.0f, hSrc - transfer);
                            surf.heights[dst] = std::min(surfLimit, hDst + transfer);
                            movedThisSurface += transfer;
                            surfChanged = true;
                        }
                    }
                    if (movedThisSurface > 0.0f) {
                        const int cIndex = std::clamp(cBin, 0, bins - 1);
                        const float topH = std::max(0.5f, surf.heights[cIndex]);
                        m_cursorShoveSprayAccum +=
                            dt * 12.0f *
                            std::clamp(speedX / 320.0f, 0.25f, 2.0f) *
                            m_config.cursorShoveForce;
                        int spawned = 0;
                        while (m_cursorShoveSprayAccum >= 1.0f && spawned < 2) {
                            m_cursorShoveSprayAccum -= 1.0f;
                            spawnBurstFlakes(m_cursorX, surf.localY - topH, 18.0f, 1, 0.55f);
                            ++spawned;
                        }
                        m_cursorShoveSprayAccum = std::min(m_cursorShoveSprayAccum, 1.5f);
                    }
                }
            }
        }

        // Frame-rate-independent angle-of-repose relaxation pass
        if (relaxRate > 0.0f) {
            for (int i = 0; i < bins - 1; ++i) {
                const float diff = surf.heights[i] - surf.heights[i + 1];
                if (diff > kMaxSlopeDiff) {
                    const float transfer = (diff - kMaxSlopeDiff) * relaxRate;
                    surf.heights[i] -= transfer;
                    surf.heights[i + 1] += transfer;
                    surfChanged = true;
                }
            }
            for (int i = bins - 1; i > 0; --i) {
                const float diff = surf.heights[i] - surf.heights[i - 1];
                if (diff > kMaxSlopeDiff) {
                    const float transfer = (diff - kMaxSlopeDiff) * relaxRate;
                    surf.heights[i] -= transfer;
                    surf.heights[i - 1] += transfer;
                    surfChanged = true;
                }
            }
        }

        // Window bins over the accumulation limit (from relaxation/drift/overflow): convert the
        // excess into falling slide-off clumps rather than swallowing it.
        if (isWindow && m_config.windowSlideEnabled && surfLimit > 0.0f) {
            for (int i = 0; i < bins; ++i) {
                const float h = surf.heights[i];
                if (h > surfLimit) {
                    const float excess = h - surfLimit;
                    surf.heights[i] = surfLimit;
                    accumulateSurfaceSlideOverflow(surf, surfIdx, i, excess, surfLimit);
                    surfChanged = true;
                }
            }
        }

        // Natural parabolic height rounding on open window ends + edge spilloff onto taskbar
        if (!isBottom) {
            if (isWindow && bins >= 14) {
                constexpr int kTaperBins = 6;
                float leftSpill = 0.0f;
                float rightSpill = 0.0f;
                float leftTopH = 0.0f;
                float rightTopH = 0.0f;
                for (int d = 0; d < kTaperBins; ++d) {
                    // Leave ~8px rounded-corner inset nearly bare so snow sits on the solid window frame,
                    // but keep a thin lip on the outer bins instead of shaving them to zero.
                    float env = 0.0f;
                    if (d >= 2) {
                        const float t = static_cast<float>(d - 1) / static_cast<float>(kTaperBins - 1);
                        env = t * (2.0f - t);
                    } else if (d == 1) {
                        env = 0.08f;
                    }
                    env = std::max(env, 0.04f);
                    const float capH = surfLimit * env;
                    if (surf.heights[d] > capH) {
                        if (surf.visibility[d] > 0.5f) {
                            leftSpill += (surf.heights[d] - capH);
                        }
                        surf.heights[d] = capH;
                        surfChanged = true;
                    }
                    leftTopH = std::max(leftTopH, surf.heights[d]);
                    const int rightIdx = bins - 1 - d;
                    if (surf.heights[rightIdx] > capH) {
                        if (surf.visibility[rightIdx] > 0.5f) {
                            rightSpill += (surf.heights[rightIdx] - capH);
                        }
                        surf.heights[rightIdx] = capH;
                        surfChanged = true;
                    }
                    rightTopH = std::max(rightTopH, surf.heights[rightIdx]);
                }
                const float halfBin = 0.5f * static_cast<float>(kBinWidthPx);
                if (leftSpill > 0.005f) {
                    if (m_config.windowSlideEnabled) {
                        accumulateEdgeSpill(surf, surfIdx, false, leftSpill, leftTopH);
                    } else if (depositLossToBottom(surf.localX + halfBin, leftSpill * 0.9f)) {
                        bottomTransferred = true;
                    }
                }
                if (rightSpill > 0.005f) {
                    if (m_config.windowSlideEnabled) {
                        accumulateEdgeSpill(surf, surfIdx, true, rightSpill, rightTopH);
                    } else if (depositLossToBottom(surf.localX + surf.width - halfBin,
                                                   rightSpill * 0.9f)) {
                        bottomTransferred = true;
                    }
                }
            } else if (isWindow && bins >= 2) {
                const float halfBin = 0.5f * static_cast<float>(kBinWidthPx);
                const float edgeRate = std::clamp(3.6f * dt, 0.0f, 0.25f);
                if (surf.heights[0] > 0.9f && surf.visibility[0] > 0.5f) {
                    const float spill = (surf.heights[0] - 0.9f) * edgeRate;
                    surf.heights[0] -= spill;
                    if (spill > 0.005f) {
                        if (m_config.windowSlideEnabled) {
                            accumulateEdgeSpill(surf, surfIdx, false, spill, surf.heights[0]);
                        } else if (depositLossToBottom(surf.localX + halfBin, spill * 0.9f)) {
                            bottomTransferred = true;
                        }
                    }
                    surfChanged = true;
                }
                if (surf.heights[bins - 1] > 0.9f && surf.visibility[bins - 1] > 0.5f) {
                    const float spill = (surf.heights[bins - 1] - 0.9f) * edgeRate;
                    surf.heights[bins - 1] -= spill;
                    if (spill > 0.005f) {
                        if (m_config.windowSlideEnabled) {
                            accumulateEdgeSpill(surf, surfIdx, true, spill, surf.heights[bins - 1]);
                        } else if (depositLossToBottom(surf.localX + surf.width - halfBin,
                                                       spill * 0.9f)) {
                            bottomTransferred = true;
                        }
                    }
                    surfChanged = true;
                }
            } else if (!isBottom) {
                // Non-window secondary surfaces (cursor cap): preserve the original edge shrink.
                const float edgeRate = std::clamp(3.6f * dt, 0.0f, 0.25f);
                if (surf.heights[0] > 0.9f && surf.visibility[0] > 0.5f) {
                    surf.heights[0] -= (surf.heights[0] - 0.9f) * edgeRate;
                    surfChanged = true;
                }
                if (surf.heights[bins - 1] > 0.9f && surf.visibility[bins - 1] > 0.5f) {
                    surf.heights[bins - 1] -= (surf.heights[bins - 1] - 0.9f) * edgeRate;
                    surfChanged = true;
                }
            }
        }

        // Warm cursor proximity melting: melt accumulated snow smoothly to zero at warmRadius
        if (!m_cursorCapActive && m_hasCursor &&
            m_config.cursorMeltEnabled && !m_config.cursorShoveEnabled && !isCursorCap) {
            if (m_cursorX >= surf.localX - warmRadius && m_cursorX <= surf.localX + surf.width + warmRadius &&
                m_cursorY >= surf.localY - surfLimit - 18.0f &&
                m_cursorY <= surf.localY + 22.0f) {
                const int bStart = std::max(0, static_cast<int>((m_cursorX - warmRadius - surf.localX) / static_cast<float>(kBinWidthPx)));
                const int bEnd = std::min(bins - 1, static_cast<int>((m_cursorX + warmRadius - surf.localX) / static_cast<float>(kBinWidthPx)));
                for (int b = bStart; b <= bEnd; ++b) {
                    const float h = surf.heights[b];
                    if (h <= 0.01f) {
                        continue;
                    }
                    const float binX = surf.localX + (static_cast<float>(b) + 0.5f) * static_cast<float>(kBinWidthPx);
                    const float dx = std::abs(binX - m_cursorX);
                    if (dx < warmRadius && m_cursorY >= surf.localY - h - 18.0f) {
                        const float t = std::clamp(dx / warmRadius, 0.0f, 1.0f);
                        const float vertT = std::clamp(
                            std::abs(m_cursorY - (surf.localY - h * 0.5f)) / 24.0f, 0.0f, 1.0f);
                        const float warmth = (1.0f - t) * (1.0f - t) * (1.0f - 0.5f * vertT * vertT);
                        const float localMelt = 8.6f * warmth * dt;
                        surf.heights[b] = std::max(0.0f, h - localMelt);
                        surfChanged = true;
                    }
                }
            }
        }

        // Combined melt + active-snow scan in a single pass
        const float surfMelt = isWindow ? (melt * m_config.windowMeltScale) : melt;
        bool surfNonZero = false;
        for (int i = 0; i < bins; ++i) {
            float h = surf.heights[i];
            if (surfMelt > 0.0f && h > 0.0f) {
                const float heightFactor = 0.08f + 0.92f * std::clamp(h / 6.0f, 0.0f, 1.35f);
                h = std::max(0.0f, h - surfMelt * heightFactor);
                surf.heights[i] = h;
                surfChanged = true;
            }
            if (h > 0.01f) {
                surfNonZero = true;
                anyNonZero = true;
            }
        }
        surf.hasSnow = surfNonZero;
        if (surfChanged) {
            ++surf.textureRevision;
            anyChanged = true;
        }
    }

    if (bottomTransferred && !m_surfaces.empty()) {
        anyNonZero = true;
        anyChanged = true;
    }

    m_hasAccumulatedSnow = anyNonZero;
    if (anyChanged) {
        m_accumulationDirty = true;
    }
}

void SnowSimulation::spawnBurstFlakes(float x, float y, float width, int count, float speedScale,
                                      bool depositsOnBottom, float depositGain)
{
    const float wind = sampleWind(m_time, y);
    for (int i = 0; i < count && m_sparkles.size() < 240; ++i) {
        SparkleParticle sp;
        sp.x = x + (random01() - 0.5f) * width;
        sp.y = y + random01() * 3.0f;
        sp.vx = wind * 0.55f + (random01() - 0.5f) * 65.0f * speedScale;
        sp.vy = 24.0f + random01() * 55.0f * speedScale;
        sp.size = 4.2f + random01() * 5.2f;
        sp.rotation = random01() * 6.2831853f;
        sp.phase = random01() * 6.2831853f;
        sp.life = 0.0f;
        sp.maxLife = depositsOnBottom ? 30.0f : (1.1f + random01() * 1.4f);
        sp.isSnowClump = true;
        sp.depositsOnBottom = depositsOnBottom;
        sp.fallsToGround = depositsOnBottom;
        sp.depositGain = depositGain;
        m_sparkles.push_back(sp);
    }
}

bool SnowSimulation::appendCursorSurface()
{
    for (const AccumSurface &s : m_surfaces) {
        if (s.kind == SurfaceKind::CursorCap) {
            return true;
        }
    }
    if (static_cast<int>(m_surfaces.size()) >= kMaxSurfaces) {
        return false;
    }
    const float monW = static_cast<float>(m_screenRect.width());
    const float width = 34.0f;
    const float cx1 = std::clamp(m_cursorX - width * 0.5f, 0.0f, std::max(0.0f, monW - width));
    AccumSurface cur;
    cur.id = QStringLiteral("__cursor__");
    cur.kind = SurfaceKind::CursorCap;
    cur.localX = cx1;
    cur.localY = m_cursorY;
    cur.prevLocalY = m_cursorY;
    cur.width = width;
    cur.unclippedLocalX = cx1;
    cur.unclippedWidth = width;
    cur.stackingOrder = 999999;
    cur.hasSnow = true;
    const int bins = std::max(2, static_cast<int>(std::ceil(width / static_cast<float>(kBinWidthPx))));
    cur.heights.resize(bins, 0.0f);
    for (int i = 0; i < bins; ++i) {
        const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(bins) * 2.0f - 1.0f;
        cur.heights[i] = std::max(0.25f, 0.9f * (1.0f - u * u));
    }
    cur.visibility.assign(bins, 1.0f);
    m_surfaces.push_back(std::move(cur));
    ++m_surfaceLayoutRevision;
    m_hasAccumulatedSnow = true;
    return true;
}

void SnowSimulation::removeCursorSurface()
{
    const auto it = std::remove_if(m_surfaces.begin(), m_surfaces.end(), [](const AccumSurface &s) {
        return s.kind == SurfaceKind::CursorCap;
    });
    if (it != m_surfaces.end()) {
        m_surfaces.erase(it, m_surfaces.end());
        m_cursorCapActive = false;
        updateMinSurfaceBound();
        ++m_surfaceLayoutRevision;
        m_surfacesDirty = true;
        m_accumulationDirty = true;
    } else {
        m_cursorCapActive = false;
    }
}

void SnowSimulation::updateCursorStillAndShed(float dt)
{
    if (m_hasCursor) {
        m_cursorIdleSec += dt;
    }
    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());
    if (m_config.cursorAccumulationEnabled && m_hasCursor &&
        m_cursorX >= 0.0f && m_cursorX <= monW && m_cursorY >= 0.0f && m_cursorY <= monH) {
        m_cursorStillTime += dt;
        if (m_cursorStillTime >= 15.0f && !m_cursorCapActive && m_config.accumulationHeightLimit > 0.5f) {
            if (appendCursorSurface()) {
                m_cursorCapActive = true;
                updateMinSurfaceBound();
                m_surfacesDirty = true;
                m_accumulationDirty = true;
            }
        }
    }
}

void SnowSimulation::updateSparkles(float dt, const GlobalSleighState &sleigh, bool allowCpuSurfaceDeposit)
{
    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());
    const int maxSparkles = std::clamp(qRound(260.0f * (0.55f + 0.45f * m_densityScale)), 140, 260);
    const int ambientCap = (maxSparkles * 3) / 4;
    const bool overBudget = m_sparkles.size() > static_cast<size_t>(maxSparkles);
    const float timeWindBase = sampleTimeWindBase(m_time);
    const float confettiDrag = std::exp(-2.1f * dt);
    const float sparkleDrag = std::exp(-1.1f * dt);
    const float depositWindBlend = std::clamp(2.8f * dt, 0.0f, 1.0f);
    const float confettiVyBlend = std::clamp(2.6f * dt, 0.0f, 1.0f);
    const float clumpVyBlend = std::clamp(2.4f * dt, 0.0f, 1.0f);
    const float targetClumpVy = 95.0f + effectiveFallSpeed() * 35.0f;
    const float clumpGravity = 900.0f;
    const float clumpMaxFallSpeed = 420.0f + effectiveFallSpeed() * 140.0f;
    const float confettiTimePhase = static_cast<float>(std::fmod(m_time * 6.5, kTwoPi));

    for (size_t i = 0; i < m_sparkles.size();) {
        SparkleParticle &s = m_sparkles[i];
        s.life += overBudget ? (dt * (s.confettiType == 0 && !s.isSnowClump ? 1.85f : 1.25f)) : dt;
        if (s.life >= s.maxLife || (s.fallsToGround && s.y > monH + 120.0f)) {
            m_sparkles[i] = m_sparkles.back();
            m_sparkles.pop_back();
            continue;
        }
        if (s.depositsOnBottom) {
            const float windX = sampleWindAt(s.y, timeWindBase) * 0.75f;
            s.vx += (windX - s.vx) * depositWindBlend;
        }
        if (s.confettiType > 0) {
            s.vx *= confettiDrag;
            s.x += (s.vx + fastSin(confettiTimePhase + s.phase) * 42.0f) * dt;
            s.y += s.vy * dt;
            const float targetConfettiVy = 62.0f + 32.0f * (0.5f + 0.5f * s.phaseSin);
            s.vy += (targetConfettiVy - s.vy) * confettiVyBlend;
            s.rotation += 5.4f * dt;
        } else {
            s.x += s.vx * dt;
            s.y += s.vy * dt;
            if (s.fallsToGround) {
                s.vy = std::min(s.vy + clumpGravity * dt, clumpMaxFallSpeed);
            } else if (s.isSnowClump) {
                s.vy += (targetClumpVy - s.vy) * clumpVyBlend;
            } else {
                s.vx *= sparkleDrag;
                s.vy += 18.0f * dt;
            }
            s.rotation += 2.4f * dt;
        }
        // Event effects (sleigh stardust, gift bursts, shake clumps) must leave the
        // screen naturally instead of wrapping to the opposite edge.
        if (s.x < -96.0f || s.x > monW + 96.0f) {
            m_sparkles[i] = m_sparkles.back();
            m_sparkles.pop_back();
            continue;
        }

        if (!m_surfaces.empty() &&
            (s.fallsToGround ||
             (s.depositsOnBottom && m_config.accumulationHeightLimit > 0.5f &&
              (m_computeMode || allowCpuSurfaceDeposit)))) {
            AccumSurface &bottom = m_surfaces[0];
            const int bins = static_cast<int>(bottom.heights.size());
            if (bins > 0) {
                const float relX = s.x - bottom.localX;
                const bool inSpan = relX >= 0.0f && relX < bottom.width;
                if (inSpan || s.fallsToGround) {
                    const int bin = std::clamp(
                        static_cast<int>(relX / static_cast<float>(kBinWidthPx)),
                        0, bins - 1);
                    const float topY = bottom.localY - bottom.heights[bin];
                    if (s.y >= topY) {
                        if (inSpan && s.depositsOnBottom && m_config.accumulationHeightLimit > 0.5f) {
                            if (m_computeMode) {
                                enqueueGpuDeposit(bin, s.depositGain);
                            } else if (allowCpuSurfaceDeposit &&
                                       bottom.heights[bin] < m_config.accumulationHeightLimit) {
                                depositToSurface(bottom, bin, s.depositGain, m_config.accumulationHeightLimit);
                            }
                        }
                        m_sparkles[i] = m_sparkles.back();
                        m_sparkles.pop_back();
                        continue;
                    }
                }
            }
        }
        ++i;
    }

    // Free-floating golden stardust behind airborne gifts + gentle ongoing twinkle on landed gifts
    size_t airborneIdx[16];
    int airborneGifts = 0;
    size_t landedIdx[16];
    int landedGifts = 0;
    for (size_t gi = 0; gi < m_gifts.size(); ++gi) {
        const GiftDrop &g = m_gifts[gi];
        if (g.opening) {
            continue;
        }
        if (!g.landed && airborneGifts < 16) {
            airborneIdx[airborneGifts++] = gi;
        } else if (g.landed && g.life < g.maxLife - 1.2f && landedGifts < 16) {
            landedIdx[landedGifts++] = gi;
        }
    }
    if (airborneGifts > 0) {
        m_giftSparkleAccum += dt * 16.0f * static_cast<float>(airborneGifts);
        std::uniform_int_distribution<int> airPickDist(0, airborneGifts - 1);
        while (m_giftSparkleAccum >= 1.0f && static_cast<int>(m_sparkles.size()) < ambientCap) {
            m_giftSparkleAccum -= 1.0f;
            const GiftDrop &pick = m_gifts[airborneIdx[airPickDist(m_rng)]];
            SparkleParticle sp;
            sp.x = pick.x + (random01() - 0.5f) * 26.0f * pick.sizeScale;
            sp.y = pick.y - (16.0f + random01() * 34.0f) * pick.sizeScale;
            sp.vx = -pick.vx * 0.35f + (random01() - 0.5f) * 58.0f;
            sp.vy = -18.0f - random01() * 40.0f;
            sp.size = 4.6f + random01() * 6.2f;
            sp.rotation = random01() * 6.2831853f;
            sp.phase = random01() * 6.2831853f;
            sp.life = 0.0f;
            sp.maxLife = 0.65f + random01() * 0.55f;
            sp.isSnowClump = false;
            m_sparkles.push_back(sp);
        }
        if (m_giftSparkleAccum > 4.0f) {
            m_giftSparkleAccum = 0.0f;
        }
    } else {
        m_giftSparkleAccum = 0.0f;
    }

    if (landedGifts > 0) {
        m_landedGiftSparkleAccum += dt * 3.8f * static_cast<float>(landedGifts);
        std::uniform_int_distribution<int> landedPickDist(0, landedGifts - 1);
        while (m_landedGiftSparkleAccum >= 1.0f && static_cast<int>(m_sparkles.size()) < ambientCap) {
            m_landedGiftSparkleAccum -= 1.0f;
            const GiftDrop &pick = m_gifts[landedIdx[landedPickDist(m_rng)]];
            SparkleParticle sp;
            sp.x = pick.x + (random01() - 0.5f) * 34.0f * pick.sizeScale;
            sp.y = pick.y - (8.0f + random01() * 28.0f) * pick.sizeScale;
            sp.vx = (random01() - 0.5f) * 32.0f;
            sp.vy = -12.0f - random01() * 18.0f;
            sp.size = 3.8f + random01() * 3.8f;
            sp.rotation = random01() * 6.2831853f;
            sp.phase = random01() * 6.2831853f;
            sp.life = 0.0f;
            sp.maxLife = 0.65f + random01() * 0.45f;
            sp.isSnowClump = false;
            m_sparkles.push_back(sp);
        }
        if (m_landedGiftSparkleAccum > 3.0f) {
            m_landedGiftSparkleAccum = 0.0f;
        }
    } else {
        m_landedGiftSparkleAccum = 0.0f;
    }

    if (!m_config.reindeerEnabled || !sleigh.active) {
        return;
    }

    const float localX = sleigh.globalX - static_cast<float>(m_screenRect.x());
    const float localY = sleigh.globalY - static_cast<float>(m_screenRect.y());

    if (localX < -160.0f || localX > monW + 160.0f || localY < -80.0f || localY > monH + 80.0f) {
        return;
    }

    m_sparkleSpawnAccum += dt * 28.0f;

    const float sleighScale = std::max(0.5f, sleigh.scale);
    const float tailOffset = (sleigh.flipX ? 92.0f : -92.0f) * sleighScale;
    const int sleighCap = std::min(72, ambientCap);
    while (m_sparkleSpawnAccum >= 1.0f && static_cast<int>(m_sparkles.size()) < sleighCap) {
        m_sparkleSpawnAccum -= 1.0f;
        SparkleParticle sp;
        sp.x = localX + tailOffset + (random01() - 0.5f) * 28.0f * sleighScale;
        sp.y = localY + 14.0f * sleighScale + (random01() - 0.5f) * 26.0f * sleighScale;
        sp.vx = (sleigh.flipX ? 1.0f : -1.0f) * (20.0f + random01() * 35.0f);
        sp.vy = (random01() - 0.5f) * 26.0f;
        sp.size = 5.0f + random01() * 7.5f;
        sp.rotation = random01() * 6.2831853f;
        sp.phase = random01() * 6.2831853f;
        sp.life = 0.0f;
        sp.maxLife = 0.55f + random01() * 0.55f;
        sp.isSnowClump = false;
        m_sparkles.push_back(sp);
    }
}

void SnowSimulation::updateGiftDrops(float dt, const GlobalSleighState &sleigh)
{
    const float monW = static_cast<float>(m_screenRect.width());
    const float groundY = bottomSurfaceY();
    const float giftOpenDrag = std::exp(-6.0f * dt);
    const float giftFallDrag = std::exp(-1.8f * dt);
    const float swayTimePhase = static_cast<float>(std::fmod(m_time * 2.1, kTwoPi));

    if (!sleigh.active) {
        m_giftPassInitialized = false;
        m_giftsRemainingThisPass = 0;
        m_nextGiftCooldown = 0.0f;
    } else if (m_config.reindeerEnabled && m_config.sleighGiftDropEnabled) {
        const int maxCount = std::clamp(m_config.giftMaxCount, 1, 8);
        if (!m_giftPassInitialized) {
            m_giftPassInitialized = true;
            std::uniform_int_distribution<int> countPick(1, maxCount);
            m_giftsRemainingThisPass = countPick(m_rng);
            m_nextGiftCooldown = 0.0f;
        }
        if (m_nextGiftCooldown > 0.0f) {
            m_nextGiftCooldown = std::max(0.0f, m_nextGiftCooldown - dt);
        }
        const float localX = sleigh.globalX - static_cast<float>(m_screenRect.x());
        const float localY = sleigh.globalY - static_cast<float>(m_screenRect.y());
        if (m_giftsRemainingThisPass > 0 && m_nextGiftCooldown <= 0.0f && m_gifts.size() < 16 &&
            localX > monW * 0.14f && localX < monW * 0.86f &&
            localY > 10.0f && localY < groundY - 80.0f) {
            --m_giftsRemainingThisPass;
            std::uniform_int_distribution<int> variantDist(0, 3);
            std::uniform_int_distribution<int> chuteStyleDist(0, 3);
            std::uniform_int_distribution<int> chuteColorDist(0, 2);
            std::uniform_real_distribution<float> scaleDist(0.58f, 1.65f);
            const float cadenceScale = (maxCount > 4) ? (4.0f / static_cast<float>(maxCount)) : 1.0f;
            std::uniform_real_distribution<float> delayDist(0.75f * cadenceScale, 1.85f * cadenceScale);
            m_nextGiftCooldown = delayDist(m_rng);

            GiftDrop g;
            std::uniform_real_distribution<float> jitterX(-14.0f, 14.0f);
            std::uniform_int_distribution<int> ribbonPickDist(0, 2);
            static constexpr std::array<std::array<int, 3>, 4> kContrastingRibbons = {{
                {{0, 1, 3}}, // Red box   -> Gold, Ivory, Ice Mint
                {{0, 1, 2}}, // Green box -> Gold, Ivory, Candy Red
                {{0, 1, 2}}, // Blue box  -> Gold, Ivory, Candy Red
                {{0, 1, 3}}, // Plum box  -> Gold, Ivory, Ice Mint
            }};
            g.sizeScale = scaleDist(m_rng);
            g.style = variantDist(m_rng);
            g.ribbonStyle = kContrastingRibbons[static_cast<size_t>(g.style)][static_cast<size_t>(ribbonPickDist(m_rng))];
            g.chuteStyle = chuteStyleDist(m_rng);
            g.chuteColor = chuteColorDist(m_rng);
            const float sleighScale = std::max(0.5f, sleigh.scale);
            const float baseGiftSize = 36.0f * std::clamp(m_config.giftScale, 0.5f, 2.5f);
            const float giftSize = baseGiftSize * g.sizeScale;
            const float basketOffsetX = (sleigh.flipX ? 64.0f : -64.0f) * sleighScale;
            g.x = std::clamp(localX + basketOffsetX + jitterX(m_rng), 32.0f, std::max(32.0f, monW - 32.0f));
            // Offset g.y so the top of the parachute canopy starts directly beneath the sleigh runners
            g.y = std::min(groundY - 12.0f, localY + 30.0f * sleighScale + giftSize * 1.68f);
            g.vx = (sleigh.flipX ? -18.0f : 18.0f) + (random01() - 0.5f) * 24.0f;
            g.vy = 42.0f;
            g.landed = false;
            g.life = 0.0f;
            g.maxLife = 9.0f;
            m_gifts.push_back(g);
        }
    }

    for (size_t i = 0; i < m_gifts.size();) {
        GiftDrop &g = m_gifts[i];
        if (g.opening) {
            g.vx *= giftOpenDrag;
            g.vy *= giftOpenDrag;
            g.openElapsed += dt;
            if (g.openElapsed >= 0.24f) {
                // Explode into golden Christmas sparks, fluttering colorful confetti, and festive winter snowflakes
                const float baseGiftSize = 36.0f * std::clamp(m_config.giftScale, 0.5f, 2.5f);
                const float giftSize = baseGiftSize * std::clamp(g.sizeScale, 0.50f, 1.80f);
                const float bx = g.x;
                const float by = g.y - giftSize * 0.34f;

                // 16 golden Christmas star sparks (tightened GPU fill/overdraw budget)
                const size_t burstCap = static_cast<size_t>(
                    std::clamp(qRound(260.0f * (0.55f + 0.45f * m_densityScale)), 140, 260));
                for (int s = 0; s < 16 && m_sparkles.size() < burstCap; ++s) {
                    const float ang = random01() * 6.2831853f;
                    const float spd = 65.0f + random01() * 245.0f;
                    SparkleParticle sp;
                    sp.x = bx + std::cos(ang) * 6.0f;
                    sp.y = by + std::sin(ang) * 6.0f;
                    sp.vx = std::cos(ang) * spd;
                    sp.vy = std::sin(ang) * spd - 45.0f;
                    sp.size = 6.5f + random01() * 9.0f;
                    sp.rotation = random01() * 6.2831853f;
                    sp.phase = random01() * 6.2831853f;
                    sp.phaseSin = fastSin(sp.phase);
                    sp.life = 0.0f;
                    sp.maxLife = 0.65f + random01() * 0.70f;
                    sp.isSnowClump = false;
                    sp.confettiType = 0;
                    m_sparkles.push_back(sp);
                }
                // 24 colorful fluttering Christmas confetti pieces
                for (int c = 0; c < 24 && m_sparkles.size() < burstCap; ++c) {
                    const float ang = -0.25f - random01() * 2.64f;
                    const float spd = 110.0f + random01() * 230.0f;
                    SparkleParticle sp;
                    sp.x = bx + (random01() - 0.5f) * 14.0f;
                    sp.y = by + (random01() - 0.5f) * 14.0f;
                    sp.vx = std::cos(ang) * spd;
                    sp.vy = std::sin(ang) * spd;
                    sp.size = 6.0f + random01() * 6.5f;
                    sp.rotation = random01() * 6.2831853f;
                    sp.phase = random01() * 6.2831853f;
                    sp.phaseSin = fastSin(sp.phase);
                    sp.life = 0.0f;
                    sp.maxLife = 1.35f + random01() * 1.10f;
                    sp.isSnowClump = false;
                    sp.confettiType = 1 + (c % 5);
                    m_sparkles.push_back(sp);
                }
                // 12 soft twinkling winter snowflakes ("Christmas feeling")
                for (int w = 0; w < 12 && m_sparkles.size() < burstCap; ++w) {
                    const float ang = random01() * 6.2831853f;
                    const float spd = 45.0f + random01() * 130.0f;
                    SparkleParticle sp;
                    sp.x = bx + (random01() - 0.5f) * 12.0f;
                    sp.y = by + (random01() - 0.5f) * 12.0f;
                    sp.vx = std::cos(ang) * spd;
                    sp.vy = std::sin(ang) * spd - 35.0f;
                    sp.size = 4.2f + random01() * 5.8f;
                    sp.rotation = random01() * 6.2831853f;
                    sp.phase = random01() * 6.2831853f;
                    sp.phaseSin = fastSin(sp.phase);
                    sp.life = 0.0f;
                    sp.maxLife = 1.15f + random01() * 0.85f;
                    sp.isSnowClump = true;
                    sp.depositsOnBottom = true;
                    sp.depositGain = 1.0f;
                    m_sparkles.push_back(sp);
                }

                m_gifts[i] = m_gifts.back();
                m_gifts.pop_back();
                continue;
            }
            ++i;
            continue;
        }
        if (!g.landed) {
            const float sway = 22.0f * fastSin(swayTimePhase + static_cast<float>(g.style) * 1.7f + g.sizeScale * 3.1f);
            g.x = std::clamp(g.x + (g.vx + sway) * dt, 24.0f, std::max(24.0f, monW - 24.0f));
            g.vx *= giftFallDrag;
            // Smaller gifts drop faster; larger parachutes catch more air and descend more gently
            const float sizeSpeedMult = std::clamp(1.42f - 0.42f * g.sizeScale, 0.68f, 1.38f);
            const float targetVy = 94.0f * sizeSpeedMult * std::clamp(m_config.giftFallSpeed, 0.4f, 2.2f);
            g.vy += (targetVy - g.vy) * std::clamp(1.6f * dt, 0.0f, 1.0f);
            g.y += g.vy * dt;
            if (g.y >= groundY - 5.0f) {
                g.y = groundY - 5.0f;
                g.landed = true;
                g.life = 0.0f;
            }
        } else {
            g.y = groundY - 5.0f;
            g.life += dt;
            if (g.life >= g.maxLife) {
                m_gifts[i] = m_gifts.back();
                m_gifts.pop_back();
                continue;
            }
        }
        ++i;
    }
}

void SnowSimulation::stepGpuAux(float dt, const GlobalSleighState &sleigh)
{
    if (dt <= 0.0f) {
        return;
    }
    dt = std::min(dt, 0.1f);

    m_time += static_cast<double>(dt);
    updateWeatherGust(dt);
    const float cursorDecay = std::exp(-6.0f * dt);
    m_cursorVx *= cursorDecay;
    m_cursorVy *= cursorDecay;
    m_cursorMotionStrength *= std::exp(-5.5f * dt);

    updateCursorStillAndShed(dt);
    updateSparkles(dt, sleigh, false);
    updateGiftDrops(dt, sleigh);
    updateSnowballs(dt);
    updateSnowClumps(dt);

    for (AccumSurface &surf : m_surfaces) {
        if (surf.kind == SurfaceKind::Window) {
            surf.shakeCooldown = std::max(0.0f, surf.shakeCooldown - dt);
            surf.shakeEnergy = std::max(0.0f, surf.shakeEnergy - dt * 0.75f);
            // Mirror CPU relaxSurfaces window icicle growth gate: requires snow on the row
            // (or window snow disabled) and no active gust; otherwise icicles decay.
            // prevLocalY is advanced by the compute backend after it uploads the pre-move
            // surface snapshot (see advanceGpuPrevLocalY).
            if (m_config.iciclesEnabled && m_config.windowIciclesEnabled &&
                (surf.hasSnow || m_computeMode || !m_config.windowSnowEnabled) &&
                m_config.accumulationHeightLimit > 0.5f && m_gustFactor < 0.25f) {
                surf.icicleGrowth = std::min(1.0f, surf.icicleGrowth + dt * 0.03f);
            } else {
                surf.icicleGrowth = std::max(0.0f, surf.icicleGrowth - dt * 0.10f);
            }
        }
    }

    m_sparkleInstances.resize(m_sparkles.size());
    for (size_t i = 0; i < m_sparkles.size(); ++i) {
        packSparkleInstance(m_sparkles[i], m_sparkleInstances[i]);
    }
}

int SnowSimulation::findGiftAt(float localX, float localY, float giftScale, QRectF *outRect) const
{
    if (!m_config.giftClickEnabled || m_gifts.empty()) {
        return -1;
    }
    const float baseGiftSize = 36.0f * std::clamp(giftScale, 0.5f, 2.5f);
    int bestIdx = -1;
    float bestDistSq = 1e12f;
    QRectF bestRect;

    for (size_t i = 0; i < m_gifts.size(); ++i) {
        const GiftDrop &g = m_gifts[i];
        if (g.opening) {
            continue;
        }
        const QRectF hitRect = computeGiftHitRect(g, baseGiftSize);
        if (!hitRect.contains(localX, localY)) {
            continue;
        }
        const QPointF center = hitRect.center();
        const float dx = localX - static_cast<float>(center.x());
        const float dy = localY - static_cast<float>(center.y());
        const float dSq = dx * dx + dy * dy;
        if (dSq <= bestDistSq) {
            bestDistSq = dSq;
            bestIdx = static_cast<int>(i);
            bestRect = hitRect;
        }
    }

    if (bestIdx >= 0 && outRect) {
        *outRect = bestRect;
    }
    return bestIdx;
}

bool SnowSimulation::findHoveredGiftRect(float giftScale, QRectF &outBoxRect, int *outGiftIndex) const
{
    if (outGiftIndex) {
        *outGiftIndex = -1;
    }
    if (!m_config.giftClickEnabled || !m_hasCursor || m_gifts.empty()) {
        return false;
    }
    const float speedSq = m_cursorVx * m_cursorVx + m_cursorVy * m_cursorVy;
    const bool cursorActive = (m_cursorMotionStrength > 0.02f) || (speedSq > 25.0f) || (m_cursorIdleSec <= 1.25f);
    if (!cursorActive) {
        return false;
    }
    const int bestIdx = findGiftAt(m_cursorX, m_cursorY, giftScale, &outBoxRect);
    if (bestIdx < 0) {
        return false;
    }
    if (outGiftIndex) {
        *outGiftIndex = bestIdx;
    }
    return true;
}

bool SnowSimulation::triggerGiftClick(float localX, float localY, float giftScale)
{
    const int idx = findGiftAt(localX, localY, giftScale, nullptr);
    if (idx < 0) {
        return false;
    }
    GiftDrop &best = m_gifts[static_cast<size_t>(idx)];
    best.opening = true;
    best.openElapsed = 0.0f;
    return true;
}

void SnowSimulation::step(float dt, const GlobalSleighState &sleigh)
{
    if (dt <= 0.0f) {
        return;
    }
    dt = std::min(dt, 0.1f);

    m_time += static_cast<double>(dt);
    updateWeatherGust(dt);

    const float cursorDecay = std::exp(-6.0f * dt);
    m_cursorVx *= cursorDecay;
    m_cursorVy *= cursorDecay;
    m_cursorMotionStrength *= std::exp(-5.5f * dt);

    updateCursorStillAndShed(dt);

    const float monW = static_cast<float>(m_screenRect.width());
    const float monH = static_cast<float>(m_screenRect.height());
    const float radius = m_config.mouseRepulsionRadius;
    const float radiusSq = radius * radius;
    const float force = m_config.mouseRepulsionForce * m_cursorMotionStrength;
    const bool cursorNearScreen = m_hasCursor &&
                                  !m_cursorCapActive &&
                                  (m_cursorMotionStrength > 0.04f) &&
                                  (m_cursorX >= -radius && m_cursorX <= monW + radius) &&
                                  (m_cursorY >= -radius && m_cursorY <= monH + radius);

    const float parallaxFactor = m_config.parallaxDepth;
    const float relaxFactor = 1.0f - std::exp(-3.4f * dt);
    const float margin = 48.0f;

    // Precompute time-only wind components once per frame
    const float timeWindBase = sampleTimeWindBase(m_time);
    const float windTimePhase = static_cast<float>(std::fmod(m_time * 0.28, kTwoPi));
    const float flutterTime = shaderTime();
    const float windStrength = effectiveWindStrength();
    const float flutterWindScale = 0.45f + 0.55f * windStrength;
    const float fallSpeed = effectiveFallSpeed();

    updateSparkles(dt, sleigh);
    updateGiftDrops(dt, sleigh);
    updateSnowballs(dt);
    updateSnowClumps(dt);

    const float flakeScale = m_config.flakeScale;
    const float bgWindX = timeWindBase * windStrength * 0.42f;
    const float bgVyScale = fallSpeed * 0.56f;
    const float bgSizeMult = 0.78f * flakeScale;

    const size_t flakeCount = static_cast<size_t>(std::clamp(
        m_activeParticleCount, 0, static_cast<int>(m_particles.size())));
    m_instances.resize(flakeCount + m_sparkles.size());

    for (size_t i = 0; i < flakeCount; ++i) {
        Particle &p = m_particles[i];
        if (p.layer == 0) {
            // Single shared distant background plane: no per-flake depth/relax/cursor/accumulation calculations
            const float bgVx = bgWindX + fastSin(flutterTime * p.flutterFreq + p.phase) * p.flutterAmp * flutterWindScale;
            const float bgVy = p.baseSpeed * bgVyScale;
            p.x += bgVx * dt;
            p.y += bgVy * dt;

            if (p.x < -margin) {
                p.x += monW + margin * 2.0f;
            } else if (p.x > monW + margin) {
                p.x -= monW + margin * 2.0f;
            }
            if (p.y > monH + p.size + 12.0f) {
                resetParticleToTop(p, timeWindBase);
            }

            SnowInstanceData &inst = m_instances[i];
            inst.x = p.x;
            inst.y = p.y;
            inst.size = p.size * bgSizeMult;
            inst.rotation = p.rotation;
            inst.alpha = p.alpha;
            inst.softness = p.softness;
            inst.spriteIndex = p.spriteIndex;
            inst.depth = p.depth;
            continue;
        }

        const float prevY = p.y;

        const float depthScale = std::clamp(0.55f + (p.depth - 0.55f) * parallaxFactor, 0.20f, 1.35f);

        const float windAtY = (timeWindBase + 11.0f * fastSin(windTimePhase + p.y * 0.0038f)) * windStrength;
        const float windX = windAtY * (0.45f + 0.70f * depthScale);
        const float flutterX = fastSin(flutterTime * p.flutterFreq + p.phase) * p.flutterAmp * flutterWindScale;
        const float targetVx = windX + flutterX;
        const float targetVy = p.baseSpeed * fallSpeed * (0.55f + 0.55f * depthScale);

        p.vx += (targetVx - p.vx) * relaxFactor;
        p.vy += (targetVy - p.vy) * relaxFactor;

        if (cursorNearScreen && force > 0.1f) {
            const float dx = p.x - m_cursorX;
            const float dy = p.y - m_cursorY;
            const float distSq = dx * dx + dy * dy;
            if (distSq < radiusSq && distSq > 1e-3f) {
                const float dist = std::sqrt(distSq);
                const float invDist = 1.0f / dist;
                float falloff = 1.0f - (dist / radius);
                falloff *= falloff;

                const float reactivity = 0.35f + 0.65f * p.depth;
                const float nx = dx * invDist;
                const float ny = dy * invDist;

                const float pushPx = std::clamp(force * 0.085f * falloff * reactivity * dt, 0.0f, 18.0f);
                p.x += nx * pushPx;
                p.y += ny * pushPx;

                p.vx += nx * force * falloff * reactivity * dt * 5.2f;
                p.vy += ny * force * falloff * reactivity * dt * 4.5f;

                p.vx += (-ny * p.swirlSign) * force * 0.85f * falloff * reactivity * dt * 4.0f;
                p.vy += (nx * p.swirlSign) * force * 0.85f * falloff * reactivity * dt * 4.0f;

                p.vx += m_cursorVx * 0.85f * falloff * reactivity * dt * 7.0f;
                p.vy += m_cursorVy * 0.85f * falloff * reactivity * dt * 7.0f;
                p.vx = std::clamp(p.vx, -1200.0f, 1200.0f);
                p.vy = std::clamp(p.vy, -900.0f, 1200.0f);
            }
        }

        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.rotation += p.rotSpeed * dt;

        if (p.x < -margin) {
            p.x += monW + margin * 2.0f;
        } else if (p.x > monW + margin) {
            p.x -= monW + margin * 2.0f;
        }

        if (tryDepositFlake(p, prevY) || p.y > monH + p.size + 12.0f) {
            resetParticleToTop(p, timeWindBase);
        }

        SnowInstanceData &inst = m_instances[i];
        inst.x = p.x;
        inst.y = p.y;
        inst.size = p.size * (0.72f + 0.28f * depthScale) * flakeScale;
        inst.rotation = p.rotation;
        inst.alpha = p.alpha;
        inst.softness = p.softness;
        inst.spriteIndex = p.spriteIndex;
        inst.depth = p.depth;
    }

    for (size_t i = 0; i < m_sparkles.size(); ++i) {
        packSparkleInstance(m_sparkles[i], m_instances[flakeCount + i]);
    }

    for (AccumSurface &surf : m_surfaces) {
        surf.prevLocalY = surf.localY;
    }

    m_relaxDtAccum += dt;
    if (m_relaxDtAccum >= 0.022f || (m_cursorMotionStrength > 0.1f && hasCursorOnScreen())) {
        const float relaxDt = m_relaxDtAccum;
        m_relaxDtAccum = 0.0f;
        relaxSurfaces(relaxDt);
    }
    ++m_cpuInstancesRevision;
}