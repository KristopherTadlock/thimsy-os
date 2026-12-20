# Linux: screenshots
> Design only. Part of the Linux parity plan of 2026-12-20 (plan item 9 of 16). No code in this PR yet.

## Problem

On Linux a player has no way to save a picture of the screen. On the Android build there are two ways, and neither carries over:

- The Control Center's Screenshot tile (two-panel devices such as the RG DS). Android's seam runs `screencap` on the content display into `/sdcard/Pictures/Screenshots/Screenshot_<date>_<time>.png` (`nano/platform/firmware/ControlCenter.cpp:169-176`, `canScreenshot()` and `screenshot()`, with `contentScreencapArg()` at :52). On Linux the same seam answers `canScreenshot() { return false; }` and `void screenshot() {}` (`nano/platform/linux/ControlCenter.cpp:116-118`, header comment :31 "No screenshot yet"), so the tile hides (`nano/NanoControlCenter.cpp:400`). This was a recorded choice: DECISIONS.md CU-DUAL-PANEL-6 ("no screenshot, so the Screenshot tile hides ... *Would change it:* a Linux screenshot (a capture of the game's plane)").
- The Control Center only exists with two panels (`Cap::ControlCenter`, `Capabilities.cpp:176`, needs `deviceCount("panels")`). Both shipped Linux devices, the RG ARC-D and ARC-S, have one panel (`linux/board/rk3566/devices/anbernic-rg-arc-*.json`, `panel` block). So on the devices we ship, even a working seam would show nothing.

**Correction to the parity review.** The review's system table lists Android's screenshot as "power+vol-down" (feature-parity-2026-12-20.md, row "Screenshots"). That is not true in Nano mode. nano-144 refuses the Volume-down + Power chord: it binds SystemUI's TakeScreenshotService, which Nano mode never runs, and the refusal is logged only (wt-android `OWNER_DECISIONS_45.md:447-449`, popups45-D16; `README.md:201-202` "the Volume-down + Power screenshot still do nothing in Nano mode"; `nano_systemui_plan.md:200`). D16's recorded alternative is "a Nano screenshot with a 'Screenshot saved' banner". So on the ARC this PR does not copy an Android feature; it builds D16's alternative on Linux, plus the Control Center tile for two-panel devices.

Nano's own debug capture (`maybeNanoScreenshot`, `nano/NanoMenuRender.cpp:6285`, a PPM in `/data/local/tmp` on a property) is a developer tool, not a user feature, and is left as it is.

## Goal

A player on the ARC presses a chord, at the home or over a game, and a PNG of what the panel shows lands in internal storage, with a sound and a "Screenshot saved" banner. The Control Center's tile uses the same path on two-panel devices.

## Scope

- A chord that asks for a screenshot (default: Power + Volume Down, read by thimsy-session; see Open questions for the padd alternative).
- A request and result protocol between the session and Nano (two store keys).
- Capture at the home in the home Nano process, from its own last composed frame.
- Capture over a game in the overlay process, through a new `shot` request on `overlay.sock` that the plane hook answers with the game's last shown frame.
- A Linux PNG writer (libpng, already linked into Nano, `nano/CMakeLists.txt:314, 381`), the rotation back to upright, the file name and the storage checks.
- Feedback: Nano's banner, and a shutter sound played by the session.
- The Linux `ControlCenter` seam's `canScreenshot()` and `screenshot()`.
- Host tests and device checks.

## Not in scope

