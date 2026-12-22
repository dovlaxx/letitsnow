# Release checklist — letitsnow v1.2.0

Verification of the v1.2.0 candidate (Config v14 + retuned shipped defaults) on a **headless, isolated
Plasma 6 session** (`kwin_wayland --virtual` + private D-Bus + sandbox `plasmashell --no-respawn`).
Boxes are only ticked for checks actually observed; the evidence is quoted.

## Environment

- **Commit under test:** `07c7f21` (verified pre-release tree; the release commit that adds this
  checklist bumps `--version`, metainfo, and README to `1.2.0`).
- **Build:** Release, GCC 16.2.1, CMake 4.5.2, Ninja 1.13.2, Qt 6.12.1, LayerShellQt 6.8.4.
  Feature defines: `LINUX_SNOW_HAS_PIPEWIRE=1`, `LINUX_SNOW_HAS_WAYLAND_IDLE=1`
  (`wayland-protocols` 1.50 installed), `LINUX_SNOW_LAYERSHELL_6_6=1`.
- **Sandbox session:** private `dbus-daemon --session`, `kwin_wayland --virtual --socket wayland-letitsnow-test
  --width 1920 --height 1080 --no-lockscreen` (KWin 6.8.4), isolated `plasmashell --no-respawn`, all
  `XDG_CONFIG_HOME` / `XDG_DATA_HOME` / `XDG_CACHE_HOME` / `XDG_STATE_HOME` / `XDG_RUNTIME_DIR` under
  `/tmp/letitsnow-sandbox`, `DISPLAY` unset. Output `Virtual-0`, 1920x1080, 60 Hz, renderer
  `llvmpipe (LLVM 23.1.7, 256 bits) (Mesa) — GL 4.6`.
- **Isolation:** the user's real desktop session, real `WAYLAND_DISPLAY`/`DISPLAY`/D-Bus/KWin/plasmashell,
  real `~/.config/linux-snow`, `~/.local/state/linux-snow` and `~/.local/share/kwin` were not touched by the
  sandbox runs. All earlier real-session runs (before the sandbox was set up) used scratch XDG dirs; the real
  app config/state mtimes stayed at 13:09.
- Sandbox fixtures: panel = sandbox `plasmashell` panel (id 2, floating, bottom); test window =
  `konsole` (class `org.kde.konsole`, geometry 504,270 911x496) opened inside the sandbox.

## KWin 6 bridge

- [x] **Persistent bridge startup reuse** — (isolated real-session run, persistent `linux-snow-bridge` package
  installed) log: `Reusing loaded persistent KWin 6 bridge 'linux-snow-bridge'; skipping runtime script load.`;
  diagnostics: `KWin bridge: Connected (traffic received)`.
- [x] **Runtime fallback** — with no persistent package loaded, log: `Auto-loaded and started KWin 6 bridge
  script: "/Scripting/Script0"` and diagnostics `KWin bridge: Connected (traffic received)`; runtime script
  loaded at `<XDG_CACHE_HOME>/linux-snow/linux-snow/kwin-bridge/main.js` (Qt's `CacheLocation` already
  contains org+app name); `isScriptLoaded linux-snow-runtime` → `true`. Clean exit unloaded the runtime script
  and removed the cached script directory.
- [x] **90 s heartbeat** — unloaded the bridge script at 17:12:30; at 17:14:16 (after >90 s silence)
  diagnostics reported `KWin bridge: Not connected (waiting for traffic)` and telemetry dropped `surfs 3 → 2`;
  after reloading the script: `KWin bridge: Connected (traffic received)` again.
- [x] **QDBusServiceWatcher re-registration** — verified on a private bus with a stub owning `org.kde.KWin`
  (no real KWin restart): the stub released `org.kde.KWin` at t+5 s → app logged `KWin D-Bus service
  unregistered; runtime KWin bridge will reload when KWin returns.`; the stub re-acquired the name at t+7 s →
  app logged `KWin D-Bus service registered; re-checking KWin 6 bridge.` and 0.25 s later called
  `isScriptLoaded` → `unloadScript` → `loadScript` → `Script0.run` again (stub call log).
  *Full `org.kde.KWin /KWin replace` compositor restart is left as a manual local-only check — not run.*
- [x] **Persistent install via `kwin-bridge/install.sh`** — `Upgrading package from file: .../kwin-bridge` →
  `Successfully upgraded /.../kwin/scripts/linux-snow-bridge/` → `KWin 6 script 'linux-snow-bridge' enabled and
  reloaded.`; `isScriptLoaded linux-snow-bridge` → `true`.

## Layer switching

