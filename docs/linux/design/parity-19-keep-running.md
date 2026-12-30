# Linux: Keep Running in Background
> Part of the Linux parity plan of 2026-12-20 (plan item 19 of 21). Implemented on this branch (written, uncompiled here; CI compiles): DECISIONS.md KEEPRUN-1 to KEEPRUN-7, PARITY PA-290. Left: the items KEEPRUN-7 lists; device checks 1 to 10 (TEST-PLAN.md) not run.

> **Owner decisions, 2026-12-20.** Build Keep Running in Background (item 6). Round 2: on low-memory devices (MemTotal at or below Android's 1300000 kB cutoff) it does not exist, only one app runs at a time and going home closes the app; above the cutoff every parked app is frozen (Q5); the same package with another game closes the parked game with its normal save-and-quit, then launches (Q4); standalone emulators are listed in Applications, as on Android (Q6); if bringing a parked game back to the screen fails in the first device test, Keep Running is hidden right away, with no second hand-over method (Q7).

## Problem

On Android, an app's options offer Keep Running in Background (Off / On). With it on, leaving the app for the home (the Quick Menu's way home, Back held, Home) does not stop it: the home comes up, the app stays alive behind it, and starting it again brings it back where it was. Launching a different game or app leaves it running too. On Linux the row is shown (until plan item 6 hides it) and does nothing: every way home ends the launch, and the next start is cold.

Android (nano-144; the Nano parts are shared code, also on linux-next 6355ac24):

- **The option.** `addKeepAlive` (`nano/NanoMenuPS3Menu.cpp:13722-13736`) adds the row for an app (`:13897`, an Applications entry) and for a package launch row (`:13922`). It is not offered for RetroArch, nor for DraStic where the DS player is in the image (comment at `:13723-13726`). It writes `persist.gammaos.nano.background_pkgs` (`kBackgroundProp`, `:13541`; `backgroundSet`, `:13570`) through `NanoPkgList.h`. Android offers it on every device, whatever its memory.
- **Going home keeps it.** `overlayQuitToHome` (`nano/NanoMenuOverlay.cpp:1756`) skips the stop when `backgroundHas(pkg)` (`:1771`) and restarts the home over the live app (`:1850-1863`). PhoneWindowManager's `nanoStopAppToHome` and the 3 s hold's `nanoBackHoldKeeps` (patch `patches/thimsy/0001-thimsy.patch`, lines 276021 and 276915) read the same list; `nanoKeepAppAlive` (line 276176) never keeps RetroArch.
- **Launching something else.** `overlayCloseRunningApp` (`NanoMenuOverlay.cpp:2136`) sets `in.old.keepAlive` (`:2152`), and `nanolaunchguard::decide` (`nano/NanoLaunchGuard.h:80-111`) answers: `Resume` for the very session (`:87`); `LeaveRunning` for another package (`:105`); and `Nothing` for the same package with another game (`:104-105`, "The same package is started warm, not stopped"). In that last case Android sends the new intent to the running app with `am start`, and the app loads the new content itself; the old game is not closed by Nano.
- **It is not frozen.** Android's check (TODO.md:2227): "still running (`dumpsys activity`), Nano in front, no input reaches it, not frozen." The app stops itself through its lifecycle (onStop).
- **How it ends.** Close Game / Close App over it (OA-80, no exemption); the low-memory killer (lmkd); power-off. Turning the option off does not stop a running app.
- **Applications.** Android lists every installed app with a launcher icon, standalone emulators included (PPSSPP, Flycast, Mupen64Plus FZ), so a standalone emulator can be kept from its Applications entry.

Linux on linux-next 6355ac24:

- `Cap::KeepRunning`'s rule is `marker("keep-running")`, owner "KEEPRUN" (`nano/platform/linux/Capabilities.cpp:168`); nothing installs the marker and nothing asks the Cap (plan item 6 makes `addKeepAlive` and `backgroundHas` ask it). Nothing reads MemTotal.
- `NanoBackHold.h:74`: `keepRunning` is "never yet on Linux"; thimsy-padd's `Router::goHome` (`linux/src/thimsy-padd/src/core/Router.cpp:570-587`) never sets it.
- One launch at a time: home Nano writes `launch.json`, sends `<seq>:launch` and exits; the session runs the stage and the game, and starts Nano again when the launch ends (`linux/docs/session.md`, "Launches"). The game opens `/dev/dri/card0` and is DRM master.
- A program gets its content in argv at exec (`{file.path}`, `{file.content}` in `mods/emulators/*.json`); no shipped standalone has a command to load another game while running.
- `applicationsFor` (`nano/platform/linux/Emulators.cpp:436-447`) lists only `app` definitions, so PPSSPP, Flycast and ScummVM (`kind` `standalone`) are not in Applications.
- DECISIONS OA-83 *OQ-LEASES* (`docs/linux/DECISIONS.md:1535`): Keep Running gets DRM leases from the session, for that mode only, after a Phase 0 spike. The session already makes leases for Dual Screen.
- The ARC-S (1024 MB, `ram_mb` a guess) is at or below 1300000 kB; the ARC-D (2048 MB) is above it (`linux/board/rk3566/devices/anbernic-rg-arc-{d,s}.json:12`).

