# Adversarial review: `linux/src/thimsy-padd/src/core/Router.cpp`

Reviewed at queue base `373eaef6` (1,107 lines). Current linux-next
`5567085d` changes it +13/−7 (browser cursor-toggle toast in `emitPad`,
`NanoKeepRule.h` replacing `pkg_list.h` in `goHome`, `browser_.setConfig`
dropped from `applySettings`, one comment); none of the findings below
is fixed by that delta. PR #164 (`af0ddc04`) touches it comment-only
(drastic→native). Review only — no fixes. Static review; no code
executed, no device run. Deduped against the padd `main.cpp` review
(dangling `rumbleLast_`, blocking profile reads, unbounded drains/tap
clients, same-`eventN` replug, built-in name-match spoof, `present()`
exit, mouse-device creation failure invisible to Router, no test links
the daemon TU), the chords-test review (multi-edge batches, mid-hold
config, `controllerGone` partial resets) and the main adversarial
review (tap-socket pad-steal, unauthenticated session request,
processing-time chord timing); extensions are marked.

## Architecture verdict

The seam is right and is the best thing in the file: `Router` is the
hardware-free decision half, `RouterHost` is the daemon/replay boundary,
and the shared rules are genuinely shared — `PlayerPlan`
(`nano/NanoPadMerge.h`), Back-hold (`NanoBackHold.h`), two-finger tap,
rumble route — with `static_assert`s pinning the protocol keys to
Nano's. The replay drives the same object the daemon runs, and coverage
is broad: 20 trace goldens, `router_lease_test` (35), dock-wake and
mouse-mode Router cases, 400+ shared player-plan steps.

The weaknesses are duplicated state domains inside one 1,107-line
god-object: `PlayerPlan` vs `PadRec.player/merged` vs the host's slot
player; player number reused as controller identity for chords,
buttons, StartSelect and pad taps; Browser and Mouse each mirroring
pad state while consuming sequentially; store-derived caches
(`mouseWanted_`, `bindings_`, `browserInFront_`, `asleep_`,
`profilesGame_`) refreshed only in `applySettings`; launch identity as
a pid string; tap client identity as a bare fd. Lifecycle ordering
(`begin` → scan/present → `padReady`, single `attachPad`) is enforced
by callers, not by Router. Most findings below are one of those
duplications disagreeing at a transition.

## High

1. **Browser/Mouse handoff desynchronizes pad axes — stuck deflected
   axis.** `emitPad` filters sequentially browser→mouse (`:37-41`), so
   while Browser Mode is active it consumes pad keys/axes and Mouse
   Mode never observes them. Transition outputs bypass the other
   filter entirely: `updateBrowser()`/`updateMouse()` send
   `setActive` output straight to `host_->padEvents` (`:43-75`), in
   that order from `runActions` (`:962-963`). Mouse on, stick
   deflected, browser comes front: Browser `setActive(true)` centres
   the Pad axis, then Mouse `setActive(false)` re-emits its remembered
   deflected axis. Final Thimsy Gamepad axis is deflected while
   Browser Mode runs; releasing the stick is consumed by Browser, so
   the axis stays stuck until a later mode transition. Reverse
   direction: Browser on, stick moved, menu opens (intercept turns
   Browser off, Mouse on): Mouse turns on with stale axis/held state
   from before Browser Mode and can tick pointer motion from a stale
   deflection under the Quick Menu. No trace covers Browser Mode
   through Router, and the shared-device test has no held axis.
   Root cause: two modes mirroring the same pad state with sequential
   consumption; `setActive` outputs need feeding through (or state
   transfer to) the other mode.

## Medium-high

