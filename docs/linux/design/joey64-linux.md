# thimsy-os integration: the Joey64 package, definitions, hotkeys, first run and Nano's seams

> Design only. The thimsy-os side of the Joey64 Linux port, designed as item 15 of 15 in Kristopher's Joey64 fork ([KristopherTadlock/Joey64#17](https://github.com/KristopherTadlock/Joey64/pull/17); the plan is [#2](https://github.com/KristopherTadlock/Joey64/pull/2)). No code in this PR. References such as `00-plan :N` and "item N" are to that fork's `docs/linux/design/` on branch `linux/15-thimsy-os`; thimsy-os references are to this repository.

This doc lives in the Joey64 fork but designs three thimsy-os PRs, T1, T2 and T3. As Kristopher decided for SeedlessDS (thimsy-os #138: "all SeedlessDS Linux code ... lives in the owner's fork, and thimsy-os only packages the build", 00-plan `:46-50`), every line of Joey64 is in this fork, and thimsy-os gets only a package, emulator definitions, a hotkey profile, a first-run seed, Nano's path seams and (T3) the Vulkan driver Joey64's parallel-RDP needs on RK3566. The shape follows thimsy-os's `docs/linux/design/parity-17-seedlessds-linux.md` sections 4 and 5. thimsy-os references are to `linux-next` at 6355ac2. T1, T2 and T3 target `linux-next`, where the Joey64 and SeedlessDS changes go; thimsy-os's main branch is frozen (Kristopher, 2026-12-21). This design is opened in thimsy-os as a draft design PR against `linux-next` (open question 2).

## Problem

On Android (nano-144) Joey64 is the default Nintendo 64 emulator. The pieces, all in thimsy-os:

- **Install and default.** Medium and Heavy install the upstream v0.2.14 APK pinned by SHA-256 (`OWNER_DECISIONS_45.md:912-916`, joey64-3); Light has no N64 emulator (`:938`, joey64def-1). Nano starts each N64 and 64DD game in Joey64 with `VIEW` and `{file.uri}` (`:935-937`), and the user can also open Joey64 itself from its app icon. `README.md:88-100` describes the result.
- **Hotkeys.** `mods/hotkeys/joey64.json` presses F2 (save), F4 (load), F6 (fast-forward, toggle) and F8 (quit, then `exit` after 5 s) on the virtual keyboard (`mods/hotkeys/joey64.json:1-14`; `HOTKEYS.md:275`). Joey64 matches hotkeys by key code, so the first-run hook seeds those four as hotkeys that need no hotkey button and moves Quit off Select + Start, which is Thimsy's own chord (`OWNER_DECISIONS_45.md:964-969`, joey64def-5).
- **First run.** `mods/joey64-first-run.hook`, installed by `mods/49-joey64-first-run.sh`, answers Joey64's first-run questions for a profile that has never run: `files/controls/all.json` by position, `hotkeys.json` with F2/F4/F6/F8 and `quitTo` Exit, `toggleface.done` (`joey64-first-run.hook:143-184`); the ROMs folder and, with a microSD card, the data folder `emulator_config/joey64` on the card through Nano's `uri_grant`, written into the launcher DataStore and `shared_prefs/data_folder.xml` (`:186-243`); never for a used profile (`:190-191`) or through a link (`:194-200`). The script says "Nothing for Linux: Joey64 is an Android app" (`49-joey64-first-run.sh:9-10`).
- **Settings on the card.** Keep Emulator Files on microSD keeps `shared_prefs` and the `files/` settings folders on the card (`nano/NanoEmuSync.cpp:48-57`; joey64def-6, `OWNER_DECISIONS_45.md:971-976`).
- **Not done on Android.** No Button Map reader: `readEmulator` has none for `joey64` (`nano/NanoButtonMapReaders.cpp:2798-2821`; `readM64PlusFz` at `:2526` is the shape), so the map says "not mapped" (joey64def-4, `OWNER_DECISIONS_45.md:961`; `TODO.md:115`). No BIOS slot: Joey64 reads its 64DD IPL from a folder picked in Joey64 (joey64-4, `OWNER_DECISIONS_45.md:918-921`; `BIOS.md:672`, `:1112`).

On Linux there is no Joey64 at all: "Thimsy Base has no Joey64 (an Android app). The Linux N64 question (standalone mupen64plus or a core) is unchanged and open" (joey64def-7, `OWNER_DECISIONS_45.md:978-979`). The image's N64 default is the `mupen64plus_next` core "standing for Joey64" (`linux_handheld_plan.md:648`, `:684`, `:706`; `mods/emulators/retroarch.json:42`), with the Mupen64Plus standalone as a pick (`mods/emulators/mupen64plus.json`). No definition opens `n64dd`. Nano knows `joey64` only as an N64 emulator name (`nano/NanoButtonMap.cpp:738`) and an Android package.

The facts Linux adds:

- Today's image gives RK3566 Panfrost GLES and no Vulkan (`docs/linux/DECISIONS.md:78-83`, D11: "Vulkan stays off on RK3566 and H700"; `linux/configs/fragments/gpu-panfrost.fragment:1-2`, `:10`), and Thimsy's SDL2 is built GLES-only without Vulkan (`linux/package/thimsy-sdl2/thimsy-sdl2.mk:64-66`, `:79`). Kristopher decided on 2026-12-21 to plan for Vulkan there (plan open question 2, open question 5 below): T3 turns Mesa's PanVK on so Joey64 can run parallel-RDP, as Android's RG353P does. Until T3 lands, and wherever its driver is unusable, Joey64 runs GLideN64 (item 11).
- Thimsy's SDL2 links the overlay's plane hook (`thimsy-sdl2.mk:53`, `:68`), so a program on the system SDL2 can use `hook: linked`.
- The ARC-S has 1 GB and the ARC-D 2 GB (00-plan `:161-170`). Linux images are Small, and Medium on 2 GB devices (`docs/linux/DECISIONS.md:92-97`, D12).
- On Linux the boot card holds the data partition (`/storage`) and the games drive (`docs/linux/DECISIONS.md:298`, I7; `:76`, I44), and the card sync does not run because "Linux keeps no app-private copies" (`docs/linux/DECISIONS.md:1651`, W37-docs-6; `docs/linux/FEATURE-GAPS.md:181`, Q-23).
- Hotkey key presses go out on padd's "Thimsy Keys" uinput keyboard, which a game reads through SDL as a keyboard (`docs/linux/DECISIONS.md:2411`, CU-PADD-ROUTER-4), and Thimsy Keys always declares F1 to F12 (`:2420`, CU-PADD-ROUTER-13).

## Goal

On the RG ARC-D and ARC-S, Nano starts each N64 and 64DD game in Joey64 from the image's package, and Joey64's own library is an Applications entry, as on Android; the universal hotkeys, the first-run answers, the Button Map and the BIOS installer work for Joey64; a card moved between an Android device and a Linux device keeps Joey64's saves and states. thimsy-os carries no Joey64 source.

## Shared core and platform layers

thimsy-os follows the same rule as the Joey64 fork: one shared implementation, with each platform supplying only a path or an operating-system step. On Joey64's side every file Nano writes or reads (`controls/all.json`, `hotkeys.json`, the launcher DataStore, the data folder) is read by Joey64's shared core on both builds, with Android key codes on both. On Nano's side the Button Map reader, the BIOS catalog row, the hotkey profile and the first-run seed logic are each one piece of code that serves the Android firmware and the Linux image, and Linux adds path seams and a launch step instead of copies.

| Piece | Shared core | Android layer | Linux layer | Why platform-specific |
|---|---|---|---|---|
| Joey64 itself | the fork's shared core (items 1 to 14) | the APK, pinned by SHA-256 (joey64-3) | item 14's tarball in `linux/package/joey64` | the package format; thimsy-os carries no Joey64 code |
| Controls and hotkeys Joey64 reads | `ControlsStore` and the hotkey model in the fork's `shared/src/jvmCommonMain` (`ControlsStore.kt:7-18`), Android key codes in both files | Android key events | item 5's SDL keyboard and pad translation to the same codes | where input events come from |
| Button Map reader | `readJoey64` in `nano/NanoButtonMapReaders.cpp`, one reader for both builds | `ReaderPaths::joey64Files` empty: `/data/data/com.joeysretro.joey64/files` | `ButtonMapPaths.cpp` sets `<config.home>/files` | only the folder differs |
| First-run seed | a new `mods/joey64/seed.sh`: the DataStore protobuf writer (`joey64-first-run.hook:48-87`), the controls, hotkeys and `toggleface.done` writer (`:143-184`), and the used-profile and link guards (`:189-200`) over the paths its caller passes | `mods/joey64-first-run.hook` keeps the folder grants (`:89-123`), the card finder (`:125-141`), the `content://` URIs, `data_folder.xml`, ownership and SELinux labels; `49-joey64-first-run.sh` puts `seed.sh` and the hook into `setup.sh` | `linux/package/joey64/first-run.sh`: the games drive, plain paths, item 4's `rom_folders_linux` and `data_folder_linux` keys (`04-platform-actuals.md:183`), the rc step | Android grants folders through Nano's bridge because Joey64 has no storage permission; Linux writes plain files |
| Hotkey profile | `mods/hotkeys/joey64.json` (F2, F4, F6, F8) | used as it is | `mods/hotkeys/linux/joey64.json` changes only quit's timeout, merged by `linux/tools/hotkey_profiles.py` (`thimsy-hotkeys.mk:28-30`) | Linux's longer quit save |
| 64DD BIOS slot | `SLOT_JOEY64` and `IPL_JPN.n64` in `NanoBiosCatalog` (shared) | no folder, so the installer skips it (`BIOS.md:1112`) | the definition's `bios` dir | Android keeps Joey64's own picker |
| Emulator name and default system | `{"joey64", "n64"}` (`NanoButtonMap.cpp:738`) | same | same | nothing platform-specific |
| Emulator definitions | `mods/emulators/joey64.json`, schema 1, with Android's package name in `packages` | not installed on Android yet (`mods/emulators/README.md:13-15`) | installed by `thimsy-emulators` | Android does not read definitions yet |
| Settings on the card | the data folder layout Joey64 writes on both (D7) | `NanoEmuSync` card copy | none: settings are on the data partition | Android keeps app settings in internal storage |
| Vulkan for parallel-RDP | item 11's probe and renderer rules in the fork's shared core | the device's own driver and Joey64's bundled ones | T3: PanVK in the Panfrost GPU pack, the Vulkan loader, SDL2 built with Vulkan | the image's Mesa build is thimsy-os's; Joey64 only reads what the probe finds |

Shared-core share (an estimate from this design's file list, T1 and T2; T3 is about 20 lines of configuration and tests and no code): about 260 lines shared (`readJoey64`, about 120 lines of C++; `seed.sh`, about 100 lines moved out of the Android hook; the BIOS slot's cases, about 20; the shared hotkey profile, unchanged), against about 200 lines of Linux layer (the package recipe, `first-run.sh` without the writers, the two definitions, the Linux hotkey file, two lines in `ButtonMapPaths.cpp`) and about 5 changed lines of Android layer (`49-joey64-first-run.sh` and the hook's removed functions). More than half is shared.

## Scope

- **T1, package and launch:** `linux/package/joey64/`, `features/joey64.fragment`, `mods/emulators/joey64.json` and `joey64-app.json`, `mods/hotkeys/linux/joey64.json`, the Linux first-run seed, the profile defaults, docs.
- **T2, Nano's seams:** the Button Map reader `readJoey64`, its Linux path, the `joey64` BIOS slot, tests.
- **T3, Vulkan for Joey64 on RK3566:** Mesa's PanVK in the Panfrost GPU pack, the Vulkan loader, thimsy-sdl2 built with Vulkan, the opt-in in Joey64's definitions if Mesa needs one, and the D11 amendment entry (section 11).
- Device checks on ARC-D and ARC-S.

## Not in scope

- All Joey64 code, the tarball, the CLI and its exit codes: items 1 to 14, item 14 for the package this item consumes.
- Joey64's renderer choice and its Vulkan device checks: item 11 owns them; T3 only makes the driver available.
- Vulkan for any other program on Thimsy (RetroArch's video driver, standalone emulators, gamescope, the global shaders' `custom-vk`), and Vulkan on H700: each stays on GLES unless decided separately.
- Move Emulator Files to microSD for Joey64 (not done on Android either, joey64def-6, `OWNER_DECISIONS_45.md:974`), an ES-DE entry (joey64def-3), and moving an updated device's saved N64 player (joey64def-1): Android has none of these, so Linux matches by not having them.
- A Joey64 BIOS slot on Android: `BIOS.md:1112` keeps Android untouched; T2's slot has no Android folder.
- Converting the `mupen64plus_next` core's N64 saves: Joey64's own RetroArch import (item 7) reads them.

## Proposed design

### 1. Where the code lives

- **Joey64 fork:** everything Joey64 runs, including the CLI, exit codes, probe and tiers (item 14). No thimsy-os name, path or property appears in Joey64 code (port design non-goals).
- **thimsy-os:** the package recipe, two definitions, one Linux hotkey profile, the first-run seed script (its writers shared with Android's hook, section 6), Nano's reader and slot, and T3's Mesa, loader and SDL2 settings. No `tools/joey64/`.

### 2. T1: the Buildroot package `linux/package/joey64/`

A `generic-package` that installs item 14's tarball:

- `JOEY64_VERSION` is the fork's tarball version (`<versionName>-linux.<n>`), `JOEY64_SITE` the fork's release download folder, `JOEY64_SOURCE = joey64-$(JOEY64_VERSION)-linux-aarch64.tar.zst`, its SHA-256 in `joey64.hash` (`BR2_DOWNLOAD_FORCE_CHECK_HASHES=y`, `linux/configs/fragments/common.fragment:20`). This is how Android pins the APK (joey64-3); open question 3, decided by Kristopher on 2026-12-21, keeps it that way rather than building from source. The fork's releases carry such a tarball for every tagged version from the first release on (item 14 section 11, its open question 1 decided by Kristopher on 2026-12-21), so T1 has one to pin as soon as the fork makes its first release.
- `JOEY64_ACTUAL_SOURCE_TARBALL` and `JOEY64_ACTUAL_SOURCE_SITE` name the fork's source archive at the tarball's commit (from the tarball's `SOURCE.txt`, item 14 section 5), so `legal-info` keeps the corresponding source, as parity-17 section 5 keeps the pinned git tarball. The bundled core's source is named separately in `SOURCE.txt`; with joey64-core (plan open question 4) that is joey64-core's public repository at the commit item 14 records, with the core's source archive attached to the release (item 14's risks).
- `JOEY64_LICENSE = GPL-3.0-or-later (Joey64), GPL-2.0-or-later (mupen64plus core), GPL-2.0 with Classpath-exception-2.0 (JRE), Apache-2.0 (Compose, Kotlin, Skiko, vosk, sqlite-jdbc), MPL-2.0 (librashader), BSD-3-Clause (Skia, miniupnpc, libnatpmp), MIT and others`, from the tarball's `share/joey64/licenses/`; `JOEY64_LICENSE_FILES` lists that folder's files.
- Updates: the package sets nothing about them. Joey64 keeps its own update check inside the image (item 12 section 8; its open question 3, decided by Kristopher on 2026-12-21: no marker file, no launch flag), so when the fork publishes a version newer than the pinned one, Joey64 shows its notify-only pop-up and About's update rows as a tarball a user unpacked would. The image keeps the pinned version until T1's pin moves; Joey64 never replaces files under `/usr/lib/joey64`.
- Install: unpack into `$(TARGET_DIR)/usr/lib/joey64/`, link `/usr/bin/joey64` to `/usr/lib/joey64/bin/joey64`, and install the seed script (section 6) as `/usr/share/thimsy/joey64/first-run.sh` with its rc step.
- `Config.in`: `depends on BR2_aarch64`, `BR2_TOOLCHAIN_USES_GLIBC`, `BR2_PACKAGE_HAS_LIBEGL`, `BR2_PACKAGE_HAS_LIBGLES`, `BR2_PACKAGE_THIMSY_SDL2`; `select BR2_PACKAGE_ALSA_LIB` and libgbm through mesa3d, as `linux/package/mupen64plus/Config.in` does for its needs. The JRE is the tarball's, under `/usr/lib/joey64/jre` (open question 4, decided); no Buildroot `openjdk`.
- `JOEY64_DEPENDENCIES` is empty at build time (nothing is compiled); a post-install check runs `readelf -d` on every ELF in the tree and fails when a `DT_NEEDED` library is neither in the tree nor in `$(TARGET_DIR)` (the same rule as item 14's `check-linux-deps.py`).
- `features/joey64.fragment` selects it in every tier (one superset image per device, D12); devices that should not show it are hidden by the definition (section 4).

### 3. T1: the emulator definitions

`mods/emulators/joey64.json`, shaped like `mupen64plus.json` and parity-17 section 4:

```json
{
  "schema": 1, "id": "joey64", "name": "Joey64", "kind": "standalone",
  "packages": ["com.joeysretro.joey64"],
  "systems": ["n64", "n64dd"],
  "extensions": [".z64", ".n64", ".v64", ".ndd", ".d64", ".zip", ".7z"],
  "config": {"home": "/storage/.config/joey64"},
  "bios": [{"slot": "joey64", "dir": "{card}/emulator_config/joey64/bios",
            "no_card_dir": "/storage/.local/share/joey64/bios"}],
  "defaults": [{"system": "n64"}, {"system": "n64dd"}],
  "launch": {"linux": [{
    "id": "joey64", "name": "Joey64",
    "argv": ["/usr/bin/joey64", "{file.path}"],
    "env": {"HOME": "/storage"},
    "hook": "linked", "display": "kms", "sdl": true,
    "rotation": {"mode": "sdl"},
    "first_frame_timeout_s": 60,
    "close": {"step": "sigterm", "grace_ms": 15000},
    "exit_key": "hotkey+start"
  }]},
  "notes": ["..."]
}
```

- `packages` lets Android's names find it (`emulator-def.schema.json:13`), so Nano's per-game picks and `defaultSystemFor` (`NanoButtonMap.cpp:738`) apply.
- `extensions` are Android's N64 line (joey64def-1, `OWNER_DECISIONS_45.md:936`) and match item 14's accepted files.
- `config.home` and the `no_card_dir` assume item 4 puts Joey64's settings under `$XDG_CONFIG_HOME/joey64` and its default data folder under `$XDG_DATA_HOME/joey64` (port design §7.5), with `HOME=/storage` as every other definition sets. If item 4 names other folders, these two strings follow it.
- `hook: linked`: the tarball uses the system `libSDL2-2.0.so.0` (item 14 section 5), which is Thimsy's with the hook linked in (`thimsy-sdl2.mk:53`, `:68`; schema `:150`).
- `rotation: sdl`: Joey64's launcher mode presents through SDL and its game mode rotates in the renderers' post passes (port design §4.5); the ARC panels are landscape 640x480, so nothing turns there. Portrait panels are a device check for a later family.
- `first_frame_timeout_s: 60` (schema `:174`, default 20): a cold JVM start comes before the first frame, and the Ask popup of Continue on Play is drawn before the game. Item 1's ARC-S cold-start number sets the final value.
- `close: sigterm, grace_ms 15000` (schema `:179-183`): item 14's launch script forwards SIGTERM to the JVM and item 3 writes the recovery state and save RAM before exiting, with no quit save (item 3's open question 1, decided by Kristopher on 2026-12-21). A state write on an SD card can take seconds (Android measured a quit save's write at 8 s on a Thor's card, `MainActivity.kt:4467-4469` in the fork); 15 s leaves room before the stage's SIGKILL.
- `exit_key: hotkey+start`: Thimsy's quit chord, which presses F8 (section 5); Joey64's own Select + Start no longer quits a seeded profile.
- Exit codes (item 14 section 2) reach the stage's log; 0 is a normal end, 3 a game that did not start, 5 a display failure, 70 a crash.

`mods/emulators/joey64-app.json`, kind `app` (schema `:12`), so Nano lists Joey64 in Applications as it lists PortMaster (`mods/emulators/README.md:31-33`): `argv ["/usr/bin/joey64"]`, the same `env`, `hook`, `display`, `sdl`, `rotation`, `close`, and `first_frame_timeout_s: 60`. Joey64's library then starts games through item 3's mode switch inside the same process tree, which the stage keeps as one launch.

Both entries match Android, where Nano starts each game in Joey64 and the user can also open Joey64 from its icon.

### 4. T1: which profiles get Joey64

Plan open question 3, repeated here as open question 1, decided by Kristopher on 2026-12-21: (b), Joey64 everywhere, the light profile included. T1 builds (b); (a) stays below as the option not taken. The definitions express each answer without a profile key, since the schema's `devices` block has families and `min_ram_mb` only (`emulator-def.schema.json:61-69`), and Linux's profiles are chosen by RAM (D12):

- **(a) Match Android (Light has no N64 emulator):** `joey64.json` and `joey64-app.json` carry `"devices": {"min_ram_mb": 1536}`, so the 1 GB ARC-S neither shows nor defaults to Joey64, and `retroarch.json:42` stays the n64 default there. On 2 GB devices the `defaults` entries win, since a default with a `devices` block that allows the device wins over one without (`emulator-def.schema.json:91`). The value 1536 sits below what a 2 GB device reports in `ro.thimsy.device.ram_mb` (`nano/platform/linux/Emulators.cpp:499`) and above a 1 GB one; `emulators_test.cpp` pins both.
- **(b) Joey64 everywhere:** no `devices` block; `retroarch.json:42`'s n64 default line is removed, and `mupen64plus_next` stays a pick, as parity-17 removed the interim `melondsds` default.

`n64dd` gets Joey64 as its default in both: no other Linux definition opens it, and Android makes Joey64 the first 64DD player (joey64def-1, `OWNER_DECISIONS_45.md:937`).

### 5. T1: the hotkey profile, and how F keys reach Joey64

`mods/hotkeys/linux/joey64.json` changes the shared profile for Linux (`mods/hotkeys/linux/README.md`: `definitions`, `actions`, `note`):

```json
{
  "id": "joey64",
  "definitions": ["joey64", "joey64-app"],
  "actions": {
    "quit": {"driver": "key", "key": "F8", "then": "exit", "timeout_ms": 10000}
  }
}
```

- Save F2, load F4 and fast-forward F6 (toggle) stay the shared profile's (`mods/hotkeys/joey64.json:7-9`), as `HOTKEYS.md:275` lists them. `joey64-app` is listed so the keys work in a game started from Joey64's own library.
- Quit's `timeout_ms` grows from 5000 to 10000 because the JVM's quit save takes longer on a card (section 3); `exit` then runs the stage's close with its own 15 s grace.
- No `provision`: Joey64's settings are JSON, which provisioning has no format for (joey64def-5, `OWNER_DECISIONS_45.md:968`). The first-run seed sets the keys, as on Android.

**The path of a key.** padd's router presses `KEY_F2` on Thimsy Keys (CU-PADD-ROUTER-4, `docs/linux/DECISIONS.md:2411`). SDL reads Thimsy Keys as a keyboard and gives Joey64 `SDL_KEYDOWN` with `SDL_SCANCODE_F2`. Item 5's translator turns SDL keyboard events into Android key codes, as every Linux event is (00-plan `:150-153`: "each shell translates its own events into these codes"): F2 is 132, F4 134, F6 136, F8 138. Item 9's hotkey dispatch matches those against `hotkeys.json`, where the seed put `"Save": 132`, `"Load": 134`, `"FastForward": 136`, `"Quit": 138` in `alone` (`joey64-first-run.hook:174-180`). So the same `hotkeys.json` works on both platforms. Item 5 must route keyboard events from any keyboard device, not only pads, into hotkey matching while a game runs; device check 5 proves it. On Android this was never proven either (joey64def-8, `OWNER_DECISIONS_45.md:982`).

### 6. T1: first-run seeding on Linux

Android seeds through a SAF grant because Joey64 has no storage permission. On Linux there are no grants: the seed writes plain files.

- **Script.** `linux/package/joey64/first-run.sh`, installed as `/usr/share/thimsy/joey64/first-run.sh`, run by a deferred rc step `D65joey64` after `D60firstboot` (which makes the games drive, `linux/board/common/rootfs-overlay/etc/init.d/deferred/D60firstboot`). It returns at once on every later boot.
- **Guards, as Android's.** It does nothing when Joey64's launcher DataStore file exists in item 4's folder (a used profile, `joey64-first-run.hook:190-191`), or when any path it would write is a link (`:194-200`).
- **Controls.** `<config>/files/controls/all.json`, `hotkeys.json` and `toggleface.done` with the same bytes as the Android hook's (`joey64-first-run.hook:143-184`): N64 A on the bottom button (k96), B on the left (k99), Z on L2, C buttons on the right stick, F2/F4/F6/F8 alone, `quitTo` Exit. The codes are Android's on both platforms, and Thimsy Gamepad presents by position, so the bottom button is BUTTON_A after item 5's translation as on Android. The `"device": {"kind": "builtin"}` entry needs item 5 to treat Thimsy Gamepad (padd's player-1 pad) as player 1's built-in pad; device check 4 proves it. Where Linux keeps a player's controller choice is the separate controller binding work's, not this design's (Kristopher, 2026-12-21: platform-local, off the SD card; 05 §5); the seed's `device` entry follows that work when it lands.
- **Folders.** On a boot card with a games drive (`/storage/<serial>`, found as `D60firstboot` and `CU-ESDE-STORE-2` find it, `docs/linux/DECISIONS.md:2267`): the ROMs folder `<games drive>/ROMs/n64` (Linux's library is the games drive, I44) and the data folder `<games drive>/emulator_config/joey64`, made when missing, with `import_asked` and `data_asked` set, written in item 4's DataStore file under the keys item 4 defines for Linux folder references (D7: folder references are per platform). `setup_done` stays unset, so Joey64 still offers the RetroAchievements sign-in, as Android leaves it (`joey64-first-run.hook:37`). With no games drive (an eMMC boot) only the controls are written and Joey64 asks for its folders once, as Android without a card (`:34-35`).
- **Format.** The DataStore file is androidx Preferences protobuf on both platforms (D7), so both platforms use the same writer, and the existing `tests/unit/test_joey64.py` parser checks the result.
- **One seed logic for both (changed for the shared core, rather than copying the hook's writers into the Linux script).** The platform-neutral functions of the Android hook move into `mods/joey64/seed.sh`: `joey64_byte`, `joey64_vlen`, `joey64_varint`, `joey64_pb_put` (`joey64-first-run.hook:48-87`), `joey64_controls` (`:143-184`), and a guard `joey64_seed_guard DATASTORE PATH...` that returns at once for a used profile or a link (`:189-200`). Android: `49-joey64-first-run.sh` writes `seed.sh` followed by the hook into the setup steps (`cat` in place of the `cp` at `49-joey64-first-run.sh:43`), and the hook keeps only `joey64_uri_grant`, `joey64_card` and its `joey64_first_run` with the Android paths, URIs, ownership and labels, so the Android result is the same bytes. Linux: `linux/build.sh` packs `mods/joey64` as `joey64-seed-<sha>.tar.gz` (`archive - joey64-seed mods/joey64`, as it packs the RetroArch presets, `linux/build.sh:345`, which `retroarch.mk:54-56` unpacks), the joey64 recipe installs `seed.sh` beside `first-run.sh`, and `first-run.sh` sources it and adds only the games drive, the plain paths and item 4's Linux keys. `seed.sh` uses only POSIX shell with `local`, which both Android's setup shell (the hook uses it today) and the image's BusyBox shell (`linux/configs/fragments/common.fragment:41`) run.

### 7. T1: settings and data on the card

- **Data folder.** `emulator_config/joey64` on the card holds saves, states, screenshots, cheats, box art and `bios/`, in the layout Android writes (D7). A card moved between an Android device and a Linux device keeps them; each platform keeps its own folder reference.
- **Keep Emulator Files on microSD.** Not needed on Linux, and T1 adds nothing for it. The card sync exists on Android because app settings live in internal storage; on Linux `/storage/.config/joey64` is already on the boot card's data partition (I7), and Nano's sync does not run there (W37-docs-6). `NanoEmuSync.cpp:48-57` stays Android's. The one difference: Restore Default Settings erases the data partition and keeps the games drive (`docs/linux/DECISIONS.md:1544`, OQ-RESET), so it resets Joey64's settings and keeps its saves, where Android's card copy would bring the settings back. A DECISIONS entry records this.
- **Size.** The data partition is 256 MiB (`docs/linux/DECISIONS.md:1827`, CU-W40-D9b-1). Box art and the BIOS copy belong to the data folder on the games drive; device check 12 measures what Joey64 puts on the data partition after a 500-game scan.

### 8. T1: low memory on the ARC-S

- A Nano launch runs `/usr/bin/joey64 <file>`, which starts the JVM straight in game mode: no launcher JVM ever exists for that launch (item 3, item 14 section 4).
- From Applications, the launcher-mode JVM exits before the game-mode JVM starts (item 14's mode loop), so one JVM is resident while a game runs (port design `:634-637`).
- On 1 GB Joey64 runs in the constrained tier (item 14 section 7). Device check 7 records RSS with `ps` during a game and watches the kernel log for the OOM killer over 30 minutes.

### 9. T2: the Button Map reader

- `bmap::ReaderPaths` (`nano/NanoButtonMap.h:371-410`) gains `std::string joey64Files;` ("": Android's `/data/data/com.joeysretro.joey64/files`). Linux's `ButtonMapPaths.cpp` sets it to `<config.home>/files` (a constant beside `kPpssppMemstick` and the others, `nano/platform/linux/ButtonMapPaths.cpp:43-48`).
- `readJoey64(const ReaderEnv&, const Context&)` in `NanoButtonMapReaders.cpp`, dispatched from `readEmulator` beside `mupen64plus-fz` (`:2812`), declared in `NanoButtonMapReaders.h` beside `readM64PlusFz` (`:73`). It reads `controls/all.json` and, for the game being played, `controls/games/<save name>.json`'s `own` rows (Joey64's layout, `shared/src/jvmCommonMain/kotlin/com/joeysretro/joey64/controls/ControlsStore.kt:7-18`; the save name is the file name without its extension, `app/src/main/java/com/joeysretro/joey64/states/GameStates.kt:870`). Player 1's `buttons` hold `k<code>` and `a<axis>+`/`a<axis>-` (`ControlsModel.kt:50-60`), always Android codes, so one reader serves both builds and ignores `ReaderPaths::sdlPads` (`NanoButtonMap.h:404`), as parity-17 makes SeedlessDS's key map the Android-code exception. Codes map to the pad's buttons through the same Android key table `readSeedlessDs` uses. No file: Joey64's position defaults (joey64def-4, `OWNER_DECISIONS_45.md:957`) as `Source::kDefaults`. Player 1's device `none`: `kNotMapped`, "Joey64 > Settings > Controls". On Linux, where player 1's controller choice is read from is the controller binding work's (05 §5). Read limit 1 MiB, as the other readers.
- The emulator name is `joey64` on both builds through the hotkey profile's id, so `defaultSystemFor` (`NanoButtonMap.cpp:738`) needs no change. This closes joey64def-4's "Not done" on Android too, since the reader is shared; `TODO.md:115` changes from "not mapped" to "shows Joey64's binds".

### 10. T2: the 64DD BIOS slot

- `linux/schema/emulator-def.schema.json:54`: `joey64` joins the slot enum.
- `nano/NanoBiosCatalog.h:53-70`: `SLOT_JOEY64` before `SLOT_KIND_COUNT`. `NanoBiosCatalog.cpp:174-175`: the 64DD IPL row gains `S(SLOT_JOEY64, "IPL_JPN.n64")`, the name Joey64's own import gives the Japan v1.2 IPL (`app/src/main/java/com/joeysretro/joey64/launcher/storage/BiosImport.kt:29`) and the first name it looks for (`BiosSync.kt:21`). The slot's package, label and text functions (`NanoBiosCatalog.cpp:864`, `:885`, `:907`, `:928` show `SLOT_MUPEN`'s) get Joey64 cases; the firmware gives the slot no folder, so Android's installer skips it and `BIOS.md:1112` stays true.
- On Linux the worker writes to the definition's `bios` dir, `{card}/emulator_config/joey64/bios`: the data folder's `bios/`, which Joey64 copies to the core's system folder before a disk starts (`CLAUDE.md:65` in the fork). A user who moved Joey64's data folder elsewhere picks the IPL in Joey64 as before.
- `BIOS.md:672` gains "On Linux, setup's installer puts it in Joey64's data folder".

### 11. T3: Vulkan for Joey64 on RK3566

Kristopher's answer to plan open question 2 (2026-12-21, "Plan for Vulkan") is that Joey64 should run parallel-RDP on the ARC, as the RG353P does on Android. That needs a Vulkan driver in the image, which D11 keeps off today. D11 is the thimsy-os owner's decision; Kristopher's answer is his direction for it, and T3 is the change that carries it out once the owner amends D11.

**Its own PR, not a section of T1**, for three reasons: it changes the GPU pack and the SDL2 that every program on every Mali card loads, so it needs its own review and its own stability gate (Q12's shape, below); Joey64 works without it (item 11 falls back to GLideN64), so T1 must not wait for it and T3 can land before or after T1; and if the gate fails, T3 is reverted alone without taking Joey64 out of the image.

What T3 changes, scoped to what Joey64 needs:

- **Mesa.** `linux/configs/fragments/gpu-panfrost.fragment:10` becomes `BR2_PACKAGE_MESA3D_VULKAN_DRIVER_PANFROST=y` (Mesa's PanVK), and its header comment (`:1-4`) says Vulkan is built for Joey64. Upstream Mesa builds PanVK for Bifrost v6 and v7 (`PANVK.md:22`), which covers the G52. PanVK uses the same host-built shader library tools as Panfrost's GL driver, so no target LLVM is added (inferred from the fragment's `:2-4`; the build proves it).
- **Vulkan loader.** `BR2_PACKAGE_VULKAN_LOADER=y` in the same fragment (Buildroot's Khronos loader, `libvulkan.so.1`, inferred package name). `gpu_pack.py` already moves Mesa's Vulkan driver and its ICD file into the pack (`linux/package/thimsy-gpu-pack/src/gpu_pack.py:61-62`, `usr/lib/libvulkan_*.so*` and `usr/share/vulkan/**`), so `libvulkan_panfrost.so` and its ICD JSON go into `gpu-panfrost.erofs` with no pattern change, and the loader (no underscore in its name) stays in the tier root (D25, `docs/linux/DECISIONS.md:172-177`).
- **SDL2.** `linux/package/thimsy-sdl2/thimsy-sdl2.mk:79` becomes `-DSDL_VULKAN=ON`, so `SDL_Vulkan_LoadLibrary` and `SDL_Vulkan_CreateSurface` work on KMSDRM through the driver's `VK_KHR_display` (the surface item 3 asks for, port design §7.7). The comment at `:63-66` changes to match. SDL2 has no Vulkan `SDL_Renderer`, so the reason the recipe keeps desktop GL off (`:64-65`, an unturned renderer) does not apply (inferred). SDL2 opens the loader at run time, so no `DT_NEEDED` is added (inferred; the package's `readelf` check confirms). `thimsy-sdl3` stays without Vulkan.
- **The opt-in.** If the Mesa version in the image refuses PanVK on Bifrost unless told otherwise (thimsy-os found it refusing, `docs/linux/overlay.md:269`; the cause, Mesa's opt-in for chips it calls non-conformant, is inferred), T3 sets that opt-in in `joey64.json`'s and `joey64-app.json`'s `env` only, never in the pack's `DRIVER_ENV` (`gpu_pack.py:70-73`), which every program gets. So only Joey64 sees a Vulkan device, and removing that one line turns Vulkan off for Joey64 again, which item 11's probe answers with GLideN64.
- **Other programs.** No other definition, RetroArch configuration or Nano code changes; they keep GLES, and a test pins that none of them names Vulkan.
- **The D11 amendment** (a `docs/linux/DECISIONS.md` entry beside D11, for the owner to record): "Vulkan is on for Joey64 on RK3566 (Mesa's PanVK in the Panfrost pack, the Vulkan loader, SDL2 with Vulkan), at Kristopher's direction of 2026-12-21; every other program keeps GLES unless decided separately; H700 is unchanged. Would change it: T3's A/B below." D11's own text (Panfrost against libmali, the tie-break) is unchanged.
- **Stability gate, in Q12's shape** (`docs/linux/DECISIONS.md:85-90`): on each ARC model, Joey64 with parallel-RDP on PanVK against Joey64 with GLideN64 on Panfrost, the same game 30 minutes each, 20 suspend and resume cycles and 10 cold boots per renderer; counted: crashes, GPU hangs and kernel faults, visible rendering errors, failed resumes. PanVK stays on for Joey64 only if it fails no more often than GLideN64; else the opt-in (or the driver) is removed and Joey64 plays GLideN64 until a newer Mesa. Performance and first frame are item 11's device check 12.

### 12. Docs in thimsy-os

- `README.md:88-100`: the Linux sentence ("Android only: not on the Linux build") becomes the Linux behaviour: Joey64 as the N64 default on every device (open question 1), the hotkeys, the data folder on the games drive, the Applications entry, and the fork build's not-official notice (item 14 section 11).
- `HOTKEYS.md:275`: the row covers both builds, with Linux's 10 s quit timeout.
- `docs/linux/DECISIONS.md`: CU-JOEY64-LINUX entries (code location, the definitions and defaults, the key path, the first-run seed, the card-sync difference, the BIOS slot, Joey64's own update check staying on in the image), superseding joey64def-7's "no Joey64 on Linux".
- `linux_handheld_plan.md:648`, `:684`, `:706`: the N64 rows name Joey64 on Linux.
- `TODO.md`: the device checks below, beside `:102-115`.

## Dependencies

- Item 14: the tarball, the CLI, exit codes and the not-official naming. Items 3, 4 and 5 through it: SIGTERM handling with the recovery state and save RAM written (no quit save), the folder names and DataStore keys, keyboard events into hotkey matching and Thimsy Gamepad as the built-in pad.
- Item 11: the renderer rules on RK3566 and GLideN64 as the fallback; its Vulkan device checks (11 to 16) run on T3's image.
- T3 for Vulkan on the ARC: thimsy-os's owner amending D11 for Joey64 (section 11). T1 and T2 do not depend on it.
- thimsy-os: D11 (amended by T3) and its Q12 protocol, D12, D25's GPU packs, I7 and I44, W37-docs-6, CU-PADD-ROUTER-4 and -13, the emulator definition schema, `NanoButtonMapReaders`, `NanoBiosCatalog`.
- Parity-17 (SeedlessDS on Linux) touches the same schema slot enum and `ReaderPaths`: merge order only.
- The fork's first release with a Linux tarball must exist before T1 pins it; item 14 publishes one with every tagged version from the first release on (its open question 1, decided).

## Risks

- **First frame.** A cold JVM start on the ARC-S may pass 20 s; 60 s is set, and item 1's number confirms it.
- **State write under the close ladder.** SIGTERM writes the recovery state and save RAM, not a quit save (item 3's open question 1, decided). If that write takes longer than the grace, SIGKILL cuts it; the recovery state from the last 2-minute write stays (Joey64 keeps the previous one until the new one is written, `MainActivity.kt:4467-4470` in the fork). Device check 8 times it.
- **Keyboard hotkeys.** If item 5 routes only pad events into hotkeys, F2/F4/F6/F8 do nothing. It is a named requirement on item 5 and device check 5.
- **Root partition size.** The tarball is likely 120 to 180 MB (item 14) in a 1 GiB root slot (`docs/linux/DECISIONS.md:1827`); `test_defconfig.py`'s size budget must allow it.
- **Saves of the current default.** Users on the `mupen64plus_next` core keep their `.srm` beside the ROM (OA-55); with Joey64 the default, they import those saves once through Joey64's RetroArch import (item 7).
- **PanVK on Bifrost (T3).** Mesa marks PanVK non-conformant on Bifrost (inferred) and thimsy-os found it refusing there (`docs/linux/overlay.md:269`). It may lack a feature parallel-RDP needs, draw some games wrong, or hang the GPU. Mitigation: item 11's probe falls back to GLideN64 on a missing feature, its device checks list wrong games, and T3's A/B removes the opt-in when PanVK is less stable than GLideN64.
- **Panfrost GL and PanVK together (T3).** Nano's GLES overlay and Joey64's Vulkan game share the GPU and `panfrost.ko`, and Joey64's launcher probes both APIs in one process (item 11 section 4). The A/B counts kernel faults and hangs; device check 16 shows Nano's Quick Menu over a Vulkan game.
- **The plane hook and Vulkan (T3).** The hook interposes libdrm's flips and `eglSwapBuffers` (`linux/src/libthimsy-plane/README.md:48`). Whether Mesa's display WSI flips through the interposed libdrm calls, so that Nano's overlay and Close Game work over a Vulkan game, is not known (inferred risk); device check 16 proves it. If it fails, T3 waits on a hook change, and Joey64 stays on GLideN64 meanwhile. Thimsy's global shaders run in the hook at the swap (`docs/linux/DECISIONS.md:1444`) and are not expected over a Vulkan game; Joey64's own shader settings cover its games.
- **Image size and memory (T3).** PanVK and the loader add to `gpu-panfrost.erofs` and the tier root inside the 1 GiB root slot (`docs/linux/DECISIONS.md:1827`); `test_defconfig.py`'s budget records the growth. No program loads PanVK unless it asks for Vulkan with the opt-in, so memory at Nano's home is unchanged; Joey64's game memory on the ARC-S is item 11's device check 14.
- **Two version lines.** The package pins a fork build; a fork change to a file the seed writes (controls, hotkeys, DataStore keys) must change the seed in the same release. `test_joey64_first_run.py` pins the bytes against the fork's own test fixtures.

## Testing

### Host

T1, thimsy-os (`tests/run.sh linux`, `tests/run.sh cxx`):

- `linux/tests/test_emulator_defs.py`: `joey64.json` and `joey64-app.json` validate; argv[0] is `/usr/bin/joey64`; `n64` has one default per device class under the chosen option; `n64dd`'s default is Joey64.
- `linux/tests/test_hotkey_profiles.py`: the Linux `joey64` profile serves both definitions, keeps F2/F4/F6 and sets quit's 10 s timeout.
- `linux/tests/test_defconfig.py`: `BR2_PACKAGE_JOEY64` in every tier through `features/joey64.fragment`; the root size budget.
- `linux/tests/test_packages.py` and `linux/tools/lint_packages.py`: the hash file, the licence fields, the actual-source tarball.
- `tests/unit/test_joey64.py` (existing): its first-run cases (`test_controls_are_by_position` and the rest) run unchanged against the split Android hook (`seed.sh` plus `joey64-first-run.hook`), proving the Android output is the same bytes; a new case checks that `joey64_pb_put` and `joey64_controls` are defined only in `mods/joey64/seed.sh`.
- `linux/tests/test_joey64_first_run.py` (new): on a temporary root, with the `seed.sh` that Android uses: a fresh profile gets the three controls files byte-equal to the Android hook's and a DataStore with the folders; a used profile (DataStore present) and a link in the path get nothing; no games drive gives controls only; a second run changes nothing.
- `tests/unit/test_joey64.py`: the Android hook's DataStore parser also reads the Linux seed's file; the Linux JSON equals the hook's heredocs.
- `nano/platform/linux/tests/emulators_test.cpp`: Joey64's visibility and defaults at `ram_mb` 1000 and 2000 under the chosen option; `joey64-app` is listed in Applications.
- `nano/platform/linux/tests/launcher_test.cpp`: argv, env, linked hook, the 60 s first frame, SIGTERM with a 15 s grace.

T3:

- `linux/tests/test_sdl_patch.py:411-412`: the recipe check expects `-DSDL_VULKAN=ON` for thimsy-sdl2 and still `OFF` for thimsy-sdl3, and keeps `-DSDL_OPENGL=OFF` for both.
- `linux/tests/test_packages.py` (the `gpu_pack.py` cases at `:1029-1074`): a fixture with `usr/lib/libvulkan_panfrost.so` and `usr/share/vulkan/icd.d/panfrost_icd.aarch64.json` puts both in the panfrost pack and leaves `usr/lib/libvulkan.so.1` in the target.
- `linux/tests/test_defconfig.py`: the Panfrost fragment enables the PanVK driver and the loader; the root and pack size budgets.
- `linux/tests/test_emulator_defs.py`: only `joey64.json` and `joey64-app.json` carry the PanVK opt-in, and no other definition or RetroArch preset names Vulkan.

T2:

- `nano/test/unit/NanoButtonMapReaders_test.cpp`: `readJoey64` on the seeded `all.json`, with no file (defaults), with a game's `own` rows, with player 1 set to none, with a stick binding; the same fixture under an Android and a Linux path gives the same map.
- `nano/platform/linux/tests/buttonmappaths_test.cpp`: `joey64Files` is set on Linux and empty on the firmware.
- `nano/test/unit/NanoBiosCatalog_test.cpp`: the 64DD row has `SLOT_JOEY64` with `IPL_JPN.n64`; the firmware gives it no folder.
- `linux/tests/test_emulator_defs.py`: the schema enum has `joey64`, and `joey64.json`'s `bios` entry validates.

### Device (RG ARC-D / ARC-S)

1. Fresh card: the image has `/usr/bin/joey64`; `joey64 --probe` reports GLES, Vulkan only on an image with T3, and the tier (constrained on the ARC-S, standard on the ARC-D).
2. Nano's N64 system has Joey64 as its default on the ARC-S and the ARC-D (open question 1, decided (b)); a `.z64`, `.n64`, `.v64`, `.zip`, `.7z` and an `.ndd` start in Joey64 from Nano, with no fallback line in `nano.log`.
3. First launch: no ROM-folder or data-folder question, `ROMs/n64` is listed, saves, states and screenshots land in `emulator_config/joey64` on the games drive; only the RetroAchievements sign-in is offered.
4. Controls: N64 A on the bottom button, B on the left, Z on L2, C buttons on the right stick; ABXY Swap moves A/B and X/Y; Thimsy Gamepad is player 1's built-in pad with no "which player" question.
5. Hotkeys in a game: Function + R1 saves (F2), + L1 loads (F4), + R2 toggles fast-forward (F6); the quit chord saves and returns to Nano; Select + Start does not quit Joey64; Back opens Joey64's pause menu.
6. Joey64 from Applications opens its library; a game started there runs; the F keys work in it; Quit returns to the library; leaving the library returns to Nano.
7. ARC-S: one JVM process during a game (`ps`), RSS recorded; no OOM kill in 30 minutes of play.
8. Close Game from Nano's Quick Menu (the stage's SIGTERM close): the recovery state and save RAM are written (their file times), no quit save is made, the process ends inside the grace, and the next start offers to carry on; time the write.
9. Cold first frame from Nano, on both models, recorded against the 60 s timeout.
10. Button Map over a Joey64 game shows Joey64's binds, and a game's own controls when it has them (T2).
11. Install Your Own BIOS Files puts `IPL_JPN.n64` in `emulator_config/joey64/bios`; an `.ndd` then starts with no pick in Joey64 (T2).
12. A card moved from an Android device running Joey64 to a Linux device and back: saves and states load both ways; data partition use after a 500-game scan is recorded.
13. Restore Default Settings: Joey64's settings reset to the seed, its saves on the games drive stay.
14. With a fork release newer than the pinned one: the packaged Joey64's log shows the update check, the update pop-up shows with no download (item 12 device check 14), and `/usr/lib/joey64` is unchanged afterwards.

T3, on an image with PanVK, both models:

15. The card has `libvulkan.so.1`, `libvulkan_panfrost.so` and its ICD file; `joey64 --probe` reports the Mali-G52 Vulkan device with `VK_KHR_display`; Joey64's first game logs parallel-RDP (item 11 device check 11).
16. Over a Joey64 game on parallel-RDP: Nano's Quick Menu opens and closes, the F-key hotkeys work, Close Game writes the recovery state and save RAM and ends the process inside the grace, suspend and resume bring the picture back.
17. The A/B of section 11 on each model, with its counts recorded in TODO.md.
18. RetroArch's N64 and PSX cores, a standalone emulator and Nano's home run as before (GLES in their logs, first-frame times within noise); without the opt-in Joey64 logs "no Vulkan driver: GLideN64" and plays.
19. Image sizes before and after T3 (root, `gpu-panfrost.erofs`); free memory at Nano's home on the ARC-S unchanged.

Android firmware (the shared seed and reader also run there), on a 1.4.4 Nano device with Joey64 installed:

1. A fresh profile after setup has `controls/all.json`, `hotkeys.json`, `toggleface.done`, the DataStore and, with a card, `data_folder.xml` byte-equal to those of a build before the split hook.
2. Button Map over a Joey64 game shows Joey64's binds in place of "not mapped" (T2's shared reader).

## Acceptance criteria

- [ ] thimsy-os has `linux/package/joey64` pinned by SHA-256 to one tarball from the fork's releases, with its source kept by `legal-info`, and no Joey64 source.
- [ ] The package installs no marker file and passes no flag that turns off Joey64's update check (item 12's open question 3, decided); device check 14 shows the check running in the image.
- [ ] `joey64.json` and `joey64-app.json` exist; Joey64 is the `n64` and `n64dd` default with no `devices` block, and `retroarch.json`'s n64 default line is removed (open question 1, decided (b)).
- [ ] `mods/hotkeys/linux/joey64.json` serves both definitions.
- [ ] The first-run seed writes Android's controls bytes and the Linux folders, once, never over a used profile.
- [ ] The seed's writers and guards are in `mods/joey64/seed.sh`, used by both Android's hook and Linux's `first-run.sh`; neither repeats them.
- [ ] `readJoey64` is in the shared readers with a Linux path, and the BIOS installer has a `joey64` slot with no Android folder.
- [ ] T3 is its own PR: the Panfrost fragment builds PanVK and the loader, thimsy-sdl2 builds with Vulkan, only Joey64's definitions carry the opt-in, and the D11 amendment entry is recorded by the owner.
- [ ] T3's A/B (device check 17) is recorded and its result applied: the opt-in stays only if PanVK is no less stable than GLideN64.
- [ ] README, HOTKEYS, BIOS, DECISIONS, `linux_handheld_plan.md` and TODO are updated; joey64def-7 is superseded.
- [ ] Host suites pass; device checks 1 to 14 pass on both models; checks 15 to 19 pass on both models with T3; the two Android firmware checks pass.

## Success criteria

- N64 and 64DD games start from Nano in Joey64 on both ARC models (per the profile answer), with the universal hotkeys, the Button Map and the BIOS installer working as for any other emulator.
- A card moved between an Android device and a Linux device keeps Joey64's saves and states.
- With T3, N64 games on both ARC models run on parallel-RDP through PanVK, as on Android's RG353P, with nothing else on the image changed; without it they run on GLideN64.
- thimsy-os carries Joey64 only as a pinned package and data.

## Open questions

1. **Which profiles get Joey64 (plan open question 3).** Decided by Kristopher on 2026-12-21: (b), Joey64 is the n64 default on every device, the light profile and the 1 GB ARC-S included, and `mupen64plus_next` becomes a pick. The option not taken was (a), matching Android by leaving Joey64 off Light-class devices (`min_ram_mb`). Device check 7 still records whether the ARC-S carries it; if it fails, the numbers go back to Kristopher.
2. **Opening these PRs in thimsy-os (plan open question 6).** Decided by Kristopher on 2026-12-21: this design goes to thimsy-os now as one draft design PR against `linux-next`, holding only this doc (this PR). thimsy-os's main branch is frozen, and the Joey64 and SeedlessDS changes go into `linux-next`. T1, T2 and T3's code PRs also target `linux-next`, and wait until the Joey64 build they package exists. The option not taken was keeping the design in this fork only.
3. **How the package gets Joey64.** Decided by Kristopher on 2026-12-21: (a), download the fork's release tarball pinned by SHA-256, with the fork source as the actual source, as Android pins the APK (joey64-3), because Buildroot has no offline Gradle path and (a) is how Android ships Joey64. Item 14's open question 1 was decided (b) the same day, from the start, so a release tarball exists from the fork's first release on and T1 has one to pin. The option not taken was (b), building from the fork's source inside Buildroot, with Gradle run offline against a pinned dependency bundle and the host cross-built by Buildroot's toolchain.
4. **The Java runtime in the image (port design §10.2).** Decided by Kristopher on 2026-12-21: (a), the tarball's trimmed JRE, under `/usr/lib/joey64/jre`, as D9's tarball has it: one runtime, trimmed and tested with Joey64, and far smaller than a full JDK build in the image. The option not taken was (b), Buildroot's `openjdk` package as a system runtime that Joey64 uses.
5. **Vulkan on RK3566 (plan open question 2).** Decided by Kristopher on 2026-12-21: (b), plan for Vulkan ("Plan for Vulkan"): thimsy-os ships PanVK for Joey64 (T3, section 11), and item 11 targets parallel-RDP on the ARC with GLideN64 as the fallback. The option not taken was (a), GLideN64 on the ARC with no Vulkan in the image. D11's amendment remains the thimsy-os owner's to record.