## Goal

On an ARC-D, an app or standalone emulator set to Keep Running in Background behaves as on Android: going home parks it, the home runs, starting it again resumes it where it was, launching another package leaves it parked, and it ends only by Close App, memory pressure, power-off or a launch of another game in the same package. On an ARC-S, Keep Running does not appear and everything works as today.

## Scope

- The low-memory gate: `Cap::KeepRunning` false at or below the cutoff.
- thimsy-stage: a `park` run-state reason on the cgroup freezer, the `park` and `unpark` verbs, stopping and restarting the overlay and rescue around a park.
- thimsy-session (Launch module): parked launches beside the active one, the display hand-back by lease, resuming a parked launch, close-then-launch for the same package, eviction under memory pressure, power-off and sleep with parked launches.
- libthimsy-plane: taking a new lease fd at resume (the Phase 0 re-target).
- Nano (Linux platform): the park call, standalone emulators in Applications, the marker.
- Shared code: the park hook in the keep branches; nothing that changes Android.
- Docs: `linux/docs/session.md`, `linux/src/thimsy-stage/README.md`, DECISIONS (KEEPRUN entries), PARITY (the low-memory difference), FEATURE-GAPS.

## Not in scope

- The Phase 0 lease spike itself (OQ-LEASES); its result is this item's first device test.
- A second hand-over method (the master hand-off on the game's own fd): Q7 rules it out.
- Kill All / Kill Background rows: nano-144 builds none.
- RetroArch: never kept (Android's rule, kept in shared code).
- Dual Screen and Dual-Stack apps; a kept launch under Dual Screen is a later follow-up.
- Quick Resume (plan item 7) and Quick Menu launches (plan item 4), except the interactions named below.

## Proposed fix

### 1. The low-memory gate

`Cap::KeepRunning`'s Linux rule becomes `marker("keep-running")` and `memAbove(kLowMemKb)`, the condition and the pure header `nano/NanoLowMem.h` (`kLowMemKb = 1300000`, Android's `LOW_MEM_KB`, `mods/15-update-apps.sh:42`) that plan item 18 adds; whichever item lands first adds them. MemTotal is read from `/proc/meminfo` at run time. At or below the cutoff the Cap is false, so `addKeepAlive` shows no row and `backgroundHas` answers false (plan item 6's checks): every way home closes the app as today, and a `background_pkgs` list restored from another device is ignored. The session also refuses `park` there (it reads MemTotal through the same header), so no path can leave two programs running. This is a deliberate difference from Android, which offers the row on every device; PARITY records it as the owner's low-memory rule.

### 2. Parking (stage)

- New reason `kReasonPark = 1u << 4` in `src/core/Protocol.h` and `RunState.h`. Like `sleep`, it is the cgroup freezer (`launch-<n>/game/cgroup.freeze`), and `thaw sleep` leaves it in place. The heartbeat watchdog never fires while it is set.
- New `stage.sock` verbs: `park` (from the overlay; answered `ok` once `cgroup.events` reads `frozen 1`, at most 500 ms, else `error frozen`) and, on the launch channel, `unpark` from the session (answered `unparked` / `unpark-failed <why>`).
- At `park` the stage also stops the overlay and `thimsy-rescue` (SIGTERM, SIGKILL after 1 s), so a parked launch holds no Nano process. At `unpark` it starts them again by its existing respawn rule. Then it sends `parked` on the launch channel.
- Every parked launch is frozen (Q5), apps included: Linux has no lifecycle signal like Android's onStop, and the freezer gives the same result for the user (no drawing, no sound, no input).

### 3. Who asks for a park (Nano)

- New `nanoplat::GamePause::park()` (seam `platform/seams/GamePause.h`): Linux sends `park` to the stage and returns true on `ok`; firmware returns false; the host records it.
- `overlayQuitToHome`'s keep branch (`NanoMenuOverlay.cpp:1850`): `if (gamePause.park()) { overlayHide(); return; }` before the Android restart, which stays for firmware.
- `overlayCloseRunningApp`'s `LeaveRunning` and the 3 s hold reach the same park. thimsy-padd sets `s.keepRunning` from `nanoPkgListHas("persist.gammaos.nano.background_pkgs", <package>)` (the shared `NanoPkgList.h`) and `Cap::KeepRunning`'s answer, with the package from a new session key `sys.thimsy.game.package` (launch.json's `package`).
- Android is unchanged: `park()` is false there.

### 4. The display (session, by lease)

- At the launch of a definition whose package is on the list, with `Cap::KeepRunning` true and `sys.thimsy.display.leases` not `0` (CU-RESTART-6), the Launch module takes master and gives the game a lease of the panel's connector, CRTC and planes, as the Dual Screen module does for the main screen (`kms::planLeases` with one screen), through the hook's `thimsy_plane_open_card` and RetroArch's patch 0005. Other launches stay as today.
- At `parked`: the session revokes the game's lease, drops master and closes the card, then starts Nano as at a launch's end. Nano opens the card and is master.
- At a resume (section 5): Nano exits as for a launch; the session takes master, makes a new lease, passes its fd to the stage with `unpark` (`SCM_RIGHTS`), and the stage hands it to the hook. The hook moves the game onto it (the Phase 0 re-target: the new fd at the old fd's number, the game's buffers imported again, its last mode and plane state committed once). Then the stage thaws. padd releases every held key into the game, as after a sleep's thaw.
- **The screen it comes back on (owner decision 2026-12-23).** A parked game has no unplug watch: a TV unplugged or plugged in meanwhile closes nothing. The resume's lease is of the screen the home is on, and `unpark <output> <rotation>` names it. On another screen than the game was started on, the hook gives the kernel that screen's CRTC, connector and preferred mode for the game's own, and shows each frame through its turned copy, fitted and turned (one GPU pass a frame, only there); the game goes on drawing for its first screen. The orders of events:
  - *Unplugged while parked:* it comes back on the panel. *Plugged in while parked, with the home on the TV:* it comes back on the TV and gets the unplug watch, so an unplug from then on is an unplug during a docked game (`overlay.md`, section 8).
  - *Unplugged in the 2 s before the park:* the park drops the countdown. If the park is refused, the game is still on the TV that went, and closes as before.
  - *The screen goes after the home left and before the lease:* the game stays parked and the home comes back. *Just after `unpark`:* the unplug watch closes it, with its save.
  - *Another TV on the same connector:* the game keeps its mode if that TV lists it; else its frames are fitted into the TV's preferred mode. A mode the game's own screen did not list either is kept (REFACTORING-421).
  - *The game cannot be shown there* (the hook gets no GL to copy its frames with, the screen takes no mode, or two stacked panels), *or shows nothing in 10 s of running time* (time paused, asleep or parked does not count): the stage closes it by its ladder, so it saves, and the home shows "The game did not start". Never a black screen.
- **If the re-target fails in the first device test** (device checks 1 and 2 below, on the ARC-D, with the programs the image ships), Keep Running is hidden right away: the marker is not installed (section 9), PARITY records the gap, and no other hand-over method is tried (Q7).

### 5. Starting it again (Nano Launcher, session)

- The session publishes `sys.thimsy.launch.parked` (`<n>:<package>` entries, oldest first) and `/run/thimsy/parked.json` (per entry: `n`, `definition`, `package`, `rom`, `parked_at`, and `closing` while its ladder runs).
- `Launcher::startAndLeave` (`nano/platform/linux/Launcher.cpp`) writes launch.json and sends `<seq>:launch`, as for any start. The session compares it with its parked launches (`keeprule::parkedChoice`; CU-GROUP-PARITY-B-2): the same package and the same `rom` (or no ROM: an app or a standalone started from Applications) resumes. This is Android's `Resume` and warm start.
- **Same package, another game (Q4).** Android answers `Nothing` and hands the new intent to the running app (`NanoLaunchGuard.h:80-111`, `:104-105`). Linux cannot: the program took its content in argv and has no way to take another while running. So the session thaws the parked launch and closes it with its definition's normal ladder (`close.step`, QUIT or SIGTERM with its `grace_ms`, so the game saves as it does at any quit), waits for it to end (the ladder's own limit), then starts the new launch. This is not OA-80's Close App, which closes at once without a save. The shared `decide` is unchanged; the session decides by its own list. A page for a parked browser (Internet Search, Default Browser) replaces it too: it takes a page only when it starts, and it opens its tabs again. *(Since CU-SEEDLESS-LINUX-9 the Launcher asks for the close first, `launch:close:<n>`, writes the new game's settings once the program has ended, then asks for the launch: the running program would write its own over them, and the new one reads them at its start. It reads the parked list for that alone, by the session's own rule (CU-BATCH-NEXT1-1); what a launch means for a parked copy is decided by the session at the request.)*
- Another package: `LeaveRunning`. The session allows any number of parked launches beside one active launch.
- With item 4 (launch from the Quick Menu over a game): over an app that is kept its hand-off is `next:park`, and the session parks the running launch instead of closing it (KEEPRUN-8); the same package with another game stays a switch in one stage.

### 6. Memory (ARC-D, 2 GB)

Android has no count limit; lmkd kills background processes under memory pressure. Linux does the same above the cutoff:

- At park the session writes 900 to `oom_score_adj` of each process in `launch-<n>/game` (Android's lowest cached-app adj), and the previous value back at unpark.
- The session registers a PSI trigger on `/proc/pressure/memory` and evicts the oldest parked launch (`cgroup.kill`, which a frozen cgroup obeys) when it fires, one per second at most. Thresholds: AOSP lmkd's defaults (partial stall 200 ms, complete stall 700 ms, in a 1 s window) *(guess: measured in device check 6)*. Without `CONFIG_PSI`, MemAvailable is polled once a second.
- With Virtual Memory on, the session writes the game's usage to `memory.reclaim` at park where the kernel has it *(a Linux-only tuning; on by default only if check 6 shows it helps)*. GPU buffers are not swappable and stay resident.
- An evicted launch is ended like any launch whose game exits, except that Nano is not started again. The next start is cold, as on Android.

### 7. Power-off and sleep

- **Power-off, reboot, the 7 s hold** (`Session::power`): the active launch's ladder runs as today; each parked launch's stage gets `close`, which thaws it and runs the same ladder, all in parallel, so the total stays the longest ladder's (6 s by default, a definition's `close.grace_ms` and 3 s otherwise) plus the kill. With the home in front the parked ones close the same way, and the shutdown waits for the last of them, not only for the game in front (CU-BATCH-NEXT1-3).
- **Sleep:** the session freezes and thaws only the active launch. Parked launches stay frozen through a sleep and a wake.

### 8. Standalone emulators in Applications (Q6)

`applicationsFor` also lists `standalone` definitions that have a launch entry able to start without content: a new optional `launch.linux` entry with `"id": "app"` whose argv has no `{file.*}` item (PPSSPP: `["/usr/bin/ppsspp", "--fullscreen"]`; Flycast and ScummVM likewise). The entry's key is the definition's first package (`org.ppsspp.ppsspp`, `com.flycast.emulator`, `org.scummvm.scummvm`), the same key `background_pkgs` holds on Android, so the Keep Running row on that entry and on the emulator's game launch rows (`:13922`) agree. Mupen64Plus is left out: the standalone has no screen of its own without a ROM *(guess: check that it exits; Android's Mupen64Plus FZ has a UI)*. `addKeepAlive` still never offers RetroArch.

### 9. Turning it on

thimsy-session's package installs `/usr/share/thimsy/features/keep-running` only with the build option `BR2_PACKAGE_THIMSY_SESSION_KEEPRUN`, off by default. It is turned on in the change that records device checks 1 and 2 passing on the ARC-D. If they fail, the option stays off and the row stays hidden (section 4). With the marker, the low-memory condition still hides the row on an ARC-S. Without leases at run time (`sys.thimsy.display.leases` is `0`; empty means not tried yet, and the launch tries, CU-RESTART-6) a kept launch is not leased and going home ends it; the log says why.

## Dependencies

- OQ-LEASES Phase 0 spike (re-target); DUAL-2 shares the re-target code.
- Plan item 6 (Hide rows that have no Linux backend): the Cap checks this item turns on.
- Plan item 18 (Web browser): `nano/NanoLowMem.h` and `memAbove`.
- Plan item 4 (Launch from the Quick Menu over a game): the `next:park` hand-off (KEEPRUN-8).
- Plan item 7 (Quick Resume): no change, checked together.
- Open PRs: #109 and #110-#113 (SYNC54) touch `NanoMenuOverlay.cpp`; rebase after them.

## Risks

- **The re-target may fail** for some programs; Q7 then hides the feature for everyone rather than per program.
- **Memory on the ARC-D (2 GB).** A frozen game's GPU memory stays resident; two parked GL games plus a heavy active one may reach eviction often, losing the parked state. Device check 6 measures it.
- A frozen program holding a dmix stream or evdev fds: dmix must keep mixing the home's sound (check 9); the evdev backlog is flushed by padd's release.
- Close-then-launch for the same package depends on each standalone saving at its ladder's quit; one that does not loses progress since its last own save, as at power-off.

## Testing

### Host

- `nano/platform/linux/tests/capabilities_test.cpp`: `KeepRunning` needs the marker and a fake meminfo above 1300000 kB; false at exactly 1300000.
- `linux/src/thimsy-stage/tests/run_state_test.cpp`: `park` freezes, `thaw sleep` keeps it, `unpark` thaws; the watchdog is silent while parked. `protocol_test.cpp`: the new verbs. `stage_core_test.cpp`: park stops the overlay and rescue; unpark restarts them; the unplug watch around a park, and the move to another screen (shown, refused, no answer).
- `linux/src/thimsy-session/tests/launch_test.cpp`: a park starts Nano and keeps the cgroups; `park` refused with a low-memory meminfo; a launch of a parked package re-leases and unparks it, or, for other content or a page, thaws it, runs the ladder to the end, then launches; a second launch beside a parked one; eviction picks the oldest; power closes every parked launch in parallel; sleep touches only the active one.
- `nano/platform/linux/tests/launcher_test.cpp`: the same request with a launch parked; a browser's page in launch.json. `emulators_test.cpp`: PPSSPP, Flycast and ScummVM listed with their packages; Mupen64Plus not. `gamepause_test.cpp`: `park()`.
- `nano/test/unit/NanoLaunchGuard_test.cpp` unchanged; a `keepRunning` case in thimsy-padd's `tests/router_lease_test.cpp`.
- `libthimsy-plane` `make check-shell`: the re-target against the fake libdrm, on the same screen and on another (`retarget_moved*`, `retarget_other_tv`).
- `linux/tests/test_emulator_defs.py`: the `app` entry has no `{file.*}` item.
- All through `tests/run.sh cxx` and `tests/run.sh linux`.

### Device (RG ARC-D / ARC-S)

1. ARC-D, PortMaster's GUI with Keep Running On: Quick Menu > Home. The home shows; `cgroup.events` reads `frozen 1`.
2. Start it again from Applications: it is where it was, with sound and input, within 2 s. Repeat with PPSSPP and a game. (Checks 1 and 2 are the first device test of Q7.)
3. Park PPSSPP with game A, start game B in PPSSPP: A closes through its ladder (its save is on disk), then B starts.
4. Park an app, start a RetroArch game, play, quit: the app is still parked; resume it.
5. Back held 3 s over the kept app: home, app parked. Close App over a resumed kept app: it ends at once.
6. ARC-D: park two apps, start a heavy PSP game; record PSI and whether the oldest is evicted before the home stalls.
7. Power off with one active and one parked launch: both close within 8 s.
8. Sleep and wake with a parked app: it stays frozen.
9. The home's menu sounds play while an app with sound is parked.
10. ARC-S: no Keep Running row in any app's options; Quick Menu > Home closes the app.
11. Park a game on the TV, unplug it, start the game again: it is on the panel, upright, with the Quick Menu over it. Then the other way round, and unplug the TV while it plays: it saves and closes.

## Acceptance criteria

- [ ] `Cap::KeepRunning` is the marker and `memAbove(1300000)`; the session refuses `park` at or below the cutoff.
- [ ] The stage's `park` reason, verbs and messages are in `Protocol.h`, `RunState.h` and the README, with tests.
- [ ] The session keeps parked launches, leases only kept launches, re-leases at resume, replaces a parked launch of the same package by its ladder, evicts under pressure, and handles power and sleep as described; `session.md` updated.
- [ ] `GamePause::park()` exists on all three platforms; Android's paths are unchanged.
- [ ] Applications lists standalone definitions with an `app` entry.
- [ ] The marker ships only with the build option, turned on only with device checks 1 and 2 recorded as passing.
- [ ] `tests/run.sh cxx` and `tests/run.sh linux` pass; device checks 1-11 recorded in TODO.md.

## Success criteria

On an ARC-D, a user sets Keep Running on an app or emulator, goes home, plays another game, and comes back to the app exactly where it was, as on Android. Memory pressure ends a parked app rather than stalling the home. On an ARC-S, nothing changes: one app at a time, and going home closes it.

## Open questions

None. Q4 to Q7 and the low-memory rule are answered (Round 2).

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
_Generated by [Claude Code](https://claude.ai/code)_