2. **Mouse combo toggles after the pad is gone or the gate closes.**
   The Select+R1 combo is evaluated only on hook edges (`:77-82`);
   `allowed` (bindings, launch, not-browser) is checked in
   `comboKeys`, but `takeToggle` checks only elapsed time, and
   `updateMouse` (`:43-47`) toggles without rechecking the gate.
   Merged pad holds Select+R1 then unplugs/unmerges/is reassigned
   before 2 s: `stopMerge` notifies chords/buttons/StartSelect via
   `keysGone` (`:386-392`) but not `mouse_.comboKeys`, so no release
   edge clears the held state and the deadline toggles Mouse Mode with
   the pad gone (same if built-in held one button, merged pad the
   other). Bindings off / game ends / browser fronts mid-hold: no key
   edge, toggle still fires — bindings-off is worst, since
   `applySettings` writes the mouse switch `"0"` (`:508-513`) and the
   combo deadline then flips it back to `"1"` while bindings remain
   off. Distinct from the chords mid-hold findings: this is the
   MouseMode hook consumer omitted from gone/gate handling.

## Medium

3. **Built-in source removal is treated as key releases, not "gone".**
   `dropSource` (`:163-171`) calls `merger_->dropSource(source, &out)`
   without the `gone` out-param `stopMerge` uses, so held keys flush
   through the hook as releases. A source node failing while held can
   summon (function-button release as tap), fire the Back action, or
   fire a Custom Button Action short-press on removal. External
   mirror/merged removal explicitly avoids this (`stopMirror`
   `controllerGone` before drop, `:343-356`; `stopMerge` `keysGone`,
   `:386-392`); built-in source drop is the asymmetric path. It also
   never calls `dockWake_.padGone(dockPadBuiltIn(source))`, unlike
   external `padLeft`, so a waking press on a source that
   drops/reattaches can have its next release swallowed. Only trace
   drop is a home-key node with no game.

4. **Mirror-creation failure during a move is non-atomic and loses an
   existing pad.** `PlayerPlan` is mutated before `applyChanges` runs
   (`:280-292`); if `createMirror` fails in `startMirror`
   (`:305-314`), Router does `plan_.leave(id)`, forgets the pad and
   `abandonPad(id)`, then continues applying the other half of a swap.
   For a new arrival abandon-to-games is documented; for merge-off or
   reassignment of an already-working pad, a transient uinput failure
   loses that pad until replug while the swap partner still moves. No
   rollback to the old mirror/merge place. The failure paths are also
   untested at Router level: replay `createMirror`/`padState` always
   succeed, fake hosts that return `createMirror=false` never arrive
   a pad. Secondary: `attachMergedNow` silently returns if
   `attachMerged` fails (`:365-368`), leaving plan/PadRec saying
   merged while the merger has none and merged events are dropped
   (`:197-204`) — unreachable with Router's always-merge-room merger,
   but the state machine has no recovery; `padState()` failure skips
   the adopt sync (`:330-336`, `:371-375`), leaving held keys/axes
   unknown until re-press.

5. **Pre-`padReady` daemon order is essentially untested.** Replay and
   fake hosts do `begin→attachPad→padReady→padArrived`; the daemon
   scans/arrives external pads before `present`, and if a required
   source is missing runs epoll with mirrors/merged pad/tap/control
   before `attachPad/padReady`. Untested: mirror creation/events
   before settings/pad, merged events dropped before
   `attachMergedNow`, summon/lease before pad, `applySettings` with
   no merger, publish before player 1 ready, held built-in sync in
   `present` before `padReady`. `attachSource` (`:127-129`) is never
   called by replay and doesn't refresh `builtInKeys_`/stick-clicks
   or the mouse/browser right-stick choice for a late source:
   `stickClicks()` is frozen at `attachPad` (`:100-111`), so a
   pass-through source missing at present-timeout gets L3/R3 assumed;
   if the real pad has no stick clicks, the L3+R3 combo is selected
   and the Start+Select fallback is lost.

## Medium-low

6. **Queued actions execute after intercept opens in the same call.**
   `tick` queues chord and hotkey outputs before `runActions`
   (`:550-562`); `runActions` processes summons first, then
   `runButtonActions` and `flushHotkeys` (`:882-958`).
   `setIntercept(true)` clears button presses in progress but not
   already-queued `fired_`; `hot_.menuOpened()` does not purge
   already-queued `hotOut_`. A same-tick key-sequence tap plus summon,
   or a button-action release in the same batch as a summon, executes
   after leases are given and the summon record sent: Thimsy Keys
   taps, PadTap, shell/OpenApp/Set steps all run under the menu. The
   press predated the menu; emission after intercept breaks the
   isolation the lease provides.

