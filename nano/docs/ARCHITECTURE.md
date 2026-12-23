# Architecture

GammaOS Nano is one native process that owns the screen and renders the home UI,
and media players with OpenGL ES 2.0. There is no Java/Views layer in
the hot path: the launcher talks to DRM/KMS (or SurfaceFlinger as a fallback), EGL,
FreeType, libpng, and the media NDK directly. This keeps it fast and small enough for
Allwinner A133 / 1 GB devices.

## Process model

`main.cpp` parses the invocation, acquires DRM master (or an early splash), constructs
a `sp<NanoMenu>`, and calls `run()`. Two instances exist:

- **Home** (`GammaOSNano`) — the boot-time home / launcher.
- **Overlay** (`GammaOSNanoOverlay`) — a translucent in-game overlay (Quick Menu,
  clock, control center) composited over a running app.

`NanoMenu` (declared in `NanoMenu.h`) is an AOSP `Thread` and an `IBinder::DeathRecipient`.
It aggregates the entire application state: EGL/GL objects, the home data model, every
media player, the scraper index, input state, and the theme flags. `readyToRun()` sets
up EGL/DRM; `threadLoop()` is the application.

> `NanoMenu.h` is large because it is the single class the whole program hangs off.
> Member variables are grouped by subsystem with a short banner comment per group.
> When adding state, place it in the matching group and document the group, not each
> field, unless a field is subtle.

## Render thread and frame loop

`threadLoop()` (NanoMenu.cpp) has two parts:

1. **One-time setup** — `SCHED_FIFO` priority + `nice -20`, the Bluetooth-stability
   thread, `mallopt` + `mlockall(MCL_CURRENT|MCL_FUTURE)` to keep pages resident, a
   wait for `ro.persistent_properties.ready`, locale init, the setup-wizard gate, and
   the **one-time theme-flag reads** (see THEME_SYSTEM.md).
2. **The frame loop** — `while (!exitPending() && !mExitRequested)`:
   - bump `mRenderHeartbeat` (a background watchdog aborts into a tombstone if the
     render thread hangs, instead of freezing the device);
   - fast-path `continue`s that skip rendering while still beating the watchdog
     (screen-off, DRM occlusion, overlay idle);
   - pick a frame budget: 60 fps for the DRM/XMB/procedural path, dropping to
     `persist.gammaos.nano.ps3xmb.idlefps` (default 30) after 60 s idle, lower for
     pure-particle or idle text screens;
   - measure `mFrameDt` (CLOCK_MONOTONIC, clamped to [1 ms, 100 ms]) for
     frame-rate-independent animation;
   - `pollInput()`, then `render()`, then LED sampling + ADPF perf hint;
   - pace to the budget; the present (DRM page-flip or `eglSwapBuffers`) happens in
     `render()`'s tail.

## The `render()` dispatcher

`render()` (NanoMenuRender.cpp) is the per-frame orchestrator:

1. **Shared per-frame work** — OTA pump, scraper live-reload poll, glyph-atlas reset,
   `updateEffect()` (wave/particle time), `ps3bg::newFrame()`, and the video-wallpaper
   ticks. This must run once regardless of theme.
2. **Secondary pass** — renders the bottom panel (RG-DS style dual screen) into the
   secondary DRM AHB or EGL surface. It temporarily remaps `mWidth`/`mHeight` to the
   secondary panel dimensions around each theme helper (those helpers project via
   `mWidth`/`mHeight`); the save/restore must be exact or text mis-projects on rotated
   single-display devices.
3. **Primary pass** — the main menu panel: drastic quick-resume split, setup wizard,
   OSK-over-app, then the theme dispatch (XMB / DSi / Minima / ES-DE), then the shared
   overlays (color picker, gamepad test, scrape progress, OSK, launch fades).

Both passes select the active theme with the same flags; see THEME_SYSTEM.md for the
dispatch structure and the planned `activeTheme()` accessor.

## Backend: DRM-direct vs SurfaceFlinger

