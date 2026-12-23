# Adversarial review: `linux/src/thimsy-stage/tests/stage_core_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,044 lines, 71 tests). Subject
`src/core/StageCore.cpp` (798 lines) plus its core collaborators. Current
linux-next `b9d9665c` grows this test by 124 lines (5 tests: ladder grace,
three session-close compositions, parked-launch keys) and changes
`StageCore.cpp` +28/−lines; findings below are stated at base, and the tip
tests close part of finding 4's session-close composition. PR #164
(`remove/drastic-runner`, `af0ddc04`) does not touch thimsy-stage.

Deduped against the sibling suites in the same directory (`ladder_test`,
`respawn_test`, `run_state_test`, `protocol_test`, `watchdog_test`,
`io_test`, `launch_info_test` — the collaborators' own rules) and the shell
E2E (`tests/e2e/test_e2e.py`, 27 cases incl. close-between status 4,
SIGTERM close, failed spawn, watchdog reset at shell level). Cited, not
re-raised; what follows is this file's own false confidence: the
composition layer where StageCore glues those collaborators together.

Run evidence: standalone ASan+UBSan build of the base closure (test +
`src/core/*.cpp` + libthimsy libs, repo gtest stand-in): **71/71 passed**.
Twelve subject mutations were rebuilt and run; **all twelve stayed green**
(finding 1). Three compositions were probe-verified against the shipped
header (findings 5–6). CI wiring traced: `tests/run.sh cxx` →
`make -C linux/src/thimsy-stage check` (unit sanitized + E2E); the Makefile
sums each program's "N tests, M failed" line with no floor. The CMake test
build (`THIMSY_BUILD_TESTS`, off by default) is not run by that path.

## Verdict

One of the stronger composition suites in the tree: fake-clock scenarios
with exact boundary ticks (watchdog 2599/2600, unplug 2999/3000, respawn
1999/2000), ordering assertions where order is the contract (overlay
before spawn, thaw before SIGTERM, Reply before SignalOverlay, ServeSock
before thaw), parity-07 closed-step reporting through the sweep-up kill,
rescue/overlay hold separation in both directions, and the park
deferred-answer protocol end to end. False confidence concentrates in
what the scenario style cannot see: timers the shell sleeps on, whole
state-machine arms no scenario enters, and count-only assertions over
action lists whose extra entries nobody checks.

## Medium-high

1. **`nextDeadline()` is almost entirely unpinned, and twelve mutations
   pass 71/71.** The shell sleeps until `nextDeadline()`; the tests drive
   `onTick` directly at hand-chosen times, so a deadline that is never
   reported still "works" here and hangs on device. Only three deadline
   values are asserted anywhere: idle `kNever` (`:374`), park poll
   (`:901`), park kill (`:983`, via `StageConfig().overlayStopMs`,
   symbolic), plus rescue-hold `kNever` (`:482`). Deleting the ladder,
   watchdog and between terms from `nextDeadline()` (`StageCore.cpp:765-767`)
   passes the whole suite — the Between 20 s timer, the heartbeat watchdog
   and every ladder step would simply never wake the shell. The same
   mutation run verified eleven more deletable behaviours, each 71/71:
   switched spawn failure reporting status 1 instead of 4
   (`StageCore.cpp:275`); SIGTERM in Between exiting 0 instead of 4
   (`:733`); overlay fork-failure give-up never writing
   `overlay.path=none` (`:123-128` — only the crash-loop give-up is
   tested, `:321`; the rescue fork-failure give-up at `:175` is likewise
   untested); plain `close` before spawn not pending (`:397` — only
   `close now` before spawn is tested, `:203`); close during park-pending
   not answering the deferred park (`:405`, the overlay would wait on a
   reply that never comes); `unpark` accepted from stage.sock, not only
   the session channel (`:630`); `overlay-reset` in Between respawning
   instead of ending the switch (`:545`); a session `close` followed by
   `close now` still reporting `closed <how>` (`:525` — tip adds
   session-close compositions, this order is not among the named ones);
   `path` in Between counting as the next game's first frame (`:556`);
   `pause` refused while Starting (`:503` — the current allow-and-hold
   behaviour is itself unasserted either way); and the `next` verb
   answering `ok` instead of `error next needs launch.json` (`:532`).

2. **Whole arms of the state machine are never entered.** Terminate while
   Starting (finish immediately, session cleans cgroup, `:729`) and while
   Ending; `close`/`closeNow` verb in Between at core level (E2E covers
   one shell path); watchdog firing in Between or switched-Starting
   (`:757`); overlay exit in switched-Starting (`:142`, only Between is
   tested, `:834`); overlay fork landing while stopping (`:111`, the
   rescue twin is tested, `:704`); spawn failure with the overlay running
   (finish must wait for it — the one spawn-failure test has no overlay,
   `:266`, so immediate-Exit vs wait is indistinguishable); park refused
   while the ladder runs or while park-pending (only Starting and
   no-cgroup refusals, `:990`); `cgroupFrozen(true)` arriving after the
   park already failed or with no park pending; resume/pause in Ending;
   duplicate `gameSpawned`, `gameExited` while Starting, stale
   `cgroupEmptied` in Between. Each is a guard whose deletion or inversion
   no scenario here would catch.

3. **Count-only assertions over action lists; extra actions are free.**
   `stage_test_util.h` counts kinds (optionally num/text); almost no test
   asserts the whole list. A regression emitting an extra `SignalGame`,
   `CgroupKill`, `SetKey` or `ChannelSend` alongside the expected acts
   passes everywhere except the few exact-empty checks (`:213`, `:245`,
   `:892`). The `Running`/`Rescued` fixtures discard `start()`,
   `overlayStarted()` and `gameSpawned()` acts entirely, so start-order
   regressions outside the two start tests are invisible. Log acts are
   filtered by nobody and asserted by nobody. Status is substring-matched
   (`:363`, `:724`): `toggled=`, `ladder=`, `path=`, `heartbeat=`,
   `parked=pending`, `overlay-gave-up=1` are never asserted, and a field
   rename or value change in those passes; the miss record is pinned by a
   35-char prefix only (`:343`), its key suffix unasserted.

4. **No count/skip floor, inherited filter.** The Makefile `unit` target
   sums "N tests, M failed" across programs and fails only on a missing
   line or a failing program; deleting tests from this file, or an
   inherited `GTEST_FILTER` (the stand-in honours it,
   `libthimsy/testing/gtest/gtest.h:509`) emptying the suite, stays green
   in CI. Same class as several sibling reviews; noted once here because
   this file is the composition layer the others feed into.

## Medium

5. **Compositions probe-verified wrong or unguarded, none presented.**
   (a) `nextGame` with `bootMs=0` re-writes the *previous* launch's
   `start_ms` for the new game (`StageCore.cpp:380-391`: `setup_.bootMs`
   only overwritten when positive, then written when positive) — the
   launch guard would measure the new game from the old game's start.
   Tests always pass a fresh bootMs or start from 0. (b) `rescue-active 1`
   on a stage with no rescue answers `ok` and holds the overlay's restart
   forever (`:552`, `setRescueActive` holds unconditionally) — and the
   one test that sends it on a plain stage (`:715`) asserts only the
   reply grammar, enshrining acceptance without the consequence.
   (c) `heartbeat` while parked re-arms the watchdog (`:540` has no
   parked guard; `onTick` suppresses firing while parked), so after a
   long park + unpark the first tick kills the just-restarted overlay for
   a stale beat. stage.sock is not served while parked, so production
   reachability is via a queued/stale packet — the core contract is
   untested either way. (d) `path none` → `path a` → `path none` emits
   the miss record twice (`:556-571` dedupes only consecutive repeats);
   "emits the miss record once" (`:337`) pins only the consecutive case.

6. **Self-oracle constants where the peer has its own copy.** Park timings
   are asserted symbolically (`10 + kParkFreezeMs`, `kParkPollMs`,
   `StageConfig().overlayStopMs`) — retuning the design's 500 ms freeze
   wait passes everywhere; contrast the watchdog/unplug/between tests,
   which hard-code 2000/2000/20000 and would catch a default change.
   Exit statuses are asserted via `kExitDone`/`kExitUnkillable`/
   `kExitSpawnFailed`/`kExitSwitchFailed` symbols, never the numbers
   0/1/3/4 the session and DECISIONS.md read (the launch-guard keys, by
   contrast, are pinned as literal strings, `:732` — the right pattern,
   applied once). `kReasonMenu`/`kReasonRescue` etc. are used
   symbolically on both sides.

7. **Fixture realism.** One game shape (ppsspp/standalone or
   retroarch/retroarch, one ROM path, display always `kms` except the
   refused next), overlay pid 50 / rescue 70 / game 100 throughout, time
   always monotonic from 0 with no same-tick event bursts (exit + verb +
   tick at one `now`), no verb arriving after `done()` (the
   `error the stage is exiting` arm), no `ra` verb while Ending/Between,
   no output replug before the 2 s (Output's own test may cover the
   watch; the StageCore composition — replug cancels the close — is not
   presented), no unplug during Between (the `state_ != Between` guard at
   `:762`), no second terminate while Ending. `betweenStage()` returns
   the fixture by value, relying on StageCore being safely movable —
   true today, unpinned as a contract.

## Cleared

Boundary-exact timing in the watchdog, unplug, respawn and park tests;
closed-step reporting incl. main-exit-before-sweep and no-cgroup;
hold separation overlay↔rescue in all four directions; park answer
ordering and the already-parked refusal; launch-guard key literals;
Between outliving the old ladder's kill deadline; next-game ladder/
run-state reset proven by SIGTERM-not-QUIT; rescue service-state key
following fork/exit/restart; status-4 overlay-exit-in-Between. The suite
genuinely runs sanitized in CI via `tests/run.sh cxx`.

## Refactors, leverage order

1. Pin `nextDeadline()` per pending timer (ladder step, watchdog,
   between, respawn, unplug, park poll/deadline/kill, stopping) — one
   table test; it is the shell's only wake-up contract.
2. Scenario arms for the unentered branches in finding 2, starting with
   terminate-in-Starting/Between, switched spawn failure, fork-failure
   give-ups, and close-during-park-pending (the deferred reply).
3. Exact action-list assertions (or an effects-only exact match) for the
   destructive verbs — close, close now, park, unpark, finish — keeping
   count() for the rest.
4. Count floor in the Makefile `unit` target and scrub `GTEST_FILTER`
   for CI runs.
5. Literal exit-status and park-timing pins beside the launch-guard key
   literals; decide and pin `nextGame(bootMs=0)`, rescue-active without
   rescue, and heartbeat-while-parked.

## Gaps

Static review + standalone sanitized run + mutations/probes at base; no
shell/E2E run, no device, CMake test build not run, tip delta from diff
stat and added test names only, dedupe by sibling-suite and E2E test
names rather than line-by-line reading of each.
