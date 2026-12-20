# Linux: SeedlessDS as the DS emulator
> Design only. Part of the Linux parity plan of 2026-12-20 (plan item 17 of 20). No code in this PR yet.

> **Owner decision, 2026-12-20.** Light profile only, and SeedlessDS is the Nintendo DS default on Linux. DraStic leaves the images (plan item 3) and melonDS DS is the interim default until this item lands. This PR replaces CU-CORES-10, which called SeedlessDS "platform-impossible".

## Problem

On Android (nano-144), SeedlessDS 1.0.1 is installed as an app (`mods/added-apps.txt:43-45`, package `com.seedlessds.app`). Nano starts each DS game in it by its path, the universal hotkeys bind its quick save, quick load and fast forward (`HOTKEYS.md:261`), Nano writes its screen layout before each start (`README.md:525-626`), the BIOS installer gives it the DS BIOS and firmware (`BIOS.md:678-688`, optional), and the Button Map reads its key map. On Linux there is no SeedlessDS: the DS default is DraStic's closed binary today, which plan item 3 removes, and melonDS DS (a libretro core) is the stop-gap.

Evidence on linux-next 6355ac24:

- `docs/linux/DECISIONS.md:2655` (CU-CORES-10): "SeedlessDS and WatermelonDS are platform-impossible. They are Android apps with no Linux build." `docs/linux/PARITY.md:228` (PA-212) and `docs/linux/FEATURE-GAPS.md:172` (Q-14) repeat it. This is no longer true for SeedlessDS: its core is a separate C library with a platform seam.
- `mods/emulators/drastic.json` is the `nds` default; plan item 3 removes it and adds `{"system": "nds", "core": "melondsds"}` to `retroarch.json`.
- Shared Nano code already knows SeedlessDS by its Android paths only: `readSeedlessDs` (`nano/NanoButtonMapReaders.cpp:2672-2706`) reads `/data/data/com.seedlessds.app/shared_prefs/keymap.xml`; `appdef::kSeedlessPrefs` and `kSeedlessUserDir` (`nano/NanoAppFiles.h:46-47`); `kSeedlessSys` (`nano/NanoBiosWorker.cpp:66-67`); the BIOS catalog's `SLOT_SEEDLESSDS` rows (`nano/NanoBiosCatalog.cpp:214-216, 287-289, 870`). The emulator schema's BIOS `slot` enum has no `seedlessds` (`linux/schema/emulator-def.schema.json:54`).
- SYNC54 (wt-sync54, #110-#113) brings the DS layout writer and trigger pins for SeedlessDS, again on Android paths: `NanoDsLayout.cpp:1760-1798` (writes `seedless_config.xml` and `ctrl_layout.xml` under `p.seedlessData + "/shared_prefs"`, default `/data/data/com.seedlessds.app`, `NanoDsLayout.h:364`), `NanoHotkeys.cpp:279-280`, `NanoTriggerPins.cpp:625, 763`. CU-SYNC54-16 records that this wave "stays inert on Linux".

The core (the owner's fork, `/home/claude/kristophertadlock/seedlessds-core`, branch `mainSub` at e5cd9c1; GPL-3.0-or-later, `LICENSING.md`):

- A public C API: `include/seedlessds/nds.h` (create, load ROM, run frame, input, screen buffers and GL draw calls, save states, cheats) and `include/seedlessds/platform.h` (`nds_platform_t`: files, threads, time, audio and mic, executable memory, video, log).
- Only an Android integration: `src/CMakeLists.txt` includes `platform/android/CMakeLists.txt` (JNI, OpenSL ES audio, SAF file paths through `jni_contract.h`'s `SeedlessPathCache`). There is no top-level `CMakeLists.txt`: the app defines the `recon_fn` target. `README.md`: "not a standalone Android app or a released Linux frontend".
- Android-only symbols in shared code: `__android_log_print` in `src/gpu/gpu3d/gpu3d.c:311`, `src/frontend/archive/archive.c:9, 2248` and `src/platform/crash_report.c`; `slCreateEngine` and `#include "platform/android/audio.h"` in `src/frontend/audio_out.c:6, 114`. GL is GLES2 entry points only. The EGL context is the app's, not the core's (no `eglCreate*` in the tree), and `src/frontend/video_out_gl.c` draws into whatever context is current.
- A POSIX file resolver exists but is built by nothing: `src/platform/posix/files_posix.c` (`SEEDLESS_ROOT`, strips the `SeedlessDS/` prefix).
- Logical data folders: `src/core/data_paths.h` (`SeedlessDS` system dir: `nds_bios_arm7.bin`, `nds_bios_arm9.bin`, `seedless.cfg`; `User` save dir). Saves are `<save_dir>/backup/<rom>.dsv` or `.sav` (`src/cart/cart.c:466-470`); states `<save_dir>/savestates/<rom>_<slot>.dss` (`src/core/state.c:2516-2535`); `nds_api_rom.c:198-200` passes `SeedlessDS` and `User`, which the platform resolves.
- Third-party sources are downloaded by CMake at configure time (`third_party/CMakeLists.txt`: libarchive 3.8.9, unarr 1.1.1, LZMA SDK 9.20, each with a SHA-256); Lua 5.3.0 is a git submodule. The PGO profile is clang's (`pgo/android-arm64-clang14.profdata`).
- `refactor/shared-architecture` (339f818, read with `git show FETCH_HEAD`) starts the seam: a `SEEDLESS_PLATFORM` cache variable in `src/CMakeLists.txt` (only `android`; any other value is a `FATAL_ERROR`), `audio.h` moved from `platform/android/` to `platform/`, and `docs/blob-symbol-audit.md`: 133 bound symbols, 91 system, 36 GLES2, 4 internal shims, 2 Android-only (`__android_log_print`, `slCreateEngine`), "the checklist for closing the platform seam".

Android's SeedlessDS files (the parity target): system folder `files/SeedlessDS/system` (`BIOS.md:1120`); key map `shared_prefs/keymap.xml` (`_KeyMapVer` 2, `k_0..k_11`, shortcuts `s_1..s_8`, Android key codes); settings `shared_prefs/seedless_config.xml`; saves and states beside each game by default (`_SaveLocation` 0), in the app folder's `user/` (1), or side by side in a picked folder (2) (`nano/NanoAppFiles.h:119-128`, `README.md:1366-1370`).

## Goal

SeedlessDS runs DS games on the RG ARC-D and ARC-S as the `nds` default, started, bound, laid out, mapped and given BIOS by the same shared Nano code as on Android, with the same settings files and keys, and with saves and states that move between an Android and a Linux device on the same card.

## Scope

- The core's Linux platform layer, in the owner's fork (continuing `refactor/shared-architecture`).
- A Linux SDL2 frontend, `seedlessds`, on Thimsy's SDL2 (KMSDRM, GLES2), with SDL audio, input from thimsy-padd's pads and keys, the touchscreen where there is one.
- The frontend reads SeedlessDS 1.0.1's own settings files (SharedPreferences XML, same keys) from a Linux folder, so Nano's existing writers and readers work by changing paths only.
- Saves and states in Android's places and names; BIOS through the existing `SLOT_SEEDLESSDS` rows.
- `mods/emulators/seedlessds.json` (the `nds` default), removing plan item 3's interim `melondsds` default from `retroarch.json`.
- `mods/hotkeys/linux/seedlessds.json`; Linux paths for the Button Map reader, the DS layout writer and the trigger pins.
- The Buildroot package and features fragment; licensing and the source offer.
- Docs: CU-CORES-10 superseded, PA-212 and Q-14 updated.

## Not in scope

- Quick Resume for SeedlessDS: Android's Quick Resume covers RetroArch games only (`qr_rom`, `qr_core`; plan item 7's evidence), so Linux matches by not having it.
- SeedlessDS's own in-app menus (settings screens, cheat browser, local multiplayer and Wi-Fi Direct, RetroAchievements, key map editor, layout editor): see Open questions.
- SeedlessDS's game library (`rom_library.xml`, Nano's romseed writer): the Linux frontend has no library screen; Nano is the library, as #119's YabaSanshiro 2 frontend has it.
- Dual Screen: Android holds SeedlessDS on one display (`persist.gammaos.ds.seedless_dual`, off, `README.md:620-622`); the ARC has one panel.
- Keep Emulator Files on microSD for SeedlessDS's `user` folder: `/storage` is already the data partition on Linux.
- Saturn and YabaSanshiro 2: #119.

## Proposed fix

### 1. Where the code lives (recommendation; Open question 1)

- **Core platform layer: the SeedlessDS-Core fork.** `src/platform/linux/` (files, audio, log, crash handler, memory) beside `android/`, selected by `SEEDLESS_PLATFORM=linux` in the fork's switch. It is generic POSIX code with no Thimsy contract, the CMake switch refuses an unknown platform, and the blob audit already lists the work.
- **Frontend: thimsy-os, `tools/seedlessds/linux/`,** as #119's `tools/yabasanshiro2/linux/`. It binds to Thimsy's contracts (Thimsy SDL2, padd's devices, Nano's settings files and paths, the plane hook's keyboard calls) that change with Nano in this repo. GPL-3.0-or-later headers on its files (it links the core); the folder's licence line goes in `ATTRIBUTION.md`.

### 2. Core changes (fork, `SEEDLESS_PLATFORM=linux`)

- `__android_log_print` in shared code goes through the platform `log` callback (Linux: stderr, which the session's launch log keeps). `crash_report.c` is Android-only (SAF); Linux writes a short report to stderr.
- `audio_out.c` opens audio through `nds_platform_audio_t.open` instead of `slCreateEngine`; Android keeps OpenSL ES behind the same callback. Mic: `mic_open` / `mic_read` (Linux: an SDL capture device when one exists, else the core's blow sample, `mic_default_sample.c`).
- `src/platform/linux/files.c` grows from `posix/files_posix.c`: the system dir and the save dir are set by the frontend (`files.resolve`), not by an environment variable.
- A top-level `CMakeLists.txt` (or `cmake/seedlessds-core.cmake`) that defines `recon_fn` as a static library with `src/` and `third_party/`, and lets the caller point `SEEDLESS_THIRD_PARTY_DIR` at pre-downloaded tarballs (Buildroot builds offline).
- Builds with GCC 14 (the image toolchain, `common.fragment:23-32`); the clang PGO profile is not used. A Linux build target in the fork's checks.

### 3. The frontend (`/usr/bin/seedlessds <game>`)

- **Video.** SDL2 window on KMSDRM with a GLES2 context (`SDL_GL_*`); the core draws its screen textures (`nds_render_frame`, `nds_draw_screen`) into rects the frontend computes; `SDL_GL_SwapWindow` each frame. Rotation is Thimsy SDL's (definition `rotation.mode: sdl`), as DraStic's. The call order follows SeedlessDS 1.0.1's JNI bridge (in the app's GPL source at tag 1.0.1), the reference for every `nds_*` sequence.
- **Settings.** Folder `$HOME/.config/seedlessds` (HOME=/storage): `system/` (BIOS, firmware, `seedless.cfg`), `user/` (app-folder saves), `shared_prefs/` (`keymap.xml`, `seedless_config.xml`, `profiles.xml`, `ctrl_layout.xml`, `pg_*.xml`). A small SharedPreferences XML reader; the frontend writes none of these files. Each preference maps to the same core config bits as the app's `SharedPreferences` code (read from SeedlessDS 1.0.1's source), with the app's defaults when a key is missing. Profiles (`profiles.xml _current`) select the file name as `NanoDsLayout.cpp:1238-1255` computes it.
- **Screen layout.** The app's layout 0 (two side-by-side halves, aspect-fit: `seedlessBase`, `NanoDsLayout.cpp:1162-1168`), moved and scaled by `ctrl_layout.xml`'s `top_*`/`bot_*` nudges (`seedlessXform`, `:1170-1173`), plus `_SingleScreen`, `_SingleScreenBottom`, `_ScreenSwap`, `_DsKeepRatio`, `_DsSameSize`, `_IntegerScale`. That is exactly the set Nano writes (`seedlessConfig`, `seedlessCtrl`, `:1183-1209`), so Nano's layouts (Auto: stacked on the ARC's 4:3) come out as on Android. `_CurrentFx=sharp_bilinear` loads the app's sharp-bilinear recipe through `nds_fx_load`; the package installs that recipe file from the app's source at 1.0.1.
- **Input.** Pads through `SDL_GameController` on Thimsy Gamepad; each control is translated to the Android key code Android's `Generic.kl` gives the same evdev code (BTN_SOUTH to BUTTON_A 96, and so on), so `keymap.xml`'s `k_0..k_11` (defaults `{19,20,21,22,96,97,99,100,102,103,108,109}`, `NanoButtonMapReaders.cpp:2682`) mean the same buttons on both builds. The stick and hat drive the D-pad, and L2/R2 press L/R while `_AnalogTriggers` is on, as the reader models (`:2692-2703`), with the app's trigger threshold. Keyboard keys from "Thimsy Keys" map the same way (F2 132, F4 134, F6 136), which is what `s_2` (Quick Save), `s_3` (Quick Load) and `s_1` (Fast Forward, toggle) hold. A key on two entries goes to the first, as the app does. Touch: the touchscreen (ARC-D; `devices/anbernic-rg-arc-d.json` `touch.present`) maps into the bottom screen's rect; the ARC-S has none and gets whatever pointer SeedlessDS 1.0.1 offers without a touchscreen, if any, and nothing else.
- **States, saves.** Quick save/load use the app's quick slot number, so `.dss` files cross over. On SIGTERM (SDL_QUIT) the frontend stops the core and waits for the backup writer before exiting.
- **Save places (`files.resolve`).** `_SaveLocation` 0 (default): the core's `User/backup/<rom>.dsv` and `User/savestates/<rom>_<n>.dss` resolve beside the game file, under the same names the app writes there; 1: `~/.config/seedlessds/user/backup/` and `savestates/` (the app folder's layout, `kSeedlessUserDir`); 2: side by side in `_SaveFolder` read as a plain path. The exact names beside the game are checked against files written by SeedlessDS 1.0.1 on Android before merge (device check 6).
- **Keyboard text** (cheat names, firmware nickname): none in v1, as there is no in-app menu.

