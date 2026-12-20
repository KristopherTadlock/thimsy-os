# Linux: Quick Resume for RetroArch games
> Design only. Part of the Linux parity plan of 2026-12-20 (plan item 7 of 16). No code in this PR yet.

## Problem

On Android, with Quick Resume on (the default), powering off or restarting during a game saves it, and the next boot goes straight back into that game where it was. On Linux the Quick Resume rows show, but nothing saves a state at power-off and nothing brings the game back at boot. Plan item 6 hides the rows (and stops a stray relaunch, see below) until this item lands.

Android (nano-144, shared code that is also on linux-next):

- **Arm at launch.** Each RetroArch launch writes `persist.gammaos.nano.qr_rom` (and `/data/system/nano_qr_rom.txt`), `qr_core` and `qr_prepared=1` when `mQuickResumeEnabled` (`nano/NanoMenuXmb.cpp:4700-4703`; the overlay's launch at `NanoMenuOverlay.cpp:3335-3340`; `setQrRomPath` in `NanoMenuUtils.h:155`).
- **Disarm at a normal exit.** RootWindowContainer (Android framework) clears `qr_prepared` when the game exits, unless `sys.gammaos.nano.shutting_down` is set (the comment in `prepareShutdown`, `NanoMenuSystem.cpp:772-774`, explains it).
- **Save at power-off.** `prepareShutdown` (`NanoMenuSystem.cpp:740`) lets a held game run, sends RetroArch an Esc so it saves and quits (its auto save), and re-arms `qr_prepared`. `overlaypause::Action::PowerWithQuickResume` (`NanoOverlayPause.h:218`) is the shared rule that the game must run for that save.
- **Resume at boot.** The home's threadLoop (`NanoMenu.cpp:3211-4030`, guard at `:3220`) finds the cached core and ROM in `/data/system/nano_cache` and runs the core inside Nano with `LibretroRunner`, from `<rom>.state.auto`, as a playable preview while Android finishes booting, then hands off to RetroArch (`:3439-3870`). Without the cache it shows a "Quick Resuming..." splash, waits for Android's storage (`isQrRomStorageReady`, `isRaConfigVolumeReady`, up to 1800 frames) and launches RetroArch with the ROM and core (`:3879-4021`).

Linux on linux-next 6355ac24:

- `LibretroRunner.cpp` is firmware-only (`tools/nano-tree/include_census.py:108`).
- thimsy-stage has no record or relaunch verb (`linux/src/thimsy-stage/src/core/Protocol.h:10-24`).
- `Cap::QuickResume`'s rule is `marker("quick-resume")`, owner "STAGE-2: thimsy-stage's record and relaunch" (`nano/platform/linux/Capabilities.cpp:166`); nothing installs the marker and nothing reads the Cap.
- Nothing on Linux clears `qr_prepared` at a normal exit, so the shared boot path can run after every RetroArch game and relaunch it after a 30 s splash (`isPrimaryStorageReady` checks `/storage/emulated/0/Android`, `NanoMenuUtils.h:250`). Plan item 6 stops this by gating `mQuickResumeEnabled` on the Cap; this item must not bring it back.
- FEATURE-GAPS Q-10: "Later" (OA-66 A75), with "RetroArch auto save and auto load" named as the Linux way (PLAN 5.2; DECISIONS CU-W40-D1-4).

What Linux already has that this design uses:

- The session closes the game before every power-off and reboot (`Session::power`, `linux/src/thimsy-session/src/Session.cpp:1614`), through the stage's ladder (`linux/src/thimsy-stage/src/core/Ladder.h`): QUIT on RetroArch's stdin, 3 s later SIGTERM, 3 s later `cgroup.kill`. The 7 s power hold goes the same way.
- Nano writes RetroArch's per-launch append config (`retroarchAppend`, `nano/platform/linux/Launcher.cpp:1086-1110`), read after `--config`.
- RetroArch's save states stay where RetroArch puts them, beside the ROM by default (LIBRARY-FORMAT.md 4.17; `linux/tests/test_card_contract.py:488` names `ROMs/snes/Game.state.auto`).

## Goal

With Quick Resume on, a RetroArch game running at a power-off or reboot is saved, and the next boot starts that game from the saved point. Standalone emulators and ports are not resumed (as on Android, where only RetroArch and drastic-nano are).

## Scope

- RetroArch games only: auto save at the graceful close, auto load at the resume launch.
- thimsy-stage: report how a close ended.
- thimsy-session: disarm at a normal exit or a close that did not save.
- Nano: a Linux branch of the shared boot resume (no in-process preview), a one-shot resume flag for the Launcher, and the marker that turns the Cap on.
- Docs.

## Not in scope

- An in-process preview at boot (LibretroRunner on Linux). See "Android's boot preview" below.
- Standalone emulators (PPSSPP, Flycast, Mupen64Plus, DraStic), ports and apps.
- Hiding the rows (plan item 6).
- A timed sleep-to-off: Linux has none today (no such timer in `Session.cpp` or `core/SleepPlan.h`). If one is added later through `Session::power`, it is covered.

## Proposed fix

**Arm (unchanged shared code).** The XMB and overlay launch sites already arm, gated by `mQuickResumeEnabled`, which item 6 makes `quick_resume && has(Cap::QuickResume)`.

**Save at the close.**

1. Launcher (`nano/platform/linux/Launcher.cpp`, `retroarchAppend`): when `mQuickResumeEnabled` is passed in as a plan field (`LaunchPlan::quickResume`), add `savestate_auto_save = "true"`. RetroArch then writes `<content>.state.auto` when it quits on the stage's QUIT. Normal quits write it too; that is harmless, since auto load is only turned on for a resume launch (below).
2. Power-off from the Quick Menu over a game already goes through `prepareShutdown`, which lets the held game run and re-arms. On Linux its Esc writes (`overlay_esc`, `drop_input`) are store-only; the session's ladder sends the QUIT that matters. No change.

**Record how the close ended.**

3. thimsy-stage: when the ladder finishes after a `close` from the session, send one new packet on the launch channel before the stage exits: `closed graceful` (the game ended in the Graceful step), `closed term` or `closed killed`. Add it to `core/Protocol.h`'s channel list and parser, and to `linux/src/thimsy-stage/README.md`.
4. thimsy-session, `modules/Launch.cpp`: keep the last `closed` word. In `LaunchModule::finishLaunch` (`:1134`), before `ctx.launchEnded()`:
   - no shutdown under way (`sys.thimsy.shutdown_started` not "1"): write `persist.gammaos.nano.qr_prepared=0` (Android's RootWindowContainer rule);
   - a shutdown under way and the close was not `closed graceful`: write `qr_prepared=0` too, so no older state is resumed;
   - otherwise leave it armed and write `persist.thimsy.qr.closed=graceful`, the record that this arm's state was saved.
   Nano's Launcher clears `persist.thimsy.qr.closed` at every launch, so the record always belongs to the last game.
   The session already writes Nano's persist keys (`persist.gammaos.nano.volume`, `brightness`), and `finishShutdown` flushes the store before `sync`. Document the key in `linux/docs/session.md`.

**Resume at boot.**

5. Add two answers to `nanoplat::Boot` (`nano/NanoPlatform.h`; firmware `platform/firmware/Boot.cpp`, Linux `platform/linux/Boot.cpp`, host fake):
   - `bool quickResumePreview()`: firmware true, Linux false.
   - `bool quickResumeAllowed()`: firmware true; Linux true only when `persist.thimsy.qr.closed` is `graceful` (a 12 s forced power-off never writes it, so no older state is resumed).
   - `bool quickResumeReady(const std::string& rom, bool* gone)`: firmware returns `isQrRomStorageReady() && isRaConfigVolumeReady()` (today's gates, moved, so Android is unchanged); Linux returns true once `sys.boot_completed` is set and the drives have settled (the test `nanoseam::romSeedReady` uses, `platform/linux/EmulatorPaths.cpp:213-217`, `drivesSettled`), and sets `*gone` when the drives have settled and the ROM file is not there.
6. In the shared boot resume (`NanoMenu.cpp:3264` onwards): when `!quickResumeAllowed()`, clear `qr_prepared` and stay at the home. When `!quickResumePreview()`, skip the `/data/system/nano_cache` lookup and the `LibretroRunner` block, and go to the fallback splash. The fallback's wait (`:3955`) asks `quickResumeReady` instead of the two Android gates, with a 10 s cap on Linux instead of 1800 frames. If `*gone`, clear `qr_prepared`, show a toast ("The game's drive isn't there. Quick Resume was skipped."), and stay at the home.
7. One-shot resume flag: just before the handoff (`:4015-4020`), the Linux branch writes `sys.thimsy.launch.resume=1`. The Launcher reads it when it builds the plan, clears it, and adds `savestate_auto_load = "true"` to that launch's append config. `handoff_fired` is not reused for this: it stays "1" for the whole boot, which would make every later launch auto-load.
8. Splash: keep the fallback's "Quick Resuming..." text and game name. On Linux it is up only until the drives settle.

**Turn the Cap on.**

9. `linux/package/retroarch/retroarch.mk` installs `/usr/share/thimsy/features/quick-resume` with RetroArch, so an image without RetroArch never shows the rows. `Capabilities.cpp:166`'s owner text: "QUICK-RESUME: RetroArch's auto save and load; the stage reports the close, the session disarms". Update `docs/linux/IMPLEMENTATION.md` B.9.

**Docs.** FEATURE-GAPS Q-10 to Done (RetroArch only), PARITY (the Quick Resume row "Matches, RetroArch only; no boot preview"), DECISIONS entries (CU-QUICK-RESUME-1 to 5: auto save and load, the `closed` packet, the disarm rule, no preview, the one-shot flag), and the Game Settings row's description is already right.

**Android's boot preview, and why Linux does not need it.** On Android the preview runs the game inside Nano because the framework takes a long time to be ready for RetroArch after Nano's first frame; it gives the user the game during that wait, with Back held 3 s to cancel. On Linux, RetroArch can start as soon as the drive with the ROM is mounted, which rcD's D10cards scan does shortly after Nano's first frame (`platform/linux/EmulatorPaths.cpp:206-212`). The short splash covers that. Porting LibretroRunner would add a second libretro host to the image for a wait Linux does not have.

## Dependencies

- Plan item 6 (Hide rows that have no Linux backend) must land first: it gates `mQuickResumeEnabled` on the Cap and stops the stray relaunch.
- Plan item 5 (Power-hold menu) changes what a 1.5 s hold does over a game and makes the overlay let the game run when a shutdown starts; without that release, a game paused by the power-hold menu could not take QUIT and would not save. Land item 5 first, or with this.
- Plan item 3 (the v1 emulator set) decides which RetroArch cores ship; this item works for any.
- Open PRs: the SYNC54 stack (#110-#113) touches `Launcher.cpp`'s neighbours and `NanoMenu.cpp` (+30 lines); rebase.

## Risks

- **`prepareShutdown`'s Esc wait.** It waits up to 5 s for RetroArch to quit on an Esc sent through `sys.gammaos.nano.overlay_esc` (`NanoMenuSystem.cpp:787-795`), which nothing on Linux delivers. If `isRetroArchRunning()` sees the game on Linux, Power Off from the Quick Menu waits those 5 s before the session's QUIT. It does not break the save; check it on the device (check 1) and, if it shows, skip the wait where the platform closes the game itself.
- **A core that cannot save states** (some cores do not support serialisation): RetroArch writes no `.state.auto`, and the auto load at resume finds none, so the game starts from the beginning. Same as Android.
- **QUIT not taken within 3 s** (a slow state write for a large core): the ladder moves to SIGTERM; the session sees `closed term` and disarms, so the next boot goes to the home, never to an older state. The grace stays 3 s; measure the state write time for the heaviest shipped cores on the ARC.
- **The 12 s forced power-off** skips the close; `qr_prepared` stays as armed at launch and the stage's `closed` packet never arrives. The `persist.thimsy.qr.closed` record (steps 4 to 6) is then absent, so the next boot goes to the home.
- **The user turned RetroArch's content-dir keys off**: states then live in `emulator_config/retroarch/states/`; auto save and auto load both follow RetroArch's own setting, so they still agree.
- **Two auto states for the same ROM name in two folders** (LIBRARY-FORMAT 4.17's same-name case): beside each ROM, so separate.

## Testing

### Host

- `linux/src/thimsy-stage/tests/protocol_test.cpp` and `stage_core_test.cpp` (`make -C linux/src/thimsy-stage check`): the `closed` packet's format; a close that ends in Graceful, Term and Killed sends `closed graceful`, `closed term`, `closed killed`; `close now` sends none.
- `linux/src/thimsy-stage/tests/e2e/test_e2e.py`: with the fake session, a fake RetroArch that exits on QUIT gives `closed graceful`.
- `linux/src/thimsy-session/tests/launch_test.cpp` and a `tests/e2e/launch*_e2e.py` case: a game ending with no shutdown writes `qr_prepared=0`; a power-off with `closed graceful` leaves it and writes `persist.thimsy.qr.closed=graceful`; with `closed term` it writes `qr_prepared=0`.
- `nano/platform/linux/tests/launcher_test.cpp`: `retroarchAppend` has `savestate_auto_save = "true"` only with `quickResume`; `savestate_auto_load = "true"` only when `sys.thimsy.launch.resume` was 1, and the key is cleared after.
- `nano/platform/linux/tests/boot_test.cpp`: `quickResumePreview` false; `quickResumeAllowed` follows `persist.thimsy.qr.closed`; `quickResumeReady` false before `sys.boot_completed`, true after with drives settled, `gone` with a missing ROM.
- `nano/test/host/headless/tests/fake_boot_test.cpp` plus a scenario (`nano/test/host/scenarios/quick_resume_linux.jsonl`): armed with `closed=graceful` and the ROM present, the home starts and commits a launch of that ROM and core with the resume flag; ROM missing, it stays home and clears the prime; not armed, nothing.
- `tools/nano-tree/tests/test_registries.py`: the Cap rule text and B.9 agree.

### Device (RG ARC-D / ARC-S)

1. Quick Resume on. Start a SNES game in RetroArch, play past the title, Quick Menu > Power > Power Off. Power on: the game comes back at that point within a few seconds of the home's first frame.
2. Same with Restart.
3. Same with a 7 s power hold during play (the power-hold menu rises at 1.5 s, then the shutdown).
4. Start a game, quit it from RetroArch's menu, power off from the home, power on: the home, no resume.
5. Quick Resume off (Game Settings): power off during a game; next boot: the home.
6. Start a game from a microSD card, power off during play, take the card out, power on: the home, with the "drive isn't there" toast; put the card back and launch: no auto load (a normal start).
7. A standalone emulator game (PPSSPP) at power-off: next boot, the home.
8. After a resumed boot, quit the game normally, then power off and on: the home.
9. Hold power 12 s during a game (forced): next boot, the home.

## Acceptance criteria

- [ ] The `quick-resume` marker is installed by the RetroArch package; `Cap::QuickResume` is true on an image with RetroArch.
- [ ] The stage sends `closed graceful|term|killed`; tests cover all three and `close now`.
- [ ] The session disarms at a normal exit and at a non-graceful shutdown close, and records a graceful one.
- [ ] `retroarchAppend` sets auto save with Quick Resume and auto load only for the one resume launch.
- [ ] The shared boot resume takes the Linux branch through `nanoplat::Boot`; the firmware's answers keep Android's path byte-for-byte in behaviour (its gates moved, not changed).
- [ ] `tests/run.sh cxx` and `tests/run.sh nano` pass.
- [ ] Device checks 1 to 9 pass on an ARC-D and an ARC-S.
- [ ] FEATURE-GAPS Q-10, PARITY, DECISIONS, session.md and the stage README are updated.

## Success criteria

- A player who powers off in the middle of a RetroArch game is back in it at the next boot, as on Android.
- No boot ever resumes an older state than the one the player left, and a normal quit always returns to the home.

## Open questions

1. **Build now, or keep the rows hidden until later.** Options: build now, after item 6; keep hidden (item 6) and leave Q-10 "Later" (OA-66 A75). Default: build after item 6. Recommendation: build after item 6; the backend is small because it rides on RetroArch's own auto save and the stage's existing QUIT.
2. **Resume after a close that did not save.** Options: never resume (this doc: boot to the home); resume the last `.state.auto` there is, which may be older. Default: never. Recommendation: never; an older point than the player left reads as lost progress.
3. **A boot preview on Linux.** Options: none (this doc); port LibretroRunner later. Default: none. Recommendation: none, since Linux has no long wait to fill.