7. **Per-app button rules are not gated on a launch running.**
   `applySettings` reads button rules for whatever
   `sys.thimsy.game.definition` currently says (`:515-517`), while
   `followGame` explicitly blanks the definition when no launch
   exists (`:745-750`). If pid keys clear before definition, definition
   is written before pid, or definition is stale after a session
   crash, the previous/next game's per-app rules replace global rules
   at home — including shell/OpenApp actions — until another settings
   change. Router already distrusts definition-without-launch for
   hotkeys; button rules should do the same.

8. **Sync paths bypass dock wake and adoption.** Events are gated by
   dock wake (`:140-151`, `:190-205`) but `syncSource`/`syncExternal`
   are not (`:153-161`, `:219-232`). A `SYN_DROPPED` resync while
   dock-armed can deliver a held press DockWake dropped, reaching
   game/menu and arming chords. Built-in/external sync is also
   non-adopt, unlike mirror/merge arrival: a function button held at
   hotplug/`present` becomes a fresh press whose release can summon.
   External/mirror/merged dock wake itself is untested in Router
   (dock-wake Router cases are built-in only).

9. **StartSelect is not seeded on adopt, and "one pad" is really one
   controller.** The hook sees only `rest` edges (`:83-89`);
   arrival/reassignment/merge adopt suppresses held Start+Select
   unseen, so holding both across arrival or a player move turns the
   LED off until re-press. Conversely built-in Start + merged-pad
   Select counts as together, since both are controller `kBuiltIn`,
   despite StartSelect's "on one pad" wording.

## Low

10. **Handle generation can collide across a fast restart.**
    `begin` seeds handles from `(seconds % 1000) * 1000` (`:401-418`);
    a restart within the same monotonic second, or exactly 1000 s
    later, reissues the same first handles, contrary to the "started
    again later gives other handles" comment and the header's
    never-reused wording. `lastAssign_` blocks the pre-restart request
    value, but a new request made from Nano's stale row/handle after
    restart can act on a different pad that received the same handle.
    Wrap at `kHandleSpan` likewise reissues departed handles after 1M
    arrivals. Tests cover only immediate non-reuse and a 5 s start.

11. **Mode/trigger transitions apply after settings flushes.**
    `applySettings` flushes merger/mirrors, then applies merge/assign,
    and only in trailing `runActions` propagates the trigger chord and
    updates Browser/Mouse (`:489-547`, `:956-963`). With coalesced
    settings changes — trigger chord becoming allowed plus a
    swap/xform change or reassignment, Browser/Mouse becoming active
    plus a flush-causing change — one batch can reach the game/new
    mirror before the gate/mode rests or consumes it. Same ordering
    class as finding 1, narrower window.

12. **Tap-request contract is looser than documented.**
    `tapRequest` auto-inserts unknown clients into `tapClients_`
    (`:705-743`), so a refused or key-only request makes that client
    lease-eligible on the next summon; embedded NUL (`"key 30\0junk"`)
    is accepted because parsing goes through `c_str()`/`strtol`. Low
    impact — the same client could send a valid request — but it is a
    contract mismatch, and client identity is a bare fd with no
    generation, so fd reuse without `tapGone` inherits leases.

