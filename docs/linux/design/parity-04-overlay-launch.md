# Linux: launch games and apps from the Quick Menu over a game
> Implemented in #125 (DECISIONS.md CU-PARITY-04-1 to -6; the group review's CU-GROUP-PARITY-A); device checks pending. Part of the Linux parity plan of 2026-12-20 (plan item 4 of 20).

## Problem

On Android, with a game running, the user opens the Quick Menu, browses the XMB, Recently Played, search or Applications (function + Start, summon 2) and picks another game or app. The menu stays up with its fade, the running game saves and quits, and the new one starts over it. On Linux those rows show and do nothing useful: the new game never starts, and after 30 s the menu says "The game did not start" and behaves as if no game were behind it.

Android's sequence (shared code, `nano/NanoMenuOverlay.cpp` on linux-next 6355ac24; the same code is in nano-144's `patches/thimsy/0001-thimsy.patch`, for example lines 68999, 69107-69108, 69161 and 69170):

1. Checks, on the menu thread. `overlayLaunchGame()` (line 3029): BIOS install or emulator files moving, the game's own emulator, `romLaunchExists`, the OA-38 emulator fallback, `packageInstalled` / `coreSoExists`, the disc gate, `noteLaunchPlace`. `overlayLaunchPackage()` (line 2478): BIOS busy, and the same app as the running one just resumes.
2. Recently Played: `addXmbRecent`, or a Recently Played entry moved to the front (lines 3305-3315); the Quick Resume prime (lines 3335-3364).
3. `commitLaunch` of the game's tuple (line 3320), then `overlayLaunchCommand()` (line 2261): the queue and wait rules, `overlayLetGameRun` (line 2285), `overlayGameRelease`, the fade hold (`mOverlayLaunchPending`).
4. The worker thread (lines 2337-2475): `overlayCloseRunningApp()` (line 2136: ESC, wait for the pids, force-stop a hung one), the Back-hold check, `discSettle`, `nanohotkeys::arcadeRemap`, `emuSettingsSyncLaunch`, `commitLaunch(app)` and `retroarch("1")`, then `system(finalCmd)` (line 2463, an `am start`), then the start watch (`mOverlayLaunchWatch`, `kStartWatchMs` 30 s, `NanoLaunchGuard.h:27`).

What happens on Linux today (re-checked in code; not seen on a device):

- The game, its stage and the overlay are one launch. thimsy-stage forks `nano --overlay` (`Stage.cpp:388-404`, `ActKind::StartOverlay`) into `launch-<n>/stage`. When the game is gone, `StageCore::finish()` (`StageCore.cpp:306`) stops the overlay and the stage exits; the session then writes `cgroup.kill` on `launch-<n>` and starts the home (`linux/docs/session.md` "Launches" step 7). Nothing in the overlay survives the old game's close.
- `overlayCloseRunningApp` does not close a Linux game: `overlayGetPids` runs `dumpsys` (no pids), the ESC path writes `sys.gammaos.nano.overlay_esc=1` (nothing reads it) and sleeps 2.5 s, and `nanoseam::apps::forceStop` is empty (`nano/platform/linux/Apps.cpp`). It does release the game's pause and input while the menu still shows.
- `system(finalCmd)` runs `am start`, which ShellGate refuses (`nano/platform/linux/ShellGate.cpp`); apps first run `cmd package resolve-activity`, also refused. The overlay installs no launch handler (`main_linux.cpp:210`: `runOverlayInstance()` returns before `setLaunchHandler` at line 211; CU-OVERLAY-NANO-12).
- After 30 s `overlayLaunchFailed` (line 2232) clears the launch keys and calls `overlayStayAsLauncher` while the old game still runs under it.
- The session's `launch` verb needs the home to exit and refuses while a launch runs (`session.md` request table and Launches step 1).
- padd treats a launch as "stage <pid>" (`thimsy-padd/src/core/Router.cpp:693-700`, `followGame`), so a new game under the same stage would keep the old game's hotkey profiles.

