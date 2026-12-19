# letitsnow — Correctness Fixes + Feature Wave

Repo: `/home/kchief/Desktop/letitsnow` (HEAD `3a2f2ca`, working tree clean)
Scope: two confirmed defects + six features, all user-configurable in Settings.

---

## Locked decisions

| Decision | Value |
|---|---|
| Idle throttle | stays enabled; `idleFpsCap` default 20 → **30** (v11→v12 migrates saved `20` → `30`; other custom values preserved); simulation speed must stay correct at any cap |
| Idle cap ramp | **asymmetric**: ramp *down* over ~2 s on idle entry; snap up immediately (or ~150 ms) on user activity |
| Window snow | matches taskbar at `windowSnowBoost = 1.0` via empirically tuned internal `kBaseWindowDepositBoost`; boost + melt exposed as settings |
| Mouse shovel / window slide-off | **on** by default |
| Dynamic weather, real-weather sync, auto-locate | **off** by default |
| Snowball, adaptive quality | **off** by default |
| Density scaling (3.1 / 3.2 / 3.3) | allocate to max particle count and gate simulation/draw with an `activeParticleCount` cursor — **no** mid-ramp `rebuildParticlePool()` |
| Modifier composition order | single `WeatherModifiers` struct: Real Weather + Dynamic Weather blend via `weatherInfluence` (clamped to safe bounds), then **Adaptive Quality applies last as a hard cap** |
| Snowball arming & gesture | tray toggle + D-Bus action (no `QShortcut` on Wayland); left-click-and-drag slingshot (or click-to-throw if drag < 8 px); **right-click** immediately disarms |
| Window gust retention (added after Wave 3A) | new key `windowGustRetention` (0.0–1.0): fraction of window-top snow that survives an auto/manual gust; **default tuned empirically** so the default-config window/taskbar ratio stays near 1.0 through gusts. Applies to CPU `relaxSurfaces()` gust erosion and the `snow_accum.comp` blow-off pass |
| Config version | 11 → 12, single bump for the whole batch (landed in Wave 2 before features) |

---

## Orchestrator Execution Plan (Wave DAG)

Subagents must **never** edit the same file concurrently. Pure logic/network units (3.1, 3.2, 3.3) are built and unit-tested in isolation, then wired into `OverlayWindow` / `AppController` / `SettingsDialog` in Wave 5.

| Wave | Tasks | Parallelism | Primary File Ownership |
|---|---|---|---|
| **Wave 1** | **0.1** Substep + `FpsCapRamp` | Serial | `OverlayWindow.*`, `GpuComputeBackend.*`, `FpsCapRamp.h`, `SnowSimulation.cpp` (RNG audit), `resources/shaders/snow_sim.comp`, `resources/shaders/snow_accum.comp` |
| **Wave 2** | **Phase 1** Config v12 + plumbing | Serial | `Config.*`, `AppController.*`, `SettingsDialog.*`, `README.md`, `tests/test_gui.cpp` |
| **Wave 3** | **0.2** Window parity<br>**3.2** `AdaptiveQualityController` (standalone)<br>**3.3** `WeatherService` (standalone) | **3-way parallel** | 0.2: `SnowSimulation.*`, shaders<br>3.2: `AdaptiveQuality.*`, `tests/test_adaptive_quality.cpp`<br>3.3: `WeatherService.*`, `tests/test_weather_service.cpp` |
| **Wave 4** | **2.1** Mouse shovel → **2.2** Slide-off<br>**3.1** `WeatherCycle` (standalone) | 2.1→2.2 serial;<br>3.1 parallel | 2.1/2.2: `SnowSimulation.*`, shaders<br>3.1: `WeatherCycle.*`, `tests/test_weather_cycle.cpp` |
| **Wave 5** | **Integration & Wiring** (3.1 + 3.2 + 3.3 + `WeatherModifiers` + flip Settings rows live) | Serial | `WeatherModifiers.h`, `AppController.*`, `OverlayWindow.*`, `SnowSimulation.*` (`activeParticleCount`), `SettingsDialog.*` |
| **Wave 6** | **2.3** Snowball + Wayland click-catcher | Serial (isolated risk) | `Snowball.*`, `SnowballCatcherWindow.*`, `OverlayWindow.*`, `AppController.*`, `SettingsDialog.*` |

