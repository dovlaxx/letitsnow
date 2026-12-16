# Linux Snow — Extended Implementation Plan

**Project:** `linux-snow` (C++20 / Qt6 / OpenGL 3.3 Core / Wayland layer-shell overlay)
**Repository path:** `/home/kchief/Desktop/letitsnow`
**Document status:** planning blueprint (no implementation work performed yet)
**Last updated:** 2026-12-16

---

## 0. Current Baseline (already implemented & verified)

The correctness hardening pass is **done and merged into the working tree**:

- **A — Wayland session guard:** `src/PlatformSupport.h`, `src/main.cpp`, `tests/test_platform.cpp`, new CMake test target. Refuses to start on non-Wayland platforms with a clear message + dialog; CLI forwarding still works from XWayland terminals.
- **B — OpenGL failure surfacing:** `OverlayWindow::initializationFailed` signal, `reportGlFailure()` covering invalid context / GL < 3.3 / `initializeOpenGLFunctions()` failure / shader compile failures; `AppController` surfaces the error in Settings and via tray notification and removes the failed overlay safely; `TrayController::showErrorNotification()`.
- **C — D-Bus payload validation & caps:** `DBusBridge` limits (windows payload 64 KiB / max 128 windows, docks payload 16 KiB / max 32 docks, cursor string 64 chars), count truncation for compact/JSON payloads, non-finite cursor coordinate rejection, rate-limited warnings, `testDBusPayloadLimits()`.

**Verified state:** `ctest` 3/3 green (`linux-snow-tests`, `linux-snow-platform-tests`, `linux-snow-gui-tests`), benchmark ≈ 0.061 ms/frame, unsupported-platform refusal verified on `minimal`/`xcb`, GL failure path verified with `MESA_GL_VERSION_OVERRIDE=2.1` offscreen, normal software GL init verified (`llvmpipe`).

**Note:** the directory is currently **not a git repository** — Stage 0 initialises one to enable isolated parallel worktrees.

---

## 1. Goals, Scope & Phases

### Phase 1 — Recommended package (high value, contained)

| # | Item | Work Package |
|---|------|--------------|
| 1 | Document new safety behaviour (Wayland guard, GL errors, D-Bus caps) | WP-A1 |
| 2 | GL-failure + platform-guard smoke test in CI | WP-A2 |
| 4 | Packaging metadata fixes (`PKGBUILD`, `.SRCINFO`) | WP-A2 |
| 5 | Resolution-aware snow density | WP-B |
| 6 | Seasonal / scheduled activation | WP-C |
| 3 | Copy Diagnostics button | WP-D |

### Phase 2 — Extended roadmap (larger / follow-up)

| # | Item | Workstream |
|---|------|------------|
| 7 | Reduce Motion awareness (KDE `AnimationDurationFactor`) | WP-E |
| 8 | Headless shader compile test | WP-F |
| 9 | CI tooling: clang-format gate, clang-tidy, ASan/UBSan, JS syntax check | WP-G |
| 10 | Localization (i18n) with Qt Linguist | WP-H |
| 11 | Snow tint / seasonal themes | WP-I |
| 12 | Architecture split of large translation units | WP-J |
| 13 | KGlobalAccel global shortcuts | WP-K |
| 14 | Docs: config reference, CHANGELOG, CONTRIBUTING, man page | WP-L |

### Non-goals (explicitly out of scope)

- No behavioural changes to snow physics or rendering except the specified density scaling / optional tint / reduce-motion adjustments.
- No network features, telemetry upload, or external services.
- No release tarball/AUR publishing (only local packaging correctness; AUR `source=()` needs a real release artefact).

---

## 2. Shared Contracts & Naming Registry

All parallel streams share these exact names so merge conflicts stay small and predictable.

### 2.1 Environment variables (documented by WP-A1)

| Variable | Purpose |
|---|---|
| `LINUX_SNOW_ALLOW_UNSUPPORTED_PLATFORM=1` | Bypass Wayland-only startup guard |
| `LINUX_SNOW_NO_DIALOG=1` | Suppress unsupported-platform dialog (scripting/CI) |
| `LINUX_SNOW_HAS_PIPEWIRE`, `LINUX_SNOW_HAS_WAYLAND_IDLE`, `LINUX_SNOW_LAYERSHELL_6_6` | Compile-time feature macros (existing) |

### 2.2 D-Bus bridge limits (already implemented, document in README)

| Input | Limit |
|---|---|
| Window JSON / compact payload | 64 KiB (`kMaxWindowsPayloadChars`) |
| Window count | 128 (`kMaxWindowCount`) |
| Docks JSON payload | 16 KiB (`kMaxDocksPayloadChars`) |
| Dock count | 32 (`kMaxDockCount`) |
| Cursor coordinate string | 64 chars (`kMaxCursorChars`) |
| Cursor coordinates | must be finite |

### 2.3 Density scaling contract (WP-B)

- Reference area: `1920 × 1080` logical px = `2,073,600`.
- `areaFactor = clamp((w * h) / refArea, 0.25f, 4.0f)`.
- `effectiveFlakeCount = clamp(qRound(flakeDensity * densityScale * areaFactor), 50, 8000)`.
- `SnowSimulation::resize()` must capture the previous effective count before updating `m_screenRect` and call `rebuildParticlePool()` if it changes.
- No `SnowConfig` field or `configVersion` change.
- `flakeDensity` remains clamped to `100–4000` in config; UI label/help updated to explain area scaling.

### 2.4 Seasonal schedule contract (WP-C, config `configVersion` 10 → 11)

New `SnowConfig` fields (defaults keep legacy behaviour: disabled):

```text
seasonalScheduleEnabled  bool  default false
scheduleStartMonth       int   default 11   (clamped 1–12)
scheduleStartDay         int   default 1    (clamped to month length; Feb allows 29)
scheduleEndMonth         int   default 1
scheduleEndDay           int   default 31
```

- JSON keys match field names exactly; `toJsonObject()` writes all five.
- Free helper in `Config.h/.cpp`:
  ```cpp
  bool isWithinSeasonWindow(const SnowConfig &cfg, const QDate &today);
  ```
  - `key = month * 100 + day`; inclusive bounds.
  - If `start <= end`: active when `key >= start && key <= end`.
  - If `start > end` (year wrap, e.g. Nov 1 → Jan 31): active when `key >= start || key <= end`.
  - Disabled config always returns `true` (never suppresses).
- `AppController`:
  - `QTimer m_scheduleTimer` (60 s interval); started/stopped in `start()` and `onConfigChanged()`.
  - In `isOverlaySuppressed()`: return `true` when `m_config.seasonalScheduleEnabled && !isWithinSeasonWindow(m_config, QDate::currentDate())`.
  - `formatPowerStatus()` appends `Seasonal schedule: active|paused until <date>`.
- Settings UI symbols: `m_scheduleCheck`, `m_scheduleStartMonthCombo`, `m_scheduleStartDayCombo`, `m_scheduleEndMonthCombo`, `m_scheduleEndDayCombo`.
- Reset callbacks restore `SnowConfig{}.field` per row.

### 2.5 Diagnostics contract (WP-D)

- `AppController`:
  ```cpp
  QString buildDiagnosticsReport() const;
  ```
  Contents: app version, Qt platform name, GPU renderer/GL error (`m_gpuRendererInfo`), KWin bridge / Wlroots bridge status, `formatPowerStatus()`, `formatAssetsStatus()`, perf-health summary, config path + `configVersion`, per-overlay `telemetrySnapshot()` lines.
