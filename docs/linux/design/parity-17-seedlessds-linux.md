# Linux: SeedlessDS as the DS emulator
> Design only. Part of the Linux parity plan of 2026-12-20 (plan item 17 of 21). No code in this PR yet.

> **Owner decisions, 2026-12-20.** Light profile only, and SeedlessDS is the Nintendo DS default on Linux. DraStic leaves the images (plan item 3) and melonDS DS is the interim default until this item lands. Round 2 (#138): all SeedlessDS Linux code (the core's platform layer and the frontend) lives in the owner's fork, and thimsy-os only packages the build; SeedlessDS's own app screens are ported too, as plan item 21. This item replaces CU-CORES-10, which called SeedlessDS "platform-impossible".

## Problem

On Android (nano-144), SeedlessDS 1.0.1 is installed as an app (`mods/added-apps.txt:43-45`, package `com.seedlessds.app`). Nano starts each DS game in it by its path, the universal hotkeys bind its quick save, quick load and fast forward (`HOTKEYS.md:261`), Nano writes its screen layout before each start (`README.md:525-626`), the BIOS installer gives it the DS BIOS and firmware (`BIOS.md:678-688`, optional), and the Button Map reads its key map. On Linux there is no SeedlessDS: the DS default is DraStic's closed binary today, which plan item 3 removes, and melonDS DS (a libretro core) is the stop-gap.

Evidence on linux-next 6355ac24:

- `docs/linux/DECISIONS.md:2655` (CU-CORES-10): "SeedlessDS and WatermelonDS are platform-impossible. They are Android apps with no Linux build." `docs/linux/PARITY.md:228` (PA-212) and `docs/linux/FEATURE-GAPS.md:172` (Q-14) repeat it. This is no longer true for SeedlessDS: its core is a separate C library with a platform seam.
- `mods/emulators/drastic.json` is the `nds` default; plan item 3 removes it and adds `{"system": "nds", "core": "melondsds"}` to `retroarch.json`.
- Shared Nano code knows SeedlessDS by its Android paths only: `readSeedlessDs` (`nano/NanoButtonMapReaders.cpp:2672-2706`) reads `/data/data/com.seedlessds.app/shared_prefs/keymap.xml`; `appdef::kSeedlessPrefs` and `kSeedlessUserDir` (`nano/NanoAppFiles.h:46-47`); `kSeedlessSys` (`nano/NanoBiosWorker.cpp:66-67`); the BIOS catalog's `SLOT_SEEDLESSDS` rows (`nano/NanoBiosCatalog.cpp:214-216, 287-289, 870`). The emulator schema's BIOS `slot` enum has no `seedlessds` (`linux/schema/emulator-def.schema.json:54`).
- SYNC54 (wt-sync54, #110-#113) brings the DS layout writer and trigger pins for SeedlessDS, again on Android paths: `NanoDsLayout.cpp:1760-1798` (writes `seedless_config.xml` and `ctrl_layout.xml` under `p.seedlessData + "/shared_prefs"`, default `/data/data/com.seedlessds.app`, `NanoDsLayout.h:364`), `NanoHotkeys.cpp:279-280`, `NanoTriggerPins.cpp:625, 763`. CU-SYNC54-16 records that this wave "stays inert on Linux". The writer acts only on SeedlessDS 1.0.1: `kSeedlessVersionCode = 111`, and "1.0.4 (115) changed its layout system (Q11), so another version is left alone" (`NanoDsLayout.h:57-59`; the owner's Q11, "Stay on SeedlessDS 1.0.1", `OWNER_DECISIONS_45.md:2231`).

The owner's two forks (read-only clones):

- **SeedlessDS-Core**, `KristopherTadlock/seedlessds-core` (`/home/claude/kristophertadlock/seedlessds-core`, branch `mainSub` at e5cd9c1; GPL-3.0-or-later). A public C API (`include/seedlessds/nds.h`, `platform.h`, `multiplayer.h`). Only an Android integration: `src/CMakeLists.txt:23-24` includes `platform/android/CMakeLists.txt`; there is no top-level `CMakeLists.txt`. Its `README.md`: "The SeedlessDS application owns the Android JNI layer and build configuration ... This repository is not a standalone Android app or a released Linux frontend."
- **SeedlessDS**, the app, `KristopherTadlock/SeedlessDS` (`/home/claude/kristophertadlock/seedlessds`, 437c7f8). It holds the Android app (`app/`), the JNI bridge (`app/src/main/cpp/jni/core_*.c`), the RetroAchievements client (`app/src/main/cpp/ra_client.c`, rcheevos as a submodule), the assets the core needs (`app/src/main/assets`: `game_database.xml`, `LC_default.dat`, the replacement BIOS files, `shaders/*.dfx`, `usrcheat.dat`), and the core as the `core` submodule at the same commit e5cd9c1, but with the URL of SapphireRhodonite's core (`.gitmodules`). Its version is 1.0.4, versionCode 115 (`app/build.gradle.kts:22-23`). Its `README.md` Roadmap: "A Linux frontend remains a future direction; there is no released Linux application in this repository."
- Android-only symbols in the core's shared code: `__android_log_print` in `src/gpu/gpu3d/gpu3d.c:311`, `src/frontend/archive/archive.c:9, 2248` and `src/platform/crash_report.c`; `slCreateEngine` and `#include "platform/android/audio.h"` in `src/frontend/audio_out.c:6, 114`. GL is GLES2 entry points only; the EGL context is the app's (no `eglCreate*` in the tree). A POSIX file resolver exists but nothing builds it: `src/platform/posix/files_posix.c`. Third-party sources are downloaded at configure time (`third_party/CMakeLists.txt`: libarchive 3.8.9, unarr 1.1.1, LZMA SDK 9.20, each with a SHA-256); Lua 5.3.0 is a submodule. The PGO profile is clang's (`pgo/android-arm64-clang14.profdata`).
- `refactor/shared-architecture` (339f818) starts the seam: a `SEEDLESS_PLATFORM` cache variable (only `android`; any other value is a `FATAL_ERROR`), `audio.h` moved to `platform/`, and `docs/blob-symbol-audit.md`: 2 Android-only symbols left (`__android_log_print`, `slCreateEngine`), "the checklist for closing the platform seam".

Android's SeedlessDS files (the parity target): system folder `files/SeedlessDS/system` (`BIOS.md:1120`); key map `shared_prefs/keymap.xml` (`_KeyMapVer` 2, `k_0..k_11`, shortcuts `s_1..s_8`, Android key codes); settings `shared_prefs/seedless_config.xml`; saves and states beside each game by default (`_SaveLocation` 0), in the app folder's `user/` (1), or in a picked folder (2) (`nano/NanoAppFiles.h:119-128`, `README.md:1366-1370`).

## Goal

SeedlessDS runs DS games on the RG ARC-D and ARC-S as the `nds` default, started, bound, laid out, mapped and given BIOS by the same shared Nano code as on Android, with SeedlessDS 1.0.1's settings files and keys, and with saves and states that move between an Android and a Linux device on the same card. All SeedlessDS code is in the owner's forks; thimsy-os carries only the package and Nano's data and path seams.

## Scope

- The core's Linux platform layer, in SeedlessDS-Core (continuing `refactor/shared-architecture`).
- A Linux SDL2 frontend that plays games, in the SeedlessDS app fork: video, audio, pad and touch input, saves and states, reading 1.0.1's settings files.
- thimsy-os: the Buildroot package (pinned fork commit), `mods/emulators/seedlessds.json` (the `nds` default, replacing plan item 3's interim `melondsds` default), `mods/hotkeys/linux/seedlessds.json`, the SeedlessDS data path seam (Button Map reader, DS layout writer, trigger pins, hotkey provisioning) and the BIOS slot.
- Docs: CU-CORES-10 superseded, PA-212 and Q-14 updated.

## Not in scope

- SeedlessDS's own app screens (game menu, settings, cheats, local multiplayer, RetroAchievements, key map and layout editors): plan item 21, which builds on this item's frontend. Here the frontend has no menu and writes no settings file.
- Quick Resume for SeedlessDS: Android's Quick Resume covers RetroArch games only (plan item 7's evidence), so Linux matches by not having it.
- SeedlessDS's game library (`rom_library.xml`): Nano is the library, as with #119's YabaSanshiro 2.
- Dual Screen: Android holds SeedlessDS on one display (`persist.gammaos.ds.seedless_dual`, off, `README.md:620-622`).
- Following SeedlessDS 1.0.4's layout system: Android stays on 1.0.1 (Q11), and Linux matches.
- Saturn and YabaSanshiro 2: #119.

## Proposed fix

### 1. Where the code lives

- **Core platform layer: SeedlessDS-Core** (`KristopherTadlock/seedlessds-core`), `src/platform/linux/` beside `android/`, selected by `SEEDLESS_PLATFORM=linux`. Generic POSIX code with no Thimsy contract.
- **Frontend: the SeedlessDS app fork** (`KristopherTadlock/SeedlessDS`), a new top-level `linux/` folder beside `app/`, with its own `linux/CMakeLists.txt` that adds `core/src` and `core/third_party` as the app's `app/src/main/cpp/CMakeLists.txt:35-41` does. The app fork's `core` submodule is pointed at `KristopherTadlock/seedlessds-core` at the commit that carries the Linux platform layer. Reasons: the core's README says the app owns the integration and the core is not a frontend; the app's README names a Linux frontend as the app's future direction; the frontend needs the app's assets and C helpers (replacement BIOS, `game_database.xml`, `LC_default.dat`, the `.dfx` filters, and for item 21 `usrcheat.dat`, `ra_client.c` and rcheevos), which would otherwise be copied; and the screens of item 21 follow the app's own settings model (`DsSettings.kt`, `KeyMap.kt`, `ControlLayout.kt`), so a key change and its Linux side meet in one review. See Open question 1.
- **thimsy-os** keeps no SeedlessDS source: no `tools/seedlessds/`, unlike #119's `tools/yabasanshiro2/linux/`.

### 2. Core changes (SeedlessDS-Core, `SEEDLESS_PLATFORM=linux`)

- `__android_log_print` in shared code goes through the platform `log` callback (Linux: stderr, which the session's launch log keeps). `crash_report.c` stays Android-only; Linux writes a short report to stderr.
- `audio_out.c` opens audio through `nds_platform_audio_t.open` instead of `slCreateEngine`; Android keeps OpenSL ES behind the same callback. Mic: `mic_open` / `mic_read` (Linux: an SDL capture device when one exists, else the core's blow sample, `mic_default_sample.c`).
- `src/platform/linux/files.c` grows from `posix/files_posix.c`; the frontend sets the system and save folders (`files.resolve`), not an environment variable.
- A CMake entry (`cmake/seedlessds-core.cmake`) that defines `recon_fn` as a static library and lets the caller point `SEEDLESS_THIRD_PARTY_DIR` at pre-downloaded tarballs (Buildroot builds offline). The Android build keeps including `src/CMakeLists.txt` unchanged.
- Builds with GCC 14 (the image toolchain, `common.fragment:23-32`); the clang PGO profile is not used. A Linux build job in the fork's checks.

### 3. The frontend (`linux/` in the app fork, `/usr/bin/seedlessds <game>`)

- **Video.** SDL2 window on KMSDRM with a GLES2 context; the core draws its screen textures into rects the frontend computes; `SDL_GL_SwapWindow` each frame. Rotation is Thimsy SDL's (definition `rotation.mode: sdl`). The call order follows SeedlessDS 1.0.1's JNI bridge (the app fork's `jni/core_frame.c`, `core_surface.c`, `core_system.c`, checked against tag 1.0.1).
- **Assets.** Installed to `/usr/share/seedlessds/` and copied into the system folder on first start as the app's `EmuAssets.ensureInstalled` does (`game_database.xml`, `config/LC_default.dat`, `system/nds_bios_*_replacement.bin`, `shaders/`), so a game boots without the user's BIOS, as on Android.
- **Settings.** Folder `$HOME/.config/seedlessds` (HOME=/storage): `system/`, `user/`, `shared_prefs/` (`keymap.xml`, `seedless_config.xml`, `profiles.xml`, `ctrl_layout.xml`, `pg_*.xml`). A small SharedPreferences XML reader. Each preference maps to the same core config bits as 1.0.1's `DsSettings` code, with 1.0.1's defaults when a key is missing; profiles select the file name as `NanoDsLayout.cpp:1238-1255` computes it. The settings model is 1.0.1's (versionCode 111), not the fork's 1.0.4, so Nano's writer and readers apply unchanged. `/usr/share/seedlessds/prefs-version` holds `111`.
- **Screen layout.** 1.0.1's layout 0 (`seedlessBase`, `NanoDsLayout.cpp:1162-1168`), moved by `ctrl_layout.xml`'s `top_*`/`bot_*` nudges (`seedlessXform`, `:1170-1173`), plus `_SingleScreen`, `_SingleScreenBottom`, `_ScreenSwap`, `_DsKeepRatio`, `_DsSameSize`, `_IntegerScale`: exactly what Nano writes (`seedlessConfig`, `seedlessCtrl`, `:1183-1209`). `_CurrentFx=sharp_bilinear` loads the app's sharp-bilinear filter through `nds_fx_load`.
- **Input.** Pads through `SDL_GameController` on Thimsy Gamepad; each control becomes the Android key code that Android's `Generic.kl` gives the same evdev code (BTN_SOUTH to BUTTON_A 96, and so on), so `keymap.xml`'s `k_0..k_11` (defaults `{19,20,21,22,96,97,99,100,102,103,108,109}`, `NanoButtonMapReaders.cpp:2682`) mean the same buttons on both builds. Stick and hat drive the D-pad; L2/R2 press L/R while `_AnalogTriggers` is on (`:2692-2703`). Thimsy Keys map the same way (F2 132, F4 134, F6 136), which is what `s_2`, `s_3` and `s_1` hold. Touch (ARC-D, `touch.present`) maps into the bottom screen's rect; the ARC-S has none.
- **States, saves.** Quick save and load use the app's quick slot, so `.dss` files cross over. On SIGTERM the frontend stops the core and waits for the backup writer. `_SaveLocation` 0 resolves beside the game file under the names 1.0.1 writes there; 1 uses `~/.config/seedlessds/user/`; 2 uses `_SaveFolder` as a plain path.
- **A menu hook for item 21.** The frontend's main loop has one seam, `ui_open()`/`ui_frame()`, empty in this item, so item 21 adds its screens without touching the game loop.

### 4. thimsy-os changes

- `mods/emulators/seedlessds.json`: kind `standalone`, `packages: ["com.seedlessds.app"]`, `systems: ["nds"]`, `defaults: [{"system": "nds"}]`, `extensions: [".nds", ".zip"]`, `config: {"home": "/storage/.config/seedlessds", "main": "/storage/.config/seedlessds/shared_prefs/seedless_config.xml"}`, `bios: [{"slot": "seedlessds", "dir": "{home}/system"}]`, one `launch.linux` entry: argv `["/usr/bin/seedlessds", "{file.path}"]`, env `HOME=/storage`, `hook: linked` (built against thimsy-sdl2, which links libthimsy-plane, `thimsy-sdl2.mk:53, 68`), `display: kms`, `sdl: true`, `rotation: {mode: sdl}`, `first_frame_timeout_s: 20`, `close: {step: sigterm, grace_ms: 5000}`, `exit_key: hotkey+start`.
- `retroarch.json`: remove plan item 3's `{"system": "nds", "core": "melondsds"}`; melonDS DS stays a pick.
- Schema: `seedlessds` joins the BIOS `slot` enum (`emulator-def.schema.json:54`); the BIOS worker's Linux path for the slot is the definition's `bios` dir.
- `mods/hotkeys/linux/seedlessds.json`: `definitions: ["seedlessds"]`, and `provision` with the shared rules' values on `/storage/.config/seedlessds/shared_prefs/keymap.xml` and `seedless_config.xml` (same `xml_prefs` format, `template`, `unique: ["s_", "k_"]`, `ifUnset` values as `mods/hotkeys/seedlessds.json`). No `menu` action here (item 21 adds it).
- The path seam: `nanoseam::seedlessDataDir()` (firmware: `/data/data/com.seedlessds.app`; Linux: the definition's `config.home`). Users: `appdef::kSeedlessPrefs`/`kSeedlessUserDir` callers, `readSeedlessDs` (through a new `ReaderPaths::seedlessData`, set in `ButtonMapPaths.cpp`'s `pathsFor`), `NanoHotkeys.cpp:279-280`, the DS layout parameters (`p.seedlessData`), and `NanoBiosWorker.cpp`'s `kSeedlessSys`. A Linux `DsLayoutApply` seam fills `NanoDsLayout`'s parameters (screen size, `seedlessData`, `seedlessVersion` from `/usr/share/seedlessds/prefs-version`) before a launch of this definition; trigger pins run with the Linux key map path. This adds the Linux host for SeedlessDS only to what `Host::androidSteps` gates today (CU-SYNC54-16).
- Key codes: CU-SYNC54-16 says Linux binds are "regenerated per platform at package time, never copied from Android keycodes". SeedlessDS is the exception by design: its key map is in Android key codes on both builds so the files, the rules and the reader stay one. A DECISIONS entry records this.

### 5. Package

- `linux/package/seedlessds/` (cmake-package): `KristopherTadlock/SeedlessDS` at a pinned commit (`SEEDLESSDS_SITE_METHOD = git`, `SEEDLESSDS_GIT_SUBMODULES = YES`, which fetches the core fork and its Lua), with libarchive, unarr and the LZMA SDK as `SEEDLESSDS_EXTRA_DOWNLOADS` (URLs and SHA-256 from the core's `third_party/CMakeLists.txt`) handed to `SEEDLESS_THIRD_PARTY_DIR`. `SEEDLESSDS_SUBDIR = linux`. Dependencies: thimsy-sdl2, libegl, libgles, zlib. Installs `/usr/bin/seedlessds` and `/usr/share/seedlessds/`.
- `features/seedlessds.fragment` selects it in every tier (CU-REG-BUILD); devices that cannot run it are hidden by the definition (OA-22).
- Licence: `GPL-3.0-or-later (SeedlessDS, SeedlessDS-Core), MIT (Lua), BSD-2-Clause and others (libarchive, replacement BIOS), LGPL-3.0 (unarr), public domain (LZMA SDK)`, from the app fork's `LICENSING.md` and `core/third_party/LICENSES.md`. The source offer is the release's `legal-info`, which keeps the pinned git tarball with its submodules. The DraStic-derived code ships on the same basis as Android's (`README.md:515-516`).

## Dependencies

- Plan item 3 (light profile emulators): adds the interim `melondsds` default this PR removes. Merge after it.
- SYNC54, #110-#113: brings `NanoDsLayout`, `NanoTriggerPins` and the `xml_prefs` provisioning users. Merge after it.
- #119 (YabaSanshiro 2 on Linux): both touch the schema's slot enum (merge order only).
- Plan item 11 (Button Map for standalones): same `ReaderPaths` area; no overlap in readers.
- Plan item 6 (hide rows with no backend): the DraStic folder rows stay hidden; SeedlessDS adds none.
- Plan item 21 (SeedlessDS screens): builds on this item's frontend and package; this item lands first.
- The fork work (core platform layer, frontend) merges in the forks before the thimsy-os PR pins its commit.

## Risks

- The core has only been built with the NDK's clang; GCC 14 and glibc may break inline assembly, symbol aliases or `memalign` use (the audit's caveats). Mitigation: a Linux CI build in the fork first; Buildroot's host clang as a fallback.
- Without PGO the core may be slower than on Android. Device check 3 measures it against melonDS DS.
- Two version lines: the fork's app is 1.0.4 while the Linux frontend follows 1.0.1's settings model. A later fork change that moves a 1.0.1 key would break Nano's writer on Linux only. Host tests pin each key Nano writes; `prefs-version` changes only with a matching Nano change.
- Repointing the app fork's `core` submodule changes where Android builds of the fork fetch the core; both URLs hold e5cd9c1 today.
- JIT needs `mmap` with `PROT_EXEC`; checked on the device.
- Audio under the plane hook's pause gate drains (overlay.md 2A.5, check Z8), as for the other SDL standalones.

## Testing

### Host

- SeedlessDS-Core: a cross build of `recon_fn` with `SEEDLESS_PLATFORM=linux` (aarch64, GCC 14); Android's build unchanged.
- App fork, `linux/tests/` (ctest, run by the fork's Linux job): layout rects equal `seedlessBase`/`seedlessXform` for Nano's written values at 640x480 and 1920x1080; `_SingleScreen`/`_ScreenSwap`; the key table equals Generic.kl for every Thimsy Gamepad code; prefs parsing (int, float, boolean, string, missing file); save paths for `_SaveLocation` 0, 1, 2; asset install skips files already there.
- thimsy-os, `tests/run.sh cxx` and `nano`: `nano/platform/linux/tests/emulators_test.cpp` (`nds` default is `com.seedlessds.app` when installed, none when not); `launcher_test.cpp` (argv, env, linked hook, close); `buttonmappaths_test.cpp` and `nano/test/unit/NanoButtonMapReaders_test.cpp` (the reader reads a fixture under a Linux data dir); `NanoDsLayout_test.cpp` (SYNC54: Linux parameters write into `/storage/.config/seedlessds/shared_prefs`; a `prefs-version` other than 111 leaves it alone).
- thimsy-os, `tests/run.sh linux`: `linux/tests/test_emulator_defs.py`, `test_hotkey_profiles.py` (Linux provision paths), `test_defconfig.py` (`BR2_PACKAGE_SEEDLESSDS` in every tier), `test_packages.py` and `linux/tools/lint_packages.py` (git pin with submodules, licence fields).

### Device (RG ARC-D / ARC-S)

1. Fresh card: the DS pack-in starts in SeedlessDS from the home (no fallback line in `nano.log`), with no BIOS installed.
2. Stacked layout fills the 640x480 screen as Auto; Screen Layout Side by Side and Swap Top and Bottom in Nano apply at the next start.
3. Frame rate in two 3D games on ARC-S and ARC-D, compared with melonDS DS.
4. Function + R1 saves, + L1 loads, + R2 toggles fast forward; L2/R2 press L/R.
5. ARC-D: touch hits the bottom screen where the finger is, with and without swap.
6. Saves and states made on an Android device's card load on Linux and the reverse; the file names beside the game match.
7. Install Your Own BIOS Files puts `nds_bios_arm7.bin`, `nds_bios_arm9.bin`, `nds_firmware.bin` in `/storage/.config/seedlessds/system`; a game boots with them.
8. Quick Menu over the game: pauses, Close Game saves backup memory (the `.dsv` changes).
9. Button Map over the game shows SeedlessDS's bindings.

## Acceptance criteria

- [ ] SeedlessDS-Core builds `SEEDLESS_PLATFORM=linux` with no Android symbol; Android's build is unchanged.
- [ ] The app fork has `linux/` and its `core` submodule points at `KristopherTadlock/seedlessds-core`; its Linux job builds and runs `linux/tests`.
- [ ] thimsy-os has `linux/package/seedlessds` pinned to one app fork commit, and no SeedlessDS source; every source is a pinned download kept by `legal-info`.
- [ ] `seedlessds.json` is the only `nds` default; `retroarch.json` has no `melondsds` default.
- [ ] The Linux hotkey profile, reader paths, DS layout and trigger pins use `/storage/.config/seedlessds`; no `/data/data/com.seedlessds.app` literal is read on Linux.
- [ ] DECISIONS supersedes CU-CORES-10 with CU-SEEDLESS-LINUX entries (code location, 1.0.1 settings model, key codes, save places); PA-212 and Q-14 updated.
- [ ] Host suites pass; device checks 1 to 9 pass on both models.

## Success criteria

- DS games start on both ARC models in SeedlessDS, at full speed in the common 2D and 3D titles, with Nano's layout, hotkeys and Button Map as on Android.
- A card moved between an Android device and a Linux device keeps the DS saves and states.
- The Linux image ships no DS emulator without a redistribution grant.

## Open questions

1. **Which fork holds the frontend.** The owner's answer ("all in the fork") settles that no SeedlessDS code goes in thimsy-os, but the owner has two forks. Options: (a) the frontend in the app fork `KristopherTadlock/SeedlessDS` under `linux/`, the platform layer in SeedlessDS-Core; (b) both in SeedlessDS-Core, a `linux/` frontend there, copying the assets and `ra_client.c` it needs from the app. Default: (a). Recommendation: (a), because the core's README defines it as a library owned by the app's integration, the app's README already plans a Linux frontend, and the frontend and item 21's screens need the app's assets and settings model.
