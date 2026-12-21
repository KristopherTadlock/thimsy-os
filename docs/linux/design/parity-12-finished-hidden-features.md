# Linux: turn on monitor modes and charging sounds; no screen lock sounds, as on Android
> Implemented in this PR (plan item 12 of 20). Part of the Linux parity plan of 2026-12-20.

## Problem

Three features have finished code on linux-next 6355ac24 that the parity review counted as hidden. Re-checked in code, the picture differs for each.

### Charging Sounds: hidden, as the review says

On Android, plugging in the charger plays AOSP's charging sound, and Settings > Sound Settings has a Charging Sounds row (Android's secure `charging_sounds_enabled`; Nano's row table in wt-android `patches/thimsy/0001-thimsy.patch:77218`). On Linux nothing plays and the row is hidden:

- thimsy-session's `Sounds` module is written (`linux/src/thimsy-session/src/modules/Sounds.{h,cpp}`): on a power-supply uevent that turns outside power on, it plays `charging.wav` when the marker exists and `persist.thimsy.sound.charging` is not "0" (`Sounds.cpp:54-61`, `chargingSoundOn` :18).
- The row is `THIMSY_SETTING_IF(ChargingSounds, ...)` (`nano/platform/linux/settings.d/sounds.inc`), shown by `Cap::ChargingSounds` = marker `charging-sounds` (`nano/platform/linux/Capabilities.cpp:152`).
- The marker is not installed. `linux/board/common/rootfs-overlay/usr/share/thimsy/features/` holds only `bluetooth-audio`, `factory-reset`, `multi-volume`, `safe-mode`, `swap`.
- The sound file is absent. `linux/board/common/rootfs-overlay/usr/share/thimsy/sounds/` holds only `ATTRIBUTION.md`, which says "**Not imported yet.**" and gives the sources (AOSP `frameworks/base/data/sounds/effects/ogg/ChargingStarted.ogg`, `Lock.ogg`, `Unlock.ogg`) and the conversion (48 kHz, 16-bit, stereo). TODO.md:1399 tracks the import (CU-SESSION-POWER-11).
- `aplay` is already in every tier (`linux/configs/fragments/features/sounds.fragment`).

### Screen Lock Sounds: Android's Nano mode plays none

Linux's lock and unlock sounds are written (`Sounds.cpp:63-69`, `onSleepStep`; `Cap::LockSounds` = marker `lock-sounds`, `Capabilities.cpp:153`) and wait on "the Cube check" (`Sounds.h:16-22`; DECISIONS.md CU-SESSION-POWER-8; TEST-PLAN.md:240, OQ-LOCKSOUNDS): whether nano-144 in Nano mode plays them.

What Android does, from its code (wt-android): Nano's Sound Settings shows a Screen Lock Sounds row that sets Android's `lockscreen_sounds_enabled` (`0001-thimsy.patch:77219`). AOSP plays the lock and unlock sounds from the keyguard, which lives in SystemUI. In Nano mode the window manager policy skips the keyguard and SystemUI is never started (`nano_systemui_plan.md:70-73`: `startSystemUi()` runs only when not minimal boot; "The window manager policy skips keyguard"). So in Nano mode nothing plays the lock or unlock sound, and Android's row changes nothing. This is read from the code, not heard on a device; the Cube check stays in TEST-PLAN as a confirmation, not a gate.

So Linux, matching Android (owner, 2026-12-20), plays no lock or unlock sound. The row stays hidden, as Linux hides rows that do nothing (plan item 6); Android's row is a no-op that TEST-PLAN.md:240 already says should be hidden there too, an Android change for a later build.

**Correction to the parity review.** The review says "no Linux image targets the Cube, so as written this marker never ships". The Cube check is not a Linux test: it is run on the Android build to learn what the Android feature does (TEST-PLAN.md:240). The code answers it: nothing plays.

### Monitor modes: not hidden