`NanoMenuDrm.cpp` owns presentation and is fully theme-agnostic: themes render into
whatever FBO/viewport is bound and never touch backend code.

- `sDrmActive` — a DRM display was enumerated; nano scans out directly.
- `sDrmZeroCopy` — render straight into the scanout AHB (an `sAhbTarget` ring), no blit.
- `drmBindNextFbo()` / `drmFlipAll()` present the primary; `sAhbTargetSecondary` feeds
  every non-primary display.
- If no DRM display is available, nano falls back to an EGL window surface on
  SurfaceFlinger (`SfState::secondaryEglSurfaces` for the bottom panel) and `eglSwapBuffers`. That code
  is the firmware's alone: `platform/firmware/Sf*.cpp`, called behind `feature::kCompositor`.
- The Android app has neither. The system gives it a window (`platform/seams/Window.h`) and takes it
  away again: `NanoMenu::windowTick()` lets go, waits and draws again, with a new GL context and every
  GL object made again when the size changed or the graphics chip lost the context. A new GL object
  that Nano keeps must be dropped in `windowGlDrop()` (`platform/android/WindowMenu.cpp`);
  `test_window_gl.py` fails on one that is not.

The global rotation matrix (`sDrmGlRotation`, `NanoMenuTurn.cpp`) is uploaded to every
shader once per frame (upload-on-change) so all geometry comes out panel-native.

## Displays: one screen at a time

Every screen is independent and draws at its own native mode; nothing is mirrored or scaled.
Only one is on at a time. While a monitor (HDMI or DisplayPort) is plugged in, system_server
makes it display 0 and switches the panel off (`LogicalDisplayMapper.gammaosArrangeLocked`, the
decisions in `services/.../display/GammaosScreenArrangement.java`); unplugged, the panel is
display 0 again. Apps, IME, dialogs and games follow display 0 by themselves.

Nano draws on the display showing layer stack 0 (`NanoDisplayTarget.h`; `NanoDisplayTargetSf.h`
reads SurfaceFlinger's displays, shared with drastic-nano). `followDisplay0()` runs every 500 ms
from the frame loop: it moves Nano's layer and token to that display, and the home re-creates its
surface at the display's mode (`resizeFlingerSurface`, shared with the overlay's rotation resize; `platform/firmware/SfOverlay.cpp`).
A monitor's projection belongs to WindowManager, so Nano sets the projection only on a panel.
While a monitor is the screen (`mTargetMonitor`) the touchscreen is ignored, no second-panel
surfaces are made, and drastic-nano launches through SurfaceFlinger (the DRM backend can only
drive the panel). There is no mirror of Nano's layer. Nano assumes no resolution: everything
sizes from the active mode.

