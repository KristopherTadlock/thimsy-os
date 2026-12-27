# Adversarial review: `linux/src/thimsy-session/src/modules/DualScreen.cpp`

Queue base `373eaef6` (397 lines, review #444). At `linux-next`
tip `ee99a5853` the target gained 6 lines (planes a program left
turned are uprighted in `release`, CU-TURN-11; `dual_screen_test.cpp`
+16). No finding below is touched by that delta; all stand at tip
(verified by diff). Review only — no fixes, no merges.

Deduped against prior PR #160 reviews: `tests/dual_screen_test.cpp`
(one candidate per choice, command dialect, hotplug settle asserted
by construction, lease failure arms unpresentable in the fake,
probe shapes sampled once, two-panel/Dual-Stack dialect, trial
self-oracle), `tests/unit/test_dual_screen.py` (extraction and
dialect sampling), `nano/platform/linux/SecondScreenSeam.cpp`
(failure never feeds back into `poll()`, failed canvas cached,
lease fd trusted as-found, teardown assumptions),
`nano/platform/linux/display/Display.cpp` (splash/output latches,
fire-and-forget properties) and the display-route tests
(`connectedConnectors`/`listedOutputs` shapes). Those are noted
where verified, not re-filed; the findings below are the session
module glue's own mechanisms.

Evidence: full read of the target, `modules/DualScreen.h`,
`core/DualScreen.h`, `modules/DisplayRoute.{h,cpp}` (the shared
`listedOutputs`/`connectedConnectors`, its poll and its
hold-while-game-runs rule), `core/Module.{h,cpp}` host semantics,
the Launch module's `launchFds`/`decideKeep`/`failStart` arms,
`modules/ShaderPreload.h`'s plan, `libthimsy` `kms.h`/`kms.cpp`
lease arms, and `tests/dual_screen_test.cpp`. Built
`dual_screen_test` alone from a base extract (extract removed
after): **36/36 passed** (plain `-O1`; the Makefile's
prlimit/ASan compile stalls under this VM), plus 7 probe tests
added to the extract copy, all passing as written — i.e.
confirming the behaviour in findings 1, 2, 3, 4, 5 and 6.

## Verdict

The shape is right: the arrangement rule is pure and shared
(`core/DualScreen.h`), the connector facts and settle parsing are
shared with DisplayRoute, the hook gate reuses ShaderPreload's
own plan so the two cannot disagree, partial lease failure
revokes what was made, and a trial is ended before a launch's
leases are planned. The weak seam is that the module publishes an
arrangement and a capability as if they were settled facts, then
never reconciles either with the world again: the arrangement
moves under live leases, the probe's one-connector verdict is
latched for the boot in both directions, a device that needs
connector polling gets none here, and the published keys are a
cache the store is assumed to mirror.

## Findings

### Medium

1. **The arrangement republishes under live leases; nothing is
   held while a game runs** (`onUevent` `:87-91`, `onKeyChanged`
   `:93`, `onTimer` `:95-102`, `evaluate` `:335-367`). DisplayRoute,
   reading the same connectors, explicitly holds its route while
   `gamePgid() > 0` and applies it when the game ends. This module
   has no such hold and does not even watch the game-pid key: a
   hotplug settle, a `persist.gammaos.display.mode`/`main` change,
   or Nano naming a different menu panel during a launch
   re-evaluates and rewrites `main_now`, `second`, `second_id`,
   `panel_second` and `panels_split` while the two leases they
   describe are still out. Unplugging the monitor under a game
   clears `second`/`second_id` although the overlay's lease of
   the panel is still valid — the seam's `poll()` then reports
   the second screen off and the Control Center is torn down on
   the one screen that still works. Flipping the persisted main
   mid-game swaps `main_now`/`second` against the leases the
   game and overlay actually hold, and DisplayRoute applies the
   new main to Nano when the game ends. Probe-confirmed: after a
   launch, unplug + hotplug leaves `main_now=""`, `second=""`
   with `leased="HDMI-A-1 DSI-1"` and both leases live. The
   test review noted hotplug-under-lease is unpresented; this is
   the module behaviour that leaves unpinned. Fix: hold the
   published arrangement while leases are out (facts may move,
   as DisplayRoute's do), and publish the settled arrangement
   at `onLaunchEnded`.

2. **The Main Screen gate is the game-pid key, not the lease, and
   the answer is computed from stale state** (`onRequest`
   `:105-122`). `answerMainCommand` is told a launch runs only
   when `ctx.gamePgid() > 0` — a store key the stage sets after
   spawn and clears between games in a switch. A `dual-main:try
   panel` that lands after `launchFds` has leased both screens
   but before the pid key is set (or in the between-games
   window) is answered `ok`: the trial starts, `main_now` flips
   to `panel` against the monitor lease the game holds, and
   15 s later the trial timer flips it back, both under the
   running game — exactly what ending the trial in `launchFds`
   exists to prevent. `keep` in that window persists `panel`
   mid-game (keep/revert are never launch-gated in the core
   rule, and the module adds no gate of its own). Separately,
   the answer uses `published_.active` from the last evaluate,
   and `evaluate` runs only after the answer: unplug the
   monitor inside the settle window and `try panel` answers
   `ok`, starts a trial that the same call's evaluate then ends
   as no-longer-arranged, and the following `keep` answers
   `error:trial` to a prompt Nano was told to show; `try
   monitor` in the same window persists `monitor` although the
   screens are not arranged, instead of `error:dual`. Both arms
   probe-confirmed. Fix: gate on `!leases_.empty()` (and the
   launch the host is holding) as well as the pid key, and
   evaluate before answering so the answer and the published
   state are the same fact.

3. **The probe's verdict is one connector, latched for the boot,
   and launch failures never feed back** (`probe` `:291-328`,
   `start` `:74-81`, `launchFds` `:124-127,169-180`). The probe
   leases the first connected connector it finds (else the
   first) and publishes `sys.thimsy.display.leases` once: only
   an unopenable card and `SET_MASTER`/`EBUSY` are "no answer".
   A `readCard` failure, a revoke failure (the lease fd and card
   are closed right after, so the kernel revokes anyway), a
   non-EBUSY `SET_MASTER` refusal, or that one connector being
   unleaseable while another is fine — probe-confirmed with the
   panel's encoder driving no CRTC and HDMI leaseable — all
   publish `"0"`, and nothing ever re-probes while the key
   holds a verdict: a respawned session with Nano running
   trusts it as-is, with no card identity attached. The mirror
   arm is worse: the probe succeeding on the panel says nothing
   about leasing both screens, and when `planLeases`/
   `createLease`/`takeCard` then fails at every launch (the
   shared-CRTC card the suite itself presents), the failure is
   logged and dropped — `dual="1"`, `main_now` and `second`
   stay published, Nano keeps showing the Dual Screen row and
   lighting the second screen at home, and every game silently
   runs one-screen with no overlay lease. Probe-confirmed.
   Fix: treat only a lease refusal as a `"0"` verdict (the rest
   retry like EBUSY), probe a connector the arrangement would
   actually use, and let repeated launch lease failures
   downgrade or re-probe instead of latching the capability.

4. **`outputs.poll_ms` is honoured by DisplayRoute and ignored
   here** (`declare` `:56-61`, `start` `:63-83`). DisplayRoute's
   header documents devices whose HDMI sends no HOTPLUG uevent,
   for which device.json sets `poll_ms` and the connectors are
   re-read at that rate. This module reads `settle_ms` from the
   same `outputs` object but not `poll_ms`, watches only
   mode/main/panel-main, and re-reads connectors only on a drm
   uevent or those keys. On a poll device the dual arrangement
   is therefore frozen at whatever start found: plug a monitor
   in after boot and Dual Screen never arranges (DisplayRoute
   routes Nano to it, `main_now` stays empty); unplug it and
   the arrangement, the second screen and a running trial all
   stay published until an unrelated key changes. Probe-
   confirmed with `poll_ms: 1000` in device.json: 10 s after
   unplug, `main_now` still reads `monitor`. A lost uevent
   (netlink `ENOBUFS`, acknowledged in the io layer) strands it
   the same way on any device. Fix: share DisplayRoute's poll
   (same timer, same clamp) or watch a key DisplayRoute already
   republishes on its poll.

### Medium-low

5. **Published keys are a cache the store is assumed to mirror;
   every `set()` result is ignored** (`evaluate` `:347-360`,
   `onRequest` `:109`, `publishProbe` `:330-333`, `release`
   `:281-284`). `evaluate` writes only when the arrangement
   differs from `published_`/`panelsPublished_`, and updates
   the cache whether or not the writes landed. A key overwritten
   or deleted by another writer, or a failed write (full or
   vanished store folder), is therefore never corrected until
   the arrangement itself changes — probe-confirmed: writing
   `main_now="bogus"` externally survives the next evaluate.
   DisplayRoute's `setKey` beside it compares against the store
   and logs failures; this module does neither, for any key:
   a failed persist write in `keep` is still answered `ok`,
   the trial ends, and evaluate flips `main_now` back to the
   monitor Nano was told it had kept away from; a failed
   `leased`/`leases` write leaves the log and the keys
   disagreeing with the leases actually out. Fix: one checked
   publish helper (compare-with-store, log on failure, cache
   only what landed), as DisplayRoute has.

6. **The facts are every card's connectors; the leases are
   card0's** (`evaluate` `:342`, `cardPath` `:240`,
   `kDualCardPath`). `connectedConnectors` merges
   `/sys/class/drm` across cards by name — connected if either
   card's same-named connector is — while `takeCard` opens the
   fixed `/dev/dri/card0`. On a device where the panel or the
   listed output enumerates on another card (or a second card
   has a same-named connected connector), the arrangement
   activates on connectors `planLeases` then reports "not on
   the card" at every launch, feeding finding 3's silent
   one-screen fallback with the capability still published.
   Nothing at start checks that the listed output and a panel
   are on the card the probe leased. Fix: scope the connected
   facts to the lease card, or verify at probe time that the
   arrangement's two connectors are on it and say so in the log
   when they are not.

7. **A no-lease launch still runs under a published two-screen
   arrangement** (`launchFds` `:143-163`, `gameEnvironment`
   `:221-229`). For a Wayland, hook-off, safe-mode or
   missing-ABI-copy game — and for the plan/create failures of
   finding 3 — the module returns no descriptors but leaves
   `main_now`, `second` and `second_id` arranged: the overlay
   is told a second screen exists and gets no lease to draw on
   it, and the game opens the whole card itself with no
   `THIMSY_OUTPUT` from this module naming the main screen it
   was supposed to get (the safe-mode test enshrines the empty
   environment). "Runs as on one screen" is the comment; what
   is published says two. Fix: publish the fallback for the
   launch's duration (or at least clear `second`/`second_id`
   while no overlay lease is out), so Nano, the overlay and
   the game agree on how many screens the launch has.

