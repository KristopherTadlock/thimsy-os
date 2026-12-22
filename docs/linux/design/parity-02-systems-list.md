# Linux: ship the full systems list
> Part of the Linux parity plan of 2026-12-20 (plan item 2 of 20). Implemented in #123 (DECISIONS.md, PARITY-02; PARITY.md PA-234); device checks in TEST-PLAN.md.

## Problem

On Android, a fresh install's Game Systems list holds the build's 41 systems from `mods/nano-systems.txt`, each shown once its folder has games. On Linux a fresh install lists only Nano's 15 built-in systems plus the PortMaster playlist. Sega CD, 32X, TurboGrafx-16 and -CD, Virtual Boy, the Atari systems, ColecoVision, MSX, WonderSwan and Color, Famicom Disk System, 3DO, Saturn, ScummVM, Arcade, FinalBurn Neo and Neo Geo never appear, even where an emulator is built, and their pack-in games are copied to the games drive but never listed. The user has to add each system by hand in Game Systems.

Evidence on linux-next 6355ac24:

- `NanoMenu::initXmbSystems()` (`nano/NanoMenuXmb.cpp:348-356`) seeds `/data/system/nano_systems.json` when it is missing: `seedSystemsConfig()` (line 931) loads `nanosys::kBundledSystems`, `/system/etc/gammaos/nano_systems.json` (`nano/NanoSystemsHeal.h:37`), and otherwise falls back to `kXmbSystemDefs` (lines 241-280, 15 systems).
- Android builds that file in `mods/50-nano.sh` (nano-144, lines 221-226): `scripts/nano_systems.py mods/nano-systems.txt <daijishou> <icons_retroarch> <apps.list> mods/retroarch-cores.txt <out> <games pkg>`, then installs it as `/system/etc/gammaos/nano_systems.json`; a setup step copies it to `/data/system/` on a fresh setup (lines 232-239). `mods/nano-systems.txt` and `scripts/nano_systems.py` are identical on linux-next and nano-144.
- Nothing under `linux/` writes the file (`grep -rn nano_systems linux/` finds only a schema comment). DECISIONS W7-THEME-8 says so: "nano_systems.json, which only the Android build makes". `linux/package/thimsy-data/assets.list` has no `gammaos/nano_systems.json` row.
- On Linux `/system/etc` is a link to `/usr/share/thimsy/system/etc` (`linux/board/common/post-build.d/10-android-links.sh`), which thimsy-data fills from the asset export (`THIMSY_DATA_ETC`, `thimsy-data.mk`). So the Linux install path for the file is `/usr/share/thimsy/system/etc/gammaos/nano_systems.json`.
- `platformSystemsAdd()` (line 1045) adds only Linux's `ports` playlist. `seedEmuDefaults()` stores the image defaults but does not apply them to the seeded systems.

Correction to the parity review: `mods/nano-systems.txt` has 41 systems, not 42 (the 15 built-in ones plus gc, wii, n3ds, xbox, ps2, saturn, segacd, sega32x, pcengine, pcenginecd, virtualboy, atari2600, atari5200, atari7800, atarilynx, colecovision, msx, wonderswan, wonderswancolor, fds, 3do, scummvm, arcade, fbneo, neogeo, androidgames).

A related finding while checking: the seeded systems keep their seed's launch fields on Linux. `kXmbSystemDefs` names Android cores, so GBA's seeded core is `gpsp`, which `features/cores-extra.fragment` builds, and a fresh Linux GBA game starts in gpSP, not in `mgba`, the light default CU-CORES-2 chose. Only systems adopted from a card take the device's image default (`esdeStoreAdoptSystems`, `NanoMenuXmb.cpp:1440-1455`). Seeding Android's 41-system file as it is would spread this to every system (NES `mesen`, PlayStation `mednafen_psx_hw`, Arcade `mamearcade`), so this PR fixes it too.

## Goal

A fresh Linux install, and a device after Restore Default Settings, seeds the same systems list as Android minus the systems no Linux emulator can ever run, each system starting with Linux's image default emulator, and systems with no emulator on the device disabled there until one is chosen.

## Scope

- A Linux mode for `scripts/nano_systems.py`, run by `linux/build.sh`'s asset step, and the file shipped by thimsy-data.
- `mods/emulators/retroarch.json`: the three systems Android lists that Linux's RetroArch definition lacks (fds, pcenginecd, neogeo).
- Shared rule: a seeded system takes the platform's image default (Android unchanged).
- Tests.

## Not in scope

