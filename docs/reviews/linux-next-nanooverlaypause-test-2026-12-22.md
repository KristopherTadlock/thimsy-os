# Adversarial review: `nano/test/unit/NanoOverlayPause_test.cpp`

Reviewed at queue base `373eaef6` (1,334 lines, 76 tests) against its
subject `nano/NanoOverlayPause.h` (1,172 lines) and the firmware caller
`nano/platform/firmware/GamePause.cpp`. Test file and header are
unchanged at current linux-next `975da983`; PR #164 (`af0ddc04`)
touches both comment-only (drastic-nano → "native session" wording).
Review only — no fixes. No prior PR #160 report mentions OverlayPause,
so nothing below is deduped away; the generic no-count-floor class
from the test-nano-units review is noted once, not re-raised.
Run evidence: single-file host build from a base archive extract
(stand-in gtest, ASan+UBSan) — 76/76 passed, sanitizer-clean.
Several production behaviours below were probe-verified the same way.

## Architecture verdict

Wiring is unusually strong and the suite itself is strong where it
aims. It runs four times in the CI host job through independent
harnesses (host Makefile twice, CMake/CTest with real GoogleTest,
Python quick tests; Soong presubmit outside GH CI), ASan+UBSan in
three, against the shipped header — closure row
`NanoOverlayPause_test - -` (`nano/build/unit-closure.txt:56`), and
discovery is guarded both ways (`test_nano_sources.py` asserts the
`[test-unit]` list, the Android.bp glob and the closure rows agree),
so it cannot silently drop out. The 27 worker tests pin exact
driver call sequences for the menu/clock two-layer state machine,
fallback, unknown/failed engage and undo, letRun, and retry give-up.

The false confidence is at the edges the pure model cannot see: the
firmware thread that executes the model is compiled by no host test,
the test's own run-loop re-implementation diverges from it, whole
small functions and status-table cells are unpinned, and a few real
queue/worker bugs sit in combinations the fixture never posts
(close of another game, failed abandon undo, clock-layer identity).

## Medium-high

1. **A queued close of *another* game silently eats a resume,
   letRun or pause.** `PauseQueue::take` skips pause/resume/letRun
   whenever *any* close waits: `closeWaits()`
   (`NanoOverlayPause.h:756,835`) never compares targets.
   Probe-verified: game `g` held, untargeted resume queued, then
   `close(other)` — the resume settles with `run=false`, `g` stays
   frozen with the Hold already cleared, recoverable only on a later
   menu cycle. The letRun shape is worse: its ticket settles, so
   `GamePause::letRun` reports success and the caller sends its
   Esc/save to a still-frozen app. Reachable while the worker is
   busy (binder/`am` waits are seconds) with a swap `resumeTarget(A)`
   queued ahead of a Close Game on B.
   `ACloseGoesAheadOfWhatWaits` (`:581`) only ever closes the same
   target. The fix needs more than a target compare in the queue:
   untargeted resume/letRun carry no target and `take(bool held)`
   does not know the worker's held target.

2. **`sentOutcome` is mostly untested and the wire status values are
   purely symbolic.** The test (`:1312-1317`) checks five cells, two
   of them weak `EXPECT_NE(kRetry, …)`. Untested branches
   (`NanoOverlayPause.h:597-610`): suspend `kPartial→kOk`; resume
   `kOk/kNotRunning/kSuperseded→kOk` else `kFailed`; terminate
   `kOk/kNotRunning→kOk`; `kTransport→kUnknown` on all ops;
   `kNoService/kUnsupported/kRefused/kDenied→kFailed`. Mutation
   escapes with real consequences: resume `kSuperseded` → `kFailed`
   keeps the game counted frozen and every later hide retries the
   undo; suspend `kPartial` → `kFailed` engages the fallback on a
   half-frozen app; `kTransport` → `kFailed` drops the resume that
   `kUnknown` exists to guarantee (`:565-567`); suspend
   `kNotRunning/kSuperseded→kFailed` makes `take()` engage a
   lifecycle fallback that fronts the pause activity for a dead app.
   Worse, `status::*` (`:576-586`) is only ever referenced
   symbolically while firmware passes the raw service status in
   (`GamePause.cpp:272`): renumbering `kNotFrozen` 7→8 passes the
   whole suite and breaks the protocol with system_server.

