#pragma once

#include "CachedShaderProgram.h"
#include "Config.h"
#include "SnowSimulation.h"

#include <QHash>
#include <QOpenGLFunctions_4_3_Core>
#include <QString>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class GpuComputeBackend : protected QOpenGLFunctions_4_3_Core
{
public:
    static constexpr int kVboRingSize = 4;

    GpuComputeBackend() = default;
    ~GpuComputeBackend() = default;

    bool initialize(GLuint quadVbo);
    void destroy();

    bool hasDispatched() const { return m_firstDispatched; }

    // Non-destructive readback of authoritative GPU height rows (skips rows with
    // pending CPU->GPU height writes) for periodic/shutdown persistence saves.
    void readbackHeights(SnowSimulation &simulation, uint32_t skipRowsMask = 0u);

    // Compute->CPU handoff: pull the authoritative GPU height rows, slide-event tail and
    // pending deposits back into the simulation, and restore particles when possible.
    void readbackToSimulation(SnowSimulation &simulation);

    // Returns false if runtime compute verification fails and caller should fall back to CPU simulation
    bool stepAndDraw(float dt,
                     int substeps,
                     bool paused,
                     float viewW,
                     float viewH,
                     const SnowConfig &config,
                     const GlobalSleighState &sleigh,
                     SnowSimulation &simulation,
                     GLuint &heightTex,
                     int &heightTexWidth,
                     GLuint instanceVboSlot,
                     size_t &instanceVboCapSlot,
                     GLuint snowVaoSlot,
                     const std::function<void(int)> &drawAccumFn,
                     const std::function<void(int, GLuint, float, float)> &drawSnowFn,
                     const std::function<void()> &drawMidOverlayFn = {});

private:
    struct GpuSurfaceData {
        float localX, localY, width, pad0;
        int bins, active, isCursor, pad2;
    };

    struct VboSlotSync {
        GLuint vbo = 0;
        uint64_t stepRev = 0;
    };

    struct TrackedSurfaceRow {
        QString id;
        int bins = 0;
        int clipBinOffset = 0;
        float unclippedWidth = 0.0f;
    };

    struct HiddenGpuWindowRow {
        QString id;
        int bins = 0;
        int clipBinOffset = 0;
        float unclippedWidth = 0.0f;
        std::vector<float> heights;
    };
    static constexpr size_t kMaxHiddenGpuRows = 64;

    static std::unique_ptr<CachedShaderProgram> compileComputeProgram(const char *compRes);
    void setUniformValueUint(CachedShaderProgram &program, const char *name, GLuint value);
    void syncSurfaceBuffers(bool forceClearAccum,
                            SnowSimulation &simulation,
                            GLuint &heightTex,
                            int &heightTexWidth);
    int gpuRowForSurface(const SnowSimulation &simulation, int cpuRow) const;
    void drainSlideEventTail(SnowSimulation &simulation, int heightTexWidth);
    void routeClipLossFromBackup(int row,
                                 int newBins,
                                 int prevRow,
                                 int prevBins,
                                 int srcStart,
                                 int copyCount,
                                 int texW,
                                 SnowSimulation &simulation);
    bool isVboSlotSynced(GLuint vbo) const;
    void markVboSlotSynced(GLuint vbo, uint64_t stepRev);
    void invalidateVboSlot(GLuint vbo);

    bool m_active = false;
    bool m_firstDispatched = false;
    bool m_hasShaderWrites = false;
    bool m_verified = false;
    bool m_forceImageStore = true;

    std::unique_ptr<CachedShaderProgram> m_simProgram;
    std::unique_ptr<CachedShaderProgram> m_accumProgram;

    GLuint m_particleSbo = 0;
    std::array<GLuint, kVboRingSize> m_surfaceSbos{};
    std::array<GLuint, kVboRingSize> m_visSbos{};
    int m_surfRingIdx = 0;
    GLuint m_depositSbo = 0;
    GLuint m_heightSbo = 0;
    GLuint m_depositBackupSbo = 0;
    GLuint m_heightBackupSbo = 0;

    std::array<GLuint, kVboRingSize> m_fxVaos{};
    std::array<GLuint, kVboRingSize> m_fxVbos{};
    int m_fxRingIdx = 0;
    bool m_fxDirty = true;
    int m_fxUploadedCount = 0;

    int m_particleCount = 0;       // allocated/uploaded pool size in m_particleSbo
    int m_activeParticleCount = 0; // simulation/draw cursor (<= m_particleCount)
    int m_surfaceCount = 0;
    int m_heightTexWidth = 0;
    bool m_hasPendingResample = false;
    std::array<GLint, SnowSimulation::kMaxSurfaces * 4> m_resampleInfo{};
    uint32_t m_frameCounter = 0;
    uint64_t m_simStepRevision = 0;
    float m_lastAccumLimit = -1.0f;
    float m_lastWindowAccumLimit = -1.0f;
    float m_lastFlakeScale = 1.0f;
    float m_accumDtAccum = 0.0f;
    bool m_lastWindowSnowEnabled = true;

    std::array<VboSlotSync, kVboRingSize> m_vboSlotSync{};
    size_t m_vboSlotNextIdx = 0;

    uint32_t m_visUploadRevision = 0;
    uint32_t m_visUploadLayoutRevision = 0;
    std::array<uint32_t, kVboRingSize> m_visSlotRevision{};
    std::array<uint32_t, kVboRingSize> m_visSlotLayoutRevision{};
    std::vector<float> m_visUpload;
    std::vector<TrackedSurfaceRow> m_trackedRows;
    std::vector<TrackedSurfaceRow> m_prevTrackedRows;
    uint32_t m_trackedRowsLayoutRev = 0;
    QHash<QString, int> m_prevRowByIdCache;
    uint32_t m_prevRowCacheLayoutRev = 0;
    bool m_prevRowCacheValid = false;
    std::vector<GpuSurfaceData> m_surfsScratch;
    std::vector<float> m_zeroRowHeightsScratch;
    std::vector<float> m_avalancheReadbackScratch;
    std::vector<float> m_avalancheHeightsScratch;
    std::vector<float> m_clipHeightScratch;
    std::vector<uint32_t> m_clipDepositScratch;
    std::vector<HiddenGpuWindowRow> m_hiddenGpuRows;
};