- Building the light profile's emulators (plan item 3) and the install-aware defaults (also plan item 3; this item depends on it).
- Saturn on RK3566 (#119).
- Adding the new systems to an existing Linux install's list (Settled 1: as on Android, only a fresh setup gets the file).
- The heavy Android-only systems (GameCube, Wii, 3DS, PS2, Xbox): FEATURE-GAPS Q-21, "Later".
- `check_system_art.py` on Linux (W7-THEME-8); it can be turned on later now that the file exists.

## Proposed fix

### 1. Generate the file at build time from the same source

- `scripts/nano_systems.py` gains an optional `--linux DEFS_DIR` argument. In that mode:
  - `APPS_LIST` and `RETROARCH_CORES_TXT` are not read (pass `-`); the package and core checks against Android's lists are skipped.
  - A system is kept only when some definition in `DEFS_DIR` (`mods/emulators/*.json`, the shipped ones) lists its folder in `systems`. Dropped today: gc, wii, n3ds, xbox, ps2, androidgames (Linux's counterpart of Android Games is the PortMaster playlist, CU-W40-D10-2). The script prints each dropped system so a build log shows it.
  - Order, names, short names, icons, extensions and the player's launch fields stay as Android's; the icon and player checks against the catalog and icon folders still run. The launch fields are only a starting point; step 3 replaces them on the device.
  - The output keeps Android's format (`{"version": 1, "systems": [...]}`), so `loadBundledSystems` reads it unchanged.
- `linux/build.sh`'s asset step (after the arcade tables, before `assets_allowlist.py filter`): run HEAD's `scripts/nano_systems.py --linux <HEAD's mods/emulators>` with HEAD's `mods/nano-systems.txt` and the export's `nano_xmb/daijishou` and `nano_xmb/icons_retroarch`, writing `$assets/export/gammaos/nano_systems.json`. Same pattern as the arcade step (`git show HEAD:...`), so the file follows the commit being built. A failure stops the build, as on Android.
- `linux/package/thimsy-data/assets.list`: `keep gammaos/nano_systems.json data: the build's game systems (Apache-2.0)`. thimsy-data's install then puts it at `/usr/share/thimsy/system/etc/gammaos/nano_systems.json`, which is `kBundledSystems` through the `/system/etc` link. No Nano path changes.

Android's build is unchanged: it does not pass `--linux`.

### 2. Linux's RetroArch definition covers Android's RetroArch systems

`mods/emulators/retroarch.json` adds `fds`, `pcenginecd` and `neogeo` to `systems`, and defaults that match Android's players: `fds` `mesen` (built in apps-alpha), `pcenginecd` `mednafen_pce_fast`, `neogeo` `fbneo` (both in the light profile, plan item 3). `linux/tests/test_emulator_defs.py` already validates the file against `linux/schema/emulator-def.schema.json`; the names are ES-DE folder names, which `goodSystem` requires.

### 3. A seeded system starts with the image default (shared, android-surface)

- A pure rule in `nano/NanoSystemsHeal.h/.cpp`: `takeImageDefaults(std::vector<SeededLaunch>*, const std::map<std::string, ImageDefault>&)` (as built: `SeededLaunch` carries an `XmbSystem`'s launch fields, and `NanoMenu::EmuDefault` is `nanosys::ImageDefault`) sets each system's launch fields (`launchType`, `coreSo`, `packageName`, `launchPkg`, `launchIntent`, cleared `launchArgs`) from its default by `romDir`, else `id`: `nanosys::findImageDefault`, the one lookup `emuDefaultFields` also makes.
- `initXmbSystems()`: when `seeded`, after `seedEmuDefaults()` and before `systemsWithoutEmuOff()`, call it when `nanoplat::get().emulators->imageDefaults()` is not empty (Linux). The firmware's list is empty, so Android keeps the seed's fields exactly as today. The order matters: `seedEmuDefaults()` writes `nano_emu_defaults.json`, which `emuDefaultFields` reads.
- `systemsWithoutEmuOff()` then disables, on this device only (`systemNoEmulatorHere`, OA-55 Q15), each system with no image default. With plan item 3's change, a default whose emulator is not installed is no default, so a system with nothing to run on this device is off until the user picks an emulator.

### 4. What the user sees

Nano hides a system until its folder has games (unchanged shared rule), so the longer list does not crowd the home: the pack-in games make their systems appear, and the rest appear when the user adds games.

### 5. Interplay

- `imageDefaults` and `seedEmuDefaults` (OA-38): unchanged; defaults are still stored once, on the first run.
- `platformSystemsAdd`: still adds `ports` once; the dropped `androidgames` avoids a second, broken "games" playlist.
- A card in store mode (OA-56, OA-60): the card's systems are merged with the device's at run time by platform, in the view only; a card system new to the device takes this device's default or is disabled here (`esdeStoreAdoptSystems`). A longer device list means more card systems match an existing device system, which is the intended one-entry view. Nothing writes the card's list.
- Restore Default Settings erases `/storage/.config`, which holds `/data/system/nano_systems.json`, so the next start seeds the full list.

## Dependencies

- Plan item 3 (light profile emulators; defaults only point at installed emulators): required. Without its `imageDefaultsFor` change, systems whose core is not built (PC Engine, Atari, MSX and others on today's images) keep a default, stay enabled and fail to launch. Merge item 3 first, or carry its `imageDefaultsFor` change here if item 3 slips.
- Plan item 1 (first-boot setup): independent; both are needed for a complete first home.
- Plan item 17 (SeedlessDS on Linux): changes the `nds` image default from melonDS DS (the interim default) to SeedlessDS; the seeded `nds` system takes whichever default the image has, so nothing here changes with it.
- #119 (YabaSanshiro 2): gives Saturn a default on RK3566; until then Saturn is disabled there by step 3, which is correct.
- SYNC54 (#110 to #113) changes `NanoMenuXmb.cpp` and `NanoSystemsHeal.h` (7 lines); rebase whichever lands second.

## Risks

- A future edit of `mods/nano-systems.txt` for Android that adds an Android-only system is dropped on Linux silently except for the build log line; the test below pins today's dropped set so a change is noticed.
- The seed's launch fields are replaced only on the first run; installs seeded before this PR keep `gpsp` for GBA and the 15-system list (Settled 1, as Android's fresh-setup-only copy).
- The image grows by one small JSON file (about 25 KB).

## Testing

### Host

- `tests/unit/test_config_scripts.py` (quick mode): `nano_systems.py --linux` on a fixture definitions folder keeps systems listed by a definition, drops the others and names them, keeps Android's order, and still fails on a missing icon or player. A second case runs it on HEAD's `mods/nano-systems.txt` and `mods/emulators` and asserts the dropped set is exactly gc, wii, n3ds, xbox, ps2, androidgames.
- `tests/unit/test_data_lint.py`: the existing `test_nano_systems` still passes for Android's mode.
- `nano/test/unit/NanoSystemsHeal_test.cpp` (check-unit): `takeImageDefaults` sets a core default, a package default, looks up by `romDir` then `id`, clears `launchArgs`, and leaves a system with no default unchanged.
- `linux/tests/test_emulator_defs.py`: `retroarch.json` lists fds, pcenginecd and neogeo with their defaults.
- `linux/tests/test_packages.py` (or a new `test_systems_asset.py`): `assets.list` keeps `gammaos/nano_systems.json`, and `build.sh`'s asset step runs `nano_systems.py --linux` before the filter.
- New headless scenario `nano/test/host/scenarios/systems_seed_linux.jsonl`: boot with a bundled `nano_systems.json` in the jail's `/system/etc/gammaos` and host image defaults; the written `/data/system/nano_systems.json` has the bundled systems, NES and GBA carry the defaults' cores, and a system without a default is disabled here.

### Device (RG ARC-D / ARC-S)

1. Fresh card: Game Systems lists the kept systems (about 35, with Ports); `/usr/share/thimsy/system/etc/gammaos/nano_systems.json` is there.
2. The home shows a system for each pack-in game whose emulator is installed, including Sega CD, 32X and, with plan item 3, the Atari, PC Engine and MSX ones.
3. Start the GBA pack-in game: RetroArch runs `mgba` (its title in RetroArch's Quick Menu > Information).
4. A system whose emulator is not installed on this device (for example Saturn on an image built without `BR2_PACKAGE_YABASANSHIRO2`) is not shown and is marked off in Game Systems.
5. Restore Default Settings: after the wizard, the same list comes back.

## Acceptance criteria

- [ ] `scripts/nano_systems.py --linux` exists, and Android's call in `mods/50-nano.sh` is unchanged.
- [ ] `linux/build.sh` writes `gammaos/nano_systems.json` into the asset export, and `assets.list` keeps it.
- [ ] `retroarch.json` covers fds, pcenginecd and neogeo.
- [ ] A seeded system takes the image default on Linux; the firmware path is unchanged (the rule runs only with a non-empty `imageDefaults()`).
- [ ] The host tests above pass in CI; the Android build check is green after the patch regeneration.
- [ ] Device checks 1 to 5 pass.

## Success criteria

- A user who puts games for any Android-listed system that Linux can run on a fresh Linux card sees that system on the home without adding it by hand.
- Every pack-in game whose emulator is installed is listed and starts in Linux's chosen default emulator.

## Settled (owner, 2026-12-20)

The owner's rule: where Android has a defined behaviour, Linux matches it.

1. Existing installs keep their list; only a fresh setup and a factory reset get the full one. Android copies `nano_systems.json` into `/data/system/` only when `FRESH_SETUP` is 1 (`wt-android` `mods/50-nano.sh:232-239`), so an upgraded Android device keeps the list it had. Linux does the same: Nano's `seedSystemsConfig()` seeds only when `/data/system/nano_systems.json` is missing, which is a fresh install or a Restore Default Settings. No one-time merge is added.
2. The Linux list leaves out, at build time, every system no shipped emulator runs. Android's list only ever holds systems whose player the image installs: `scripts/nano_systems.py` fails the build when a system's app is not in `apps.list` or its core is not in `retroarch-cores.txt` (lines 78-99). On Linux every definition in `mods/emulators` ships (thimsy-emulators, `linux/build.sh:340`), so the `--linux` mode keeps a system only when a definition lists it, and drops gc, wii, n3ds, xbox, ps2 and androidgames today. A system whose emulator is defined but not installed on this device (a per-family package) stays in the list and is turned off on this device at run time (step 3), the Linux counterpart of Android building a different image per device.

None open.