3. **Retry cancellation: most canceller kinds and the
   `scheduleRetry` refusal path are untested.** `cancels()`
   (`:868-882`) is exercised for untargeted resume (`:603`),
   same-game new pause (`:662`) and other-game resume as
   non-canceller (`:632`) — not for abandon, letRun, close-of-same-
   game or pause-of-other-game cancelling, nor close-of-other-game
   *not* cancelling. Deleting `kAbandon`/`kLetRun` from `cancels()`
   passes: a scheduled retry then freezes the game after its exit
   key / during its Esc-save. Separately, `scheduleRetry` returning
   `false` when a canceller is already queued (`:852-858` — the race
   where the resume is posted while the worker is mid-engage) has no
   test; every test call site asserts `true` (`:617,641,669,688`).
   Deleting that loop passes and the retry re-freezes a resumed game.

4. **`raiseTakesMouse` has zero coverage anywhere.**
   `NanoOverlayPause.h:131-144`; no reference in this file or any
   other test. Live callers: `NanoMenuOverlay.cpp:4840`
   (mouse_hold property) and `NanoMenuInput.cpp:3842`. Adding
   Prompt/Toast/Clock (mouse stolen from a mouse-driven game under a
   toast) or dropping Keyboard/ControlCenter (Nano cursor dead under
   its own keyboard) passes the suite.

## Medium

5. **The firmware execution TU is compiled by no host test, and
   `drain()` is a divergent re-implementation of its loop.**
   `nano/platform/firmware/GamePause.cpp` (677 lines: worker thread
   `run()` `:379-425`, binder/`am`/UDP/`/proc`/`kill`/record I/O)
   enters only via the `platform/firmware/*.cpp` glob into
   `gammaos-nano`; no closure row, headless test or platform.mk
   target builds it. The test's `drain()` (`:483-490`) always
   `finish()`es, discards `Outcome`, passes no `nowMs`, never
   `scheduleRetry`s and never touches `nextDueMs` — production
   branches on `outcome.retry`, passes `core_.remembers()`, and
   publishes held state. Mutating firmware to finish unconditionally
   (retry silently dropped, ticket settled, game never frozen) or to
   `take(core_.held())` passes this suite; the wiring is pinned only
   by Python substring checks. No current drain test sets `kRetry`,
   so there is no present false pass — but the first future
   drain-based retry test will pass vacuously. Three tests also call
   `q.take(w.held())` (`:548,567,572`) where production passes
   `w.remembers()`.

6. **Abandon/letRun undo failures are discarded and forgotten.**
   `leave()` (`NanoOverlayPause.h:1124-1149`) ignores the `Sent`
   from `undo()`, then drops and forgets unconditionally, reporting
   `kResumedKept`/`kLeftForClose`. Probe: kept-running abandon with
   undo=`kUnknown` claims resumed, forgets, and leaves the game
   frozen in the background with no record — exactly what the
   `abandonUndo` comment says must not happen. Exit-key abandon with
   a failed undo likewise sends the key to a frozen app. Contrast
   `letGo()` (`:1114`), which retains the hold on failure. letRun
   has the same shape one level up: `kStillPaused` exists, but
   `GamePause::letRun` returns only ticket-done
   (`GamePause.cpp:331`), so a failed thaw is indistinguishable from
   success to `overlayLetGameRun`. Tests use only `kOk` undos on
   these paths (`:800,977`); `FakeDrivers.undos` failure injection
   is used for resume only.

7. **Layer identity is driver-only; the clock layer never
   migrates.** `shared()` (`:1006`) checks only that the other
   layer's driver matches, not its target. Probe: clock holds A via
   lifecycle, menu pause for B (profile also lifecycle) — no
   `engage` for B at all, yet `heldTarget(B)==true`; resume undoes
   A's activity only. And `hold()` (`:1046-1052`) has no clock
   equivalent of the menu's raise-over-another-app migration
   (`:1036-1040`): a clock pause for B while the clock holds A is a
   silent no-op. Caller masking (`overlayGameHold` keeps the first
   package while the Hold is non-empty, `NanoMenuOverlay.cpp:433-437`)
   makes this mostly stale-target today, but the contract the test
   pins for the menu (`ARaiseOverAnotherAppLetsTheEarlierHoldGo`,
   `:962`) is unpinned and broken for clock/shared.
   `TwoHoldsWithOneDriverShareOneEngagement` (`:1049`) uses one
   target only.