- `SettingsDialog`:
  ```cpp
  void setDiagnosticsProvider(std::function<QString()> provider);
  QString buildDiagnosticsText() const; // provider output or fallback from current labels
  ```
- Provider wired in `AppController::onOpenSettings()` after dialog creation.
- UI: “Diagnostics” row before `catPerfSystem->addStretch(1)` in `SettingsPerfTab.cpp`, “Copy Diagnostics” button copies to clipboard, text briefly becomes “Copied!” via 1.5 s timer using `QPointer`.

### 2.6 Phase 2 config additions (single version bump to 12 after merge)

| Field | Type | Default | Owner |
|---|---|---|---|
| `respectReduceMotion` | bool | `true` | WP-E |
| `snowTintTheme` | int (0 Classic White, 1 Blue Hour, 2 Warm Candlelight, 3 Pastel Frost) | `0` | WP-I |

Both streams write `configVersion = 12`; merge keeps one bump. New keys are read from JSON when present, so old configs (v11 and below) load with defaults. `clamp()` validates ranges.

---

## 3. Phase 1 — Work Package Specifications

### WP-A1 — Documentation of new safety behaviour (S1: `DocWriter`)

**Owns:** `README.md` only.

**Changes:**
1. Add a "Platform requirements & error handling" section:
   - Wayland-only layer-shell requirement; startup refusal on X11 with message box; `LINUX_SNOW_ALLOW_UNSUPPORTED_PLATFORM=1` and `LINUX_SNOW_NO_DIALOG=1`.
   - GL failure surfacing: tray critical notification, Settings renderer line `OpenGL initialization failed: ...`, overlay removed, app stays in tray.
2. Document D-Bus payload caps table (section 2.2) under KWin bridge / scripting.
3. Document snow density scaling by monitor area relative to 1920×1080 (4K ≈ 4× flakes; effective cap 8000).
4. Document seasonal schedule config fields/UI and behaviour.
5. Document Copy Diagnostics and what the report contains.
6. Clarify KWin bridge modes: embedded runtime auto-load (`AppController::ensureKWinBridgeLoaded()`) vs persistent `./kwin-bridge/install.sh` package.

**Acceptance:** README renders, all new env vars/config keys/limits appear, no fabricated features.

---

### WP-A2 — CI smoke tests + packaging (S2: `OpenDevopsSpecialist`)

**Owns:** `.github/workflows/ci.yml`, `packaging/PKGBUILD`, `packaging/.SRCINFO` (generated).

**CI additions** (after the existing "Run unit tests and benchmark" step):

```yaml
      - name: Smoke test platform guard and GL failure reporting
        run: |
          set +e
          QT_QPA_PLATFORM=minimal QT_ASSUME_STDERR_HAS_CONSOLE=1 ./build/linux-snow >/tmp/min.log 2>&1
          test $? -eq 1
          grep -q "requires a Wayland session" /tmp/min.log

          QT_QPA_PLATFORM=offscreen LIBGL_ALWAYS_SOFTWARE=1 MESA_GL_VERSION_OVERRIDE=2.1 \
            DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/no-bus XDG_CONFIG_HOME=/tmp/ci-snow \
            QT_ASSUME_STDERR_HAS_CONSOLE=1 timeout 4 ./build/linux-snow >/tmp/gl.log 2>&1 || true
          grep -q "OpenGL initialization failed" /tmp/gl.log
```

**Packaging:**
- `depends`: unchanged (`qt6-base`, `qt6-wayland`, `layer-shell-qt`, `mesa`, `egl-wayland`).
- `makedepends`: add `wayland-protocols`.
- `optdepends`: add `'pipewire: audio-reactive lights'` alongside existing `kwin`.
- Generate `packaging/.SRCINFO` via `makepkg --printsrcinfo > .SRCINFO` (from `packaging/`).
- Add a comment documenting AUR submission requires a real `source=()` tarball + checksum once a release exists.

**Acceptance:** YAML syntax valid, `packaging/.SRCINFO` matches PKGBUILD, smoke steps verified locally.

---

### WP-B — Resolution-aware snow density (S3 `CoderAgent`, S4 `TestEngineer`)

**Files:**
- S3 owns `src/SnowSimulation.h`, `src/SnowSimulation.cpp`, `src/ui/SettingsSnowTab.cpp`.
- S4 owns `tests/test_density.cpp` (new), `CMakeLists.txt` (only the new test target).

**Implementation (S3):**
- `SnowSimulation::effectiveFlakeCount()`:
  ```cpp
  constexpr double kRefArea = 1920.0 * 1080.0;
  const double area = m_screenRect.width() * m_screenRect.height();
  const float areaFactor = std::clamp(static_cast<float>(area / kRefArea), 0.25f, 4.0f);
  const int count = qRound(static_cast<float>(m_config.flakeDensity) * m_densityScale * areaFactor);
  return std::clamp(count, 50, 8000);
  ```
- `resize()`: record `prevCount = effectiveFlakeCount()` before updating `m_screenRect`; after updating geometry, if first init OR `prevCount != effectiveFlakeCount()`, call `rebuildParticlePool()` (instead of only `firstInit`). Keep existing particle rescale path for pure aspect/position resizes where count is unchanged.
- `SettingsSnowTab.cpp`: “Snowflakes” row help/description explains “Base count at 1920×1080; scales with monitor pixel area (4K ≈ 4×). Effective count capped at 8000.”
- `SnowSimulation.h`: comment on `effectiveFlakeCount()` documenting the formula.

**Tests (S4) — new `linux-snow-density-tests` target (`QTEST_GUILESS_MAIN`):**
- 1920×1080, density 600 → 600.
- 3840×2160 → 2400.
- 3840×2160, density 4000 → capped 8000.
- 1280×720 → ≈ 267 (area factor 0.444).
- Tiny screen (e.g. 640×480) → area factor clamped at 0.25 (density 600 → 150); never below 50.
- `densityScale` (battery) 0.5 → halves count.
- Resize 1080p → 4K rebuilds pool so `instances().size()` reflects new count; resize 1080p → same-area different aspect does not break.
- JSON/config roundtrip unaffected (no new fields).

**Build isolation:** S4 uses `build-test/` only after S3 reports implementation complete.

**Acceptance:** both existing tests and new density tests pass.

---

### WP-C — Seasonal / scheduled activation (S5 `CoderAgent`, S6 `TestEngineer`)

**Files:**
- S5 owns `src/Config.h`, `src/Config.cpp`, `src/AppController.h`, `src/AppController.cpp`, `src/SettingsDialog.h`, `src/SettingsDialog.cpp`, `src/ui/SettingsPerfTab.cpp` (top of `buildPerfSystemPage`).
- S6 owns `tests/test_snow.cpp`, `tests/test_gui.cpp`.

**Implementation (S5):**
1. `Config.h`:
   - Add 5 fields (section 2.4).
   - Declare `bool isWithinSeasonWindow(const SnowConfig &cfg, const QDate &today);` (include `<QDate>`).
2. `Config.cpp`:
   - `clamp()`: months `std::clamp(..., 1, 12)`; days `std::clamp(..., 1, daysInMonth(month))` with leap-year allowance (Feb 29 permitted; validate month first). Valid helper for day count used for both start/end months.
   - `toJsonObject()`: `obj["configVersion"] = 11;` + write five keys.
   - `fromJsonObject()`: read each key if present with defaults from `SnowConfig`; no version gate needed (defaults false).
   - Implement `isWithinSeasonWindow()` with inclusive/wrap logic from 2.4.
