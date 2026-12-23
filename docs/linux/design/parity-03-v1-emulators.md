# Linux: build the light profile's emulator set in release images, and default only to installed emulators
> Implemented in this PR (written, uncompiled here; CI builds and runs the host tests). Part of the Linux parity plan of 2026-12-20 (plan item 3 of 21). The pins are done (CU-PARITY03-6). Still owed: the device checks (Verification), the hashes, and the melonDS DS core's FetchContent parts as pinned `_EXTRA_DOWNLOADS`.

> **Owner decisions, 2026-12-20.** Kristopher: "We are focusing on the light profile. Seedless will be the default." For arcade: "ship FB Neo core and the MAME 2003 core, but leave the up-to-dated MAME full core out." For the rest the trimmed set applies: no libretro core that only duplicates a standalone emulator already in the image. So this PR builds the light profile's set listed below, DraStic leaves the images, and the DS default becomes SeedlessDS once plan item 17 (SeedlessDS on Linux) lands. Until then melonDS DS is the interim DS default, so the DS pack-in game starts on the first image.

## Problem

On Android every system in the home has an emulator: RetroArch with about 30 cores plus PPSSPP, ScummVM, Flycast, Joey64 and the DS apps. A Linux image builds RetroArch with the 8 alpha cores, the 6 cores of `cores-extra`, the Flycast and Mupen64Plus standalones, DraStic and PortMaster. PSP, Neo Geo Pocket and PICO-8 are among Nano's 15 built-in systems and have pack-in games on the games drive, so they show on a fresh Linux home, and every one of those games fails to start. Arcade, FinalBurn Neo, the Atari systems, PC Engine, Virtual Boy, WonderSwan, ColecoVision, MSX, 3DO and ScummVM have no emulator at all.

Evidence on linux-next 6355ac24:

- `linux/configs/targets.json`: all four tier targets (`thimsy_v8_0`, `thimsy_v8_2`, and their `_release` twins) list `apps-alpha` and no `apps-v1`. `linux/configs/fragments/apps-v1.fragment` selects PPSSPP, ScummVM and 19 cores and is named by no target (DECISIONS CU-CORES-12: "`apps-v1.fragment` is no target's"). `tools/defconfig.py --build` also merges every `fragments/features/*.fragment`; only `cores-extra`, `drastic` and `portmaster` add emulators.
- `nano/platform/linux/Emulators.cpp` `imageDefaultsFor()` (line 260) keeps a default when its definition is visible on the device (`emudefs::visibleOn`) and, for a core, not hidden (`coreHiddenOn`). It never checks that the program or the core file is installed, unlike `applicationsFor` and `padActionAppsFor`, which use `runnableHere` (`emudefs::installed`). So `ppsspp.json`'s PSP default, and `retroarch.json`'s `mednafen_ngp` (ngpc) and `fake08` (pico8) defaults, are stored by `seedEmuDefaults` even though nothing is installed, and `systemsWithoutEmuOff()` (`nano/NanoMenuXmb.cpp:1026`) does not disable those systems. At launch `emuLaunchFallback` finds no runnable catalog player for them.
- `linux/package/mupen64plus/mupen64plus.mk:37`: `MUPEN64PLUS_GLIDEN64_VERSION = TODO`, while `features/cores-extra.fragment` selects `BR2_PACKAGE_MUPEN64PLUS=y` in every tier.
- Package pins and hashes are pending for nearly everything (OA-36, G10): every `linux/package/libretro-*/*.mk` has `_VERSION = TODO`, the alpha cores included, waiting for `mods/retroarch-cores.src.lock` (decision I10, read from the Android build's cores by `scripts/core_sources.py`; the lock does not exist yet). `ppsspp.hash`, `scummvm.hash` and `mupen64plus.hash` carry the "filled in at the first download" TODO. Three v1 cores, `mupen64plus_next`, `melondsds` and `yabasanshiro`, are not in Android's `mods/retroarch-cores.txt`, so I10's lock can never pin them.
- DraStic: nano-144's `mods/15-update-apps.sh` (lines 2-7, 42-47) removes DraStic and drastic-nano as "closed apps with no grant to redistribute them". Linux ships DraStic's binary as the DS default: `features/drastic.fragment` sets `BR2_PACKAGE_DRASTIC=y` in every tier, `linux/package/drastic/drastic.mk` sets `DRASTIC_LICENSE = Proprietary` and `DRASTIC_REDISTRIBUTE = NO`, and `mods/emulators/drastic.json` names it the `nds` default.

Correction to the parity review: it says the N64 and Dreamcast standalones are reached "only by fallback" and "work". `mupen64plus.json` and `flycast.json` carry no `defaults`, so that is right, but the Mupen64Plus standalone cannot be built at all until GLideN64 is pinned; today's N64 fallback works only on paper.

## Goal

Release and dev images carry the light profile's emulator for every system Android's home lists that Linux can run (OA-67), each system's stored default names an emulator that is installed on that image, and the image ships no emulator Thimsy has no grant to redistribute.

## Scope

- A features fragment that selects the light profile's set in every tier.
- Install-aware image defaults in `Emulators.cpp`, with ordered fallbacks.
- `defaults` entries for the Flycast and Mupen64Plus standalones, which become the N64, Dreamcast, Naomi and Atomiswave defaults (their libretro cores are left out as duplicates); melonDS DS as the interim DS default until plan item 17.
- DraStic out of the images (the owner's decision), with a documented user-supplied route.
- The GLideN64 pin and the pin sources for the three cores Android does not build.
- A static test that every built-in system with a pack-in game has an installed default on every tier.

## Not in scope

- Filling the pins and hashes themselves: that is the G10 first-build window for every package (OA-36). This PR adds packages to that list and must not make it worse.
- Saturn on RK3566: #119 (YabaSanshiro 2 standalone).
- PPSSPP 2.0 and `ppsspp.ini` seeding: #111 bumps `ppsspp.mk` to commit 30ac244e and #113 adds the seeding (both SYNC54); this PR only turns PPSSPP on.
- ScummVM's pack-in entry in `scummvm.ini` (FEATURE-GAPS E-25, needs E-24): follow-up once ScummVM is in the image.
- The full systems list (plan item 2), which depends on this PR.
- Button Map readers for the standalones (plan item 11).
- SeedlessDS on Linux and the switch of the DS default to it (plan item 17).
- Medium, Large and Ultra profiles (OA-67: later).

## Proposed fix

### 1. Select the light profile's set in every tier

Add `linux/configs/fragments/features/emulators-light.fragment` (features fragments are merged into every tier by `defconfig.py --build`, CU-REG-BUILD; the features README says Buildroot selects for a feature go there, not in `apps-*`). Default selection:

| Package | Systems | Size (Android arm64 build, uncompressed, `mods/retroarch-cores.txt`) |
|---|---|---|
| libretro fbneo | fbneo, neogeo | 65.8 MB |
| libretro mame2003_plus | arcade, mame (light default, CU-CORES-2) | 39.5 MB |
| libretro stella, prosystem, a5200, mednafen_lynx | Atari 2600, 7800, 5200, Lynx | 6.1, 0.2, 0.3, 0.4 MB |
| libretro gearcoleco, bluemsx | ColecoVision, MSX | 1.1, 1.8 MB |
| libretro mednafen_vb, mednafen_ngp, mednafen_pce_fast, mednafen_wswan | VB, NGP/NGPC, PC Engine and CD, WonderSwan | 0.3, 0.5, 4.2, 1.3 MB |
| libretro fake08, opera | PICO-8, 3DO | 1.7, 0.4 MB |
| libretro melondsds | nds (interim default until plan item 17) | not in Android's list; to measure |
| PPSSPP, ScummVM (standalones on thimsy-sdl2) | psp, scummvm | not measured; to measure |

Known sizes add about 124 MB before EROFS compression.

What is in and out, for the owner to adjust:

| In the image | Out of the image |
|---|---|
| Arcade: FBNeo, MAME 2003 Plus (owner) | Arcade: `mamearcade`, the full current MAME (256.9 MB, owner) |
| Atari 2600, 5200, 7800, Lynx; ColecoVision; MSX; Virtual Boy; Neo Geo Pocket; PC Engine and CD; WonderSwan; PICO-8; 3DO (cores above) | libretro `flycast` (37.9 MB): duplicates the Flycast standalone |
| PSP: PPSSPP; ScummVM | libretro `mupen64plus_next`: duplicates the Mupen64Plus standalone |
| DS: melonDS DS until SeedlessDS (plan item 17) | libretro `yabasanshiro`: Saturn comes from #119's YabaSanshiro 2 |
| Kept from today: the alpha cores, `cores-extra` (with the Flycast and Mupen64Plus standalones), PortMaster | DraStic (owner) |

The owner settled N64 and Dreamcast on 2026-12-20: "Don't bother shipping the RetroArch cores. We'll ship Mupen64Plus, and we will ship standalone Flycast." This replaces OA-67's and CU-CORES-2's `mupen64plus_next` and `flycast` light defaults; DECISIONS gets an entry recording the change.

`apps-v1.fragment` is then removed (its content moves to the feature fragment, minus the left-out packages), and `docs/linux/DECISIONS.md` gets a CU entry replacing CU-CORES-12's note. Committed `configs/*_defconfig` files do not change (features fragments apply at build time).

Image size: the root slot is 1 GiB EROFS on RK3566 (`linux/board/rk3566/genimage.cfg:10, 67-71`). `docs/linux/firmware-sizes.md` section 12 lists RetroArch's shader and asset guesses and names `BR2_PACKAGE_RETROARCH_SLANG` as the switch if the root gets tight; CU-CORES-9 estimates `cores-extra` at about 80 MB. No image has been built, so the first build window measures the root with this set and records it in `firmware-sizes.md`. (`firmware-growth.md` covers linux-firmware on the info partition and is not affected.)

### 2. Image defaults name only installed emulators

In `imageDefaultsFor()`:

- Collect every candidate default per system (today the first one found wins, with a device-specific one replacing a plain one).
- A candidate counts only when installed: a core default when `<root><def.coreDir>/<core>_libretro.so` is a regular file (the test `coreOptionsFor` already makes, `Emulators.cpp:378`) and the core is not hidden; a standalone default when `emudefs::installed(def, root)` and `visibleOn`.
- Pick, among installed candidates: a device-specific default before a plain one; then RetroArch's definition (the light defaults, CU-CORES-2) before another; then definition file order (sorted by name in `NanoEmuDefs.cpp:691`).
- A system with no installed candidate gets no default, so on the first run `systemsWithoutEmuOff()` disables it on this device (OA-55 Q15) instead of listing games that cannot start.

Definitions: `mupen64plus.json` gains `"defaults": [{"system": "n64"}]`, `flycast.json` gains defaults for dreamcast, naomi and atomiswave. RetroArch's `mupen64plus_next` and `flycast` defaults stay in `retroarch.json`; with those cores left out they are skipped, and the standalones are the effective defaults. `retroarch.json` gains `{"system": "nds", "core": "melondsds"}` as the interim DS default; plan item 17 removes that entry in the same PR that ships `seedlessds.json` with the `nds` default, so no new ordering mechanism is needed.

Stored defaults are written once (OA-38), so existing installs keep theirs; the launch fallback still covers them.

### 3. DraStic out of the images (owner's decision)

- Delete `features/drastic.fragment` and `linux/package/drastic`.
- Remove `mods/emulators/drastic.json` from the shipped definitions, so its `nds` default and its package name `com.dsemu.drastic` are free for a user definition, since a user definition never replaces a shipped one (`mods/emulators/README.md`).
- The user-supplied route exists in code: `NanoEmuDefs.cpp:328-336` lets a user definition in `/storage/.config/thimsy/emulators/` run a program "under its own folder", `/storage/.config/thimsy/emulators/<id>/`. A user who owns DraStic copies the aarch64 binary there and writes a definition (kind standalone, `hook: preload`, `sdl: true`, rotation mode `sdl`; `LD_PRELOAD` in `env` is refused for user definitions, line 359, and the session preloads the hook itself). Document this in `mods/emulators/README.md` with a sample; `drastic-run`'s seeding of Thimsy's `drastic.cfg` does not apply to that route.
- The DraStic Data and Cheats Folder rows (S-1/drastic) then have nothing to act on, so they show only for an image definition of DraStic (none ships), not for a user-supplied one (CU-PARITY03-3).

### 4. Pins

- `mupen64plus.mk`: `MUPEN64PLUS_GLIDEN64_VERSION` is pinned to a commit of GLideN64's master (BUILD-2; it has made no release since 4.0, 2020).
- `libretro-melondsds.mk`: its pin cannot come from I10's lock (Android does not build it); pin an upstream release tag at G10, and record the exception to I10 in DECISIONS.
- `tools/lint_packages.py` keeps reporting the new packages as pending, as it does for the alpha cores.

## Dependencies

- Plan item 2 (full systems list) depends on part 2 of this PR; merge this first.
- Plan item 11 (Button Map for Flycast and Mupen64Plus standalones): more urgent once those are the N64 and Dreamcast defaults.
- Plan item 6 (hide rows with no backend): hides the DraStic folder rows.
- Plan item 17 (SeedlessDS on Linux): moves the DS default from melonDS DS to SeedlessDS.
- #111 (PPSSPP 2.0), #113 (ppsspp.ini seeding), #119 (Saturn). This PR touches none of their files except `mods/emulators/` definitions other than theirs.

## Risks

- Root size: about 124 MB known plus PPSSPP, ScummVM and melonDS DS unmeasured, on top of `cores-extra`. Mitigation: measure at the first build; the left-out packages stay out; slang shaders are the next switch.
- melonDS DS speed on RK3566 is unknown. It is only the interim DS default; DS games may run below full speed until plan item 17 ships SeedlessDS.
- G10 pins: melonDS DS needs a source outside I10's rule.
- Changing the selection order in `imageDefaultsFor` changes which default a device gets where two definitions name one system; the order is spelled out and tested.

## Testing

### Host

- `nano/platform/linux/tests/emulators_test.cpp` (`tests/run.sh cxx`): `ImageDefaultsSkipAnEmulatorThatIsNotInstalled` (definition visible, program missing: no default); `ImageDefaultsSkipACoreThatIsNotInstalled`; `ImageDefaultsFallToTheStandaloneWhenTheCoreIsMissing` (n64 gives `org.mupen64plusae.v3.fzurita`); `ImageDefaultsPreferRetroArchWhenBothAreInstalled`; `ADeviceSpecificDefaultStillWins` (saturn on rk3588 with `mednafen_saturn` installed). The existing `ImageDefaultsComeFromTheDefinitions` gets installed fixtures.
- `linux/tests/test_defconfig.py`: every tier's build-time defconfig selects the chosen v1 packages, selects `LIBRETRO_FBNEO` and `LIBRETRO_MAME2003_PLUS`, leaves `LIBRETRO_MAMEARCADE`, `LIBRETRO_FLYCAST`, `LIBRETRO_MUPEN64PLUS_NEXT`, `LIBRETRO_YABASANSHIRO` and `DRASTIC` unset, and `apps-v1` is gone from `targets.json` and the tree.
- New `linux/tests/test_defaults_installed.py`: for each tier, every system with a pack-in game in `mods/bundled-roms.txt` that some shipped definition lists has a default whose package is selected (cores mapped to `BR2_PACKAGE_LIBRETRO_<CORE>`, standalones to their package), except systems a definition hides on every family that tier serves.
- `linux/tests/test_emulator_defs.py`: the new `defaults` entries validate; `drastic.json` is no longer shipped.
- `linux/tests/test_packages.py` and `lint_packages.py`: new packages reported pending, none failed; `mupen64plus.mk` has no `TODO` once pinned.

### Device (RG ARC-D / ARC-S)

1. Fresh card: the PSP, Neo Geo Pocket and PICO-8 pack-in games each start and reach gameplay.
2. Atari 2600, PC Engine, Virtual Boy, 32X and ScummVM pack-ins start.
3. The Nintendo DS pack-in starts in melonDS DS (the interim default); note the frame rate on the ARC-S (1 GB) and ARC-D (2 GB) as the baseline plan item 17 is compared with.
4. A Dreamcast and an N64 game start in the Flycast and Mupen64Plus standalones as their default (no fallback line in `nano.log`). An arcade game starts in MAME 2003 Plus and a Neo Geo game in FBNeo.
5. `/run/thimsy/log/nano/nano.log` at first start: "image default emulators: N systems", and no default names a missing program.
6. `df` on the root and the build's EROFS size are recorded in `firmware-sizes.md`; the root fits its 1 GiB slot.
7. No `drastic` file under `/usr/share`.

## Acceptance criteria

- [ ] `features/emulators-light.fragment` exists, `apps-v1.fragment` is removed, and DECISIONS records the change and the left-out packages.
- [ ] `imageDefaultsFor` skips emulators that are not installed and orders candidates as described; tests cover each rule.
- [ ] `mupen64plus.json` and `flycast.json` carry fallback defaults; `retroarch.json` names `melondsds` for nds until plan item 17.
- [ ] DraStic is not selected in any tier, `linux/package/drastic` is gone and `drastic.json` is not shipped.
- [x] `mupen64plus.mk` no longer has `GLIDEN64_VERSION = TODO` (BUILD-2), and the pin-source exception is recorded (CU-PARITY03-4, -6).
- [ ] Host suites pass in CI (`tests/run.sh cxx`, `tests/run.sh linux`).
- [ ] Device checks 1 to 7 pass, with the root size recorded.

## Success criteria

- Every built-in system shown on a fresh Linux home starts its games; no pack-in game ends in "The game did not start".
- Arcade, Atari, PC Engine, MSX, WonderSwan, 3DO and ScummVM games play on Linux as on Android, with the light profile's emulators.
- The Linux image redistributes nothing without a grant.

## Open questions

Settled by the owner on 2026-12-20:
- DraStic: dropped from the images; SeedlessDS becomes the DS default through plan item 17, with melonDS DS in between.
- Arcade: FBNeo and MAME 2003 Plus in, the full current MAME (`mamearcade`) out.
- N64 and Dreamcast: the standalone Mupen64Plus and Flycast only; their RetroArch cores are not shipped (replaces OA-67's light defaults for those systems).
- The rest: the trimmed set; libretro cores that only duplicate a standalone are left out (table above).

None open.
