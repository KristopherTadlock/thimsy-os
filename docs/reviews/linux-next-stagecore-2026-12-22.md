# Adversarial review: `linux/src/thimsy-stage/src/core/StageCore.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (798 lines). This is the pure
composition core: game/overlay/rescue lifecycle, close ladder, run
state, heartbeat watchdog, unplug watch, switch (`Between`/`next`),
and Keep Running park/unpark, answering shell events with `Act`s.
Current linux-next tip `b7f38abd` changes it +22/−6: per-definition
close grace, a `close_ms=` status field, and `keysGivenUp_` so a
parked launch that ends no longer clears the next launch's
display/drawn/start keys (part of finding 3). The rest stands at
tip. PR #164 (`remove/drastic-runner`, `af0ddc04`) carries the
byte-identical blob, so findings survive it.

Deduped against the `Stage.cpp` shell review (uid-only stage.sock
authorisation and repeatable lease, park not stopping serving on
existing/`--sock-fd` connections, unbounded drain loops, bare-pid
signalling, swallowed `addFd` failures, shell-side unplug socket,
act-failure log-only, log forging) and the `stage_core_test.cpp`
review (`nextDeadline()` test pinning, unentered arms, count-only
assertions, stale `bootMs` on `nextGame(bootMs=0)`, rescue-active
with no rescue, heartbeat while parked, non-consecutive `path none`
miss repeats) — cited, not re-raised. Evidence: full read of the
file plus `StageCore.h`, `Types.h`, `Protocol.h`, `Respawn.*`,
`RunState.*`, `Ladder.cpp`, `Watchdog.h`, `Output.h`, and the two
prior reviews, as plain text through the GitHub connector at exact
base/tip/#164 blobs. A local execution-risk check barred compiling
or running git in the checkout, so no probe/build/device run; the
sequences below are code-traced compositions, not reproductions.

## Verdict

The core/shell split and the collaborator cores are the right
architecture, and many orderings are careful (overlay before spawn,
thaw before ladder, serve-sock before unpark thaw, Between outliving
the old ladder deadline). The weakness is that phase is not one
state: `state_` plus a dozen orthogonal booleans (`parked_`,
`parkPending_`, `keepOverlay_`, `switched_`, `sessionClose_`,
`killPending_`, `rescueActive_`, `stopping_`, `done_`, …) each guard
some transitions and not others, so verbs and timers compose in
phases they were not written for — park above all.

## Medium-high

1. **Park is a flag beside the phase, not a phase, and the other
   transitions do not clear or refuse it.** `closeKeep` checks only
   `Running` + ladder Idle (`:396-403`), so it accepts a parked or
   park-pending launch: it thaws and runs the ladder while
   `parked_`/`parkPending_`, the children's `park(true)`, and
   `serveSock(false)` all stay. On game exit `enterBetween`
   (`:301-322`) clears none of them, so Between arrives with the
   switch overlay stopped and unrestartable (`due()` is false while
   parked), stage.sock unserved, the watchdog suppressed
   (`:746`), and `lease` refused (`:572`) — the switch menu the
   design keeps is exactly what is gone. `nextGame` (`:324-350`)
   likewise resets neither flag, so the new game spawns still
   "parked" with no overlay; a park-pending deadline/reply then
   lands in the next game. The mirror image: `finish` (`:405-441`)
   never clears `parkPending_` or answers the deferred park reply,
   and `unpark` (`:579-603`) checks only `parked_`, so after the
   parked game's main process ends (`Ending`) or a switch reaches
   Between, `unpark` still thaws, re-serves the socket, restarts
   children, and answers `unparked` for a game that is ending or
   gone. `close`/`closeNow` clear `parked_` but not the children's
   park state or serving, which is safe only because finish follows.

