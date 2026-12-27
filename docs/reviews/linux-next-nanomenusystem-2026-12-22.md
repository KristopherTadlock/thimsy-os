# Adversarial review: `nano/NanoMenuSystem.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (865 lines). At current linux-next tip
`b7f38abd` the file is +17/−95: the DraStic shutdown branch and
`procCmdlineContains` are gone, and the RetroArch branch is gated by
`powerActionClosesGame()`/`powerhold::shutdownExit`. PR #164 (`af0ddc04`)
is +3/−85, the same DraStic removal. Findings below are at base; each
notes whether it stands at tip / survives #164. The substring process
identity, the one-way shutdown, the launch gate, volume/brightness, and
the status polls are unchanged at tip.

Deduped, cited not re-raised: the main adversarial review's
medium-high "shutdown ESC is a dead property on Linux, 5 s wait"
(`:777-798` at base — fixed at tip by the `powerActionClosesGame` gate);
its mediums "running-process discovery reimplemented ≥7× divergent",
"shared code holds the Android implementation", and "property store is
the universal untyped seam"; the NanoPlatform.h contract-divergence
review; CU-REVIEW-34 (`isLaunchReady`'s one-time waits consumed by idle
polling); CU-REG-NANO-6 (the `clock12` toggle semantics). Medium-high 1
is the narrower identity flaw inside the shutdown scan itself, which
none of those cover.

Evidence: full read of the file; callers in `NanoMenu.cpp`,
`NanoMenuInput.cpp`, `NanoMenuPS3Menu.cpp`, `NanoMenuOverlay.cpp`,
`NanoControlCenter.cpp`; `NanoBacklight.h`, `NanoMenuUtils.h`,
`NanoTouch.h`; the Linux and firmware `Power.cpp` seam
implementations; `Session.cpp`'s shutdown/volume handling. One host
probe (UBSan) for the volume-percent overflow. No build or device run;
no compiled test links this TU (only source-text tests name it).

## Verdict

This is the file the Power seam was carved out of, and the seam shows:
battery, HAL brightness, the Settings mirror, and the final power
action are behind `nanoplat::Power`. What stayed behind is
Android-shaped shared code — direct `persist.gammaos.*` properties for
volume, clock, Quick Resume and shutdown, `/proc` substring scans for
process identity, `/sys/class/rfkill` and ALSA paths for status, and
dead AIDL/HIDL includes. The individual pieces mostly work; the
weaknesses are identity (a substring is not a process, a selection is
not a launch), one-way state (shutdown and the toast slot have no
failure path), and unvalidated property values feeding arithmetic.

## Medium-high

### 1. Shutdown decides who is running by substring, in the first 255 bytes of any cmdline

`isRetroArchRunning` (`:690-712`) and its in-file duplicate
`procCmdlineContains` (`:716-738`) scan every `/proc/<pid>/cmdline`,
read at most 255 bytes, and `strstr` for `"retroarch"` /
`"drastic-nano"`. That is not process identity:

- Any process whose argv merely *contains* the needle counts: a game
  or browser handed a path with `retroarch` in it, an editor or
  `grep` over a config, a same-uid game that spawns `sleep` with a
  crafted argv0. On a false positive, `prepareShutdown` dismisses the
  overlay, injects ESC into whatever is focused, re-arms Quick Resume
  (`qr_prepared=1`), and blocks the render thread up to ~5 s
  (RetroArch) or ~12 s (DraStic) waiting for a process that will never
  exit on that channel. A same-uid game can therefore delay every
  power-off by up to ~17 s and get an ESC delivered to the foreground
  app — the exact class the laptop pass flagged for props, here via
  `/proc`.
- The wait is not bound to a pid: if RetroArch exits and any other
  needle-carrying process starts (or was already running), the loop
  keeps waiting on the replacement. Conversely a real RetroArch whose
  needle falls past byte 255 of a long cmdline, or whose cmdline is
  empty (zombie, kernel-style), is invisible: no ESC, no wait, power
  cut with no save — silently, since the "did not exit" warning only
  fires on the detected path.
- The scan itself is a full `/proc` walk with an `open` per process,
  repeated every 100 ms for the whole wait, on the render thread.