- [x] **Toggle via config hot-reload with a visible opaque window (sandbox)** — `konsole` open and active;
  `behindWindows=false` → snowflakes rendered over the terminal interior (flake-ish pixels 741/748, varying
  between frames; visually confirmed in the capture crop); `behindWindows=true` → terminal interior clean
  (567/567 constant across two captures, no overlay); global `behindWindows=false` +
  `monitorOverrides["Virtual-0"].behindWindowsMode=2 (Behind)` → also clean (567/567 constant, per-monitor
  override path exercised); restored to global false → flakes return (707/717).
  Telemetry stayed `surfs 3`, app process alive, no errors in journal; accumulation survived the teardown and
  was persisted on the next clean exit.
  *(Settings-dialog button click itself was not driven — there is no input injection in the sandbox; the same
  `onConfigChanged` path was exercised through the hot-reloaded config, and the monitor-override path
  separately.)*
- [x] **Layer surface recreation under GL 4.3 compute** — each toggle while running `--compute` logged
  `OpenGL initialized: ... GL 4.6 Compute GPU Sim` + `Compute shader verified: ...` and telemetry stayed
  `comp 1` at ~60 fps (sandbox) / ~144 fps (isolated real-session run).

## Persistence

- [x] **Periodic 5-minute save** — `<XDG_STATE_HOME>/linux-snow/accumulation.json` written ~5 min after launch
  (sandbox: 18,917 B, 17:30; isolated real-session run: 23,889 B, 17:16:09).
- [x] **Clean-exit save** — `./build/linux-snow --quit` → rc 0, state written; sandbox panel-44 run:
  `__bottom__` sum 4699.57 px, max 8.18 px; isolated real-session run: 3 surfaces, 5974.55 px total,
  960 non-zero bins, max 13.15 px.
- [x] **Restore on relaunch** — log: `Restored accumulated snow surfaces: 1 for monitor: "Virtual-0"` (bottom
  surface; window surfaces skipped when those windows no longer matched).

## Taskbar auto-detect (`autoDetectTaskbar=true`, sandbox panel)

- [x] **Pile baseline follows the panel height** — bottom snow surface `localY` read back from the saved
  accumulation state:
  - sandbox panel height **44** (floating, bottom) → `__bottom__ localY = 1026` (1080 − 44 − 10 floating margin)
  - sandbox panel height **56** → `__bottom__ localY = 1014` (−12 px, tracks the panel)
  - panel height 56 with `autoDetectTaskbar=false` → `__bottom__ localY = 1036` (= 1080 − default
    `taskbarOffset` 44)
  - Sandbox panel restored to height 44 (`panels()[0].height = 44`, `floating=true`).

## CLI forwarding

- [x] `--preset "Light Flurry"` → rc 0; running instance saved `flakeDensity=300`, `windStrength=0.45` while
  keeping retuned non-preset defaults (`autoGustCooldownSec=45`, `windowMeltScale=0.65`); `--preset
  "Classic Snowfall"` restored `flakeDensity=750`, `windStrength=1.0`.
- [x] `--gust`, `--reindeer` → rc 0 (forwarded).
- [x] `--toggle` → paused (telemetry `[paused]`), `--toggle` again → resumed.
- [x] `--compute` against a running instance → rc 2, `linux-snow: --compute is startup-only and ignored
  because an instance is already running.`
- [x] unknown `--preset "DoesNotExist"` → rc 2, `linux-snow: Unknown preset 'DoesNotExist'.`
- [x] **Exit code 3** — private `dbus-daemon` + stub owning `org.linuxsnow.Overlay` without `/Bridge`:
  `--toggle` → rc 3, `failed to forward --toggle to the running instance: Method "togglePause" ... doesn't
  exist`; `--preset` variant → rc 3 as well.

## Idle, compute & dimming

- [x] **Wayland idle throttle (`LINUX_SNOW_HAS_WAYLAND_IDLE=1`, sandbox, `idleTimeoutSec=30`)** — no input in
  the virtual session: at t=0 `Virtual-0: 60.1 fps (hz 60, cap none, vsync on, vsync)`; at t+34 s
  `Virtual-0: 30.6 fps (hz 60, cap 30/pwr, vsync on, capTimer)`; still `30.8 fps, cap 30/pwr` 5 s later.
  *(Release-on-activity was not tested — the virtual session receives no input events.)*
- [x] **Compute path (sandbox)** — `--compute`: diagnostics `GPU: llvmpipe (LLVM 23.1.7, 256 bits) (Mesa) —
  GL 4.6 Compute GPU Sim`, journal `Compute shader verified: instance[0]= ...`, telemetry `comp 1`, 750 flakes,
  60 fps; layer toggle under compute recreated the backend cleanly.