---

## Wave 1 — Phase 0.1: Frame-rate-independent simulation

**Root cause.** `src/OverlayWindow.cpp` (`paintGL`, dt block) caps the timestep:

```cpp
const float nominalDt = 1.0f / static_cast<float>(std::max(30.0, nominalHz));
const float maxStepSec = std::clamp(nominalDt * 2.0f, 0.014f, 0.025f);
```

At the 20 FPS idle cap the real frame interval is 50 ms but `maxStepSec` is hard-capped at 25 ms, so the simulation runs at ~50 % speed whenever idle throttling engages.

**Changes**

- `OverlayWindow::paintGL`
  - Raise the frame dt ceiling to `0.1 s` (matches `SnowSimulation::step`'s own clamp).
  - Keep the tight stall guard only for gaps `> 0.25 s` (compositor stall / TabBox).
  - Split the frame dt into `N = std::clamp(int(std::ceil(dt / 0.017f)), 1, 6)` substeps.
  - CPU path: call `m_simulation.step(dt / N, m_sleigh)` `N` times.
  - Per-frame work (texture uploads, instance packing, sleigh/audio sync, gift hit window, focus-dim and wind smoothing) stays once per frame.
- **Per-step RNG audit:** Audit `SnowSimulation::step()` for any per-call probability checks (gust triggers, flake respawn/jitter, melt ticks) and convert them to `dt`-scaled rates (`1.0f - std::exp(-rate * dt)`) so 60 substeps/s (20 FPS) matches 120 steps/s (120 FPS).
- `GpuComputeBackend::stepAndDraw`
  - Add a `substeps` argument.
  - Loop only the sim dispatch (`snow_sim.comp`) `N` times with `uDt = frameDt / N`.
  - Keep `snow_accum.comp` (relaxation + melt) **once per frame** with full `frameDt`, and clamp `uRelaxFactor` for explicit diffusion stability (or run relaxation inside the substep loop with `substepDt` and melt once with `frameDt` — do **not** pass `substepDt` to a once-per-frame melt pass).
  - `simulation.stepGpuAux()` stays once per frame and **must** receive full `frameDt`, not `dt / N`.
  - Watch `m_simStepRevision` and the VBO ring: invalidate the slot once per frame, not `N` times.
- `FpsCapRamp` (new pure header `src/FpsCapRamp.h`):
  - **Asymmetric ramp:** ramp *down* smoothly over ~2 s when entering idle; snap *up* immediately (or ~150 ms) on activity so cursor/shovel responsiveness never feels sluggish on wake-up.
  - `effectiveFpsCap()` returns the ramped value and returns `0` (uncapped) once it reaches native refresh.
- Update the Performance tab hint to state that simulation speed is unaffected by the cap. (Default `idleFpsCap` bump 20 → 30 lands in Wave 2 with Config v12.)

**Tests**

- `tests/test_snow.cpp`: same wall time at 20 FPS cadence (`dt = 0.05`) vs 120 FPS (`dt = 1/120`) → mean flake Y and total pile height within ±3 %.
- `FpsCapRamp` unit test: monotonic ~2 s ramp down, fast/immediate recovery on wake-up, reports `0` at native refresh, no oscillation when target flips rapidly.
- Compute path parity test: `N` substeps produce the same deposit totals as 1 step with the same total `dt`. If no headless GL 4.3 context is available (after checking `QT_QPA_PLATFORM=offscreen` / EGL), emit an explicit `QSKIP("No headless GL 4.3 context")` so the orchestrator can see whether GPU parity actually ran.

**Subagent Contract**
- **Owned files:** `src/OverlayWindow.*`, `src/GpuComputeBackend.*`, `src/FpsCapRamp.h`, `src/SnowSimulation.cpp` (RNG `dt`-scaling audit only), `resources/shaders/snow_sim.comp`, `resources/shaders/snow_accum.comp`, `tests/test_snow.cpp`.
- **Forbidden changes:** Do not touch `src/Config.*`, `src/SettingsDialog.*`, or `src/AppController.*`.
- **Verification:** `cmake --build build && ctest --test-dir build --output-on-failure && ./build/linux-snow --benchmark`

---

## Wave 2 — Phase 1: Settings plumbing pass (Config v12)

Done before all feature waves so persistence bugs surface once and Wave 3+ subagents consume already-plumbed config keys without touching `Config.h`.

- Add **all** config keys from the matrix below to `SnowConfig` (`src/Config.h`) with defaults, `clamp()`, and `fromJsonObject` / `toJsonObject` round-trip.
- Bump `idleFpsCap` default from `20` → `30`.
- Bump `configVersion` 11 → 12 in `src/Config.cpp`: migrate saved `idleFpsCap == 20` → `30` (preserve other custom values); fill defaults for all new keys.
- Preserve all new keys in `AppController`'s preset-merge block (`merged.*`) so applying a preset does not clobber user values.
- Build the settings rows in `SettingsDialog.cpp` as **disabled placeholders** wired to the config; each feature wave flips its rows live.
- `tests/test_gui.cpp`: verify every new row exists, reads from config, and writes back programmatically (do not rely on `QTest::mouseClick` on disabled placeholder widgets).
- `tests/test_snow.cpp`: JSON round-trip + v11→v12 migration test for every new key.
- README settings table + Copy Diagnostics fields.

### Settings matrix

**Snow & Wind — new section "Dynamic Weather"**

| Key | Default | Control |
|---|---|---|
| `weatherCycleEnabled` | off | switch "Dynamic weather" |
| `weatherCyclePeriodMin` (5–60) | 20 | slider, indented |
| `weatherIntensityScale` (0.5–2.0) | 1.0 | slider, indented |
| `weatherAllowBlizzard` | on | switch, indented |

**Snow & Wind — Mouse section**

| Key | Default | Control |
|---|---|---|
| `cursorShoveEnabled` | on | switch "Shovel with cursor" |
| `cursorShoveForce` (0.2–2.0) | 1.0 | slider "Shovel strength", indented |

**Piling & Icicles — under "Window snow" (indented, disabled when window snow is off)**

| Key | Default | Control |
|---|---|---|
| `windowSnowBoost` (0.5–3.0) | 1.0 | slider "Window pile amount" |
| `windowMeltScale` (0.3–1.0) | 0.75 | slider "Window melt speed" |
| `windowSlideEnabled` | on | switch "Slide off when overfull" |
| `windowSlideScale` (0.5–2.0) | 1.0 | slider "Clump size", indented |

**Sleigh & Gifts — new section "Snowball"**

| Key | Default | Control |
|---|---|---|
| `snowballEnabled` | **off** | switch "Throw snowballs" |
| `snowballScale` (0.5–2.0) | 1.0 | slider, indented |
| `snowballThrowSpeed` (0.5–2.0) | 1.0 | slider, indented |
| `snowballCooldownMs` (100–2000) | 400 | slider, indented |
| `snowballArmTimeoutSec` (5–60) | 10 | slider "Auto-disarm after", indented |

**Perf & System — new section "Adaptive Quality"**

| Key | Default | Control |
|---|---|---|
| `adaptiveQualityEnabled` | **off** | switch "Adaptive quality" |
| `adaptiveQualityMinScale` (0.3–1.0) | 0.45 | slider "Minimum detail", indented |
| `adaptiveQualitySensitivity` (0.5–2.0) | 1.0 | slider "Reaction speed", indented |

**Perf & System — new section "Real Weather"**

| Key | Default | Control |
|---|---|---|
| `weatherSyncEnabled` | off | switch "Sync with real weather" |
| `weatherLatitude` / `weatherLongitude` | empty | text rows, indented |
| `weatherAutoLocate` | off | switch, indented (IP lookup) |
| `weatherSyncIntervalMin` (15–180) | 30 | slider, indented |
| `weatherInfluence` (0.2–2.0) | 1.0 | slider, indented |
| *(read-only)* | — | status line: last fetch, conditions, cache state |

Every row gets `isModified` + `resetFn` (per-row reset button), search keywords, and parent-toggle enable/disable linkage, matching the existing `m_windowSnowRow` / `m_idleTimeoutRow` pattern.

**Wiring checklist per key (all 10 required):**
1. `SnowConfig` field + default (`src/Config.h`)
2. `clamp()` range (`src/Config.cpp`)
3. `fromJsonObject` / `toJsonObject` round-trip
4. Preset preservation in `AppController`
5. Settings row with `isModified` + `resetFn`
6. `syncWidgetsFromConfig()` + change handler in `SettingsDialog.cpp`
7. Indent + enable/disable linkage to parent toggle
8. Search keywords for settings filter
9. `configVersion` bump 11 → 12 (once for the batch)
10. README settings table + Copy Diagnostics

**Subagent Contract**
- **Owned files:** `src/Config.*`, `src/AppController.*`, `src/SettingsDialog.*`, `README.md`, `tests/test_gui.cpp`, `tests/test_snow.cpp`.
- **Forbidden changes:** Do not modify simulation physics, shaders, or `OverlayWindow.cpp`.
- **Verification:** `cmake --build build && ctest --test-dir build --output-on-failure`

---

## Wave 3 — Parallel: 0.2 Window Parity + 3.2 Adaptive Quality + 3.3 Real Weather

*(All three tasks run concurrently with disjoint file ownership.)*

### 3A. Phase 0.2 — Window-top snow parity

**Root causes** (`src/SnowSimulation.cpp`: `tryDepositFlake`, `relaxSurfaces`, `seedInitialSurfaceSnow`):

| | taskbar (bottom) | window tops |
|---|---|---|
| layers that can land | 1, 2, 3 → 66 % of flakes | layer 2 only → 22 % |
| deposit boost | 1.0 | 2.0 |
| net deposit rate | ~1.0 | ~0.55 |
| melt | same | same → equilibrium height tracks deposit ratio |
| extra losses | none | gust blow-off above `gustFactor > 0.25`, 6-bin parabolic taper, shake avalanche |
| initial seed | 0.14 / 3.2 px | 0.09 / 2.0 px |

**Changes**

- Windows accept layers **2 and 3**; layer 1 keeps falling through so depth still reads.
- Calibrate an internal `kBaseWindowDepositBoost` empirically (using the harness below) so equilibrium height matches the taskbar when `config.windowSnowBoost == 1.0` (`effectiveBoost = kBaseWindowDepositBoost * config.windowSnowBoost`). Do **not** hardcode the tuned constant as the user-facing default.
- Wire `config.windowSnowBoost` and `config.windowMeltScale` (already plumbed in Wave 2).
- Soften window-only losses: gust blow-off threshold `0.25 → 0.45` at 60 % of the current rate; taper keeps a thin lip instead of shaving outer bins to zero.
- Seed new windows at the bottom's `0.14 / 3.2 px`.
- Mirror rules in `resources/shaders/snow_sim.comp` (layer mask, effective window boost) and `resources/shaders/snow_accum.comp` (window melt scale) with uniforms matching CPU defaults.
- **Measurement harness first:** Extend `--benchmark` (or add `--pile-parity`) to print bottom vs window median height over time.

**Tests**
- 120 s sim, one window spanning half the screen: median window height within ±15 % of median bottom height at `windowSnowBoost = 1.0`; `2.0` ≈ double the deposit rate.
- CPU vs compute parity on deposit totals (explicit `QSKIP` if no GL 4.3 context).
- Update `testWindowSnowSurvivesSlowRebuild`, `testUpwardWindowDragScoopsSnow`, `testWindowSnowDisableAndAutoGustToggle` if thresholds shift.

**Subagent Contract (3A)**
- **Owned files:** `src/SnowSimulation.*`, `src/GpuComputeBackend.*` (uniforms only), `resources/shaders/snow_sim.comp`, `resources/shaders/snow_accum.comp`, `src/main.cpp` (`--pile-parity` CLI flag), `tests/test_snow.cpp`.
- **Forbidden changes:** Do not touch `Config.*`, `SettingsDialog.*`, `AppController.*`.
- **Verification:** `cmake --build build && ctest --test-dir build --output-on-failure && ./build/linux-snow --pile-parity`

---

### 3B. Phase 3.2 — Adaptive quality (standalone unit)

- Create `src/AdaptiveQuality.h` / `src/AdaptiveQuality.cpp` (`AdaptiveQualityController`).
- Step down a ladder (`densityScale`: `1.0 → 0.8 → 0.6 → adaptiveQualityMinScale`, then `decorationDetailScale`) after `> 1 s` over budget; step back up after `> 5 s` of headroom. Hysteresis against oscillation; scaled by `adaptiveQualitySensitivity`.
- **Idle-throttle guard (CRITICAL):** Accept `bool idleThrottleActive` (or measure CPU/GPU work time instead of wall-clock frame interval). Whenever `idleThrottleActive` is `true`, **pause** the controller and reset its over-budget accumulator so dropping to the 30 FPS idle cap (33.3 ms wall-clock interval) never triggers quality degradation.
- **Tests (`tests/test_adaptive_quality.cpp`):** synthetic frame times → monotonic step-down, stable step-up, no oscillation, and **zero** step-down when `idleThrottleActive == true` with 33.3 ms intervals.

**Subagent Contract (3B)**
- **Owned files:** `src/AdaptiveQuality.h`, `src/AdaptiveQuality.cpp`, `tests/test_adaptive_quality.cpp`, `CMakeLists.txt` (add new source/test target).
- **Forbidden changes:** Do not touch `OverlayWindow.*`, `AppController.*`, `SnowSimulation.*`, `SettingsDialog.*`.
- **Verification:** `cmake --build build && ctest --test-dir build -R adaptive_quality --output-on-failure`

---

### 3C. Phase 3.3 — Real-weather sync (standalone unit)

- Create `src/WeatherService.h` / `src/WeatherService.cpp` (`QNetworkAccessManager`).
- Open-Meteo endpoint: `https://api.open-meteo.com/v1/forecast?latitude=...&longitude=...&current=snowfall,rain,wind_speed_10m,weather_code` with an 8 s request timeout.
- IP-geolocation endpoint (only when `weatherAutoLocate` is explicitly enabled): HTTPS-only `https://get.geojs.io/v1/ip/geo.json` (8 s timeout).
- Parse `weatherLatitude` / `weatherLongitude` with `QLocale::c()` so comma-decimal locales do not break coordinate parsing.
- Cache 30 min in `QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/weather.json"` (never hardcode `~/.config/linux-snow/`).
- Opt-in twice: no network call unless `weatherSyncEnabled` is `true`; no IP lookup unless `weatherAutoLocate` is also `true`. Offline or API error → last cached value → neutral multipliers (`1.0`). Never blocks startup.
- Expose pure function `mapWeatherToMultipliers(const WeatherReading&, float influence)` returning density/wind/accumulation multipliers.
- **Tests (`tests/test_weather_service.cpp`):** pure `mapWeatherToMultipliers()` tests, `QLocale::c()` coordinate parsing, cache read/write/expiry, mocked network error fallback.

**Subagent Contract (3C)**
- **Owned files:** `src/WeatherService.h`, `src/WeatherService.cpp`, `tests/test_weather_service.cpp`, `CMakeLists.txt` (add new source/test target).
- **Forbidden changes:** Do not touch `OverlayWindow.*`, `AppController.*`, `SettingsDialog.*`.
- **Verification:** `cmake --build build && ctest --test-dir build -R weather_service --output-on-failure`

---

## Wave 4 — Serial (2.1 → 2.2) + Parallel (3.1)

### 4A. Phase 2.1 — Mouse shovel / drift (runs first in `SnowSimulation`)

- In `relaxSurfaces()`: when the cursor crosses a pile above a speed threshold, move height from bins behind it to bins ahead (mass-conserving, clamped to `accumulationHeightLimit`), plus light spray via `spawnBurstFlakes`. Uses existing `m_cursorVx/Vy` and `m_cursorMotionStrength`.
- Must not fight the cursor cap: shove only while moving; the cap only builds after 15 s still.
- Scaled by `cursorShoveForce`; gated by `cursorShoveEnabled`.
- **GPU compute parity (`snow_accum.comp`):** Implement cursor shove as a **gather pass** (each bin pulls from its upwind neighbor if the cursor swept across it) or fixed-point `atomicAdd` — **never** a naive scatter (`h[i+1] += delta`) which causes data races and mass loss.
- **Test (`tests/test_snow.cpp`):** cursor sweep across a seeded pile leaves a trench; total height conserved within ±2 %.

**Subagent Contract (4A)**
- **Owned files:** `src/SnowSimulation.*`, `resources/shaders/snow_accum.comp`, `tests/test_snow.cpp`.
- **Forbidden changes:** Do not touch `Config.*`, `SettingsDialog.*`, `AppController.*`.
- **Verification:** `cmake --build build && ctest --test-dir build --output-on-failure`

---

### 4B. Phase 2.2 — Window snow slide-off (runs after 4A)

- New `SnowClump` list: when a window bin exceeds the limit, or a resize/move loses mass through `resampleHeights`, or shake energy spikes, convert the excess into visible falling clumps with gravity + wind that land on the next surface below and transfer their mass into it.
- Replaces the current invisible "spill to bottom" teleport for visible cases.
- Bounded: max 64 active clumps; `windowSlideScale` controls size; gated by `windowSlideEnabled`.
- **GPU compute parity:** Spawn clumps from CPU-mirrored window bins (or a small bounded GPU append buffer read back once per frame) so compute mode does not silently swallow overfull window snow.
- **Test (`tests/test_snow.cpp`):** mass conservation across a window resize; clump count stays ≤ 64.

**Subagent Contract (4B)**
- **Owned files:** `src/SnowSimulation.*`, `src/OverlayWindow.cpp` (render `SnowClump` list only), `resources/shaders/snow_accum.comp`, `tests/test_snow.cpp`.
- **Forbidden changes:** Do not touch `Config.*`, `SettingsDialog.*`, `AppController.*`.
- **Verification:** `cmake --build build && ctest --test-dir build --output-on-failure`

---

### 4C. Phase 3.1 — Dynamic weather (standalone unit, runs parallel with 4A/4B)

- Create `src/WeatherCycle.h` / `src/WeatherCycle.cpp`.
- Slow state machine: `Calm → Steady → Flurry → Blizzard` with randomized holds and ~45 s eased ramps, driven by `dt` / `m_time`; outputs multipliers on density, fall speed, wind, and gust frequency, scaled by `weatherIntensityScale`. `weatherAllowBlizzard = false` caps the cycle at `Flurry`.
- **Tests (`tests/test_weather_cycle.cpp`):** deterministic seed, long run, assert state sequence, smooth ramps, `weatherAllowBlizzard = false` cap.

**Subagent Contract (4C)**
- **Owned files:** `src/WeatherCycle.h`, `src/WeatherCycle.cpp`, `tests/test_weather_cycle.cpp`, `CMakeLists.txt`.
- **Forbidden changes:** Do not touch `SnowSimulation.*`, `OverlayWindow.*`, `AppController.*`, `SettingsDialog.*`.
- **Verification:** `cmake --build build && ctest --test-dir build -R weather_cycle --output-on-failure`

---

## Wave 5 — Integration & Wiring (3.1 + 3.2 + 3.3 + Settings live)

- Create `src/WeatherModifiers.h` defining `WeatherModifiers` (`densityScale`, `fallSpeedScale`, `windScale`, `gustScale`, `accumScale`, `decorationDetailScale`) and a pure `composeModifiers(dynamicMod, realMod, adaptiveMod)` function:
  1. Combine `dynamicMod` and `realMod` (clamped to safe bounds).
  2. Apply `adaptiveMod` **last** as a hard upper cap.
- Add `activeParticleCount` cursor to `SnowSimulation` (and GPU compute dispatch count) so density ramps from 3.1 / 3.2 / 3.3 are $O(1)$ with **zero** `rebuildParticlePool()` hitches.
- Wire `WeatherCycle`, `AdaptiveQualityController` (passing `idleThrottleActive`), and `WeatherService` into `AppController` / `OverlayWindow`.
- Flip all implemented Settings rows (0.2, 2.1, 2.2, 3.1, 3.2, 3.3) from disabled placeholders to live in `SettingsDialog.cpp`, and connect the Real Weather read-only status line.
- **Tests:** unit test `composeModifiers()` precedence; verify `activeParticleCount` changes without pool reallocation; run full `ctest` + `--benchmark`.

**Subagent Contract (Wave 5)**
- **Owned files:** `src/WeatherModifiers.h`, `src/AppController.*`, `src/OverlayWindow.*`, `src/SnowSimulation.*` (`activeParticleCount`), `src/GpuComputeBackend.*` (active count), `src/SettingsDialog.*`, `tests/test_snow.cpp`, `tests/test_gui.cpp`.
- **Verification:** `cmake --build build && ctest --test-dir build --output-on-failure && ./build/linux-snow --benchmark`

---

## Wave 6 — Phase 2.3: Snowball throw (isolated, off by default)

- New `Snowball` particle (`src/Snowball.h` / `Snowball.cpp`): ballistic arc with wind; bursts on impact with any surface, carving a crater (mass-conserving) and spraying flakes; can knock snow off a window top.
- **Input & Wayland safety:**
  - The overlay remains input-transparent. Add an *armed* mode toggled via **tray menu** or **D-Bus action** (so KDE Plasma 6 users can bind a global shortcut in System Settings; do **not** use `QShortcut` on an unfocused Wayland overlay).
  - While armed, show a transparent `SnowballCatcherWindow` (matching the active monitor(s)).
  - **Gesture:** left-click-and-drag slingshot (release launches with drag vector × `snowballThrowSpeed`; short click `< 8 px` launches upward from bottom-center toward cursor). **Right-click** immediately disarms.
  - Auto-disarm after `snowballArmTimeoutSec`.
  - **Invariant:** Never intercept clicks while disarmed or while `snowballEnabled` is `false`.
- Flip the Snowball Settings rows live in `SettingsDialog.cpp`.
- **Tests:** ballistic integration, crater mass conservation, cooldown & auto-disarm timeout, right-click disarm, zero click interception when disabled/disarmed.

**Subagent Contract (Wave 6)**
- **Owned files:** `src/Snowball.*`, `src/SnowballCatcherWindow.*`, `src/OverlayWindow.*`, `src/AppController.*`, `src/SettingsDialog.*`, `tests/test_snow.cpp`, `CMakeLists.txt`.
- **Verification:** `cmake --build build && ctest --test-dir build --output-on-failure`

---

## Verification (every wave)

1. Release build: `cmake -B build -S . -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build`
2. `ctest --test-dir build --output-on-failure`
3. `--benchmark` (headless 1000-frame physics)
4. Manual checks (after Wave 5 / Wave 6):
   - 2-minute idle: no visible slowdown when cap engages; adaptive quality does not degrade during idle; wake-up is snappy
   - Window vs taskbar pile side by side at `windowSnowBoost = 1.0`
   - Settings persist across restart, survive preset application, and v11→v12 migrates `idleFpsCap` 20 → 30
   - Copy Diagnostics shows all new fields
   - Snowball unarmed / disabled passes all desktop clicks through cleanly

---

## Status

- [x] Wave 1 — Phase 0.1 (Substep + asymmetric `FpsCapRamp` + RNG audit) — verified: build clean, 7/7 ctest, benchmark 0.094 ms/frame, GPU compute parity ran (no QSKIP)
- [x] Wave 2 — Phase 1 (Config v12 + Settings plumbing) — verified: 24 new keys + clamp/round-trip/preset preservation, configVersion 12 with v11→v12 idleFpsCap 20→30 migration, 25 disabled placeholder rows, build clean, 7/7 ctest
- [x] Wave 3A — Phase 0.2 (Window snow parity) — verified: equilibrium window/taskbar ratio 0.94–1.05 (was 0.13–0.59), `kBaseWindowDepositBoost = 0.68`, shader uniforms mirror CPU, compute parity ran, 7/7 ctest.
- [x] Wave 3A-followup — `windowGustRetention` setting — verified: key + clamp + round-trip + preset preservation + Piling row + CPU scaling + `uWindowGustRetention` uniform; default `0.75`; default-config (gusts ON) ratio 0.72–0.85 (was 0.19–0.45); quiescent parity unchanged; compute parity ran; 7/7 ctest, 40 QtTest cases. Residual gap to 1.0 comes from gust-amplified window drift/edge spill (out of scope, unchanged).
- [x] Wave 3B — Phase 3.2 (`AdaptiveQualityController` standalone) — verified: 14 QtTest cases pass
- [x] Wave 3C — Phase 3.3 (`WeatherService` standalone) — verified: 17 QtTest cases pass, no real network in tests
- [x] Wave 4A — Phase 2.1 (Mouse shovel + compute gather pass) — verified: CPU trench 71.1% with mass drift 4.4e-9, GPU 70.7% with 0.171% drift, compute parity ran, 7/7 ctest, 36 QtTest cases. Orchestrator applied the deferred `uCursorVel`/`uCursorShoveForce`/`uCursorMotionStrength`/`uCursorShoveEnabled` uploads in `GpuComputeBackend.cpp`.
- [x] Wave 4B — Phase 2.2 (Window snow slide-off) — verified: clump list with 64-cap (peak 64, mass-merge when full), resize mass conservation Δ 0.0008, `windowSlideEnabled=false` → 0 clumps, GPU event tail in deposit SSBO with CPU parity 0.05%, OverlayWindow clump draw reuses the instanced snow pass; 7/7 ctest, 44 QtTest cases, benchmark 0.115 ms/frame (no regression).
- [x] Wave 4C — Phase 3.1 (`WeatherCycle` standalone) — verified: 11 QtTest cases pass
- [x] Wave 5 — Integration (`WeatherModifiers`, `activeParticleCount`, live Settings) — verified: `composeModifiers()` (dynamic×real clamped, adaptive last as hard cap, neutral → exactly 1.0); pool allocated once at max, density ramps only move the cursor (test proves no pool rebuild / no pool-dirty flag); weather cycle, weather service (opt-in) and adaptive quality (with `idleThrottleActive`) wired; 20 Settings rows live + weather status line; Snowball rows still placeholders; 7/7 ctest, 46 core + 12 GUI QtTest cases, benchmark 0.114–0.116 ms/frame, `--pile-parity` bit-identical to pre-Wave-5.
- [x] Wave 6 — Phase 2.3 (Snowball + Wayland click-catcher) — verified: ballistic launch/cooldown, mass-conserving crater → clump knock-off, arming via tray + D-Bus (`toggleSnowballArm` / `setSnowballArmed`), right-click disarm, auto-disarm, catcher active only when armed && enabled && visible && not paused/suppressed, overlay stays `WindowTransparentForInput`; 5 new tests incl. zero-interception; 7/7 ctest, 51 core + 12 GUI QtTest cases, `--pile-parity` unchanged, benchmark 0.115 ms/frame at idle load. NOT verified headlessly: interactive Wayland behaviour (needs manual check) and snowball craters in GL 4.3 compute mode (CPU heights only).