## Goal

Launch directly from the Quick Menu, as Android does: the same checks, Recently Played, `commitLaunch`, the old game's close with its save, arcade remap, emulator settings sync, then the start, with the menu held up until the new game draws. No home start in between. Keep the sequence in shared code; put only the close and the start behind a seam. Never leave the user with neither a game nor the home.

## Scope

- A seam, `nano/platform/seams/OverlayLaunch.h`, with firmware, Linux and host sides.
- Three call sites in `NanoMenuOverlay.cpp` (android-surface), plus one shared message helper.
- thimsy-stage: a close that keeps the overlay, and a between-games state.
- thimsy-session: a `next` request that starts a new game in the running launch.
- The Linux Launcher: a switch start that reuses `planFor` and `launch.json`.
- padd: a launch's identity includes its game.
- A `launch_failed` notice for the home. Tests and docs.

## Not in scope

- Keep Running in Background (plan item 19): until it lands, the Linux close always ends the old game.
- Quick Resume (plan item 7): the shared prime in `overlayLaunchGame` runs as on Android; item 7 decides what Linux does with it.
- `overlayLaunchUrl` (the browser): plan item 18 ships the browser and starts it through this seam.
- The Control Center app dock (`NanoControlCenter.cpp`, needs two panels; no shipped Linux device has them), Second Screen App, and the drastic-nano hand-off (Android only; `drasticNanoAvailable()` is false on Linux).
- A picture during the gap between the old game's exit and the new game's first frame (Risks).

## Proposed fix

### 1. The seam: `nano/platform/seams/OverlayLaunch.h`

| Function | Firmware (Android, unchanged) | Linux | Host |
|---|---|---|---|
| `Closed closeForSwitch(std::string* why)` (worker thread; blocks while the stage's ladder closes the old game) | `Closed::Shared`: the shared `overlayCloseRunningApp` runs as today | stage.sock `close keep`, then `status` every 100 ms until it reads `state=between`: `Gone`; `Refused` when the stage answers `error` or none runs; `Ended` when the stage finishes instead (unkillable game, timeout) | scripted; records an event |
| `bool start(const std::string& pkg, const std::string& amCmd, std::string* why, bool parkOld = false)` (worker thread) | `system(amCmd)`, true (moved unchanged from line 2463) | `nanolinux::launcher::switchFromHandshake(why)` (section 4); `amCmd` is ignored. With `parkOld` (added by Keep Running, plan item 19) `closeForSwitch` was not called: the old app is parked and the next one starts over it | records pkg and amCmd |
| `bool startedDrawn(const std::string& pkg)` (added in the build, CU-PARITY-04-4) | `launchwatch::drawn()` is `pkg` | `sys.thimsy.game.drawn` names the running definition and a game pid is set | as the firmware's, from the host's property store |
| `bool startedInFront(const std::string& pkg, const std::string& resolvedForeground)` (added in the build, CU-PARITY-04-4) | the resumed package is `pkg` | a game pid is set for the definition the switch started | as the firmware's, `sys.thimsy.host.overlay_launch_front` standing in for the resumed package |
| `void giveUp(const std::string& pkg)` (poll thread) | the detached `apps::forceStop(pkg)` thread, moved from `overlayLaunchFailed` | stage.sock `close now`: the launch ends and the session starts the home with the notice | records an event |

### 2. Shared code (android-surface)

- In `overlayLaunchCommand`'s worker, `overlayCloseRunningApp(old, pkg, oldFromProps, held);` becomes a switch on `closeForSwitch`: `Shared` runs `overlayCloseRunningApp` as today; `Gone` calls `overlayPauseRelease(overlaypause::releaseCall(held, false, false, true))` (the pause's state cleared, as for a game that has gone); `Refused` calls the new `overlaySwitchRefused(game)` and returns; `Ended` clears the launch keys as the Back-hold branch does and returns (this process ends with the launch).
- `overlaySwitchRefused` posts to the menu thread: `mOverlayLaunchPending` off, "The game did not start" / "The app did not start" with "It is still running.", and the game held as before (nothing was released). Android never reaches it.
- `system(finalCmd.c_str())` becomes `if (!nanoseam::overlaylaunch::start(pkg, finalCmd, &why))`, which on failure clears the launch keys and returns. On Linux a failed start has already ended the launch (section 4).
- `overlayLaunchFailed` calls `nanoseam::overlaylaunch::giveUp(pkg)` in place of its `forceStop` thread.
- Nothing else moves. The checks, Recently Played, the Quick Resume prime, `commitLaunch`, the Back-hold checks, `discSettle`, `arcadeRemap`, `emuSettingsSyncLaunch`, the fade hold and the start watch stay shared and run on Linux in Android's order. The start watch's rule stays shared, but its two facts are the platform's (`startedDrawn`, `startedInFront`; CU-PARITY-04-4): the shared code compared package names, and on Linux no package is ever drawn or in front, so every switch would have been given up after 30 s. The Quick Resume prime and the record of what runs are written as the new game starts, not at the pick, so a refused or abandoned switch leaves the old game's (CU-GROUP-PARITY-A-3). After the close, `runningEmulators` reads an empty `sys.thimsy.game.pid`, so the remap and sync write RetroArch's files as at the home.
- On Linux the RetroArch command's `pm path` and `settings get` captures (lines 3272-3284) are refused by ShellGate and give empty strings; the `--display` edit does nothing, and the wait after the start (up to 4 s) ends once `startedInFront` answers. They stay as they are so the Android code does not change.

