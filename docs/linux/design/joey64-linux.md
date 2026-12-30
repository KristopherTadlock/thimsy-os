# thimsy-os integration: the Joey64 package, definitions, hotkeys, first run and Nano's seams

> Designed in Kristopher's Joey64 fork as item 15 of 15 ([KristopherTadlock/Joey64#17](https://github.com/KristopherTadlock/Joey64/pull/17); the plan is [#2](https://github.com/KristopherTadlock/Joey64/pull/2)) and mirrored here. **Implemented in this PR** (T1, T2 and T3 together; status under "Implementation"; decisions `docs/linux/DECISIONS.md` CU-JOEY64-LINUX-1 to -10); **pinned to the fork's release v0.2.18-linux1 and corrected against it on 2026-12-22** (CU-JOEY64-LINUX-11 and -12). Fork references ("00-plan", "item N") are to `docs/linux/design/` of `KristopherTadlock/Joey64` at commit `456d4f38` (branch `linux/15-thimsy-os`); thimsy-os `file:line` references are to `linux-next` at `f679d80` unless they name a symbol this PR adds.

The fork carries every line of Joey64 (as Kristopher decided for SeedlessDS, 00-plan `:46-50`): thimsy-os gets a package, two emulator definitions, a hotkey profile, a first-run seed, Nano's path seams, and the Vulkan driver Joey64's parallel-RDP needs on RK3566. T1, T2 and T3 target `linux-next`; thimsy-os's main branch is frozen (Kristopher, 2026-12-21).

## Problem

On Android (nano-144) Joey64 is the default Nintendo 64 and 64DD emulator:

- **Install and default.** Medium and Heavy install the upstream APK pinned by SHA-256 (`OWNER_DECISIONS_45.md` joey64-3); Light has no N64 emulator (joey64def-1). Nano starts each N64 and 64DD game in Joey64 with `VIEW` and `{file.uri}`, and Joey64 also opens from its icon (`README.md`).
- **Hotkeys.** `mods/hotkeys/joey64.json` presses F2 (save), F4 (load), F6 (fast-forward toggle) and F8 (quit, then `exit`). The first-run hook seeds those four as hotkeys that need no hotkey button and moves Quit off Select + Start, Thimsy's chord where Hotkey Combo is Start + Select (joey64def-5; the default is L3 + R3 since 2026-12-30).
- **First run.** `mods/joey64-first-run.hook`, installed by `mods/49-joey64-first-run.sh`, answers Joey64's first-run questions for a profile that never ran: the controls by position, `hotkeys.json`, `toggleface.done`, the ROMs folder and (with a card) the data folder through Nano's `uri_grant`; never for a used profile or through a link.
- **Button Map.** The shared reader `readJoey64` (`nano/NanoButtonMapReaders.cpp:3830`, declared `NanoButtonMapReaders.h:104`, joeyfix52-2) reads `controls/all.json`, a game's `games/<save name>.json` own rows, the Stick row, player 1 none or another pad (`kNotMapped`), the Cube pad's special case and `hotkeys.json`. Only its folder is an Android literal (`:3796`, `:3834`).
- **ROM seeding.** `NanoRomSeed`'s Joey64 writer (`mergeJoey64`, `nano/NanoRomSeed.cpp:916`, writer row `:997`) merges `rom_folders` on every drive; on Linux `romSeedSettingsFile` answers "" for Joey64 (`nano/platform/linux/EmulatorPaths.cpp:99`, CU-SYNC54-7), so it is inert.
- **BIOS.** Joey64 reads its 64DD IPL from a folder picked in Joey64 (joey64-4; `BIOS.md`). No installer slot.
- **Settings on the card.** Keep Emulator Files on microSD keeps `shared_prefs` and `files/` settings on the card (`nano/NanoEmuSync.cpp`, joey64def-6).

On Linux there was no Joey64 (joey64def-7): the N64 default was the `mupen64plus_next` core standing for it (`mods/emulators/retroarch.json`), the Mupen64Plus standalone a pick, and nothing opened `n64dd`.

The facts Linux adds:

- RK3566 runs Panfrost GLES with no Vulkan (D11, `docs/linux/DECISIONS.md:78-83`); Thimsy's SDL2 and SDL3 were built without Vulkan (`thimsy-sdl2.mk:79`, `thimsy-sdl3.mk:62`). Kristopher decided on 2026-12-21 to plan for Vulkan (open question 5).
- Thimsy's SDL2 links the overlay's plane hook, so a program on the system SDL2 can use `hook: linked`.
- The ARC-S has 1 GB and the ARC-D 2 GB; Linux has one superset image per device (D12).
- The boot card holds the data partition (`/storage`) and the games drive (I7, I44); the card sync does not run (W37-docs-6, `DECISIONS.md:1651`).
- Games run as the user `game` and Joey64's library as `app` (ROOT-ORDERS-1, which replaced OA-28), and both write Nano's shared folders; root scripts never write through names they can plant (CU-REVIEW-48).
- Hotkey key presses go out on padd's Thimsy Keys keyboard, which always declares F1 to F12 (CU-PADD-ROUTER-4 and -13, `DECISIONS.md:2414`, `:2423`).

