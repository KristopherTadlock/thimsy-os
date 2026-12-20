# Linux: launch games and apps from the Quick Menu over a game
> Design only. Part of the Linux parity plan of 2026-12-20 (plan item 4 of 16). No code in this PR yet.

## Problem

On Android, with a game running, the user can open the Quick Menu, browse the XMB, Recently Played, search or Applications (function + Start, summon 2), and pick another game or app: the running game saves and quits (an ESC for RetroArch and DraStic, a force-stop for others), and the new one starts over it. On Linux those rows are shown and do nothing useful: the menu waits a few seconds, the new game never starts, and after 30 s the menu says "The game did not start" and behaves as if no game were behind it.

Evidence on linux-next 6355ac24 (re-checked):

- Entry points, all overlay-mode branches: XMB game lists and Recently Played (`NanoMenuXmb.cpp:4333, 4503`; `NanoMenuPS3Menu.cpp:6895, 6898, 15253, 15259`), search hits (`NanoMenuSearch.cpp:488, 497`), and apps (`NanoMenuPS3Menu.cpp:15265`, `NanoMenuSearch.cpp:505`, `NanoMenuXmb.cpp:3987`, `NanoMenuOverlay.cpp:4074`). Games go to `overlayLaunchGame()` (`NanoMenuOverlay.cpp:3029`), apps to `overlayLaunchPackage()` (line 2478). Both build an `am start` command and call `overlayLaunchCommand()` (line 2261), whose worker closes the old app (`overlayCloseRunningApp`, line 2346) and then runs `system(finalCmd)` (line 2463). Apps first resolve their activity with `cmd package resolve-activity` (line 2505).
- Linux's ShellGate refuses `am` and `cmd` (docs/linux/IMPLEMENTATION.md "Shell and processes"; `nano/platform/linux/ShellGate.cpp`). The overlay process installs no launch handler (`nano/platform/linux/main_linux.cpp`: `runOverlayInstance()` returns before `setLaunchHandler`), as DECISIONS CU-OVERLAY-NANO-12 and TODO.md (OVERLAY-QM, W40-D3b) record. `docs/linux/overlay.md:803` lists game switching as later work (O6), and `overlay.md:697` says the launch guard is not reached on Linux yet.
- No Cap hides these rows in overlay mode; `Cap::OverlayApps` is true in the overlay (`Capabilities.cpp:103`).

Correction to the parity review: it says the old game is closed first, so the user can lose the game and get nothing. On linux-next the close does not actually stop a Linux game. In `overlayCloseRunningApp`, `overlayGetPids()` runs `dumpsys` (refused, so no pids), the guard takes the ESC path for RetroArch, which writes `sys.gammaos.nano.overlay_esc=1` (nothing on Linux reads it) and sleeps 2.5 s, and the force-stops go through `nanoseam::apps::forceStop`, which is empty on Linux (`nano/platform/linux/Apps.cpp`). What does happen is worse in another way: the game's pause is released and input given back while the menu still shows (`overlayPauseRelease`, `drop_input=0`), the launch watch then fails after `kStartWatchMs` (30 s, `NanoLaunchGuard.h:27`), and `overlayLaunchFailed` clears `app_launched` and `launch_app` and turns the overlay into a "launcher" with no app behind it (`overlayStayAsLauncher`, line 825) while the game still runs under it. Not seen on a device; this is from the code.

## Goal

From the Quick Menu over a running game on Linux, picking a game (XMB, Recently Played, search) or an app (Applications) ends the running game with its normal save-and-quit and starts the picked one. If the pick cannot start, the user is told and either keeps the running game (when the failure is known before anything closes) or lands on the home with a message (when it is found later). Never a closed game and nothing on screen.

## Scope

