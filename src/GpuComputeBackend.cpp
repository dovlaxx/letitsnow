#include "GpuComputeBackend.h"

#include <QDebug>
#include <QHash>
#include <QVector2D>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

std::unique_ptr<CachedShaderProgram> GpuComputeBackend::compileComputeProgram(const char *compRes)
{
    auto prog = std::make_unique<CachedShaderProgram>();
    if (!prog->addShaderFromSourceFile(QOpenGLShader::Compute, QString::fromLatin1(compRes))) {
        qWarning() << "[linux-snow] Compute shader error:" << compRes << prog->log();
        return nullptr;
    }
    if (!prog->link()) {
        qWarning() << "[linux-snow] Compute shader link error:" << prog->log();
        return nullptr;
    }
    return prog;
}

void GpuComputeBackend::setUniformValueUint(CachedShaderProgram &program, const char *name, GLuint value)
{
    const GLint loc = program.uniformLocation(name);
    if (loc >= 0) {
        glUniform1ui(loc, value);
    }
}

bool GpuComputeBackend::initialize(GLuint quadVbo)
{
    if (!initializeOpenGLFunctions()) {
        return false;
    }

    m_simProgram = compileComputeProgram(":/shaders/snow_sim.comp");
    m_accumProgram = compileComputeProgram(":/shaders/snow_accum.comp");
    if (!m_simProgram || !m_accumProgram) {
        m_simProgram.reset();
        m_accumProgram.reset();
        return false;
    }

    glGenBuffers(1, &m_particleSbo);
    glGenBuffers(kVboRingSize, m_surfaceSbos.data());
    glGenBuffers(1, &m_depositSbo);
    glGenBuffers(1, &m_heightSbo);
    glGenBuffers(1, &m_depositBackupSbo);
    glGenBuffers(1, &m_heightBackupSbo);
    glGenBuffers(kVboRingSize, m_visSbos.data());
    m_surfRingIdx = 0;

    glGenVertexArrays(kVboRingSize, m_fxVaos.data());
    glGenBuffers(kVboRingSize, m_fxVbos.data());
    for (int i = 0; i < kVboRingSize; ++i) {
        const size_t slot = static_cast<size_t>(i);
        glBindVertexArray(m_fxVaos[slot]);

        glBindBuffer(GL_ARRAY_BUFFER, quadVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);

        glBindBuffer(GL_ARRAY_BUFFER, m_fxVbos[slot]);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(260 * sizeof(SnowInstanceData)),
                     nullptr,
                     GL_STREAM_DRAW);

        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(SnowInstanceData),
                              reinterpret_cast<void *>(0));
        glVertexAttribDivisor(1, 1);

        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(SnowInstanceData),
                              reinterpret_cast<void *>(offsetof(SnowInstanceData, alpha)));
        glVertexAttribDivisor(2, 1);
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    m_active = true;
    m_firstDispatched = false;
    m_hasShaderWrites = false;
    m_verified = false;
    m_forceImageStore = true;
    m_fxRingIdx = 0;
    m_fxDirty = true;
    m_fxUploadedCount = 0;
    m_particleCount = 0;
    m_activeParticleCount = 0;
    m_surfaceCount = 0;
    m_heightTexWidth = 0;
    m_frameCounter = 0;
    m_simStepRevision = 0;
    m_lastAccumLimit = -1.0f;
    m_lastWindowAccumLimit = -1.0f;
    m_lastFlakeScale = 1.0f;
    m_accumDtAccum = 0.0f;
    m_vboSlotSync.fill(VboSlotSync{});
    m_vboSlotNextIdx = 0;
    m_visUploadRevision = 0;
    m_visUploadLayoutRevision = 0;
    m_visSlotRevision.fill(0);
    m_visSlotLayoutRevision.fill(0);
    m_trackedRows.clear();
    m_prevTrackedRows.clear();
    m_trackedRowsLayoutRev = 0;
    m_prevRowByIdCache.clear();
    m_prevRowCacheLayoutRev = 0;
    m_prevRowCacheValid = false;
    return true;
}

void GpuComputeBackend::destroy()
{
    if (m_particleSbo) { glDeleteBuffers(1, &m_particleSbo); m_particleSbo = 0; }
    for (int i = 0; i < kVboRingSize; ++i) {
        const size_t idx = static_cast<size_t>(i);
        if (m_surfaceSbos[idx]) { glDeleteBuffers(1, &m_surfaceSbos[idx]); m_surfaceSbos[idx] = 0; }
        if (m_visSbos[idx]) { glDeleteBuffers(1, &m_visSbos[idx]); m_visSbos[idx] = 0; }
    }
    if (m_depositSbo) { glDeleteBuffers(1, &m_depositSbo); m_depositSbo = 0; }
    if (m_heightSbo) { glDeleteBuffers(1, &m_heightSbo); m_heightSbo = 0; }
    if (m_depositBackupSbo) { glDeleteBuffers(1, &m_depositBackupSbo); m_depositBackupSbo = 0; }
    if (m_heightBackupSbo) { glDeleteBuffers(1, &m_heightBackupSbo); m_heightBackupSbo = 0; }

    for (int i = 0; i < kVboRingSize; ++i) {
        const size_t idx = static_cast<size_t>(i);
        if (m_fxVbos[idx]) { glDeleteBuffers(1, &m_fxVbos[idx]); m_fxVbos[idx] = 0; }
        if (m_fxVaos[idx]) { glDeleteVertexArrays(1, &m_fxVaos[idx]); m_fxVaos[idx] = 0; }
    }

    m_simProgram.reset();
    m_accumProgram.reset();
    m_active = false;
    m_firstDispatched = false;
    m_hasShaderWrites = false;
    m_verified = false;
    m_forceImageStore = true;
    m_fxRingIdx = 0;
    m_fxDirty = true;
    m_fxUploadedCount = 0;
    m_particleCount = 0;
    m_activeParticleCount = 0;
    m_surfaceCount = 0;
    m_heightTexWidth = 0;
    m_frameCounter = 0;
    m_simStepRevision = 0;
    m_lastAccumLimit = -1.0f;
    m_lastWindowAccumLimit = -1.0f;
    m_lastFlakeScale = 1.0f;
    m_accumDtAccum = 0.0f;
    m_vboSlotSync.fill(VboSlotSync{});
    m_vboSlotNextIdx = 0;
    m_visUploadRevision = 0;
    m_visUploadLayoutRevision = 0;
    m_visSlotRevision.fill(0);
    m_visSlotLayoutRevision.fill(0);
    m_trackedRows.clear();
    m_prevTrackedRows.clear();
    m_trackedRowsLayoutRev = 0;
    m_prevRowByIdCache.clear();
    m_prevRowCacheLayoutRev = 0;
    m_prevRowCacheValid = false;
}

bool GpuComputeBackend::isVboSlotSynced(GLuint vbo) const
{
    if (vbo == 0 || m_simStepRevision == 0) {
        return false;
    }
    for (const VboSlotSync &entry : m_vboSlotSync) {
        if (entry.vbo == vbo) {
            return entry.stepRev == m_simStepRevision;
        }
    }
    return false;
}

void GpuComputeBackend::markVboSlotSynced(GLuint vbo, uint64_t stepRev)
{
    if (vbo == 0) {
        return;
    }
    for (VboSlotSync &entry : m_vboSlotSync) {
        if (entry.vbo == vbo || entry.vbo == 0) {
            entry.vbo = vbo;
            entry.stepRev = stepRev;
            return;
        }
    }
    m_vboSlotSync[m_vboSlotNextIdx] = VboSlotSync{vbo, stepRev};
    m_vboSlotNextIdx = (m_vboSlotNextIdx + 1) % kVboRingSize;
}

void GpuComputeBackend::invalidateVboSlot(GLuint vbo)
{
    if (vbo == 0) {
        return;
    }
    for (VboSlotSync &entry : m_vboSlotSync) {
        if (entry.vbo == vbo) {
            entry.stepRev = 0;
            return;
        }
    }
}