## Goal

On the RG ARC-D and ARC-S, Nano starts each N64 and 64DD game in Joey64 from the image's package, and Joey64's own library is an Applications entry, as on Android; the universal hotkeys, the first-run answers, the Button Map, ROM seeding and the BIOS installer work for Joey64; a card moved between an Android device and a Linux device keeps Joey64's saves and states. thimsy-os carries no Joey64 source.

## Shared core and platform layers

| Piece | Shared (both builds) | Android layer | Linux layer |
|---|---|---|---|
| Joey64 itself | the fork's shared core (items 1 to 14) | the APK, pinned (joey64-3) | the fork's release tarball, pinned (`linux/package/joey64`) |
| Files Joey64 reads | Android key codes in `controls/` and `hotkeys.json` on both | key events | the kernel's input events, which the fork reads itself and translates |
| Button Map reader | `readJoey64`, unchanged; its folder from `ReaderPaths::joey64Files` | `""`: `/data/data/com.joeysretro.joey64/files` | `/storage/.local/share/joey64/files` (`ButtonMapPaths.cpp`) |
| First-run seed | `mods/joey64/seed.sh`: the DataStore writer, the controls/hotkeys/`toggleface.done` writer, the used-profile/link/FIFO guard | the hook: grants, card, `content://` URIs, `data_folder.xml` `tree`, owners, SELinux | `first-run.sh` in `joey64-run`, as the game user: plain paths under the same keys |
| ROM seeding | `NanoRomSeed`'s Joey64 writer, `mergeJoey64`, key `rom_folders` | tree URIs, grants | plain paths (`Writer::mergePlain`, seam `romSeedPlainFolders`) |
| Hotkey profile | `mods/hotkeys/joey64.json` (quit timeout 10 s on both) | as is | `mods/hotkeys/linux/joey64.json`: only `definitions` and the note |
| 64DD BIOS slot | `SLOT_JOEY64`, `IPL_JPN.n64`, `SLOTF_LAYOUT_ONLY` | no folder: skipped silently | the definition's `bios` dir |
| Definitions | `mods/emulators/joey64.json` | not read yet | installed by `thimsy-emulators` |
| Vulkan for parallel-RDP | item 11's probe in the fork | the device's own driver | PanVK in the Panfrost pack, the loader, SDL with Vulkan; opt-in by `joey64-run` on RK3566 |

The shared code is the reader, the seed writers, the ROM-seed writer, the profile and the BIOS row; the Linux layer is paths, the package and one launch wrapper. The MIT Linux files (`first-run.sh`, `joey64-run`) copy none of the Apache-2.0 writers (I5): they source `seed.sh`.

## Scope

- **T1, package and launch:** `linux/package/joey64/` (`Config.in`, `joey64.mk`, `joey64.hash`, `first-run.sh`, `joey64-run`), `features/joey64.fragment`, `mods/emulators/joey64.json`, `mods/hotkeys/linux/joey64.json`, the shared seed split, ROM seeding through the shared engine, `linux/tools/elf_deps.py`, docs.
- **T2, Nano's seams:** `ReaderPaths::joey64Files`, the `joey64` BIOS slot with `SLOTF_LAYOUT_ONLY`.
- **T3, Vulkan for Joey64 on RK3566:** PanVK and the loader in `gpu-panfrost.fragment`, SDL2 and SDL3 with Vulkan surfaces, the opt-in in `joey64-run`, the D11 amendment.
- Device checks on the ARC-D and ARC-S, and two Android firmware checks (TODO.md "Joey64 on Linux").

## Not in scope