8. **Trial and arrangement state live only in the module, and
   `stop()` clears none of it** (`stop` `:85`, `start` `:63-83`,
   `trialOpen_` `:379`). A session respawn during the 15 s
   trial loses it: the new instance force-publishes `main_now`
   from the persisted value while Nano's Keep prompt is still
   counting down, and `keep` then answers `error:trial`. A
   respawn during a launch clears `leased` at start (right —
   the leases died with the old session) but, Nano not running,
   immediately probes and takes master of a card whose game
   has just lost its leases. And `stop()` releases the leases
   but leaves `dual`/`main_now`/`second`/`panels_split`
   published as they were until the next session's start
   force-evaluates, so anything reading the keys while the
   session is down sees an arrangement nobody is maintaining.
   Fix: persist the trial's deadline (or end the trial
   explicitly on respawn and say so), and clear the arrangement
   keys in `stop()`.

### Low

9. **Silent configuration fallbacks, and a hardcoded Nano
   capability.** `panels.count` outside 1–2, non-integer or
   missing all become 1 with no log (`:70-71`) — a three-panel
   device silently loses the split, and which panel is "the"
   panel falls back to lexicographic connector order in the
   core rule. `settle_ms` negative clamps to 0 (`:66-69`),
   defeating the settle the value exists for; non-integer is
   ignored. `kNanoTwoScreens = true` (`:48`) asserts Nano's
   two-screen home from the session's build, not from anything
   Nano publishes, so a session/Nano version skew publishes a
   capability and an arrangement the installed Nano cannot
   draw. The uevent filter (`:88`) accepts any drm
   add/remove/HOTPLUG from any card, and each one moves the
   settle timer, so a flapping connector defers evaluation
   indefinitely with the old arrangement published. Small
   latches: `r.arg` and the game's definition/display/hook are
   logged verbatim (newline-shaped log lines from whoever can
   send a request); the EBUSY retry keys off the substring
   `"SET_MASTER"` in the error text plus a bare `errno` the io
   seam does not contractually preserve; `release` logs "the
   leases are revoked" even when revoke/drop-master failed
   (closing the lessor fd is what actually guarantees it);
   `mainNow_` is not cleared in `release` (harmless today only
   because `gameEnvironment` gates on `leases_.size()`);
   a `secondOutput`-only change publishes silently.