### 3. thimsy-stage: `close keep` and the between-games state

- stage.sock verb `close keep` (peer checks as every verb): the save ladder of `close` (QUIT for RetroArch, else SIGTERM; SIGTERM 3 s later; `cgroup.kill` 3 s after), with `keepOverlay_` set. Refused (`error no game`) unless the game is `Running`.
- When the game is gone (`cgroupEmptied`, or `gameExited` with no cgroup) and `keepOverlay_` is set, `finish()` is not called. The core enters `GameState::Between`: holds dropped, `sys.thimsy.game.drawn` and `sys.thimsy.game.start_ms` cleared, the overlay and thimsy-rescue left running, `status` reads `state=between`, and the stage sends `between` on the launch channel. A 20 s between timer starts.
- In `Between`: an overlay exit is not respawned and ends the launch (`finish(kExitSwitchFailed)`, a new status 4); `close`, `close now` and the timer's end do the same. The session's `freeze sleep` and `thaw sleep` are answered as usual (there is no game to freeze).
- Launch channel, session to stage, `next`: the stage re-reads `launch.json` (`LaunchInfo`), takes its definition, kind, output and rotation (so plan item 20's per-app rotation works), refuses only a different `display` mode (`next-failed display`), sets `Starting`, writes `start_ms`, resets the ladder and `drawn_`, and sends `spawn` with new pipes, as at its start. From there the launch runs as any other.

### 4. thimsy-session and the Linux Launcher

- New request `<seq>:next` in the Launch module (`linux/src/thimsy-session/src/modules/Launch.cpp`), accepted only while the running launch's stage has said `between`. The session reads and checks `launch.json` exactly as Launches step 1 does (definition lookup, kind, port rule, safe mode), sends `next` to the stage, forks the game at the stage's `spawn` into the same `launch-<n>/game` cgroup (now empty) with its definition's groups and environment, writes `sys.thimsy.game.definition` and `sys.thimsy.game.pid`, and answers `<seq>:ok` after `spawned`. Otherwise it answers `<seq>:error:<why>` and sends the stage `close` (in `Between`, the launch ends).
- When a stage exits with status 4, step 7 runs as usual and the session also writes `writeNanoNotice(ctx, "launch_failed", "")` (`modules/Battery.h:91`); Nano's banner text gets the key ("The game did not start"). The launch-loop rules count it as one launch.
- A sleep asked while the stage is `Between`, before `next`, is taken at once: nothing plays, and the switch goes on after the wake. One asked after `next` waits until `spawned` or the launch's end (CU-GROUP-PARITY-A-1; first built to wait in both, which held a sleep for the overlay's own steps). A power-off closes the launch as today.
- `nanolinux::launcher::switchFromHandshake(why)` (`Launcher.{h,cpp}`): builds the request from the keys the worker committed (`requestFrom`, as `launchFromHandshake` does), runs `launch()` (`planFor`, the program and core checks), then `prepareRun`, and writes `launch.json` and the RetroArch append config as `handOff` does, but sends `next` instead of `launch` and waits up to 5 s for `sys.thimsy.session.done` with its seq. On any failure it sends stage.sock `close` (the launch ends; the home shows the notice) and returns false.