system_server holds each monitor at one of its modes, so frame rate votes and apps can't move it
(`GammaosScreenArrangement.monitorMode`): a running trial, else the mode stored for that monitor,
else Auto (`autoMode`). Auto first takes the monitor's native size: the first detailed timing of
its EDID (`GammaosEdid`, read from `/sys/class/drm/card0-DP-1/edid` when the monitor connects,
and used only when its maker and product code are the display's). A panel wider than 16:9 is
cropped to 16:9 at its own height (3440 x 1440 to 2560 x 1440), and native 4K (3840 or 4096 x
2160) gets 1920 x 1080. At that size Auto takes the offered rate nearest 60 Hz, 50 Hz or more.
Without one, or with no EDID, it takes the offered mode nearest 1080p at 60 Hz: 1080p nearest
60 Hz, else 1080p at 50 Hz, then at 120 Hz, then at another rate of 50 Hz or more, then the next
lower resolution at about 60 Hz (720p), then the next higher at 60 or 50 Hz, nearest first
(1440p, then 4K60), then any other mode at 50 Hz or more (lower before higher), and only then one
under 50 Hz: 1080p, then lower, then higher, so 4K30 comes last. Stored modes are kept per monitor model (a
hash of its product info, `monitorKey`) in `/data/system/gammaos_monitor_modes.txt`, with an
applying marker while a stored mode, or a mode Auto's native step picked, is being set: a monitor
that doesn't get through it loses its stored mode at its next connect, and its Auto skips the
native step from then on (`nonative`). Nano's Settings > Display Settings >
External Display (Output Resolution, Forget Monitor Resolutions; also in the Quick Menu;
`NanoMenuMonitorMode.cpp`) picks modes through `cmd display gammaos-monitor-mode` (`try`
runs a mode as a 15 s trial that system_server reverts unless Nano sends `keep`) and reads the
mode held and why from `sys.gammaos.display.monitor_mode`. Output Resolution is one list, each
entry a size at one rate: Auto, then those of 4K60 (4:2:0), 4K30, 2560 x 1440, 1080p 120Hz,
1920 x 1080 and 1280 x 720 (all three at 60 Hz) that the monitor offers, in that order
(`monmode::entryChoices` in `NanoMonitorMode.cpp`), plus a kept mode that is none of them (from
an earlier build's Refresh Rate) in its place, so the cursor starts on what the monitor runs at;
there is no separate refresh rate chooser. Auto's row names the mode Auto picks, and the entry at
the native size (the `native` line of `list`; at 4K the one nearest 60 Hz) says "(native)". Which modes the driver offers is Thimsy's
`scripts/sprd_drm.py`.

External Display > Audio Output (`persist.gammaos.display.audio`: `monitor`, the default, or
`speakers`) is for monitors without speakers. The monitor's audio device is registered by
AudioDeviceBroker's vendor HDMI paths (UniSoc, Allwinner, Rockchip: sysfs evidence on each display
event, then `DEVICE_OUT_HDMI` preferred for every strategy). With `speakers` those paths leave it
unregistered (`GammaosMonitorAudio`), so the audio policy keeps sound on the speakers, or on
headphones or Bluetooth. AudioDeviceBroker reads the setting at each toggle, and each second while
a monitor's audio is there, so a change in Nano moves the sound within a second.

## Adaptive layout

`NanoMenuPS3Layout.cpp` (`ps3::layoutComputeNative`, the `LAYOUT_*` model) maps a virtual
design space to the real panel for any resolution, aspect ratio, and orientation. New
UI should compute its geometry from `mWidth`/`mHeight` through this model (or an
equivalent normalized model) so adaptivity is centralized, not re-derived per screen.
The ES-DE engine uses ES-DE's own normalized 0..1 coordinate system for the same reason.

## The shared home data model

All home themes read and mutate one model (see THEME_SYSTEM.md and the input-model
notes):

- `mPs3Cats` — the home columns (categories). Built once by `buildPs3Cats()` from a
  table-driven copy of the PS3 XMB tree (`NanoMenuPS3Data.h`) plus runtime nano content
  (emulator systems, ROMs, Recently Played, Applications, Favorites, Collections, media
  libraries). Rebuilt only on rescan/edit, never per frame.
- `mPs3Stack` — the drill stack of pushed submenu levels.
- `ps3CurItems()` / `ps3CurSel()` — depth-agnostic accessors for the current list and
  selection, so nav code works the same at any depth.
- `mXmbSystems` (`XmbSystem`) — the game systems (id, rom dir, launch routing, icon,
  scan sources, ROM paths + display names). This is the ES-DE "system".
- **ScummVM is the exception.** Every other system lists the files its scan folders hold. A
  ScummVM game is a folder of data files (disc images, `.bin`/`.cue`, resources, sub-folders) that a
  file scan cannot tell from games, and the ScummVM app starts only a game in its own game list
  (`scummvm.ini`, one `[target]` per game), never a folder or a file. So while a system's player is
  the ScummVM app (`nanoscummvm::isScummvmPkg`), its games are that list (`NanoScummvmList.cpp`):
  - before each scan, `syncScummvmList` reads the ini and keeps one file per game in
    `/data/system/nano_scummvm/<pkg>/scummvm/`: `<title>.scummvm` holding the target and the game
    ID. The title is the ini `description` without its `(CD/DOS/English)`, or all of it where two
    games would share a name;
  - `buildScanCandidates` returns only that folder, so the scan, the `.list` cache, favourites,
    recents, collections and ES-DE store mode (the folder is named `scummvm`) work unchanged, and
    `{file.content}` launches the target;
  - the scraper sends ScreenScraper the game ID as `romnom` (`nanoscummvm::mirrorGameId`);
  - games are added and removed in ScummVM (Add Game, Mass Add, Remove Game), never in Nano:
    Delete Game says so, the system's Scan Folders screen has no folders, and the ROM folder
    auto-add leaves the system alone. New games appear with the next periodic rescan.
  With another player (RetroArch's ScummVM core reads `.scummvm` files), the system scans its
  folders like any other. The ini is ScummVM's: Nano reads it and never writes it.
- `scrapeEntryFor(romPath)` / `romBoxartTex(romPath)` — box-art, fan-art, and metadata
  for a ROM, resolved by path with storage-alias normalization. Art decode is async and
  the texture cache is bounded (~96 covers) to protect VRAM on low-RAM devices.

The activate/drill verbs (`ps3XmbSelect/Back/Left/Right/Up/Down`) are the single source
of truth for mutating this model. Themes never reimplement them; DSi/Minima nav wrappers
delegate into them.

## Subsystem map

The ~120 source files group into 15 subsystems (core + render, XMB visuals, media
players, demuxers, codecs, OSK, runners, scraper, net/shares/OTA, hardware audio, settings,
file management, i18n/strings, support). See [SUBSYSTEMS.md](SUBSYSTEMS.md) for the full
file-by-file index and per-subsystem docs.

## Build and deploy

- **Build**: `buildtv_cc.sh nosync` from the repo root (LineageOS TV64VN, CC boot image
  for old-kernel devices). A fast compile check is `m gammaos-nano`, but the LTO image
  build (`buildtv_cc.sh`) is the authoritative check.
- **Compress**: `sudo /work/brick/system_erofs/build_system_erofs.sh` turns the raw
  ext4 `system.img` into an lz4hc EROFS image for fastbootd flashing.
- **Flash**: fastbootd (`fastboot flash system`), per-partition on the Brick.
- **Assets** ship via `prebuilt_etc` to `/system/etc/nano_xmb/` and
  `/system/etc/gammaos-nano/`; loaders also check `/data/system/nano_xmb/` first so
  assets can be pushed during development without reflashing.
- **Screenshot**: `setprop sys.gammaos.nano.shot 1` writes `/data/local/tmp/nano_shot.ppm`
  (SurfaceFlinger/fbdev capture is black on the DRM-direct path).

`Android.bp` defines the `gammaos-nano` binary (ThinLTO, Cortex-A55 tuning, `-O3`
`-ffast-math` for the render hot path), the vendored static libs (`liba52_nano`,
`librcheevos_nano`), and the prebuilt asset packages.

## Performance invariants (non-negotiable on low-end SoCs)

These are load-bearing. A change that breaks one will regress FPS or memory on the A133
class:

- **No `property_get` on the render thread per frame.** Cache prop reads; re-read only
  on an explicit generation/serial bump. (~2 us/read adds up at 60 fps on Cortex-A55.)
- **No heap allocation in the hot path.** Reuse VBOs/FBOs and scratch buffers; use
  16-bit indices; do not build strings per frame.
- **Cache derived GPU work.** The background gradient is baked to a texture and rebuilt
  only when time-of-day/month/layout changes; the wave uses a single reusable mesh; the
  bottom clock has a 30 fps re-present cache. New themes must slot into the same caches.
- **Lazy-load and bound caches.** Textures/atlases load on demand; the box-art cache is
  capped; the scraper art worker stops fully at idle (zero threads/CPU when nothing is
  happening).
- **Off-thread I/O.** File, decode, and network work runs on detached workers with
  mutex-protected handoff; the render thread only samples results.
- **Avoid overdraw and expensive per-fragment effects on weak GPUs.** Half-res gating
  exists for the wave and clock; the per-icon half-res path was disabled because the
  PowerVR TBDR tile flush cost more than it saved (documented at the call site).
