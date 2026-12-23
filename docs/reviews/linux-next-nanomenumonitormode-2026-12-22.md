# Adversarial review: `nano/NanoMenuMonitorMode.cpp` (811 lines)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6`. Current linux-next tip `b7f38abd`
changes only the DraStic-session refusal in `mainScreenChosen`
(+4/−4: the `sys.gammaos.drastic_nano.session` check and its comments
go, because the DS player is gone); PR #164 (`af0ddc04`) makes the
same removal in smaller form (+2/−2). Every finding below stands at
tip and survives #164.

Evidence: full read of the file; `NanoMonitorMode.h` (the pure
parser/chooser model), `NanoScreenChoice.h` (trial/hold arithmetic),
the `MonitorModes` seam and its firmware/Linux sides
(`platform/firmware/MonitorModes.cpp`,
`platform/linux/MonitorModes.cpp` + `MonitorModesSeam.cpp`),
`NanoMonitorHolder.cpp` (the shared verb contract: keep/revert/auto/
forget semantics), the dialog/tick callers in `NanoMenuPS3Menu.cpp`
and `frameTicksPending` in `NanoMenu.cpp`, and `gameOnMonitor` in
`NanoMenuOverlay.cpp`. No build or device run: no host test links
this TU — coverage is source-text assertions
(`tests/unit/test_mainscr.py`, `test_dual_screen.py`,
`test_dualcrash.py`) plus unit tests of the pure helpers it calls.
Deduped against the Display.cpp review (terminal latches, raw-pointer
globals, fire-and-forget properties — cited, not re-raised) and the
NanoTypec_test review (garbled-state fail-open and partner identity
there are the Type-C state machine's; the instances below are this
file's own).

## Verdict

The consent discipline is careful and mostly right: Keep This
Resolution? opens on Revert with a 750 ms guard (`:66`, `:392-397`),
B/close/countdown/dialog-replacement all revert (`:196-201`,
`:380-385`), the main-screen prompt is anchored to when the holder
answered, not when the overlay next drew (`:644-661`), a dialog that
vanishes unanswered is re-asked a bounded number of times
(`:611-626`), and both trials have a holder-side expiry backstop, so
Nano dying mid-trial cannot strand a mode. The weaknesses are at the
seams between the two change families this file owns (resolution and
main screen), in what a failed call is assumed to mean, and in
identity: of the monitor, of the main screen, and of the game named
to the holder. The main-screen half has clearly had the harder
lessons applied (answer-time deadlines, re-asks, trial-over-while-
overlay-down); the resolution half has not had all of them.

## Medium-high

1. **A failed call is treated as "nothing happened", but both
   transports can time out after the change was applied.** On
   firmware the command is `timeout -s KILL 10 cmd display …`
   (`platform/firmware/MonitorModes.cpp:31`); on Linux
   `gammaos-main` is a session ask with a 3 s wait whose
   `Unanswered` state becomes `ok=false`
   (`platform/linux/MonitorModes.cpp:297-314`, `kMainWaitMs`).
   `mainScreenResult` reads `!ok` on a try as "refused: nothing
   changed, the game runs again" (`:669-672`) and calls
   `swapRefused()`. If the session/server applied the swap and the
   answer was merely late, the screens change under a resumed game
   with no prompt, no hold, and no trial bookkeeping — the exact
   crash shape the freeze machinery exists to prevent. The same
   assumption runs through the resolution half: a `try` that times
   out, or returns `ok` with output `parseTrial` rejects, falls into
   "The monitor could not switch to %s" (`:241-246`) **without
   sending `revert`**, although a trial may be running; the holder's
   15 s expiry is the only thing that brings the mode back, and for
   those 15 s the user was told the switch failed while looking at
   the new mode. A Keep that times out is likewise reported failed
   and the game refrozen for a swap-back (`:676-688`) even if the
   keep landed. There is no "outcome unknown, reconcile against
   `main_now`/`monitor_mode`" state anywhere in the file.

2. **The resolution trial's deadline is anchored to when the dialog
   opened, not to when the holder answered.** `monitorModeAsk` sets
   `mMonTrialEndMs = now + clamp(trial.seconds - 1, 1, 15) s`
   (`:372`), and the monitor call path never records an answer time
   (contrast `mMainDoneMs`, `:553-576`). `trial.seconds` is the time
   left when `try` returned; if the render tick that consumes the
   result is delayed — overlay down, frame stall, a long frame —
   the dialog still grants itself nearly the full countdown, so it
   can promise "goes back in N s" (`:378-385`) for seconds after
   the holder has already reverted, and a Keep pressed in that
   window is sent into a trial that no longer exists (the holder
   answers "error: no trial is running", `NanoMonitorHolder.cpp:348`,
   and the user gets "The resolution could not be changed" for a
   mode they may have been looking at). The clamp also falsifies the
   comment at `:351-352` ("ends a second before system_server's own
   revert") whenever `trial.seconds <= 1`: the prompt then ends a
   full second *after* the revert. The main-screen half fixed
   exactly this (`swapPromptEndMs(secs, doneMs, …)`, `:648-661`,
   including refusing to prompt when too little time is left); the
   resolution half has neither the anchor nor the too-late refusal.

3. **The two change families exclude each other only partially, and
   the choosers are not revalidated when picked.**
   `monitorModeOpen` checks its own call/trial state but not
   `mMainCall`/`mMainTrialOpen` (`:154`); Forget Monitor Resolutions
   has no panel/main-trial check at all (`:145-153` — only the
   resolution row checks `mainScreenNow() == "panel"`), so during a
   Keep This Main Screen? countdown the user can forget resolutions,
   which ends any resolution trial and re-modes the monitor while
   it is the second screen (`NanoMonitorHolder.cpp:390-391`).
   `mainScreenOpen` blocks on `mMonTrialOpen` but not on a running
   monitor call (`:448`); the holder refuses that swap
   ("resolution-trial", `NanoScreenChoice.h:238-240`), but only
   after `mainScreenChosen` has frozen the game and churned the
   hold state. Worse, neither `monitorModeChosen` (`:331-349`) nor
   `mainScreenChosen` (`:470-512`) rechecks the conditions their
   openers checked — panel-as-main, dual-screen rows still shown is
   checked for main (`:471`) but call/trial state is not, and
   resolution picks recheck only the game lock. A chooser left open
   across a plug/unplug, a main-screen swap, or a mode change made
   elsewhere picks against a snapshot: `mMonModeHeld`/`mMonModeHeldWhy`
   decide the Auto no-op (`:338-341`) and the already-running no-op
   (`:345`) from list time, so "Auto" can silently do nothing when
   the current mode is no longer Auto's, and a mode pick can be
   dropped because it equalled the held mode when the list was
   fetched. The list result itself is gated only on the stack top
   still being `EXT_DISPLAY` (`:226`), not on it being the list the
   row was chosen from, the game still being absent, or the panel
   not having become main meanwhile. And no monitor identity
   travels with the list: `try W H HZ` (`:348`) names a mode, not a
   monitor, so a monitor swapped between list and pick gets the old
   monitor's mode tried on it, and Keep stores it under the new
   monitor's key (`NanoMonitorHolder.cpp:347-366`).

4. **`main_now` fails open: anything that is not exactly `"panel"`
   is presented and treated as "Monitor".** `mainScreenRows` shows
   Monitor for `""` or a garbled value (`:440`), the chooser starts
   on Monitor (`:460`), `mainScreenChosen` treats picking Monitor
   as already-main (`:473`), and the resolution row's panel guard
   (`:149`) is bypassed. `mainScreenRowsShown` requires only dual
   mode and a second display id (`:426-429`); it does not require
   `main_now` to be readable. So with the property missing, stale,
   or mid-publish, the row asserts a main screen Nano does not
   know, a resolution trial can be started while the panel is
   actually main (the state `:147-148` says cannot be judged), and
   the plug-in notice logic (`:598-603`) keys off the same
   unvalidated string. The Type-C review found the same shape in
   its state machine; here it gates a user-facing assertion and a
   safety check.

5. **The game named to the holder is not bound to the game that is
   running.** `mainScreenChosen` decides a ROM game is running from
   `gameOnMonitor()` — property signals (`app_launched`,
   `launch_game`/`launch_rom`, a launch file), no package — and
   decides *which* game from `mOverlayPausedPkg` being a syntactically
   valid package name (`:474-476`). Nothing ties the two together:
   if the overlay's paused package is stale (previous app, a
   fallback from `launch_app`, cleared-and-refilled across a raise),
   Nano names that package to the holder for the restart-refusal
   check (`:483`, `mainTryArgs`) while a different, unnamed
   restartable game is the one under the swap — the refusal the
   naming exists to trigger (`:466-469`) then checks the wrong app.
   The Android-game path is the same shape: `app_launched` property
   plus an `androidGameFile` existing for the paused package
   (`:478-481`), neither of which proves that package is the
   foreground app now. `swapFreezeGame()` freezes by focus, so the
   frozen app, the named app, and the running game are three
   independently-derived identities.

## Medium

- **Success is exit status plus substring, never verified against
  the resulting state.** Keep/Auto/Forget banner "Setting changed"
  on `ok` alone (`:248-263`); Keep's only output check is whether
  it contains "until unplugged" (`:250`). The holder returns
  `kept <mode>` (`NanoMonitorHolder.cpp:365`) and Nano never checks
  it is the trial's mode; Auto never re-reads `monitor_mode` to
  confirm why=auto. A holder that kept a different trial's mode, or
  an auto that landed on another monitor, is reported as success.
  (The rows do rebuild from the property afterwards, so the lie is
  the banner, not the row.)
- **No watchdog on a call in flight.** `mMonModeCall`/`mMainCall`
  are cleared only when the detached worker publishes
  (`:170-189`, `:531-588`). The seam bounds the firmware command
  (10 s kill) and the Linux main ask (3 s), but the Linux monitor
  verbs run in-process against the holder's mutex, and a worker
  that never returns — or a `std::thread` construction that throws
  after `mMonModeCall` and `displaySettle` are already set
  (`:165-189`) — latches the family shut for the process lifetime:
  every later open returns silently (`:154`, `:448`), with no log
  line saying why. This is the Display.cpp terminal-latch shape in
  miniature.
- **`displaySettle` asymmetry.** Monitor changes raise a 15 s
  settle before the call is even known to change anything —
  including Forget with no monitor and an Auto that will fail
  (`:180`) — blinding nano-rescue's stall detection for the full
  trial length on a no-op. The main-screen swap and its revert,
  which blank both screens, raise no settle in this file at all
  (`:531-588`); if rescue is covered, it is covered elsewhere and
  not by the code that knows a swap is coming.
- **Dialog state is reset by enumeration, in four places.** The
  chooser, both trial prompts, and the main chooser each hand-clear
  a subset of `mPs3Dlg*` (`:289-295`, `:356-361`, `:450-456`,
  `:704-709`); the comments at `:293-294` and `:361` record that a
  leftover Dual-Screen flag once made X answer the wrong prompt.
  Fields none of the four touch (`mPs3DlgKeepOpen`, close-animation
  state, info-page flags) are safe only because other code clears
  them on close — an invariant stated nowhere. One dialog-builder
  that resets the whole struct would delete the class.
- **Translated format strings are trusted.** `rateWords`,
  `modeWords`, `autoWords`, `nativeWords`, both countdown bodies,
  and the failure message pass `trDyn(...)` output as the `snprintf`
  format (`:79-108`, `:240`, `:382`, `:728`). A translation with a
  stray or reordered conversion is a crash or garbage in a dialog
  whose whole job is to be readable on a possibly-blank monitor;
  the fixed buffers (64–512 bytes) also truncate long translations
  silently. The countdown body is rebuilt and compared every frame
  (`:383-386`, `:729-732`) to avoid dirtying the display — fine,
  but it means the format is exercised per frame.
- **Architecture: the seam is one function wide.** The file is
  shared core (`nano/build/sources.txt:84`) and the command goes
  through `nanoseam::monitormodes::displayCommand`, but everything
  else is Android-shaped in place: `cutils/properties.h`,
  `log/log.h`, `utils/SystemClock.h` (`:51-53`), and the property
  names as local literals (`:65`, `:73`, `:428`) duplicating the
  session's own constants (`linux/src/thimsy-session/src/core/
  DualScreen.h:53,60`) with no shared definition to drift against.
  The header comment still describes system_server as the holder
  (`:18-24`) although on Linux the holder is in-process and Main
  Screen is the session's; `kTrialSecs` (`:67`) is a third copy of
  the 15 s constant (holder policy, session `kMainTrialSeconds`,
  and the Linux seam's synthesised `"trial panel 15"`). The two
  families are also near-parallel implementations — call slot,
  mutex, done flag, revert-due flag, ask/answer/guard — written
  twice with the divergences above (finding 2 is one) as the
  predictable result.

## Cleared

- Guard and defaults: resolution prompt on Revert with input dropped
  for 750 ms and the cursor forced back (`:392-397`, `:196-201`);
  main prompt on Keep with the same guard (`:755-760`), per the
  owner rule recorded in `NanoScreenChoice.h`.
- Answer-time deadline checks: Keep after the local end reverts
  instead (`:388`, `:742`); B/close/timeout/replacement all revert
  (`:196-201`, `:611-626`); re-asks are bounded and defer to an
  open Quick Menu rather than covering it.
- Main-screen timing: prompt end, holds, and refreeze all anchored
  to the holder's answer time and computed in the worker before
  publishing, so a closed overlay cannot strand the game
  (`:543-588`); trial-over-while-overlay-down is closed, not
  answered (`:587-595`).
- Argument hygiene: the rate reaching the command line is
  digits-and-dot only by `parseMode`'s contract (`:346-348`), and
  the game package is validated before it is named (`:475`).
- One call at a time per family, revert-due queueing behind a
  running call (`:192-195`, `:405-407`, `:739-752`), and
  `frameTicksPending` keeps frames coming while either family has
  work in flight (`NanoMenu.cpp:6540-6541`), so the countdowns are
  not starved by the idle loop.
- Holder-side backstops verified in `NanoMonitorHolder.cpp`: trial
  expiry reverts, Keep requires the trial mode to be the active
  mode (`:349`), unplug ends the trial (`:153-156`), Forget/Auto
  end it too. The file's failures are mostly recoverable *because*
  of these; the findings are about what Nano claims and decides
  meanwhile.

## Refactors, leverage order

1. **One display-change coordinator for both families**: a single
   state machine (idle / calling / trial-open / revert-due /
   outcome-unknown) that owns mutual exclusion across resolution
   and main screen, the answer-time deadline, and the dialog. This
   deletes the parallel implementations whose divergence is
   findings 2 and 3.
2. **Outcome-unknown as a first-class result**: when a call times
   out or its output does not parse, reconcile against
   `main_now`/`monitor_mode` (and send `revert` for a possibly-
   running resolution trial) before telling the user anything or
   resuming the game.
3. **Identity tokens end to end**: monitor identity in list/try/
   keep, a validated three-state `main_now` (monitor / panel /
   unknown, with unknown disabling the row's assertion and the
   resolution guard failing closed), and the game package bound to
   the focus/pid it was derived from, rechecked at pick time.
4. **Revalidate at pick, not just at open**: panel state, dual
   mode, call/trial state, and held mode/why refreshed (or the
   chooser closed) when the choice is made.
5. **A dialog builder** that resets the whole `mPs3Dlg*` state,
   used by all four openers; and a props/clock seam (or at least
   shared constants for the property names and trial length) so
   the shared file stops carrying Android literals.

## Gaps

No device run; holder behaviour on firmware is read from the shared
`NanoMonitorHolder` and the Java check file, not from
system_server itself, so finding 1's firmware half rests on the
`timeout -s KILL 10` wrapper and the documented verb contract.
Whether `mOverlayPausedPkg` can actually be stale at pick time
(finding 5) is a code-reading conclusion from its several writers
in `NanoMenuOverlay.cpp`, not a reproduced device state. Tip and
PR #164 assessed by diff.