## Cleared

- Declarations match the header's contract (verb, drm uevents,
  the three watched keys); `listedOutputs` is read once with
  DisplayRoute owning the left-out logging.
- Trial handling at launch: ended and timer cancelled before
  the leases are planned, for every game shape, so the timer
  cannot move the main screen under a lease (the request path
  of finding 2 is the hole, not this one).
- Hook gating: display/hook/safe-mode/ABI all refuse leases
  before the card is taken, reusing ShaderPreload's plan; the
  card is never held master for a game that cannot draw
  through a lease.
- Lease lifecycle: partial create failure revokes the first
  lease and drops master; `release` revokes, closes both fds
  and the card, clears `leased`; a launch that fails to start
  reaches `onLaunchEnded` and releases; Keep Running excludes
  a launch that already has Dual Screen's lease.
- Probe retry arms that exist are right: unopenable card and
  EBUSY publish no verdict and retry at the first launch.
- Dual-Stack: one lease of both panels, `below_`/`THIMSY_OUTPUT_BELOW`
  set together, overlay gets none; panels-vs-dual precedence
  (dual wins, panel split cleared) is consistent in evaluate
  and launchFds.
- Tip's plane-uprighting runs after the lease fds close and
  before drop-master, only when leases were out.

## Refactors, in leverage order

1. Hold the published arrangement while leases are out;
   publish the settled one at launch end — finding 1, and half
   of 7.
2. One checked publish helper shared with DisplayRoute
   (compare-with-store, log failures, cache what landed) —
   finding 5.
3. Probe verdicts that can be revised: transient failures
   retry, launch lease failures feed back into the capability
   — finding 3, and the visible half of 6.
4. Share DisplayRoute's connector poll and settle parsing
   instead of copying half of it — finding 4 and the settle
   clamp in 9.
5. Gate Main Screen commands on lease/launch state and
   evaluate before answering — finding 2.

## Gaps

- No device, card, Nano, overlay or game run; lease, master
  and hotplug behaviour are from the kernel contracts in
  `kms.h`, the fake card and the callers as read.
- The suite was built plain `-O1`, not sanitized: the
  Makefile's prlimit-wrapped ASan compile stalls under this
  VM's ptrace, and the sanitized build was not waited out.
  Probe tests ran in the extract copy only.
- Whether the stage sets the game-pid key before any
  `dual-main:` request can arrive, and who besides Nano can
  send one, are session/stage contracts read only at the
  module boundary.
- Tip delta verified by diff, not by building the tip suite.
