# Linux: the Control Center Screenshot tile
> Implemented in #130 (parity-09); DECISIONS.md CU-SHOT-1. Part of the Linux parity plan of 2026-12-20 (plan item 9 of 20).

## Problem

In Nano mode Android has exactly one screenshot: the Control Center's Screenshot tile, on two-panel devices such as the RG DS. Linux hides that tile. This item makes the tile work on Linux, exactly as Android's does, and nothing more.

What Android does (nano-144, and the shared code on linux-next 6355ac24):

- The Volume Down + Power chord is refused in Nano mode. wt-android `OWNER_DECISIONS_45.md:447-449` (popups45-D16: "refused ... No notice: the refusal is logged only. Nano's own screenshot is not affected"), and `README.md:201-202` ("the Volume-down + Power screenshot still do nothing in Nano mode").
- The tile: `NanoControlCenter.cpp:371` lists it (`A_SHOT`), `ccTileShown` (line 400) shows it when `nanoseam::controlcenter::canScreenshot()` is true, and a tap (lines 1640-1651) calls `nanoseam::controlcenter::screenshot()` unless a bottom-panel app runs (then the tile is "Close App"). Nothing else follows the call: no sound, no banner, no answer.
- Android's seam (`nano/platform/firmware/ControlCenter.cpp:169-178`, Android's code moved there unchanged by CU-DUAL-PANEL-6): `canScreenshot()` is `true`; `screenshot()` runs `mkdir -p /sdcard/Pictures/Screenshots; screencap <-d content> -p /sdcard/Pictures/Screenshots/Screenshot_$(date +%Y%m%d_%H%M%S).png`, with `contentScreencapArg()` (line 52) picking the content panel (the one the game is on), not the Control Center's. `screencap` plays no sound, and its errors go to `/dev/null`.
- The Control Center exists only with two panels.

What Linux does:

- `nano/platform/linux/ControlCenter.cpp:116-118`: `canScreenshot()` returns `false` and `screenshot()` is empty ("No screenshot yet", line 31), so the tile hides. DECISIONS.md CU-DUAL-PANEL-6 recorded this, with "*Would change it:* a Linux screenshot (a capture of the game's plane)".
- `Cap::ControlCenter` (`Capabilities.cpp:176`) needs `device.json`'s `panels` block and the session's `sys.thimsy.display.panels_split`. On Linux the Control Center is drawn by `nano --overlay` on the bottom panel's lease, and only over a game that took the plane hook (CU-DUAL-PANEL-5 and -7). Both shipped devices, the RG ARC-D and ARC-S, have one panel and no `panels` block (`linux/board/rk3566/devices/`), so they have no Control Center.

So, by the owner's choice (2026-12-20, "match Android exactly"), **single-panel devices such as the ARC get no screenshot**, as Android's single-panel devices in Nano mode get none. The earlier draft of this doc proposed a Power + Volume Down chord for the ARC; that is dropped.

Nano's debug capture (`maybeNanoScreenshot`, `NanoMenuRender.cpp`, a PPM on a property) is a developer tool and is left as it is.

## Goal

On a Linux device with two panels, the Control Center's Screenshot tile shows and, when tapped, saves a PNG of the panel the game is on to `Pictures/Screenshots` in internal storage, named as Android names it, with no sound and no banner, as on Android.

## Scope

- The Linux half of the `ControlCenter` seam: `canScreenshot()` and `screenshot()`.
- A `shot` request on `overlay.sock`, answered by the plane hook with the picture the game's panel shows.
- A PNG writer in Nano's Linux platform.
- Comments in the seam header and DECISIONS. Tests.

## Not in scope

- Any chord or other screenshot path, on any device (D16 keeps the chord refused).
- A sound or a banner: Android's tile has neither.
- Single-panel devices (the ARC): no Control Center, so no tile. A later two-panel Linux device gets the tile through this work.
- The "Close App" form of the tile: it needs a bottom-panel app, and `Cap::SecondScreenApps` is `never()` on Linux (CU-DUAL-15).
- Screen recording; emulators' own screenshot keys.

## Proposed fix

