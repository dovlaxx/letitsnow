# Linux Snow (`linux-snow`)

A native C++20 / OpenGL 3.3 Core / Qt6 desktop application for **Arch Linux (KDE Plasma 6 on Wayland)** that renders a multi-monitor, 120Hz+ VSync-paced Christmas & snow overlay with custom PNG support, mouse swirl interactivity, and snow accumulation on both the bottom panel edge and open window tops.

---

## Features

- **Wayland Layer-Shell Overlay:** Uses `LayerShellQt::Interface` (`LayerOverlay` above windows or `LayerBottom` behind windows, `KeyboardInteractivityNone`, `ExclusiveZone = -1`, `Qt::WindowTransparentForInput`, empty input mask) so 100% of clicks and keystrokes pass straight through without stealing focus.
- **Multi-Monitor & Hotplug:** Spawns one hardware-accelerated `QOpenGLWindow` (`NoPartialUpdate`) per `QScreen`, dynamically handling `screenAdded` and `screenRemoved`.
- **120Hz+ Frame Pacing:** Driven by `QOpenGLWindow::frameSwapped` (Wayland frame callback VSync) with `QElapsedTimer` delta-time (`dt`) physics and an optional FPS cap (`Native`, `240`, `144`, `120`, `90`, `60`).
- **Vendor-Agnostic OpenGL 3.3 Core + Optional 4.3 Compute:** Uses reliable OpenGL 3.3 Core (`QOpenGLFunctions_3_3_Core`) instanced rendering with fast CPU physics (`~0.05 ms/frame`) by default so AMD/Intel Mesa and NVIDIA laptops stay smooth with zero driver stalls, plus an optional OpenGL 4.3 compute shader pipeline (`--compute`).
- **Realistic Snow, Wind & Weather FX:** 4 parallax depth layers, wind direction modes (*Auto Swirl*, *Left -> Right*, *Right -> Left*, *Calm Drift*) + manual/timed clearing gusts, individual flake flutter/rotation, hanging crystal icicles on screen tops & visible window bottoms, window-shake avalanches, rounded-corner accumulation fitting, and frosted screen corners.
- **KWin 6 Wayland Bridge (`kwin-bridge/`):** Lightweight KWin 6 JS script auto-loaded via `org.kde.KWin /Scripting` forwarding rounded cursor, panel/taskbar, per-monitor fullscreen state, and `14 ms` dragged window geometries over Session D-Bus (`org.linuxsnow.Overlay` / `/Bridge`).
- **Configurable Lights & Holiday Extras:** Independently toggleable 4-edge string lights with 5 color themes (*Classic Colors*, *Warm White*, *Ice Blue & Silver*, *Candy Cane*, *Accent Color*) & 3 animation patterns (*Twinkle*, *Chase Wave*, *Steady Glow*), corner Christmas tree, wind-reactive companion snowman (with optional primary-display-only decor mode), and Santa sleigh flights with falling wrapped gifts (clickable while falling or landed, with a settings toggle).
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
  egl-wayland
```

> **Note:** `qt6-base` includes `Qt6::Widgets`, `Qt6::OpenGL`, and `Qt6::DBus`. On hybrid AMD + NVIDIA laptops, ensure `nvidia-utils` and `egl-wayland` are installed if offloading/running on NVIDIA.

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

Once installed via `makepkg` (or `sudo cmake --install build --prefix /usr`), you can also manage it as a systemd user service:

```bash
systemctl --user enable --now linux-snow.service
```

### Option B: Manual System Install

```bash
sudo cmake --install build --prefix /usr/local
```

---

## 3. Install & Enable the KWin 6 Bridge (Recommended)

Because Wayland isolates surfaces from global pointer coordinates and other windows' positions, install the companion KWin 6 script to enable mouse swirl repulsion and snow piling onto window titlebars:

```bash
./kwin-bridge/install.sh
```

What this script does:
1. Installs `kwin-bridge/` via `kpackagetool6 -t KWin/Script` as `linux-snow-bridge`.
2. Enables `linux-snow-bridgeEnabled=true` in `~/.config/kwinrc` via `kwriteconfig6`.
3. Reloads KWin scripting via `qdbus6 org.kde.KWin /KWin reconfigure`.

To disable and remove the KWin script later:

```bash
./kwin-bridge/install.sh --uninstall
```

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
   linux-snow --settings   # Open Settings on the running instance
   linux-snow --toggle     # Pause / resume
   linux-snow --clear      # Clear accumulated snow
   linux-snow --reindeer   # Trigger a sleigh flight immediately
   linux-snow --gust            # Trigger a clearing wind gust immediately
   linux-snow --preset <name>   # Apply a built-in or saved custom preset
   linux-snow --benchmark       # Run headless 1000-frame CPU physics benchmark
   linux-snow --compute    # Enable experimental OpenGL 4.3 compute GPU simulation
   linux-snow --no-compute # Force OpenGL 3.3 CPU simulation (default)
   linux-snow --quit       # Cleanly exit
   ```

2. **Verify click-through & focus:**
   - Click and type inside underlying windows (Konsole, Dolphin, browser) — snow overlays them cleanly without intercepting input or stealing focus.

3. **Verify KWin 6 Bridge D-Bus connection:**
   ```bash
   qdbus6 org.linuxsnow.Overlay /Bridge
   ```
   You can also control the overlay from scripts or **KDE System Settings → Keyboard → Shortcuts** (Add Custom Command) over D-Bus:
   ```bash
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.togglePause
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.clearSnow
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.triggerSleigh
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.triggerGust
   qdbus6 org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge.dumpTelemetrySnapshot
   # Or with busctl:
   busctl --user call org.linuxsnow.Overlay /Bridge org.linuxsnow.Bridge dumpTelemetrySnapshot
   ```
   Open **Open Settings...** from the tray icon and verify the status footer reads:
   `KWin 6 Bridge: Connected (cursor swirl & window-top accumulation active)`.
   Move your mouse quickly through falling snow to observe radial repulsion + swirl wake, and watch snow accumulate along open windows' top edges (automatically occluded where higher windows overlap!).

4. **Verify multi-monitor & hotplug:**
   - Connect or disconnect a secondary display, or toggle it in KDE Display Configuration — `linux-snow` automatically attaches/removes per-monitor `LayerOverlay` surfaces.

5. **Settings, Presets, Power/App Awareness & Hot-Reload:**
   - Use **Presets** (*Light Flurry*, *Classic Snowfall*, *Blizzard*, *Cozy Cabin*, or your saved **Custom Presets**), **Fly Reindeer Now**, or **Blow Wind Gust Now** from the tray menu, or adjust sliders/combos in **Open Settings...** (with per-setting `↺` restore-to-default buttons and **Save/Delete Preset...**).
   - Toggle **Start automatically on login (Autostart)** in Settings to manage `~/.config/autostart/linux-snow.desktop`.
   - **Power, Media & KDE Integration:** Automatically throttles density & frame rate (60 FPS) on battery / `power-saver` (`UPower` / `PowerProfiles`), dims gently during KDE Night Light, syncs accent colors, and pauses per-monitor over fullscreen apps or globally on `GameMode` / excluded window classes (`mpv, vlc, kodi, steam_app_*`).
   - **Live Hot-Reload:** Editing `~/.config/linux-snow/config.json` or replacing PNGs in `assets/` reloads automatically via `QFileSystemWatcher`.
   - **GPU Diagnostics:** Open Settings to verify the active `GL_RENDERER` (`OpenGL Renderer: ...`) on hybrid AMD + NVIDIA laptops.
