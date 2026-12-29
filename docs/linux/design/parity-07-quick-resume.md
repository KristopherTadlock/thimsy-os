# Linux: Quick Resume for RetroArch games
> Implemented in this PR. Part of the Linux parity plan of 2026-12-20 (plan item 7 of 20). What was built, with the review's fixes, is in `docs/linux/DECISIONS.md` CU-QUICK-RESUME-1 to 6. **Changed on 2026-12-23 (CU-AUTOSAVE-OFF-1 to 6):** RetroArch's Auto Save State is no longer turned on for Quick Resume. A power off asks for the state (`close save`), the stage reports `closed <step> saved`, and the record is `persist.thimsy.qr.closed=saved`. Steps 2, 4, 5 and 6 below describe the first version.

## Problem

On Android, with Quick Resume on (the default), powering off or restarting during a game saves it, and the next boot goes straight back into that game where it was. On Linux the Quick Resume rows show, but nothing saves a state at power-off and nothing brings the game back at boot. Worse, the shared boot resume can relaunch the last RetroArch game every time the home starts (below). This item builds Quick Resume in one go and fixes that relaunch with it.

Android (nano-144, shared code that is also on linux-next):

- **Arm at launch.** Each RetroArch launch writes `persist.gammaos.nano.qr_rom` (and `/data/system/nano_qr_rom.txt`), `qr_core` and `qr_prepared=1` when `mQuickResumeEnabled` (`nano/NanoMenuXmb.cpp:4700-4703`; the overlay's launch at `NanoMenuOverlay.cpp:3335-3340`; `setQrRomPath` in `NanoMenuUtils.h:155`).
- **Disarm at a normal exit.** RootWindowContainer (Android framework) clears `qr_prepared` when the game exits, unless `sys.gammaos.nano.shutting_down` is set (the comment in `prepareShutdown`, `NanoMenuSystem.cpp:772-774`; the patch's launch-failure branch does the same, `wt-android` `patches/thimsy/0001-thimsy.patch:282429-282433`).
- **Save at power-off.** `prepareShutdown` (`NanoMenuSystem.cpp:740`) lets a held game run, sends RetroArch an Esc so it saves and quits (its auto save), and re-arms `qr_prepared`. `overlaypause::Action::PowerWithQuickResume` (`NanoOverlayPause.h:218`) is the shared rule that the game must run for that save. The 7 s power hold goes through ShutdownThread, which closes the game first and prepares Quick Resume (`wt-android` `HOTKEYS.md:295`).
- **Auto save and load are RetroArch's own settings.** nano-144 removed the framework's write of `savestate_auto_save` and `savestate_auto_load` into a missing `retroarch.cfg` (`patches/thimsy/0001-thimsy.patch:282393-282412`), so Android relies on RetroArch's config having them on (the owner's does, `OWNER_DECISIONS_45.md:233`).
- **Resume at boot.** The home's threadLoop (`NanoMenu.cpp:3211-4030`, guard at `:3220`) finds the cached core and ROM in `/data/system/nano_cache` and runs the core inside Nano with `LibretroRunner` as a playable preview, then hands off to RetroArch (`:3439-3870`). Without the cache it shows a "Quick Resuming..." splash and waits for boot and the ROM's storage (`isQrRomStorageReady`, `isRaConfigVolumeReady`) for at most 1800 frames, about 30 s (`:3944-3960`), then launches RetroArch with the ROM and core whether or not the storage came (`:4000-4021`). It shows no message when the ROM's card is missing.

Linux on linux-next 6355ac24:

- `LibretroRunner.cpp` is firmware-only (`tools/nano-tree/include_census.py:108`).
- thimsy-stage has no record or relaunch verb (`linux/src/thimsy-stage/src/core/Protocol.h:10-24`).
- `Cap::QuickResume`'s rule is `marker("quick-resume")`, owner "STAGE-2: thimsy-stage's record and relaunch" (`nano/platform/linux/Capabilities.cpp:166`); nothing installs the marker, and nothing reads the Cap (plan item 6 makes the rows read it).
- FEATURE-GAPS Q-10: "Later" (OA-66 A75), with "RetroArch auto save and auto load" named as the Linux way (PLAN 5.2; DECISIONS CU-W40-D1-4).

**The stale relaunch (found while designing item 6, moved here).** The review and Q-10 call Quick Resume "unreachable (LibretroRunner stubbed)". Only the in-process preview is unreachable:

- Every RetroArch launch from the XMB primes it when `mQuickResumeEnabled` (default true, `NanoMenu.cpp:240-241`; prefs.json default "1"): `NanoMenuXmb.cpp:4700-4703` writes `qr_rom`, `qr_core` and `qr_prepared=1`. The overlay's launch does the same (`NanoMenuOverlay.cpp:3335-3340`).
- Nothing on Linux clears `qr_prepared` at a normal exit (grep `qr_prepared` under `linux/` and `nano/platform/linux/`: no hit), since RootWindowContainer's rule has no Linux counterpart.
- The home's threadLoop runs the boot resume at every start (`NanoMenu.cpp:3220`, `mQuickResumeEnabled && !mOverlayMode`), and on Linux the home starts again after every launch. `handoff_fired` is set only by the resume handoffs themselves (`NanoMenu.cpp:3064-3075`, `:4007-4016`).
- The native preview needs files in `/data/system/nano_cache`, which Linux never fills, so it is skipped and the fallback runs (`:3879`): a "Quick Resuming..." splash for up to 1800 frames while it waits on `isQrRomStorageReady()`, whose first gate is Android's `/storage/emulated/0/Android` (`NanoMenuUtils.h:235-254`), then `commitLaunch(rom, core)` and `do_launch`.

So after a RetroArch game ends normally, the home may show "Quick Resuming..." for about 30 s and start the same game again. Found by reading, not run on a device (builds are paused, OA-36).

What Linux already has that this design uses:

- The session closes the game before every power-off and reboot (`Session::power`, `linux/src/thimsy-session/src/Session.cpp:1614`), through the stage's ladder (`linux/src/thimsy-stage/src/core/Ladder.h`): QUIT on RetroArch's stdin, 3 s later SIGTERM, 3 s later `cgroup.kill`. The 7 s power hold goes the same way.
- Nano writes RetroArch's per-launch append config (`retroarchAppend`, `nano/platform/linux/Launcher.cpp:1086-1110`), read after `--config`.
- RetroArch's save states stay where RetroArch puts them, beside the ROM by default (LIBRARY-FORMAT.md 4.17; `linux/tests/test_card_contract.py:488` names `ROMs/snes/Game.state.auto`).

## Goal

With Quick Resume on, a RetroArch game running at a power-off or reboot is saved, and the next boot starts that game from the saved point, as on Android. A normal quit always returns to the home, and no boot ever resumes an older state than the one the player left. Standalone emulators and ports are not resumed (Android resumes only RetroArch too).

## Scope

- RetroArch games only: auto save at the graceful close, auto load at the resume launch.
- thimsy-stage: report how a close ended.
- thimsy-session: disarm at a normal exit (Android's RootWindowContainer rule) or at a close that did not save.
- Nano: the Cap gate on `mQuickResumeEnabled`, a Linux branch of the shared boot resume (no in-process preview), a one-shot resume flag for the Launcher, and the marker that turns the Cap on.
- The stale relaunch above.
- Docs.

## Not in scope

- An in-process preview at boot (LibretroRunner on Linux): the owner chose none.
- Standalone emulators (PPSSPP, Flycast, Mupen64Plus), ports and apps.
- The rows' visibility: plan item 6 makes them follow `Cap::QuickResume`; this item installs the marker.
- A timed sleep-to-off: Linux has none today (no such timer in `Session.cpp` or `core/SleepPlan.h`). If one is added later through `Session::power`, it is covered.

## Proposed fix

**Gate on the Cap (the stale relaunch, part 1).**

1. `NanoMenu.cpp:240` and `:1548`: `mQuickResumeEnabled = GetBoolProperty("persist.gammaos.nano.quick_resume", true) && nanoplat::get().has(Cap::QuickResume)`. The launch primes (`NanoMenuXmb.cpp`, `NanoMenuOverlay.cpp:3335`, `NanoMenuInput.cpp:440`) and the boot resume (`NanoMenu.cpp:3220`) already test this flag, so an image without RetroArch (no marker) never primes or resumes. `prepareShutdown` re-arms with `property_get_bool("persist.gammaos.nano.quick_resume", true)` directly (`NanoMenuSystem.cpp:782` for RetroArch, `:810` for drastic-nano): both read `mQuickResumeEnabled` instead. The firmware answers true for the Cap, so Android is unchanged.

**Arm (unchanged shared code).** The XMB and overlay launch sites already arm, gated by the flag above. Plan item 4's launch from the Quick Menu arms through the same overlay site.

**Save at the close.**

2. Launcher (`nano/platform/linux/Launcher.cpp`, `retroarchAppend`): when `mQuickResumeEnabled` is passed in as a plan field (`LaunchPlan::quickResume`), add `savestate_auto_save = "true"`. (As built, both keys are in every append config, and a user's own Auto Save State and Auto Load State are kept: CU-QUICK-RESUME-2, CU-GROUP-PARITY-A-2.) RetroArch then writes `<content>.state.auto` when it quits on the stage's QUIT. Normal quits write it too; that is harmless, since auto load is only turned on for a resume launch (step 7).
3. Power-off from the Quick Menu over a game already goes through `prepareShutdown`, which lets the held game run and re-arms. On Linux its Esc writes (`overlay_esc`, `drop_input`) are store-only; the session's ladder sends the QUIT that matters. A game paused by the power-hold menu is let go by plan item 5's release on `shutdown_started`.

**Record how the close ended, and disarm (the stale relaunch, part 2).**

4. thimsy-stage: when the ladder finishes after a `close` from the session, send one new packet on the launch channel before the stage exits: `closed graceful` (the game ended in the Graceful step), `closed term` or `closed killed`. Add it to `core/Protocol.h`'s channel list and parser, and to `linux/src/thimsy-stage/README.md`.
5. thimsy-session, `modules/Launch.cpp`: keep the last `closed` word. In `LaunchModule::finishLaunch` (`:1134`), before `ctx.launchEnded()` (so the home that starts next never sees a stale prime):
   - no shutdown under way (`sys.thimsy.shutdown_started` not "1"): write `persist.gammaos.nano.qr_prepared=0`, Android's RootWindowContainer rule;
   - a shutdown under way and the close was not `closed graceful`: write `qr_prepared=0` too, so no older state is resumed;
   - otherwise leave it armed and write `persist.thimsy.qr.closed=graceful`, the record that this arm's state was saved.
   Nano's Launcher clears `persist.thimsy.qr.closed` at every launch, so the record always belongs to the last game. The session already writes Nano's persist keys (`persist.gammaos.nano.volume`, `brightness`), and `finishShutdown` flushes the store before `sync`. Document the key in `linux/docs/session.md`.

**Resume at boot.**

6. Add three answers to `nanoplat::Boot` (`nano/NanoPlatform.h`; firmware `platform/firmware/Boot.cpp`, Linux `platform/linux/Boot.cpp`, host fake):
   - `bool quickResumePreview()`: firmware true, Linux false.
   - `bool quickResumeAllowed()`: firmware true; Linux true only when `persist.thimsy.qr.closed` is `graceful`. A 12 s forced power-off, a non-graceful close, and a prime left by an earlier linux-next image never have it, so the boot clears `qr_prepared` and stays at the home (part 3 of the stale relaunch fix).
   - `bool quickResumeReady(const std::string& rom)`: firmware returns `isQrRomStorageReady() && isRaConfigVolumeReady()` (today's gates, moved, so Android is unchanged); Linux returns true once `sys.boot_completed` is set and the drive holding the ROM is mounted (Android's Gate 2, the ROM's volume, `NanoMenuUtils.h:258-277`, read through the Linux drive list that `nanoseam::romSeedReady` uses, `platform/linux/EmulatorPaths.cpp:206-217`). The path's volume id comes from the shared `storepaths::volumeIdOf` on both builds.
7. In the shared boot resume (`NanoMenu.cpp:3264` onwards): when `!quickResumeAllowed()`, clear `qr_prepared` and stay at the home. When `!quickResumePreview()`, skip the `/data/system/nano_cache` lookup and the `LibretroRunner` block, and go to the fallback splash. The fallback's wait (`:3944-3960`) asks `quickResumeReady` instead of the two Android gates and keeps Android's 1800-frame cap: if the drive never comes, RetroArch is started anyway after about 30 s, as on Android, and the session's normal-exit disarm (step 5) clears the prime when the user leaves it. A ROM on a network share (`/mnt/shares/<name>`) waits for its share the same way, but is not started without it: the home shows, at once when the share is switched off or deleted (`nanoshare::pathShare`), and on Linux the prime and the record stay for the next boot (`quickResumeStaysArmed`); `sys.gammaos.nano.qr_share_missing` keeps a Nano that starts again in this boot at the home.
8. One-shot resume flag: just before the handoff (`:4015-4020`), the platform's `Boot::quickResumeStarting()` runs (Linux's writes `sys.thimsy.launch.resume=1`; the firmware's does nothing). The Launcher reads it when it builds the plan, clears it, and adds `savestate_auto_load = "true"` to that launch's append config. `handoff_fired` is not reused for this: it stays "1" for the whole boot, which would make every later launch auto-load.
9. Splash: the fallback's "Quick Resuming..." text and game name, unchanged.

**Turn the Cap on.**

10. `linux/package/retroarch/retroarch.mk` installs `/usr/share/thimsy/features/quick-resume` with RetroArch, so an image without RetroArch never shows the rows (plan item 6) or primes (step 1). `Capabilities.cpp:166`'s owner text: "QUICK-RESUME: RetroArch's auto save and load; the stage reports the close, the session disarms (plan item 7)". Update `docs/linux/IMPLEMENTATION.md` B.9.

**Docs.** FEATURE-GAPS Q-10 to Done (RetroArch only) with the stale relaunch noted as fixed, PARITY (the Quick Resume row "Matches, RetroArch only; no boot preview"), DECISIONS entries (CU-QUICK-RESUME-1 to 6: the Cap gate, auto save and load, the `closed` packet, the disarm rule, no preview, the one-shot flag), a correction of linux-ux-3 and of the Rejected line at `docs/linux/DECISIONS.md:993` (the preview is unreachable, but the fallback splash and relaunch were reachable). The Game Settings row's description is already right.

## Dependencies

- Plan item 5 (Power-hold menu) makes the overlay let the game run when a shutdown starts; without that release, a game paused by the power-hold menu could not take QUIT and would not save. Land item 5 first, or with this.
- Plan item 6 (rows show only where their backend is in the image) makes the rows read `Cap::QuickResume`. Independent: either order works, since this item gates the behaviour itself (step 1).
- Plan item 4 (Launch from the Quick Menu over a game): its launches arm through the overlay site; no change needed here.
- Plan item 3 (light profile emulators) decides which RetroArch cores ship; this item works for any core that can save states. Corrected 2026-12-22: plan item 17 made SeedlessDS a standalone, the DS default, so a DS game is not resumed unless the melonDS DS core is picked for it.
- Open PRs: the SYNC54 stack (#110-#113) touches `Launcher.cpp`'s neighbours and `NanoMenu.cpp` (+30 lines); rebase.

## Risks

- **`prepareShutdown`'s Esc wait.** It waits up to 5 s for RetroArch to quit on an Esc sent through `sys.gammaos.nano.overlay_esc` (`NanoMenuSystem.cpp:787-795`), which nothing on Linux delivers. If `isRetroArchRunning()` sees the game on Linux, Power Off from the Quick Menu waits those 5 s before the session's QUIT. It does not break the save; check it on the device (check 1) and, if it shows, skip the wait where the platform closes the game itself. (Done in the group review: `Power::powerActionClosesGame()`, CU-GROUP-PARITY-A-5; the overlay sends no key and waits for nothing on Linux.)
- **A core that cannot save states**: RetroArch writes no `.state.auto`, and the auto load at resume finds none, so the game starts from the beginning. Same as Android.
- **QUIT not taken within 3 s** (a slow state write for a large core): the ladder moves to SIGTERM; the session sees `closed term` and disarms, so the next boot goes to the home, never to an older state. Measure the state write time for the heaviest shipped cores on the ARC.
- **The 12 s forced power-off** skips the close; the `closed` packet never arrives and `persist.thimsy.qr.closed` is absent, so the next boot goes to the home.
- **A drive that never mounts** holds the splash for 30 s before RetroArch starts without its content. That is Android's behaviour; it costs one wait and one RetroArch error, and the prime is then cleared.
- **The user turned RetroArch's content-dir keys off**: states then live in `emulator_config/retroarch/states/`; auto save and auto load both follow RetroArch's own setting, so they still agree.

## Testing

### Host

- `linux/src/thimsy-stage/tests/protocol_test.cpp` and `stage_core_test.cpp` (`make -C linux/src/thimsy-stage check`): the `closed` packet's format; a close that ends in Graceful, Term and Killed sends `closed graceful`, `closed term`, `closed killed`; `close now` sends none.
- `linux/src/thimsy-stage/tests/e2e/test_e2e.py`: with the fake session, a fake RetroArch that exits on QUIT gives `closed graceful`.
- `linux/src/thimsy-session/tests/launch_test.cpp` and a `tests/e2e/launch*_e2e.py` case: a game ending with no shutdown writes `qr_prepared=0` before Nano is started again; a power-off with `closed graceful` leaves it and writes `persist.thimsy.qr.closed=graceful`; with `closed term` it writes `qr_prepared=0`.
- `nano/platform/linux/tests/launcher_test.cpp`: `retroarchAppend` has `savestate_auto_save = "true"` only with `quickResume`; `savestate_auto_load = "true"` only when `sys.thimsy.launch.resume` was 1, and the key is cleared after; every launch clears `persist.thimsy.qr.closed`.
- `nano/platform/linux/tests/boot_test.cpp`: `quickResumePreview` false; `quickResumeAllowed` follows `persist.thimsy.qr.closed`; `quickResumeReady` false before `sys.boot_completed`, false while the ROM's drive is not mounted, true after.
- `nano/test/host/headless/tests/fake_boot_test.cpp` plus scenarios: `quick_resume_linux.jsonl` (armed with `closed=graceful` and the ROM's drive mounted, the home commits a launch of that ROM and core with the resume flag; not armed, nothing); `quick_resume_stale.jsonl` (armed without the record, as after a normal exit on an older image: the home clears the prime and shows the XMB with no "Quick Resuming..."); with `Cap::QuickResume` false, a RetroArch launch leaves `qr_prepared` unset and `prepareShutdown` does not re-arm.
- `nano/test/host/scenarios/launch_game.jsonl`: extend with a home restart after the game; the home stays at the XMB.
- `tools/nano-tree/tests/test_registries.py`: the Cap rule text and B.9 agree.

### Device (RG ARC-D / ARC-S)

1. Quick Resume on. Start a SNES game in RetroArch, play past the title, Quick Menu > Power > Power Off. Power on: the game comes back at that point within a few seconds of the home's first frame.
2. Same with Restart.
3. Same with a 7 s power hold during play (the power-hold menu rises at about 0.5 s, then the shutdown at 7 s).
4. Start a game, quit it from RetroArch's menu: the home comes back at once, with no "Quick Resuming..." splash, and the game does not start again. Power off from the home, power on: the home, no resume.
5. Quick Resume off (Game Settings): power off during a game; next boot: the home.
6. Start a game from a second card or a USB drive, power off during play, take that drive out, power on: "Quick Resuming..." for about 30 s, then RetroArch starts without the game; leave it: the home, and the next boot does not try again.
7. A standalone emulator game (PPSSPP) at power-off: next boot, the home.
8. After a resumed boot, quit the game normally, then power off and on: the home.
9. Hold power 12 s during a game (forced): next boot, the home.
10. On a card used with an earlier linux-next image, boot once after the upgrade: the home, no resume.

## Acceptance criteria

- [ ] `mQuickResumeEnabled` includes `has(Cap::QuickResume)`; `prepareShutdown` reads the flag, not the key.
- [ ] The `quick-resume` marker is installed by the RetroArch package; `Cap::QuickResume` is true on an image with RetroArch.
- [ ] The stage sends `closed graceful|term|killed`; tests cover all three and `close now`.
- [ ] The session disarms at a normal exit and at a non-graceful shutdown close, before the home starts, and records a graceful one.
- [ ] `retroarchAppend` sets auto save with Quick Resume and auto load only for the one resume launch.
- [ ] The shared boot resume takes the Linux branch through `nanoplat::Boot` with Android's 1800-frame cap; the firmware's answers keep Android's path unchanged in behaviour (its gates moved, not changed).
- [ ] `tests/run.sh cxx` and `tests/run.sh nano` pass.
- [ ] Device checks 1 to 10 pass on an ARC-D and an ARC-S.
- [ ] FEATURE-GAPS Q-10, PARITY, DECISIONS, session.md and the stage README are updated.

## Success criteria

- A player who powers off in the middle of a RetroArch game is back in it at the next boot, as on Android.
- Quitting a RetroArch game always returns to the home, and no boot ever resumes an older state than the one the player left.

## Settled (owner, 2026-12-20)

1. Built in one go, with no step that hides the rows first; this item owns the stale-relaunch fix.
2. RetroArch's auto save writes the resume point, as on Android, where Quick Resume rides on RetroArch's own auto save (patch lines 282393-282412; `OWNER_DECISIONS_45.md:233`).
3. Never resume an older save after a close that did not save: the boot goes to the home (the `closed` record, steps 4 to 7). This is the owner's rule; Android's tree has no such check.
4. No boot preview (no LibretroRunner on Linux).
5. The splash's wait follows Android: up to 1800 frames for boot and the ROM's drive, then RetroArch starts anyway, with no message (`NanoMenu.cpp:3944-4021`). The "drive isn't there" toast and the 10 s Linux cap this doc first proposed are dropped.
6. Which games: RetroArch only. Android's code also resumes drastic-nano, which Thimsy's Android image does not have (`mods/15-update-apps.sh`). Corrected 2026-12-22: on Linux DS goes to SeedlessDS, a standalone that is not resumed; a DS game set to the melonDS DS core is.

None open.