8. **Worker engage-outcome combinations untested.** Fallback
   returning `kRetry` (real: RA port dead → appctl fallback
   binder-busy) and fallback `kUnknown` never exercised — retry
   tests set only `engages[kAppCtl]` as first driver
   (`:605,634,664,692`). First-driver `kUnknown` with a real
   fallback untested (`:880` uses appctl/none): "on `kUnknown`, try
   fallback too" double-pauses and passes. Menu-retry with clock
   reason present: the early return at `:1047` (clock stands aside
   while the menu's ask is scheduled) is untested — deleting it lets
   the clock engage lifecycle during a pending menu retry.

9. **Accessors firmware depends on are never asserted.**
   `menuTarget()`, `clockTarget()`, `pending()` (`:993-995`): zero
   references in the test; firmware publishes them for `held()`
   (`GamePause.cpp:427-429,316`), which feeds `needsSuspend`.
   Swapping the menu/clock target bodies passes. `kSettingKey`
   (`:59`) is unpinned — renaming it orphans the persisted setting.
   `Outcome.clock`/`exitKey` never asserted (log-only impact).

## Medium-low

10. **Close leaves non-menu-appctl layers to a caller abandon that
    may not come.** `kClose` drops only a menu appctl layer
    (`:951-962`). Probe: clock lifecycle + menu appctl on `g`,
    `close(g)` → clock layer still held, `rearmDue()==true`, so
    firmware re-fronts the pause activity every 30 s indefinitely
    if the follow-up `abandon(false)` is skipped — which happens
    when `releaseCall` computed `kNone`. `CloseKillsFrozen…`
    (`:916`) covers menu-appctl only; no clock+menu close, no
    lifecycle-menu close. Related untested combinations: close of a
    different target while held (`mLetRun` cleared unconditionally,
    `:952` — a same-raise pause then refreezes the let-run game),
    letRun while only the clock holds, targeted resume matching the
    clock layer only (`:710` covers menu only).

11. **Queue `take`/`nextDueMs` branch gaps.** Close-jumps-queue
    skip list (`:828`) tested only for pause/resume/letRun ahead of
    close; abandon/recover/wait ahead of a close untested — adding
    `kAbandon` to the skip list (abandon silently dropped) passes.
    `nextDueMs` step-over for recover and other-game close behind a
    waiting retry (`:786-795`) untested. Pair-skip target matching
    (`:832`): targeted-resume pairing/non-pairing both untested.
    `madeNs` generation is unpinned on the retry path — retry
    retains the original `madeNs` (the supersede protection) but
    every retry test runs with `madeNs==0`; refreshing it passes.

12. **A vacuous test step.**
    `TheClockStandsAsideWhileTheMenuFreezesTheGame` (`:1023-1024`)
    never adds the clock reason — `pauseReq(pkg("g"))` defaults to
    `kReasonMenu`, so both lines are the same menu-only pause and
    the "// the clock goes" line removes a clock never added.
    Stands-aside is covered only indirectly at `:1083-1089`. The
    intended line is presumably `kReasonMenu|kReasonClock`.

13. **`choiceForPackage` precedence and `needsSuspend` cell.**
    First-exact-wins among two matching profiles and last-`*`-wins
    (`:435-446`) untested (`:322` has exactly one `*`); "last exact
    wins" / "first `*` wins" pass — wrong driver for a package in
    two profiles. `needsSuspend(false,true)` is the one missing
    truth-table row (`:1324-1327`); `return !clientEffective;`
    passes, though the cell is unreachable from the sole caller.

## Low

14. **Tautological/self-referential assertions, mostly mitigated.**
    `:1180` single-screen freeze re-derived from `raiseKindHolds`
    (pinned literally at `:98-115`); `:1295-1302` compares
    `raiseTreatment` to itself with explicit defaults (pins only
    default arguments); driver-name and record round-trips are
    symmetric except one literal each (`:358`); `:696` compares the
    retry delay to `suspendRetryDelayMs` itself (pinned at
    `:1318-1321`); `isPauseActivity(kPauseActivity)` feeds the
    constant to itself and the short-form value firmware starts
    (`GamePause.cpp:188`) is unpinned.

15. **Boundary gaps in small pure functions.**
    `raiseKindForSummon` codes >3/negative; `isPadEvent` range
    edges (`0x13f, 0x224, 0x2e8`, ABS 6/7/8/11); `closeKeyName` 3
    of 17 codes (diagnostic only); `isPauseActivity` suffix variants
    (`.NanoPauseActivity.evil` — prefix-match mutation passes);
    `parseRecord` failure leaving `driver`/`toggled` untouched
    (only `package` asserted) and extra words silently ignored;
    `recoverAction` probe non-invocation unasserted for
    sigstop/appctl/none; `Hold::add(0)`/combined-bit adds and
    `reasons==0` pause (acts as resume-both) — no production caller
    found, informational. `Target` with pid=1 is `valid()`/
    `native()` with only caller-side `pid>1` checks, and pkg+pid
    both set makes equality miss silently if a caller forgets to
    normalize.

16. **No thread/timing coverage; no count floor.** Queue/worker are
    tested purely synchronously: `postAndWait` timeouts, the
    mutex/cv contract, `publishHeld` staleness and the 30 s rearm
    loop have no test here. Double-abandon, abandon-after-failed-
    resume and combined-mask `Hold::remove(kReasonMenu|kReasonClock)`
    (the actual hide call) are untested though the logic reads
    correct. Per-program count floor: only 15 named `[ OK ]` pins in
    `test_nano_rescue.py` guard this file; the other 61 tests could
    be deleted and every harness stays green (generic class, already
    tracked). No flake/order/leaked-state problems found: no
    sleeps, threads, clocks or mutable globals; fresh fixture per
    test.

## Checked and cleared

- Discovery/wiring: four CI harnesses, sanitizers in three,
  shipped header (not a copy or patch extract), closure `-`
  correct, no silent-skip path bites in CI (Python `g++` skip and
  memory-guard skip are both backstopped by other harnesses).
- Hold add/remove/close, raise gating, summon codes 0–3, `needFor`
  all 10 actions, `releaseCall`/`releaseBlocks`/`releaseStopsFirst`
  matrices, profile exact/prefix/`*`, record refusals,
  `recoverAction` probe discipline for lifecycle/RA.
- Queue pair-skip, close-jumps-queue (same target), tickets,
  retry schedule/cancel via resume and same-game pause,
  wait-behind-retry, retry give-up after the tries.
- Worker fallback, unknown/failed engage and resume undo, native
  pid, raise-over-other (menu), letRun menu/clock interactions,
  shared-driver single engagement (one target), targeted resume
  (menu), DualFocus/SecondPad treatment tables, `isPadEvent`
  representative codes.
- Sibling coverage: `overlay_plane_test.cpp` (Linux plane, not
  pause decisions), Linux `gamepause_test.cpp`, host scenarios for
  Quick Menu/power-hold/launch-switch pause paths. Not
  scenario-covered: clock+menu shared hold, Close Game, Kill All,
  setting-off, wallpaper.

## Refactors, in leverage order

1. Full `sentOutcome` matrix plus literal `status::*` values, and a
   `raiseTakesMouse` table — small, and they pin a wire protocol and
   a live input-stealing decision.
2. Queue tests for cancel-by-abandon/letRun/close/other-pause and
   the `scheduleRetry` refusal race; fix or pin close-of-other-game
   eating queued requests (needs held-target awareness in `take`).
3. Extract the firmware loop step (or compile `GamePause.cpp`
   against fakes) so `drain()` stops being a divergent copy; pin
   `menuTarget/clockTarget/pending/kSettingKey`.
4. Worker failure-injection on abandon/letRun undos and
   fallback-retry/unknown; clock-layer migration and shared-layer
   target identity, or an explicit contract that callers mask them.
5. Per-program test-count floor for this file (15 → 76 named pins or
   a count assert), shared with the generic harness fix.

## Gaps

Static review plus host probes of the header model; no device run,
no firmware/AOSP build, no thread-level test of `GamePause.cpp`.
Tip delta taken from the local `origin/linux-next` ref
(`975da983`), not freshly fetched. Dedupe by prior report text.