3. `AppController.h/.cpp`:
   - Add `QTimer m_scheduleTimer;` (interval 60 000 ms) member.
   - In `start()`: after tray/config setup, connect timeout → `updateEffectivePauseState()`; start timer iff `m_config.seasonalScheduleEnabled`.
   - In `onConfigChanged()`: start/stop timer based on new config; existing `updateEffectivePauseState()` call handles immediate suppression.
   - In `isOverlaySuppressed()`: add near top (after monitor enable checks, before screen-lock or with it):
     ```cpp
     if (m_config.seasonalScheduleEnabled &&
         !isWithinSeasonWindow(m_config, QDate::currentDate())) {
         return true;
     }
     ```
   - `formatPowerStatus()`: append schedule state when enabled (e.g. `Seasonal schedule: active` or `Seasonal schedule: paused until Nov 1`).
4. Settings UI (`SettingsPerfTab.cpp`, `SettingsDialog.h/.cpp`):
   - Add header widget members in `SettingsDialog.h`: `BreezeSwitch *m_scheduleCheck`, `SelectionComboBox *m_scheduleStartMonthCombo`, `SelectionComboBox *m_scheduleStartDayCombo`, `SelectionComboBox *m_scheduleEndMonthCombo`, `SelectionComboBox *m_scheduleEndDayCombo`, `QFrame *m_scheduleDatesRow` (or two rows). Include `QFrame` forward decl already present.
   - `buildPerfSystemPage()` — **insert new section at the very top** (before the existing “Performance, Power & KDE Sync” card contents; use `makeSection(catPerfSystem, "Seasonal Schedule")` or add rows into `perfCard`? New section card preferred for a clean insertion point):
     - Switch row: “Enable seasonal schedule” (search keywords `season schedule christmas november january december dates winter auto pause`), reset `c.seasonalScheduleEnabled = SnowConfig{}.seasonalScheduleEnabled`.
     - Start row: “Start date” with Month combo (Jan–Dec) + Day combo (1–31), reset both to defaults (11/1).
     - End row: “End date” with Month combo + Day combo, reset defaults (1/31).
     - Combos emit `emitUpdatedConfig()` on change (guarded `m_updatingUi`); date rows enabled only when switch checked; clamp selected day when month changes (e.g. Feb → max 29).
   - `SettingsDialog.cpp`: read widgets into `m_config` in config capture path, sync from `m_config` in `syncWidgetsFromConfig()`, toggle enabled state in schedule switch handler, refresh reset-button visibility via existing mechanism.

**Tests (S6):**
- `test_snow.cpp` → add slot `testSeasonalScheduleWindow()` and implementation:
  - Wrap window default Nov 1–Jan 31: active on Nov 1, Dec 16, Jan 31; inactive Oct 31, Feb 1, Jul 1; disabled config always active.
  - Non-wrap window (e.g. Dec 1–Dec 26): boundaries active, Dec 27/Nov 30 inactive.
  - Single-day window: only that date active.
  - Invalid month/day values clamped by `clamp()` and roundtrip through JSON with `configVersion == 11`.
  - Migration: loading a v10 JSON without new keys yields `seasonalScheduleEnabled == false` and default dates.
- `test_gui.cpp` → schedule test: find schedule switch by accessible text, toggle → `configChanged` emitted with updated `seasonalScheduleEnabled`; set non-default date combos → emitted config reflects them; date rows disabled until switch checked; per-row reset restores defaults.

**Done criteria:** all existing tests + new ones pass; old configs unchanged behaviour.

---

### WP-D — Copy Diagnostics (S7 `CoderAgent`, S8 `TestEngineer`)

**Files:**
- S7 owns `src/AppController.h`, `src/AppController.cpp`, `src/SettingsDialog.h`, `src/SettingsDialog.cpp`, `src/ui/SettingsPerfTab.cpp` (diagnostics row only).
- S8 owns `tests/test_gui.cpp`.

**Implementation (S7):**
1. `AppController.h/.cpp`:
   - Add `QString buildDiagnosticsReport() const;`.
   - Report format (plain text, line-oriented):
     ```
     Linux Snow <version>
     Qt platform: <platformName>
     GPU: <m_gpuRendererInfo>
     KWin bridge: <traffic/connected status>
     Compositor bridge: <wlroots backend or "not active">
     Power: <formatPowerStatus()>
     Assets: <formatAssetsStatus()>
     Perf health: <formatPerfHealthText(...)>
     Config: <SnowConfig::configFilePath()> (configVersion 11)
     Telemetry:
     <per-screen telemetrySnapshot lines or "No active overlay telemetry available.">
     ```
   - In `onOpenSettings()` after creating dialog:
     ```cpp
     m_settingsDialog->setDiagnosticsProvider([this]() { return buildDiagnosticsReport(); });
     ```
2. `SettingsDialog.h/.cpp`:
   - Include `<functional>` in header.
   - Members: `std::function<QString()> m_diagnosticsProvider;`.
   - `void setDiagnosticsProvider(std::function<QString()> provider);`
   - `QString buildDiagnosticsText() const;` — returns provider result, or a fallback assembled from `m_rendererStatusLabel`, `m_powerStatusLabel`, `m_assetsStatusLabel`, `m_perfStatsLabel` texts when provider missing.
3. `SettingsPerfTab.cpp`:
   - **Insert a new row immediately before `catPerfSystem->addStretch(1);`** (appended to `sysCard`): title “Diagnostics”, description “Copy a diagnostic report (GPU, renderer, bridges, telemetry, config summary) for bug reports.”, search keywords `copy diagnostics report bug clipboard telemetry`.
   - Button “Copy Diagnostics” with tooltip; on click:
     ```cpp
     const QString text = buildDiagnosticsText();
     QGuiApplication::clipboard()->setText(text);
     QPointer<QPushButton> btn(button);
     button->setText(QStringLiteral("Copied!"));
     QTimer::singleShot(1500, this, [btn]() { if (btn) btn->setText(QStringLiteral("Copy Diagnostics")); });
     ```
   - Add includes `<QClipboard>`, `<QGuiApplication>`, `<QPointer>`.

**Tests (S8):**
- Extend `test_gui.cpp` with `testDiagnosticsCopyUi()`:
  - `dialog.setDiagnosticsProvider([]{ return QStringLiteral("diag-sentinel"); }); QCOMPARE(dialog.buildDiagnosticsText(), "diag-sentinel");`
  - Without provider: `buildDiagnosticsText()` non-empty and contains renderer label text.
  - Find push button with text “Copy Diagnostics” via `dialog.findChildren<QPushButton *>()`; verify it exists and is enabled. Avoid asserting clipboard contents under offscreen platform.

**Acceptance:** GUI tests pass; button copies report in manual run.

---

## 4. Phase 1 Execution — Subagent Orchestration

### Stage 0 — Baseline & Worktrees (orchestrator, sequential)

```bash
cd /home/kchief/Desktop/letitsnow
git init
git add -A
git commit -m "baseline: correctness hardening complete + extended plan"
git worktree add /tmp/opencode/letitsnow-wt/wp-b-density     -b wp-b-density
git worktree add /tmp/opencode/letitsnow-wt/wp-c-schedule    -b wp-c-schedule
git worktree add /tmp/opencode/letitsnow-wt/wp-d-diagnostics -b wp-d-diagnostics
git worktree add /tmp/opencode/letitsnow-wt/wp-a1-docs       -b wp-a1-docs
git worktree add /tmp/opencode/letitsnow-wt/wp-a2-ci-pkg     -b wp-a2-ci-pkg
```

(If worktree paths exist from an earlier run, remove them first with `git worktree remove --force`.)

### Stage 1 — Wave 1 roster (8 subagents in parallel)