void GpuComputeBackend::syncSurfaceBuffers(bool forceClearAccum,
                                           SnowSimulation &simulation,
                                           GLuint &heightTex,
                                           int &heightTexWidth)
{
    const int texW = simulation.maxBins();
    const int texH = SnowSimulation::kMaxSurfaces;
    const bool sizeChanged = (texW != heightTexWidth || heightTex == 0);
    m_heightTexWidth = texW;
    bool emittedBufferBarrier = false;
    auto ensureComputeToBufferUpdateBarrier = [&]() {
        if (m_hasShaderWrites && !emittedBufferBarrier) {
            glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
            emittedBufferBarrier = true;
        }
    };

    if (sizeChanged) {
        // All storage buffers were recreated; prior shader writes are gone.
        m_hasShaderWrites = false;
        m_prevRowCacheValid = false;
        m_accumDtAccum = 0.0f;
        heightTexWidth = texW;

        if (heightTex) {
            glDeleteTextures(1, &heightTex);
            heightTex = 0;
        }
        glGenTextures(1, &heightTex);
        glBindTexture(GL_TEXTURE_2D, heightTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RG32F, texW, texH);
        glBindTexture(GL_TEXTURE_2D, 0);

        const size_t totalCells = static_cast<size_t>(texW) * static_cast<size_t>(texH);
        const size_t depositWords = totalCells + SnowSimulation::kSlideEventTailWords;
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_depositSbo);
        glBufferData(GL_SHADER_STORAGE_BUFFER,
                     static_cast<GLsizeiptr>(depositWords * sizeof(uint32_t)),
                     nullptr,
                     GL_DYNAMIC_DRAW);
        glClearBufferData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, GL_RED_INTEGER,
                          GL_UNSIGNED_INT, nullptr);

        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_depositBackupSbo);
        glBufferData(GL_SHADER_STORAGE_BUFFER,
                     static_cast<GLsizeiptr>(totalCells * sizeof(uint32_t)),
                     nullptr,
                     GL_DYNAMIC_COPY);

        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
        glBufferData(GL_SHADER_STORAGE_BUFFER,
                     static_cast<GLsizeiptr>(totalCells * 2 * sizeof(float)),
                     nullptr,
                     GL_DYNAMIC_DRAW);
        glClearBufferData(GL_SHADER_STORAGE_BUFFER, GL_RG32F, GL_RG, GL_FLOAT, nullptr);

        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightBackupSbo);
        glBufferData(GL_SHADER_STORAGE_BUFFER,
                     static_cast<GLsizeiptr>(totalCells * 2 * sizeof(float)),
                     nullptr,
                     GL_DYNAMIC_COPY);

        m_visUpload.assign(totalCells, 0.0f);
        m_trackedRows.assign(static_cast<size_t>(texH), TrackedSurfaceRow{});
        m_prevTrackedRows.assign(static_cast<size_t>(texH), TrackedSurfaceRow{});
        m_visUploadRevision = 0;
        m_visUploadLayoutRevision = 0;
        m_visSlotRevision.fill(0);
        m_visSlotLayoutRevision.fill(0);

        for (int s = 0; s < kVboRingSize; ++s) {
            const size_t slot = static_cast<size_t>(s);
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_surfaceSbos[slot]);
            glBufferData(GL_SHADER_STORAGE_BUFFER,
                         static_cast<GLsizeiptr>(static_cast<size_t>(texH) * sizeof(GpuSurfaceData)),
                         nullptr,
                         GL_DYNAMIC_DRAW);

            glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_visSbos[slot]);
            glBufferData(GL_SHADER_STORAGE_BUFFER,
                         static_cast<GLsizeiptr>(m_visUpload.size() * sizeof(float)),
                         nullptr,
                         GL_DYNAMIC_DRAW);
        }
    } else if (forceClearAccum) {
        ensureComputeToBufferUpdateBarrier();
        m_accumDtAccum = 0.0f;
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_depositSbo);
        glClearBufferData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, GL_RED_INTEGER,
                          GL_UNSIGNED_INT, nullptr);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
        glClearBufferData(GL_SHADER_STORAGE_BUFFER, GL_RG32F, GL_RG, GL_FLOAT, nullptr);
    }

    const int prevSurfaceCount = m_surfaceCount;
    const auto &surfaces = simulation.surfaces();
    m_surfaceCount = std::min<int>(texH, static_cast<int>(surfaces.size()));
    m_hasPendingResample = false;
    m_resampleInfo.fill(0);

    m_surfsScratch.resize(static_cast<size_t>(texH));
    const uint32_t curVisRev = simulation.visibilityRevision();
    const uint32_t curLayoutRev = simulation.surfaceLayoutRevision();
    const bool visCpuDirty =
        sizeChanged || curVisRev != m_visUploadRevision || curLayoutRev != m_visUploadLayoutRevision;
    if (visCpuDirty) {
        std::fill(m_visUpload.begin(), m_visUpload.end(), 0.0f);
        m_forceImageStore = true;
    }
    if (sizeChanged || forceClearAccum) {
        m_forceImageStore = true;
    }
    if (m_trackedRows.size() != static_cast<size_t>(texH)) {
        m_trackedRows.assign(static_cast<size_t>(texH), TrackedSurfaceRow{});
    }

    const bool canPreserveRows = !sizeChanged && !forceClearAccum;
    if (!canPreserveRows) {
        m_hiddenGpuRows.clear();
    }
    m_prevTrackedRows.swap(m_trackedRows);
    m_trackedRows.assign(static_cast<size_t>(texH), TrackedSurfaceRow{});

    // Cache live GPU heights for windows that vanished (e.g. minimized) before rows are cleared/reused.
    if (canPreserveRows && m_lastWindowSnowEnabled && curLayoutRev != m_trackedRowsLayoutRev &&
        m_heightSbo != 0) {
        for (int pr = 1; pr < prevSurfaceCount; ++pr) {
            const TrackedSurfaceRow &prev = m_prevTrackedRows[static_cast<size_t>(pr)];
            if (prev.id.isEmpty() || prev.id == QLatin1String("__cursor__") || prev.bins <= 0) {
                continue;
            }
            bool stillActive = false;
            for (int r = 1; r < m_surfaceCount; ++r) {
                if (surfaces[static_cast<size_t>(r)].id == prev.id) {
                    stillActive = true;
                    break;
                }
            }
            if (stillActive) {
                continue;
            }
            ensureComputeToBufferUpdateBarrier();
            const int readBins = std::min(texW, prev.bins);
            m_clipHeightScratch.resize(static_cast<size_t>(readBins) * 2);
            const GLintptr srcOff = static_cast<GLintptr>(
                static_cast<size_t>(pr) * static_cast<size_t>(texW) * 2 * sizeof(float));
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
            glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, srcOff,
                               static_cast<GLsizeiptr>(m_clipHeightScratch.size() * sizeof(float)),
                               m_clipHeightScratch.data());
            bool anySnow = false;
            std::vector<float> cachedHeights(static_cast<size_t>(readBins), 0.0f);
            for (int b = 0; b < readBins; ++b) {
                const float h = m_clipHeightScratch[static_cast<size_t>(b) * 2 + 0];
                cachedHeights[static_cast<size_t>(b)] = h;
                if (h > 0.01f) {
                    anySnow = true;
                }
            }
            if (anySnow) {
                HiddenGpuWindowRow entry;
                entry.id = prev.id;
                entry.bins = readBins;
                entry.clipBinOffset = prev.clipBinOffset;
                entry.unclippedWidth = prev.unclippedWidth;
                entry.heights = std::move(cachedHeights);
                const auto existing = std::find_if(
                    m_hiddenGpuRows.begin(), m_hiddenGpuRows.end(),
                    [&prev](const HiddenGpuWindowRow &h) { return h.id == prev.id; });
                if (existing != m_hiddenGpuRows.end()) {
                    *existing = std::move(entry);
                } else {
                    if (m_hiddenGpuRows.size() >= kMaxHiddenGpuRows) {
                        m_hiddenGpuRows.erase(m_hiddenGpuRows.begin());
                    }
                    m_hiddenGpuRows.push_back(std::move(entry));
                }
            }
        }
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    }

    bool anyRowNeedsBackup = false;
    if (canPreserveRows) {
        // Cache the previous-row id map across geometry-only surface updates (fast-path
        // drags reuse the same layout revision); it is rebuilt only when the layout changes.
        if (!m_prevRowCacheValid || m_prevRowCacheLayoutRev != m_trackedRowsLayoutRev) {
            m_prevRowByIdCache.clear();
            m_prevRowByIdCache.reserve(texH);
            for (int pr = 1; pr < texH; ++pr) {
                const QString &pid = m_prevTrackedRows[static_cast<size_t>(pr)].id;
                if (!pid.isEmpty() && !m_prevRowByIdCache.contains(pid)) {
                    m_prevRowByIdCache.insert(pid, pr);
                }
            }
            m_prevRowCacheLayoutRev = m_trackedRowsLayoutRev;
            m_prevRowCacheValid = true;
        }
        for (int row = 1; row < m_surfaceCount; ++row) {
            const AccumSurface &s = surfaces[static_cast<size_t>(row)];
            if (s.id.isEmpty()) {
                continue;
            }
            const auto it = m_prevRowByIdCache.constFind(s.id);
            if (it == m_prevRowByIdCache.constEnd()) {
                continue;
            }
            const int prevRow = it.value();
            const TrackedSurfaceRow &prev = m_prevTrackedRows[static_cast<size_t>(prevRow)];
            const bool remapped = (prevRow != row);
            const bool shifted =
                (s.clipBinOffset != prev.clipBinOffset) &&
                (std::abs(s.unclippedWidth - prev.unclippedWidth) < 1.0f);
            const bool resized =
                (std::abs(s.unclippedWidth - prev.unclippedWidth) >= 1.0f) &&
                prev.bins > 1 && s.heights.size() > 1;
            const bool binTailClipped =
                std::min<int>(texW, static_cast<int>(s.heights.size())) < prev.bins;
            if (remapped || shifted || resized || binTailClipped) {
                anyRowNeedsBackup = true;
                break;
            }
        }
    }

    if (anyRowNeedsBackup) {
        ensureComputeToBufferUpdateBarrier();
        const int copyRows = std::clamp(std::max(prevSurfaceCount, m_surfaceCount), 1, texH);
        const size_t copyCells = static_cast<size_t>(texW) * static_cast<size_t>(copyRows);
        glBindBuffer(GL_COPY_READ_BUFFER, m_heightSbo);
        glBindBuffer(GL_COPY_WRITE_BUFFER, m_heightBackupSbo);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0,
                            static_cast<GLsizeiptr>(copyCells * 2 * sizeof(float)));

        glBindBuffer(GL_COPY_READ_BUFFER, m_depositSbo);
        glBindBuffer(GL_COPY_WRITE_BUFFER, m_depositBackupSbo);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0,
                            static_cast<GLsizeiptr>(copyCells * sizeof(uint32_t)));
        glBindBuffer(GL_COPY_READ_BUFFER, 0);
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
    }

    auto seedRowHeights = [&](int row, const AccumSurface &s) {
        ensureComputeToBufferUpdateBarrier();
        const GLintptr dstOffsetH =
            static_cast<GLintptr>(static_cast<size_t>(row) * static_cast<size_t>(texW) * 2 * sizeof(float));
        m_zeroRowHeightsScratch.assign(static_cast<size_t>(texW) * 2, 0.0f);
        const int bins = std::min<int>(texW, static_cast<int>(s.heights.size()));
        for (int b = 0; b < bins; ++b) {
            m_zeroRowHeightsScratch[static_cast<size_t>(b) * 2 + 0] =
                s.heights[static_cast<size_t>(b)];
        }
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, dstOffsetH,
                        static_cast<GLsizeiptr>(m_zeroRowHeightsScratch.size() * sizeof(float)),
                        m_zeroRowHeightsScratch.data());
        m_forceImageStore = true;
    };

    for (int row = 0; row < texH; ++row) {
        GpuSurfaceData &gs = m_surfsScratch[static_cast<size_t>(row)];
        TrackedSurfaceRow newRow;
        if (row < m_surfaceCount) {
            const AccumSurface &s = surfaces[static_cast<size_t>(row)];
            const int bins = std::min<int>(texW, static_cast<int>(s.heights.size()));
            const int isCursor = (s.kind == SurfaceKind::CursorCap) ? 1 : 0;
            gs = GpuSurfaceData{s.localX, s.localY, s.width, s.prevLocalY, bins, 1, isCursor, 0};
            if (visCpuDirty) {
                std::copy_n(s.visibility.begin(), bins,
                            &m_visUpload[static_cast<size_t>(row) * static_cast<size_t>(texW)]);
            }
            newRow = TrackedSurfaceRow{s.id, bins, s.clipBinOffset, s.unclippedWidth};
        } else {
            gs = GpuSurfaceData{0.0f, 0.0f, 0.0f, 0.0f, 0, 0, 0, 0};
        }

        if (row > 0) {
            const GLintptr rowOffsetDep =
                static_cast<GLintptr>(static_cast<size_t>(row) * static_cast<size_t>(texW) * sizeof(uint32_t));
            const GLintptr rowOffsetH =
                static_cast<GLintptr>(static_cast<size_t>(row) * static_cast<size_t>(texW) * 2 * sizeof(float));

            if (canPreserveRows) {
                int prevRow = -1;
                if (!newRow.id.isEmpty()) {
                    const auto it = m_prevRowByIdCache.constFind(newRow.id);
                    if (it != m_prevRowByIdCache.constEnd()) {
                        prevRow = it.value();
                    }
                }

                if (prevRow > 0) {
                    const TrackedSurfaceRow &prev = m_prevTrackedRows[static_cast<size_t>(prevRow)];
                    const bool sameWidth = (std::abs(newRow.unclippedWidth - prev.unclippedWidth) < 1.0f);
                    const int binShift = sameWidth ? (newRow.clipBinOffset - prev.clipBinOffset) : 0;
                    const bool needsResample = !sameWidth && prev.bins > 1 && newRow.bins > 1;
                    const bool needsBackupCopy = !needsResample && ((prevRow != row) || (binShift != 0));

                    if (needsResample) {
                        const size_t rIdx = static_cast<size_t>(row) * 4;
                        m_resampleInfo[rIdx + 0] = prevRow;
                        m_resampleInfo[rIdx + 1] = std::min(texW, prev.bins);
                        m_resampleInfo[rIdx + 2] = std::min(texW, newRow.bins);
                        m_resampleInfo[rIdx + 3] = 1;
                        m_hasPendingResample = true;
                        m_forceImageStore = true;
                    } else if (needsBackupCopy) {
                        ensureComputeToBufferUpdateBarrier();
                        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_depositSbo);
                        glClearBufferSubData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, rowOffsetDep,
                                             static_cast<GLsizeiptr>(static_cast<size_t>(texW) * sizeof(uint32_t)),
                                             GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
                        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
                        glClearBufferSubData(GL_SHADER_STORAGE_BUFFER, GL_RG32F, rowOffsetH,
                                             static_cast<GLsizeiptr>(static_cast<size_t>(texW) * 2 * sizeof(float)),
                                             GL_RG, GL_FLOAT, nullptr);

                        const int srcLimit = std::min(texW, prev.bins);
                        const int dstLimit = std::min(texW, newRow.bins);
                        const int dstStart = std::max(0, -binShift);
                        const int srcStart = std::max(0, binShift);
                        const int copyCount = std::max(0, std::min(dstLimit - dstStart, srcLimit - srcStart));

                        if (copyCount > 0) {
                            const GLintptr srcDep = static_cast<GLintptr>(
                                (static_cast<size_t>(prevRow) * static_cast<size_t>(texW) +
                                 static_cast<size_t>(srcStart)) * sizeof(uint32_t));
                            const GLintptr dstDep = static_cast<GLintptr>(
                                (static_cast<size_t>(row) * static_cast<size_t>(texW) +
                                 static_cast<size_t>(dstStart)) * sizeof(uint32_t));
                            glBindBuffer(GL_COPY_READ_BUFFER, m_depositBackupSbo);
                            glBindBuffer(GL_COPY_WRITE_BUFFER, m_depositSbo);
                            glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, srcDep, dstDep,
                                                static_cast<GLsizeiptr>(static_cast<size_t>(copyCount) * sizeof(uint32_t)));

                            const GLintptr srcH = static_cast<GLintptr>(
                                (static_cast<size_t>(prevRow) * static_cast<size_t>(texW) +
                                 static_cast<size_t>(srcStart)) * 2 * sizeof(float));
                            const GLintptr dstH = static_cast<GLintptr>(
                                (static_cast<size_t>(row) * static_cast<size_t>(texW) +
                                 static_cast<size_t>(dstStart)) * 2 * sizeof(float));
                            glBindBuffer(GL_COPY_READ_BUFFER, m_heightBackupSbo);
                            glBindBuffer(GL_COPY_WRITE_BUFFER, m_heightSbo);
                            glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, srcH, dstH,
                                                static_cast<GLsizeiptr>(static_cast<size_t>(copyCount) * 2 * sizeof(float)));

                            glBindBuffer(GL_COPY_READ_BUFFER, 0);
                            glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
                        }
                        // Source bins clipped off by the layout shift are not copied into the
                        // destination row; route their height + deposit mass to slide/clumps
                        // (slide on) or the bottom-row deposits (slide off).
                        routeClipLossFromBackup(row, newRow.bins, prevRow, prev.bins, srcStart,
                                                copyCount, texW, simulation);
                        m_forceImageStore = true;
                    } else if (newRow.bins < prev.bins) {
                        // Window shrank in place: clear stale tail bins beyond newRow.bins
                        const int clearStart = std::clamp(newRow.bins, 0, texW);
                        const int clearEnd = std::clamp(prev.bins, 0, texW);
                        const int clearCount = clearEnd - clearStart;
                        if (clearCount > 0) {
                            ensureComputeToBufferUpdateBarrier();
                            const GLintptr tailDep = static_cast<GLintptr>(
                                (static_cast<size_t>(row) * static_cast<size_t>(texW) +
                                 static_cast<size_t>(clearStart)) * sizeof(uint32_t));
                            const GLintptr tailH = static_cast<GLintptr>(
                                (static_cast<size_t>(row) * static_cast<size_t>(texW) +
                                 static_cast<size_t>(clearStart)) * 2 * sizeof(float));
                            glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_depositSbo);
                            glClearBufferSubData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, tailDep,
                                                 static_cast<GLsizeiptr>(static_cast<size_t>(clearCount) * sizeof(uint32_t)),
                                                 GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
                            glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
                            glClearBufferSubData(GL_SHADER_STORAGE_BUFFER, GL_RG32F, tailH,
                                                 static_cast<GLsizeiptr>(static_cast<size_t>(clearCount) * 2 * sizeof(float)),
                                                 GL_RG, GL_FLOAT, nullptr);
                            m_forceImageStore = true;
                        }
                        const int srcLimit = std::min(texW, prev.bins);
                        const int copyCount = std::min(srcLimit, newRow.bins);
                        routeClipLossFromBackup(row, newRow.bins, prevRow, prev.bins, 0,
                                                copyCount, texW, simulation);
                    }
                } else if (m_prevTrackedRows[static_cast<size_t>(row)].id != newRow.id) {
                    ensureComputeToBufferUpdateBarrier();
                    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_depositSbo);
                    glClearBufferSubData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, rowOffsetDep,
                                         static_cast<GLsizeiptr>(static_cast<size_t>(texW) * sizeof(uint32_t)),
                                         GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
                    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
                    glClearBufferSubData(GL_SHADER_STORAGE_BUFFER, GL_RG32F, rowOffsetH,
                                         static_cast<GLsizeiptr>(static_cast<size_t>(texW) * 2 * sizeof(float)),
                                         GL_RG, GL_FLOAT, nullptr);
                    m_forceImageStore = true;

                    bool restoredHidden = false;
                    if (!newRow.id.isEmpty() && m_lastWindowSnowEnabled) {
                        const auto hidIt = std::find_if(
                            m_hiddenGpuRows.begin(), m_hiddenGpuRows.end(),
                            [&newRow](const HiddenGpuWindowRow &h) { return h.id == newRow.id; });
                        if (hidIt != m_hiddenGpuRows.end() && row < m_surfaceCount) {
                            const int dstBins = std::min<int>(texW, newRow.bins);
                            std::vector<float> restored(static_cast<size_t>(dstBins), 0.0f);
                            if (std::abs(newRow.unclippedWidth - hidIt->unclippedWidth) < 1.0f) {
                                const int shift = newRow.clipBinOffset - hidIt->clipBinOffset;
                                const int srcBins = static_cast<int>(hidIt->heights.size());
                                for (int b = 0; b < dstBins; ++b) {
                                    const int sb = b + shift;
                                    if (sb >= 0 && sb < srcBins) {
                                        restored[static_cast<size_t>(b)] =
                                            hidIt->heights[static_cast<size_t>(sb)];
                                    }
                                }
                            } else {
                                SnowSimulation::resampleHeights(hidIt->heights, restored);
                            }
                            m_zeroRowHeightsScratch.assign(static_cast<size_t>(texW) * 2, 0.0f);
                            for (int b = 0; b < dstBins; ++b) {
                                m_zeroRowHeightsScratch[static_cast<size_t>(b) * 2 + 0] =
                                    restored[static_cast<size_t>(b)];
                            }
                            glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
                            glBufferSubData(
                                GL_SHADER_STORAGE_BUFFER, rowOffsetH,
                                static_cast<GLsizeiptr>(m_zeroRowHeightsScratch.size() * sizeof(float)),
                                m_zeroRowHeightsScratch.data());
                            m_hiddenGpuRows.erase(hidIt);
                            restoredHidden = true;
                        }
                    }
                    if (!restoredHidden && row < m_surfaceCount &&
                        surfaces[static_cast<size_t>(row)].hasSnow) {
                        seedRowHeights(row, surfaces[static_cast<size_t>(row)]);
                    }
                }
            } else if (!canPreserveRows && !forceClearAccum && row < m_surfaceCount &&
                       surfaces[static_cast<size_t>(row)].hasSnow) {
                seedRowHeights(row, surfaces[static_cast<size_t>(row)]);
            }
        } else if (!canPreserveRows && !forceClearAccum && row < m_surfaceCount &&
                   surfaces[static_cast<size_t>(row)].hasSnow) {
            seedRowHeights(row, surfaces[static_cast<size_t>(row)]);
        }

        m_trackedRows[static_cast<size_t>(row)] = std::move(newRow);
    }

    m_surfRingIdx = (m_surfRingIdx + 1) % kVboRingSize;
    const size_t activeSurfSlot = static_cast<size_t>(m_surfRingIdx);

    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_surfaceSbos[activeSurfSlot]);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                    static_cast<GLsizeiptr>(m_surfsScratch.size() * sizeof(GpuSurfaceData)),
                    m_surfsScratch.data());

    if (visCpuDirty) {
        m_visUploadRevision = curVisRev;
        m_visUploadLayoutRevision = curLayoutRev;
    }

    // Upload refreshed visibility only to the active ring slot so in-flight GPU slots never stall
    if (m_visSlotRevision[activeSurfSlot] != m_visUploadRevision ||
        m_visSlotLayoutRevision[activeSurfSlot] != m_visUploadLayoutRevision) {
        const GLsizeiptr visBytes = static_cast<GLsizeiptr>(m_visUpload.size() * sizeof(float));
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_visSbos[activeSurfSlot]);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, visBytes, m_visUpload.data());
        m_visSlotRevision[activeSurfSlot] = m_visUploadRevision;
        m_visSlotLayoutRevision[activeSurfSlot] = m_visUploadLayoutRevision;
    }
    m_trackedRowsLayoutRev = curLayoutRev;
    if (!m_prevRowCacheValid || m_prevRowCacheLayoutRev != curLayoutRev) {
        m_prevRowByIdCache.clear();
        m_prevRowByIdCache.reserve(texH);
        for (int pr = 1; pr < texH; ++pr) {
            const QString &pid = m_trackedRows[static_cast<size_t>(pr)].id;
            if (!pid.isEmpty() && !m_prevRowByIdCache.contains(pid)) {
                m_prevRowByIdCache.insert(pid, pr);
            }
        }
        m_prevRowCacheLayoutRev = curLayoutRev;
        m_prevRowCacheValid = true;
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
}

