# Linux: power-hold menu at home and over a game
> Part of the Linux parity plan of 2026-12-20 (plan item 5 of 20). Implemented in this PR.

## Problem

On Android, holding the power button opens a menu. At Nano's home a long press (PhoneWindowManager's, about 0.5 s) opens Quick Menu > Power (Restart, Power Off, and the reboot modes the platform has). Over a running game the same long press raises the Quick Menu over the game and pauses it; a second one hides the menu and the game runs again. A 7 s hold shuts the device down either way.

On Linux, a long hold does nothing visible, at home or over a game. Only the 7 s, 12 s and 60 s shutdown rules work (thimsy-session's PowerWatch). The user has no power menu from the power button.

Evidence on linux-next 6355ac24:

- `linux/src/thimsy-session/src/core/KeyMachine.cpp:29-33`, `KeyMachine::longAction`, pushes `KeyAction::PowerLongPress` only when `ctx.nanoRunning`. `Session.cpp:2062` and `:2155` fill it from `Supervisor::nanoRunning()` (`core/Supervisor.h:127`, `nano_.pid > 0`), the home Nano's pid. The home exits for every launch, and the overlay (`nano --overlay`) is the stage's child, not the Supervisor's, so a long press during a game emits nothing.
- `KeyMachine.h:64`: `KeyConfig::longPressMs = 3000`. Android's long press is much shorter (below).
- `Session.cpp:1435-1437`: `PowerLongPress` only writes `sys.thimsy.key.power_long` with a running count (`kKeyPowerLong`, `Session.cpp:110`). No file under `nano/`, `linux/src/` or `nano/platform/linux/` reads that key (grep). The session's e2e test checks only the write (`tests/e2e/test_e2e.py:533-536`).
- Nano's own power path, `NanoMenuInput.cpp:3913-3932`, `continue`s unless `persist.gammaos.nano.grab_input` is set, and also in overlay mode. Linux never sets `grab_input` (it is only read in `nano/platform/firmware/InputPolicy.cpp` and the host fakes). It must not: on Linux the session owns sleep and the power key, and Nano acting on it too would sleep twice.
- `openQuickPowerMenu` (`NanoMenuPS3Menu.cpp:2428`) has two callers, the grab path above (`NanoMenuInput.cpp:3979`) and the `powermenu` nav hook that Android's PhoneWindowManager sets (`NanoMenuInput.cpp:3045-3053`). Nothing on Linux reaches either.
- `nano/platform/linux/ControlKeys.cpp:96-97` already names `controlkeys.d/powerlong.inc` in its `__has_include` list. The file does not exist. A control key is a key Nano writes; nothing in this design needs Nano to write a key for the power hold, so the file stays absent (see Proposed fix, step 6).
- `docs/linux/PARITY.md:72`, PA-34, says "3 s Nano's power menu" and **Matches**. The code above does not match: there is no menu at 3 s, at home or over a game. The 7 s, 12 s and 60 s rules do work (`core/PowerWatch.h`).
- `linux/docs/session.md:152` and `:492` say "Nano shows its power menu"; `docs/linux/overlay.md:367` and `:533` say a long press during a game opens Quick Menu > Power through the overlay's `openQuickPowerMenu`, and `overlay.md:833` records that `power_long` over the overlay was never written.

Android (nano-144 at 614ef51b), who acts and after how long:

- **Who detects the hold.** On a standard Android home, PhoneWindowManager does, at the home and over an app. Nano acts on the power key itself only on a home that grabs every input device (`persist.gammaos.nano.grab_input`), and that key defaults to false (`nano/platform/firmware/InputPolicy.cpp:51-72` reads it with default false; `wt-android` `controller_layout_plan.md:112`). Nano's own path says so: "PhoneWindowManager owns the power button unless nano grabs input", and over the overlay "PWM detects nano mode and TOGGLES the overlay (show/hide) on a power-hold" (`nano/NanoMenuInput.cpp:3917-3931`). At the home PhoneWindowManager sends the `powermenu` nav hook (`:3045-3053`).
- **PhoneWindowManager's long-press time.** Its power long press is AOSP's `SingleKeyGestureDetector` rule, whose timeout is `config_globalActionsKeyTimeout`. nano-144 does not change that value (no overlay under `mods/` sets it; the patch reuses the same timeout, `SingleKeyGestureDetector.sDefaultLongPressTimeout`, for its own long-press Back, `patches/thimsy/0001-thimsy.patch:277643`), and the tree records it as about 0.5 s (`OWNER_DECISIONS_45.md:621`). The `powerLongPress` handler itself is in GammaOS's base PhoneWindowManager, which is not in nano-144's tree, so 0.5 s is AOSP's value for that resource, not one read from GammaOS's own config.
- **The two 1.5 s holds, and why they do not apply to Linux.** The grabbing home's own path opens Quick Menu > Power after 1.5 s (`nano/NanoMenuInput.cpp:3965-3970`, "1.5s hold while the menu is visible"), and drastic-nano raises its in-game menu after 1.5 s (`kPowerHoldMs = 1500`, `patches/thimsy/0001-thimsy.patch:4366`). The first is an opt-in home that owns the power key; the second is the DS player only. On Linux the session, not Nano, owns the power key, as PhoneWindowManager does on a standard Android home, and Linux's DS games run in RetroArch (SeedlessDS, plan item 17; melonDS DS until then), not in drastic-nano. So Linux takes PhoneWindowManager's time.
- **7 s.** PhoneWindowManager's `nanoPowerOffHold` posts `mNanoPowerOff` 7000 ms after the press (`patches/thimsy/0001-thimsy.patch:276209-276216`), which sets `sys.gammaos.shutdown_started` and shuts down; ShutdownThread closes the game first (HOTKEYS.md:295). It runs over drastic-nano too (`:277509`), whose own power-off hold is now 0 (off, `kPowerOffHoldMs`, `:4372-4375`), and the grabbing home shuts down at 7 s from its own path (`powerHoldTick`, `nano/NanoMenuInput.cpp:2885`). Linux's PowerWatch already uses 7000 ms (`linux/src/thimsy-session/src/core/PowerWatch.h:46`).
- PhoneWindowManager's power hold over an app sets `sys.gammaos.nano.show_overlay` with no summon code, so the overlay rises as `RaiseKind::PowerHold` (`nano/NanoOverlayPause.h:84`, `raiseKindForSummon` default at `:109-114`). That raise lands on the Quick Menu at the first row after Close Game (`overlayPrepareXmb`, `NanoMenuOverlay.cpp:1221-1239`, `quickMenuLandingRow`), and the game is paused because PowerHold is a holding raise (`NanoOverlayPause.h:161`).
- A power hold with any overlay up over a game hides it and resumes the game (`OWNER_DECISIONS_45.md`, armsnd53, the bullet "Holding Power over a game hides whatever overlay is up" and the owner's Q3, recommended "keep it as it is").
- At the home, the hold opens Quick Menu > Power (`openQuickPowerMenu`), also over the button map there.

Note: `overlay.md:533` planned that over a game the hold would open Quick Menu > Power directly. Android does not do that; it raises the Quick Menu at its landing row. This design follows Android (OA-72, "Linux and android should have the same behavior").

## Goal

The power hold does on Linux what it does on Android, with Android's times: after 0.5 s at the home it opens Quick Menu > Power; after 0.5 s over a game it raises the Quick Menu and pauses the game, and a second hold hides it and resumes; 7 s still shuts down with the game closed first.

## Scope

- thimsy-session: emit the long press while a game runs too, and at 0.5 s (PhoneWindowManager's long press) instead of 3 s.
- Nano (shared code plus a Linux platform answer): read the session's long-press counter at the home and in the overlay, and act as Android does.
- The overlay lets go of the game when a session shutdown starts, so the 7 s shutdown still saves a game the power-hold menu had paused.
- Docs: PARITY PA-34, `linux/docs/session.md`, `docs/linux/overlay.md` rows, DECISIONS entries.

## Not in scope

- The 7 s, 12 s and 60 s rules themselves (unchanged).
- Short press sleep (unchanged).
- Launching from the Quick Menu over a game (plan item 4).
- The CPU Quick Menu (`thimsy-rescue`) taking the raise when the GPU menu cannot; `overlayShow` already leaves a raise to it when `rescue_active` is set, and that path is unchanged.
- Games whose overlay path is `none` (the hook did not reach them): no Nano menu can show over them; the hold does nothing visible there, as for padd's summons (overlay.md 4.5).

## Proposed fix

1. **thimsy-session, `core/KeyMachine`.**
   - `KeyMachine::longAction`: push `PowerLongPress` when `ctx.nanoRunning || ctx.gameRunning`. `gameRunning` is already filled at both call sites (`Session.cpp:2063`, `:2156`).
   - `KeyConfig::longPressMs`: 500, PhoneWindowManager's power long press (AOSP's `config_globalActionsKeyTimeout`, see Problem). A comment names the source so a later change follows Android's value. A release before 500 ms stays a sleep, as AOSP's short press acts on the key-up when a long press is possible. `resumeIgnoreMs` stays 1000.
   - The header comment (`KeyMachine.h:8-16`) and the enum comment (`:52`) say "Nano or a game is in front".
2. **thimsy-session, `Session::onKeyActions`** (`Session.cpp:1435`): unchanged write of the counter. Add one log line naming who should act (`home` when the Supervisor's Nano runs, `overlay` when a game runs, and `nobody: overlay path none` when `sys.thimsy.overlay.path` starts with `none`).
3. **Nano, a platform answer for the counter.** Add to `nanoplat::Power` (`nano/NanoPlatform.h:283`) a non-pure `virtual bool takePowerHold() { return false; }`. The firmware keeps the default: PhoneWindowManager and the grab path already deliver the hold there. Linux (`nano/platform/linux/Power.cpp`) keeps the last value of `sys.thimsy.key.power_long` it saw; the first call only records it, so a count left from before Nano started never opens a menu; each later change returns true once. The host fake (`platform/host`) gets a settable count for tests.
4. **Nano at the home** (`NanoMenuInput.cpp`, next to the `sys.gammaos.nano.nav` hook at `:2997-3053`, not in overlay mode): when `takePowerHold()` is true and `mPs3Xmb`, do what the `powermenu` nav hook does: `openQuickPowerMenu()`. A pop-up (`mPromptUp`) drops it, as the nav hook does. Setup wizard and boot screens: no menu (`mPs3Xmb` is false there).
5. **Nano in the overlay** (`overlayPoll`, `NanoMenuOverlay.cpp`, before the `show_overlay` read at `:2955-2958`): when `takePowerHold()` is true:
   - not shown: write `sys.gammaos.nano.show_overlay` = `1` with `qs_summon` left at 0, so the next lines call `overlayShow()` and the raise is `RaiseKind::PowerHold`: the Quick Menu at its landing row, the game paused through `nanoplat::GamePause` (the stage's `pause menu` and the hook's gate), the intercept lease taken on the tap connection the parked overlay keeps.
   - shown over a game (not `mOverlayWallpaper`): write `show_overlay` = `0`, so the existing hide path runs (`overlayHide`, the game resumed). This matches Android whatever overlay is up (Quick Menu, Applications, button map).
   - shown as the home (`mOverlayWallpaper`): `openQuickPowerMenu()`, as the home does.
   The parked loop wakes on `show_overlay` or every 250 ms (`NanoMenu.cpp:4457-4479`), so a hold reaches the overlay within 250 ms. Plan item 8 changes this wait; if it lands first, the hold wakes the loop at once.
6. **No control key.** `controlkeys.d/powerlong.inc` stays absent; its `__has_include` line stays (it costs nothing). Nano writes `show_overlay` "1", which `controlkeys.d/overlay.inc` already accepts as Action::Reset, and "0", which no row matches and is a plain store write. `test_control_keys.py` needs no change.
7. **The 7 s shutdown with the menu up.** With step 5 the game is paused at 0.5 s, and the 7 s hold then reaches `Session::power` (`Session.cpp:1614`), which asks the stage to `close` (QUIT on RetroArch's stdin, SIGTERM otherwise). A game blocked in the hook's gate cannot read QUIT, so it would be killed without saving at the ladder's end. So in `overlayPoll`, on Linux, when `sys.thimsy.shutdown_started` turns `1` while the overlay holds the game, call the same release `prepareShutdown` uses (`overlayPauseRelease(overlaypause::releaseCall(overlayGameRelease(), false, true, false))`, then hide), without starting a shutdown of its own. The read goes behind a second `nanoplat::Power` answer, `virtual bool shutdownStarted() { return false; }`, so the firmware is unchanged. The ladder's 3 s grace covers the overlay's reaction time.
8. **Docs.**
   - `docs/linux/PARITY.md` PA-34: status "Gap" with a pointer to this PR until it merges; the PR itself sets "Matches" with the new text (0.5 s as PhoneWindowManager, home: Quick Menu > Power; game: the Quick Menu, a second hold hides it; 7 s shutdown).
   - `linux/docs/session.md:152` and the key table row at `:492`: 0.5 s, "Nano or a game".
   - `docs/linux/overlay.md:367`, `:533` and the session row at `:833`: the overlay raises the Quick Menu as a power hold (Android's landing row), not the Power submenu.
   - `docs/linux/DECISIONS.md`: new entries (CU-POWERHOLD-1 to 4: the 0.5 s taken from PhoneWindowManager, the overlay toggle, the release on shutdown, no control key), and a note that this revises G3b-11 and CU-SESSION-POWER-2's 3 s.
   - `docs/linux/FEATURE-GAPS.md` Q-3: the menu half done.

Android stays unchanged: the shared code only acts when the platform answers true, and the firmware never does.

## Dependencies

- Plan item 8 (Volume and brightness bar over a game) also changes the parked overlay's wait. Either can land first; the second rebases the wait change.
- Plan item 4 (Launch games and apps from the Quick Menu over a game) touches `NanoMenuOverlay.cpp` too; no logic overlap.
- Plan item 7 (Quick Resume for RetroArch games) relies on step 7: a game paused by the power-hold menu must be let go so it can save at the 7 s shutdown.
- Open PRs: the SYNC54 stack (#110-#113) moves lines in `Session.cpp` (`kKeyPowerLong` is at `:119` on the stack top) and `linux/docs/session.md` (`:155`, `:503`); rebase onto it if it merges first. Per the parity review, none of #91-#120 changes this path.

## Risks

- **0.5 s instead of 3 s.** A slow tap that was a sleep before can become a menu. That is Android's behaviour (settled below), but players used to today's Linux images will notice; the PR's notes say so.
- **The value is AOSP's default.** GammaOS's base PhoneWindowManager and its resources are not in nano-144's tree, so 0.5 s is `config_globalActionsKeyTimeout`'s AOSP value, which nothing in nano-144 overrides. If timing a hold over RetroArch on an Android Cube shows another value, only `KeyConfig::longPressMs` changes.
- **The overlay's 250 ms wake.** The menu can come up to a quarter second after the threshold. Acceptable; item 8 removes it. Recorded as a difference in PARITY PA-34.
- **Per-frame cost.** The home reads the count every frame and the overlay every poll. Each key is read only when its serial moves (`SessionKeyWatch.h`, as the nav hook in `pollInput` does), so an unchanged key is one integer compare, and the overlay reads the shutdown flag once per poll.
- **A hold while a raise is already coming** (padd's summon in flight): the toggle may hide what padd just raised. The one-overlay-at-a-time rule (armsnd53, `nano/NanoOverlayGate.h`, which reaches Linux with the SYNC54 stack) is not changed; a hold acts on what is up when the overlay reads it.
- **Shutdown release timing.** If the overlay is stuck (GPU hang), it cannot lift the gate; the ladder then kills the game at 6 s as today, and the hook already lifts its gate when the overlay's heartbeat stops for 2 s (overlay.md 2A.6). No new failure mode.

## Testing

### Host

- `linux/src/thimsy-session/tests/key_machine_test.cpp`: long press with `gameRunning` and no Nano emits `PowerLongPress`; with neither, nothing; it fires at 500 ms while held and the release does nothing; a release at 499 ms is `Sleep`; the resume rule still drops the wake press. Run by `make -C linux/src/thimsy-session check` (and `tests/run.sh cxx`).
- `linux/src/thimsy-session/tests/e2e/test_e2e.py`: `test_08` with a 600 ms hold, and a 300 ms press that still sleeps; `NanoLeavesAGameRunning` checks the game-only case, where the home Nano has exited for the launch: a 600 ms hold over the game bumps the counter, the session logs it for the overlay, and nothing is powered off and no Nano is started. (Not in `BootDrivesKeysAndRequests`: its stand-in Nano keeps running, so `nanoRunning` alone would bump the count, and a press right after `test_08`'s sleep falls inside `resumeIgnoreMs`.)
- `nano/platform/linux/tests/power_test.cpp` (in `platform.mk`): `takePowerHold` returns false on its first call whatever the key holds, true once per later change, false when the key is unchanged; `shutdownStarted` follows the key.
- `nano/test/unit/NanoPowerHold_test.cpp`: the decision, shared by both builds in `nano/NanoPowerHold.h` (`homePowerMenu`, `overlayAction`), one case per branch: at the home a hold opens Quick Menu > Power, not in overlay mode, not over a pop-up and not without the menu; over a game the overlay raises when hidden, hides when shown, opens the Power menu when shown as the home (not over a pop-up or without the menu), and does nothing during a shutdown. `pollInput` and `overlayPoll` call these and carry the answer out; the run of the whole menu is the host scenarios' (`overlay_power_hold.jsonl`, played in CI since 2026-12-22 (`tests/run.sh scenarios`, `host-tests.yml`'s "Host scenarios")), since no host unit test links NanoMenu.
- `nano/test/host/headless/tests/fake_power_test.cpp`: the fake follows the session's keys through Linux's own watches (`nano/platform/linux/SessionKeyWatch.h`): a count left from before the start opens nothing, each change is one hold, a count created after the start is a hold, and `shutdownStarted` follows its key.
- `nano/test/host/scenarios/overlay_quick_menu.jsonl` (or a new `overlay_power_hold.jsonl`): in overlay mode a change raises the Quick Menu with raise kind PowerHold and the GamePause fake sees one pause; a second change hides it and the fake sees the resume; `shutdown_started` while held gives the release call.
- `test/unit/NanoOverlayPause_test.cpp`: unchanged; confirms PowerHold still holds.
- `tools/nano-tree/tests/test_registries.py`, `test_control_keys.py`: still pass with no new fragment.

### Device (RG ARC-D / ARC-S)

1. At the home, hold Power 1 s. Quick Menu > Power opens after about half a second with Restart and Power Off (and Safe Mode where its marker is installed). Restart reboots; Power Off powers off.
2. At the home, tap Power (well under half a second). The device sleeps; another tap wakes it. No menu.
3. In a RetroArch game, hold Power 1 s. The Quick Menu rises over the game on the row after Close Game; the game is paused (sound stops, the picture is still).
4. Hold Power again 1 s. The menu goes and the game runs on.
5. In PPSSPP and in a PortMaster port, repeat 3 and 4.
6. In a RetroArch game, hold Power through 7 s. The menu rises at about 0.5 s, then the device shuts down at 7 s; at the next boot the game's SRAM save is there and `/run/thimsy/log/stage.log` from the previous boot (or the session log) shows the game ended at the QUIT step, not killed.
7. Hold Power 12 s with a game stuck (a stand-in that ignores QUIT and SIGTERM): forced power-off at 12 s as before.
8. Over the button map at the home, hold Power: the Power menu replaces the map.

## Acceptance criteria

- [ ] `KeyMachine::longAction` emits for `nanoRunning || gameRunning`; `longPressMs` is 500 with a comment naming PhoneWindowManager's long press; key_machine_test covers both.
- [ ] Nano reads `sys.thimsy.key.power_long` only through `nanoplat::Power::takePowerHold`; the firmware's answer is the base default (no firmware file changed).
- [ ] At the home a hold calls `openQuickPowerMenu`; in the overlay a hold toggles `show_overlay` as described; host tests cover each.
- [ ] The overlay lifts its hold when `sys.thimsy.shutdown_started` turns 1; host test covers it.
- [ ] No `controlkeys.d/powerlong.inc` is added; `tests/run.sh nano` and `tests/run.sh cxx` pass.
- [ ] PARITY PA-34, session.md, overlay.md and DECISIONS are updated as listed.
- [ ] Device checks 1 to 8 pass on an ARC-D and an ARC-S.

## Success criteria

- A user can restart or power off from the power button at the home, as on Android and after the same hold.
- Holding Power over a game brings up the Quick Menu and pauses the game, and holding it again returns to the game.
- The 7 s shutdown still saves the running game.

## Settled (owner, 2026-12-20)

The owner's rule: the power hold behaves as on Android, with Android's times taken from its code.

1. The long-press time is 0.5 s at the home and over a game: PhoneWindowManager's power long press (AOSP's `config_globalActionsKeyTimeout`, not changed by nano-144; `OWNER_DECISIONS_45.md:621`), because on a standard Android home PhoneWindowManager, not Nano, detects the hold in both places (`nano/NanoMenuInput.cpp:3917-3931`). The 1.5 s holds belong to the opt-in grabbing home (`:3965-3970`) and to drastic-nano (`kPowerHoldMs`, patch line 4366), neither of which Linux has. This replaces both the 3 s of CU-SESSION-POWER-2 and the 1.5 s this doc first proposed.
2. Over a game the hold raises the Quick Menu at its landing row and pauses the game, and a second hold hides whatever overlay is up and resumes it (`RaiseKind::PowerHold`, `nano/NanoOverlayPause.h:84`, `:109-114`; HOTKEYS.md:29). Not Quick Menu > Power directly, as `overlay.md:533` once planned.
3. The 7 s shutdown stays at 7000 ms (`nanoPowerOffHold`, patch lines 276209-276216; PowerWatch's `orderlyMs`). The 12 s and 60 s rules are Linux's own fallbacks with no Android counterpart in nano-144's tree and stay as they are.

None open.