- All Joey64 code, the tarball, the CLI and its exit codes (the fork's items 1 to 14).
- Joey64's renderer choice and its Vulkan device checks (item 11); T3 only makes the driver available.
- Vulkan for any other program (RetroArch, other standalones, gamescope, the global shaders): each stays on GLES unless decided separately.
- Move Emulator Files to microSD for Joey64, an ES-DE entry, moving an updated device's saved N64 player: Android has none of these either.
- Converting the `mupen64plus_next` core's saves: Joey64's own RetroArch import (item 7) reads them.

## Proposed design

### 1. Where the code lives

- **Joey64 fork:** everything Joey64 runs. No thimsy-os name or path appears in Joey64 code.
- **thimsy-os:** the package recipe, two definitions, one Linux hotkey file, the shared seed and its Linux caller, Nano's reader path, the ROM-seed plain form and the BIOS slot, T3's Mesa, loader and SDL settings.

### 2. T1: the Buildroot package `linux/package/joey64/`

- `generic-package` of `joey64-$(JOEY64_VERSION)-linux-aarch64.tar.gz` from `https://github.com/KristopherTadlock/Joey64/releases/download/v$(JOEY64_VERSION)` (item 14 section 5 names the `.tar.zst` and a `.tar.gz` beside it; the `.tar.gz` needs no host zstd). `JOEY64_VERSION` is the release's tag without its `v`: `0.2.18-linux1`, on the fork's `8fdec0f5`. Every hash is pinned from the release's own files. The release was published on 2026-12-22.
- `JOEY64_ACTUAL_SOURCE_TARBALL`/`_SITE`: the fork's source at the tag (`$(call github,...)`), so `legal-info` keeps the corresponding source; the core's source archive comes from the same release, and OpenJDK's for the trimmed `jre/` from Adoptium's release of the same Temurin build (`JOEY64_EXTRA_DOWNLOADS`); `legal-info` keeps both too.
- `JOEY64_LICENSE` lists the licence of each part; `JOEY64_LICENSE_FILES` names every text in the tarball's `share/joey64/licenses/` and `SOURCE.txt`, each hashed in `joey64.hash` (`test_packages.py` holds the two lists together).
- Install: the tree to `/usr/lib/joey64`, `/usr/bin/joey64` a link to its `bin/joey64`; `seed.sh` (from `joey64-seed-<sha>.tar.gz`, which `linux/build.sh` packs from `mods/joey64`), `first-run.sh` and `joey64-run` to `/usr/share/thimsy/joey64/`. Nothing turns Joey64's update check off.
- **The ELF check** (`linux/tools/elf_deps.py`, run by the install): every ELF's `DT_NEEDED` must be in the tree or the target's library folders, and no `GLIBC_x.y` version it needs may be newer than the target's `libc.so.6` defines. The tarball is built for an armv8-a baseline against a glibc no newer than the image's (the fork's REQUIREMENTS; every tier, the RK3566's `thimsy_v8_0` included, runs armv8-a); the instruction set is a stated requirement, not a check.
- `Config.in`: `depends on` aarch64, a glibc toolchain with C++ (libvosk needs libstdc++ and libatomic, which the toolchain puts in the image), EGL, GLES, GBM and `BR2_PACKAGE_THIMSY_SDL2`; `select` alsa-lib and zlib. The JRE is the tarball's (open question 4).
- `features/joey64.fragment` puts it in every tier at build time. Features fragments feed only the build-time defconfig (`linux/tools/defconfig.py --build`); the committed tier defconfigs do not change for them.
- **Size.** The root slot is checked at card assembly (`linux/board/common/post-image.d/10-erofs.sh`); the measured `rootfs.erofs` and `gpu-panfrost.erofs` sizes go in CU-JOEY64-LINUX-1 at the first build (TODO 0b).

### 3. T1: the emulator definitions

`mods/emulators/joey64.json`: kind `standalone`, `packages` `["com.joeysretro.joey64"]`, systems `n64` and `n64dd`, Android's N64 extensions, `config.home` `/storage/.local/share/joey64`, the `joey64` BIOS slot (`{card}/emulator_config/joey64/bios`, else `{home}/files/bios`), defaults `n64` and `n64dd`, and two launch entries. A game: `argv` `["/usr/share/thimsy/joey64/joey64-run", "{file.path}"]`, `env` `HOME=/storage` and `JOEY64_HOME=/storage/.local/share/joey64`, `hook: linked`, `display: kms`, `sdl`, `rotation: none` (Joey64 turns its own picture by the value `joey64-run` hands it, CU-JOEY64-LINUX-12), `first_frame_timeout_s: 60`, `close: sigterm` with `grace_ms: 15000`, `exit_key: hotkey+start`.

- `JOEY64_HOME`: item 4 (its open question 1, decided) gives Joey64 one root that mirrors Android's private folder (`files/`, `shared_prefs/`, `databases/`, `no_backup/`); `JOEY64_HOME` puts it, and the cache, in one self-contained tree on the data partition. The path is item 4's own default (`$XDG_DATA_HOME/joey64` under `HOME=/storage`), inside `/storage/.local`, which S00base gives nano; `/storage/.config` is root's (only the folders S00base makes there are nano's), so `/storage/.config/joey64` would need a new tree stamp. Every relative path under the root is Android's.
- `first_frame_timeout_s: 60`: a cold JVM start; item 1's ARC-S number sets the final value. `grace_ms: 15000`: SIGTERM writes the recovery state and save RAM (item 3, no quit save); a card write can take seconds. Joey64's own supervisor (`bin/joey64`) kills its Java runtime after 12 s (exit 137), inside this grace. The stage waits the grace before its second SIGTERM and kills 3 s after that; a power-off and a switch wait as long (CU-JOEY64-LINUX-13).