| ID | Subagent type | Worktree | Owns (allowlist) | Deliverable |
|---|---|---|---|---|
| S1 | `DocWriter` | `wp-a1-docs` | `README.md` | WP-A1 docs |
| S2 | `OpenDevopsSpecialist` | `wp-a2-ci-pkg` | `.github/workflows/ci.yml`, `packaging/PKGBUILD`, `packaging/.SRCINFO` | WP-A2 CI + packaging |
| S3 | `CoderAgent` | `wp-b-density` | `src/SnowSimulation.h`, `src/SnowSimulation.cpp`, `src/ui/SettingsSnowTab.cpp` | WP-B implementation |
| S4 | `TestEngineer` | `wp-b-density` | `tests/test_density.cpp`, `CMakeLists.txt` (test target only) | WP-B tests |
| S5 | `CoderAgent` | `wp-c-schedule` | `src/Config.h`, `src/Config.cpp`, `src/AppController.h`, `src/AppController.cpp`, `src/SettingsDialog.h`, `src/SettingsDialog.cpp`, `src/ui/SettingsPerfTab.cpp` | WP-C implementation |
| S6 | `TestEngineer` | `wp-c-schedule` | `tests/test_snow.cpp`, `tests/test_gui.cpp` | WP-C tests |
| S7 | `CoderAgent` | `wp-d-diagnostics` | `src/AppController.h`, `src/AppController.cpp`, `src/SettingsDialog.h`, `src/SettingsDialog.cpp`, `src/ui/SettingsPerfTab.cpp` | WP-D implementation |
| S8 | `TestEngineer` | `wp-d-diagnostics` | `tests/test_gui.cpp` | WP-D tests |

**Execution rules given to each subagent:**
- Work only inside the assigned worktree; only edit files in the allowlist.
- Follow existing code patterns (`addSettingRow` / `addSwitchRow` / `addSliderRow`, `BreezeSwitch`, `SelectionComboBox`, per-row reset callbacks, `QSaveFile`).
- Do not run builds in a shared build directory concurrently with another subagent in the same worktree; use `build-test/` or wait for the paired subagent to finish.
- Report format:
  ```
  Files changed: <list>
  Commands run: <list + exit codes>
  Test result: <pass/fail summary>
  Open questions / blockers: <if any>
  ```

**Subagent prompt template:**

```text
You are <subagent> working in git worktree /tmp/opencode/letitsnow-wt/<wp> (branch <branch>).
Project: Linux Snow (C++20 / Qt6 / OpenGL / Wayland overlay).
Only edit these files: <allowlist>. Do not touch any other file, do not run git commands, do not create commits.

Contract (names must match exactly):
<relevant section 2 contract + WP section>

Steps:
1. Read the relevant existing files to follow local patterns.
2. Implement the changes listed in the WP specification.
3. If you own tests, add the specified test cases in the listed test files.
4. Build with: cmake -B build-wp -S . -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build-wp
   (use build-test/ if instructed; do not share a build dir with a concurrent subagent).
5. Run: ctest --test-dir build-wp --output-on-failure

Return the report format above. Do not expand scope beyond the allowlist.
```

**Build isolation matrix:**

| Worktree | Subagents | Build dir(s) |
|---|---|---|
| `wp-b-density` | S3, S4 | S3: `build-wp/`; S4: `build-test/` (after S3 done) |
| `wp-c-schedule` | S5, S6 | S5: `build-wp/`; S6 tests authored in parallel, validated by Wave 2 BuildAgent |
| `wp-d-diagnostics` | S7, S8 | S7: `build-wp/`; S6/S8 tests authored; validated by Wave 2 BuildAgent |
| `wp-a1-docs` | S1 | none needed |
| `wp-a2-ci-pkg` | S2 | none needed (CI steps already smoke-tested on main set in Stage 3) |

### Stage 2 — Per-worktree verification & review (parallel)

| Subagent | Scope |
|---|---|
| `BuildAgent` ×5 (one per worktree) | `cmake -B build-wp -S . -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build-wp && ctest --test-dir build-wp --output-on-failure`; sequential within shared worktrees |
| `CodeReviewer` ×4 (`wp-b`, `wp-c`, `wp-d`, `wp-a2`) | Review diffs against WP spec: density formula/edge cases, schedule clamp/wrap/migration, timer/signal lifetime, diagnostics safety, CI YAML, PKGBUILD validity, test quality |
| `OpenFrontendSpecialist` ×1 | Review Settings UI additions (schedule section, diagnostics row) for visual/structural consistency with existing widgets |
| Fix loop | Send findings back to originating subagent session via `sessionID`; re-run scoped build/test; max 2 iterations per finding |

### Stage 3 — Integration (orchestrator, sequential)

1. Merge order into main (`/home/kchief/Desktop/letitsnow`):
   `wp-c-schedule` → `wp-d-diagnostics` → `wp-b-density` → `wp-a1-docs` → `wp-a2-ci-pkg`.
2. Expected conflicts (all additive; resolve manually):
   - `src/AppController.h/.cpp` (WP-C schedule vs WP-D diagnostics)
   - `src/SettingsDialog.h/.cpp` (WP-C vs WP-D)
   - `src/ui/SettingsPerfTab.cpp` (WP-C top-of-page section vs WP-D row before `addStretch(1)`)
   - `tests/test_gui.cpp` (WP-C vs WP-D vs existing tests)
   - `CMakeLists.txt` (WP-B new density target — only one stream edits it in Phase 1)
3. Full gate:
   ```bash
   cmake -B build -S . -G Ninja -DCMAKE_BUILD_TYPE=Release
   cmake --build build
   ctest --test-dir build --output-on-failure
   ./build/linux-snow --benchmark
   clang-format --dry-run --Werror src/PlatformSupport.h tests/test_platform.cpp tests/test_density.cpp
   ```
   Expected targets: `linux-snow-tests`, `linux-snow-platform-tests`, `linux-snow-density-tests`, `linux-snow-gui-tests`.
4. Local smoke:
   - Unsupported platform: `QT_QPA_PLATFORM=minimal LINUX_SNOW_NO_DIALOG=1 QT_ASSUME_STDERR_HAS_CONSOLE=1 ./build/linux-snow` → exit 1, message.
   - GL failure: offscreen + `MESA_GL_VERSION_OVERRIDE=2.1` isolated env → log contains `OpenGL initialization failed`.
   - Normal GL: offscreen + llvmpipe, isolated D-Bus/config → log contains `OpenGL initialized`.
   - `qdbus6` oversized payload manual check optional; unit tests cover it.
5. Cleanup:
   ```bash
   git worktree remove /tmp/opencode/letitsnow-wt/<each>
   ```
   Decide with user whether to keep `.git` and merged branches.

### Phase 1 timeline

| Phase | Estimate |
|---|---|
| Stage 0 baseline + worktrees | ~1 min |
| Wave 1 (S1–S8 parallel) | ~8–12 min |
| Wave 2 builds + reviews | ~5–7 min |
| Fix cycle | ~3–8 min |
| Stage 3 merge + full gate + smoke + cleanup | ~4–6 min |
| **Total** | **~20–30 min happy path; ~35–50 min with fixes** |

---

## 5. Phase 2 — Extended Workstreams

Phase 2 starts after Phase 1 is merged and green. Each workstream gets its own worktree/branch and subagent(s). Unless noted, base is the merged Phase 1 `main`.

### WP-E — Reduce Motion awareness (item 7)

**Subagents:** `CoderAgent` (implementation) + `TestEngineer` (tests).