int GpuComputeBackend::gpuRowForSurface(const SnowSimulation &simulation, int cpuRow) const
{
    const auto &surfs = simulation.surfaces();
    if (cpuRow < 0 || cpuRow >= static_cast<int>(surfs.size())) {
        return -1;
    }
    if (cpuRow == 0) {
        return (m_surfaceCount > 0) ? 0 : -1;
    }
    const AccumSurface &s = surfs[static_cast<size_t>(cpuRow)];
    if (s.id.isEmpty()) {
        return (cpuRow < m_surfaceCount) ? cpuRow : -1;
    }
    for (int r = 1; r < m_surfaceCount && r < static_cast<int>(m_trackedRows.size()); ++r) {
        if (m_trackedRows[static_cast<size_t>(r)].id == s.id) {
            return r;
        }
    }
    return -1;
}

void GpuComputeBackend::drainSlideEventTail(SnowSimulation &simulation, int heightTexWidth)
{
    if (m_depositSbo == 0 || heightTexWidth <= 0) {
        return;
    }
    const int slideEventOffset = heightTexWidth * static_cast<int>(SnowSimulation::kMaxSurfaces);
    // Bounded readback of the slide event tail (<= ~800 bytes). Always drained and zeroed
    // regardless of windowSlideEnabled so a mid-run toggle never leaves stale events to
    // replay later; the simulation routes drained mass to taskbar snow when slide-off is
    // disabled.
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    std::array<uint32_t, SnowSimulation::kSlideEventTailWords> tail{};
    const GLintptr tailOffset =
        static_cast<GLintptr>(static_cast<size_t>(slideEventOffset) * sizeof(uint32_t));
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_depositSbo);
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                       tailOffset,
                       static_cast<GLsizeiptr>(tail.size() * sizeof(uint32_t)),
                       tail.data());
    const uint32_t zeroSlideWord = 0u;
    const GLintptr countOffset =
        static_cast<GLintptr>(static_cast<size_t>(slideEventOffset) * sizeof(uint32_t));
    const GLintptr overflowOffset =
        static_cast<GLintptr>((static_cast<size_t>(slideEventOffset) + 1 +
                               SnowSimulation::kMaxSnowClumps * 3) *
                              sizeof(uint32_t));
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, countOffset, sizeof(uint32_t), &zeroSlideWord);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, overflowOffset, sizeof(uint32_t), &zeroSlideWord);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    const uint32_t rawCount =
        std::min<uint32_t>(tail[0], static_cast<uint32_t>(SnowSimulation::kMaxSnowClumps));
    std::vector<GpuSlideEvent> events;
    events.reserve(rawCount);
    for (uint32_t i = 0; i < rawCount; ++i) {
        const size_t base = 1 + static_cast<size_t>(i) * 3;
        const uint32_t row = tail[base + 0];
        const uint32_t bin = tail[base + 1];
        const float massPx = static_cast<float>(tail[base + 2]) * 0.001f;
        if (massPx > 0.0f) {
            events.push_back(GpuSlideEvent{static_cast<int>(row), static_cast<int>(bin), massPx});
        }
    }
    const float overflowMass =
        static_cast<float>(tail[1 + SnowSimulation::kMaxSnowClumps * 3]) * 0.001f;
    if (!events.empty() || overflowMass > 0.0f) {
        simulation.applyGpuSlideEvents(events, overflowMass);
    }
}