### 5. padd

`Router::followGame` keeps the launch's key (`stage <pid>`) and reads the profiles again once, when the next game's pid appears under the same stage (CU-PARITY-04-6), so the new game's hotkey profiles and its Custom Button Actions (`buttons_.readRules` with the new definition) are read.

### What is Linux-only

The seam's Linux file, `switchFromHandshake`, the stage's `close keep` and `Between`, the session's `next` and `launch_failed` notice, and padd's second read of the profiles. Everything in section 2 is shared; Android's behaviour comes from the firmware seam file, which holds the code it replaces, unchanged.

### Failure handling

| When | What fails | Result |
|---|---|---|
| Menu thread, before the worker | emulator missing, ROM gone, BIOS busy, disc gate | message over the game; the game stays (shared, as Android) |
| `closeForSwitch` | the stage refuses `close keep` | "did not start ... still running"; the game stays |
| The close | the game ignores QUIT and SIGTERM | `cgroup.kill`; then as below |
| After the close | `planFor` or a check fails, the session refuses `next`, the spawn fails, the overlay dies, 20 s pass | the launch ends; the home starts with the `launch_failed` banner |
| After the start | no first frame in 30 s, or the definition's `first_frame_timeout_s` when longer | `giveUp`: `close now`; the home with the banner. A port is left running and the menu goes (`overlay.md` 4.4 step 6) |

The old game is closed only by its normal save ladder, and every path after the close ends on the new game or on the home.

## Dependencies