**Files:** `src/Config.h`, `src/Config.cpp`, `src/AppController.h`, `src/AppController.cpp`, `src/ui/SettingsPerfTab.cpp`, `src/PlatformSupport.h` (or new `src/KdeSettings.h`), `tests/test_snow.cpp`, `tests/test_gui.cpp`.

**Design:**
- New helper (header-only in `src/KdeSettings.h` or pure functions in `Config.h`):
  ```cpp
  float readKdeAnimationDurationFactor(const QString &kdeglobalsPath = QString());
  bool isReduceMotionFactor(float factor); // true when factor >= 0 && factor <= 0.25
  ```
  Parse `[KDE]` `AnimationDurationFactor` from `$XDG_CONFIG_HOME/kdeglobals` (fallback `~/.config/kdeglobals`) via `QSettings(kdeglobalsPath, QSettings::IniFormat)`.
- `SnowConfig`: add `bool respectReduceMotion = true;`; bump `configVersion` → 12; clamp/JSON/UI switch + reset.
- `AppController`:
  - Cache `m_reduceMotionActive`; load at startup and re-read when `kdeglobals` changes (add `kdeglobals` path to existing `QFileSystemWatcher` setup + fileChanged handler; re-add path if recreated).
  - Expose pure `static SnowConfig applyReduceMotionPreset(const SnowConfig &in)` (in `Config` or `AppController` accessible to tests): when active, copy config and set `maxFps = (in.maxFps == 0 ? 60 : min(in.maxFps, 60))`? Simpler contract:
    - `reindeerEnabled = false`
    - `flakeDensity = max(100, flakeDensity / 2)`
    - `windStrength = windStrength * 0.5f`
    - `autoGustsEnabled = false`
    - `mouseRepulsionForce = 0`
  - `effectiveOverlayConfig()` applies `applyReduceMotionPreset()` when `respectReduceMotion && m_reduceMotionActive`; trigger `applyPowerProfileToOverlays()` + status update on change.
  - `formatPowerStatus()` appends `Reduce Motion: active`.
- UI: switch “Respect KDE Reduce Motion” in Performance & System card; tooltip explains modified settings; reset callback.
- **Tests:** `readKdeAnimationDurationFactor` with temp `QTemporaryFile` ini (`[KDE]\nAnimationDurationFactor=0` → 0, `0.5` → 0.5, missing file → 1.0); `isReduceMotionFactor` boundary (0, 0.25 true; 0.3, 1 false, -1 false); `applyReduceMotionPreset` keeps density ≥100, disables sleigh/gusts, halves wind; GUI switch presence/emit/reset; JSON roundtrip.
- **Acceptance:** tests pass; touching kdeglobals updates behavior in manual smoke.

---

### WP-F — Headless shader compile test (item 8)

**Subagents:** `TestEngineer` + `OpenDevopsSpecialist` (CI wiring if needed).

**Files:** `tests/test_shaders.cpp` (new), `CMakeLists.txt` (new target `linux-snow-shader-tests`, compile definition `LINUX_SNOW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"`, test env `QT_QPA_PLATFORM=offscreen;LIBGL_ALWAYS_SOFTWARE=1`).

**Design:**
- Test creates `QGuiApplication` (or `QApplication`? `QGuiApplication` sufficient for `QOffscreenSurface`/`QOpenGLContext` — use `QTEST_MAIN` with `QT_QPA_PLATFORM=offscreen`; set `QSurfaceFormat` 3.3 Core before creating app/context).
- Verify `QOpenGLContext::create()` and `makeCurrent(&surface)`; if fails → `QSKIP` only when `LIBGL_ALWAYS_SOFTWARE` is set? In CI it should pass on llvmpipe; use `QVERIFY2(context.create(), ...)`.
- Compile/link vertex+fragment pairs used by `OverlayWindow::initializeGL`:
  snow, accumulation, sprite (with lights, tree, frost, icicles, gift fragments), plus compute shaders `snow.comp` and `snow_accum.comp` using `QOpenGLShader::Compute` if context version ≥ 4.3, else `QSKIP` compute part.
- Loadshader sources from `LINUX_SNOW_SOURCE_DIR/resources/shaders/` (filesystem, no qrc dependency) and assert no compile/link errors; print GL renderer info via `qInfo`.
- Add to CI: `mesa` already installed; ensure `libglvnd`/`mesa` provides llvmpipe (verify in CI step).
- **Acceptance:** test passes locally (host verified llvmpipe 4.6) and in CI; catches a deliberately broken shader.

---

### WP-G — CI tooling: formatting, tidy, sanitizers, JS syntax (item 9)

**Subagents:** `OpenDevopsSpecialist`.

**Files:** `.github/workflows/ci.yml`, optionally `.clang-format-ignore` or `scripts/check-format.sh`.

**Design:**
- Add `clang`, `nodejs` (for `node --check`) to CI dependencies; `clang-format` ships with `clang` or install `clang-format` package; `clang-tidy` comes with `clang` (Arch `clang` includes clang-tidy? Arch splits `clang-tidy`? Use `clang` + `clang-tidy` packages; verify in container).
- Format step: enforce formatting on **new files and changed files** only (existing codebase not clang-format clean):
  ```bash
  clang-format --dry-run --Werror \
    src/PlatformSupport.h tests/test_platform.cpp tests/test_density.cpp tests/test_shaders.cpp
  # for changed files use git diff --name-only HEAD~1 -- '*.cpp' '*.h' filtered, or maintain explicit allowlist
  ```
  Document baseline formatting debt; optionally add a separate one-time formatting commit later (out of scope).
- clang-tidy step: configure with existing `build/compile_commands.json`, run `clang-tidy` on `src/*.cpp` (or subset of touched/new files initially) using `.clang-tidy`; allowlist findings to fail on new files; existing warnings non-blocking is acceptable.
- Sanitizer job (separate CI job or matrix entry): configure `-DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"`; build + `ctest` (with `ASAN_OPTIONS=detect_leaks=0` if Qt leaks in offscreen); no GL required for core/gui tests.
- JS syntax: `node --check kwin-bridge/contents/code/main.js` (KWin script uses Qt globals but syntax-only check works; verify locally).
- Local pre-flight: run the same steps in `/home/kchief/Desktop/letitsnow` before committing workflow.
- **Acceptance:** workflow steps pass on Arch container locally/CI; validate `bash -n kwin-bridge/install.sh` unchanged.

---

### WP-H — Localization / i18n (item 10)

**Subagents:** 2–3 `CoderAgent` (file groups) + `TestEngineer` + `CodeReviewer`; best run after Phase 2A UI streams merge to avoid churn. Single worktree/branch.

**Files:** `CMakeLists.txt` (`find_package(Qt6 REQUIRED COMPONENTS ... LinguistTools)` or optional `qt_add_translations` guarded by availability), new `translations/linux-snow.ts` template (and optional sample `linux-snow_de.ts`), `src/main.cpp` (QTranslator install), all UI-bearing `.cpp`: `src/SettingsDialog.cpp`, `src/ui/Settings*.cpp`, `src/TrayController.cpp`, `src/OverlayWindow.cpp` (if status strings), `src/GiftHitWindow.cpp`, dialogs in `src/main.cpp`; `tests/test_gui.cpp` only if string lookups change.