13. **Coverage/contract thin spots.** No fake host overrides
    `deadline`; replay ticks exactly at each deadline and settles
    store writes synchronously, while the daemon coalesces store
    changes and can tick late once — deadline values/order, late-tick
    batching, and rapid park-resume/switch where the intermediate
    empty pid is never observed by `followGame` (`:745-795`) are
    untested; `keep_running` is read in `followGame`/`goHome` but is
    not a watched key, so its change alone doesn't wake
    `applySettings`. Button-action Router coverage is built-in-centric
    (mirror `emitTo`/`playerHolds`/`deviceCode`, stop-mirror tap
    release, reassignment mid-tap, `openApp` no-stage branch
    uncovered). Rumble edges thin: Direct naming an unmerged pad,
    duplicate names, merged pad without `FF_RUMBLE`, sync/adopt press
    not updating `lastPressed_`. `Router::assign` has no caller and
    bypasses `lastAssign_` tracking; `clearPlayers` and
    `setBrowserLowMemory` have daemon callers but no Router test.
    Launch identity is a pid string with no expiry: pid reuse is
    treated as a parked launch resuming, releasing/suppressing held
    keys into a different game.

## Checked / cleared

- Lease-before-summon ordering, last-lease-off, emergency/go-home
  lease drop and overlay reset, action-after-thaw, profile
  read-once/switch, Back-hold recovery and Keep Running basics,
  two-finger gating, resumed-launch release — direct test/golden
  evidence.
- PlayerPlan swap ordering (give-up before take), failed-mirror later
  changes skipped by the `pads_.count` check, lights before publish,
  assign stale/unknown-handle no-op, earlier padd's request ignored
  via `begin`, merge-off player 1 refused, publish truncation to the
  store limit, merged pad published separately.
- Adopt semantics on arrival/move, `controllerGone`-before-drop for
  mirrors, `keysGone` for the merged pad, row-press suppression;
  `gameWithoutStage` in the chord config covers the no-stage game
  (Router's stage-only `setGameRunning` is correct in composition).
- Keys/Tap events pass Mouse/Browser filters (dev-gated); synthetic
  Back/PadTap through the filters is consistent with physical-button
  transformation in those modes. PadTap player-holds guard,
  intercept-on/stopMirror tap release, re-tap releases first.
- Deadlines: chords, hotkey router, button actions, go-home check,
  mouse/browser and padTaps all included in `nextDeadlineNs()`. No
  unbounded Router-internal queues beyond host-bound pads/tap clients
  (padTaps bounded by controller/code, gone launches capped at 16,
  fired/hot/action queues drained each `runActions`); physical pads
  past player 8 still get mirrors but are unpublished.
- Already filed, cited not re-raised: `mouseDevice`/Thimsy Keys
  creation failure invisible to Router and store-`set` failures
  ignored (padd-main #11 and verdict); tap-client unboundedness and
  tap-socket trust (padd-main #3, main adversarial); chord timing
  processing-time (padd-main #14).
- Question, not a finding: summon-3 `bmap_dev` for a merged pad
  always reports the built-in identity (`:844-855`, `:888-899`)
  because merged/built-in share controller identity — right if
  button-map follows Android's one merged device, wrong if it is per
  physical device on Linux.

## Refactors, in leverage order

1. One pad-state owner for Mouse/Browser handoff: feed `setActive`
   outputs through the other mode's filter, or transfer axis/held
   state explicitly on transition; add held-axis takeover traces
   (Browser Mode has no Router trace at all).
2. Gone/gate notification for every hook consumer: mouse combo,
   StartSelect and dock wake get the same `keysGone`/`controllerGone`
   treatment chords/buttons get, including built-in `dropSource`
   using the merger's `gone` path; recheck the combo gate in
   `updateMouse` before toggling.
3. Transactional place changes: create the new mirror before giving
   up the old place, or roll back to it on failure; make
   `createMirror`/`padState` failure a replay/fake-host case.
4. Purge or re-gate queued `fired_`/`hotOut_` when intercept opens;
   gate per-app button rules on a running launch like `followGame`.
5. Router-level tests in daemon order (pads before `padReady`,
   `attachSource` late, sync under dock wake, mirror button actions),
   a `deadline`-recording fake host, and handle seeding that cannot
   repeat across restarts (boot id / persisted epoch).

## Gaps

Static review only: no code executed, no mutation run, no device run,
no crafted handoff/replug PoC. Coverage claims are by reading tests,
traces and wiring; dedupe is by prior report text. Tip delta from
diff only.