void GpuComputeBackend::routeClipLossFromBackup(int row,
                                                int newBins,
                                                int prevRow,
                                                int prevBins,
                                                int srcStart,
                                                int copyCount,
                                                int texW,
                                                SnowSimulation &simulation)
{
    if (row <= 0 || prevRow <= 0 || texW <= 0 || newBins <= 0 ||
        m_heightBackupSbo == 0 || m_depositBackupSbo == 0) {
        return;
    }
    const int srcLimit = std::min(texW, prevBins);
    if (srcLimit <= 0) {
        return;
    }
    const int leftEnd = std::clamp(srcStart, 0, srcLimit);
    const int copied = std::max(0, copyCount);
    const int rightStart = std::clamp(srcStart + copied, 0, srcLimit);
    if (leftEnd <= 0 && rightStart >= srcLimit) {
        return;
    }
    if (m_hasShaderWrites) {
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    }
    m_clipHeightScratch.resize(static_cast<size_t>(texW) * 2);
    m_clipDepositScratch.resize(static_cast<size_t>(texW));
    const size_t rowBaseDep = static_cast<size_t>(prevRow) * static_cast<size_t>(texW);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightBackupSbo);
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                       static_cast<GLintptr>(rowBaseDep * 2 * sizeof(float)),
                       static_cast<GLsizeiptr>(static_cast<size_t>(texW) * 2 * sizeof(float)),
                       m_clipHeightScratch.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_depositBackupSbo);
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                       static_cast<GLintptr>(rowBaseDep * sizeof(uint32_t)),
                       static_cast<GLsizeiptr>(static_cast<size_t>(texW) * sizeof(uint32_t)),
                       m_clipDepositScratch.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    double leftMass = 0.0;
    double rightMass = 0.0;
    auto addBin = [&](int b, double &acc) {
        if (b < 0 || b >= srcLimit) {
            return;
        }
        const size_t idx = static_cast<size_t>(b);
        const float h = std::max(0.0f, m_clipHeightScratch[idx * 2]);
        acc += static_cast<double>(h) +
               static_cast<double>(m_clipDepositScratch[idx]) * 0.001;
    };
    for (int b = 0; b < leftEnd; ++b) {
        addBin(b, leftMass);
    }
    for (int b = rightStart; b < srcLimit; ++b) {
        addBin(b, rightMass);
    }
    if (leftMass > 1e-5 || rightMass > 1e-5) {
        simulation.routeGpuClippedEdgeLoss(row, newBins, static_cast<float>(leftMass),
                                           static_cast<float>(rightMass));
    }
}

