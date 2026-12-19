# Task: Implement Option E — Discrete, Mass-Conserving Snow Clumps

You are the **Lead Orchestrator**. Coordinate specialized subagents to implement Option E (discrete, mass-conserving snow clump buffering, bounded pool merging, mass-scaled landing deposition, and saturated-window pass-through) in `letitsnow`.

**Operating rules:**
- Enforce strict file ownership: never let two subagents edit the same file concurrently.
- Do not guess at existing test expectations or GPU shader layout—run Phase 0 read-only audits first and lock the interface contract before any edits begin.
- Keep `m_rng` untouched by clump logic (continue using deterministic `clumpHash` where jitter is needed).

---

## Phase 0 — Parallel Read-Only Audits (Spawn 2 Subagents Concurrently)

### Subagent A (Test & Contract Auditor — Read-Only)
Inspect `tests/test_snow.cpp` for all tests touching clumps, window slide-off, drag shedding, resize loss, snowball crater knockoff, GPU slide events, or `totalClumpMassSpawned` / `consumePendingGpuDeposits`.
Report back:
1. Exact test names, assertions, and threshold assumptions (e.g., whether any test asserts immediate clump spawn on a tiny overflow, exact `leftSpillAccum` threshold `0.45f`, single-drag shedding in `applyWindowMoveShake`, or `consumePendingGpuDeposits()` in compute mode).
2. The exact CMake build and `ctest` commands used in this repo (check `CMakeLists.txt` / preset / `build/` directory).

### Subagent B (GPU Shader & Compute Parity Auditor — Read-Only)
Inspect `resources/shaders/snow_accum.comp` and `src/GpuComputeBackend.cpp` (`stepAndDraw`, `m_heightSbo`, `uExtraDeposits`, `uExtraRowDeposits`, slide event tail).
Report back:
1. What channel `.g` of `m_heightSbo` (`RG32F`) stores—specifically whether writing `0.0f` to `.g` in `GpuComputeBackend::stepAndDraw()`'s `craterRows` writeback is safe for clump landings too, or if `.g` must be preserved.
2. Whether `updateSnowClumps()` in `m_computeMode` should switch from `enqueueGpuDeposit(hitBin, c.mass, hitIdx)` to `depositClumpMassToSurface(...)` + `surf.pendingGpuHeightWrite = true` (giving CPU and GPU modes identical wide-kernel landing and saturated pass-through), OR whether any shader/test depends on `enqueueGpuDeposit` for clumps.
3. Whether `snow_accum.comp` emits tiny per-bin slide events that need CPU-side buffering inside `applyGpuSlideEvents()` as well.

---

## Phase 1 — Orchestrator Contract Lock (No Edits Yet)

Synthesize Phase 0 reports and lock the exact design before dispatching writers:
- Confirm exact constants (`kBaseSlideSpawnThreshold`, `kBaseMaxClumpMass`, `kSlideBucketBins`).
- Confirm whether `applyWindowMoveShake()` drag shedding routes through `leftSpillAccum`/`rightSpillAccum` with a flush condition or keeps immediate shedding above a threshold to satisfy any existing drag-shed tests.
- Confirm the compute-mode landing path (`depositClumpMassToSurface` + `pendingGpuHeightWrite` vs `enqueueGpuDeposit`) and whether `GpuComputeBackend.cpp` or `snow_accum.comp` needs any change.

---

## Phase 2 — Implementation (Sequential or Disjoint-File Subagents)

### Subagent C (Core Simulation — Owns `src/SnowSimulation.h` and `src/SnowSimulation.cpp`)

Implement the following five changes cleanly:

#### 1. Bucketed, DPI-Scaled Per-Surface Overflow Buffer (`AccumSurface`)
- **No centroid drift on wide windows:** Do **not** use a single scalar `pendingSlideX` for the whole window.
  - Keep `leftSpillAccum` and `rightSpillAccum` dedicated to edge spills.
  - Add a coarse local-X bucket vector on `AccumSurface`, e.g.:
    ```cpp
    struct SlideOverflowBucket {
        float mass = 0.0f;
        float localXMoment = 0.0f; // sum(localOffsetX * mass), relative to surf.localX
        float topH = 0.0f;
    };
    ```
    with `kSlideBucketBins = 32` (64 px per bucket at `kBinWidthPx == 2`).
- **Store local X, not world X:** `localXMoment` must be relative to `surf.localX` so moving a window horizontally never spawns a clump at a stale world X.
- **DPI / scale-aware threshold:** Compute spawn threshold scaled by `windowSlideScale`, e.g. `threshold = 3.0f * scale` (in `[2.5, 4.0] * scale`), via a shared helper `slideSpawnThreshold() const`.
- **Unify all incremental overflow producers through helper(s)** (e.g., `accumulateSurfaceSlideOverflow(surf, surfIdx, bin, mass, topH)` and `accumulateEdgeSpill(surf, surfIdx, isRightEdge, mass, topH, vxOverride)`):
  - `depositToSurface()` window overflow
  - `relaxSurfaces()` wind advection (`driftInto`) over-limit excess
  - `relaxSurfaces()` post-relaxation over-limit bin scan
  - `relaxSurfaces()` tapered (`bins >= 14`) **and** non-tapered (`2 <= bins < 14`) window edge spills (both using `leftSpillAccum`/`rightSpillAccum`)
  - `applyWindowMoveShake()` horizontal drag shedding (respecting Phase 1 contract for responsive drag shedding without 0.02-mass spam)
  - `applyGpuSlideEvents()` if Phase 0 shows GPU emits tiny per-bin slide events