- A seam for the overlay's launch, `nano/platform/seams/OverlayLaunch.h`, with firmware, Linux and host sides.
- A `switch` request in thimsy-session's Launch module.
- A pending-launch record the home reads at its next start, and the home's start of it through its normal Linux launch path.
- Shared code: the two overlay launch functions call the seam where it hands off.
- Tests and docs (`linux/docs/session.md`, `docs/linux/overlay.md`, DECISIONS).

## Not in scope

- Keep Running in Background (KEEPRUN, DECISIONS OQ-LEASES) and Quick Resume (plan item 7): on Linux the old launch always ends.
- `overlayLaunchUrl` (the browser): no browser on Linux; plan item 6 hides the Internet rows.
- The Control Center's app dock (`NanoControlCenter.cpp:1088-1215` uses `am start`, `am force-stop`, `dumpsys`): `Cap::ControlCenter` needs a `panels` block with two panels, and neither ARC `device.json` has one, so it is unreachable on shipped devices (DUAL-PANEL's).
- Second Screen App and Move to Other Screen (`Cap::SecondScreenApps` is `never()` on Linux, CU-DUAL-15).
- The drastic-nano hand-off (Android only).

## Proposed fix

### Why through the home

On Linux only one launch runs at a time, and the game holds the panel's DRM master (`linux/docs/session.md`, Launches: "One game per launch"; the session refuses a launch while one runs). So the old game must end before the new one starts, whatever we do. The home Nano already does all of a launch's preparation on Linux: the emulator fallback, the disc choice and the disc index settle, the arcade remap after RetroArch has closed, the emulator settings sync, the hotkey provisioning (and #111's provisioning before the first game), `launch.json` and the RetroArch append config (`nano/platform/linux/Launcher.h`, `startAndLeave`). Several of those must run after the old RetroArch has exited, because it writes its own files as it quits (the comments at `NanoMenuOverlay.cpp:2370-2385`). The overlay process cannot do that: it lives in the old launch's stage cgroup and dies with it. So a switch closes the old launch and hands the pick to the next home Nano, which the session starts anyway when a launch ends (REV4-1), and the home launches it at once.

### 1. The seam: `nano/platform/seams/OverlayLaunch.h`

| Function | Firmware | Linux | Host |
|---|---|---|---|
| `bool handsOff()` | false: the overlay starts apps itself (today's code) | true when thimsy-stage runs this launch (`sys.thimsy.stage.pid` set) | scripted |
| `Result request(const Pending&, std::string* why)` | not called | writes the pending record, sends `<seq>:switch`, waits up to 2 s for `sys.thimsy.session.done` with that seq; `Accepted` or `Refused` with the session's reason | records an event |
| `bool takePending(Pending*)` | false | home only, once, at start: reads and deletes the record if the session marked a switch (below) | scripted |

`Pending` (shared header `nano/NanoLaunchPending.h`, a pure codec with its own unit test) holds what the home needs to launch exactly what the overlay picked: kind (`game` or `app`); for a game the fields of an `XmbRecentEntry` (rom path, rom folder, core, package, intent, standalone, display name), the chosen disc, the game-emulator flag and the search place; for an app its package. It is written as `/run/thimsy/launch-pending.json` (atomic rename, mode 0640, Nano's user; `/run/thimsy` is root:nano 1775, CU-W40-D14-2), version 1, every string bounded.

### 2. Shared code (android-surface)

- `overlayLaunchGame()`: after its existing checks (BIOS busy, the ROM exists, the emulator fallback, `packageInstalled`/`coreSoExists`, the disc gate, `noteLaunchPlace`) and before the drastic-nano block, `if (nanoseam::overlaylaunch::handsOff()) { overlayHandOff(pending); return; }`.
- `overlayLaunchPackage()`: the same, before it builds the `cmd package resolve-activity` command. The "same app: resume" shortcut stays first.
- New `overlayHandOff()`: refuses while `overlayLaunchWaits` would (BIOS install, emulator files moving), as today. On a worker thread it calls `request()`. Refused: show the existing "The game did not start" / "The app did not start" message with the session's reason in the log, and keep the game held under the menu as it was (nothing was released). Accepted: keep the menu up with the launch fade (`mOverlayLaunchPending`, input frozen) until the process ends; do not release the pause, do not write `overlay_esc`, do not arm the start watch.
- The home: in its start sequence, after the systems and Recently Played are loaded and before the menu takes input, `takePending()`; for a game, run the Recently Played launch path on that entry (factor the recent branch of `launchXmbGame()` into `launchEntry(const XmbRecentEntry&, ...)` so both use it); for an app, `launchInstalledApp(pkg)`. The home's checks run again here; a failure shows the same message on the home.

Android is unchanged: `handsOff()` is false, so `overlayLaunchCommand` and `am start` run as today.

### 3. thimsy-session: the `switch` request

In `linux/src/thimsy-session/src/modules/Launch.{h,cpp}` and `session.md`'s request table:

1. `<seq>:switch` while a launch runs and `/run/thimsy/launch-pending.json` parses (size bound, version 1, kind, the referenced program's definition is known to the session's definition lookup): answer `<seq>:ok`, set `sys.thimsy.launch.switch=1`, then end the launch with the stage's `close` on the launch channel, the save ladder the power-off uses (QUIT for RetroArch or SIGTERM, SIGTERM 3 s later, `cgroup.kill` 3 s after), not Close Game's `close now`. With no stage, the session's own close.
2. Otherwise answer `<seq>:error:<why>` (`no launch`, `no pending launch`, `bad pending launch`), delete the file, and touch nothing: the game keeps running.
3. At the launch's end (step 7 of Launches) the session starts Nano as usual. This start is exempt from the launch-loop hold-back, and so is the quick cycle of the home that launches the pending game; only a switch marked by step 1 is exempt.
4. The home's `takePending()` accepts the record only while `sys.thimsy.launch.switch` is `1` and clears it. The session clears the key and deletes a leftover file at its own start and whenever Nano exits without a launch.
5. A power-off or sleep asked during a switch: power-off wins (the pending file is dropped); a sleep waits until Nano is up, as during any launch's end.

### 4. Order and failure handling

| When | What fails | Result |
|---|---|---|
| Overlay, before `request()` | emulator missing, ROM gone, BIOS busy, plan check | message over the game; the game stays held and resumes when the menu closes |
| Session refuses | no launch, bad record | the same message; the game keeps running |
| The old game will not quit | ladder ends in `cgroup.kill` | the launch still ends; then as below |
| Home start of the pending launch | the home's own checks, or the session refuses the new `launch` | the user is on the home with "The game did not start" (Nano's message, or a `launch_failed` banner the session writes with `writeNanoNotice`, a new key in `bannerText`) |

So the only case where the old game is gone without the new one is a failure found after the close, and then the user is on the home with a message, and the old game was closed with its normal save-and-quit.

## Dependencies

- Plan item 7 (Quick Resume) and KEEPRUN would change step 3's close; they are independent today.
- Plan item 5 (power-hold menu): independent.
- SYNC54 (#110 to #113) rewrites much of `NanoMenuOverlay.cpp` (797 lines changed, checked in `wt-sync54`) but keeps `overlayLaunchGame`, `overlayLaunchPackage` and the `am start` builds. Merge this after SYNC54, or rebase it.
- #111's "hotkeys before the first game" (e7470a1e) runs in the home's launch path, which this design reuses.

## Risks

- Time: a switch costs the old game's quit (up to about 6 s on the ladder), a home start and the new launch. Measure on the device (check 6); the alternative in Open questions 1 is faster.
- The home shows its boot screen briefly between the two games; acceptable, since Linux restarts the home after every game by design (REV4-1).
- The pending record is a second launch contract; it is versioned, bounded and only honoured after the session's mark.
- RetroArch's save on QUIT depends on its auto save setting, the same as Linux's power-off today. Android's ESC path has the same dependency.

## Testing

### Host

- `nano/test/unit/NanoLaunchPending_test.cpp` (check-unit): round trip of game and app records; refuses an unknown version, an oversize file, a missing field, a path with a NUL or newline.
- New `nano/platform/linux/tests/overlay_launch_test.cpp` (`tests/run.sh cxx`): `request()` writes the record atomically with mode 0640, sends `<seq>:switch`, returns `Accepted` on `<seq>:ok`, `Refused` with the reason on `<seq>:error:...`, `Refused` after 2 s with no answer; `takePending()` refuses without `sys.thimsy.launch.switch=1`, accepts once and deletes the file.
- `linux/src/thimsy-session/tests/launch_test.cpp`: `ASwitchEndsTheLaunchWithTheSaveLadderAndStartsNano`, `ASwitchWithNoLaunchIsRefused`, `ASwitchWithABadPendingFileIsRefusedAndTheGameRuns`, `SwitchCyclesAreNotHeldBack` (three switches in a row start Nano without the hold-back), `APowerOffDuringASwitchDropsThePendingLaunch`, and `requests_test.cpp` for the new verb.
- `nano/platform/linux/tests/shellgate_test.cpp`: the overlay launch shapes (`am start ...`, `cmd package resolve-activity ...`) are no longer sent by Linux-compiled shared code in hand-off mode.
- Headless scenario `nano/test/host/scenarios/overlay_launch_switch.jsonl` (from `overlay_quick_menu.jsonl`): overlay mode, open the XMB, pick a game; expect the host's `overlay-switch` event with the ROM and `expect_no_shell ["am start"]`. A second scenario boots the home with a pending record and the switch mark and expects a launch event for that ROM.

### Device (RG ARC-D / ARC-S)

1. Over a RetroArch game, Quick Menu, XMB, pick another RetroArch game: the first saves (its auto state if enabled) and quits, the second starts.
2. Same from Recently Played and from a search hit; the search's return place works after the new game ends.
3. Over a RetroArch game, pick a PPSSPP game (standalone over RetroArch), then pick a RetroArch game over PPSSPP.
4. Function + Start (Applications), pick PortMaster: it opens.
5. Pick a game whose emulator is not installed: the message shows and the running game resumes when the menu closes.
6. Time from the press to the new game's first frame (`sys.thimsy.game.drawn`), recorded for a RetroArch-to-RetroArch switch on both devices.
7. Three switches in a row: no hold-back screen.
8. Power off during a switch: the device powers off; the next boot shows the home with no launch.

## Acceptance criteria

- [ ] `OverlayLaunch.h` and `NanoLaunchPending.h` exist; the firmware path is unchanged (`handsOff()` false).
- [ ] On Linux no overlay launch sends `am` or `cmd`.
- [ ] thimsy-session handles `switch` as specified, and `linux/docs/session.md` documents the verb, the pending file and `sys.thimsy.launch.switch`.
- [ ] `overlay.md` and DECISIONS record the design (replacing CU-OVERLAY-NANO-12's "not handled" note).
- [ ] Host tests and scenarios pass in CI; Android build check green after the patch regeneration.
- [ ] Device checks 1 to 8 pass.

## Success criteria

- A Linux user can go from one game to another, or to an app, from the Quick Menu without returning to the home by hand.
- No pick from the Quick Menu leaves the user with a closed game and nothing on screen.

## Open questions

1. Hand off through the home, or have the session start the new launch directly? Options: (a) through the home, as designed: every launch step stays in one place, at the cost of a home start (a few seconds) per switch; (b) the overlay writes `launch-next.json` with the Linux Launcher's `planFor` and the session starts it right after the old launch ends: faster, but the disc settle, arcade remap and settings sync then run before RetroArch's own quit writes, or not at all. Default in this doc: (a). Recommendation: (a); revisit only if device check 6 is too slow.
2. Picking the game that is already running: Android always relaunches a game (only apps resume). Options: (a) relaunch, as Android; (b) just close the menu. Default: (a). Recommendation: (a), for parity.