2. **Child fork results landing after park are not stopped, and
   reset of a non-running overlay is a no-op that logs success.**
   `parkDone` (`:636-653`) SIGTERMs only children already
   `running()`; a child still `isStarting()` (restart fork in
   flight when `park` was accepted — park does not check) gets no
   signal and, if it was the only child, no `parkKillAt_` either.
   When `overlayStarted`/`rescueStarted` then land (`:116-134`,
   `:182-202`) neither checks `parked_`: the overlay runs over the
   home of a parked launch, and rescue additionally writes
   `init.svc.nano-rescue=running`. Conversely `resetOverlay`
   (`:171-180`) signals only a running overlay and sets
   `killPending_` only then: reset while the fork is starting is
   lost when the pid lands, reset during respawn backoff does not
   move `restartAt_`, and reset after give-up cannot revive the
   slot — all three log "started again" and answer `ok`. The
   padd emergency reset is therefore useless in exactly the
   crash-looped state it exists for.

3. **Property-key ownership is not tied to the launch that wrote
   the keys.** At base, a parked launch that ends (close while
   parked, unkillable) reaches `exitNow` (`:443-460`) and clears
   `sys.thimsy.stage.display`, `game.drawn`, and `game.start_ms`
   that by then belong to the next launch; tip's `keysGivenUp_`
   fixes those three, but `exitNow` still clears
   `rescue_active`/`init.svc.nano-rescue` unconditionally, which a
   successor launch's rescue may own. In the other direction
   `parkDone` clears `game.start_ms` and `unpark` (`:593-596`)
   restores display and drawn but never `start_ms`, so after a
   park/unpark the launch guard has no start time for a game that
   is running again (tip does not fix this). And `exitNow` never
   clears `sys.thimsy.overlay.path`/`.layout`, while
   `enterBetween`/`nextGame` do — a normal exit leaves the dead
   launch's path for the home/next launch to read, and `start()`
   does not clear it either.

4. **Overlay give-up is forgotten by the switch.** Give-up writes
   `overlay.path=none` (`:126-131`, `:162-167`) so padd's hotkey
   opens the emulator's own menu. `enterBetween` and `nextGame`
   then clear the path key (`:318`, `:346`) while `overlay_`
   remains `gaveUp()` and will never restart in this launch — the
   new game gets an empty path, no overlay, and a hotkey that
   tries to raise the absent overlay instead of falling back.
   Nothing re-writes `none` for the new game, and `unpark` has the
   same shape if give-up preceded the park.

5. **Timers fire, or spin, in phases that suppress them.** The
   unplug watch is not parked-aware: `outputChanged` records while
   parked and `onTick` fires `close()` (`:755-758`) for any state
   but Between, so unplugging HDMI while the game is frozen behind
   the home thaws and closes the kept game instead of leaving it
   for a panel resume; firing in `Ending` also clears
   `keepOverlay_` via `close()`, converting a switch into a
   finish. In Between the fire is suppressed but the deadline is
   not: `nextDeadline()` (`:762-774`) still returns the unplug
   deadline, so a disconnect recorded before/during Between leaves
   a past deadline the shell can only busy-wake on until the 20 s
   switch timer or `nextGame` resets the watch. The watchdog has
   the dual problem in `Ending`/close-ladder: it resets and
   restarts the overlay (`:746-752`) while the game is already
   ending, and `finish` must then stop the fresh overlay,
   delaying exit by up to `overlayStopMs`.

6. **Verb guards check the game state for some verbs and not
   others; stopping is not a state verbs respect.** `verb` refuses
   only `done_` (`:465-468`). While `stopping_`/`Gone` it still
   accepts `freeze sleep` (adds the sleep reason, emits
   `CgroupFreeze`, answers `frozen sleep`; `exitNow` never thaws),
   `thaw sleep` (resets the watchdog beat even if never asleep),
   `lease` (hands the old game's lease, `hasLease_` is never
   cleared by close/finish/nextGame), `path` (sets drawn, emits a
   miss record after finish), `overlay-reset` (SIGKILLs the child
   `finish` is waiting on), `rescue-active`, and `heartbeat`
   (re-arms a watchdog `onTick` will not service while stopping).
   `pause`/`ra`/`park`/`close keep` do check state; the rest rely
   on peers not sending them, which the shell review already
   showed is a uid-wide population.