### 1. The seam's Linux half (`nano/platform/linux/ControlCenter.cpp`)

- `canScreenshot()` returns `true`, as Android's does. The tile can only be shown over a hooked game (CU-DUAL-PANEL-7: `controlCenterActive()` needs the overlay to hold the bottom panel, which the session only leases for a game with the hook), so the capture always has a hook to ask. The seam header allows any thread and a key read at most; this reads nothing.
- `screenshot()` does not block (the tap runs on the Control Center's touch path). It asks the overlay's plane connection for one shot (`DisplayOverlayPlane::requestShot()`, below) and returns. One shot at a time: a tap while one is pending is ignored and logged, as a second `screencap` would simply overwrite or race on Android.
- Update the file comment (line 31). `platform/seams/ControlCenter.h:41-42` is on the Android surface: its Linux remark stays as it is, and the Linux note lives in `platform/linux/ControlCenter.cpp` (review of #130).

### 2. The hook's side (`linux/src/libthimsy-plane`, MIT)

- `src/core/menu_proto.h` and `.c`: overlay to hook `shot <n>`; hook to overlay `shot <n> <w> <h> <stride>` with one fd (a sealed memfd of RGBA8888 rows, the picture upright), or `shot <n> fail <why>` (`no-frame`, `no-context`, `memfd`). Lines stay under the protocol's length limit.
- `src/shell/shot.c` (new), modelled on `sample.c` (Follow Screen's sampler): on the hook's thread, under `tp_g.lock`, never in the game's flip, it draws what the panel shows (the panel's mode, black around the plane's rectangle, which holds the shaded or turned copy when there is one, else the game's last framebuffer, imported as `shade_pass.c` imports it, so AFBC is decoded by the GPU, scaled as the plane scales it) into a full-size target in the hook's frame context, turned upright by the inverse of the panel's turn, reads it back once, writes the memfd and answers. The target is freed right after. The menu plane is not drawn (it is on the other panel anyway). This is the rule the shader design already states for captures: "a capture of a physical display draws that display's last shaded output" (`docs/linux/slang-global-shaders.md:825`).
- `README.md`'s `overlay.sock` table lists the lines.

### 3. Nano's Linux platform

- `nano/platform/linux/display/DisplayOverlayPlane.cpp`: `requestShot()` sends `shot <n>`; the parser takes the answer and hands the fd to the writer on a worker thread. No answer in 3 s: logged, the pending shot dropped.
- `nano/platform/linux/Screenshot.{h,cpp}` (new): pure `fileName(time_t)` giving `Screenshot_YYYYMMDD_HHMMSS.png` in local time, Android's `date +%Y%m%d_%H%M%S`; I/O `save(fd, w, h, stride)`: `mkdir -p /storage/emulated/0/Pictures/Screenshots` (Linux's internal storage, the stand-in for Android's `/sdcard`, DECISIONS.md CU-SESSION-SYS-6), libpng encode (already linked into Nano) as an opaque RGB PNG, write to a dot-prefixed temporary name of the writer's own, `fsync`, rename; the writers run one at a time. A file of the same name is replaced, as `screencap -p` replaces it. Owner uid 1000, as Nano's files are (CU-W40-D14-4).
- Failures (no answer, `fail`, a full partition, a write error) are logged only, as Android sends `screencap`'s errors to `/dev/null`.

### 4. Gating and what stays shared

No new `Cap` or marker: the tile already follows `Cap::ControlCenter`, which only two-panel devices with a hooked game reach. `NanoControlCenter.cpp` and the firmware seam are unchanged; the work is Linux-only (the seam's Linux file, the hook, and Nano's Linux display and writer).

## Dependencies

- None of the other plan items. The Control Center over a game on two panels is DUAL-PANEL-b3's (CU-DUAL-PANEL-7), already in linux-next.
- Open PRs: #110 to #113 (SYNC54) do not change `ControlCenter.cpp`, the A_SHOT tap or the seam (checked in `wt-sync54`).

## Risks

- No shipped Linux device can show the tile, so the device checks need a two-panel board (the RG DS when its Linux board is up) or a dev setup with two connectors arranged as panels. Until then the code is checked on the host only.
- One readback of a full frame on the hook's thread can delay the game's next frame on a weak GPU. It happens once per tap; device check 4 watches for a hitch.
- Internal storage is the 256 MiB data partition (DECISIONS.md "Refined by I44"). A PNG of a 640x480 panel is well under 1 MiB, and Android writes to internal storage too.

## Testing

### Host

- libthimsy-plane `tests/menu_test.c`: `shot` requests and answers format and parse; a bad line is refused. `tests/shell_test.c` (`make check-shell`, fake GLES): a `shot` is answered with one fd and the panel's size (`shot`; a plane-scaled game gives the panel's size, not its buffer's: `shot_scaled`); with no frame shown (the game's frames removed) it answers `fail no-frame`; the game's flip is not delayed by it (the fake's log records each readback among the flips); the answer's picture is upright for a turned panel (`shot_turned`). `tests/core_test.c`: the shot's box and sampling map at each turn.
- `nano/platform/linux/tests/controlcenter_test.cpp`: `canScreenshot()` is true; `screenshot()` asks for one shot and ignores a second tap while one is pending.
- New `nano/platform/linux/tests/screenshot_test.cpp` (`tests/run.sh cxx`, with its `mk.d` entry): `fileName` matches `date +%Y%m%d_%H%M%S` for a fixed time and zone; `save` into a temp folder makes the folder, writes a PNG that libpng reads back with the same pixels, and replaces a file of the same name.
- `nano/platform/linux/tests/overlay_plane_test.cpp`: the `shot` answer's fd reaches the writer; no answer in 3 s drops the pending shot.