- **Lifecycle integrity:**
  - Preserve `leftSpillAccum`, `rightSpillAccum`, and `slideBuckets` in `PrevSurfState` inside `setWindowsGlobal()` when a window persists across layout rebuilds (clear/resample cleanly if width changes, or flush when appropriate).
  - Flush or clear `leftSpillAccum`, `rightSpillAccum`, and `slideBuckets` when a window triggers a shake avalanche (`applyWindowMoveShake` at `shakeEnergy >= 2.2f`) and on `clearAccumulation()`.
  - Keep macro events (`spawnClumpsFromWindowRow`, `spawnResizeLossClumps`, `spawnCraterKnockoff`) spawning discrete clumps directly through `spawnSnowClump` / `spawnSnowClumpInternal`.

#### 2. Bounded Clump Pool & 2D-Aware Cascading Merge (`spawnSnowClumpInternal`)
- Extract a single shared helper `clumpSizeForMass(float mass, float scale)` so `spawnSnowClumpInternal()`, `updateSnowClumps()`, and `applyGpuSlideEvents()` all produce identical visual sizes.
- Define `kBaseMaxClumpMass = 12.0f` so `maxClumpMass = 12.0f * scale`.
- When `m_clumps.size() >= kMaxSnowClumps`:
  - **2D proximity (not X-only):** Prefer under-cap clumps (`c.mass < maxClumpMass - 1e-4f`) within a vertical band (`std::abs(c.y - y) <= 64.0f * scale`) ranked by 2D distance; if none exist in that vertical band, fall back to the 2D-nearest under-cap clump.
  - **Cascading partial merge:** Loop while `remainingMass > 1e-5f`, depositing `add = std::min(remainingMass, maxClumpMass - dst.mass)` into the best under-cap clump, updating `dst.mass`, `dst.size = clumpSizeForMass(dst.mass, scale)`, and `m_totalClumpMassSpawned += add`.
  - **All-cap pressure relief (no hot-loop churn):** If all 64 clumps are at `maxClumpMass`, do **not** push mass back into `surf.slideBuckets` (which would re-trigger every frame) and do **not** exceed `maxClumpMass`. Convert the unplaced remainder into light airborne powder via `spawnBurstFlakes(...)` (with `depositsOnBottom = true`, split deposit gain) or drop cleanly once sparkle pool is full so memory, clump count, and clump mass stay strictly bounded.
- **Fix `applyGpuSlideEvents()` bypass:** Remove the direct `m_clumps.front().mass += overflowMass` mutation with its mismatched `3.2..24.0` formula; route `overflowMass` through the same capped spawn/merge path.

#### 3. Mass-Scaled, Edge-Conserving Landing Kernel (`depositClumpMassToSurface`)
- Replace the fixed 5-bin kernel with a mass-scaled radius:
  ```cpp
  const int radius = std::clamp(
      static_cast<int>(std::ceil(2.0f + std::sqrt(std::max(0.0f, mass)) * 1.2f)),
      2, 10);
  ```
- Compute normalized smooth weights (Gaussian or triangular/raised-cosine) across `d in [-radius, +radius]` summing to `1.0f`.
- **Edge-clipping mass conservation:**
  - Out-of-bounds bins (`nb < 0 || nb >= bins`) and occluded bins (`visibility[nb] < 0.5f`) must **NOT** be renormalized onto in-bounds bins—keep their kernel share in `overhangRemaining` so overhanging snow cascades past the window edge naturally.
  - For in-bounds visible bins within `[-radius, +radius]`, deposit `add = std::min(share, room)` and track `localSaturationRemaining += (share - add)`.
- **Bounded local redistribution (fix whole-window teleportation):**
  - Remove the old `for (int dist = 1; dist < bins ...)` loop that teleported snow across the entire window.
  - Run one bounded redistribution pass for `localSaturationRemaining` strictly across unsaturated visible bins inside `[centerBin - radius, centerBin + radius]`.
- Return `overhangRemaining + localSaturationRemaining`.
- Mark `surf.hasSnow = true`, `++surf.textureRevision`, `m_hasAccumulatedSnow = true`, `m_accumulationDirty = true`, and (if Phase 1 enables CPU-side compute landing) `if (m_computeMode) surf.pendingGpuHeightWrite = true;`.