7. **Per-game state is reset by enumeration, and the enumeration
   misses fields.** `nextGame` resets ladder, run state, unplug,
   drawn, path, pid, `mainExited_` — but not `closedStep_`,
   `sessionClose_`, `hasLease_`, `exitStatus_`, `terminations_`,
   `killPending_`, or the watchdog. Concrete: game 1 closes
   gracefully via `close keep` (`closedStep_=Graceful`), switch,
   session sends `close` before `spawned` (`sessionClose_=true`,
   pending), spawn fails — `finish` (`:419-433`) reports
   `closed graceful` for a game that never spawned, because
   `closedStep_` still describes game 1. `terminate` has the
   sibling: SIGTERM during a switched `Starting` finishes with
   `exitStatus_` (0), where spawn failure, overlay exit, watchdog,
   and Between SIGTERM all report switch-failed (4); and SIGTERM
   while already stopping does not accelerate the child stop.

8. **A failed park disarms the watchdog for a hung overlay.**
   `park` disarms the watchdog at the verb (`:563`) and `onTick`
   suppresses it while park-pending; `parkFailed` (`:655-663`)
   replies and thaws but does not re-arm. If the overlay hung
   after sending `park` — menu shown, no more heartbeats — nothing
   ever resets it; recovery depends on the hung overlay resuming
   heartbeats. The same disarm-then-trust shape is in
   `overlayExited`/`resetOverlay`, where it is at least paired
   with a restart.

## Medium

- **Sleep and park freezes compose without a rule.** `park` while
  the sleep reason already froze the cgroup succeeds off the
  sleep freeze (no new `CgroupFreeze` act, `checkCgroup` reads
  frozen), `thaw sleep` then answers `thawed sleep` while park
  still holds the freezer, and `unpark` while sleep is held
  answers `unparked`, restarts children, and hands out the lease
  with the game still frozen. `freeze sleep` with no cgroup, or
  in Between/Gone, still answers `frozen sleep` in the core; only
  the shell's string-matching (shell review) can turn it into
  `freeze-failed`. `finish` discards `dropHolds(false)`'s acts
  (`:414`), so a sleep/park-frozen cgroup is left frozen for
  whoever reuses it; a later `thaw sleep` in a fresh core emits
  no thaw act because its reason set is empty.
- **Event identity is trusted, not checked.** Duplicate
  `overlayExited` counts a second crash and reschedules (and a
  stray exit with `setup_.overlay=false` schedules an overlay the
  setup disabled, which `onTick` then starts unconditionally,
  `:753-754`; rescue likewise). Duplicate `overlayStarted`
  overwrites the pid. `gameSpawned` accepts pid ≤ 0 into
  `Running`. `cgroupEmptied` in `Running` finishes the launch
  though the main process may have migrated out of the cgroup,
  and `gameExited` in `Starting` is dropped, so an exit reported
  before `spawned` with no cgroup hangs supervision. The shell
  contract makes most of these unreachable today; the core has no
  generation or pid check to catch the day it doesn't (the shell
  review's stale-pidfd case is one such day).
- **`start()` has no guard.** A second `start()` re-spawns overlay,
  rescue, and game and rewrites the launch keys; verbs before
  `start()` are accepted into the same state machine. One caller
  today, no contract enforcement.
- **Config values are hard-coded in log text.** "failed 5 times
  in a minute" (`:127`, `:163`, `:197`, `:229`), "between games
  for 20 s" (`:725`), "no heartbeat for 2 s" (`:751`), and
  "disconnected for 2 s" (`:756`) ignore `RespawnConfig`,
  `betweenMs`, `heartbeatMs`, and `unplugMs`; retuning config
  makes the log lie. Park timings are compile-time constants
  while every other timing is config.