### Device (RG ARC-D / ARC-S)

1. ARC-D and ARC-S: no Control Center over a game, so no Screenshot tile; Power + Volume Down does nothing but its usual keys (by the owner's choice).

On a two-panel Linux device or dev setup, when one exists:

2. Over a RetroArch game, open the Control Center on the bottom panel and tap Screenshot: no sound and no banner; `/storage/emulated/0/Pictures/Screenshots/Screenshot_<date>_<time>.png` exists, upright, at the top panel's size, showing the game.
3. With a global shader on: the PNG shows the shaded picture.
4. Tap ten times in a row during play: no visible hitch.
5. Over USB (MTP), the folder and files show under internal storage.

## Acceptance criteria

- [x] `nano/platform/linux/ControlCenter.cpp` implements both functions as above; `NanoControlCenter.cpp` and the firmware seam are unchanged.
- [x] `menu_proto.h` and libthimsy-plane's README list the `shot` lines; `shot.c` never runs in the game's flip.
- [x] `Screenshot.{h,cpp}` writes the file name and folder Android uses, atomically.
- [x] No sound, banner or toast key is added.
- [x] DECISIONS.md amends CU-DUAL-PANEL-6 (the tile shows on Linux) and records that single-panel devices get no screenshot by the owner's choice; FEATURE-GAPS and PARITY rows say so. The parity review's "power+vol-down" note is not in this repository (it was not found at review of #130); CU-SHOT-1 and TEST-PLAN.md state that the chord is refused in Nano mode.
- [ ] Host tests pass in CI; device check 1 recorded in TEST-PLAN.md, checks 2 to 5 listed for the first two-panel device.

## Success criteria

- On a two-panel Linux device, the Screenshot tile behaves exactly as Android's: one tap saves `Pictures/Screenshots/Screenshot_<date>_<time>.png` of the game's panel, silently.
- On the ARC, nothing changes, and the docs say why.

## Open questions

None open.

Settled (owner, 2026-12-20):
- Match Android exactly: no Volume Down + Power chord in Nano mode (popups45-D16); the Control Center tile is the only screenshot; single-panel devices like the ARC get none.
- Save location, file name, sound and banner: as Android's tile (`/sdcard/Pictures/Screenshots/Screenshot_%Y%m%d_%H%M%S.png`, here `/storage/emulated/0/...`; no sound; no banner).
- The picture is the content panel's alone, without the Control Center, as `contentScreencapArg()` picks it on Android.