- Screen recording.
- Screenshots of games that run with no plane hook (`hook: none`, `sys.thimsy.overlay.path` = `none`). The request fails cleanly (logged); see Risks.
- Capturing the Quick Menu over a game (default is the game picture alone; see Open questions).
- Emulators' own screenshot hotkeys (RetroArch's F8 and the like) and where they write (DECISIONS.md W7-INTEROP-10 and OWNER-AUDIT A31 already decide RetroArch's).
- Android changes. nano-144 keeps refusing the chord (D16).

## Proposed fix

### 1. The chord (thimsy-session)

Power and the volume keys are read by the session, not by padd (`linux/src/thimsy-session/src/io/Evdev.cpp:74-75`; padd grabs only the pad sources in `device.json`'s `pad` block). So the chord belongs in `core/KeyMachine`:

- New `KeyAction::Screenshot` in `src/core/KeyMachine.h` (enum at :50) and its `toString` "screenshot".
- Rule, pure and clock-driven like the rest of `KeyMachine::onEvent` (`KeyMachine.cpp:44-96`):
  - Volume Down pressed (value 1) while Power is down (`powerDown_`) and its long press has not fired: emit `Screenshot`, mark the power press used (`chordUsed_ = true`), and emit no volume step.
  - Power pressed within `kChordWindowMs` (150 ms, AOSP's screenshot chord debounce) after a Volume Down press: emit `Screenshot` and mark the power press used. The volume step that press already made is undone: emit `VolumeUp` with a new flag on the action so the session restores the level silently (no HUD). This keeps volume presses free of any added delay.
  - A used power press: its release sends no `Sleep`, and `onTick` sends no `PowerLongPress` for it. Holding on past the chord still reaches PowerWatch's 7 s shutdown, which is separate (`core/PowerWatch.h`).
  - Autorepeat of Volume Down while Power is held makes no further screenshots.
- `Session.cpp` (key dispatch around :2159-2163) turns `Screenshot` into `requestScreenshot()`: increments a counter and writes `sys.thimsy.screenshot.request` = `<n>`. It starts a 5 s timer; if no matching result arrives it logs "screenshot <n>: nobody answered".

### 2. Protocol (libthimsy)

New header `libthimsy/include/thimsy/screenshot.h` (MIT, shared by the session and Nano's Linux platform):

| Key | Writer | Value |
|---|---|---|
| `sys.thimsy.screenshot.request` | session (or the Control Center seam) | `<n>`, a running count |
| `sys.thimsy.screenshot.result` | Nano (home or overlay) | `<n> ok <path>` or `<n> fail <reason>` |

Reasons: `busy` (one capture at a time), `no-frame`, `no-hook`, `storage-full`, `write-failed`.

### 3. Who captures

Exactly one Nano process answers a request, by a rule in a new pure function `nanolinux::screenshot::owner(isOverlay, overlayPath, displayUp)`:

- The overlay process (`Cap::OverlayApps` true there, `sys.thimsy.overlay.process`) answers whenever it runs and its hook is connected (`overlayReaches`-style read of `sys.thimsy.overlay.path`: set and not `none`).
- The home Nano answers when it holds the display (no game running). Nano exits at every launch (DECISIONS.md CU-W40-D7-2), so during a game only the overlay can answer.

**At the home.** A new seam `nano/platform/seams/Screenshot.h` with one call, `void afterFrame(unsigned fbo, int w, int h)`, made in `NanoMenuRender.cpp` next to the existing debug call at :7560 (the primary pass, its target still current). The firmware and host halves do nothing (Android keeps `screencap`). Linux's half (`nano/platform/linux/Screenshot.cpp`) checks an atomic "pending" flag set by the store observer; when set, it reads the frame with `glReadPixels` from the same target `maybeNanoScreenshot` reads (`sAhbTarget.scanFbo` on the zero-copy path), then hands the pixels to a worker thread. The render thread pays one readback of one frame (640x480 RGBA, 1.2 MB) and nothing per frame otherwise.

**Over a game.** The plane hook already reads back the game's frame for Follow Screen (`linux/src/libthimsy-plane/src/shell/sample.c`, `tp_shade_sample_locked` in `shade_pass.c`). Add, in `src/core/menu_proto.h`:

| Direction | Line | Meaning |
|---|---|---|
| overlay -> hook | `shot <n>` | read back the frame the panel shows now |
| hook -> overlay | `shot <n> <w> <h> <pitch> <rot>` + 1 fd | a sealed memfd of XBGR8888 pixels; `rot` is the turn from the picture to the panel, as the `hello` line to `rescue.sock` already sends it |
| hook -> overlay | `shot <n> fail <reason>` | no frame yet, no context, memfd failed |

The hook does the readback on its own thread in its existing shared context (never on the game's flip), from the shown copy when a shader is on, else the game's last framebuffer (imported by dma-buf as the shader pass does). This follows the rule already written for captures: "a capture of a physical display draws that display's last shaded output" (`docs/linux/slang-global-shaders.md:825`). The menu plane is not included. A paused game (Quick Menu up) still has its last frame, so a capture with the menu open gives the game picture.

The overlay side lives in `nano/platform/linux/display/DisplayOverlayPlane.cpp` (the `overlay.sock` client of Nano), which receives the memfd and passes it to the same writer.

### 4. The writer (`nano/platform/linux/Screenshot.{h,cpp}`)

- Pure parts, host-tested: `rotateToUpright(pixels, w, h, rot)`; `fileName(time_t)` -> `Screenshot_YYYYMMDD_HHMMSS.png`, with `_2`, `_3` on a clash; `enoughSpace(freeBytes)` (refuse under 16 MiB free).
- I/O parts: `mkdir -p /storage/emulated/0/Pictures/Screenshots` (the same folder as Android's `/sdcard/Pictures/Screenshots`; `/storage/emulated/0` is Linux's internal storage, DECISIONS.md CU-SESSION-SYS-6), libpng encode at compression level 3, write to `.<name>.tmp`, `fsync`, rename, owner uid 1000 as Nano's files are (CU-W40-D14-4).
- One capture at a time; a request that comes while one is being written answers `busy`.
- On success: write the result key, then the banner.

### 5. Feedback

- Banner: Nano's parked banner already shows over a game on Linux (DECISIONS.md CU-W40-D3-4) and at the home. Add one toast key, `screenshot_saved` ("Screenshot saved"), to the banner text table and its translations. Shared-code text, unused on Android.
- Sound: thimsy-session's `Sounds` module (`src/modules/Sounds.{h,cpp}`) watches `sys.thimsy.screenshot.result` and plays `screenshot.wav` on `ok`, with the same `aplay` call as the charging sound (`Sounds.cpp:83`). The file is AOSP's `frameworks/base/data/sounds/effects/ogg/camera_click.ogg`, converted like the others and imported with plan item 12's machinery (Apache-2.0, listed in `usr/share/thimsy/sounds/ATTRIBUTION.md`). No sound on `fail`.

### 6. Gating

- A feature marker `/usr/share/thimsy/features/screenshot`, installed by `linux/package/thimsy-nano/thimsy-nano.mk` beside `led-follow` (:99-104), because the writer, the overlay side and the seam are Nano's. libthimsy-plane's `shot` verb ships in every image that ships Nano.
- Nano's Linux observer and `ControlCenter::canScreenshot()` read the marker (a `stat`, any thread, as the seam's header requires). No new `Cap`: adding one changes the shared `nanoplat::Cap` enum and every platform's table for a Linux-only switch.
- The session sends requests whether or not the marker exists; with no answer it only logs. This keeps the session free of Nano's markers.

### 7. Control Center

`nano/platform/linux/ControlCenter.cpp`: `canScreenshot()` returns whether the marker exists; `screenshot()` writes `sys.thimsy.screenshot.request` through the same libthimsy helper (the overlay that draws the Control Center is the process that then answers). Update the file's comment :31 and the seam header's comment (`platform/seams/ControlCenter.h:41-42`).

### What stays shared with Android

NanoControlCenter.cpp is unchanged. The one shared call site (`nanoseam::screenshot::afterFrame`) and the banner key are no-ops on Android.

## Dependencies

- Plan item 12 (Turn on finished-but-hidden features): the AOSP sound import script and attribution. This PR can land first with the sound file absent (the `Sounds` module already logs "no ...: nothing played" once and goes on, `Sounds.cpp:78-79`).
- Plan item 8 (Volume and brightness bar over a game): not required. The undo step in rule 1 asks for a silent restore so no bar flashes either way.
- Plan item 4 / 5: none.
- Open PRs: none touch these files' screenshot paths. #110-#113 (SYNC54) do not change `ControlCenter.cpp` or `Capabilities.cpp`'s relevant rows (checked against wt-sync54).

## Risks

- **Power key and sleep.** A chord whose Volume Down lands late (after Power's release) would sleep. The 150 ms window and "Power held" rule cover the usual press; the device check measures it.
- **Undoing a volume step.** If the step crossed a mute boundary or an output change, the restore must use the level the session had, not "one step up". Store the level before the step and restore that value.
- **Hook readback cost.** One readback on the hook's thread, never in the flip path. A GPU stall from the readback could still delay the next game frame on Mali; measure on the ARC (device check 6).
- **AFBC buffers.** Imported through EGL as the shader pass already does, so the GPU decodes them. A game whose buffer the hook cannot import answers `fail no-frame`.
- **Unhooked games.** No overlay, no answer; the user gets nothing. Logged by the session. Rare on the ARC set, where every definition has `"hook": "preload"` (for example `mods/emulators/flycast.json`).
- **Internal storage is 256 MiB** (DECISIONS.md "Refined by I44"). The 16 MiB floor keeps a full partition from breaking settings. See Open questions for the games drive.

## Testing

### Host

- thimsy-session `tests/key_machine_test.cpp`: Power then Volume Down gives `Screenshot` and no `Sleep` at release; Volume Down then Power within 150 ms gives `Screenshot` and a silent restore; after 150 ms it is a sleep; no `PowerLongPress` after a chord; autorepeat makes one screenshot; the resume-ignore window still drops the wake press. Run with `make -C linux/src/thimsy-session check`.
- thimsy-session E2E (`tests/e2e`): the fake key FIFO sends `KEY_POWER 1`, `KEY_VOLUMEDOWN 1`; `sys.thimsy.screenshot.request` becomes `1`; a written result `1 ok /x.png` makes the Sounds module run `aplay` on `screenshot.wav`.
- libthimsy-plane `tests/menu_test.c`: the `shot` lines parse and format, length under 256 bytes. `tests/shell_test.c` (`make check-shell`): over the fake GLES, a `shot` request is answered with one fd and the frame's size and `rot`; with no frame yet it answers `fail no-frame`; the game's flip is not delayed (the fake records call order).
- Nano platform tests (`nano/platform/linux/tests/platform.mk`, new `mk.d/screenshot.mk`, `screenshot_test.cpp`): `rotateToUpright` for 0, 90, 180, 270; `fileName` and clash suffixes; the space floor; `owner()` for home, overlay, overlay with path `none`; a write into a temp dir produces a PNG that libpng reads back with the same pixels; a second request while busy answers `busy`.
- `controlcenter_test.cpp`: `canScreenshot()` follows the marker; `screenshot()` writes the request key.
- `tools/nano-tree` tests (`tests/run.sh nano`): the new shared call site and toast key are registered in the Android-surface lists.

### Device (RG ARC-D / ARC-S)

1. At the home, press Power and Volume Down together. A shutter sound plays, "Screenshot saved" shows, the device does not sleep, the volume is unchanged.
2. `ls /storage/emulated/0/Pictures/Screenshots`: one `Screenshot_<date>_<time>.png`, 640x480, upright, matching the screen.
3. In a RetroArch game (snes9x) and in Flycast, repeat. The PNG shows the game picture, upright, with no Quick Menu.
4. With a global shader on, repeat: the PNG shows the shaded picture.
5. Press Volume Down alone, then Power alone a second later: one volume step, then sleep, no screenshot.
6. Take 10 screenshots in a row during a game; the game shows no visible hitch (watch the frame counter in RetroArch's FPS display).
7. Docked to HDMI at 1080p, repeat at the home: the PNG is 1920x1080.
8. Connect USB (MTP): the folder and files are visible under internal storage.

## Acceptance criteria

- [ ] `KeyMachine` emits `Screenshot` per the rules above, and a used power press neither sleeps nor long-presses.
- [ ] `thimsy/screenshot.h` defines both keys and the reasons; the session and Nano use it.
- [ ] `menu_proto.h` and the README's overlay.sock table list the `shot` lines.
- [ ] `nano/platform/linux/Screenshot.{h,cpp}` with the pure functions tested; PNG written atomically under `/storage/emulated/0/Pictures/Screenshots`.
- [ ] `ControlCenter.cpp` no longer returns a constant false; comments updated.
- [ ] `thimsy-nano.mk` installs the `screenshot` marker.
- [ ] The `Sounds` module plays `screenshot.wav` on `ok` only.
- [ ] DECISIONS.md gets a CU entry (replacing CU-DUAL-PANEL-6's "no screenshot"), FEATURE-GAPS and PARITY rows updated; the parity review's "power+vol-down" note corrected.
- [ ] `tests/run.sh cxx` passes; device checks 1-8 recorded in TEST-PLAN.md.

## Success criteria

A player on the ARC can save a screenshot at the home and in any hooked game with one chord, hears and sees that it worked, and finds an upright PNG in internal storage that matches what was on the panel.

## Open questions

1. **Which chord?** Options: (a) Power + Volume Down in thimsy-session (D16's own alternative, works at home and over a game, takes no game button, no shared code); (b) function + a face button in thimsy-padd's `Chords` (for example function + East, the right face button, unused on both builds), which needs a new `persist.gammaos.hotkeys.screenshot` key and, for the home, a shared Nano input change; (c) both. Default assumed: (a). Recommendation: (a).
2. **Include the Quick Menu in a capture over a game?** Options: game picture only; composite the menu plane when it is up. Default: game picture only, as Android's Control Center tile captures the content display. Recommendation: game only.
3. **Where do files go?** Options: internal storage `Pictures/Screenshots` (as Android); the games drive's `Pictures/Screenshots` (bigger, travels with the card). Default: internal, matching Android and OWNER-AUDIT A31's choice for RetroArch screenshots. Recommendation: internal for v1.
4. **Shutter sound?** Options: AOSP `camera_click.ogg`; no sound, banner only. Default: the AOSP sound. Recommendation: AOSP sound, with Nano's Navigation Sounds switch not applying (it is a system sound, like the charging sound).