- **`status()` is an incomplete diagnostic.** No stopping,
  keep-overlay, switched, drawn, lease, unplug, watchdog deadline,
  or between deadline; `game=` keeps the dead game's pid after
  exit/finish (only Between/nextGame clear it); rescue fields
  vanish entirely when `rescueOn()` is false even if a stray
  rescue state exists.
- **Android-shaped keys live in the Linux core.**
  `init.svc.nano-rescue` and `sys.gammaos.nano.rescue_active`
  (`StageCore.h:66-71`) are written by name here; the `SetKey`
  act is a seam for transport, not for naming, so the shared-core
  rule (platform differences behind seams) is only half kept.
- **Overlay/rescue child logic is duplicated with divergent
  details** — started/exited/stop/park/give-up/status in six
  places, differing in path-none, svc/active keys, Between
  fatality, and hold. Findings 2 and 4 are both divergences a
  single child-slot type with hooks would have made visible.
- **No-op verbs answer `ok`.** Close in Ending/Gone, resume of an
  unheld reason, heartbeat-off when unarmed, duplicate
  freeze/thaw, reset of a dead overlay (finding 2): the reply
  grammar cannot distinguish "done" from "nothing happened",
  which is the same success-without-commit shape as the act
  failures in the shell review.

## Cleared

Overlay started parked before spawn; rescue svc/active keys
followed on exit and cleared when the menu was up; deliberate
overlay restart at once vs crash backoff; Between finishing the
old ladder so its kill deadline cannot fire mid-switch; close
before spawn pending and applied at `gameSpawned`; park deferred
reply ordering (Reply before child SIGTERM, serve-sock before
unpark thaw); `nextGame` display refusal leaving Between intact;
watchdog firing in Between/switched-Starting ending the switch;
give-up writing `path=none`; finish waiting for starting children
with a bounded exit; `close now` clearing a prior session-close
report; `path none no-hook` not counting as drawn; lease refused
while parked; freeze/thaw/unpark refused from stage.sock in the
core; sleep reason surviving `resetForNext` so a sleep in Between
still thaws the new game.

## Refactors, leverage order

1. Make phase explicit: one enum (Starting/Running/Ending/
   Between/ParkPending/Parked/Stopping/Gone) or park as a
   sub-state with named transitions, and a per-game struct that
   `nextGame`/`enterBetween` reset wholesale instead of by field
   enumeration (findings 1, 6, 7).
2. One child-slot type for overlay and rescue owning
   starting/running/parked/gave-up, with the divergent keys and
   Between fatality as hooks; fork results carry a generation so
   stale/duplicate reports are dropped, and a child landing while
   parked is stopped by construction (finding 2).
3. Verb guard table: each verb declares the phases and peer class
   it is valid in, checked in one place; no-op outcomes get
   distinct replies (findings 6, medium).
4. Key ownership: a launch token/generation on the display,
   drawn/start, path/layout, and rescue keys, cleared only by
   their owner; park/unpark save and restore the full key set
   including `start_ms` and `path=none` (findings 3, 4).
5. Deadline registry: a timer that is suppressed in the current
   phase reports `kNever` (unplug in Between, watchdog while
   parked), and timers declare the phases they may fire in
   (finding 5).
6. Re-arm or hand off the watchdog on park failure; derive log
   numbers from config; complete `status()` or drop it as a
   diagnostic contract (finding 8, medium).

## Gaps

Static plain-text review only: no build, probe, E2E, or device
run (local execution-risk check barred compiling/running the
checkout; not bypassed), so the compositions are code-traced, not
reproduced. Tip assessed by blob diff, not re-reviewed whole.
Whether the session can actually send `close keep`/`unpark`/
freeze in the parked and stopping sequences, and whether cgroups
and property keys are reused across launches, decides several
findings' production reach; the core accepts the sequences either
way. Shell behaviour cited from the prior `Stage.cpp` review, not
re-read whole.