void GpuComputeBackend::readbackHeights(SnowSimulation &simulation, uint32_t skipRowsMask)
{
    const int texW = (m_heightTexWidth > 0) ? m_heightTexWidth : simulation.maxBins();
    if (!m_hasShaderWrites || m_heightSbo == 0 || texW <= 0 || m_surfaceCount <= 0) {
        return;
    }
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    const size_t readCells = static_cast<size_t>(m_surfaceCount) * static_cast<size_t>(texW);
    m_avalancheReadbackScratch.assign(readCells * 2, 0.0f);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                       0,
                       static_cast<GLsizeiptr>(readCells * 2 * sizeof(float)),
                       m_avalancheReadbackScratch.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    const int surfaceCount = std::min<int>(m_surfaceCount,
                                           static_cast<int>(simulation.surfaces().size()));
    for (int i = 0; i < surfaceCount; ++i) {
        const AccumSurface &surf = simulation.surfaces()[static_cast<size_t>(i)];
        if (surf.pendingGpuHeightWrite ||
            (i < 32 && ((skipRowsMask >> static_cast<uint32_t>(i)) & 1u) != 0u)) {
            continue;
        }
        const int gpuRow = gpuRowForSurface(simulation, i);
        if (gpuRow < 0 || gpuRow >= m_surfaceCount) {
            continue;
        }
        const int bins = std::min<int>(texW, static_cast<int>(surf.heights.size()));
        if (bins <= 0) {
            continue;
        }
        m_avalancheHeightsScratch.resize(static_cast<size_t>(bins));
        const size_t rowBase = static_cast<size_t>(gpuRow) * static_cast<size_t>(texW) * 2;
        for (int b = 0; b < bins; ++b) {
            m_avalancheHeightsScratch[static_cast<size_t>(b)] =
                m_avalancheReadbackScratch[rowBase + static_cast<size_t>(b) * 2];
        }
        simulation.syncGpuHeights(i, m_avalancheHeightsScratch.data(), bins);
    }
}

void GpuComputeBackend::readbackToSimulation(SnowSimulation &simulation)
{
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    const int texW = (m_heightTexWidth > 0) ? m_heightTexWidth : simulation.maxBins();
    const uint32_t cpuNewerRows = simulation.consumeGpuHeightWriteMask();
    readbackHeights(simulation, cpuNewerRows);

    drainSlideEventTail(simulation, texW);
    simulation.flushPendingGpuDepositsToCpu();

    if (m_particleSbo != 0 && m_particleCount > 0) {
        std::vector<GpuParticleData> particles(static_cast<size_t>(m_particleCount));
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_particleSbo);
        glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                           0,
                           static_cast<GLsizeiptr>(particles.size() * sizeof(GpuParticleData)),
                           particles.data());
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        const int activeCount =
            (m_activeParticleCount >= 0) ? m_activeParticleCount : simulation.activeParticleCount();
        simulation.importGpuParticlePool(particles, activeCount);
    }

    // Clear any remaining compute-only per-surface intents so re-enabling compute later does
    // not replay stale avalanches/drag-shed requests.
    std::array<float, SnowSimulation::kMaxSurfaces> discardedShed{};
    simulation.consumeGpuAvalancheMask();
    simulation.consumeGpuDragShed(discardedShed);
    simulation.markAllSurfaceTexturesDirty();
}