### 4. Nano and data changes

- `mods/emulators/seedlessds.json`: kind `standalone`, `packages: ["com.seedlessds.app"]` (so `systems.json`'s launch package, the BIOS slot, the hotkey profile and `emulatorForPackage` find it), `systems: ["nds"]`, `defaults: [{"system": "nds"}]`, `extensions: [".nds", ".zip"]` (as `drastic.json`; more archive types only once checked against what the app opens), `config: {"home": "/storage/.config/seedlessds", "main": "/storage/.config/seedlessds/shared_prefs/seedless_config.xml"}`, `bios: [{"slot": "seedlessds", "dir": "{home}/system"}]`, and one `launch.linux` entry: argv `["/usr/bin/seedlessds", "{file.path}"]`, env `HOME=/storage`, `hook: linked` (built against thimsy-sdl2, which links libthimsy-plane, `thimsy-sdl2.mk:53, 68`; CU-SHADER-PKG-3 adds no preload copy for a linked hook), `display: kms`, `sdl: true`, `rotation: {mode: sdl}`, `first_frame_timeout_s: 20`, `close: {step: sigterm, grace_ms: 5000}`, `exit_key: hotkey+start`.
- `retroarch.json`: remove plan item 3's `{"system": "nds", "core": "melondsds"}`; melonDS DS stays a pick.
- Schema: `seedlessds` joins the BIOS `slot` enum (`emulator-def.schema.json:54`).
- `mods/hotkeys/linux/seedlessds.json`: `definitions: ["seedlessds"]` and `provision` with the shared rules' values on `/storage/.config/seedlessds/shared_prefs/keymap.xml` and `seedless_config.xml` (same `xml_prefs` format, `template`, `unique: ["s_", "k_"]`, `ifUnset` values as `mods/hotkeys/seedlessds.json`). The shared actions (F2, F4, F6 toggle, exit) apply unchanged; no `menu` action (Nano's menu reaches the game through the linked hook).
- One path seam for SeedlessDS's data folder, so the shared code stops hard-coding `/data/data/com.seedlessds.app`: `nanoseam::seedlessDataDir()` (firmware: `/data/data/com.seedlessds.app`; Linux: the definition's `config.home`). Users: `appdef::kSeedlessPrefs`/`kSeedlessUserDir` callers, `readSeedlessDs` (through a new `ReaderPaths::seedlessData`, set in `ButtonMapPaths.cpp`'s `pathsFor`), `NanoHotkeys.cpp:279-280`, the DS layout parameters (`p.seedlessData`), and `NanoBiosWorker.cpp`'s `kSeedlessSys` (Linux: the definition's `bios` dir, as other slots).
- DS layouts on Linux: a Linux `DsLayoutApply` seam fills `NanoDsLayout`'s parameters (screen size from the display, `seedlessData`, `seedlessVersion` from `/usr/share/seedlessds/prefs-version`, which the package writes as `111`, the app's 1.0.1 versionCode that the frontend's settings model matches, `kSeedlessVersionCode`, `NanoDsLayout.h:59`) and runs before a launch of this definition. Trigger pins run with the Linux key map path. Both are gated today by `Host::androidSteps` (CU-SYNC54-16); this PR adds the Linux host for SeedlessDS only.
- Key codes on Linux: CU-SYNC54-16 says Linux binds are "regenerated per platform at package time, never copied from Android keycodes". SeedlessDS on Linux is the exception by design: the frontend defines its key map in Android key codes so the files, the rules and the reader stay one. A DECISIONS entry records this.

### 5. Package

- `linux/package/seedlessds/` (cmake-package): the core from `github.com/KristopherTadlock/seedlessds-core` at a pinned commit (`SEEDLESSDS_SITE_METHOD = git`, `SEEDLESSDS_GIT_SUBMODULES = YES` for Lua), libarchive, unarr and the LZMA SDK as `SEEDLESSDS_EXTRA_DOWNLOADS` (URLs and SHA-256 from `third_party/CMakeLists.txt`) handed to `SEEDLESS_THIRD_PARTY_DIR`, and the frontend from `linux/build.sh`'s archive of `tools/seedlessds` (`file://` extra download, the `yabasanshiro2.mk` pattern on #119), so `legal-info` keeps every source. Dependencies: thimsy-sdl2, libegl, libgles, zlib. Installs `/usr/bin/seedlessds`, `/usr/share/seedlessds/` (fx recipe, `prefs-version`).
- `features/seedlessds.fragment` selects it in every tier (CU-REG-BUILD); devices that cannot run it are hidden by the definition, not left out (OA-22).
- Licence: `GPL-3.0-or-later (SeedlessDS-Core, Thimsy's frontend), MIT (Lua), BSD-2-Clause and others (libarchive), LGPL-3.0 (unarr), public domain (LZMA SDK)`, with `third_party/LICENSES.md`. The source offer is the release's published `legal-info` (DECISIONS, the public-alpha decision near line 116); `LICENSING.md` asks for "the app's build integration", which here is the frontend tarball and the recipe. The core's DraStic-derived code ships on the same basis as Android's (`README.md:515-516`: "its author allows its free distribution").

## Dependencies

- Plan item 3 (light profile emulators): adds the interim `melondsds` default this PR removes, and removes DraStic. Merge after it.
- SYNC54, #110-#113: brings `NanoDsLayout`, `NanoTriggerPins` and the `xml_prefs` provisioning users. Merge after it.
- #119 (YabaSanshiro 2 on Linux): the frontend-in-tools pattern and the `file://` tarball recipe; both touch the schema's slot enum (merge order only).
- Plan item 11 (Button Map for standalones): same `ReaderPaths` area; no overlap in readers.
- Plan item 6 (hide rows with no backend): the DraStic folder rows stay hidden; SeedlessDS adds none.

## Risks

- The reconstructed core has only been built with the NDK's clang for Android; GCC 14 and glibc may break inline assembly, `__asm__` symbol aliases or `memalign`/`optarg` use (the audit's caveats). Mitigation: a Linux CI build in the fork before the package lands; Buildroot's host clang as a fallback.
- Without PGO the core may be slower than on Android. Device check 3 measures frame rate against melonDS DS (plan item 3's baseline).
- The frontend re-implements the app's preference model from its Java source; a key read differently gives a different picture or binding than Android. Host tests pin each key Nano writes.
- JIT on Linux needs `mmap` with `PROT_EXEC`; nothing in the image forbids it, but it is checked on the device.
- Audio under the plane hook's pause gate drains (overlay.md 2A.5, check Z8), as for the other SDL standalones.

## Testing

### Host

- Fork: a cross build of `recon_fn` with `SEEDLESS_PLATFORM=linux` (aarch64, GCC 14); Android's build unchanged with the default.
- `tools/seedlessds/linux/tests/` (new, `tests/run.sh cxx`): layout rects equal `seedlessBase`/`seedlessXform` for Nano's written values at 640x480 and 1920x1080; `_SingleScreen`/`_ScreenSwap`; the key translation table equals Generic.kl for every Thimsy Gamepad code; prefs parsing (int, float, boolean, string, missing file); save path resolution for `_SaveLocation` 0, 1, 2.
- `nano/platform/linux/tests/emulators_test.cpp`: `nds` default is `com.seedlessds.app` when installed; no `nds` default when it is not (plan item 3's install-aware rule).
- `nano/platform/linux/tests/launcher_test.cpp`: `SeedlessdsLaunchPlan` (argv, env, linked hook, close).
- `nano/platform/linux/tests/buttonmappaths_test.cpp` and `nano/test/unit/NanoButtonMapReaders_test.cpp`: the reader reads a fixture under a Linux data dir.
- `NanoDsLayout_test.cpp` (SYNC54): Linux parameters write into `/storage/.config/seedlessds/shared_prefs`; version mismatch leaves it alone.
- `linux/tests/test_emulator_defs.py`, `test_hotkey_profiles.py` (Linux provision paths), `test_defconfig.py` (`BR2_PACKAGE_SEEDLESSDS` in every tier), `test_packages.py` and `lint_packages.py` (pins pending, licence fields).

### Device (RG ARC-D / ARC-S)

1. Fresh card: the DS pack-in starts in SeedlessDS from the home (no fallback line in `nano.log`).
2. Stacked layout fills the 640x480 screen as Auto; Screen Layout Side by Side and Swap Top and Bottom in Nano apply at the next start.
3. Frame rate in two 3D games on ARC-S and ARC-D, compared with melonDS DS.
4. Function + R1 saves, + L1 loads, F6 toggles fast forward; L2/R2 press L/R.
5. ARC-D: touch hits the bottom screen where the finger is, with and without swap.
6. Saves and states made on an Android device's card load on Linux and the reverse; the file names beside the game match.
7. Install Your Own BIOS Files puts `nds_bios_arm7.bin`, `nds_bios_arm9.bin`, `nds_firmware.bin` in `/storage/.config/seedlessds/system`; a game boots with and without them.
8. Quick Menu over the game: pauses, Close Game saves backup memory (the `.dsv` changes).
9. Button Map over the game shows SeedlessDS's bindings.

## Acceptance criteria

- [ ] The fork builds `SEEDLESS_PLATFORM=linux` with no Android symbol; Android's build is unchanged.
- [ ] `tools/seedlessds/linux` and `linux/package/seedlessds` exist; every source is a pinned download kept by `legal-info`.
- [ ] `seedlessds.json` is the only `nds` default; `retroarch.json` has no `melondsds` default.
- [ ] The Linux hotkey profile, reader paths, DS layout and trigger pins use `/storage/.config/seedlessds`; no `/data/data/com.seedlessds.app` literal is read on Linux.
- [ ] DECISIONS supersedes CU-CORES-10 with CU-SEEDLESS-LINUX entries (location, key codes, save places); PA-212 and Q-14 updated.
- [ ] Host suites pass (`tests/run.sh cxx`, `tests/run.sh linux`); device checks 1 to 9 pass.

## Success criteria

- DS games start on both ARC models in SeedlessDS, at full speed in the common 2D and 3D titles, with Nano's layout, hotkeys and Button Map as on Android.
- A card moved between an Android device and a Linux device keeps the DS saves and states.
- The Linux image ships no DS emulator without a redistribution grant.

## Open questions

1. **Where the frontend lives.** Options: (a) frontend in thimsy-os `tools/seedlessds/linux`, platform layer in the fork; (b) both in the fork (a `linux/` frontend there, thimsy-os only packages it); (c) both in thimsy-os, carrying the core's platform patches. Default: (a). Recommendation: (a), as #119 did, because the frontend follows Nano's contracts and changes with them, while the platform layer is generic and the fork's CMake switch expects it in-tree.
2. **SeedlessDS's own menus.** Android users reach the app's own screens (settings beyond Nano's rows, cheats, local multiplayer, RetroAchievements, key map and layout editors); a Linux frontend has none. Options: (a) none in v1, settings come from Nano's rows and the files' defaults; (b) a small in-game menu later (cheats first); (c) port the app's screens. Default: (a). Recommendation: (a) now, (b) as a follow-up item once the frontend is on devices.