#### 4. Conserve Saturated Landing Remainder (`updateSnowClumps`)
- Capture `const float remaining = depositClumpMassToSurface(hitSurf, c.x, c.mass);` (and apply the Phase 1 decision for `m_computeMode`).
- If `remaining > 0.01f` **and** `hitSurf.kind == SurfaceKind::Window` (never pass through `SurfaceKind::Bottom` or floor fallback):
  - Keep the clump alive:
    - `c.sourceSurface = hitIdx;`
    - `c.mass = remaining;`
    - `c.size = clumpSizeForMass(c.mass, scale);` (recompute sprite size so small remainders shrink!)
    - Damp `c.vy` slightly on impact (e.g., `c.vy *= 0.45f;`) and nudge `c.y = hitTopY + 1.0f;` so it falls cleanly below the window top without visual phasing or re-hitting.
  - Advance `++i;` instead of erasing the clump.
- Otherwise (bottom surface, floor fallback, or `remaining <= 0.01f`), erase the clump as before.

### Subagent D (GPU Sync — ONLY if Phase 0 Identified a Gap)
- Owns `src/GpuComputeBackend.cpp` and/or `resources/shaders/snow_accum.comp`.
- If `m_heightSbo` `.g` channel needs preservation during `consumeGpuHeightWriteMask()` writeback, or if GPU slide buffering needs alignment, make minimal targeted changes here. If Phase 0 confirms `GpuComputeBackend.cpp` already syncs full rows cleanly without corrupting `.g`, skip this subagent entirely.

---

## Phase 3 — Unit Tests (Subagent E — Owns `tests/test_snow.cpp`)

Add focused, deterministic unit tests in `tests/test_snow.cpp` covering every invariant and edge case:
1. **Single-flake overflow buffering:** Saturate a window and deposit a single flake (small overflow `< threshold`); assert `clumps().empty()` until accumulated overflow crosses the DPI-scaled threshold, then spawns a single conserved clump.
2. **No mid-window phantom spawn (bucketed local-X buffer):** Saturate a wide window (`>= 600 px`) and overflow bins near both the far-left and far-right edges (and/or trigger edge spill on both ends); assert spawned clump X positions stay near the respective edges and never average into the window center. Also verify moving the window horizontally before threshold keeps the spawn aligned to the moved window's local X.
3. **Bounded mass at `kMaxSnowClumps` + all-cap saturation:** Fill the pool to `kMaxSnowClumps` and continue injecting overflow; assert `clumps().size() <= kMaxSnowClumps`, every clump satisfies `c.mass <= 12.0f * scale + 1e-4f`, and overflowing past all-cap pool saturation does not grow surface buffers unboundedly or loop.
4. **Wide mass-scaled landing kernel:** Drop a heavy clump (e.g., `mass = 10.0f`) onto an empty surface; assert non-zero deposition spans strictly more than 5 bins (forming a smooth mound rather than a single-bin spike) and total deposited mass equals clump mass.
5. **Saturated intermediate window pass-through & size update:** Place a fully saturated upper window above an empty lower surface (window or bottom); drop a clump onto the upper window; assert the clump survives with `sourceSurface == upperIdx`, updated `mass == remaining`, reduced `size`, and deposits the conserved remainder onto the lower surface.
6. **Edge-landing overhang conservation:** Drop a heavy clump near bin `0` of an upper window above an empty lower surface; assert the overhanging kernel mass is neither lost nor crammed into bin `0`, and instead cascades onto the lower surface with total mass conserved.
7. **Bottom surface termination:** Drop a clump onto a fully saturated bottom surface; assert the clump terminates instead of persisting/falling infinitely.

Update any pre-existing tests only if their assertions directly depended on the old buggy per-flake spam behavior, and explicitly document every modified existing test in your report.

---

## Phase 4 — Verification & Self-Audit (Subagent F — Read-Only + Test Runner)

1. Build the project and run the full test suite (`ctest --output-on-failure`). If any `.comp` shader was touched, validate it with `glslangValidator`.
2. Inspect `git diff` and verify every item on this checklist:
   - [ ] All incremental overflow producers (`depositToSurface`, `relaxSurfaces` drift/over-limit/tapered/non-tapered, `applyWindowMoveShake`, `applyGpuSlideEvents`) respect buffering and/or pool caps.
   - [ ] `clearAccumulation()` and `PrevSurfState` handle all new `AccumSurface` buffer fields with zero stale-state leaks.
   - [ ] `clumpSizeForMass` is unified across spawn, merge, pass-through, and GPU slide overflow.
   - [ ] `depositClumpMassToSurface()` has no whole-window `dist = 1 .. bins` teleportation loop and conserves edge overhang into `remaining`.
   - [ ] `updateSnowClumps()` never passes clumps through `SurfaceKind::Bottom`.
   - [ ] No unintended changes to `m_rng` consumption order.
   - [ ] All existing + new tests pass.

Return a concise final summary listing modified files, locked design decisions from Phase 0/1, test command output (pass/fail counts), and any remaining caveats.