**Design:**
- Wrap user-visible UI strings in `tr("...")` (or `QCoreApplication::translate("Context", ...)` where no QObject). QTest GUI tests match English source text; with no translator loaded, `tr` returns source text — verify tests still pass.
- Register translations:
  ```cmake
  find_package(Qt6 QUIET COMPONENTS LinguistTools)
  if(Qt6LinguistTools_FOUND)
      qt_add_translations(linux-snow TS_FILES translations/linux-snow.ts ...)
  endif()
  ```
  Install `.qm` files under `share/linux-snow/translations`; in `main.cpp` load `QTranslator` for `QLocale::system()` from `QStandardPaths`/app dir; fall back to English.
- Extract via `lupdate` target/command; commit `.ts` skeleton. Provide a small non-English translation sample if accurate (e.g. `de`) or leave `.ts` untranslated skeleton + document workflow in README/CONTRIBUTING (WP-L).
- Do not translate log/qWarning messages or CLI output (keep diagnostics English).
- **Tests:** build all targets; GUI tests unchanged; smoke: `LANG=de_DE.UTF-8` with a test `.qm` if sample shipped (optional, document manual step).
- **Acceptance:** `ctest` green; `lupdate`/`lrelease` succeeds; all Settings/Tray strings pass through `tr()`.

---

### WP-I — Snow tint / seasonal themes (item 11)

**Subagents:** `CoderAgent` + `TestEngineer`; separate worktree (avoid concurrent `Config.*` edits with WP-E; merge order handles v12 bump).

**Files:** `src/Config.h/.cpp`, `src/OverlayWindow.h/.cpp` (shader uniform), `resources/shaders/snow.vert` / `snow.frag` (uniform `uSnowTint` / tinting logic), `src/SettingsDialog.h`, `src/ui/SettingsSnowTab.cpp`, `tests/test_snow.cpp`, `tests/test_gui.cpp`, `README.md` (handled by WP-L docs or small note).

**Design:**
- Add `int snowTintTheme = 0;` to `SnowConfig` (0 Classic White `(0.96,0.97,1.0)`, 1 Blue Hour `(0.72,0.82,1.0)`, 2 Warm Candlelight `(1.0,0.92,0.78)`, 3 Pastel Frost `(0.90,0.82,1.0)`); clamp 0–3; serialize/deserialize; version 12.
- Shader: pass `uniform vec3 uSnowTint`; multiply flake base colour/sparkle tint uniformly (custom PNG texture path also tinted). Expose setter `OverlayWindow::applyConfig` sets uniform during paint or `m_snowTintRgb`.
- Settings Snow tab: “Snow Tint” combo with 4 options, reset callback, search keywords `tint color theme blue warm pastel`.
- **Tests:** config clamp/roundtrip; GUI combo emit/reset; shader compile test (WP-F) validates new uniform; visual manual check under offscreen/host.
- **Acceptance:** tests pass; uniform applied in both CPU and compute render paths.

---

### WP-J — Architecture split (item 12)

**Subagents:** small team in one branch/worktree (e.g., `CoderAgent` ×2–3 on disjoint new modules, orchestrator/one `CoderAgent` edits the facade files sequentially) + `CodeReviewer` + `BuildAgent`. **Do after Phase 2A/2B merges** to avoid mass rebases.

**Targets (incremental, behaviour-preserving, each step commits/builds/tests green):**
1. `OverlayWindow.cpp` (~2.8k lines) → extract GL resource/pass helpers in new directory `src/render/`:
   - `src/render/ShaderLoader.{h,cpp}`: `compileProgram`, `CachedShaderProgram` helpers.
   - `src/render/LightsRenderer.{h,cpp}`, `TreeRenderer`, `SleighRenderer`, `GiftRenderer`, `IciclesRenderer`, `FrostRenderer`, `AccumulationRenderer`, `SnowRenderer`: operate on shared `RenderFrameContext` struct (view size, accent colour, brightness, wind bias, GL handles) or free functions taking `OverlayWindow` friend/context accessors. Start with pure geometry/draw code that doesn't need private state, then pass needed parameters.
2. `AppController.cpp` (~1.5k lines) → services:
   - `src/services/PowerMonitor.{h,cpp}` (UPower/PowerProfiles/GameMode/NightLight D-Bus), `MediaWatcher` (active window rect/suppression), `KWinBridgeManager` (ensure/unload script + kwinrc watching), `ScheduleService` (seasonal timer & predicate), `SleighScheduler`.
   - Keep `AppController` as coordinator wiring signals.
3. `SettingsDialog.cpp` (~1.6k lines) — pages already mostly in `src/ui/`; finish extracting shared row-builder helpers into `src/ui/SettingsRows.{h,cpp}` and schedule/diagnostics sections into separate `src/ui/` files.
4. `SnowSimulation.cpp` (~2.5k lines) → optional split of accumulation/occlusion vs particle/weather in separate `src/sim/` files; only if team capacity allows (lower priority).
- **Non-negotiables:** no behaviour/API/config changes; tests remain identical and green; `--benchmark` parity (± small tolerance); manual offscreen GL smoke passes.
- **Parallelisation:** within the branch, extraction agents create new files; only one agent edits the host file (`OverlayWindow.cpp`) at a time (sequenced commits), or one agent per host file if split into sequential commits. Use CodeReviewer per commit.

---

### WP-K — Global shortcuts via KGlobalAccel (item 13)

**Subagents:** `CoderAgent` + `TestEngineer` + `OpenDevopsSpecialist` (optional packaging/BUILD docs).

**Files:** `CMakeLists.txt` (optional `find_package(KF6GlobalAccel)` + `LINUX_SNOW_HAS_KGLOBALACCEL` macro like PipeWire), new `src/GlobalShortcuts.h/.cpp`, `src/AppController.h/.cpp` (instantiate/register, expose actions), `src/SettingsDialog.*` or `SettingsPerfTab.cpp` (display shortcuts), `packaging/PKGBUILD` (`optdepends` kglobalaccel), `README.md`, tests (`tests/test_shortcuts.cpp` or test in `test_gui.cpp`, skipped when not built).

**Design:**
- Optional compile-time detection:
  ```cmake
  find_package(KF6GlobalAccel QUIET)
  if(KF6GlobalAccel_FOUND)
    set(LINUX_SNOW_HAS_KGLOBALACCEL 1)
    target_link_libraries(linux-snow PRIVATE KF6::GlobalAccel)
  endif()
  ```
  (Verify actual Arch package/cmake target name in environment before finalizing; fallback `pkg_check_modules` if needed.)
- `GlobalShortcuts` registers `QAction`s:
  - `linux-snow-toggle-pause` (`Ctrl+Alt+P`), `linux-snow-clear-snow` (`Ctrl+Alt+C`), `linux-snow-trigger-gust` (`Ctrl+Alt+G`), `linux-snow-trigger-reindeer` (`Ctrl+Alt+R`), `linux-snow-open-settings` (`Ctrl+Alt+S`).
  - Use `KGlobalAccel::self()->setDefaultShortcut(action, {QKeySequence(...)})` (or `setShortcut(..., KGlobalAccel::NoAutoloading)`), set `action->setProperty("componentName", "linux-snow")` / `KLocalizedString` component display name; connect signals to AppController slots.
  - `QAction` object names required by KGlobalAccel.
- No KF6 found → class is a no-op stub; Settings shows “Global shortcuts unavailable (built without KGlobalAccel)”.
- `formatPowerStatus`/Settings row shows active shortcuts or hint to configure in System Settings → Shortcuts.
- **Tests:** when `LINUX_SNOW_HAS_KGLOBALACCEL` defined, unit test default shortcut registration strings (guarded, no live KGlobalAccel daemon required is tricky — keep logic in pure helper mapping action→key sequence tested without KGlobalAccel; smoke manual on Plasma). Verify build without KF6 still passes.
- **Acceptance:** compiles both with and without KF6; manual Plasma smoke shows shortcuts in System Settings → Shortcuts → Linux Snow and they trigger actions.

