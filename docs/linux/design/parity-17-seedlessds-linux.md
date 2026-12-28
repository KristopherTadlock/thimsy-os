# Linux: SeedlessDS as the DS emulator
> Part of the Linux parity plan of 2026-12-20 (plan item 17 of 21). Implemented on both sides: thimsy-os's, and the forks' (the core's Linux platform layer and the frontend), which the package pins since 2026-12-22 (see "Status"). Device checks are owed.

> **Owner decisions, 2026-12-20.** Light profile only, and SeedlessDS is the Nintendo DS default on Linux. DraStic leaves the images (plan item 3) and melonDS DS is the interim default until this item lands. Round 2 (#138): all SeedlessDS Linux code (the core's platform layer and the frontend) lives in the owner's fork, and thimsy-os only packages the build; SeedlessDS's own app screens are ported too, as plan item 21. This item replaces CU-CORES-10, which called SeedlessDS "platform-impossible".

## Status

- **thimsy-os, done on this branch** (DECISIONS.md CU-SEEDLESS-LINUX-1 to -8): the definition `mods/emulators/seedlessds.json` (the only `nds` default; DraStic's default removed), the schema's and NanoEmuDefs' `seedlessds` BIOS slot, the BIOS worker's Linux folder, the EmulatorPaths seam's `seedlessDataDir()` and `dsLayoutPlaces()` (firmware: the gathering `NanoDsLayoutApply.cpp` did, moved verbatim; Linux: `platform/linux/DsLayoutPlaces.cpp` and `EmulatorPaths.cpp`'s `dsLayoutPlacesFor`; host: nothing), `ReaderPaths::seedlessData` and the Button Map reader's SDL translation by position, the Linux hotkey profile through the new `provision_paths` key, the Buildroot package and its feature fragment, the golden layout table, and the host tests for each case. Docs: DECISIONS, PARITY (PA-212 rewritten, PA-270 to PA-273), FEATURE-GAPS Q-14, Q-23a, Q-23b, TODO.md device checks.
- **The fork work, done 2026-12-22:** the core's Linux platform layer (`KristopherTadlock/SeedlessDS-Core`, branch `linux/platform-layer`, 0a951ef2) and the frontend with its tests (`KristopherTadlock/SeedlessDS`, branch `linux/frontend`, 00e46d75), each an open pull request in its fork. `linux/package/seedlessds` pins them (CU-SEEDLESS-PIN-1) and Buildroot builds the package (CU-SEEDLESS-PIN-2).
- **Done when it landed (batch parity-3):** parity-03's interim `{"system": "nds", "core": "melondsds"}` is out of `retroarch.json` (the core stays a pick), and #124's deletion of `drastic.json` stands.
- **Open:** question 2 (where the core's platform layer is based). Save states across platforms are settled by OA-53 and OA-55 (CU-SEEDLESS-LINUX-5): no owner question.

## Problem

On Android (nano-144), SeedlessDS 1.0.1 is installed as an app (`mods/added-apps.txt:43-45`, package `com.seedlessds.app`). Nano starts each DS game in it by its path, the universal hotkeys bind its quick save, quick load and fast forward (nano-144's `HOTKEYS.md:261`), Nano writes its screen layout before each start (nano-144's `README.md:525-626`), the BIOS installer gives it the DS BIOS and firmware (nano-144's `BIOS.md:678-688`, optional), and the Button Map reads its key map. On Linux there is no SeedlessDS: the DS default is DraStic's closed binary today, which plan item 3 removes, and melonDS DS (a libretro core) is the stop-gap.

Evidence on linux-next f679d80e (SYNC54 merged):

- `docs/linux/DECISIONS.md:2658` (CU-CORES-10): "SeedlessDS and WatermelonDS are platform-impossible. They are Android apps with no Linux build." `docs/linux/PARITY.md:228` (PA-212) and `docs/linux/FEATURE-GAPS.md:172` (Q-14) repeat it. This is no longer true for SeedlessDS: its core is a separate C library with a platform seam.
- `mods/emulators/drastic.json` is the `nds` default; plan item 3 removes it and adds `{"system": "nds", "core": "melondsds"}` to `retroarch.json`.
- Shared Nano code knows SeedlessDS by its Android paths only: `readSeedlessDs` (`nano/NanoButtonMapReaders.cpp:3588-3620`) reads `/data/data/com.seedlessds.app/shared_prefs/keymap.xml`, and on Linux its Android key codes and axes would match nothing, because `pathsFor` sets `ReaderPaths::sdlPads` (`nano/platform/linux/ButtonMapPaths.cpp:166`) and the pad model reads evdev inputs there; `appdef::kSeedlessPrefs` and `kSeedlessUserDir` (`nano/NanoAppFiles.h:50-51`); `kSeedlessSys` (`nano/NanoBiosWorker.cpp:66-67`), set at `:772` without the `fixedDir()` the DraStic and Flycast slots try first (`:741`, `:746`); the BIOS catalog's `SLOT_SEEDLESSDS` rows (`nano/NanoBiosCatalog.cpp:214-216, 287-289, 870`) and its `slotWhere` text (`:918`). NanoEmuDefs' own slot list (`nano/NanoEmuDefs.cpp:505`) and the schema's (`linux/schema/emulator-def.schema.json:54`) have no `seedlessds`.
- SYNC54 (#109 to #114, on linux-next) brought the DS layout writer and trigger pins, on Android paths: `NanoDsLayout.cpp:1760-1798` writes `seedless_config.xml` and `ctrl_layout.xml` under `p.seedlessData + "/shared_prefs"` (default `/data/data/com.seedlessds.app`, `NanoDsLayout.h:364`). Its launch step, `NanoDsLayoutApply.cpp`, is in `[core]` but gathers its inputs with Android calls (SurfaceComposerClient's displays, the package manager's versionCode, a `/proc` scan, an Io that runs `/system/bin/restorecon`); its one caller is `NanoMenu::emuSettingsSyncLaunch` (`NanoSdMove.cpp:3482-3492`). CU-SYNC54-16 records that this wave "stays inert on Linux". The writer acts only on SeedlessDS 1.0.1: `kSeedlessVersionCode = 111`, and "1.0.4 (115) changed its layout system (Q11), so another version is left alone" (`NanoDsLayout.h:57-59`; the owner's Q11, "Stay on SeedlessDS 1.0.1", `OWNER_DECISIONS_45.md:2231`). `NanoHotkeys.cpp:279-280` is inside `triggerPinsLocked`, a one-time migration for gammapad's analog-only Xbox pad that runs only under `Host::androidSteps` and only with `padAnalogOnly` (`NanoTriggerPins.h:43-48, 135-140`): nothing for Linux.
- Romseed: once a runnable definition names `com.seedlessds.app`, `nanolinux::romSeedInstalledFor` is true for it; Android's SeedlessDS writer edits `rom_library.xml` (`platform/firmware/EmulatorPaths.cpp`), which the Linux frontend does not have.

The owner's two forks (checked through the read-only GitHub API):

- **SeedlessDS-Core**, `KristopherTadlock/SeedlessDS-Core` (branches `mainSub` at e5cd9c1 and `refactor/shared-architecture` at 339f818; GPL-3.0-or-later). A public C API (`include/seedlessds/nds.h`, `platform.h`, `multiplayer.h`). Only an Android integration: `src/CMakeLists.txt:23-24` includes `platform/android/CMakeLists.txt`; there is no top-level `CMakeLists.txt`. Its `README.md`: "The SeedlessDS application owns the Android JNI layer and build configuration ... This repository is not a standalone Android app or a released Linux frontend."
- **SeedlessDS**, the app, `KristopherTadlock/SeedlessDS` (`main` at 437c7f8). It holds the Android app (`app/`), the JNI bridge (`app/src/main/cpp/jni/core_*.c`), the RetroAchievements client (`app/src/main/cpp/ra_client.c`, rcheevos as a submodule), the assets the core needs (`app/src/main/assets`: `game_database.xml`, `LC_default.dat`, the replacement BIOS files, `shaders/*.dfx`, `usrcheat.dat`), and the core as the `core` submodule at e5cd9c1, with the URL of SapphireRhodonite's core (`.gitmodules`). Its version is 1.0.4, versionCode 115 (`app/build.gradle.kts:22-23`). Its `README.md` Roadmap: "A Linux frontend remains a future direction". Neither fork has tags. Android ships SeedlessDS 1.0.1, which is upstream's tag 1.0.1 = cb801966 (in the fork's history), with core submodule 51443c7f; e5cd9c1 is 17 core commits newer, among them `src/core/state.c` changes, "Fix save detection for 8 KiB cartridge EEPROM" and wireless changes.
- Android-only symbols in the core's shared code: `__android_log_print` in `src/gpu/gpu3d/gpu3d.c:311`, `src/frontend/archive/archive.c:9, 2248` and `src/platform/crash_report.c`; `slCreateEngine` and `#include "platform/android/audio.h"` in `src/frontend/audio_out.c:6, 114`. GL is GLES2 entry points only; the EGL context is the app's. A POSIX file resolver exists but nothing builds it: `src/platform/posix/files_posix.c`. Third-party sources are downloaded at configure time (`third_party/CMakeLists.txt`: libarchive 3.8.9, unarr 1.1.1, LZMA SDK 9.20, each with a SHA-256; `SEEDLESS_THIRD_PARTY_DIR` already names where the tarballs are, defaulting to the build folder, and the archives are unpacked there); Lua 5.3.0 is a submodule. The PGO profile is clang's (`pgo/android-arm64-clang14.profdata`).
- `refactor/shared-architecture` (339f818) starts the seam: a `SEEDLESS_PLATFORM` cache variable (only `android`; any other value is a `FATAL_ERROR`), `audio.h` moved to `platform/`, and `docs/blob-symbol-audit.md`: 2 Android-only symbols left (`__android_log_print`, `slCreateEngine`).

Android's SeedlessDS files (the parity target): system folder `files/SeedlessDS/system` (nano-144's `BIOS.md:1120`); key map `shared_prefs/keymap.xml` (`_KeyMapVer` 2, `k_0..k_11`, shortcuts `s_1..s_8`, Android key codes); settings `shared_prefs/seedless_config.xml`; saves and states beside each game by default (`_SaveLocation` 0), in the app folder's `user/` (1), or side by side in `_SaveFolder` (2), a SAF tree URI (`content://com.android.externalstorage.documents/tree/<volume>%3A<path>`) that Nano decodes with `storageTreeDir`, and that Move Emulator Files sets to `<card>/emulator_config/seedlessds` (`nano/NanoAppFiles.h:119-128`, `NanoAppFiles.cpp:482-489`, nano-144's `README.md:1365-1370`). With `_SaveLocation` 1, Android also keeps `files/SeedlessDS/user` on the card through NanoEmuSync (`NanoEmuSync.cpp:74-76`).

## Goal

SeedlessDS runs DS games on the RG ARC-D and ARC-S as the `nds` default, started, bound, laid out, mapped and given BIOS by the same shared Nano code as on Android, with SeedlessDS 1.0.1's settings files and keys, and with in-game saves and states beside the game that move between an Android and a Linux device on the same card (OA-53, OA-55). All SeedlessDS code is in the owner's forks; thimsy-os carries only the package and Nano's data and path seams.

## Scope

- The core's Linux platform layer, in SeedlessDS-Core (continuing `refactor/shared-architecture`).
- A Linux SDL2 frontend that plays games, in the SeedlessDS app fork: video, audio, pad and touch input, saves and states, reading 1.0.1's settings files.
- thimsy-os: the Buildroot package (pinned fork commit), `mods/emulators/seedlessds.json` (the `nds` default, replacing plan item 3's interim `melondsds` default), `mods/hotkeys/linux/seedlessds.json`, the SeedlessDS data path seams (Button Map reader, DS layout step, hotkey provisioning) and the BIOS slot.
- Docs: CU-CORES-10 superseded, PA-212, Q-14 and Q-23a updated.

## Not in scope

- SeedlessDS's own app screens (game menu, settings, cheats, local multiplayer, RetroAchievements, key map and layout editors): plan item 21, which builds on this item's frontend. Here the frontend has no menu and writes no settings file.
- Quick Resume for SeedlessDS: Android's Quick Resume covers RetroArch games only (plan item 7's evidence), so Linux matches by not having it.
- SeedlessDS's game library (`rom_library.xml`) and its ROM-folder seeding: Nano is the library, as with #119's YabaSanshiro 2 (CU-SEEDLESS-LINUX-6, PA-273).
- Dual Screen: Android holds SeedlessDS on one display (`persist.gammaos.ds.seedless_dual`, off, nano-144's `README.md:620-622`).
- Following SeedlessDS 1.0.4's layout system: Android stays on 1.0.1 (Q11), and Linux matches.
- Trigger pins (`NanoHotkeys.cpp:279-280`, `NanoTriggerPins`): a one-time migration of gammapad's analog-only pad; Linux has neither the pad nor 104/105 pins to move (CU-SEEDLESS-LINUX-4).
- Saturn and YabaSanshiro 2: #119.

## Proposed fix

### 1. Where the code lives

- **Core platform layer: SeedlessDS-Core** (`KristopherTadlock/SeedlessDS-Core`), `src/platform/linux/` beside `android/`, selected by `SEEDLESS_PLATFORM=linux`. Generic POSIX code with no Thimsy contract.
- **Frontend: the SeedlessDS app fork** (`KristopherTadlock/SeedlessDS`), a new top-level `linux/` folder beside `app/`, with its own `linux/CMakeLists.txt` that adds `core/src` and `core/third_party` as the app's `app/src/main/cpp/CMakeLists.txt:35-41` does. The app fork's `core` submodule is pointed at `KristopherTadlock/SeedlessDS-Core` at the commit that carries the Linux platform layer. Reasons: the core's README says the app owns the integration and the core is not a frontend; the app's README names a Linux frontend as the app's future direction; the frontend needs the app's assets and C helpers, which would otherwise be copied; and item 21's screens follow the app's own settings model (`DsSettings.kt`, `KeyMap.kt`, `ControlLayout.kt`), so a key change and its Linux side meet in one review. See Open question 1.
- **thimsy-os** keeps no SeedlessDS source: no `tools/seedlessds/`, unlike #119's `tools/yabasanshiro2/linux/` (`test_packages.py` checks).

### 2. Versions (CU-SEEDLESS-LINUX-2)

- **Settings model and JNI call order:** `SapphireRhodonite/SeedlessDS` commit 3bd4645d1a, which declares versionCode 111 / 1.0.1, the version Android ships (upstream's tag 1.0.1, cb801966, still builds 110; CU-SEEDLESS-SCREENS-1). The frontend reads 1.0.1's keys with 1.0.1's defaults (3bd4645d1a's `DsSettings.kt`, `KeyMap.kt`) and installs `/usr/share/seedlessds/prefs-version` containing `111`, so Nano's writer and readers apply unchanged.
- **Core:** the commit carrying the Linux platform layer, based on e5cd9c1 (the fork's core, 1.0.4's), deliberately: the platform seam work is on the fork's line. This is a risk for saves made on Android 1.0.1 (core 51443c7f): device check 6b. If 6b fails, the platform layer is based on 51443c7f instead (open question 2).

### 3. Core changes (SeedlessDS-Core, `SEEDLESS_PLATFORM=linux`)

- `src/CMakeLists.txt` includes `platform/${SEEDLESS_PLATFORM}/CMakeLists.txt` in place of the fixed android include and accepts `linux`.
- New `src/platform/linux/{CMakeLists.txt, log.c (stderr, which the session's launch log keeps), audio.c (open/close/write callbacks on nds_platform_audio_t), files.c (from posix/files_posix.c), crash_report_stub.c (a short report to stderr)}`.
- `__android_log_print` in `gpu3d.c:311` and `archive.c:9, 2248` goes through the platform `log` callback.
- `audio_out.c` opens audio through `nds_platform_audio_t.open` in place of `slCreateEngine` and the `android/audio.h` include; Android keeps OpenSL ES behind the same callback. Mic: `mic_open` / `mic_read` (Linux: an SDL capture device when one exists, else the core's blow sample, `mic_default_sample.c`).
- `cmake/seedlessds-core.cmake`: a `recon_fn` static library for a caller's CMake, with `third_party` taking pre-downloaded tarballs from `SEEDLESS_THIRD_PARTY_DIR` (Buildroot builds offline and copies them into its build folder, so nothing is unpacked in its download folder). The Android build keeps including `src/CMakeLists.txt` unchanged.
- Builds with GCC 14 (the image toolchain, `common.fragment:23-32`), without the clang PGO profile (`SEEDLESS_PGO=OFF`).
- `.github/workflows/linux.yml`: an aarch64 GCC 14 cross build, and a check that no Android symbol remains (`nm`). `docs/blob-symbol-audit.md` goes to 0 symbols. Merged, and the commit noted in DECISIONS.

### 4. The frontend (`linux/` in the app fork, `/usr/bin/seedlessds <game>`)

Files: `linux/CMakeLists.txt` (installs `/usr/bin/seedlessds` and `/usr/share/seedlessds`, `prefs-version` included) and `linux/src/`: `main.c` (the loop, SIGTERM, the empty `ui_open()`/`ui_frame()` hooks), `video.c`, `audio.c`, `input.c`, `prefs.c`, `layout.c`, `saves.c`, `assets.c`.

- **Video (`video.c`).** SDL2 window on KMSDRM with a GLES2 context; the core draws its screen textures into rects the frontend computes; `SDL_GL_SwapWindow` each frame. Rotation is Thimsy SDL's (definition `rotation.mode: sdl`). The call order follows SeedlessDS 1.0.1's JNI bridge (`jni/core_frame.c`, `core_surface.c`, `core_system.c` at 3bd4645d1a). `_CurrentFx=sharp_bilinear` loads the app's sharp-bilinear filter through `nds_fx_load`.
- **Audio (`audio.c`).** SDL audio for the core's output, and SDL capture for the mic with the blow-sample fallback.
- **Assets (`assets.c`).** Installed to `/usr/share/seedlessds/` and copied into the system folder on first start as the app's `EmuAssets.ensureInstalled` does (`game_database.xml`, `config/LC_default.dat`, `system/nds_bios_*_replacement.bin`, `shaders/`), skipping files already there, so a game boots without the user's BIOS, as on Android.
- **Settings (`prefs.c`).** Folder `$HOME/.config/seedlessds` (HOME=/storage): `system/`, `user/`, `shared_prefs/` (`keymap.xml`, `seedless_config.xml`, `profiles.xml`, `ctrl_layout.xml`, `pg_*.xml`). A SharedPreferences XML reader for int, float, boolean and string. Each preference maps to the same core config bits as 1.0.1's `DsSettings` code, with 1.0.1's defaults when a key is missing; profiles select the file name as `NanoDsLayout.cpp:1238-1255` computes it.
- **Screen layout (`layout.c`).** What Nano writes (`seedlessConfig`, `seedlessCtrl`, `NanoDsLayout.cpp:1183-1209`):
  - `_DefaultLayout` 0 and 1 with 1.0.1's maths (side by side and stacked, `DsGlView` at 3bd4645d1a): layout 0 is `seedlessBase` (`NanoDsLayout.cpp:1162-1168`) moved by `ctrl_layout.xml`'s `top_*`/`bot_*` nudges (`seedlessXform`, `:1170-1173`); any other `_DefaultLayout` falls back to 0 until item 21.
  - `_SingleScreen`, `_SingleScreenBottom` (one screen, centred and fitted), `_ScreenSwap`, `_DsKeepRatio`, `_DsSameSize`, `_IntegerScale`.
  - `_RotationMode` is ignored: Thimsy SDL turns the window. *(Since CU-SEEDLESS-PIN-6 the program turns its picture by it, inside that window; Nano writes 0 on Linux, CU-SEEDLESS-LINUX-9.)*
  - `_DualScreenPreset` and `_ExtDisplay*` are read and ignored: there is no Dual Screen (Not in scope).
  - The rects for Nano's values are a golden table, `nano/test/fixtures/dslayout/seedless_layout_golden.json` (640x480 and 1920x1080, every profile, both swaps: the `seedless_config` and `ctrl_layout` values and the expected top and bottom rects), checked against Nano's maths by `NanoDsLayout_test.cpp` (`DsLayoutSeedless.GoldenTable`). A copy sits in the fork's `linux/tests` at the pinned commit, read by the frontend's layout test; a change to Nano's SeedlessDS maths updates both.
- **Input (`input.c`), by position (CU-SEEDLESS-LINUX-3).** Pads through `SDL_GameController` on Thimsy Gamepad. Each SDL element sends the Android key code Android's built-in pad gives at the same position (gammapad's Xbox-family pad: left button 307 = BUTTON_X, top 308 = BUTTON_Y; `docs/linux/controls.md` C-5A, P-1): a 96, b 97, x (left) 99, y (top) 100, leftshoulder 102, rightshoulder 103, lefttrigger 104 and righttrigger 105 (digital, below), leftstick 106, rightstick 107, start 108, back 109, guide 110, dpad 19/20/21/22. So `keymap.xml`'s `k_0..k_11` (defaults `{19,20,21,22,96,97,99,100,102,103,108,109}`) mean the same buttons on both builds. The table is `kSeedlessSdlKeys` in `NanoButtonMapReaders.cpp` (`seedlessSdlKeyTable()`, tested with explicit X and Y cases); the fork's `input.c` holds the same values, tested against them. ABXY Swap stays padd's, player 1 only: the frontend sees the positions padd sends. Stick and hat drive the D-pad. Thimsy Keys map the same way (F2 132, F4 134, F6 136), which is what `s_2`, `s_3` and `s_1` hold. Touch (ARC-D, `touch.present`) maps into the bottom screen's rect, swap included; the ARC-S has none.
- **Triggers (CU-SEEDLESS-LINUX-4).** With `_AnalogTriggers` on (the default, which the shared hotkey rule sets `ifUnset`), the L2/R2 axes press DS L/R. With `_AnalogTriggers` off, L2/R2 past half travel send key codes 104/105, so `keymap.xml` binds on BUTTON_L2/R2 work, matching Android with `persist.gammaos.gamepad.digital_triggers=1`. *(Since CU-SEEDLESS-PIN-6, with it on: L/R only while 104/105 is bound to nothing.)*
- **States, saves (`saves.c`).** Quick save and load use the app's quick slot. On SIGTERM the frontend stops the core and waits for the backup writer. `_SaveLocation` 0 resolves beside the game file under the names 1.0.1 writes there; 1 uses `~/.config/seedlessds/user/`; 2 uses `_SaveFolder`, either an absolute path or a tree URI decoded by `storageTreeDir`'s rule, `primary` being Linux's internal storage and a volume id that card's mount (OA-19's alias map). Saves kept in the app folder (1), or moved to the card by Move Emulator Files on Android (2), do not reach Linux (PA-271). States go where 1.0.1 puts them for the same `_SaveLocation`, beside the game by default: OA-53 shares saves and states on the card, and OA-55 replaced OA-21's per-platform states (and with it the interim contract's C7, superseded by `LIBRARY-FORMAT.md`) with "stored as the emulator stores them"; a state the other build cannot read just fails to load (check 6b covers 1.0.1's). PARITY PA-272.
- **A menu hook for item 21.** The main loop has one seam, `ui_open()`/`ui_frame()`, empty in this item, so item 21 adds its screens without touching the game loop.

### 5. thimsy-os changes (implemented)

- `mods/emulators/seedlessds.json`: kind `standalone`, `packages: ["com.seedlessds.app"]`, `systems: ["nds"]`, `defaults: [{"system": "nds"}]`, `extensions: [".nds", ".zip"]`, `config: {"home": "/storage/.config/seedlessds", "main": ".../shared_prefs/seedless_config.xml"}`, `bios: [{"slot": "seedlessds", "dir": "{home}/system"}]`, one `launch.linux` entry: argv `["/usr/bin/seedlessds", "{file.path}"]`, env `HOME=/storage` and `SDL_TOUCH_MOUSE_EVENTS=0` (as drastic.json), `hook: linked` (built against thimsy-sdl2, which links libthimsy-plane; overlay.md 2.2: a preloaded copy stands down when a linked copy is present), `display: kms`, `sdl: true`, `rotation: {mode: sdl}`, `first_frame_timeout_s: 20`, `close: {step: sigterm, grace_ms: 5000}`, `exit_key: hotkey+start`, and notes.
- The config home is made at boot: `/storage/.config` is root's, so `S00base`'s first-boot tree makes `/storage/.config/seedlessds` and gives it to nano with the other game folders (stamp `.tree-v3`, `OWNER_VERSION` 4; a card from an earlier image gets it once). The game, Nano's DS layout step and the hotkey rules all write there as nano.
- `drastic.json` is gone (#124), and `retroarch.json` loses #124's `{"system": "nds", "core": "melondsds"}`; melonDS DS stays a pick.
- BIOS: `seedlessds` joins the schema's slot enum (`emulator-def.schema.json:54`) and NanoEmuDefs' `kSlots` (`NanoEmuDefs.cpp:505`); `NanoBiosWorker.cpp` tries `fixedDir("seedlessds")` before Android's `kSeedlessSys`, as the DraStic and Flycast slots do; `slotWhere` says "SeedlessDS's system folder (on Android its app folder, files/SeedlessDS/system)" (nano-144's `BIOS.md` row too).
- `mods/hotkeys/linux/seedlessds.json`: `id`, `definitions: ["seedlessds"]` and `provision_paths: {"/data/data/com.seedlessds.app/": "/storage/.config/seedlessds/"}`. `linux/tools/hotkey_profiles.py` keeps the shared rules (`mods/hotkeys/seedlessds.json`: `s_1`/`s_2`/`s_3`, `_DsKeepRatio`, `_DsSameSize`, `_ExtDisplayDelay`, `_AnalogTriggers` with its `always`, the templates, `unique`) and rewrites each file prefix, refusing a rule that matches no prefix, a Linux folder outside `/storage/.config/` and, with `--emulators`, one outside the served definition's `config.home`. The values live once. No `menu` action here (item 21 adds it).
- The EmulatorPaths seam (`nano/platform/seams/EmulatorPaths.h`):
  - `std::string seedlessDataDir()`: firmware `/data/data/com.seedlessds.app`; host the same; Linux the runnable `com.seedlessds.app` definition's `config.home` under `/storage` (`nanolinux::seedlessDataDirFor`), "" with none.
  - `void dsLayoutPlaces(const std::string& pkg, android::nanodsl::Places* p)`: firmware: today's gathering moved verbatim from `NanoDsLayoutApply.cpp` into `platform/firmware/EmulatorPaths.cpp` (screens from SurfaceComposerClient, versionCode from the package manager, the `/proc` scan, the properties, Azahar's user folder, the root Io, and the restorecon step as the new `Io::relabel`). Host: nothing (no Io, so nothing is written). Linux (`platform/linux/DsLayoutPlaces.cpp`, deciding through `EmulatorPaths.cpp`'s `dsLayoutPlacesFor`): SeedlessDS only; screens from the output the game runs on (the overlay's `predictSize`: the docked connector's mode, else the panel's, turned as the launch is; Dual Screen never); `seedlessData` the definition's `config.home`; `seedlessVersion` from `/usr/share/seedlessds/prefs-version`; `running` from `nanoseam::hotkeyRunningEmulators()`; the shared file Io (`NanoDsLayoutIo.h`) with no relabel step.
  - `NanoDsLayoutApply.cpp`'s `beforeLaunch` keeps its lock, sets `pkg`, `romPath` and `sidecar`, calls the seam, returns when it gave no Io, runs `nanodsl::run`, then the Io's relabel step. The call stays in `emuSettingsSyncLaunch`, after `provisionBeforeLaunch`, so the hotkey rules make `shared_prefs/` before the layout step looks for it.
- `ReaderPaths::seedlessData` (`NanoButtonMap.h`), set by Linux's `pathsFor` (`/storage/.config/seedlessds`, `kSeedlessData`). `readSeedlessDs` reads `<seedlessData or Android's folder>/shared_prefs/{keymap.xml, seedless_config.xml}`; with `sdlPads` it maps each key code back through the position table to `sdlInputs(...)`, the fixed stick to `sdlStick(false, vertical, dir)`, the hat to `sdlInputs(Sdl::DUp...)`, and with `_AnalogTriggers` on the triggers to `sdlInputs(Sdl::LTrigger/RTrigger)`; a code no element gives (a keyboard key) is nothing.
- Romseed (CU-SEEDLESS-LINUX-6): `romSeedSettingsFile("com.seedlessds.app")` stays "" on Linux, so the writer is inert though the definition is installed.
- Key codes (CU-SEEDLESS-LINUX-3): CU-SYNC54-16 says Linux binds are "regenerated per platform at package time, never copied from Android keycodes". SeedlessDS is the exception by design: its key map is in Android key codes on both builds, so the files, the rules and the reader stay one.

### 6. Package (implemented, pending the fork pin)

- `linux/package/seedlessds/Config.in`: `BR2_PACKAGE_SEEDLESSDS`, depending on thimsy-sdl2, EGL and GLES (the tree's convention for the SDL standalones) and selecting zlib; sourced from `linux/package/Config.in` beside the other standalones.
- `linux/package/seedlessds/seedlessds.mk` (cmake-package): `_SITE` the app fork, `_SITE_METHOD git`, `_GIT_SUBMODULES YES` (the core fork and its Lua), `_SUBDIR linux`, `_EXTRA_DOWNLOADS` the core's three third-party tarballs (URLs and SHA-256 from its `third_party/CMakeLists.txt`), copied into `$(@D)/third-party-dl` before configure and named by `-DSEEDLESS_THIRD_PARTY_DIR`, `-DSEEDLESS_PLATFORM=linux`, `-DSEEDLESS_PGO=OFF`, `_LICENSE` and `_LICENSE_FILES`, and a check that the installed `prefs-version` is 111. `_VERSION = TODO` until the fork commit exists.
- `linux/package/seedlessds/seedlessds.hash`: the three third-party tarballs' SHA-256 now; the git tarball's (with its submodules) and the licence files' at the first download.
- `linux/configs/fragments/features/seedlessds.fragment`: `BR2_PACKAGE_SEEDLESSDS=y`, no tiers line (every tier, CU-REG-BUILD); devices that cannot run it are hidden by the definition (OA-22).
- Licence: `GPL-3.0-or-later (SeedlessDS, SeedlessDS-Core), MIT (Lua), BSD-2-Clause (libarchive), LGPL-3.0 (unarr), Public Domain (LZMA SDK)`, from the app fork's `LICENSING.md` and `core/third_party/LICENSES.md`. The source offer is the release's `legal-info`, which keeps the pinned git tarball with its submodules. The DraStic-derived code ships on the same basis as Android's (nano-144's `README.md:515-516`).

## Ordered implementation

1. **SeedlessDS-Core** (fork; owner clearance): the platform layer, CMake entry and CI job of section 3. Merge, note the commit.
2. **SeedlessDS app fork** (fork; owner clearance): repoint `.gitmodules` `core` to `KristopherTadlock/SeedlessDS-Core` at part 1's commit; `linux/CMakeLists.txt` and `linux/src/` of section 4; `linux/tests/` (ctest) covering the layout golden table (copied from thimsy-os), the key table with X and Y, `_AnalogTriggers` on and off, `_RotationMode`/`_DefaultLayout`/`_DualScreenPreset` handling, prefs parsing (int, float, boolean, string, missing file), save paths for `_SaveLocation` 0, 1 and 2 (an absolute `_SaveFolder` and a tree URI), assets skipping existing files; a CI job building for aarch64 and running the tests on x86.
3. **thimsy-os shared Nano seams** (done): EmulatorPaths `seedlessDataDir`/`dsLayoutPlaces`, `ReaderPaths::seedlessData` and the reader's SDL translation, the BIOS slot, the romseed test; the patch regenerated; commits with the `android-surface:` line and the cherry-pick flag.
4. **thimsy-os data and definition** (done).
5. **The Buildroot package** (done; the pin after part 2).
6. **Host tests** (done; see Testing).
7. **Docs** (done): DECISIONS CU-SEEDLESS-LINUX-1 to -8 (CU-CORES-10 superseded), PARITY PA-212 and PA-270 to PA-273, FEATURE-GAPS Q-14, Q-23a, Q-23b, TODO.md device checks.

## Dependencies

- Plan item 3 (#124, light profile emulators): added the interim `melondsds` default this item removes and deleted `drastic.json`. Merged before it.
- SYNC54: `NanoDsLayout`, `NanoTriggerPins` and the `xml_prefs` provisioning are on linux-next (this branch merged it); only the #110-#113 follow-ups still matter for merge order.
- #119 (YabaSanshiro 2 on Linux): both touch the schema's slot enum and NanoEmuDefs' `kSlots` (merge order only).
- Plan item 11 (#132, Button Map for standalones): same `ReaderPaths` area; no overlap in readers.
- Plan item 6 (hide rows with no backend): the DraStic folder rows stay hidden; SeedlessDS adds none.
- Plan item 21 (SeedlessDS screens): builds on this item's frontend and package; this item lands first.
- The fork work (parts 1 and 2). The package pins the heads of the forks' open pull requests, so those merge without squashing or rebasing (CU-SEEDLESS-PIN-1).

## Risks

- The core has only been built with the NDK's clang; GCC 14 and glibc may break inline assembly, symbol aliases or `memalign` use (the audit's caveats). Mitigation: a Linux CI build in the fork first; Buildroot's host clang as a fallback.
- Without PGO the core may be slower than on Android. Device check 3 measures it against melonDS DS.
- Two version lines: the fork's app is 1.0.4 while the Linux frontend follows 1.0.1's settings model. A later fork change that moves a 1.0.1 key would break Nano's writer on Linux only. The golden table pins each key Nano writes; `prefs-version` changes only with a matching Nano change (the package checks it is 111).
- Two core lines: Android's 1.0.1 runs core 51443c7f, Linux e5cd9c1's line (17 commits newer, `state.c` and EEPROM save detection among them). Backup-save detection and states may differ. Device check 6b; open question 2.
- Repointing the app fork's `core` submodule changes where Android builds of the fork fetch the core; both URLs hold e5cd9c1 today.
- JIT needs `mmap` with `PROT_EXEC`; checked on the device.
- Audio under the plane hook's pause gate drains (overlay.md 2A.5, check Z8), as for the other SDL standalones.

## Testing

### Host (thimsy-os, implemented)

- `nano/test/unit/NanoButtonMapReaders_test.cpp`: `ButtonMapLinux.SeedlessKeyTableIsByPosition` (the table, X = 99 left and Y = 100 top), `SeedlessDefaultsByPosition` (no keymap.xml: 1.0.1's defaults by position, no Android key left, L2/R2 on L/R), `SeedlessKeymapUnderItsConfigHome` (a Linux fixture under `/storage/.config/seedlessds` with X and Y remapped and `_AnalogTriggers` false; Android's places read nothing), and the translatable-text sweep.
- `nano/test/unit/NanoDsLayout_test.cpp`: `DsLayoutSeedless.GoldenTable`; `DsLayoutRun.SeedlessDsLinuxConfigHome` (writes under the Linux config home; prefs-version 115 or none: left alone).
- `nano/platform/linux/tests/emulators_test.cpp`: the BIOS slot's folder, the `nds` default by package, `seedlessDataDirFor`, `seedlessPrefsVersion`, `dsLayoutPlacesFor` (SeedlessDS only, not installed, Dual Screen never, the shared step writing 1.0.1's files through the shared Io, running and 115 left alone; a turned launch's layout), the Io itself (modes kept, no link followed), and romseed (installed, settings file ""). `NanoDsLayout.cpp` is linked through `mk.d/seedlessds.mk`.
- `nano/platform/linux/tests/launcher_test.cpp`: `LauncherPlan.SeedlessDsFromItsDefinition` (argv, env, hook linked, close sigterm 5000, rotation sdl).
- `nano/platform/linux/tests/buttonmappaths_test.cpp`: `seedlessData` is set.
- `linux/tests/test_emulator_defs.py` (shipped list, the only `nds` default, the slot in the schema and `kSlots`, the paths), `test_hotkey_profiles.py` (the moved rules equal the shared ones but for the path; refusals), `test_defconfig.py` (`seedlessds.fragment` in every tier's build-time defconfig), `test_packages.py` (the recipe, the hashes, the source line, the fragment, no SeedlessDS source in thimsy-os), `test_rcs.py` (the config home in the first-boot tree and nano's; a `.tree-v2` card gets it once).

### Fork (part 2)

- SeedlessDS-Core: a cross build of `recon_fn` with `SEEDLESS_PLATFORM=linux` (aarch64, GCC 14) and no Android symbol; Android's build unchanged.
- App fork, `linux/tests/`: as listed in Ordered implementation, part 2.

### Device (RG ARC-D / ARC-S; TODO.md, SEEDLESS-LINUX)

1. Fresh card: the DS pack-in starts in SeedlessDS from the home (no fallback line in `nano.log`), with no BIOS installed.
2. Side by Side Big + Little (the app's own layout 1) on the 640x480 screen as Auto (CU-DS-SIDE-DEFAULT; stacked before); Screen Layout Side by Side and Swap Top and Bottom in Nano apply at the next start (`nano.log`: `ds layouts: com.seedlessds.app written`).
3. Frame rate in two 3D games on ARC-S and ARC-D, compared with melonDS DS.
4. Function + R1 saves, + L1 loads, + R2 toggles fast forward; L2/R2 press L/R; with `_AnalogTriggers` false, L2/R2 do what `keymap.xml` binds on 104/105.
5. ARC-D: touch hits the bottom screen where the finger is, with and without swap.
6. In-game saves (`.dsv`) made on an Android device's card load on Linux and the reverse; the file names beside the game match. The same for a `.dss` state (OA-53, OA-55).
6b. A `.dsv` and a `.dss` made by Android's 1.0.1 (core 51443c7f) load in the Linux build, including one game with 8 KiB EEPROM.
7. Install Your Own BIOS Files puts `nds_bios_arm7.bin`, `nds_bios_arm9.bin`, `nds_firmware.bin` in `/storage/.config/seedlessds/system`; a game boots with them.
8. Quick Menu over the game: pauses, Close Game saves backup memory (the `.dsv` changes).
9. Button Map over the game shows SeedlessDS's bindings by position (X on the left button, Y on the top).

## Acceptance criteria

- [x] SeedlessDS-Core builds `SEEDLESS_PLATFORM=linux` with no Android symbol; Android's build is unchanged. (The fork's CI.)
- [x] The app fork has `linux/` and its `core` submodule points at `KristopherTadlock/SeedlessDS-Core`; its Linux job builds and runs `linux/tests`.
- [x] thimsy-os has `linux/package/seedlessds` pinned to one app fork commit, and no SeedlessDS source; every source is a pinned download kept by `legal-info`. (Pinned to 00e46d75.)
- [x] `seedlessds.json` is the only `nds` default; `retroarch.json` has no `melondsds` default.
- [x] The Linux hotkey profile, reader paths and DS layout use `/storage/.config/seedlessds`; no `/data/data/com.seedlessds.app` literal is read on Linux.
- [x] DECISIONS supersedes CU-CORES-10 with CU-SEEDLESS-LINUX entries; PA-212, Q-14 and Q-23a updated.
- [ ] Host suites pass (CI); device checks 1 to 9 and 6b pass on both models.

## Success criteria

- DS games start on both ARC models in SeedlessDS, at full speed in the common 2D and 3D titles, with Nano's layout, hotkeys and Button Map as on Android.
- A card moved between an Android device and a Linux device keeps the DS in-game saves kept beside the games (SeedlessDS's default, `_SaveLocation` 0), and the states too (OA-53, OA-55).
- The Linux image ships no DS emulator without a redistribution grant.

## Open questions

1. **Which fork holds the frontend.** Options: (a) the frontend in the app fork `KristopherTadlock/SeedlessDS` under `linux/`, the platform layer in SeedlessDS-Core; (b) both in SeedlessDS-Core, a `linux/` frontend there, copying the assets and `ra_client.c` it needs from the app. Default and recommendation: (a), because the core's README defines it as a library owned by the app's integration, the app's README already plans a Linux frontend, and the frontend and item 21's screens need the app's assets and settings model.
2. **The core the platform layer is based on.** Default: e5cd9c1's line (the fork's). If device check 6b fails, base it on 51443c7f (Android 1.0.1's core) instead, carrying the EEPROM fix only if it does not change detection for saves Android made.
