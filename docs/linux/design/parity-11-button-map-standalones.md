# Linux: Button Map for the Flycast and Mupen64Plus standalones
> Implemented in #132 (DECISIONS.md CU-PARITY-11); device checks pending. Part of the Linux parity plan of 2026-12-20 (plan item 11 of 20).

## Problem

On Android, Nano's Button Map (function + the Button Map Button over a game, FEATURE-GAPS Q-9) shows Flycast's and M64Plus FZ's real binds, read from each app's own files. On Linux the same overlay over Flycast 2.7 or Mupen64Plus 2.6.0 shows Android's binds or defaults, which say nothing about what the Linux emulator does.

Evidence on linux-next 6355ac24:

- `nano/platform/linux/ButtonMapPaths.cpp` `pathsFor` (:130-167) fills `ReaderPaths` for RetroArch, PPSSPP (`ppssppMemstick`), ScummVM (`scummvmIni`), DraStic (`drasticCfg`) and Ports (`portsSystem`). Nothing for Flycast or Mupen64Plus. `ReaderPaths` (`nano/NanoButtonMap.h:371-410`) has no field for them.
- `readFlycast` (`nano/NanoButtonMapReaders.cpp:1718-1789`) finds Flycast's home through `flycastHomeAt` (`nano/NanoAppFiles.cpp:668`), which reads the Android app's prefs (`appdef::kFlycastPrefs`, `NanoAppFiles.h:33`) and falls back to `/storage/emulated/0/Android/data/com.flycast.emulator/files` (`kFlycastDefHome`, :34). It looks for `Android_<pad name>.cfg` and, failing that, shows `flycastDefaults` in Android key codes (:1665-1684).
- `readM64PlusFz` (`NanoButtonMapReaders.cpp:2526-2595`) reads `/data/data/org.mupen64plusae.v3.fzurita/...` prefs and `Profiles/controller.cfg`, falling back to M64Plus FZ's built-in "Android Gamepad" profile in Android key codes (`kM64BuiltIn`, :2481-2487). Its title says "M64Plus FZ".
- Both are reached on Linux because the Linux definitions stand in for the Android apps: `mods/emulators/flycast.json` lists the package `com.flycast.emulator`, `mupen64plus.json` lists `org.mupen64plusae.v3.fzurita`, and the Linux hotkey profiles carry the Android ids (`mods/hotkeys/linux/flycast.json`, `mupen64plus-fz.json`), so `emulatorForPackage` (`nano/NanoButtonMap.cpp:747`) picks `flycast` and `mupen64plus-fz`, and `build()` calls the two readers (`NanoButtonMapReaders.cpp:2804`, :2812).

**A larger problem found while checking this (not in the parity review).** Mupen64Plus 2.6.0's SDL input plugin, in its default fully automatic mode, looks the joystick's name up in `InputAutoCfg.ini` in its data folder; with no matching section it gives controller 1 to the keyboard (upstream `mupen64plus-input-sdl` 2.6.0, `src/config.c` around "Forcing default keyboard configuration", and `src/autoconfig.c` `auto_compare_name`, which needs every word of a section's name in the joystick's name). The 2.6.0 file has 159 sections and none matches "Thimsy Gamepad". The Linux definition passes `--datadir /usr/share/mupen64plus` (`mods/emulators/mupen64plus.json`) and the package writes nothing to `mupen64plus.cfg` (definition note 3). So, once it builds, the Mupen64Plus standalone likely cannot be played with the built-in controls at all. Flycast does not have this problem: with no mapping file it builds one from SDL's game-controller mapping (upstream `core/sdl/sdl_gamepad.cpp` `DefaultInputMapping(SDL_GameController*)`), which padd provides (`/run/thimsy/input/gamecontrollerdb.txt`).

Also noted: `mupen64plus.mk` has `MUPEN64PLUS_GLIDEN64_VERSION = TODO` (:37), so the package does not build yet. Plan item 3 fixes builds; this PR does not.

## Goal

The Button Map over Flycast and Mupen64Plus on Linux shows the binds the emulator will actually use for the pad in hand, in Linux's input space, and Mupen64Plus gets a working controller profile for Thimsy Gamepad.

## Scope