---

### WP-L — Docs: config reference, CHANGELOG, CONTRIBUTING, man page (item 14)

**Subagents:** `DocWriter`; can run in parallel early (small overlap with README from WP-A1 → merge after WP-A1 or own `docs/` new files only).

**Files:** `docs/config-reference.md`, `docs/CHANGELOG.md`, `docs/CONTRIBUTING.md`, `docs/linux-snow.1.in` or `docs/linux-snow.1`, `CMakeLists.txt` (install man page only — conflict-light), `README.md` links section (coordinate with WP-A1 or merge last).

**Content:**
- `config-reference.md`: table of all `SnowConfig` fields (name, type, default, clamp range, description, `configVersion` introduced), config version history 1→12 migration notes, preset format, config/preset paths (`$XDG_CONFIG_HOME/linux-snow/config.json`, `presets/*.json`), custom assets dir.
- `CHANGELOG.md`: Keep a Changelog format; entries for correctness hardening + Phase 1 + Phase 2.
- `CONTRIBUTING.md`: Arch build deps, build/test/benchmark commands, KWin bridge install/dev notes, code style (`.clang-format`, `.clang-tidy`), i18n workflow (`lupdate`/`lrelease`), commit conventions.
- `linux-snow.1`: troff man page covering synopsis, options (`--settings`, `--toggle`, `--clear`, `--reindeer`, `--gust`, `--preset`, `--quit`, `--benchmark`, `--compute`, `--no-compute`, `--perf-debug`), environment variables, files, D-Bus control examples; install to `share/man/man1`.
- **Acceptance:** docs match actual `Config.h` defaults/ranges (verify against file); `man` lint optional (`mandoc`/`man --warn`).

---

## 6. Phase 2 Execution Strategy

### Wave 2A — Parallel feature streams (after Phase 1 merged)

Create worktrees from the merged main:

```bash
git worktree add /tmp/opencode/letitsnow-wt/wp-e-reduce-motion -b wp-e-reduce-motion
git worktree add /tmp/opencode/letitsnow-wt/wp-f-shader-tests  -b wp-f-shader-tests
git worktree add /tmp/opencode/letitsnow-wt/wp-g-ci-tooling   -b wp-g-ci-tooling
git worktree add /tmp/opencode/letitsnow-wt/wp-i-snow-tint    -b wp-i-snow-tint
git worktree add /tmp/opencode/letitsnow-wt/wp-k-shortcuts    -b wp-k-shortcuts
git worktree add /tmp/opencode/letitsnow-wt/wp-l-docs         -b wp-l-docs
```

| Stream | Workstream | Subagents | Shared-file conflicts |
|---|---|---|---|
| E | WP-E Reduce Motion | CoderAgent + TestEngineer | `Config.*`, `AppController.*`, `SettingsPerfTab.cpp`, `test_snow.cpp`, `test_gui.cpp` |
| F | WP-F Shader test | TestEngineer (+ BuildAgent check) | `CMakeLists.txt` only |
| G | WP-G CI tooling | OpenDevopsSpecialist | `.github/workflows/ci.yml` only |
| I | WP-I Snow tint | CoderAgent + TestEngineer | `Config.*`, `OverlayWindow.*`, shaders, `SettingsSnowTab.cpp`, tests |
| K | WP-K Shortcuts | CoderAgent + TestEngineer | `CMakeLists.txt`, `AppController.*`, `SettingsPerfTab.cpp`, new files, PKGBUILD |
| L | WP-L Docs | DocWriter | new `docs/*`, `CMakeLists.txt` (man install), `README.md` link |

**Expected conflicts:** E/I on `Config.*` (both bump configVersion to 12 and add fields → resolve into combined v12 object); E/K on `AppController.*` and `SettingsPerfTab.cpp`; F/G/K/L on `CMakeLists.txt`; E/I/K on `tests/test_gui.cpp` / `tests/test_snow.cpp`. Merge order: `wp-e` → `wp-i` → `wp-k` → `wp-f` → `wp-g` → `wp-l`.

### Wave 2B — i18n (after 2A merges)

- `wp-h-i18n` worktree/branch; 2–3 CoderAgents split UI files by directory (`src/SettingsDialog.cpp` + `src/ui/Settings*Tab.cpp`/`SettingsWidgets.cpp`, `src/TrayController.cpp` + `src/GiftHitWindow.cpp` + `src/OverlayWindow.cpp` UI strings, `src/main.cpp` + CMake translations); merge within branch then CodeReviewer + BuildAgent; full ctest + GUI smoke with `LANG`.

### Wave 2C — Architecture split (after 2B)

- `wp-j-architecture` branch; incremental extraction commits; tests/build after each commit; dedicated CodeReviewer; verify benchmark parity and offscreen GL smoke.

### Phase 2 overall timeline estimate

| Segment | Estimate |
|---|---|
| Wave 2A (6 streams parallel) | ~20–35 min |
| Review/fixes + merge/gate Wave 2A | ~10–15 min |
| WP-H i18n | ~30–60 min (large mechanical pass + review) |
| WP-J architecture split | multi-hour / dedicated session(s) |
| WP-L docs can run in parallel with everything | included in Wave 2A |

---

## 7. Verification & QA Matrix

### Automated gates

| Gate | Command | Expected |
|---|---|---|
| Configure/build | `cmake -B build -S . -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build` | clean compile `-Wall -Wextra -Wpedantic` |
| Unit/GUI tests | `ctest --test-dir build --output-on-failure` | all targets pass (`linux-snow-tests`, `linux-snow-platform-tests`, `linux-snow-density-tests`, `linux-snow-gui-tests`, later `linux-snow-shader-tests`) |
| Benchmark | `./build/linux-snow --benchmark` | completes; note expected throughput shift (~1.8× flakes at 2560×1440 due to area scaling) |
| Unsupported platform | `QT_QPA_PLATFORM=minimal LINUX_SNOW_NO_DIALOG=1 QT_ASSUME_STDERR_HAS_CONSOLE=1 ./build/linux-snow` | exit 1; log contains `requires a Wayland session` |
| GL failure | `QT_QPA_PLATFORM=offscreen LIBGL_ALWAYS_SOFTWARE=1 MESA_GL_VERSION_OVERRIDE=2.1 DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/no-bus XDG_CONFIG_HOME=/tmp/ci-snow QT_ASSUME_STDERR_HAS_CONSOLE=1 timeout 4 ./build/linux-snow` | log contains `OpenGL initialization failed`; no leftover process |
| Normal GL offscreen | same without version override | log contains `OpenGL initialized` |
| Format check | `clang-format --dry-run --Werror <new files>` | exit 0 |
| Packaging | `bash -n kwin-bridge/install.sh`; `python3 -m json.tool kwin-bridge/metadata.json`; `desktop-file-validate resources/linux-snow.desktop`; `appstreamcli validate --no-net resources/io.github.linuxsnow.Overlay.metainfo.xml`; `DESTDIR=/tmp/stage cmake --install build --prefix /usr` | pass |
| JS syntax | `node --check kwin-bridge/contents/code/main.js` | exit 0 |

### Manual smoke checklist (Phase 1)

