# Linux Snow (`linux-snow`)

A native C++20 / OpenGL 3.3 Core / Qt6 desktop application for **Arch Linux (KDE Plasma 6 on Wayland)** that renders a multi-monitor, 120Hz+ VSync-paced Christmas & snow overlay with custom PNG support, mouse swirl interactivity, and snow accumulation on both the bottom panel edge and open window tops.

---

## Features

- **Wayland Layer-Shell Overlay:** Uses `LayerShellQt::Window` (`LayerOverlay` above windows or `LayerBottom` behind windows, `KeyboardInteractivityNone`, `ExclusiveZone = -1`, `Qt::WindowTransparentForInput`, empty input mask) so 100% of clicks and keystrokes pass straight through without stealing focus.
- **Multi-Monitor & Hotplug:** Spawns one hardware-accelerated `QOpenGLWindow` (`NoPartialUpdate`) per `QScreen`, dynamically handling `screenAdded` and `screenRemoved`.
- **120Hz+ Frame Pacing:** Driven by `QOpenGLWindow::frameSwapped` (Wayland frame callback VSync) with `QElapsedTimer` delta-time (`dt`) physics and an optional FPS cap (`Screen Refresh Rate`, `240`, `144`, `120`, `90`, `60`).
- **Vendor-Agnostic OpenGL 3.3 Core + Optional 4.3 Compute:** Uses reliable OpenGL 3.3 Core (`QOpenGLFunctions_3_3_Core`) instanced rendering with fast CPU physics (`~0.1 ms/frame`) by default so AMD/Intel Mesa and NVIDIA laptops stay smooth with zero driver stalls, plus an optional OpenGL 4.3 compute shader pipeline (`--compute`).
- **Realistic Snow, Wind & Weather FX:** 4 parallax depth layers, wind direction modes (*Auto Swirl*, *Left -> Right*, *Right -> Left*, *Calm Drift*) + manual/timed clearing gusts, individual flake flutter/rotation, hanging crystal icicles on screen tops & visible window bottoms, window-shake avalanches, rounded-corner accumulation fitting, and frosted screen corners.
- **KWin 6 Wayland Bridge (`kwin-bridge/`):** Lightweight KWin 6 JS script (persistent package or automatically loaded runtime fallback) forwarding cursor position, panel/taskbar rects, a 10-field compact window payload (`updateWindowsCompact`: `id`, `class`, `x`, `y`, `w`, `h`, `stack`, `active`, `titlebarMask`, `fullscreen`), and `8 ms` throttled dragged window geometries over Session D-Bus (`org.linuxsnow.Overlay` / `/Bridge`). Fullscreen windows suppress overlays per monitor when they cover at least 50% of that monitor's area. Experimental Hyprland/Sway wlroots IPC support is also available (see [Experimental wlroots Compositors](#12-experimental-wlroots-compositors-hyprland--sway)).
- **Configurable Lights & Holiday Extras:** Independently toggleable 4-edge string lights with 5 color themes (*Classic Colors*, *Warm White*, *Ice Blue & Silver*, *Candy Cane*, *Accent Color*) & 4 animation patterns (*Twinkle*, *Chase Wave*, *Steady Glow*, *Audio Pulse*), optional PipeWire audio-reactive lights (see [Audio-Reactive Lights](#11-audio-reactive-lights-pipewire)), corner Christmas tree, wind-reactive companion snowman (with optional primary-screen-only decor mode for lights, tree, snowman, and corner frost via `decorPrimaryOnly`), and Santa sleigh flights with falling wrapped gifts (clickable while falling or landed, with a settings toggle).
- **KDE Plasma Sync, Custom Presets & Live Settings:** Night Light brightness adaptation (`org.kde.KWin.NightLight`), Plasma or custom accent color sync, built-in & custom presets (`~/.config/linux-snow/presets/*.json`), per-display toggles, JSON import/export, GPU compute toggle, per-setting restore-to-default (`↺`) controls, and native `StatusNotifierItem` tray integration.

---

## 1. Arch Linux Dependencies

Install all required build and runtime packages with `pacman`:

```bash
sudo pacman -S --needed \
  base-devel \
  cmake \
  ninja \
  pkgconf \
  qt6-base \
  qt6-wayland \
  layer-shell-qt \
  mesa \
  egl-wayland \
  wayland-protocols

# Optional: audio-reactive lights (PipeWire capture)
sudo pacman -S --needed pipewire
```

> **Note:** CMake requires Qt 6.5 or newer and LayerShellQt 6.5 or newer (older versions fail configuration with a clear error because layer-shell support on them is unreliable). `qt6-base` includes `Qt6::Widgets`, `Qt6::OpenGL`, and `Qt6::DBus`. `wayland-protocols` is required to generate the `ext-idle-notify-v1` bindings; `pipewire` is optional and enables `LINUX_SNOW_HAS_PIPEWIRE=1`. On hybrid AMD + NVIDIA laptops, ensure `nvidia-utils` and `egl-wayland` are installed if offloading/running on NVIDIA. For the KWin 6 bridge, `kwin` is optional at runtime, and installing the persistent bridge (`./kwin-bridge/install.sh` or the Settings button) uses `kpackagetool6` (kpackage), `kwriteconfig6` (kconfig), and `qdbus6` (qt6-tools); when `qdbus6` is missing, `install.sh` falls back to `busctl --user` from systemd.

---

## 2. Build & Test

```bash
cmake -B build -S . -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The compiled binary will be at `./build/linux-snow`.

### Option A: Arch Linux Package (`makepkg`)

```bash
cd packaging
makepkg -si
```

The `PKGBUILD` currently builds from a pinned upstream git commit (`e9e94e7…`, with `sha256sums=('SKIP')`) because no release tag exists yet; switch it to a tagged release tarball before AUR submission. Once installed via `makepkg` (or `sudo cmake --install build --prefix /usr`), you can also manage it as a systemd user service:

```bash
systemctl --user daemon-reload
systemctl --user enable --now linux-snow.service
```

The unit starts only when `WAYLAND_DISPLAY` is set (`ConditionEnvironment=WAYLAND_DISPLAY`) and does not restart on exit status `1` (`RestartPreventExitStatus=1`, used for unsupported platforms) to avoid restart loops. Run `systemctl --user daemon-reload` again after reinstalling or changing the unit.

### Option B: Manual System Install

```bash
sudo cmake --install build --prefix /usr/local
```

---

## 3. KWin 6 Bridge Modes & D-Bus Payload Limits

Because Wayland isolates surfaces from global pointer coordinates and other windows' positions, Linux Snow uses a companion KWin 6 script to enable mouse swirl repulsion and snow piling onto window titlebars. There are two ways to run it:

- **Embedded runtime fallback (temporary, automatic):** On startup, `AppController::ensureKWinBridgeLoaded()` queries `org.kde.KWin /Scripting` with `isScriptLoaded("linux-snow-bridge")`. If the persistent package is already loaded, it is reused and no runtime script is written. Otherwise it writes the embedded `:/kwin-bridge/main.js` to `QStandardPaths::CacheLocation` (`<cache>/linux-snow/kwin-bridge/main.js`), unloads any stale `linux-snow-runtime`, calls the explicit two-string `loadScript(path, "linux-snow-runtime")` (with up to two 150 ms retries if KWin returns `-1` while the old plugin name settles), and runs it through `org.kde.kwin.Script`. On clean exit the runtime script is unloaded and the cached script file plus empty directories are removed. No `kpackagetool6` installation is required. A `QDBusServiceWatcher` reloads the runtime bridge after KWin restarts and its D-Bus service re-registers (with a short delay so KWin can finish loading configured scripts).
- **Persistent KWin package (recommended for permanent installs):** Installs the bundled script as the persistent KWin package `linux-snow-bridge`, enabled automatically with KWin and manageable under System Settings → Window Management → KWin Scripts. Use this if you want the bridge installed independently of a running `linux-snow` process. The **Install / Reload KWin 6 Bridge** button in Settings invokes the same persistent installer.

To install or upgrade the persistent package:

```bash
./kwin-bridge/install.sh
```

What this script does:
1. Installs `kwin-bridge/` via `kpackagetool6 -t KWin/Script` as `linux-snow-bridge`.
2. Enables `linux-snow-bridgeEnabled=true` in `~/.config/kwinrc` via `kwriteconfig6`.
3. Reloads KWin scripting via `qdbus6 org.kde.KWin /KWin reconfigure` (or `busctl --user call org.kde.KWin /KWin org.kde.KWin reconfigure` when `qdbus6` is unavailable).

To disable and remove the persistent KWin script and its package later:

```bash
./kwin-bridge/install.sh --uninstall
```

### Window Payload & Fullscreen Suppression

The in-tree KWin bridge calls `updateWindowsCompact(QString)` with one tab-separated line per visible normal window and up to 10 fields:

`id \t class \t x \t y \t w \t h \t stack \t active \t titlebarMask \t fullscreen`

- `id` and `class` are strings (at most 128 characters each); `x`/`y` are global logical coordinates; `w`/`h` must be at least `40×20` px.
- `stack` is an integer stacking order (`0..100000`); `active` is a boolean; `titlebarMask` is `-1` (unknown) or `0..255` (bit 0 SSD, bit 1 close, bit 2 minimize, bit 3 maximize, bit 4 CSD, bit 5 help); `fullscreen` is a boolean.
- The first six fields are required; trailing fields are optional for compatibility. Unparseable or out-of-range entries are rejected/skipped individually, and a payload whose non-empty lines are all invalid is dropped.
- Entries with `fullscreen=true` are tracked as fullscreen rects instead of normal windows. Each monitor is suppressed independently when a fullscreen window covers at least 50% of that monitor's area (`AppController::isFullscreenCoveredForScreen()`), so a fullscreen video on one monitor does not hide snow on other monitors.
- Every valid `/Bridge` update refreshes a **90 s heartbeat** (`kBridgeHeartbeatTimeoutMs`). The KWin script also sends a 30 s keepalive (`forceResync`); if no valid traffic arrives for 90 s, the bridge is marked disconnected and stale cursor, window, dock, active-window, and fullscreen state is cleared.

### D-Bus Input Limits

Session-bus inputs accepted by the `/Bridge` object (`org.linuxsnow.Overlay`) are capped defensively for untrusted payloads. Normal KWin bridge traffic is tiny and unaffected.

| Input | Limit |
|---|---|
| Window JSON / compact payload | 64 KiB (`65,536` characters; `kMaxWindowsPayloadChars`) |
| Windows per update | 128 (`kMaxWindowCount`) |
| Docks JSON payload | 16 KiB (`16,384` characters; `kMaxDocksPayloadChars`) |
| Docks per update | 32 (`kMaxDockCount`) |
| Window coordinates (`x`, `y`) | Finite, `abs <= 100000` (`kMaxCoordinateAbs`) |
| Window dimensions (`w`, `h`) | Finite, `0..50000` (`kMaxDimension`); compact entries also require `w >= 40`, `h >= 20` |
| Stacking order (`stack`) | `0..100000` (`kMaxStackingOrder`) |
| Window `id` / `class` | At most 128 characters each (`kMaxWindowIdChars`, `kMaxResourceClassChars`) |
| Preset name (`applyPreset`) | At most 64 characters (`kMaxPresetNameChars`) |
| Cursor coordinate string | 64 characters (`kMaxCursorChars`) |
| Cursor coordinates | Finite, `abs <= 1,000,000` (`kMaxCursorAbs`); non-finite values such as `NaN`/`Inf` are rejected |
| Bridge heartbeat | 90 s without valid traffic (`kBridgeHeartbeatTimeoutMs`) marks the bridge disconnected and clears stale state |

Payloads over the character limits are dropped, excess window/dock entries are truncated to the count limits, entries with invalid or out-of-range fields are rejected/skipped, and invalid cursor coordinates are ignored. `applyPreset(name)` returns an empty string on success or a human-readable error string (also surfaced by the CLI as exit code `2` for empty/oversized/unknown names). Violations are logged with rate-limited warnings (at most once every 5 seconds).

---

## 4. Custom PNG Assets (Optional)

`linux-snow` works out of the box with procedural GLSL shaders for snowflakes, draped Christmas lights, and a vector Santa sleigh + reindeer silhouette.

To use your own transparent RGBA `.png` artwork, place files in `./assets/` (next to the binary/project root) or `~/.config/linux-snow/assets/`:

- `lights.png` — Seamlessly tiled horizontal Christmas lights strip (e.g. `512x64`).
- `sleigh.png` — Sleigh sprite facing right (`+X`), e.g. `256x128`.
- `reindeer.png` — Reindeer team sprite facing right (`+X`), e.g. `256x128`.
- `snowflakes.png` — Single square flake (`128x128`) or horizontal sprite strip (`N*128 x 128`, e.g. `512x128`).
- `tree.png` — Small decorative Christmas tree sprite (`128x180`).

See [assets/README.txt](assets/README.txt) for exact details. After dropping in or editing PNGs while running, click **Reload Custom PNG Assets** from the system tray menu (or **Reload PNGs** in Settings).

---

## 5. Running & Testing on KDE Plasma 6 Wayland

1. **Launch the overlay:**
   ```bash
   ./build/linux-snow
   ```
   A snowflake icon will appear in the KDE Plasma System Tray (`StatusNotifierItem`). Launching `linux-snow` again forwards to the running instance instead of spawning duplicates:
   ```bash
   linux-snow -p, --paused        # Start paused, or pause an already-running instance
   linux-snow -s, --settings      # Open Settings on the running instance
   linux-snow -t, --toggle        # Pause / resume
   linux-snow -c, --clear         # Clear accumulated snow
   linux-snow -r, --reindeer      # Trigger a flying reindeer pass immediately
   linux-snow -g, --gust          # Trigger a clearing wind gust immediately
   linux-snow --preset <name>     # Apply a built-in or saved custom preset
   linux-snow -q, --quit          # Cleanly exit
   linux-snow --benchmark         # Run headless 1000-frame CPU physics benchmark
   linux-snow --pile-parity       # Run headless window/bottom snow-pile parity report
   linux-snow --compute           # Enable experimental OpenGL 4.3 compute GPU simulation (startup-only)
   linux-snow --no-compute        # Force OpenGL 3.3 CPU simulation (default; startup-only)
   linux-snow --perf-debug        # Log per-frame GPU/CPU/swap lag diagnostics (startup-only)
   ```

   `--compute`, `--no-compute`, and `--perf-debug` are startup-only: they apply only when launching a new instance. If an instance is already running, an invocation containing any of them is refused with an explanatory message on stderr and a non-zero exit status (`2`); quit the running instance and start it again with the flag. The other control flags forward to the running instance.

   **Exit codes:** `0` success (help/version, headless reports, normal run, or a forwarded command), `1` startup/platform failure (for example an unsupported Wayland platform), `2` usage/precondition error (conflicting `--compute`/`--no-compute`, startup-only flags with a running instance, or an empty/oversized/unknown `--preset` name), and `3` forwarding failure (the D-Bus call to an already-running instance failed). `--help`/`--help-all` takes precedence over headless flags (for example `linux-snow --benchmark --help`) and works without a display. Forward-only control flags (`--toggle`, `--clear`, `--reindeer`, `--gust`) apply only to an already-running instance; when no instance is running they start a fresh overlay and print an informational notice that they were ignored.

2. **Verify click-through & focus:**
   - Click and type inside underlying windows (Konsole, Dolphin, browser) — snow overlays them cleanly without intercepting input or stealing focus.

3. **Verify KWin 6 Bridge D-Bus connection:**
   ```bash
   qdbus6 org.linuxsnow.Overlay /Bridge
   ```
   **Global shortcuts:** When the KWin 6 bridge script is loaded (the persistent `linux-snow-bridge` package or the automatic embedded runtime script while `linux-snow` is running), it registers four native KWin global shortcuts with **empty default key sequences** so the script never claims keys on its own. Bind or change them in **KDE System Settings → Shortcuts** by searching for **“Linux Snow”**:

   | Shortcut | D-Bus action |
   |---|---|
   | Linux Snow: Toggle Pause | `togglePause` |
   | Linux Snow: Trigger Gust | `triggerGust` |
   | Linux Snow: Toggle Snowball Mode | `toggleSnowballArm` |
   | Linux Snow: Trigger Reindeer Sleigh | `triggerReindeer` |

   The bridge script must be installed and enabled (persistent package or runtime auto-load) for the entries to appear. KDE applies shortcut registration changes when the script is re-loaded/re-logged in, so after installing or updating the bridge, reload KWin scripting (`./kwin-bridge/install.sh`, restart the session, or log out and back in).

   For scripting, the full D-Bus control surface is `togglePause`, `setPaused`, `clearSnow`, `triggerReindeer`, `triggerSleigh`, `triggerGust`, `toggleSnowballArm`, `setSnowballArmed`, `applyPreset`, `openSettings`, `quit`, `dumpTelemetrySnapshot`, and `dumpDiagnostics`. Direct calls remain available as a fallback:

   ```bash
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.togglePause
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.triggerGust
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.toggleSnowballArm
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.triggerReindeer
   # Full surface, e.g.:
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.setPaused true
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.dumpDiagnostics
   # Or with busctl:
   busctl --user call org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge dumpDiagnostics
   ```

   `dumpTelemetrySnapshot` returns only the per-overlay telemetry snapshot, while `dumpDiagnostics` returns the complete **Copy Diagnostics** report generated by `AppController::buildDiagnosticsReport()` (version, Qt platform, GPU, bridges, power, assets, perf health, config summary, and per-overlay telemetry). The legacy `updateWindowsJson` D-Bus slot remains available for external callers; the in-tree KWin bridge uses `updateWindowsCompact`.

   Open **Open Settings...** from the tray icon and verify the **Compositor Bridge** row in Settings → **Performance & System** → **System & Compositor Bridge** reads:
   `Connected (cursor swirl & window-top accumulation active)`.
   Move your mouse quickly through falling snow to observe radial repulsion + swirl wake, and watch snow accumulate along open windows' top edges (automatically occluded where higher windows overlap!).

4. **Verify multi-monitor & hotplug:**
   - Connect or disconnect a secondary display, or toggle it in KDE Display Configuration — `linux-snow` automatically attaches/removes per-monitor `LayerOverlay` surfaces.

5. **Settings, Presets, Power/App Awareness & Hot-Reload:**
   - Use **Presets** (*Light Flurry*, *Classic Snowfall*, *Blizzard*, *Cozy Cabin*, or your saved **Custom Presets**), **Fly Reindeer Now**, or **Blow Wind Gust Now** from the tray menu, or adjust sliders/combos in **Open Settings...** (with per-setting `↺` restore-to-default buttons and separate **Save Preset...** and **Delete Preset...** buttons).
   - Toggle **Start automatically on login (Autostart)** in Settings to manage `~/.config/autostart/linux-snow.desktop`.
   - **Power, Media & KDE Integration:** Automatically scales density and caps frame rate (60 FPS) on battery / `power-saver` (`UPower` / `PowerProfiles`), dims gently during KDE Night Light, syncs accent colors, and pauses per-monitor over fullscreen apps or globally on `GameMode` / excluded window classes (`mpv, vlc, kodi, steam_app_*`). Idle throttling only caps FPS to `idleFpsCap`; it does not scale snow density.
   - **Live Hot-Reload:** Editing `~/.config/linux-snow/config.json` or replacing PNGs in `assets/` reloads automatically via `QFileSystemWatcher`.
   - **Seasonal Schedule:** Configure an optional date window in Settings → **Performance & System** → **Seasonal Schedule**; outside the window the overlay pauses automatically (disabled by default, November 1 → January 31 defaults). See [Seasonal Schedule](#8-seasonal-schedule).
   - **Area-Scaled Snow Density:** `flakeDensity` is a base count at `1920×1080` logical pixels; each monitor scales it by its logical-pixel area (a logical 4K desktop ≈ 4×) with an 8000-flake effective cap. See [Resolution-Aware Snow Density](#7-resolution-aware-snow-density).
   - **GPU & Copy Diagnostics:** Open Settings to verify the active `GL_RENDERER` (`OpenGL Renderer: ...`) on hybrid AMD + NVIDIA laptops, or use **Copy Diagnostics** to copy a plain-text bug-report summary (GPU, bridges, power, assets, config version, and per-overlay telemetry) to the clipboard. See [Copy Diagnostics](#9-copy-diagnostics).

---

## 6. Platform Requirements & Error Handling

### Wayland-Only Startup Guard

Linux Snow renders through Wayland layer-shell (`LayerShellQt`) and targets KDE Plasma 6 on Wayland. At startup it checks the active Qt platform name: on unsupported platforms (for example X11/`xcb`) it logs a clear error message, shows a critical **Unsupported Platform** message box on graphical sessions, and exits with status `1` instead of creating an ordinary always-on-top window. The check runs after the single-instance D-Bus forwarding path, so CLI commands such as `linux-snow --toggle` or `linux-snow --settings` still work from an XWayland terminal and are forwarded to an already-running Wayland instance.

| Environment variable | Effect |
|---|---|
| `LINUX_SNOW_ALLOW_UNSUPPORTED_PLATFORM=1` | Bypasses the Wayland-only startup guard (for development/testing). |
| `LINUX_SNOW_NO_DIALOG=1` | Suppresses the unsupported-platform message box for scripting/CI; the error is still logged and startup still exits with status `1` unless the override above is set. |

The headless `offscreen` platform used for tests is accepted by the guard, and headless platforms (`minimal`, `offscreen`, `vnc`) never show the message box. Compile-time feature macros (`LINUX_SNOW_HAS_PIPEWIRE`, `LINUX_SNOW_HAS_WAYLAND_IDLE`, `LINUX_SNOW_LAYERSHELL_6_6`) are set by CMake based on detected optional dependencies and the LayerShellQt version. CMake requires Qt 6.5+ and LayerShellQt 6.5+ at configure time. The application version string is single-sourced from the CMake `project(... VERSION ...)` field into a generated `Version.h` header.

### OpenGL Failure Handling

Per-overlay OpenGL initialization failures — unavailable/invalid OpenGL context, context below OpenGL 3.3 Core, failure to resolve OpenGL 3.3 Core functions, or shader compile failures — are reported once via `OverlayWindow::initializationFailed` and logged as `OpenGL initialization failed: <reason>`. When this happens:

- **Tray notification:** A critical tray notification titled `Linux Snow — OpenGL Unavailable` is shown (and the tray tooltip records the error).
- **Settings status:** The **OpenGL Renderer** line in Settings shows `OpenGL initialization failed: <reason>`.
- **Overlay cleanup:** The failed overlay window is hidden and removed after returning to the event loop, so no non-functional surface remains; the application stays running in the tray and healthy overlays on other monitors continue.

---

## 7. Resolution-Aware Snow Density

The **Snowflakes** setting (`flakeDensity`, still clamped to `100–4000`) is a base count at `1920×1080` logical pixels rather than a fixed per-monitor total. Each overlay scales it by that monitor's pixel area relative to the `1920×1080` reference area (`2,073,600` logical px²):

- `areaFactor = clamp((width × height) / 2,073,600, 0.25, 4.0)`
- `effectiveFlakeCount = clamp(round(flakeDensity × densityScale × areaFactor), 50, 8000)`

`densityScale` combines power-profile density reductions (for example, battery or power-saver scaling; density scaling is power-profile based) with weather modifiers from the dynamic weather cycle, real weather sync, and adaptive quality, so all of these affect the effective flake count. Idle throttling only caps FPS (`idleFpsCap`) and does not scale flake density. Because `areaFactor` uses Qt logical pixels rather than physical pixels, at a logical `3840×2160` desktop (e.g. a 4K monitor at 100% scale) a monitor renders about 4× the base flake count (600 → ~2400), a logical 1080p monitor renders the base count, and small displays are floored at an area factor of `0.25`; a HiDPI monitor with a larger logical scale factor has a smaller logical area factor. The effective count is always capped at **8000** flakes per overlay and never drops below 50. When a monitor resize changes the effective count, the particle pool is rebuilt for the new count. The **Snowflakes** help text in Settings explains the area scaling and 8000 cap.

---

## 8. Seasonal Schedule

Settings → **Performance & System** includes a **Seasonal Schedule** section at the top of the page with an **Enable seasonal schedule** switch and **Start date** / **End date** month and day selectors. The date selectors are disabled until the switch is enabled; days clamp to the selected month (February allows 29), and each row's reset (`↺`) control restores its default.

The schedule is disabled by default, preserving legacy behaviour (snow is never suppressed). When enabled, these five keys in `~/.config/linux-snow/config.json` (`configVersion` 13) define an inclusive date window:

| JSON key | Type | Default | Range / notes |
|---|---|---|---|
| `seasonalScheduleEnabled` | bool | `false` | Enables schedule suppression |
| `scheduleStartMonth` | int | `11` (November) | Clamped `1–12` |
| `scheduleStartDay` | int | `1` | Clamped to month length (February allows 29) |
| `scheduleEndMonth` | int | `1` (January) | Clamped `1–12` |
| `scheduleEndDay` | int | `31` | Clamped to month length |

The defaults produce a November 1 → January 31 window that wraps across the year boundary; non-wrapping windows (for example December 1 → December 26) and single-day windows are also supported, with inclusive start and end dates. While enabled and today's date is outside the window, `AppController::isOverlaySuppressed()` suppresses overlays across monitors; a disabled schedule is never used for suppression. A 60-second timer re-evaluates the schedule while enabled so it activates/pauses at date boundaries, and the power status line appends `Seasonal schedule: active` or `Seasonal schedule: paused`. Loading an older config (v10 or below) without these keys yields the disabled default and the November 1 → January 31 dates. Applying a built-in preset (from Settings, tray, or CLI `--preset`) preserves the current seasonal schedule fields. Custom presets overlay onto the current config: keys **present** in the preset file are applied, while keys **absent** from it (including seasonal schedule keys) are preserved.

---

## 9. Copy Diagnostics

At the bottom of the **System & Compositor Bridge** card on the Settings → **Performance & System** page, a **Diagnostics** row provides a **Copy Diagnostics** button. Clicking it copies a line-oriented plain-text diagnostic report to the clipboard for bug reports and briefly changes the button label to **Copied!** for 1.5 seconds.

The report is generated locally by `AppController::buildDiagnosticsReport()` and includes:

- Linux Snow application version.
- Qt platform name (for example `wayland`).
- GPU / OpenGL renderer info (including `OpenGL initialization failed: ...` if initialization failed).
- KWin bridge status (traffic/connected status).
- Compositor bridge status (wlroots backend or `not active`).
- Power status (`formatPowerStatus()`, including seasonal schedule state when enabled).
- Asset status (`formatAssetsStatus()`).
- Performance-health summary.
- Config file path and `configVersion`.
- Config feature summary lines: `Idle FPS cap`, `Dynamic weather`, `Mouse shovel`, `Window snow extras` (including `windowPileHeightLimit`), `Piling & gusts` (`accumulationGain`, `persistAccumulation`, `autoGustStrength`, `autoGustCooldownSec`, `autoGustDurationSec`), `Snowball`, `Adaptive quality`, and `Real weather` (each shows the current value of its Config v13 settings).
- Per-overlay telemetry snapshot lines (`telemetrySnapshot()`), or `No active overlay telemetry available.` when no overlay telemetry is available.

If no diagnostics provider is wired (for example when the Settings dialog is used standalone), the copied text falls back to the current renderer, power, assets, and performance status label text.

---

## 10. Config v13 Feature Settings

`configVersion` is bumped from 12 to 13 (v11→v12 migrated a saved `idleFpsCap` of exactly `20` to the new default `30`, while any other saved value such as `45` is preserved). Loading a v12 or older config defaults the new v13 keys, which reproduce previous behavior byte-for-byte at their defaults (`accumulationGain 1.0`, `autoGustStrength 1.0`, `autoGustCooldownSec 32` keeping the legacy 26–38 s spread, `autoGustDurationSec 4.2`, `windowPileHeightLimit 0` inheriting Max Depth); `persistAccumulation` defaults to `true` so accumulated snow survives restarts. Built-in presets (from Settings, tray, or CLI `--preset`) preserve all Config v13 feature keys. Custom presets overlay onto the current config: keys **present** in the preset file are applied, while keys **absent** from it (including Config v13 feature keys) are preserved. The Settings dialog rows for these features are live and wired to the config.

| Section | JSON key | Default | Range / values | Settings control |
|---|---|---|---|---|
| Dynamic Weather | `weatherCycleEnabled` | `false` (off) | bool | switch "Dynamic weather" |
| Dynamic Weather | `weatherCyclePeriodMin` | `20` | `5–60` | slider, indented |
| Dynamic Weather | `weatherIntensityScale` | `1.0` | `0.5–2.0` | slider, indented |
| Dynamic Weather | `weatherAllowBlizzard` | `true` (on) | bool | switch, indented |
| Mouse | `cursorShoveEnabled` | `true` (on) | bool | switch "Shovel with cursor" |
| Mouse | `cursorShoveForce` | `1.0` | `0.2–2.0` | slider "Shovel strength", indented |
| Window piling | `windowSnowBoost` | `1.0` | `0.5–3.0` | slider "Window pile amount", indented under Window snow |
| Window piling | `windowMeltScale` | `0.75` | `0.3–1.0` | slider "Window melt speed", indented under Window snow |
| Window piling | `windowGustRetention` | `0.75` | `0.0–1.0` | slider "Window gust retention", indented under Window snow |
| Window piling | `windowSlideEnabled` | `true` (on) | bool | switch "Slide off when overfull", indented under Window snow |
| Window piling | `windowSlideScale` | `1.0` | `0.5–2.0` | slider "Clump size", indented |
| Snowball | `snowballEnabled` | `false` (off) | bool | switch "Throw snowballs" |
| Snowball | `snowballScale` | `1.0` | `0.5–2.0` | slider, indented |
| Snowball | `snowballThrowSpeed` | `1.0` | `0.5–2.0` | slider, indented |
| Snowball | `snowballCooldownMs` | `400` | `100–2000` | slider, indented |
| Snowball | `snowballArmTimeoutSec` | `10` | `5–60` | slider "Auto-disarm after", indented |
| Adaptive Quality | `adaptiveQualityEnabled` | `false` (off) | bool | switch "Adaptive quality" |
| Adaptive Quality | `adaptiveQualityMinScale` | `0.45` | `0.3–1.0` | slider "Minimum detail", indented |
| Adaptive Quality | `adaptiveQualitySensitivity` | `1.0` | `0.5–2.0` | slider "Reaction speed", indented |
| Real Weather | `weatherSyncEnabled` | `false` (off) | bool | switch "Sync with real weather" |
| Real Weather | `weatherLatitude` | `""` (empty) | string, decimal degrees | text row, indented |
| Real Weather | `weatherLongitude` | `""` (empty) | string, decimal degrees | text row, indented |
| Real Weather | `weatherAutoLocate` | `false` (off) | bool | switch "Auto-locate (IP lookup)", indented |
| Real Weather | `weatherSyncIntervalMin` | `30` | `15–180` | slider "Sync interval", indented |
| Real Weather | `weatherInfluence` | `1.0` | `0.2–2.0` | slider "Weather influence", indented |
| Power / Idle | `idleFpsCap` | `30` | `10–60` | slider "Idle FPS Cap" |
| Snow & Wind | `autoGustStrength` | `1.0` | `0.25–2.0` (`25–200%`) | slider "Gust strength", indented under Auto gusts |
| Snow & Wind | `autoGustCooldownSec` | `32` | `8–180` s (±6 s random spread) | slider "Gust cooldown", indented |
| Snow & Wind | `autoGustDurationSec` | `4.2` | `1.0–10.0` s | slider "Gust duration", indented |
| Snow piling | `accumulationGain` | `1.0` | `0.35–2.50` | slider "Snow pile amount" (heavier/lighter flakes) |
| Snow piling | `persistAccumulation` | `true` (on) | bool | switch "Remember snow between restarts" |
| Window piling | `windowPileHeightLimit` | `0` (inherit) | `0–120` px; `0` = Follow Max Depth | slider "Window pile limit", indented under Window snow |

Snow piling & persistence: `accumulationGain` scales the deposit gain of every flake (heavier or lighter snow) identically on the CPU and OpenGL compute paths, while `windowPileHeightLimit` caps snow height on open window tops independently of the taskbar's Max Depth (`0` follows Max Depth). Auto-gust strength, cooldown and duration tune the periodic clearing gusts without changing their default 26–38 s schedule. When `persistAccumulation` is on (**Remember snow between restarts**), accumulated surface heights, parked slide buffers and falling clumps are saved atomically to `$XDG_STATE_HOME/linux-snow/accumulation.json` (falling back to `~/.local/state/linux-snow/accumulation.json` when `XDG_STATE_HOME` is unset) on clean exit and every 5 minutes, then restored on the next start with heights clamped to the active limits and missing windows skipped.

The Real Weather section also includes a read-only **Weather status** line for last fetch time, conditions, and cache state. The **Weather actions** row provides **Refresh Now** (starts an immediate asynchronous fetch; a no-op when Sync with real weather is disabled or a request is already in flight) and **Clear Cache** (deletes the cached reading and returns to neutral conditions). Real-weather sync is strictly opt-in: no requests are made unless **Sync with real weather** is enabled, and it contacts `api.open-meteo.com` for conditions/snowfall/wind and, only when **Auto-locate (IP lookup)** is enabled, `get.geojs.io` for IP-based coordinates. Open-Meteo snowfall is normalized to millimetres internally (`1 cm = 10 mm`, inches ×25.4) and shown in the friendlier `cm/h` unit in the conditions text (for example `snowfall 0.5 cm/h`); the on-disk cache (`weather.json` under the Qt cache location) has a 30-minute TTL. Every config-backed row has `isModified`, a per-row reset (`↺`) binding, search keywords, and parent-toggle enable/disable linkage.

---

## 11. Audio-Reactive Lights (PipeWire)

When built with PipeWire (`libpipewire-0.3` detected by CMake; `LINUX_SNOW_HAS_PIPEWIRE=1`), **Settings → Decor & Lights → Christmas Lights** provides optional audio-reactive lighting that captures desktop audio output and pulses bulb brightness and halo bloom to the audio level and bass:

| Setting / JSON key | Default | Range / values | Control / behavior |
|---|---|---|---|
| `audioReactiveLightsEnabled` | `false` (off) | bool | switch **Audio-Reactive Lights (PipeWire)**; captures desktop audio output via PipeWire only while lights are active and the overlay is not paused, with zero background overhead when disabled. Disabled in Settings if the build lacks PipeWire. |
| `audioReactiveSensitivity` | `1.0` | `0.25–2.5` | slider **Audio Sensitivity** (`0.25x–2.50x`), enabled when audio-reactive lights are on. |
| `lightsPattern` | `0` | `0–3`: `0` Twinkle, `1` Chase Wave, `2` Steady Glow, `3` Audio Pulse | **Theme & Motion** pattern combo; `Audio Pulse` drives bulb brightness and halo bloom directly from the audio envelope/bass. Audio-reactive lighting also modulates the other patterns when enabled. |

---

## 12. Experimental wlroots Compositors (Hyprland & Sway)

When the KWin bridge is unavailable, `WlrootsBridge` can read window, dock, and cursor state directly from **Hyprland** (`HYPRLAND_INSTANCE_SIGNATURE`) or **Sway** (`SWAYSOCK`) IPC sockets. This support is experimental:

- **Off-thread polling:** Compositor IPC queries run on a worker thread so socket latency never blocks the GUI/render thread. Polling is paused while the overlay is effectively paused (manual pause, fullscreen suppression, seasonal schedule, and similar) and resumes with an immediate poll.
- **Failure handling:** After 10 consecutive IPC failures the bridge reports disconnected and backs off from 1 s up to 8 s (`1, 2, 4, 8 s`), probing again until the compositor recovers. A compositor restart (socket path/inode change or Hyprland event-socket EOF) also drops the stale connection and re-probes.
- **Hyprland:** Layer surfaces at background/bottom/top levels are inspected; both horizontal and vertical edge panels are accepted as docks. Overlay-level layers and notification namespaces (`notification`, `notify`, `dunst`, `mako`, `swaync`, `osd`, `avizo`, `wob`, and `linux-snow*`) are ignored.
- **Sway:** Dockareas are collected only from visible workspaces on active outputs. Floating windows receive a stacking bonus so they stack above tiled windows. Sway has no cursor-position IPC, so cursor swirl/shovel interaction is unavailable there.