**Correction to the parity review.** The review says MonitorModes.cpp is complete but hidden because the `monitor-modes` marker is never installed, so there is "no output resolution or refresh picker, no trial and no Forget". That is not what the code does:

- Nothing reads `Cap::MonitorModes` outside the capability tables (`grep` over `nano/` finds only `Capabilities.cpp:140`, `platform/host/FakeCapabilities.cpp:90` and `platform/firmware/Capabilities.cpp:76`). `docs/linux/IMPLEMENTATION.md:603` already says so: "nothing checks the cap: the rows show wherever the held mode is published".
- The rows are gated by two other things. The External Display submenu appears when `Cap::ExternalDisplay` is true (`nano/NanoMenuPS3Menu.cpp:973`), which is the session's `sys.thimsy.display.external` (`Capabilities.cpp:160`), written by `DisplayRoute` when `device.json` lists an output (`linux/src/thimsy-session/src/modules/DisplayRoute.cpp:150`); both ARCs list `HDMI-A-1`. Inside it, Output Resolution shows when `sys.gammaos.display.monitor_mode` parses, that is when a monitor is held (`NanoMenuMonitorMode.cpp:123-150`, `monitorModeRows`), and Forget Monitor Resolutions always shows (:135-140).
- Linux publishes that key from the home Nano's Holder (`nano/platform/linux/MonitorModes.cpp:209`, `publish`), with the verbs behind the seam (`MonitorModesSeam.cpp`).