- Part A: Linux places for the two emulators in `ReaderPaths`, from the definitions.
- Part B: a Linux branch in `readFlycast` for Flycast 2.7's SDL mapping files and SDL defaults.
- Part C: a Linux branch in the Mupen64Plus reader for `mupen64plus.cfg` and `InputAutoCfg.ini`.
- Part D: an `InputAutoCfg.ini` section for Thimsy Gamepad shipped with the Mupen64Plus package, so N64 plays and the reader has something real to show.
- Host tests with fixtures, and device checks.

## Not in scope

- Fixing the Mupen64Plus build (`GLIDEN64_VERSION`, hashes): plan item 3.
- Flycast per-game (`SDL_<name>_<gameId>.cfg`) and per-instance (`SDL_<name>-sdl_joystick_<n>.cfg`) mapping files: noted in the overlay, not resolved (see Risks).
- ROM-folder seeding for Flycast (`romSeedSettingsFileFor`, in #111 slice 2).
- Android's readers: unchanged.
- Making these the default emulators for N64 or Dreamcast (plan item 3).

## Proposed fix

### Part A: places (`nano/NanoButtonMap.h`, `nano/platform/linux/ButtonMapPaths.{h,cpp}`)

Add to `ReaderPaths`, in the "standalones" block, with the same "empty means Android's" rule as the others:

```
std::string flycastHome;      // Flycast's config folder (emu.cfg, mappings/); "": the Android app's
std::string flycastSystemMappings;   // a second mappings folder read after the user's ("": none)
std::string m64Cfg;           // Mupen64Plus' mupen64plus.cfg ("": not this emulator's Linux build)
std::string m64DataDir;       // its shared data folder (InputAutoCfg.ini)
```

Linux's `pathsFor` fills them from the definitions (`nanolinux::emulatorDefinitions()`, `platform/linux/Emulators.h:77`; `Definition::configHome` and `configMain`, `NanoEmuDefs.h:138-139`), taking up the header's TODO (`ButtonMapPaths.h:23-26`): `flycast` -> `configHome` (`/storage/.config/flycast`), `/etc/flycast/mappings` (the package's system mappings, `linux/package/flycast/flycast.mk`, `FLYCAST_INSTALL_KEYBOARD_MAPPING`); `mupen64plus` -> `configMain` (`/storage/.config/mupen64plus/mupen64plus.cfg`) and the `--datadir` argument of its first launch entry (`/usr/share/mupen64plus`). Constants with the same values stay as the fallback when no definition names them, as `kScummvmIni` does now. `pathsFor` stays pure (the definitions are passed in) so `buttonmappaths_test` covers it.

The pad in hand: Android's map is for the pad that pressed the chord, `sys.gammaos.nano.bmap_dev` (`NanoMenuButtonMap.cpp:343`; wt-android patch :54782-54796). Linux's seam reads player 1's node only (`nanoseam::buttonMapPaths`, `ButtonMapPaths.cpp:174-187`). It changes to read the node of the `bmap_dev` pad when that names a padd mirror (its `/dev/input/event*` by the mirror's id), and player 1's otherwise, so the SDL numbers belong to the pad in hand, as on Android.

### Part B: Flycast on Linux (`readFlycast`)

When `env.paths.flycastHome` is set (and `sdlPads` is true):

- Mappings folder: `emu.cfg`'s `[config] Dreamcast.MappingsPath` when absolute (as today), else `<flycastHome>/mappings`.
- File name: Flycast's `GamepadDevice::make_mapping_filename` (upstream `core/input/gamepad_device.cpp:587-608` at v2.7): `SDL_` + the pad's name with `/ \ : ? * | " < >` replaced by `-`, + `.cfg` (with `_arcade` before `.cfg` for NAOMI and Atomiswave, the `dreamcast` system otherwise). The existing `flycastSanitize` already does the replacement. Read the user folder first, then `flycastSystemMappings`.
- Codes: Flycast's SDL binds are SDL joystick numbers, not evdev codes. `[digital] bindN = <n>:<action>` is button `n`, resolved with the existing `padButtonCode(paths, n)`; a value `((hat + 1) << 8) | dir` (dir 0 up, 1 down, 2 left, 3 right) is hat `hat`, which on Thimsy Gamepad is `ABS_HAT0X`/`ABS_HAT0Y`; `[analog] bindN = <n><+|->:<action>` is axis `n`, resolved with `padAxisCode`. The pad is the one in hand: Thimsy Gamepad's codes come from `paths.padKeys`/`padAbs`; for an external pad's mirror the same numbering applies to that pad's node, which the seam reads for the pad that pressed the chord (Part A's last paragraph).
- Actions: the existing `flycastAction` table, plus `btn_screenshot` (in the shipped `SDL_Keyboard.cfg`) as a hotkey "Screenshot", and `btn_d` and `btn_dpad2_*` ignored as today.
- No file: Flycast's own SDL defaults for a game controller, in SDL element form (`sdlInputs`), transcribed from upstream `DefaultInputMapping(SDL_GameController*)` (`core/sdl/sdl_gamepad.cpp`, the non-arcade branch): A, B, X, Y to the Dreamcast A, B, X, Y; left trigger axis to L, else the left shoulder to L; with trigger axes the shoulders are Z and C; Start; the d-pad; Guide to service; Back to the Flycast menu; the left stick to the analog stick. On Thimsy Gamepad without trigger axes (both ARCs) SDL's `lefttrigger` is `BTN_TL2` (padd's `core/Mappings.cpp:85-86`), which Flycast's `map_axis` takes as a button bind, so L and R are the L2 and R2 buttons and the shoulders are Z and C. `res.source = kDefaults`, note "Flycast's defaults for this pad".
- Version: the mapping's `[emulator] version` check (`< 3` -> defaults) stays.

The Android branch (prefs, `Android_` names, key codes) runs unchanged when `flycastHome` is empty.

### Part C: Mupen64Plus on Linux

A new reader function `readMupen64plusLinux` in `NanoButtonMapReaders.cpp`, called from `readM64PlusFz` when `env.paths.m64Cfg` is set (so the dispatch at :2812 is unchanged). It sets `res.emulatorName = "Mupen64Plus"`.

1. Read `[Input-SDL-Control1]` from `m64Cfg` (Mupen's config is an INI with quoted strings; the existing `parseIni` plus stripping the quotes). Read `mode` (0 manual, 1 named auto, 2 fully automatic; missing is 2, as `config.c` treats it).
2. Mode 0: the section's binds are what Mupen uses. Mode 1 or 2: the section is rewritten from `InputAutoCfg.ini` at each start, so read `<m64DataDir>/InputAutoCfg.ini` and pick the section for the pad's name with input-sdl's own rule (a port of `auto_compare_name`: an optional `Unix:` or `Linux:` prefix, every word of the section name found case-insensitively in the pad name, the best score wins, a perfect match scores more). No match: `res.source = kNotMapped`, `notMappedWhere = "Mupen64Plus uses the keyboard for this controller"`, and the keyboard binds are not drawn.
3. Values: each control can carry `key(<sdl keysym>)`, `button(<n>)`, `axis(<n><+|->[,deadzone])` and `hat(<n> <Up|Down|Left|Right>)` in one string (`config.c:203-261`); each found part becomes an input (`padButtonCode`, `padAxisCode`, the hat as `ABS_HAT0*`; keys as `Input::other("Keyboard ...")`). The two sticks are `X Axis = axis(0-,0+)` style pairs.
4. Anchors: the N64 names map to the existing anchor ids (`m64Anchor`: "A Button" -> `btn-a`, "B Button" -> `btn-b`, "Z Trig" -> `btn-z`, "Start", "L Trig", "R Trig", "C Button R/L/D/U", "DPad R/L/D/U", "X Axis"/"Y Axis" -> the stick), so the N64 drawing and labels are shared with Android.
5. Hotkeys: Mupen's `[CoreEvents]` `Joy Mapping Save State`, `Joy Mapping Load State`, `Joy Mapping Fast Forward`, `Joy Mapping Stop` when set (format `J<n>B<b>` and the like), as hotkeys; the universal hotkeys come from the hotkey profile as for every emulator.

### Part D: a Thimsy Gamepad profile for Mupen64Plus (`linux/package/mupen64plus`)

- New file `linux/package/mupen64plus/InputAutoCfg-thimsy.ini`: one section, `[Thimsy Gamepad]`, written by position from M64Plus FZ's "Android Gamepad" profile (`kM64BuiltIn[0]`), so the N64 controls feel as on Android: A on the bottom face button, B on the left, Z on L2, Start, L and R on the shoulders, the d-pad on the hat, the analog stick on the left stick, the C buttons on the right stick. That is Android's N64 profile (wt-android `controller_layout_plan.md:551`: "A = S, B = W, C buttons on the right stick, Z = L2, L = L1, R = R1"), with nothing added for stickless devices: on the ARC the stick and the C buttons need padd's D-Pad to Analog or a merged pad with sticks, as Android's profile does on a device without sticks.
- The button and axis numbers are those of Thimsy Gamepad's merge-room layout as SDL numbers them (`padButtonCode`'s rule: keys from `BTN_JOYSTICK` up in code order, then the rest; axes in code order without the hats). Merge room gives every shipped device the same layout (`computeLayout`, `linux/src/thimsy-padd/src/core/Merger.cpp:77-87`).
- `mupen64plus.mk`'s install step prepends this section to the upstream `InputAutoCfg.ini` it installs in `/usr/share/mupen64plus` (a section earlier in the file wins only on a better score, and nothing else matches the name).
- A padd host test (`mappings_test`) computes the SDL numbers from the ARC-D layout and asserts that every `button(n)`/`axis(n)` in the shipped section names the intended evdev code, so a layout change breaks the build's tests, not the game.

### What stays shared with Android

The anchor ids, drawings, `flycastAction`, `flycastSanitize` and `m64Anchor` tables. The Android branches are taken whenever the new `ReaderPaths` fields are empty, which they always are on Android.

## Dependencies

- Plan item 3 (the light profile's emulators): Mupen64Plus must build before the device checks can run; Part D's file lands in the package either way.
- Plan item 6: none.
- Open PRs: #119 (YabaSanshiro 2 on Linux) adds a field and a Linux keymap reader in the same two files (`ButtonMapPaths.cpp` +2 lines, `NanoButtonMap.h`, `NanoButtonMapReaders.cpp` on branch `yaba-linux`). This PR must rebase on whichever lands first; the fields do not overlap. #110-#113 do not change these readers (checked against wt-sync54).

## Risks

- **Flycast's numbers.** Binds are SDL joystick numbers on the device Flycast saw. If padd's numbering and SDL's ever differ (SDL counting `BTN_DPAD_*` keys, for example), the overlay is off by one. `padButtonCode` already encodes the shared rule; Part D's test and device check 3 confirm it.
- **Per-game and instance files.** A user who saved a per-game mapping in Flycast sees the general one in the overlay. Add a note when any `SDL_<name>_*.cfg` exists in the folder: "This game may use its own mapping".
- **Mupen rewrites `mupen64plus.cfg`.** In mode 2 the section in the file reflects the last run; the reader trusts `InputAutoCfg.ini` instead, which is what the next run uses.
- **Stickless devices.** On the ARC the N64 analog stick and the C buttons have no physical stick; players need padd's D-Pad to Analog or a merged pad, as with Android's profile on a stickless device (owner, 2026-12-20: Android's profile).
- **Upstream file layout.** If the package's upstream file is ever replaced by a newer input-sdl, the prepend must still run; the test in `linux/tests/test_packages.py` checks the install step names the file.

## Testing

### Host

- `nano/test/unit/NanoButtonMapReaders_test.cpp`, suite `ButtonMapLinux` (check-unit): new fixtures under `nano/test/fixtures/buttonmap/` (`flycast/linux-user` with `SDL_Thimsy Gamepad.cfg` version 4, `flycast/linux-none`, `m64/linux-manual` with a mode 0 section, `m64/linux-auto` with mode 2 and an `InputAutoCfg.ini` holding the Thimsy section, `m64/linux-nomatch`). Tests: `FlycastSdlMapping` (buttons, a hat bind, an analog bind, a hotkey), `FlycastSdlDefaultsWithoutTriggerAxes` (L and R on L2/R2 keys, shoulders Z and C), `FlycastSystemMappingsAfterUsers`, `FlycastArcadeName`, `Mupen64plusManual`, `Mupen64plusAutoFromInputAutoCfg`, `Mupen64plusNoProfileIsKeyboard` (`kNotMapped`), `Mupen64plusNameMatchRule` (prefix, word order, case), and `AndroidPlacesReadNothingHere` extended to the two emulators.
- Android regression: the existing `flycast/cube`, `flycast/xbox`, `m64/user`, `m64/builtin` cases (`NanoButtonMapReaders_test.cpp:885-1080`) pass unchanged.
- `nano/platform/linux/tests/buttonmappaths_test.cpp` (`platform.mk`, `mk.d/bmap.mk`): `pathsFor` fills the four fields from a definition fixture and falls back to the constants; the seam reads the `bmap_dev` mirror's node when it names one, else player 1's.
- `linux/src/thimsy-padd/tests/mappings_test.cpp`: the Part D section's numbers resolve to the intended codes on the ARC-D layout.
- `linux/tests/test_packages.py`: `mupen64plus.mk` installs `InputAutoCfg-thimsy.ini` ahead of upstream's file.

### Device (RG ARC-D / ARC-S)

1. Launch a Dreamcast game in Flycast standalone with no saved mapping. Open the Button Map (function + Button Map Button). It says "Flycast", shows the defaults, and they match what the buttons do in game (A, B, X, Y, L2/R2 as L/R, Start).
2. In Flycast's own menu, remap a button and save. Reopen the Button Map: it shows "Mapping: SDL_Thimsy Gamepad.cfg" and the new bind.
3. Launch an N64 game in Mupen64Plus (GLideN64). The built-in controls play the game (A, B, Z, Start, d-pad; the C buttons are on the right stick, so on the ARC they need step 5's pad). Without Part D this step fails (keyboard).
4. Open the Button Map over it: "Mupen64Plus", the profile's binds, matching step 3.
5. Merge a USB Xbox pad and repeat 3 and 4: the analog stick and C buttons work on the pad's sticks.
6. Delete `/usr/share/mupen64plus/InputAutoCfg.ini`'s Thimsy section on a dev image: the Button Map says Mupen64Plus uses the keyboard.

## Acceptance criteria

- [ ] `ReaderPaths` has the four new fields, empty on Android, filled by Linux's `pathsFor` from the definitions.
- [ ] The Linux seam reads the `bmap_dev` pad's node when it names a padd mirror, else player 1's.
- [ ] Part D's section puts the C buttons on the right stick only, as Android's profile.
- [ ] `readFlycast` on Linux reads `SDL_<name>.cfg` (user, then `/etc/flycast/mappings`) with SDL numbers resolved through `padButtonCode`/`padAxisCode`, and shows Flycast's SDL defaults otherwise.
- [ ] Mupen64Plus on Linux is read from `mupen64plus.cfg` and `InputAutoCfg.ini` with input-sdl's matching rule, titled "Mupen64Plus".
- [ ] `linux/package/mupen64plus` ships a `[Thimsy Gamepad]` section ahead of upstream's, with a test tying its numbers to padd's layout.
- [ ] All existing Button Map tests pass unchanged; new tests as listed.
- [ ] DECISIONS.md CU entry; FEATURE-GAPS Q-9 and PARITY rows updated; `ButtonMapPaths.h`'s TODO(CU-EMU-DEFS merge) removed.
- [ ] Device checks 1-5 recorded in TEST-PLAN.md once plan item 3 builds Mupen64Plus.

## Success criteria

Over a Dreamcast or N64 game on the ARC, the Button Map shows exactly what the Linux emulator does with the controller, and N64 games in the standalone respond to the built-in controls.

## Open questions

None open.

Settled (owner, 2026-12-20: same as Android):
- N64 C buttons: Android's profile, the right stick only (`controller_layout_plan.md:551`; M64Plus FZ's "Android Gamepad" profile, `kM64BuiltIn`). No spare face buttons on stickless devices.
- Part D ships in this PR: on Android the N64 standalone plays with the built-in controls out of the box, and on Linux that needs Part D's profile.
- The pad in hand: the pad that pressed the chord (`bmap_dev`), as Android's map uses it; player 1's when `bmap_dev` names no padd mirror.