- [x] **Active-window dimming on `konsole` (sandbox)** — `konsole` active (`P3PROBE active=org.kde.konsole
  geom=504,270 911x496`): overlay tree region p95 luminance 130, snowman p95 135 (≈0.55× of undimmed); after
  closing konsole (active window = plasmashell desktop): tree p95 233, snowman p95 246 — dimming engaged and
  released. Defaults confirmed in config: `activeWindowDimmingEnabled=true`,
  `dimmedOverlayBrightness=0.55`, `dimmedAppClasses` includes `konsole` and `code`.

## Clear Saved Snow (tray action)

- [x] **Tray → Clear Saved Snow** — triggered through the app's StatusNotifierItem DBusMenu
  (`com.canonical.dbusmenu.Event` on item id 4, label `Clear Saved Snow`, on the SNI connection):
  - sandbox `accumulation.json` removed immediately (state dir empty right after the event);
  - live drift cleared: bright pixels in the 20 px band above the panel dropped 10,503 → 1,671 on the next
    capture; the following clean-exit save had `__bottom__` sum 353 px (max 1.81 px, i.e. only the fresh
    seconds of snowfall since the clear) instead of ~4,800 px.

## Release media (headless sandbox recapture)

All nine images in `docs/images/` were recaptured from the headless sandbox (private D-Bus,
`kwin_wayland --virtual --socket wayland-letitsnow-test --width 1920 --height 1080 --no-lockscreen`,
sandbox `plasmashell --no-respawn`, private XDG dirs, `DISPLAY` unset) at clean shipped defaults
(750 flakes, `cornerFrostOpacity 0.12`, 18 px window ledges, 0.55 dimming; Mesa llvmpipe, GL 4.6).
Desktop: Breeze Dark Qt colorscheme + `breeze-dark` Plasma desktop theme, Breeze Dark dialog with the
live sandbox Plasma accent (`#3daee9`).

- [x] **`app-main.png`** (1440x810) — Classic Snowfall at shipped defaults with the real `SettingsDialog`
  (`Snow & Wind` tab) moved to the upper-left over the dark desktop; 1920x1080 KWin ScreenShot2 capture
  downscaled with Lanczos.
- [x] **`closeup-snowman.png`** (710x490) — 2.6x Lanczos upscale of a 273x188 crop (procedural snowman,
  decorated pine tree, gifts, snowdrift) from the same default capture.
- [x] **`demo.gif`** (960x540, 80 frames, 50 ms/frame = 4.0 s at 20 FPS) — live capture of Classic Snowfall
  with the open Settings dialog; frames captured through KWin ScreenShot2 at ~20.1 fps achieved.
- [x] **`features-demo.gif`** (960x540, 60 frames, 50 ms/frame = 3.0 s at 20 FPS) — Blizzard preset with a
  triggered wind gust and Santa sleigh flight (sleigh crosses the frame, parachuting gifts drop).
- [x] **`feature-blizzard-sleigh.png`** (1440x810) — Blizzard after ~60 s of accumulation with a triggered
  sleigh pass: Santa sleigh + Rudolph, two parachuting gifts, deep bottom drift, corner tree and snowman.
- [x] **`feature-cozy-lights.png`** (1440x810) — Cozy Cabin preset on a warm-glow backdrop with
  `lightsLeft`/`lightsRight` enabled alongside the preset's Warm White top strand (top/left/right edges,
  drift-only 0 px cap, corner tree and snowman).
- [x] **`feature-flurry-tray.png`** (1440x810) — Light Flurry with `lightsTheme 3` (Candy Cane),
  `treeOnLeft=true`, `snowmanCorner=2`; the real system-tray context menu was opened by right-clicking the
  snowflake tray icon in the sandbox panel (panel visible in the capture).
- [x] **`feature-settings-decor.png`** / **`feature-settings-perf.png`** (1380x990) — dialog launched at
  `QT_SCALE_FACTOR=1.5`; `Decor & Lights` and `Performance & System` rows were clicked inside the sandbox
  via `org_kde_kwin_fake_input` and the dialog client area captured window-only with KWin ScreenShot2
  `CaptureWindow` (`include-decoration=false`, no titlebar, no overlay drawn on top).
- [x] **`architecture.svg`** — unchanged; its Config pill still reads `Config v14` / `SnowConfig (v14)`.
- [x] **Sandbox teardown** — app quit, sandbox `plasmashell`/`kwin_wayland`/private `dbus-daemon` killed
  (only the real session's KWin/plasmashell remained), `/tmp/letitsnow-sandbox` deleted.

## Result

All Phase 3 checks pass in the headless sandbox. Two items remain manual/optional by scope: a real
`org.kde.KWin /KWin replace` compositor restart (service-watcher re-registration was verified instead with a
private-bus `org.kde.KWin` stub bounce) and idle-release on real input (idle-engage verified; the virtual
session has no input events). The Settings-dialog checkbox click itself was not driven; the identical
`onConfigChanged` path was exercised via config hot-reload plus the monitor-override path. Docs media was
recaptured in the same sandbox (see above).