So on a docked ARC the picker, the 15 s trial and Forget should already appear. What is missing is only the marker, which makes `Cap::MonitorModes` say false while the feature is on, and a device run (TODO.md W40-D7b's device check).

## Goal

Charging Sounds plays and its row shows on Linux, as on Android. Screen Lock Sounds plays nothing, as on Android's Nano mode, and its row stays hidden with the reason recorded. `Cap::MonitorModes` tells the truth, and the monitor rows are checked on a device.

## Scope

- Import `charging.wav` from AOSP, with a reproducible script, attribution and a test.
- Install the `charging-sounds` marker.
- Install the `monitor-modes` marker from the thimsy-nano package.
- Record the lock sounds' answer: no marker, no lock WAVs, the row hidden, with the Android evidence.
- Doc corrections (FEATURE-GAPS S-24 and D-2, PARITY, IMPLEMENTATION's registry row, the parity review, `Sounds.h`'s comment).
- Device checks.

## Not in scope

- Any change to MonitorModes' behaviour, or to `Sounds.cpp`'s rules other than the charge screen's (below). The lock code stays as written, dormant behind its marker; removing it is a later clean-up.
- Importing `Lock.ogg` and `Unlock.ogg`: nothing would play them.
- The stick LEDs during the charge screen (the `Leds` half of CU-CHARGE-SCREEN-8; TODO.md "Catch-up CHARGE-SCREEN").

Added in review: shipping the `charging-sounds` marker would have made a re-plug on the charge screen play the sound, which Android's off-mode charger never does (CU-CHARGE-SCREEN-8's sound half). The `Sounds` module now plays no charging sound while `sys.thimsy.charge.state` is `charging` or `poweroff` (CU-PARITY-12-4).
- Touch Sounds (S-24a, not planned).
- Android changes (hiding Android's no-op Screen Lock Sounds row is for a later Android build).

## Proposed fix

### 1. The sound file

- New script `scripts/aosp_sounds.sh` (pattern of `scripts/boot_sound.sh`: pins, `sha256sum`, a cache folder):
  - For `ChargingStarted.ogg`: the AOSP gitiles URL at one pinned tag of `platform/frameworks/base` (`data/sounds/effects/ogg/ChargingStarted.ogg`, fetched with `?format=TEXT` and base64-decoded, since gitiles serves raw files that way), its pinned sha256, and the output name `charging.wav`. The script takes a list, so a later sound is one more line.
  - `ffmpeg -i <ogg> -map_metadata -1 -ac 2 -ar 48000 -sample_fmt s16 -bitexact <wav>` (no metadata and no encoder tag, so the output is reproducible byte for byte), then the WAV's sha256.
  - Run by a maintainer, not by the build. Its output is committed.
- Commit `charging.wav` to `linux/board/common/rootfs-overlay/usr/share/thimsy/sounds/`. The folder's `ATTRIBUTION.md` already expects the files there.
- Update that `ATTRIBUTION.md`: the AOSP tag, the source's and the WAV's sha256, the Apache-2.0 notice checked against AOSP's `NOTICE` for `data/sounds` (the step the file asks for), and "imported" in place of "Not imported yet" for the charging sound; for `Lock.ogg` and `Unlock.ogg`, "not imported: Android's Nano mode plays no lock sounds". Add a line to the repository's top-level attribution list if Linux keeps one (the Android build lists `/system/product/media/audio/**` as AOSP Apache-2.0 in wt-android `ATTRIBUTION.md:189` and `ASSETS.md:181`).
- Committing rather than fetching at build time keeps `linux/build.sh` free of a new download and of a host ffmpeg, as the folder's own instructions ask.

### 2. Markers

- `linux/board/common/rootfs-overlay/usr/share/thimsy/features/charging-sounds` (empty file), beside the other overlay markers. It goes with the WAV in the same overlay, so the file and its marker never ship apart.
- `lock-sounds`: not installed. `Cap::LockSounds` stays false, the row stays hidden, and `onSleepStep` plays nothing.
- `monitor-modes`: installed by `linux/package/thimsy-nano/thimsy-nano.mk` with a `THIMSY_NANO_MONITOR_MODES_MARKER` hook, the same shape as `THIMSY_NANO_LED_FOLLOW_MARKER` (:99-104), because `MonitorModes.cpp` is part of Nano. Update the comment on the rule (`Capabilities.cpp:140`, owner "MONITOR-MODES: thimsy-nano installs the marker; no row reads it, the rows follow `Cap::ExternalDisplay` and the held mode") and IMPLEMENTATION.md:603.
- `Sounds.h:16-22`: the comment says the lock marker waits on the Cube; it becomes "not installed: Android's Nano mode plays no lock sounds (no keyguard, no SystemUI)".

### 3. Defaults

- Charging Sounds: unset reads as on (`chargingSoundOn`), as Nano's row and Android do. No persist default needed.
- Screen Lock Sounds: none to set; nothing plays.

### 4. Per-device gating

All markers are image-wide. Both shipped devices have a speaker and headphones on `rk817_ext` (`device.json` `audio` block), and the module plays on the card Nano was given (`Sounds.cpp:47-52`). A future device with no audio output can leave the marker out through a board overlay; no device.json key is added now. For monitor modes the device gating already exists (`device.json` `outputs.external` -> `Cap::ExternalDisplay`).

### What stays shared with Android

Nothing shared changes. Nano's rows and the session module are as written.

## Dependencies

- Plan item 6 (Hide rows that have no Linux backend): the Screen Lock Sounds row is already hidden by its Cap; item 6 needs no change for it.
- Plan item 13 (Developer options) may add other markers in the same folder; no overlap.
- Plan item 9 (the Control Center Screenshot tile) needs no sound: Android's tile plays none.
- Open PRs: none of #91-#120 touch these files (#110-#113 change one unrelated rule in `Capabilities.cpp`, `Cap::Accelerometer`; a one-line rebase at most).

## Risks

- **Licence.** AOSP sounds are Apache-2.0 per the Android build's own records; the import must still check AOSP's `NOTICE` for that folder as `ATTRIBUTION.md` asks. Low risk.
- **A binary file in git.** One small WAV. The script makes it reproducible and the test pins its hash.
- **The lock sounds' answer is read from code.** If a Cube run ever shows Android playing them in Nano mode, the marker and two WAVs are the whole change; TEST-PLAN keeps the check.
- **Monitor rows on a device.** Never run on hardware (TODO.md W40-D7b). The marker changes nothing for the rows; the device check finds out whether they work.
- **Charging sound at boot.** The module records the supply state at `start` (`Sounds.cpp:40-45`), so booting on the charger plays nothing; plugging in later does. Matches Android.

## Testing

### Host

- New `linux/tests/test_sounds.py` (run by `tests/run.sh linux`): each WAV in the sounds folder is RIFF/WAVE PCM, 16-bit, 48000 Hz, 2 channels, under 600 KiB (the 2.75 s stereo PCM alone is 528000 bytes); each is listed in `ATTRIBUTION.md` with a sha256 that matches; the charging entry no longer says "Not imported yet"; the `charging-sounds` marker has its WAV; no `lock-sounds` marker is in the overlay.
- `scripts/aosp_sounds.sh` is tested like `linux/tests/test_boot_sound.py`: a stand-in `curl` and `ffmpeg` on `PATH`, the pins checked, a checksum mismatch refused, nothing downloaded.
- `linux/tests/test_packages.py`: `thimsy-nano.mk` installs `usr/share/thimsy/features/monitor-modes`.
- `nano/platform/linux/tests/capabilities_test.cpp` (`platform.mk`): with a fixture features folder holding `charging-sounds` and `monitor-modes`, `Cap::ChargingSounds` and `Cap::MonitorModes` are true and `Cap::LockSounds` false.
- `nano/platform/linux/tests/settings_sounds_test.cpp` (`mk.d/sounds.mk`): the Charging Sounds row shows with the marker and hides without it; Screen Lock Sounds hides.
- thimsy-session `tests/sounds_test.cpp` (`make -C linux/src/thimsy-session check`): the existing cases still pass (no marker: no lock sound); NoChargingSoundOnTheChargeScreen: with the marker and the WAV, a re-plug plays nothing while the charge state is `charging` or `poweroff`, and plays once it is `boot`.

### Device (RG ARC-D / ARC-S)

1. Unplug, then plug in the charger at the home: the AOSP charging sound plays once, through the speaker, mixed with Nano's music.
2. Settings > Sound Settings shows Charging Sounds, On. Set it Off, plug in again: silence. Back On: the sound plays.
3. With headphones in, plug in: the sound plays in the headphones.
4. Plug in during a RetroArch game: the sound plays over the game's sound, the game does not stutter.
5. Sound Settings has no Screen Lock Sounds row; Power to sleep and Power to wake play nothing.
6. Dock to an HDMI TV at the home. Settings > Display Settings > External Display shows Output Resolution and Forget Monitor Resolutions. Pick another resolution: the home redraws at it with a 15 s countdown; Keep holds it; restart Nano (`kill` the home; the session restarts it) and it is still held. Forget returns to Auto.
7. Undocked, External Display still shows Forget Monitor Resolutions and no Output Resolution.

## Acceptance criteria

- [ ] `charging.wav` committed with the documented format, its hash in `ATTRIBUTION.md`, licence checked, `scripts/aosp_sounds.sh` reproduces it; the lock sounds are listed as not imported, with the reason.
- [ ] `features/charging-sounds` in the common overlay; no `features/lock-sounds`.
- [ ] `thimsy-nano.mk` installs `features/monitor-modes`; `Capabilities.cpp:140`'s owner text, IMPLEMENTATION.md:603 and `Sounds.h`'s comment updated.
- [ ] `test_sounds.py`, the script's test and the package test pass in `tests/run.sh linux`; `capabilities_test` passes in `tests/run.sh cxx`.
- [ ] DECISIONS.md CU entry (closing CU-SESSION-POWER-11's import for the charging sound, answering OQ-LOCKSOUNDS from Android's code: no lock sounds in Nano mode); FEATURE-GAPS S-24 and D-2, PARITY and TODO.md:1399 updated; the parity review's claims about monitor modes and the Cube corrected.
- [ ] Device checks 1-7 recorded in TEST-PLAN.md.

## Success criteria

On the ARC, plugging in the charger plays the same sound as Android and the Charging Sounds row controls it; docked to a TV the user can pick and keep an output resolution; and, as on Android's Nano mode, sleep and wake play no lock sound, with the reason recorded.

## Open questions

None open.

Settled (owner, 2026-12-20: same as Android):
- Screen Lock Sounds: Android's Nano mode plays none (no keyguard, no SystemUI; `nano_systemui_plan.md:70-73`), so Linux plays none, ships no lock marker or WAVs, and keeps the row hidden.
- The lock sounds' default: moot, nothing plays.
- The charging WAV is committed, not fetched at build time, as the sounds folder's `ATTRIBUTION.md` asks.

### The whole plan (Linux parity, 2026-12-20, with the owner's answers)
| Item | PR | Design |
|---|---|---|
| 1 | #122 | Linux: first-boot setup finishes |
| 2 | #123 | Linux: ship the full systems list |
| 3 | #124 | Linux: build the light profile's emulator set in release images, and default only to installed emulators |
| 4 | #125 | Linux: launch games and apps from the Quick Menu over a game |
| 5 | #126 | Linux: power-hold menu at home and over a game |
| 6 | #127 | Linux: rows show only where their backend is in the image |
| 7 | #128 | Linux: Quick Resume for RetroArch games |
| 8 | #129 | Linux: volume and brightness bar over a game |
| 9 | #130 | Linux: the Control Center Screenshot tile |
| 10 | #131 | padd: block analog triggers during hotkey chords, and L2/R2 keys for unmerged axis-only pads |
| 11 | #132 | Linux: Button Map for the Flycast and Mupen64Plus standalones |
| 12 | #133 | Linux: turn on monitor modes and charging sounds; no screen lock sounds, as on Android |
| 13 | #134 | Linux: developer options (Stay Awake While Charging, Show Touches, Pointer Location) |
| 14 | #135 | Linux: USB debugging and the Type-C role switch |
| 15 | #136 | Linux: Black Frame Insertion |
| 16 | #137 | Linux: sharp bilinear set once (owner54), after SYNC54 |
| 17 | #138 | Linux: SeedlessDS as the DS emulator |
| 18 | #139 | Linux: a web browser (WPE WebKit with Cog, with tabs) |
| 19 | #140 | Linux: Keep Running in Background |
| 20 | #141 | Linux: per-app Screen Orientation |
| 21 | #142 | SeedlessDS: port the app's own screens to Linux |

Build order: #122, then #127; #123 with #124; #125; #126; #128; #131 and #132; #129, #133 and #130; #138 (SeedlessDS replaces the interim melonDS DS default), then #142; #139; #140 and #141; #134, #135 and #136; #137 once SYNC54 (#110 to #113) has merged. SeedlessDS's Linux code (#138, #142) lands in the owner's SeedlessDS forks; thimsy-os only packages it.

Low-memory devices (Android's cutoff, MemTotal of 1.3 GB or less; the ARC-S): no browser tabs and no Keep Running; going home closes the app.

Left to open PRs, with no new PR:
- Right-stick calibration after the SYNC54 merge: one added commit in the #110 to #113 stack, in which Linux reports the right-stick axes to the shared code (owner's choice, 2026-12-20). Planned, not pushed yet.
- Saturn (#119), the Linux installer (#115 to #118, #120), the CPU Quick Menu hold and text (#97, #100), auto-rotate (#96).

---
This PR holds the design doc at `docs/linux/design/parity-12-finished-hidden-features.md` and its implementation: `scripts/aosp_sounds.sh`, the committed `charging.wav` and its attribution, the `charging-sounds` marker (no `lock-sounds` marker), the `monitor-modes` marker from thimsy-nano, the `Sounds` module's charge-screen silence, the tests and the doc updates (DECISIONS CU-PARITY-12, PARITY PA-236 and PA-237).

---
_Generated by [Claude Code](https://claude.ai/code)_