- SYNC54 (#110 to #113) changes `NanoMenuOverlay.cpp` but keeps these functions (`wt-sync54`: `overlayLaunchCommand` at line 2865, `system(finalCmd)` at 3074); merge after it, or rebase.
- #111's "hotkeys before the first game" runs in the home's path; the overlay's `emuSettingsSyncLaunch` is the matching step here.
- Plan item 7 (Quick Resume), item 18 (Web browser, uses `start` for `overlayLaunchUrl`), item 19 (Keep Running in Background, changes `closeForSwitch` for a kept game), item 20 (Per-app Screen Orientation: `next` takes the new rotation).

## Risks

- The panel is dark from the old game's exit to the new game's first frame, as for every Linux launch from the home today. Android keeps the menu's fade up through the hand-off; matching that would need the overlay to take the card between games. Not done here; device check 6 measures the gap.
- The stage now runs two games in one launch. State that must not leak (ladder step, `drawn_`, RetroArch pipes, `sys.thimsy.overlay.path` and `.layout`, padd's profiles) is reset at `next`; the stage core tests pin each.
- RetroArch's save on QUIT depends on its auto save setting, as for Linux's power-off and Android's ESC.
- A 20 s between timer could end a slow settle on a slow card; the device checks time it.

## Testing

### Host

- `linux/src/thimsy-stage/tests/stage_core_test.cpp`: `CloseKeepRunsTheSaveLadderAndKeepsTheOverlay`, `BetweenClearsDrawnAndStartMs`, `NextReadsTheNewLaunchAndSpawns`, `NextTakesTheNewRotation`, `NextWithAnotherDisplayModeIsRefused`, `OverlayExitInBetweenEndsTheLaunchWithStatus4`, `BetweenTimerEndsTheLaunch`, `CloseKeepWithNoGameIsRefused`; `protocol_test.cpp` for `close keep`, `between` and `next`.
- `linux/src/thimsy-session/tests/launch_test.cpp`: `NextStartsTheNewGameInTheSameLaunch`, `NextBeforeBetweenIsRefused`, `NextWithARefusedDefinitionEndsTheLaunch`, `Status4StartsTheHomeWithTheLaunchFailedNotice`, the sleep's cases (in Between, and after `next`); `requests_test.cpp` for the verb.
- `nano/platform/linux/tests/launcher_test.cpp`: `switchFromHandshake` writes the same `launch.json` as `leaveQueued` for a RetroArch core, a standalone and an app pick, sends `next`, and sends stage `close` on a plan refusal.
- New `nano/platform/linux/tests/overlay_launch_test.cpp` (`tests/run.sh cxx`): `closeForSwitch` sends `close keep` and returns `Gone` on `state=between`, `Refused` on `error`, `Ended` when the stage exits; `giveUp` sends `close now`.
- `linux/src/thimsy-padd/tests/router_lease_test.cpp`: `ASwitchReadsTheProfilesOncePerGame`.
- `nano/platform/linux/tests/shellgate_test.cpp`: no `am start` or `cmd package` reaches the gate from the overlay worker's start on Linux.
- Headless scenario `nano/test/host/scenarios/overlay_launch_switch.jsonl` (from `overlay_quick_menu.jsonl`): over a game, pick from the XMB, Recently Played, search, and an app from Applications; expect the host seam's close then start events in that order, the remap and sync events between them, Recently Played updated, and no shell `am start`.

### Device (RG ARC-D / ARC-S)

1. Over a RetroArch game, Quick Menu, XMB, pick another RetroArch game: the first saves and quits, the second starts; no home in between.
2. The same from Recently Played and from a search hit; the new game is first in Recently Played; the search's return place works after it ends.
3. RetroArch to PPSSPP, then PPSSPP to an arcade game: the arcade remap applies.
4. Function + Start, Applications, pick PortMaster: it opens.
5. Pick a game whose emulator is missing: the message shows, and the running game resumes when the menu closes.
6. Time from the press to the new game's first frame (`sys.thimsy.game.drawn`), and the dark gap, on both devices.
7. With a test definition whose program is missing: the home starts with "The game did not start".
8. Power off during a switch: the device powers off; the next boot shows the home.
9. Pick the running game: it relaunches. Pick the running app from Applications: the menu closes onto it.

## Acceptance criteria

- [ ] `OverlayLaunch.h` and its firmware file hold Android's code unchanged; the Android build check is green after the patch regeneration.
- [ ] The shared sequence of `overlayLaunchGame`, `overlayLaunchPackage` and `overlayLaunchCommand` is unchanged apart from the seam calls and `overlaySwitchRefused`.
- [ ] thimsy-stage, thimsy-session and padd implement sections 3 to 5; `linux/docs/session.md` documents `next`, `between`, `close keep`, status 4 and the notice; `linux/src/thimsy-stage/README.md` the verb and the state.
- [ ] `docs/linux/overlay.md` (4.4, 9.1 and the O6 note at line 803) and DECISIONS record the design, replacing CU-OVERLAY-NANO-12's note.
- [ ] Host tests and the scenario pass in CI.
- [ ] Device checks 1 to 9 pass.

## Success criteria

- A Linux user goes from one game to another, or to an app, straight from the Quick Menu, in the same steps as on Android and without passing through the home.
- No pick ever leaves the user with no game and no home.

## Open questions

None open.

Settled (owner, 2026-12-20):
- Launch directly from the Quick Menu, matching Android's `overlayLaunchGame` sequence, not through the home.
- Picking the running game: same as Android. A game always relaunches (the note in `overlayLaunchCommand`, nano-144 patch line 68999); the running app resumes (`overlayLaunchPackage`, patch line 69170).