- [ ] Normal Wayland session: overlays render, tray menu works, Settings opens.
- [ ] Settings → Performance & System shows “Seasonal Schedule” with switch + start/end month/day combos; toggling off current date suppresses snow; date reset per-row works.
- [ ] Settings → “Copy Diagnostics” copies report to clipboard; paste shows GPU/bridge/telemetry/config info; button flashes “Copied!”.
- [ ] Snow density visual sanity on 4K/1080p (4K looks comparably dense at same `flakeDensity`).
- [ ] Old `~/.config/linux-snow/config.json` (v10) loads unchanged; schedule defaults disabled.
- [ ] KWin bridge still connects (`qdbus6 org.linuxsnow.Overlay /Bridge`); oversized payload ignored with warning.

### Manual smoke checklist (Phase 2)

- [ ] KDE Reduce Motion (`kwriteconfig6 --file kdeglobals --group KDE --key AnimationDurationFactor 0`) halves density/disables sleigh/gusts; restoring 1.0 restores.
- [ ] Snow tint combo visibly tints flakes/sparkles; resets to Classic White.
- [ ] Global shortcuts appear in System Settings → Shortcuts (KGlobalAccel build) and trigger actions.
- [ ] Shader compile test catches a deliberately broken `.frag` (revert after check).
- [ ] i18n: `LANG=de_DE.UTF-8` with sample `.qm` shows translated UI labels; English fallback otherwise.
- [ ] Architecture split: all tests green, benchmark parity, offscreen GL smoke passes.

---

## 8. Risks, Mitigations & Rollback

| Risk | Likelihood | Mitigation |
|---|---|---|
| Merge conflicts in shared Settings/App files (WP-C vs WP-D, Phase 2 E/I/K) | Medium | Contractual symbol names; distinct insertion anchors; fixed merge order; resolve additive hunks in one integration pass |
| Config version collision (WP-C v11 vs WP-E/I v12) | Medium | Single final bump to 12 in merge; keys default-safe for older configs; roundtrip tests |
| `QT_ASSUME_STDERR_HAS_CONSOLE=1` missing in CI → empty logs | Low | Encode in CI snippet; local smoke verified |
| Offscreen/llvmpipe GL unavailable in CI container | Low–Medium | `mesa` in CI deps; WP-F `QSKIP` only if context cannot be created; smoke step asserts grep so failure visible |
| Test subagents blocked waiting on implementation | Medium | Tests written from contracts concurrently; validation in Wave 2 BuildAgent |
| i18n breaks GUI tests matching literals | Low | `tr()` returns source strings without translator; keep test selectors on English source text |
| Architecture split introduces regressions | Medium–High | Behaviour-preserving extraction only, incremental commits, tests + benchmark + GL smoke after each commit |
| Worktree/build-dir collisions | Low | Per-subagent build dirs (`build-wp/`, `build-test/`); single integrator for main tree builds |
| Doc drift (README/config reference vs code) | Low | WP-L verifies against `Config.h`; WP-A1 writes only behaviour summary and merges before WP-L links |

**Rollback:** every work package is its own git branch/worktree; failed stream can be dropped by deleting its branch without affecting merged ones. Phase 1 merge order ensures docs/CI last; config v11/v12 changes are backward compatible.

---

## 9. Master File Ownership Matrix (Phase 1)

| File | WP-A1 | WP-A2 | WP-B | WP-C | WP-D |
|---|---|---|---|---|---|
| `README.md` | ✅ | | | | |
| `.github/workflows/ci.yml` | | ✅ | | | |
| `packaging/PKGBUILD`, `.SRCINFO` | | ✅ | | | |
| `src/SnowSimulation.h/.cpp` | | | ✅ | | |
| `src/ui/SettingsSnowTab.cpp` | | | ✅ | | |
| `tests/test_density.cpp`, `CMakeLists.txt` | | | ✅ (S4) | | |
| `src/Config.h/.cpp` | | | | ✅ | |
| `src/AppController.h/.cpp` | | | | ✅ | ✅ |
| `src/SettingsDialog.h/.cpp` | | | | ✅ | ✅ |
| `src/ui/SettingsPerfTab.cpp` | | | | ✅ top | ✅ bottom |
| `tests/test_snow.cpp` | | | | ✅ | |
| `tests/test_gui.cpp` | | | | ✅ | ✅ |

---

## 10. Definition of Done

### Phase 1
- [ ] All 8 subagents completed within allowlists; Wave 2 reviews approved or findings fixed.
- [ ] Branches merged in order; full gate green: build, 4 test targets, benchmark, format check on new files, CI smoke steps locally.
- [ ] README documents all new behaviour/limits/config/env vars.
- [ ] PKGBUILD metadata corrected + `.SRCINFO` generated.
- [ ] Worktrees removed; `.git` retention decided with user.

### Phase 2 (per stream)
- [ ] Design contract implemented exactly; new config fields clamped/serialized with combined `configVersion = 12`.
- [ ] Tests added and passing; existing tests unchanged/green.
- [ ] CI updated where applicable (shader test, tooling, JS check).
- [ ] Docs/config reference updated to match code.
- [ ] Manual smoke checklist items completed for that workstream.

---

## Appendix A — Ready-to-Use Subagent Assignments (Phase 1)

| Subagent | Worktree | Prompt summary |
|---|---|---|
| S1 `DocWriter` | `wp-a1-docs` | Update only `README.md` per WP-A1; no code edits. |
| S2 `OpenDevopsSpecialist` | `wp-a2-ci-pkg` | CI smoke step + PKGBUILD deps + `.SRCINFO` per WP-A2; validate YAML and `makepkg --printsrcinfo`. |
| S3 `CoderAgent` | `wp-b-density` | Implement density area scaling + resize rebuild + UI help text per WP-B; do not edit tests/CMake/Config. |
| S4 `TestEngineer` | `wp-b-density` | Create `tests/test_density.cpp` + CMake target per WP-B; build in `build-test/` after S3 done. |
| S5 `CoderAgent` | `wp-c-schedule` | Add config v11 schedule fields/helper, AppController suppression+timer+status, Settings schedule section per WP-C; do not edit tests. |
| S6 `TestEngineer` | `wp-c-schedule` | Add schedule core + GUI tests to `tests/test_snow.cpp`/`tests/test_gui.cpp` per WP-C; no CMake changes. |
| S7 `CoderAgent` | `wp-d-diagnostics` | Add diagnostics report/provider/`buildDiagnosticsText` and Copy Diagnostics row per WP-D; do not edit tests. |
| S8 `TestEngineer` | `wp-d-diagnostics` | Add diagnostics GUI test to `tests/test_gui.cpp` per WP-D; no clipboard assertion under offscreen. |

## Appendix B — Phase 2 Streams Quick Reference

| Stream | Item | Branch | Primary subagent(s) | Depends on |
|---|---|---|---|---|
| WP-E | Reduce Motion | `wp-e-reduce-motion` | CoderAgent + TestEngineer | Phase 1 merged |
| WP-F | Shader compile test | `wp-f-shader-tests` | TestEngineer | Phase 1 merged |
| WP-G | CI tooling | `wp-g-ci-tooling` | OpenDevopsSpecialist | Phase 1 merged |
| WP-I | Snow tint themes | `wp-i-snow-tint` | CoderAgent + TestEngineer | Phase 1; merge after WP-E resolves Config v12 |
| WP-K | Global shortcuts | `wp-k-shortcuts` | CoderAgent + TestEngineer + OpenDevopsSpecialist | Phase 1 merged |
| WP-L | Docs/config ref/man | `wp-l-docs` | DocWriter | merge after WP-A1 docs |
| WP-H | i18n | `wp-h-i18n` | CoderAgent ×2–3 + TestEngineer | Wave 2A merged |
| WP-J | Architecture split | `wp-j-architecture` | CoderAgent ×2–3 + CodeReviewer | WP-H merged |

---

*End of plan.*
