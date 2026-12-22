<div align="center">

<img src="resources/linux-snow.svg" alt="letitsnow icon" width="56" height="56">

# letitsnow

A C++20 / Qt6 / OpenGL desktop snow and holiday overlay for KDE Plasma 6 on Wayland.

![KDE Plasma 6 Wayland](https://img.shields.io/badge/KDE_Plasma_6-Wayland-1f2937?style=flat-square&labelColor=0f172a)
![C++20 Qt6 OpenGL](https://img.shields.io/badge/C%2B%2B20-Qt6_%C2%B7_OpenGL_3.3%2F4.3-1f2937?style=flat-square&labelColor=0f172a)
![License MIT](https://img.shields.io/badge/license-MIT-1f2937?style=flat-square&labelColor=0f172a)

[Showcase](#showcase) &middot; [Architecture](#architecture) &middot; [Requirements](#requirements) &middot; [Build](#build) &middot; [Configuration](#configuration)

<br>

<img src="docs/images/demo.gif" alt="Looping capture of letitsnow running Classic Snowfall over the real Qt6 SettingsDialog with falling parallax snow, twinkling garland lights, window-ledge drift, icicles, tree, and snowman with red scarf" width="880">

<sub>Live looping capture (4.0&nbsp;s, 20&nbsp;FPS) from <code>OverlayWindow::paintGL()</code> (AMD Radeon 780M, Mesa) over the real Qt6 Breeze Dark <code>SettingsDialog</code> using the live Plasma accent palette (<code>#96282A</code>) on a plain desktop backdrop.</sub>

</div>

---

## Showcase

### Blizzard, Clearing Gust &amp; Sleigh Pass

<p align="center">
  <img src="docs/images/features-demo.gif" alt="Looping capture of the Blizzard preset with clearing wind gust, Santa sleigh, Rudolph, stardust trail, parachuting gift drops, and snowman with red scarf" width="820">
  <br>
  <sub>Live looping capture (3.0&nbsp;s, 20&nbsp;FPS) running the built-in <code>Blizzard</code> preset with a triggered wind gust, Santa sleigh flight, stardust trail, and parachuting gift drops.</sub>
</p>

### Overlay Gallery

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/app-main.png" alt="Real OpenGL capture of Classic Snowfall over the real SettingsDialog window with 28 px snowdrift, icicles, garland, tree, and snowman with red scarf" width="440">
      <br>
      <strong>Main Overlay (Classic Snowfall)</strong> &mdash; Top garland, crystal frost, 28&nbsp;px window-top drift, hanging icicles, corner tree, and red-scarf snowman over <code>SettingsDialog</code>.
    </td>
    <td align="center" width="50%">
      <img src="docs/images/closeup-snowman.png" alt="2.6x close-up OpenGL capture of the procedural snowman with red scarf, mittens, and hat band beside the decorated pine tree, gifts, and snowdrift" width="440">
      <br>
      <strong>Detail Close-Up (2.6&times; SDF)</strong> &mdash; Procedural snowman (red knit scarf, mittens, and hat band), decorated pine tree, gifts, and snowdrift.
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/feature-blizzard-sleigh.png" alt="Real OpenGL capture of the Blizzard preset with Santa sleigh, Rudolph, stardust trail, two parachuting gifts, deep snowdrift, and snowman with red scarf" width="440">
      <br>
      <strong>Blizzard &amp; Sleigh Pass</strong> &mdash; 2400 base flakes, 2.40&times; wind, 36&nbsp;px drift, Santa sleigh, Rudolph, and two parachuting gift drops.
    </td>
    <td align="center" width="50%">
      <img src="docs/images/feature-cozy-lights.png" alt="Real OpenGL capture of the Cozy Cabin preset with Warm White string lights on top, left, and right edges, corner frost, drift-only snowfall, tree, and snowman with red scarf" width="440">
      <br>
      <strong>Cozy Cabin (Warm White)</strong> &mdash; Drift-only snowfall (0&nbsp;px cap), Warm White lights on top/left/right edges, and stronger corner frost.
    </td>
  </tr>
  <tr>
    <td align="center" colspan="2">
      <img src="docs/images/feature-flurry-tray.png" alt="Real OpenGL capture of Light Flurry with Candy Cane lights, tree on left, snowman with red scarf on right, and the real TrayController context menu" width="660">
      <br>
      <strong>Light Flurry &amp; System Tray Menu</strong> &mdash; Candy Cane lights, left-placed tree with snowman on the right, and the real <code>TrayController</code> <code>QMenu</code>.
    </td>
  </tr>
</table>

### Built-in Presets

Each built-in preset (`src/Config.cpp`) controls particle density, fall velocity, wind multiplier, pile cap, melt rate, light palette, and twinkle speed. Apply presets from the system tray, Settings, CLI (`--preset`), or D-Bus (`applyPreset`).

| Preset | Base flakes (1080p) | Fall speed | Wind | Pile cap | Melt rate | Lights &amp; twinkle |
|---|---:|---:|---:|---:|---:|---|
| **Classic Snowfall** | `600` | `1.00×` | `1.00×` | `24 px` | `0.012 px/s` | Classic (`2.4 rad/s`) |
| **Blizzard** | `2400` | `1.95×` | `2.40×` | `64 px` | `0.040 px/s` | Classic (`4.2 rad/s`) |
| **Light Flurry** | `300` | `0.75×` | `0.45×` | `18 px` | `0.080 px/s` | Classic (`2.4 rad/s`) |
| **Cozy Cabin** | `420` | `0.60×` | `0.25×` | `0 px` (drift-only) | `0.012 px/s` | Warm White (`1.4 rad/s`) |

### Settings Dialog

Live configuration runs inside a Qt6 Breeze-styled dialog (`src/SettingsDialog.cpp`, `src/ui/Settings*.cpp`) with category filtering, per-row reset controls, custom preset management, and diagnostics export.

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/feature-settings-decor.png" alt="Real Qt6 Breeze Dark screenshot of the SettingsDialog Decor and Lights tab" width="440">
      <br>
      <sub><code>Decor &amp; Lights</code> tab — tree, snowman, corner frost, brightness, and edge/active-window lights.</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/feature-settings-perf.png" alt="Real Qt6 Breeze Dark screenshot of the SettingsDialog Performance and System tab" width="440">
      <br>
      <sub><code>Performance &amp; System</code> tab — seasonal schedule, FPS cap, VSync, GL 4.3 compute toggle, KDE Sync, and battery preset.</sub>
    </td>
  </tr>
</table>

---

## Architecture

`linux-snow` attaches one transparent, input-passing `QOpenGLWindow` (`LayerShellQt::Window` with `KeyboardInteractivityNone`, `ExclusiveZone = -1`, and an empty input mask) per connected `QScreen`. Frame pacing follows `QOpenGLWindow::frameSwapped` (Wayland `wl_surface.frame` VSync) with `QElapsedTimer` delta-time substeps and optional caps (`Refresh Rate`, `240`, `144`, `120`, `90`, `60`).

<p align="center">
  <img src="docs/images/architecture.svg" alt="letitsnow runtime and rendering architecture diagram mapping compositor bridges, AppController, dual GL 3.3 and GL 4.3 simulation backends, and OverlayWindow shaders" width="900">
</p>

- **Default OpenGL 3.3 Core path:** Instanced rendering via `QOpenGLFunctions_3_3_Core` with CPU physics (`SnowSimulation`), keeping AMD/Intel Mesa and NVIDIA hybrid setups free of compute-driver stalls.
- **Optional OpenGL 4.3 compute path (`--compute`):** Moves particle integration (`resources/shaders/snow_sim.comp`) and heightmap accumulation/relaxation/slide-event emission (`resources/shaders/snow_accum.comp`) to GPU SSBOs, verified at startup with automatic fallback to GL 3.3 on failure.
- **Procedural GLSL asset set:** 13 embedded shaders (`resources/shaders/`) cover flakes, heightmap drifts, hanging icicles, edge string lights, corner pine tree, snowman, frost corners, gifts, and sleigh silhouettes. Transparent PNG overrides in `assets/` or `~/.config/linux-snow/assets/` replace individual sprites without recompiling.
- **KWin 6 bridge lifecycle:** Loads the persistent `linux-snow-bridge` package when installed, or falls back automatically to writing the embedded `:/kwin-bridge/main.js` into `<cache>/linux-snow/kwin-bridge/main.js` and registering it as `linux-snow-runtime` via `org.kde.kwin.Scripting`. Clean exit unloads the runtime script and deletes cached files; a `QDBusServiceWatcher` re-registers after KWin restarts.
- **Adaptive Quality (`src/AdaptiveQuality.h`):** Disabled by default. Evaluates measured CPU/GPU work cost against the frame budget using a `1.05x` over-budget / `0.85x` headroom deadband (`1.0 s` step-down, `5.0 s` step-up, `12.0 s` post-step-up cooldown dwell), and pauses whenever idle throttling is active.
- **Persistence & desktop sync:** Saves snow heightmaps, parked slide buffers, and live clumps atomically to `$XDG_STATE_HOME/linux-snow/accumulation.json` (fallback `~/.local/state/linux-snow/accumulation.json`) every 5 minutes and on clean exit. Syncs brightness with KDE Night Light, follows Plasma or custom accent colors, throttles on battery (`UPower` / `PowerProfiles`), pauses per monitor over fullscreen windows (≥50% output area), and pauses globally for `GameMode` or excluded window classes (`mpv, vlc, kodi, steam_app_*`).

---

## Requirements

CMake requires **Qt 6.5+** and **LayerShellQt 6.5+** (`CMakeLists.txt`). `qt6-base` provides `Core`, `Gui`, `Widgets`, `OpenGL`, `DBus`, and `Network`.

On Arch Linux:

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
  egl-wayland

# Optional: ext-idle-notify-v1 Wayland idle throttling (LINUX_SNOW_HAS_WAYLAND_IDLE=1)
sudo pacman -S --needed wayland-protocols

# Optional: PipeWire audio-reactive lights (LINUX_SNOW_HAS_PIPEWIRE=1)
sudo pacman -S --needed pipewire
```

Optional runtime tools: `kwin` for window/cursor tracking, plus `kpackagetool6` (`kpackage`), `kwriteconfig6` (`kconfig`), and `qdbus6` (`qt6-tools`, with `busctl --user` fallback) when installing the persistent KWin script. On hybrid AMD + NVIDIA laptops, `nvidia-utils` and `egl-wayland` are needed if offloading onto NVIDIA.

---

## Build

```bash
cmake -B build -S . -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Launch the overlay:

```bash
./build/linux-snow
```

### Install Options

Arch Linux package (`packaging/PKGBUILD`, pinned to tag `v1.1.0`):

```bash
cd packaging
makepkg -si
```

Manual install:

```bash
sudo cmake --install build --prefix /usr/local
```

Systemd user unit (installed to `lib/systemd/user/linux-snow.service`, gated on `ConditionEnvironment=WAYLAND_DISPLAY` with `RestartPreventExitStatus=1`):

```bash
systemctl --user daemon-reload
systemctl --user enable --now linux-snow.service
```

Persistent KWin 6 bridge package (optional; runtime auto-load works without this):

```bash
./kwin-bridge/install.sh
# Remove later:
./kwin-bridge/install.sh --uninstall
```

---

## Configuration

Settings persist to `~/.config/linux-snow/config.json` (`configVersion` 14) and custom presets live in `~/.config/linux-snow/presets/*.json`. Editing `config.json` or replacing PNGs under `assets/` reloads live via `QFileSystemWatcher`.

<details>
<summary>CLI Flags and Exit Codes</summary>

Launching `linux-snow` while an instance is already running forwards control flags over D-Bus instead of spawning a second overlay.

```text
-p, --paused          Start paused, or pause the running instance
-s, --settings        Open the Settings dialog
-t, --toggle          Pause / resume
-c, --clear           Clear accumulated snow
-r, --reindeer        Trigger a Santa sleigh pass
-g, --gust            Trigger a clearing wind gust
    --preset <name>   Apply a built-in or saved custom preset
-q, --quit            Exit cleanly
    --benchmark       Run headless 1000-frame CPU physics benchmark
    --pile-parity     Run headless window/bottom snow-pile parity report
    --json            Output machine-readable JSON for headless reports
    --compute         Enable OpenGL 4.3 compute simulation (startup-only)
    --no-compute      Force OpenGL 3.3 CPU simulation (default; startup-only)
    --perf-debug      Log per-frame CPU/GPU/swap diagnostics (startup-only)
```

Startup-only flags (`--compute`, `--no-compute`, `--perf-debug`) exit with code `2` if another instance is already running.

| Exit code | Meaning |
|---|---|
| `0` | Success (help, version, headless reports, normal exit, or forwarded command) |
| `1` | Startup or platform failure (for example X11/`xcb` without override) |
| `2` | Usage or precondition error (conflicting flags, invalid preset name, startup-only flag with running instance) |
| `3` | D-Bus forwarding failure to an already-running instance |

</details>

<details>
<summary>D-Bus Interface, Global Shortcuts, and Payload Limits</summary>

Service: `org.linuxsnow.Overlay` &middot; Object: `/Bridge` &middot; Interface: `org.linuxsnow.Bridge`.

When the KWin 6 bridge script is loaded (persistent or runtime), it registers four global shortcuts with empty default key sequences under **System Settings &rarr; Shortcuts &rarr; Linux Snow**: `Toggle Pause` (`togglePause`), `Trigger Gust` (`triggerGust`), `Toggle Snowball Mode` (`toggleSnowballArm`), and `Trigger Reindeer Sleigh` (`triggerReindeer`).

```bash
qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.togglePause
qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.triggerGust
qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.applyPreset "Blizzard"
qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.dumpDiagnostics
busctl --user call org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge dumpDiagnostics
```

Full slot list: `updateCursorPos`, `updateWindowsJson` (legacy), `updateWindowsCompact`, `updateDocksJson`, `updateActiveWindowRect`, `togglePause`, `setPaused`, `clearSnow`, `triggerReindeer`, `triggerSleigh`, `triggerGust`, `toggleSnowballArm`, `setSnowballArmed`, `dumpTelemetrySnapshot`, `dumpDiagnostics`, `applyPreset`, `openSettings`, and `quit`.

Compact window line format (`updateWindowsCompact`):

```text
id	class	x	y	w	h	stack	active	titlebarMask	fullscreen
```

| Input | Limit |
|---|---|
| Window JSON / compact payload | 64 KiB (`65,536` chars), max 128 windows |
| Docks JSON payload | 16 KiB (`16,384` chars), max 32 docks |
| Window coordinates (`x`, `y`) | Finite, `abs <= 100000` |
| Window dimensions (`w`, `h`) | Finite, `0..50000` (compact requires `w >= 40`, `h >= 20`) |
| Stacking order (`stack`) | `0..100000` |
| Window `id` / `class` | Max 128 chars each |
| Preset name (`applyPreset`) | Max 64 chars |
| Cursor payload | Max 64 chars; finite, `abs <= 1,000,000` |
| Bridge heartbeat | 90 s timeout (30 s keepalive from KWin script) |

</details>

<details>
<summary>Config v14 Keys and Seasonal Schedule</summary>

`configVersion` is `14`. Older configs migrate cleanly with neutral defaults (`accumulationGain 1.0`, `autoGustStrength 1.0`, `autoGustCooldownSec 32`, `autoGustDurationSec 4.2`, `windowPileHeightLimit 0` inheriting `accumulationHeightLimit`, `tintDecorWithAccent false` keeping classic red snowman decor); `persistAccumulation` defaults to `true`. Built-in presets preserve all Config v14 and seasonal schedule fields; custom presets overlay only the keys present in the file.

| Section | JSON key | Default | Range / values |
|---|---|---|---|
| Snow & Wind | `autoGustStrength` | `1.0` | `0.25–2.0` |
| Snow & Wind | `autoGustCooldownSec` | `32` | `8–180` s (&plusmn;6 s spread) |
| Snow & Wind | `autoGustDurationSec` | `4.2` | `1.0–10.0` s |
| Dynamic Weather | `weatherCycleEnabled` | `false` | bool |
| Dynamic Weather | `weatherCyclePeriodMin` | `20` | `5–60` min |
| Dynamic Weather | `weatherIntensityScale` | `1.0` | `0.5–2.0` |
| Dynamic Weather | `weatherAllowBlizzard` | `true` | bool |
| Mouse | `cursorShoveEnabled` | `true` | bool |
| Mouse | `cursorShoveForce` | `1.0` | `0.2–2.0` |
| Mouse | `cursorMeltEnabled` | `false` | bool (mutually exclusive with `cursorShoveEnabled`) |
| Piling | `accumulationGain` | `1.0` | `0.35–2.50` |
| Piling | `persistAccumulation` | `true` | bool |
| Window Piling | `windowPileHeightLimit` | `0` | `0–120` px (`0` = inherit Max Depth) |
| Window Piling | `windowSnowBoost` | `1.0` | `0.5–3.0` |
| Window Piling | `windowMeltScale` | `0.75` | `0.3–1.0` |
| Window Piling | `windowGustRetention` | `0.75` | `0.0–1.0` |
| Window Piling | `windowSlideEnabled` | `true` | bool |
| Window Piling | `windowSlideScale` | `1.0` | `0.5–2.0` |
| Snowball | `snowballEnabled` | `false` | bool |
| Snowball | `snowballScale` | `1.0` | `0.5–2.0` |
| Snowball | `snowballThrowSpeed` | `1.0` | `0.5–2.0` |
| Snowball | `snowballCooldownMs` | `400` | `100–2000` ms |
| Snowball | `snowballArmTimeoutSec` | `10` | `5–60` s |
| Adaptive Quality | `adaptiveQualityEnabled` | `false` | bool |
| Adaptive Quality | `adaptiveQualityMinScale` | `0.45` | `0.3–1.0` |
| Adaptive Quality | `adaptiveQualitySensitivity` | `1.0` | `0.5–2.0` |
| Real Weather | `weatherSyncEnabled` | `false` | bool (`api.open-meteo.com`, 30 min cache) |
| Real Weather | `weatherLatitude` / `weatherLongitude` | `""` | decimal degrees |
| Real Weather | `weatherAutoLocate` | `false` | bool (`get.geojs.io`, opt-in) |
| Real Weather | `weatherSyncIntervalMin` | `30` | `15–180` min |
| Real Weather | `weatherInfluence` | `1.0` | `0.2–2.0` |
| Power / Idle | `idleFpsCap` | `30` | `10–60` FPS |
| Audio Lights | `audioReactiveLightsEnabled` | `false` | bool (PipeWire capture) |
| Audio Lights | `audioReactiveSensitivity` | `1.0` | `0.25–2.5` |
| Audio Lights | `lightsPattern` | `0` | `0` Twinkle, `1` Chase Wave, `2` Steady Glow, `3` Audio Pulse |
| Decor & Lights | `tintDecorWithAccent` | `false` | bool (tint snowman/tree with active accent) |
| Seasonal Schedule | `seasonalScheduleEnabled` | `false` | bool |
| Seasonal Schedule | `scheduleStartMonth` / `scheduleStartDay` | `11` / `1` | inclusive; wraps across year boundary |
| Seasonal Schedule | `scheduleEndMonth` / `scheduleEndDay` | `1` / `31` | inclusive; Feb allows 29 |

</details>

<details>
<summary>Resolution-Aware Density, Custom PNGs, and Experimental wlroots</summary>

**Density scaling:** `flakeDensity` (`100–4000`) is a `1920x1080` logical-pixel base count:

- `areaFactor = clamp((width * height) / 2,073,600, 0.25, 4.0)`
- `effectiveFlakeCount = clamp(round(flakeDensity * densityScale * areaFactor), 50, 8000)`

Idle throttling only caps FPS (`idleFpsCap`) and does not reduce flake density.

**Custom PNG overrides:** Place transparent RGBA files in `./assets/` or `~/.config/linux-snow/assets/` and select **Reload Custom PNG Assets** from the tray: `lights.png` (`512x64` tiled), `sleigh.png` (`256x128`, facing `+X`), `reindeer.png` (`256x128`, facing `+X`), `snowflakes.png` (`128x128` or `N*128x128` strip), and `tree.png` (`128x180`). See [assets/README.txt](assets/README.txt).

**Experimental wlroots IPC:** When the KWin bridge is unavailable, `WlrootsBridge` queries Hyprland (`HYPRLAND_INSTANCE_SIGNATURE`) or Sway (`SWAYSOCK`) on a worker thread, pauses polling while the overlay is suppressed, and backs off (`1, 2, 4, 8 s`) after 10 consecutive failures. Sway exposes no cursor-position IPC, so cursor swirl/shovel interaction is disabled there.

**Platform guards & OpenGL failures:** Startup enforces Wayland (`LINUX_SNOW_ALLOW_UNSUPPORTED_PLATFORM=1` overrides; `LINUX_SNOW_NO_DIALOG=1` suppresses the dialog for CI/scripts). Per-overlay OpenGL initialization failures notify via the tray, report the error in Settings, and remove only the failed surface while healthy monitors continue running.

</details>

---

## License

[MIT](LICENSE)