At tip the DraStic half is deleted (#164) and the Linux ESC wait is
gated off, but `isRetroArchRunning` still feeds `shutdownExit` on both
platforms, so the identity flaw stands. Fix shape: one shared scanner
(the main review's refactor) returning pid + exe identity
(`/proc/<pid>/exe` basename or the stage/session's own launch record),
and wait on that pid.

### 2. `prepareShutdown` is one-way: no failure path, nothing restored or cleared

`prepareShutdown` (`:740-863`) sets `sys.gammaos.shutdown_started=1`
first, dismisses the overlay, releases the pause, quits the game,
arms Quick Resume, and only then calls the void
`power->powerAction(action)` (`:862`). Nothing checks that the action
is one the platform can carry out, and nothing undoes any of it if it
isn't:

- On Linux, `sessionVerbFor` returns `""` for anything but
  reboot/shutdown/safemode and `powerAction` logs and ignores it.
  The recovery/android rows are Cap-gated today, but the shared
  function itself tears the game down before discovering the action
  is unsupported — and a lost/refused session request (session down,
  store wedged) reaches the same state for reboot/shutdown: game
  closed, overlay down, `shutdown_started` and
  `sys.gammaos.nano.shutting_down` left at `1` forever (nothing in
  the tree clears either), Quick Resume left armed. The session's
  `shutdownUnderway()` then believes a shutdown is in progress for
  the rest of the boot, and RootWindowContainer's `shutting_down`
  guard never disarms the stale prime.
- `action` is `strcmp`'d without a null check (`:780`, `:816`); all
  current callers pass literals, so this is latent, but an unknown
  action string still gets the full teardown.
- If the overlay is in overlay mode but not shown (`mOverlayShown`
  false), `drop_input` is never cleared (`:753-762` is the only
  clear), so the ESC the comment block worries about can still be
  dropped at dispatch.

Fix shape: ask the seam first (`powerAction` returns bool, or a
`canPowerAction`), and on failure clear the two flags, disarm what
was armed, and tell the user — the wrong-device notice already
retries its power-off (CU-REVIEW-23); this path has no equivalent.

### 3. Power is cut on a timer, not on save confirmation; Quick Resume is armed before the save

Both graceful-close branches arm Quick Resume *before* the exit key /
quit request is delivered (`:779-787`, `:816-842`), then wait a fixed
budget (~5 s RetroArch, ~12 s DraStic) and proceed to the power
action whether or not the game exited (`:796-798`, `:855-857` —
"proceeding anyway"). A game that is slow to write its state (large
state, slow card) is hard-killed mid-save with the prime already
armed, so next boot resumes from a torn or stale state — the failure
CU-QUICK-RESUME-4's session-side disarm guards on Linux, with no
equivalent on this path. The DraStic branch additionally starts the
async `populate_drastic` cache copy (`:835-837`) and never waits for
`cache_ready`: the comment claims the copy "finishes before the power
action", but the only wait is for the drastic-nano process, so power
can cut the copy mid-write and leave a partial ROM staged as the
resume preview. `qr_game_name` is also set unchecked from the ROM
basename (`:834`): a basename over the 91-byte property limit fails
`property_set` silently and the preview keeps the previous game's
name. (DraStic half deleted by #164/at tip; the RetroArch
arm-before-save + proceed-anyway shape stands at tip, gated to
platforms where Nano closes the game itself.)

### 4. The launch gate can queue forever, and re-fires on whatever is selected then

`isLaunchReady` (`:365-396`) mixes bounded waits (card 15 s, dock
arrange 3 s, both consumed inside a `const` method) with unbounded
ones: `sys.boot_completed` and the `/storage/emulated/0/Android`
directory. If that folder is deleted (File Explorer can; S00base
recreates it only at boot on Linux) or boot never completes, a
queued launch waits forever — `renderLaunchBusyToast` deliberately
never times out while `mLaunchPending` (`:472-478`) — showing
"Booting up..." with no diagnosis and no deadline. The header comment
(`:344-356`) also no longer describes the code: the
`ce_available`/`cache_mounted` conditions it names are not checked,
and the eight conditions that are checked are not the ones documented.

The queued launch captures no identity. Disc launches capture the
disc and overlay launches capture the package, but the home path
re-fires `handleSelect()` on the *current* selection
(`NanoMenu.cpp:5036-5046`). Navigation handlers cancel the pending
flag, but anything else that moves the selection during the wait — a
background ROM scan resorting the list, a card mount changing the
systems — launches a different game than the one pressed. The BIOS
branch of `showLaunchBusyToast` (`:404-408`) explicitly refuses to
queue for exactly this reason ("a later re-fire could land on another
item"); the boot/card/dock branches queue anyway. The toast also
re-derives the blocking reason independently of `isLaunchReady`
(`:398-443`), so the reason shown can be one that was never the
blocker, or stale by the time it draws; `mFileJobKind != 4` (`:418`)
is a magic number deciding queue-vs-refuse.

### 5. Volume and brightness: split authority, unvalidated property arithmetic

`adjustVolume` (`:284-320`) is display-only by design: it moves an
optimistic counter and relies on PhoneWindowManager (Android) or the
session (Linux) also receiving the same key and republishing
`persist.gammaos.nano.volume`/`volmax`. The resync heuristic — trust
the prop only at burst start, defined by the bar having hidden —
means any divergence (authority already at max, a stream the
authority treats differently, the session's 1 s mirror lag outlasting
the 1.5 s bar) shows a level that is not the real one until the bar
hides and `pollVolume` snaps it back. Worse, the prop values are
`atoi`'d with no range check: `volmax` only has to be positive
(`:294`), so a poisoned or corrupt `volmax`/`volume` pair (on Linux
the props store is writable by the same-uid game) sets `mMaxVolume`
and `mVolume` to arbitrary ints, and `renderVolumeBar` computes
`mVolume * 100 / mMaxVolume` (`:329`) — signed overflow, verified
with a UBSan probe at `mVolume = mMaxVolume = 30,000,000`. The
themed HUD clamps the resulting percent; the overflow happens first.

Brightness has the mirror-image problem: `applyBrightness`
(`:132-140`) drives every backlight node via `nanoBacklightSet`
(each scaled to its own max) *and* the lights HAL with a value scaled
by `mMaxBrightness`, which comes from one node's `max_brightness`
read through `readSysfsInt` — whose fallback applies only when
`open` fails, so a present-but-unparseable node yields 0, not the
fallback (`:92-99`), pinning the HAL level at 1 while sysfs says
otherwise. On dual-panel devices the second node's max never enters
the HAL/DC-dimming value at all, and Linux's `backlightRangeMax`
already re-implements the read with the positive-only rule this file
lacks — two divergent copies of the same fact. `setBrightnessViaHal`'s
return is ignored, and `syncBrightnessToAndroid` writes the persist
property on every step of a held key (the comment at `:142-147`
describes a collapsing helper thread that now lives in the seam; the
persist write in this file does not collapse).

### 6. Status polls report wrong states, on frame-counted timers

`pollNdsStatus` (`:566-612`) reads rfkill `state` and treats any
`st > 0` as radio-on (`:586-587`). rfkill states are 0 =
soft-blocked, 1 = unblocked, **2 = hard-blocked** — so a
hard-blocked (hardware switch / firmware) wifi or bluetooth shows as
on in the DSi status bar. The scan also gives up wrongly: a missing
entry at `i >= 8` breaks the loop (`:578`), so radios that enumerate
after a gap (index churn across reboots/driver reloads) are never
found, while the loop bound of 16 suggests they were meant to be.
Wifi association is `wlan0`'s `operstate` only (`:592-594`) — wrong
interface name or a `dormant` associated state reads as
on-but-not-connected. Audio activity probes only cards 0-2, devices
0-3, `sub0` (`:603-610`). All of it — up to ~44 `fopen`/`fgets` —
runs on the render thread, throttled by frame counts
(`mNdsStatusPollTicks = 30`, battery 60, bars/toast 90/180) in a loop
whose framerate is adaptive (~10 fps idle, `NanoMenu.cpp`): every
"~0.5 s" / "~1 s" / "~1.5 s" in this file stretches up to ~6× at idle
rates, so the battery and radio icons can be seconds stale exactly
when the menu is sitting still being looked at.

## Medium

- **Dead Android includes in shared code** (`:34-41`, `:28-29`):
  AIDL/HIDL health and lights headers, `binder_manager`, `<thread>`,
  `<atomic>` — nothing in the file names any of them since the Power
  seam moved the implementations to `platform/firmware/Power.cpp`
  (which carries the same includes). The Linux build must stub
  Android HAL headers for a file that uses none of them; the include
  census ratchet counts them as shared-code Android surface.
- **One toast slot, clobbered both ways** (`:398-464`):
  `showXmbMessage` overwrites the launch toast and clears
  `mLaunchPending` but not `mLaunchQueued` or the disc launch, so a
  queued overlay launch still fires later with no UI; a launch toast
  likewise overwrites a message. `renderLaunchBusyToast` never wraps
  or clamps: a long line (translation, arbitrary `showXmbMessage`
  text) makes `bgW > mWidth`, `bgX` negative, text clipped both
  sides; an empty `line2` still reserves its height.
- **`readSysfsInt`/`writeSysfsInt` swallow errors** (`:92-109`):
  fallback only on open failure (above); write result, partial
  writes and `EINTR` ignored, no `O_CLOEXEC`. `NanoControlCenter`
  caches the written value as applied (`sCc.briTop = v`), so a failed
  backlight write is never retried and the sleep-restore level is
  wrong.
- **Battery indicator**: percent is whatever the seam last wrote —
  no staleness expiry if reads start failing — and the no-battery
  early return is an unscaled `15.0f` (`:615`) where every other
  measurement is multiplied by `sf`, so chained icons shift on
  scaled displays. On firmware the 1 s poll is a binder call on the
  render thread.
- **Clock**: `formatClockHM` (`:249-260`) reads `tmp[0]` even if
  `strftime` returned 0 (uninitialised), and `clockRefreshMaybe`
  does a property read every frame for a setting that changes
  rarely (cheap shmem, but it is the pattern the props review
  flagged). Semantics deduped to CU-REG-NANO-6.
- **`isLaunchReady` cost and constness**: called every frame while a
  launch is pending, each call stats storage and walks the
  move/card/dock checks; the `const` signature hides the one-time
  wait consumption (deduped to CU-REVIEW-34, noted here because this
  file owns the function).
- **No compiled test links this TU.** The tests that name it
  (`test_nano_units.py`, `test_rows_caps.py`, `test_text_fit.py`)
  read it as text. Shutdown sequencing, the launch gate, volume
  resync, and the rfkill mapping have no executable coverage on
  either platform; `NanoPowerHold_test` covers the tip's extracted
  `shutdownExit` decision, not this file's sequencing around it.

## Cleared

- The Power seam split itself: battery/HAL/mirror/power-action behind
  `nanoplat::Power`, Linux answering with sysfs + session requests.
- `adjustBrightness` clamping (1-255, never a dead panel) and the
  themed HUD's percent clamp and shared `NanoSliderHud` geometry.
- `brightSliderTouch` zone registration (per-frame `TouchZones`,
  drag-vs-tap split, no fling past release).
- The launch gate's individual conditions, including the FUSE-mount
  stat over the tmpfs placeholder and refusing to queue behind BIOS
  installs and file operations.
- `readPathFile` use for the DS ROM path (regular-file check,
  `O_NONBLOCK`) — the path handling is fine; the arming order in
  Medium-high 3 is the issue.
- Volume burst logic's intent: not injecting a synthetic key (the
  double-step bug) is correct; Medium-high 5 is about validation and
  divergence, not the design.

## Refactors, in leverage order

1. Process identity behind the seam: the session/stage already knows
   what it launched; `prepareShutdown` should ask "is the game still
   running, and close it" (`GamePause::requestExitKey` shape from the
   main review) instead of scanning `/proc` by substring. Deletes
   both scanners and the ESC/quit prop channels from shared code.
2. `powerAction` returns success; `prepareShutdown` validates the
   action before teardown and rolls back flags/prime on failure.
   Arm Quick Resume only after the game is confirmed exited (or
   disarm on timeout, as the Linux session does).
3. Capture launch identity in the queued home launch (the item, not
   the selection), give the boot/FUSE conditions a deadline with a
   diagnosable toast, and derive the toast reason from the same
   evaluation that blocked.
4. Validate volume props into a sane range at read (and compute the
   percent in 64-bit); one brightness-range reader shared by
   `NanoMenu`, `NanoBacklight`, and Linux `Power`, positive-only.
5. rfkill state mapping (1 = on, 0/2 = off) and interface discovery
   instead of `wlan0`; move status polls to time-based throttling
   (or off the render thread) so adaptive framerate stops stretching
   them.
6. Delete the dead includes; extract the toast into a small queued
   message type so launch waits and messages stop clobbering.

## Gaps

Static review plus one arithmetic probe; no build, no device run.
Whether `overlay_esc` re-sends at i=10/25 actually re-trigger
PhoneWindowManager when the property value is unchanged was not
verified against the framework listener (in the patch, not read
here). rfkill state values are from the kernel ABI. Volume-prop
writability on Linux follows the laptop-pass same-uid finding, not a
fresh check of the store's ACLs.