bool GpuComputeBackend::stepAndDraw(float dt,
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
                                    const std::function<void()> &drawMidOverlayFn)
{
    if (!m_active) {
        return false;
    }

    const float clampedDt = (dt > 0.0f) ? std::min(dt, 0.1f) : 0.0f;
    if (paused) {
        // Entering/maintaining pause discards any pending accumulation interval so a paused
        // overlay never dispatches drift/melt with stale cursor timing.
        m_accumDtAccum = 0.0f;
    }
    const float stepDt = (!paused && clampedDt > 0.0f) ? clampedDt : 0.0f;
    const int simSubsteps = (stepDt > 0.0f) ? std::clamp(substeps, 1, 6) : 1;
    const float simSubstepDt = (stepDt > 0.0f) ? (stepDt / static_cast<float>(simSubsteps)) : 0.0f;
    const float startShaderTime = simulation.shaderTime();

    // Sync surface layout/move changes before any height readback or aux advance: CPU heights
    // are resampled by setWindowsGlobal(), so m_trackedRows/m_surfaceCount must match the new
    // layout before compute-mode readback maps rows by id.
    const bool clearRequested = simulation.consumeClearAccumRequested();
    if (clearRequested) {
        m_accumDtAccum = 0.0f;
    }
    if (simulation.consumeSurfacesDirty() || clearRequested ||
        heightTexWidth != simulation.maxBins() || heightTex == 0) {
        syncSurfaceBuffers(clearRequested, simulation, heightTex, heightTexWidth);
    }

    if (m_lastWindowSnowEnabled && !config.windowSnowEnabled && heightTexWidth > 0 &&
        m_depositSbo != 0 && m_heightSbo != 0) {
        if (m_hasShaderWrites) {
            glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        }
        const auto &surfs = simulation.surfaces();
        const int clearRows = std::min<int>(m_surfaceCount, static_cast<int>(surfs.size()));
        for (int row = 1; row < clearRows; ++row) {
            if (surfs[static_cast<size_t>(row)].kind != SurfaceKind::Window) {
                continue;
            }
            const GLintptr rowOffDep =
                static_cast<GLintptr>(static_cast<size_t>(row) * static_cast<size_t>(heightTexWidth) * sizeof(uint32_t));
            const GLintptr rowOffH =
                static_cast<GLintptr>(static_cast<size_t>(row) * static_cast<size_t>(heightTexWidth) * 2 * sizeof(float));
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_depositSbo);
            glClearBufferSubData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, rowOffDep,
                                 static_cast<GLsizeiptr>(static_cast<size_t>(heightTexWidth) * sizeof(uint32_t)),
                                 GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
            glClearBufferSubData(GL_SHADER_STORAGE_BUFFER, GL_RG32F, rowOffH,
                                 static_cast<GLsizeiptr>(static_cast<size_t>(heightTexWidth) * 2 * sizeof(float)),
                                 GL_RG, GL_FLOAT, nullptr);
            m_forceImageStore = true;
        }
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        m_hiddenGpuRows.clear();
    }
    m_lastWindowSnowEnabled = config.windowSnowEnabled;

    if (!paused && clampedDt > 0.0f) {
        const bool needHeightSync =
            !simulation.snowballs().empty() || !simulation.clumps().empty();
        if (needHeightSync && m_hasShaderWrites && heightTexWidth > 0 && m_heightSbo != 0 &&
            m_surfaceCount > 0) {
            // Only rows horizontally overlapped by an active clump/snowball can be touched by
            // CPU-side clump landing or snowball cratering this frame; read just those rows.
            const auto &surfs = simulation.surfaces();
            std::array<bool, SnowSimulation::kMaxSurfaces> rowNeeded{};
            auto markSpan = [&](float x, float margin, int excludeSurface) {
                for (int i = 0; i < static_cast<int>(surfs.size()) &&
                                i < SnowSimulation::kMaxSurfaces;
                     ++i) {
                    if (i == excludeSurface) {
                        continue;
                    }
                    const AccumSurface &s = surfs[static_cast<size_t>(i)];
                    if (x + margin < s.localX || x - margin > s.localX + s.width) {
                        continue;
                    }
                    const int gpuRow = gpuRowForSurface(simulation, i);
                    if (gpuRow >= 0 && gpuRow < m_surfaceCount &&
                        gpuRow < SnowSimulation::kMaxSurfaces) {
                        rowNeeded[static_cast<size_t>(gpuRow)] = true;
                    }
                }
            };
            for (const SnowClump &c : simulation.clumps()) {
                const float margin =
                    (std::abs(c.vx) + 300.0f) * stepDt + 96.0f;
                markSpan(c.x, margin, c.sourceSurface);
            }
            for (const Snowball &b : simulation.snowballs()) {
                const float margin =
                    (std::abs(b.vx) + 300.0f) * stepDt + b.radius * 2.0f + 96.0f;
                markSpan(b.x, margin, -1);
            }
            bool anyNeeded = false;
            for (int r = 0; r < m_surfaceCount && r < SnowSimulation::kMaxSurfaces; ++r) {
                anyNeeded = anyNeeded || rowNeeded[static_cast<size_t>(r)];
            }
            if (anyNeeded) {
                glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
                glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
                for (size_t i = 0; i < surfs.size(); ++i) {
                    const int gpuRow = gpuRowForSurface(simulation, static_cast<int>(i));
                    if (gpuRow < 0 || gpuRow >= m_surfaceCount ||
                        gpuRow >= SnowSimulation::kMaxSurfaces ||
                        !rowNeeded[static_cast<size_t>(gpuRow)]) {
                        continue;
                    }
                    const int bins = std::min<int>(heightTexWidth,
                                                   static_cast<int>(surfs[i].heights.size()));
                    if (bins <= 0) {
                        continue;
                    }
                    m_avalancheReadbackScratch.resize(static_cast<size_t>(bins) * 2);
                    const GLintptr rowOffH = static_cast<GLintptr>(
                        static_cast<size_t>(gpuRow) * static_cast<size_t>(heightTexWidth) * 2 *
                        sizeof(float));
                    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                                       rowOffH,
                                       static_cast<GLsizeiptr>(static_cast<size_t>(bins) * 2 *
                                                               sizeof(float)),
                                       m_avalancheReadbackScratch.data());
                    m_avalancheHeightsScratch.resize(static_cast<size_t>(bins));
                    for (int b = 0; b < bins; ++b) {
                        m_avalancheHeightsScratch[static_cast<size_t>(b)] =
                            m_avalancheReadbackScratch[static_cast<size_t>(b) * 2];
                    }
                    simulation.syncGpuHeights(static_cast<int>(i),
                                              m_avalancheHeightsScratch.data(), bins);
                }
                glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
            }
        }

        for (int sub = 0; sub < simSubsteps; ++sub) {
            simulation.stepGpuAux(simSubstepDt, sleigh);
        }
        m_fxDirty = true;

        const uint32_t craterRows = simulation.consumeGpuHeightWriteMask();
        if (craterRows != 0u && heightTexWidth > 0 && m_heightSbo != 0) {
            const auto &surfs = simulation.surfaces();
            const size_t maxRows = std::min<size_t>(32, surfs.size());
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
            for (size_t i = 0; i < maxRows; ++i) {
                if (((craterRows >> static_cast<uint32_t>(i)) & 1u) == 0u) {
                    continue;
                }
                const int gpuRow = gpuRowForSurface(simulation, static_cast<int>(i));
                if (gpuRow < 0 || gpuRow >= m_surfaceCount) {
                    continue;
                }
                m_zeroRowHeightsScratch.assign(static_cast<size_t>(heightTexWidth) * 2, 0.0f);
                const int bins = std::min<int>(heightTexWidth, static_cast<int>(surfs[i].heights.size()));
                for (int b = 0; b < bins; ++b) {
                    m_zeroRowHeightsScratch[static_cast<size_t>(b) * 2] =
                        surfs[i].heights[static_cast<size_t>(b)];
                }
                const GLintptr rowOffH = static_cast<GLintptr>(
                    static_cast<size_t>(gpuRow) * static_cast<size_t>(heightTexWidth) * 2 * sizeof(float));
                glBufferSubData(GL_SHADER_STORAGE_BUFFER,
                                rowOffH,
                                static_cast<GLsizeiptr>(m_zeroRowHeightsScratch.size() * sizeof(float)),
                                m_zeroRowHeightsScratch.data());
                m_forceImageStore = true;
            }
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        }
    }

    // Aux-step side effects (e.g. cursor-cap surface creation/removal) may mark surfaces dirty
    // again; sync them before dispatch so the GPU sees the same layout as the CPU this frame.
    if (simulation.consumeSurfacesDirty()) {
        syncSurfaceBuffers(false, simulation, heightTex, heightTexWidth);
    }

    if (simulation.consumeParticlePoolDirty()) {
        const std::vector<GpuParticleData> seedParticles = simulation.exportGpuParticlePool();
        m_particleCount = static_cast<int>(seedParticles.size());

        glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_particleSbo);
        glBufferData(GL_SHADER_STORAGE_BUFFER,
                     static_cast<GLsizeiptr>(seedParticles.size() * sizeof(GpuParticleData)),
                     seedParticles.data(),
                     GL_DYNAMIC_COPY);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        m_firstDispatched = false;
        m_activeParticleCount = -1;
        ++m_simStepRevision;
        m_vboSlotSync.fill(VboSlotSync{});
    }

    // Active particle cursor: density ramps (weather/adaptive) gate dispatch + draw with the
    // full pool already resident in m_particleSbo, so no buffer reallocation/rebuild is needed.
    {
        const int desiredActive =
            std::clamp(simulation.activeParticleCount(), 0, m_particleCount);
        if (desiredActive != m_activeParticleCount) {
            m_activeParticleCount = desiredActive;
            ++m_simStepRevision;
            m_vboSlotSync.fill(VboSlotSync{});
            m_fxDirty = true;
        }
    }

    const size_t requiredInstances = static_cast<size_t>(std::max(0, m_activeParticleCount));
    if (requiredInstances > instanceVboCapSlot) {
        instanceVboCapSlot = requiredInstances + 128;
        glBindBuffer(GL_ARRAY_BUFFER, instanceVboSlot);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(instanceVboCapSlot * sizeof(SnowInstanceData)),
                     nullptr,
                     GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        invalidateVboSlot(instanceVboSlot);
    }

    if ((m_lastAccumLimit >= 0.0f &&
         std::abs(config.accumulationHeightLimit - m_lastAccumLimit) > 0.01f) ||
        (m_lastWindowAccumLimit >= 0.0f &&
         std::abs(config.windowPileHeightLimit - m_lastWindowAccumLimit) > 0.01f)) {
        m_forceImageStore = true;
    }
    m_lastAccumLimit = config.accumulationHeightLimit;
    m_lastWindowAccumLimit = config.windowPileHeightLimit;

    if (std::abs(config.flakeScale - m_lastFlakeScale) > 0.001f) {
        m_lastFlakeScale = config.flakeScale;
        ++m_simStepRevision;
        m_vboSlotSync.fill(VboSlotSync{});
    }

    const bool canAccum = (config.accumulationHeightLimit > 0.5f && m_surfaceCount > 0 && heightTex != 0);
    uint32_t avalancheBits = 0u;
    std::array<float, SnowSimulation::kMaxSurfaces> dragShedSigned{};
    bool hasDragShed = false;
    std::vector<PendingGpuDeposit> extraDeposits;
    if (canAccum) {
        avalancheBits = simulation.consumeGpuAvalancheMask();
        simulation.consumeGpuDragShed(dragShedSigned);
        for (int r = 1; r < m_surfaceCount; ++r) {
            if (dragShedSigned[static_cast<size_t>(r)] != 0.0f) {
                hasDragShed = true;
                break;
            }
        }
        extraDeposits = simulation.consumePendingGpuDeposits();
    }
    // When accumulation cannot run at all (limit disabled, no surfaces or no height
    // texture), the queues stay inside the simulation: pending deposits keep merging
    // into the bounded queue/carry and avalanche/drag-shed flags persist until an
    // accum dispatch actually runs, instead of being consumed and silently dropped.

    const bool slotNeedsSync =
        (m_activeParticleCount > 0) && !isVboSlotSynced(instanceVboSlot);
    const bool runSim = (m_activeParticleCount > 0) &&
                        (stepDt > 0.0f || !m_firstDispatched || slotNeedsSync);
    const bool warmCursorActive = simulation.hasCursorOnScreen();
    if (canAccum && stepDt > 0.0f) {
        m_accumDtAccum = std::min(m_accumDtAccum + stepDt, 0.10f);
    } else if (!canAccum) {
        m_accumDtAccum = 0.0f;
    }
    const float accumIntervalSec = warmCursorActive ? 0.033f : 0.050f;
    const bool urgentAccum = !m_firstDispatched || avalancheBits != 0u || hasDragShed ||
                             m_forceImageStore || m_hasPendingResample ||
                             !extraDeposits.empty();
    const bool runAccum = canAccum && (urgentAccum || m_accumDtAccum >= accumIntervalSec);

    if (runSim || runAccum) {
        const float shaderTime = simulation.shaderTime();
        const float timeWindBase = simulation.currentTimeWindBase();

        bool cursorActive = false;
        float cx = 0.0f, cy = 0.0f, cvx = 0.0f, cvy = 0.0f;
        simulation.queryCursorState(cursorActive, cx, cy, cvx, cvy);

        const size_t activeSurfSlot = static_cast<size_t>(m_surfRingIdx);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_surfaceSbos[activeSurfSlot]);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_depositSbo);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_heightSbo);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, m_visSbos[activeSurfSlot]);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, m_heightBackupSbo);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, m_depositBackupSbo);

        GLenum stageErr = GL_NO_ERROR;
        const char *failStage = "none";
        auto recordStageErr = [&](const char *stage) {
            if (!m_verified && stageErr == GL_NO_ERROR) {
                const GLenum e = glGetError();
                if (e != GL_NO_ERROR) {
                    stageErr = e;
                    failStage = stage;
                }
            }
        };

        if (runSim) {
            if (!m_verified) {
                while (glGetError() != GL_NO_ERROR) {
                }
            }

            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_particleSbo);
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, instanceVboSlot);
            recordStageErr("simBindBuffers");

            m_simProgram->bind();
            setUniformValueUint(*m_simProgram, "uParticleCount",
                                static_cast<GLuint>(m_activeParticleCount));
            m_simProgram->setUniformValue("uDt", simSubstepDt);
            m_simProgram->setUniformValue("uTime", shaderTime);
            m_simProgram->setUniformValue("uScreenSize", QVector2D(viewW, viewH));
            m_simProgram->setUniformValue("uSurfaceCount", m_surfaceCount);
            m_simProgram->setUniformValue("uMaxBins", heightTexWidth);
            m_simProgram->setUniformValue("uBinWidth", static_cast<float>(SnowSimulation::kBinWidthPx));
            m_simProgram->setUniformValue("uFallSpeed", simulation.effectiveFallSpeed());
            m_simProgram->setUniformValue("uFlakeScale", config.flakeScale);
            m_simProgram->setUniformValue("uWindStrength", simulation.effectiveWindStrength());
            m_simProgram->setUniformValue("uAccumScale",
                                          simulation.weatherModifiers().accumScale);
            m_simProgram->setUniformValue("uAccumGain", config.accumulationGain);
            m_simProgram->setUniformValue("uTimeWindBase", timeWindBase);
            m_simProgram->setUniformValue("uParallaxFactor", config.parallaxDepth);
            // Clamp the relaxation factor for explicit-integration stability even if a
            // caller requests fewer substeps than the frame dt suggests.
            m_simProgram->setUniformValue(
                "uRelaxFactor",
                std::clamp(1.0f - std::exp(-3.4f * simSubstepDt), 0.0f, 0.24f));
            m_simProgram->setUniformValue("uAccumLimit", config.accumulationHeightLimit);
            m_simProgram->setUniformValue("uWindowAccumLimit", config.windowPileHeightLimit);
            m_simProgram->setUniformValue("uWindowSnowEnabled", config.windowSnowEnabled ? 1 : 0);
            setUniformValueUint(*m_simProgram,
                                "uWindowDepositLayerMask",
                                static_cast<GLuint>(SnowSimulation::kWindowDepositLayerMask));
            m_simProgram->setUniformValue(
                "uWindowDepositBoost",
                SnowSimulation::kBaseWindowDepositBoost * config.windowSnowBoost);
            const int simSlideEventOffset =
                (heightTexWidth > 0)
                    ? (heightTexWidth * static_cast<int>(SnowSimulation::kMaxSurfaces))
                    : -1;
            m_simProgram->setUniformValue("uWindowSlideEnabled",
                                          config.windowSlideEnabled ? 1 : 0);
            m_simProgram->setUniformValue(
                "uSlideEventOffset",
                (config.windowSlideEnabled && simSlideEventOffset >= 0) ? simSlideEventOffset : -1);
            m_simProgram->setUniformValue("uCursorActive", cursorActive ? 1 : 0);
            m_simProgram->setUniformValue("uCursorPos", QVector2D(cx, cy));
            m_simProgram->setUniformValue("uCursorVel", QVector2D(cvx, cvy));
            m_simProgram->setUniformValue("uRepulsionRadius", config.mouseRepulsionRadius);
            m_simProgram->setUniformValue("uRepulsionForce",
                                          config.mouseRepulsionForce * simulation.cursorMotionStrength());
            recordStageErr("simUniforms");

            const GLuint simGroups = static_cast<GLuint>((m_activeParticleCount + 127) / 128);
            for (int sub = 0; sub < simSubsteps; ++sub) {
                m_simProgram->setUniformValue(
                    "uTime",
                    startShaderTime + static_cast<float>(sub + 1) * simSubstepDt);
                setUniformValueUint(*m_simProgram, "uFrameSeed",
                                    static_cast<GLuint>(++m_frameCounter));
                glDispatchCompute(simGroups, 1, 1);
                if (sub + 1 < simSubsteps) {
                    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
                }
            }
            recordStageErr("simDispatch");
            m_simProgram->release();

            if (stepDt > 0.0f || m_simStepRevision == 0) {
                ++m_simStepRevision;
            }
            markVboSlotSynced(instanceVboSlot, m_simStepRevision);
            m_firstDispatched = true;
            m_hasShaderWrites = true;

            if (runAccum) {
                glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
                recordStageErr("simBarrier");
            }
        }

        if (runAccum) {
            if (avalancheBits != 0u && heightTexWidth > 0 && m_heightSbo != 0) {
                if (m_hasShaderWrites) {
                    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
                }
                const auto &surfs = simulation.surfaces();
                const int maxRows = std::min<int>(31, std::min<int>(m_surfaceCount, static_cast<int>(surfs.size())));
                for (int row = 1; row < maxRows; ++row) {
                    if (((avalancheBits >> static_cast<uint32_t>(row)) & 1u) == 0u) {
                        continue;
                    }
                    const int bins = std::min<int>(heightTexWidth, static_cast<int>(surfs[static_cast<size_t>(row)].heights.size()));
                    if (bins <= 0) {
                        continue;
                    }
                    m_avalancheReadbackScratch.resize(static_cast<size_t>(bins) * 2);
                    m_avalancheHeightsScratch.resize(static_cast<size_t>(bins));
                    const GLintptr rowOffH = static_cast<GLintptr>(
                        static_cast<size_t>(row) * static_cast<size_t>(heightTexWidth) * 2 * sizeof(float));
                    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_heightSbo);
                    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                                       rowOffH,
                                       static_cast<GLsizeiptr>(static_cast<size_t>(bins) * 2 * sizeof(float)),
                                       m_avalancheReadbackScratch.data());
                    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
                    for (int b = 0; b < bins; ++b) {
                        m_avalancheHeightsScratch[static_cast<size_t>(b)] =
                            m_avalancheReadbackScratch[static_cast<size_t>(b) * 2];
                    }
                    simulation.applyGpuAvalancheHeights(row, m_avalancheHeightsScratch.data(), bins);
                    m_fxDirty = true;
                }
            }

            const float accumDt =
                SnowSimulation::resolveComputeAccumDt(paused, m_accumDtAccum, stepDt);
            glBindImageTexture(0, heightTex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG32F);
            recordStageErr("accumBindImage");

            m_accumProgram->bind();
            m_accumProgram->setUniformValue("uSurfaceCount", m_surfaceCount);
            m_accumProgram->setUniformValue("uMaxBins", heightTexWidth);
            m_accumProgram->setUniformValue("uBinWidth", static_cast<float>(SnowSimulation::kBinWidthPx));
            m_accumProgram->setUniformValue("uDt", accumDt);
            m_accumProgram->setUniformValue("uTime", shaderTime);
            m_accumProgram->setUniformValue("uTimeWindBase", timeWindBase);
            m_accumProgram->setUniformValue("uWindStrength", simulation.effectiveWindStrength());
            m_accumProgram->setUniformValue(
                "uMeltStep",
                config.meltRate * std::max(0.0f, simulation.effectiveMeltMultiplier()) * accumDt);
            m_accumProgram->setUniformValue("uWindowMeltScale", config.windowMeltScale);
            m_accumProgram->setUniformValue("uWindowGustRetention", config.windowGustRetention);
            m_accumProgram->setUniformValue("uGustFactor", simulation.currentGustFactor());
            m_accumProgram->setUniformValue("uAccumLimit", config.accumulationHeightLimit);
            m_accumProgram->setUniformValue("uWindowAccumLimit", config.windowPileHeightLimit);
            m_accumProgram->setUniformValue("uCursorActive", warmCursorActive ? 1 : 0);
            m_accumProgram->setUniformValue("uCursorPos", QVector2D(cx, cy));
            m_accumProgram->setUniformValue(
                "uPlowRadius",
                (config.cursorMeltEnabled && !config.cursorShoveEnabled) ? simulation.warmCursorRadius() : 0.0f);
            // Wave 4A mouse shovel: the accum shader gates its gather pass on these uniforms.
            m_accumProgram->setUniformValue("uCursorVel", QVector2D(cvx, cvy));
            m_accumProgram->setUniformValue("uCursorShoveForce", config.cursorShoveForce);
            m_accumProgram->setUniformValue("uCursorMotionStrength", simulation.cursorMotionStrength());
            m_accumProgram->setUniformValue("uCursorShoveEnabled", config.cursorShoveEnabled ? 1 : 0);
            setUniformValueUint(*m_accumProgram, "uAvalancheRowBits", static_cast<GLuint>(avalancheBits));
            m_accumProgram->setUniformValue("uForceStore", m_forceImageStore ? 1 : 0);
            const int slideEventOffset = heightTexWidth * SnowSimulation::kMaxSurfaces;
            m_accumProgram->setUniformValue("uWindowSlideEnabled", config.windowSlideEnabled ? 1 : 0);
            m_accumProgram->setUniformValue("uSlideEventOffset",
                                            config.windowSlideEnabled ? slideEventOffset : -1);

            int extraCount = 0;
            int extraRowCount = 0;
            std::array<GLint, SnowSimulation::kMaxPendingGpuDeposits * 2> packedDeposits{};
            std::array<GLint, SnowSimulation::kMaxPendingGpuDeposits * 3> packedRowDeposits{};
            for (const PendingGpuDeposit &dep : extraDeposits) {
                if (dep.row <= 0) {
                    if (extraCount < static_cast<int>(SnowSimulation::kMaxPendingGpuDeposits)) {
                        packedDeposits[static_cast<size_t>(extraCount) * 2 + 0] = dep.bin;
                        packedDeposits[static_cast<size_t>(extraCount) * 2 + 1] =
                            static_cast<GLint>(std::min<uint32_t>(dep.fixedAmount, 0x7FFFFFFFu));
                        ++extraCount;
                    }
                } else if (extraRowCount < static_cast<int>(SnowSimulation::kMaxPendingGpuDeposits)) {
                    packedRowDeposits[static_cast<size_t>(extraRowCount) * 3 + 0] = dep.row;
                    packedRowDeposits[static_cast<size_t>(extraRowCount) * 3 + 1] = dep.bin;
                    packedRowDeposits[static_cast<size_t>(extraRowCount) * 3 + 2] =
                        static_cast<GLint>(std::min<uint32_t>(dep.fixedAmount, 0x7FFFFFFFu));
                    ++extraRowCount;
                }
            }
            m_accumProgram->setUniformValue("uExtraDepositCount", extraCount);
            if (extraCount > 0) {
                const GLint extraLoc = m_accumProgram->uniformLocation("uExtraDeposits");
                if (extraLoc >= 0) {
                    glUniform2iv(extraLoc, extraCount, packedDeposits.data());
                }
            }
            m_accumProgram->setUniformValue("uExtraRowDepositCount", extraRowCount);
            if (extraRowCount > 0) {
                const GLint extraRowLoc = m_accumProgram->uniformLocation("uExtraRowDeposits");
                if (extraRowLoc >= 0) {
                    glUniform3iv(extraRowLoc, extraRowCount, packedRowDeposits.data());
                }
            }
            const GLint dragLoc = m_accumProgram->uniformLocation("uDragShedSigned");
            if (dragLoc >= 0) {
                glUniform1fv(dragLoc, SnowSimulation::kMaxSurfaces, dragShedSigned.data());
            }
            recordStageErr("accumUniforms");

            // The slide-event tail is cleared right after the readback below (rather than
            // before dispatch) so slide events emitted by snow_sim.comp on earlier or current
            // frames accumulate until the next accum readback consumes them.

            const GLuint binGroups = static_cast<GLuint>((heightTexWidth + 127) / 128);
            if (m_hasPendingResample) {
                const GLint resLoc = m_accumProgram->uniformLocation("uResampleInfo");
                if (resLoc >= 0) {
                    glUniform4iv(resLoc, SnowSimulation::kMaxSurfaces, m_resampleInfo.data());
                }
                m_accumProgram->setUniformValue("uPass", 2);
                glDispatchCompute(binGroups, static_cast<GLuint>(m_surfaceCount), 1);
                glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
                m_hasPendingResample = false;
                m_resampleInfo.fill(0);
            }
            m_accumProgram->setUniformValue("uPass", 0);
            glDispatchCompute(binGroups, static_cast<GLuint>(m_surfaceCount), 1);
            recordStageErr("accumPass0");
            glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

            m_accumProgram->setUniformValue("uPass", 1);
            glDispatchCompute(binGroups, static_cast<GLuint>(m_surfaceCount), 1);
            recordStageErr("accumPass1");
            m_accumProgram->release();
            m_forceImageStore = false;
            m_accumDtAccum = 0.0f;
            m_hasShaderWrites = true;

            glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RG32F);
            recordStageErr("accumUnbindImage");

            if (m_depositSbo != 0 && heightTexWidth > 0) {
                drainSlideEventTail(simulation, heightTexWidth);
            }
        }

        for (GLuint slot = 0; slot <= 7; ++slot) {
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, slot, 0);
        }

        GLbitfield drawBarriers = 0;
        if (runSim) {
            drawBarriers |= GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT;
            if (!m_verified) {
                drawBarriers |= GL_BUFFER_UPDATE_BARRIER_BIT;
            }
        }
        if (runAccum) {
            drawBarriers |= GL_SHADER_STORAGE_BARRIER_BIT |
                            GL_TEXTURE_FETCH_BARRIER_BIT;
        }
        if (drawBarriers != 0) {
            glMemoryBarrier(drawBarriers);
        }
        recordStageErr("drawBarriers");

        if (runSim && !m_verified) {
            m_verified = true;
            const GLenum err = (stageErr != GL_NO_ERROR) ? stageErr : glGetError();
            SnowInstanceData probe{};
            if (err == GL_NO_ERROR) {
                glBindBuffer(GL_ARRAY_BUFFER, instanceVboSlot);
                glGetBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(SnowInstanceData), &probe);
                glBindBuffer(GL_ARRAY_BUFFER, 0);
            }

            if (err != GL_NO_ERROR || probe.size <= 0.0f || probe.alpha <= 0.0f ||
                !std::isfinite(probe.x) || !std::isfinite(probe.y)) {
                qWarning() << "[linux-snow] Compute shader verification failed:"
                           << "stage=" << failStage
                           << "glErr=" << Qt::hex << err
                           << "probe=(" << probe.x << probe.y << probe.size << probe.alpha << ")"
                           << "— falling back to GL 3.3 CPU simulation.";
                m_active = false;
                return false;
            }
            qInfo() << "[linux-snow] Compute shader verified: instance[0]="
                    << probe.x << probe.y << "size=" << probe.size << "alpha=" << probe.alpha;
        }
    }

    if (canAccum) {
        drawAccumFn(m_surfaceCount);
    }

    const auto &sparkles = simulation.sparkleInstances();
    const int sparkleCount = std::min<int>(260, static_cast<int>(sparkles.size()));
    if (sparkleCount > 0) {
        const bool needFxUpload = !paused || m_fxDirty || (avalancheBits != 0u) ||
                                  (m_fxUploadedCount != sparkleCount);
        if (needFxUpload) {
            m_fxRingIdx = (m_fxRingIdx + 1) % kVboRingSize;
            const size_t slot = static_cast<size_t>(m_fxRingIdx);
            if (m_fxVbos[slot] != 0) {
                glBindBuffer(GL_ARRAY_BUFFER, m_fxVbos[slot]);
                glBufferSubData(GL_ARRAY_BUFFER,
                                0,
                                static_cast<GLsizeiptr>(sparkleCount * sizeof(SnowInstanceData)),
                                sparkles.data());
                glBindBuffer(GL_ARRAY_BUFFER, 0);
                m_fxUploadedCount = sparkleCount;
                m_fxDirty = false;
            }
        }
    } else {
        m_fxUploadedCount = 0;
        m_fxDirty = false;
    }

    const size_t fxDrawSlot = static_cast<size_t>(m_fxRingIdx);
    const bool hasFx = (m_fxVaos[fxDrawSlot] != 0 && m_fxUploadedCount > 0);
    if (drawMidOverlayFn) {
        drawSnowFn(m_activeParticleCount, snowVaoSlot, -10.0f, 0.55f);
        if (hasFx) {
            drawSnowFn(m_fxUploadedCount, m_fxVaos[fxDrawSlot], -10.0f, 0.55f);
        }
        drawMidOverlayFn();
        drawSnowFn(m_activeParticleCount, snowVaoSlot, 0.55f, 10.0f);
        if (hasFx) {
            drawSnowFn(m_fxUploadedCount, m_fxVaos[fxDrawSlot], 0.55f, 10.0f);
        }
    } else {
        drawSnowFn(m_activeParticleCount, snowVaoSlot, -10.0f, 10.0f);
        if (hasFx) {
            drawSnowFn(m_fxUploadedCount, m_fxVaos[fxDrawSlot], -10.0f, 10.0f);
        }
    }
    if (!paused && clampedDt > 0.0f) {
        // Advance CPU-side prevLocalY only after syncSurfaceBuffers uploaded the pre-move
        // snapshot and the sim dispatch issued this frame (mirrors CPU step() ordering).
        simulation.advanceGpuPrevLocalY();
    }
    return true;
}