The second entry, `"id": "app"`, is Joey64's own library (`argv` `["/usr/share/thimsy/joey64/joey64-run"]`, the rest the same). Nano lists it in Applications under `com.joeysretro.joey64`, as Android's icon, so Keep Running, Screen Orientation and the running-emulator check know one app (CU-GROUP-PARITY-B-3; a separate `joey64-app.json` before that).

### 4. T1: which profiles get Joey64

Decided by Kristopher (open question 1): (b), Joey64 everywhere, the 1 GB ARC-S included: no `devices` block, and `retroarch.json`'s n64 default line is removed (`mupen64plus_next` stays a pick). `n64dd` gets Joey64 as its default too. Android's Light has no N64 emulator, so this is a recorded difference (PARITY PA-250).

### 5. T1: the hotkey profile, and how F keys reach Joey64

`mods/hotkeys/linux/joey64.json` carries only `{"id": "joey64", "definitions": ["joey64"]}` and a Linux note: the shared F2, F4, F6 (toggle) and F8 serve a game and the library alike. Quit's `timeout_ms` is **10000 on both builds** (`mods/hotkeys/joey64.json`): Android measured a quit save at 8 s on a Thor's card, so Android's 5 s could cut it there too (an Android change, flagged for cherry-pick).

The path of a key: padd's router presses `KEY_F2` on Thimsy Keys; Joey64 reads that keyboard from the kernel itself and turns the key into Android's 132 (F4 134, F6 136, F8 138), which the seeded `hotkeys.json` matches in `alone`. Device check 5 shows it on a handheld.

### 6. T1: first-run seeding on Linux

The writers and the guard move out of the hook into **`mods/joey64/seed.sh`** (Apache-2.0): `joey64_byte`, `joey64_vlen`, `joey64_varint`, `joey64_pb_put`, `joey64_write` (a file whole or not at all: another name, `fsync`, rename), `joey64_controls`, and `joey64_seed_guard DATASTORE WARN PATH...`, which returns false silently for a used profile (the DataStore exists) and calls `WARN` for a link or a name that is neither a file nor a folder (a FIFO). Android: `49-joey64-first-run.sh` writes `seed.sh` then the hook into setup (`cat`); the hook keeps `joey64_uri_grant`, `joey64_card`, `joey64_first_run` (passing `step`) and `post_joey64`; the output is byte-identical to the hook in one piece (since SYNC57 padmerge56's; `test_joey64.py`'s golden against `tests/fixtures/joey64/first-run-pre-split.hook`).

Linux: **`joey64-run` sources `seed.sh` and `first-run.sh` as the game's user** while `files/datastore/launcher_settings.preferences_pb` is absent, before `exec /usr/bin/joey64`. So nothing is written as root, every file is the user's own, and the seed never races a first launch. (A root rc step after `D60firstboot` was the first design: it would leave root-owned files Joey64 cannot rewrite, and rcD runs after Nano's first frame. Rejected, CU-JOEY64-LINUX-4.) As root (`id -u` 0) it refuses to seed.

- **Guards:** the shared guard over `JOEY64_HOME`, `files`, `files/controls` and its three files, `files/datastore`, `shared_prefs` and `shared_prefs/data_folder.xml`.
- **Controls:** the shared `joey64_controls DIR padd`: each file written only when it is missing (padmerge56 M6, both builds); `hotkeys.json` and `toggleface.done` are Android's bytes, `all.json` binds players 1 to 4 to padd's devices and `connecting.json` asks Never (OA-86, CU-PLAYERS57-7). Android's call says `slots`: the same on its own devices.
- **Games drive:** the boot disk's drive (`/run/thimsy/bootdisk`'s `BOOT_DISK`, a partition of it mounted read-write at `/storage/<id>` in `/proc/mounts`, writable), the first by path, as CU-ESDE-STORE-2 (`DECISIONS.md:2270`).
- **Owners and modes:** the caller's; Joey64's root 0700 (as Joey64 makes it), folders 0771, files 0660; files written to a new name (`set -C`) and moved in.

The keys are Android's own, which Joey64's Linux build reads as they are (its `SettingsStore.kt` and `DataFolder.kt` at v0.2.18-linux1); a folder is a plain path where Android has a tree URI:

| File | Key | Type | Value on Linux |
|---|---|---|---|
| `files/datastore/launcher_settings.preferences_pb` | `rom_folders` | string set | `<games drive>/ROMs/n64`, else `/storage/emulated/0/ROMs/n64` (absolute paths) |
| same | `import_asked` | bool | true |
| same | `data_folder` | string | `<games drive>/emulator_config/joey64` (with a games drive only) |
| same | `data_asked` | bool | true, with `data_folder` |
| `shared_prefs/data_folder.xml` (Android's SharedPreferences XML, item 4 section 3) | `tree` | string | the same data folder: what Joey64 reads its data folder from |

`setup_done` stays unset (the RetroAchievements sign-in is still offered), and the new-controller and Continue on Play questions are left to Joey64, as Android's hook leaves them (CU-JOEY64-LINUX-11). The seed writes the first ROMs folder itself, as Android's hook writes `rom_folders` itself, so Joey64's library has its folder at its first opening; every other drive's comes from ROM seeding (section 6a).

### 6a. T1: ROM seeding through the shared engine

`NanoRomSeed`'s Joey64 writer gets a plain form: `Writer::mergePlain`, the same `mergeJoey64` on the same `rom_folders`, used when the platform says so through `Env::plainFolders` = the EmulatorPaths seam's new `romSeedPlainFolders(pkg)` (firmware and host false; Linux true for Joey64). The plain form asks no grant, writes absolute paths, edits the file in place (its owner and mode kept) and never makes it. Linux's `romSeedSettingsFileFor` answers `<config.home>/files/datastore/launcher_settings.preferences_pb` for Joey64, validated as Flycast's and PPSSPP's (under `/storage` and the definition's home, the file's own name, no `..`). Linux's `romSeedWriterOnPlatform` names Joey64, as the menu asks that first. This amends CU-SYNC54-7 and FEATURE-GAPS Q-26.

Joey64's DataStore exists only after its first start, so that start lists the games drive's folder alone (the seed's); Nano adds the other drives' at its next look, for Joey64's next start.

### 7. T1: settings and data on the card

- The data folder `emulator_config/joey64` on the games drive has the layout Android writes (D7): saves and states travel with the card both ways; each platform keeps its own folder reference. OA-21's N64 pair is now Joey64 on both sides.
- Keep Emulator Files on microSD is not needed: settings are on the data partition (I7), and Nano's sync does not run there. Restore Default Settings (OQ-RESET, `DECISIONS.md:1544`) therefore resets Joey64's settings and keeps its saves, where Android's card copy brings the settings back: PARITY PA-251.
- The data partition is 256 MiB (CU-W40-D9b-1, `DECISIONS.md:1830`); box art and the BIOS copy belong to the data folder on the games drive; device check 12 measures the rest.

### 8. T1: low memory on the ARC-S

A Nano launch starts the JVM straight in game mode; from Applications, the launcher JVM exits before the game JVM starts (item 14's mode loop), so one JVM is resident. On 1 GB Joey64 runs its constrained tier (item 14 section 7). Device check 7 records RSS and watches for the OOM killer.

### 9. T2: the Button Map reader's folder

`readJoey64` already exists and is shared; only its folder was an Android literal. `bmap::ReaderPaths` (`nano/NanoButtonMap.h:428-467`) gains `std::string joey64Files;` (`""`: `/data/data/com.joeysretro.joey64/files`); `joey64ControlsDir(env)` (`NanoButtonMapReaders.cpp`) gives `<files>/controls/` and replaces both literals (`:3796`, `:3834`); `nano/platform/linux/ButtonMapPaths.cpp` sets `kJoey64Files` = `/storage/.local/share/joey64/files` beside `kDrasticCfg`.

`readJoey64` emits Android `Input::key`/`Input::axis` on both builds and ignores `ReaderPaths::sdlPads`: the pad model resolves them on Linux, because the standard pad spec (`nano/NanoButtonMap.cpp:303-319`, through `NanoPadStandard.h`) carries both the Android code and the evdev code of each button and axis, so `k96` is Thimsy Gamepad's bottom button (`BTN_SOUTH`) and `a14-` its right stick up (`ABS_RY`). The emulator name is `joey64` through the hotkey profile's id, so `defaultSystemFor` needs no change.

### 10. T2: the 64DD BIOS slot

- `nano/NanoBiosCatalog.h`: `SLOT_JOEY64` before `SLOT_KIND_COUNT`, and the flag `SLOTF_LAYOUT_ONLY` ("install only where the platform layout fixes a folder; else skip silently"). `slotLayoutName(kind)` names each slot as the definitions do (`retroarch`, `ppsspp_font`, `drastic`, `scummvm`, `flycast`, `joey64`).
- `nano/NanoBiosCatalog.cpp`: the 64DD row (`:177-178`) gains `S(SLOT_JOEY64, "IPL_JPN.n64", SLOTF_LAYOUT_ONLY)`, the name Joey64's import gives the Japan IPL; the row's emulators read "Joey64, M64Plus FZ, Mupen64Plus"; `slotPackage`, `slotAppName`, `slotWhere`, `slotWhereMoved` get Joey64 cases.
- `nano/NanoBiosWorker.cpp`: `base()` gains `case SLOT_JOEY64: b = fixedDir("joey64")`, and before the "not installed" and "no folder" checks (`:832`) a layout-only slot whose layout fixes no folder is skipped. Without the flag, Android (Joey64 installed, no folder) would report "Joey64 has no folder set up yet" on every 64DD install and never remove a manifest reinstall's marker.
- `linux/schema/emulator-def.schema.json:54` and `nano/NanoEmuDefs.cpp:505` accept `joey64`.
- Android keeps Joey64's own picker (joey64-4): PARITY PA-252. The owner may reverse it (install into `emulator_config/joey64/bios` on Android too).

### 11. T3: Vulkan for Joey64 on RK3566

Kristopher's answer to plan open question 2 ("Plan for Vulkan"): Joey64 runs parallel-RDP on the ARC, as the RG353P does on Android. D11 is amended for it (CU-JOEY64-LINUX-9, recorded beside D11).

- **Mesa and the loader.** `gpu-panfrost.fragment` sets `BR2_PACKAGE_MESA3D_VULKAN_DRIVER_PANFROST=y` (PanVK) and `BR2_PACKAGE_VULKAN_LOADER=y`; the four tier defconfigs are regenerated. `gpu_pack.py` already moves `usr/lib/libvulkan_*.so*` and `usr/share/vulkan/**` into the pack; the loader stays in the root (D25). The Panfrost pack is in every tier, so PanVK and the loader ship wherever Panfrost does; nothing loads them unless a program asks for Vulkan.
- **SDL, both implementations.** `thimsy-sdl2.mk` and `thimsy-sdl3.mk` build with `-DSDL_VULKAN=ON`: thimsy-sdl2's Config.in choice can be sdl2-compat over thimsy-sdl3 (I43), so both must have it. SDL3 keeps `-DSDL_RENDER_VULKAN=OFF` and `SDL_GPU` off, and SDL 2 has no Vulkan renderer, so `SDL_Renderer` still picks only the GLES renderer the patches turn. SDL opens the loader at run time (no `DT_NEEDED`). On a turned panel the plane hook turns a Vulkan window (CU-TURN-4) unless the program turns its own picture. Joey64 does: `joey64-run` sets `THIMSY_SDL_ROTATE=0`, so it gets its Vulkan window on the ARCs' panels as they are mounted, with or without the hook, and turns the picture in its last pass (CU-JOEY64-LINUX-12).
- **The opt-in, with a family gate.** Mesa builds PanVK for Bifrost but refuses chips it calls non-conformant unless `PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1` is set (inferred from Mesa's source; `docs/linux/overlay.md` found it refusing; checked at the first build). `joey64-run` sets it only when `/run/thimsy/family` is `rk3566`, never in the pack's `DRIVER_ENV`. So only Joey64 on RK3566 sees a Vulkan device; Joey64 on any other Panfrost family (H700's G31 included) and every other program keep GLES. Removing that line turns it off, and item 11's probe falls back to GLideN64.
- **Stability gate, in Q12's shape:** on each ARC model, Joey64 with parallel-RDP on PanVK against GLideN64 on Panfrost, 30 minutes each, 20 suspend and resume cycles and 10 cold boots per renderer; PanVK stays on for Joey64 only if it fails no more often (device check 17).

### 12. Docs in thimsy-os

- `README.md` (the Joey64 paragraph's Linux sentence), `HOTKEYS.md` (the Joey64 row: both builds, 10 s), `BIOS.md` (the 64DD text, the table, the slot list), `mods/emulators/README.md`.
- `docs/linux/DECISIONS.md`: CU-JOEY64-LINUX-1 to -10 (superseding joey64def-7), the D11 amendment, and amendment notes on CU-CORES-2, CU-SYNC035B-6, CU-SYNC54-6, CU-SYNC54-7 and OA-21's N64 pair.
- `docs/linux/PARITY.md`: PA-209 and PA-211 updated; PA-250 (Joey64 on Light-class devices), PA-251 (settings reset and no card copy), PA-252 (the 64DD slot only on Linux), PA-253 (parallel-RDP on the ARC).
- `docs/linux/FEATURE-GAPS.md` Q-14 and Q-26; `docs/linux/IMPLEMENTATION.md`'s cores paragraph; `linux_handheld_plan.md`'s N64 rows; `docs/linux/overlay.md`'s gamescope row (PanVK and the plane hook).
- `TODO.md`: "Joey64 on Linux" with the pin, the sizes, device checks 1 to 19 and the Android checks A1, A2.

## Dependencies

- The fork's item 14: the tarball, the CLI, exit codes; items 3, 4 and 5 through it (SIGTERM handling, the root and its settings files, keyboard events into hotkeys and Thimsy Gamepad as the built-in pad). Its first release is v0.2.18-linux1.
- Item 11: the renderer rules and the GLideN64 fallback.
- thimsy-os: D11 (amended), Q12, D12, D25, I7, I44, W37-docs-6, CU-PADD-ROUTER-4 and -13, CU-ESDE-STORE-2, CU-REVIEW-48, the definition schema, `NanoButtonMapReaders`, `NanoRomSeed`, `NanoBiosCatalog`.
- Parity-17 (SeedlessDS on Linux) touches the same slot enum and `ReaderPaths`: merge order only.

## Risks

- **First frame.** A cold JVM on the ARC-S may pass 20 s; 60 s is set.
- **State write under the close ladder.** If the recovery-state write passes Joey64's own 12 s, its supervisor's SIGKILL cuts it; Joey64 keeps the previous one (device check 8).
- **Keyboard hotkeys** are matched in the fork's source and its CI, not yet on a handheld (device check 5).
- **Root size.** The tarball is likely 120 to 180 MB in a 1 GiB root slot; `10-erofs.sh` refuses an image that does not fit, and the measured sizes are recorded.
- **The release must stay.** An image build downloads the package from the fork's release, and the hashes refuse a changed file; on a build without the package the definitions run nothing (their program is not there).
- **PanVK on Bifrost (T3)** may lack a feature parallel-RDP needs, draw games wrong or hang the GPU; item 11's probe falls back, and the A/B removes the opt-in.
- **The plane hook and Vulkan (T3).** Whether Mesa's display WSI flips through the hook's interposed libdrm, so Nano's overlay works over a Vulkan game, is unknown (device check 16); if not, the opt-in is removed until the hook handles it. *Since 2026-12-22 (CU-TURN) SDL's Vulkan windows are written to go through the hook, which also turns them on the ARC's panel, mounted sideways: parallel-RDP is no longer limited to a monitor. Run on vkms with lavapipe, not on a device.*
- **Two version lines.** A fork change to a file the seed writes must change `seed.sh` in the same release; the golden and `test_joey64_first_run.py` pin the bytes.

## Testing

### Host

- `nano/test/unit/NanoButtonMapReaders_test.cpp`: `ButtonMapLinux.Joey64ReadsItsFilesFolder` (the seeded, custom and none fixtures, and a game's own rows, give the same binds under Android's folder and Linux's `ReaderPaths`; Android's folder is not read through Linux's) and `Joey64SeededResolvesOnThimsyGamepadByPosition` (btn-a on the bottom button, c-up on the right stick's up).
- `nano/platform/linux/tests/buttonmappaths_test.cpp`: `joey64Files` set on Linux.
- `nano/test/unit/NanoBiosCatalog_test.cpp`: the 64DD row's `SLOT_JOEY64`, its flag and names; every layout-only slot has a layout name.
- `nano/test/e2e/NanoBiosWorker_e2e_test.cpp`: `Joey64sSlotIsSilentOnTheFirmware` (Joey64 installed, no "no folder" line, nothing in its folder, a manifest reinstall removes its marker) and `Joey64sSlotUsesTheLayoutsFolder` (installed to the layout's folder; skipped silently without one).
- `nano/test/unit/NanoEmuDefs_test.cpp`: a definition with the `joey64` slot is accepted.
- `nano/test/unit/NanoRomSeed_test.cpp`: `RomSeedSync.Joey64OnLinuxGetsPlainFolders` (no file made, plain paths in `rom_folders`, no grant; the firmware form unchanged) and `RomSeedJoey64.PlainPathsAreMergedAsTreeUrisAre`.
- `nano/platform/linux/tests/emulators_test.cpp`: the BIOS slot with and without a card, Joey64 as the n64 and n64dd default at `ram_mb` 1000 and 2000, Joey64 in Applications, `RomSeedSettingsFile.Joey64sDataStoreWithPlainFolders`, and `RomSeedWriterOnPlatform`: Joey64 is on the menu's list, and every package with a settings file is.
- `nano/platform/linux/tests/gamepause_test.cpp`: `CloseKeepWait.FollowsTheStagesLadder`.
- `linux/src/thimsy-stage/tests` and `linux/src/thimsy-session/tests/launch_test.cpp`: the close grace of launch.json in the ladder, a power-off, a replace and `next:park`.
- `nano/platform/linux/tests/launcher_test.cpp`: `LauncherPlan.Joey64GameAndLibrary` (argv, `JOEY64_HOME`, linked hook, 60 s, SIGTERM 15 s, both systems, the app).
- `tests/unit/test_joey64.py`: `SeedBox` runs `seed.sh` then the hook, as setup does; the golden against the pre-split hook; writers only in `seed.sh`; `sh -n` on both; a FIFO is never written through; the 10 s quit timeout.
- `linux/tests/test_joey64_first_run.py`: a fresh profile on a boot card (the keys of section 6), Android's controls bytes, owners and modes, no games drive, other drives refused, a used profile, used controls kept, a planted link or FIFO at each name, root refused, a second run; and `joey64-run` itself, under its own `set -u`: every key written, the arguments, the panel's turn and PanVK's opt-in handed on, Joey64's exit code returned.
- `linux/tests/test_emulator_defs.py`: both definitions validate; one n64 default (Joey64), the n64dd default; only `joey64.json` names the package; the seed and the definition name the same root; no definition or preset names Vulkan.
- `linux/tests/test_hotkey_profiles.py`: the Linux profile serves both definitions with the shared actions.
- `linux/tests/test_packages.py`: `Joey64Package` (the recipe, one hash for each archive and licence file, `elf_deps.py` on fixture ELFs: a tree built for the image passes, a too-new `GLIBC_` version and a missing library fail) and `GpuPack.test_panvk_goes_into_the_pack_and_the_loader_stays`; the lint has no errors.
- `linux/tests/test_defconfig.py`: PanVK and the loader in every Panfrost tier; `features/joey64.fragment` joins every tier at build time.
- `linux/tests/test_sdl_patch.py`: `-DSDL_VULKAN=ON` for thimsy-sdl2 and thimsy-sdl3, SDL3 without its Vulkan renderer or SDL_GPU.

### Device

TODO.md "Joey64 on Linux": checks 1 to 14, 20 and 21 (T1, T2), 15 to 19 (T3) on both ARC models, and A1, A2 on an Android 1.4.4 Nano device.

## Implementation

Done in this PR (written, uncompiled; CI's Host tests are the compiler): everything in sections 2 to 12. Pinned on 2026-12-22. Left: the first image build with it (TODO 0a-3), the measured image sizes (0b), the device checks and the A/B.

## Acceptance criteria

- [x] `linux/package/joey64` pins one release tarball by SHA-256, keeps the source through `legal-info`, carries no Joey64 source, and refuses a tarball that needs a newer glibc or a missing library.
- [x] No marker file or flag turns Joey64's update check off.
- [x] `joey64.json` exists, with a game's entry and the library's; Joey64 is the `n64` and `n64dd` default with no `devices` block; `retroarch.json`'s n64 default line is removed; only `joey64.json` names the package.
- [x] `mods/hotkeys/linux/joey64.json` serves both definitions; the quit timeout is 10 s on both builds.
- [x] The seed's writers and guards are in `mods/joey64/seed.sh`, used by Android's hook and Linux's `first-run.sh`; Android's output is unchanged byte for byte; Linux seeds as the game user, never as root, never over a used profile, a link or a FIFO.
- [x] ROM seeding adds Joey64's folders on Linux through the shared writer's plain form.
- [x] `readJoey64` reads its Linux folder through `ReaderPaths::joey64Files`; the BIOS installer has a layout-only `joey64` slot that is silent on Android.
- [x] T3: PanVK and the loader in the Panfrost tiers, SDL2 and SDL3 with Vulkan, the opt-in only in `joey64-run` on RK3566; the D11 amendment recorded.
- [x] README, HOTKEYS, BIOS, DECISIONS, PARITY, FEATURE-GAPS, IMPLEMENTATION, `linux_handheld_plan.md`, overlay.md and TODO updated; joey64def-7 superseded.
- [x] The tarball's hashes pinned at the fork's first release.
- [x] The fork's release published.
- [ ] An image built with it.
- [ ] Host suites pass in CI; device checks 1 to 21 and A1, A2 pass; the A/B is recorded and applied.

## Open questions

1. **Which profiles get Joey64.** Decided by Kristopher on 2026-12-21: (b), Joey64 everywhere, the 1 GB ARC-S included (PARITY PA-250). Device check 7 records whether the ARC-S carries it.
2. **Opening these PRs in thimsy-os.** Decided: this design went to thimsy-os as a draft against `linux-next`; the owner then asked for it to be implemented in full in this PR (2026-12-21).
3. **How the package gets Joey64.** Decided: the fork's release tarball pinned by SHA-256, the fork's source as the actual source.
4. **The Java runtime.** Decided: the tarball's trimmed JRE under `/usr/lib/joey64/jre`.
5. **Vulkan on RK3566.** Decided: plan for Vulkan; T3 ships PanVK for Joey64 on RK3566 behind the A/B.
6. **The 64DD IPL on Android.** Open for the owner: Android could install it into `emulator_config/joey64/bios` on the card too, which would reverse joey64-4 (PARITY PA-252).
