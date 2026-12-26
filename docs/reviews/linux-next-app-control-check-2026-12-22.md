# Adversarial review: `tests/fixtures/nano_app_control/AppControlCheck.java`

Date: 2026-12-22 · Review #478 · Review only, no fixes
Reviewed at queue base `373eaef6` (369 lines, blob `d3c3dc74d`).
At current linux-next tip `0d1b6b608` the file differs only in
`apps_may_be_suspended`: the example package
`com.gammaos.drasticsf` / "Thimsy's own app packages are apps"
became `com.example.gamehost` / "an ordinary app package is an
app" (`:36-37`); every finding below stands at tip. No existing
report or commit for this file on the review branch and no
Review #478 / `AppControlCheck.java` comment on PR #160
(absence-checked; review head was `fe3b19f44`, clean tree).

Evidence: full read of the file, the code under test
(`NanoAppSuspendPolicy.java`, 493 lines, as created by
`patches/thimsy/0012-frameworks-base.patch` at base), its
service caller (`ThimsyAppControlService.java` in the same
patch), the Python harness `tests/unit/test_nano_app_control.py`
(which extracts the policy from the patch, compiles this file
against it, and pins each `PASS <name>`, no `FAIL`, and a final
`ALL PASSED`), the sibling `nano/test/java/NanoAppSuspendPolicyAudioCheck.java`,
the native client header `nano/NanoAppSuspendClient.h`, and
`nano/NanoFocus.h`'s duplicate system-package list. Verified on
an exact-base extract under `~/workspace/projects/`: compiled
policy + this file with JDK 17 and ran it — all 30 checks
`PASS`, `ALL PASSED`, exit 0. Nine policy mutants and a probe
program were also run against it (findings 1–4); extracts were
cleaned up afterwards.

Deduped against PR #160: no prior report mentions
`AppControlCheck.java`. The `test_nano_rescue.py` review's
finding 3 (the PhoneWindowManager wiring test skips without an
AOSP tree, so `appHasFocus`'s wiring is pinned nowhere in CI)
is about the PWM call site, not this file — the policy rule
itself is pinned here (`:107-121`), and that distinction is
credited below, not re-filed.

## Verdict

This is a good host check of a well-cut seam: the policy has
no Android types, so the exact decisions system_server makes
— who may be frozen (D7), root-only callers, resume-never-kill
(D6), caller-death resume, latest-request-wins ordering,
paused/started-player bookkeeping, freeze rounds, and the
AudioFlinger frozen/thawed hold — run on a plain JDK in CI,
each check named for the incident or review round that
produced it (Dolphin build 52, review52/53, armsnd53). The
sequential interleavings that caused real bugs are reproduced
faithfully, and several are genuinely discriminating (equal-
timestamp round re-admission `:305-313`, an older close not
lowering the latest `:165-173`, `takeUpTo`'s boundary via the
player move `:159-163`).

What it does not pin is the shapes production can actually
produce around those interleavings: two callers holding the
same package, a second suspend's pid set replacing the first,
a request timestamp from the wrong clock, the AudioFlinger
hold's count, and a row of boundary values. Mutants for each
of those pass all 30 checks today (verified, below). Nothing
here needs a hostile caller — the overlay and nano-rescue
both suspending, or one client sending a realtime-clock
timestamp, is enough.

## Medium-low

1. **The Registry's shared-package and pid-set shapes are
   untested, and both behave in ways the check never states.**
   `caller_death_resumes_what_it_suspended` (`:74-89`) gives
   each caller its own package; `a_resume_ends_it_for_everyone`
   (`:90-100`) has both callers suspend the same package with
   the *same* pid (`500`). Probe-verified at base: (a) a
   second `suspended()` for a package *replaces* the pid set
   (`Registry.suspended` does `mPids.put`, policy `:460-463`)
   — suspend with pids {500, 501}, then again with {600}, and
   `isSuspendedPid(500)` is false while 500 may still be
   frozen, so its ANRs are no longer suppressed
   (`ProcessErrorStateRecord` asks exactly this). In the
   service this is reachable whenever the process set changes
   between freeze rounds or between the overlay's and
   nano-rescue's suspends: each round re-registers only that
   round's frozen pids. (b) Caller death with a shared
   package: token 1 and token 2 both suspended it, `died(1)`
   returns it and `ended()` forgets it for both — the app is
   resumed even though caller 2 still holds its suspension
   and never died. That may be the intended "suspensions are
   not counted" design (policy `:443-448`), but no check
   states it, so a future refcounting change — or its
   accidental introduction — is invisible either way.
   (c) One token suspending several packages: `died` returns
   all of them (probe: three packages, hash order), but the
   check only ever dies with one package held, so neither
   the content nor the service's resume-each loop over the
   list is pinned. Add: differing pid sets across two
   suspends (union or replace — state which), shared-package
   death, and multi-package death.

2. **The AudioFlinger hold's count is not discriminated.**
   `a_superseded_older_suspend_never_says_thawed_under_a_newer_freeze`
   (`:345-352`) begins twice, ends twice with `suspended=true`,
   then asks `frozen(g, false)`. A mutant `end()` that removes
   the entry outright instead of decrementing passes all 30
   checks (verified): both ends still answer true because
   `suspended` is true, and the final query is false either
   way. The discriminating query — after the first of two
   ends, `frozen(pkg, false)` must still be true because the
   other suspend is in flight (probe: it is) — is never made.
   `end()` without a matching `begin()` (probe: answers
   `suspended`, removes nothing) and `frozen(pkg, true)` with
   no hold at all are likewise untested, though the resume
   and terminate paths ask the latter. Separately, the hold
   is keyed by package while AudioFlinger is told a *uid*
   (service: `sAfHold.begin(pkg)`, `tellAudioFlinger(uid, …)`):
   two packages sharing a uid, or one package under two
   users, conflate — a resume of the sibling package asks
   `frozen(otherPkg, false)`, gets false, and sends
   `thawed_uid` while the first package is still frozen.
   Shared-uid apps are deprecated and the service resolves
   the current user only, so this is a stated-assumption
   gap, but no check or comment states it.

3. **Ordering has no defence against a future timestamp, and
   no check sends one.** Every request time in the file is a
   small, sane, increasing number. Probe-verified:
   `admit("p", Long.MAX_VALUE - 1, 1000)` is admitted, after
   which every real request is superseded — including a
   `closed()` at a real time, which cannot raise the latest
   past the poisoned value, so suspend/resume for that
   package are dead until system_server restarts (terminate's
   force-stop still runs, but the next start can never be
   suspended). The realistic source is not malice (callers
   are root-only) but a clock mix-up: a client sending
   `CLOCK_REALTIME` ns instead of `CLOCK_BOOTTIME` ns is
   ~1.7e18 ahead of `elapsedRealtimeNanos`, permanently.
   Related untested edges: a negative `requestNs` (treated
   as "now" by `when()`, like 0 — only 0 is tested,
   `:141`), and a close at exactly the latest suspend's time
   (`closed` requires `t > latest` to clear the
   suspend-latest mark, so `newerSuspendNs` still reports
   that suspend after an equal-time close). The per-package
   maps (`Ordering`, `ResumeChecks`, `AudioFlingerHold`)
   also never evict: every package ever suspended leaves an
   entry for system_server's lifetime. Small, but unbounded
   and unstated. Either clamp `requestNs` to a sane window
   around `nowNs` in the policy or pin the current behaviour
   with a check that names the assumption.

4. **A row of boundary values and constants is unpinned;
   mutants pass all 30 checks (verified).** Each of these
   policy mutations was compiled and run against this file
   at base and produced `ALL PASSED`:
   - `keepPlayersPaused(DENIED)` → true: the status list at
     `:300-301` omits `DENIED` (and any unknown status), so
     a denied suspend keeping players paused is invisible.
   - `callerAllowed(uid)` → `uid <= 0`: no negative uid is
     tried (`:51-56`); Binder can report -1 for a dead or
     unknown caller.
   - `refusalReason` uid bound `< 10000` → `<= 10000`: the
     first application uid itself is never tried (1001 and
     10100 are, `:44-46`), so refusing every first-installed
     app passes.
   - `startPending` `<= 1500` → `< 1500`: exactly 1500 ms is
     never tried (200 and 1501 are, `:181-187`); the policy
     comment even says "less than PENDING_START_MS" while
     the code is `<=`, and the check cannot tell which is
     meant. A start timestamp in the future (clock step)
     also counts as pending indefinitely (probe).
   - `RECHECK_DELAYS_MS = {300, 1000}` → `{1, 2}`: only
     length and order are pinned (`:199-201`), though the
     harness docstring promises checks at 300 ms and 1 s.
     `FREEZE_ROUND_GAP_MS` is similarly loose (any value
     1–150 passes; the budget/rounds assertions at
     `:261-275` are symbolic in the constants they mean to
     bound, and `FREEZE_BUDGET_MS <= 200` / `FREEZE_ROUNDS
     >= 4` admit a much slower freeze than the ~150 ms the
     comment promises).
   - `killAfterResume(info)` → `info >= 8`: only info 0–7
     are tried (`:58-60`), though the binder freeze-info
     word is not this file's to bound.
   - `appHasFocus(true, …)` returning false for a NEVER
     package: the launched arm is tried only with a null
     package (`:109`), so whether `appLaunched` overrides
     the system-package, overlay-running, and cold-boot
     conditions is unstated.
   - `suspendRound(0, 1, 0, …)` (busy with no processes)
     returning `ROUND_AGAIN` instead of `NOT_FROZEN`: total
     0 is never tried, though the service's process list
     can empty between rounds (it guards that case itself,
     which is why this is low).

## Low

5. **PausedPlayers' core semantics live only in a manual
   check.** This file exercises `PausedPlayers` only through
   the review53 player move (`:159-163`) and `holds`/`take`
   via `ResumeChecks` (`:241-244`). Merge-without-repeats,
   a re-paused player keeping the later time, null/empty
   player lists, a second suspend not losing the first's
   players, the held array being a copy, and `requestTime`
   itself are covered only by
   `nano/test/java/NanoAppSuspendPolicyAudioCheck.java`,
   which nothing runs automatically — `nano/test/README.md`
   gives a manual `javac`/`java` command, and no test in the
   tree references it. So the CI-pinned surface is thinner
   than the two files together suggest; folding the audio
   check's cases into this file (or running it from
   `test_nano_app_control.py`) would close it. The same
   applies in miniature to `StartedPlayers.startAgain` for
   non-paused states (only the static form is tabled,
   `:193-202`) and `ResumeChecks.suspending`'s return value
   (never asserted).

6. **Entirely single-threaded, for classes whose whole point
   is concurrent interleaving.** Every policy class is
   `synchronized` and documented thread-safe, and the
   incidents behind them are races (a resume landing between
   freeze rounds, a thawed message overtaking a frozen one).
   The check reproduces those interleavings sequentially —
   which is the right first line — but no check ever contends
   two threads, so a dropped `synchronized`, or
   `admitSuspend`'s admit-then-mark ceasing to be atomic,
   passes. A small hammer case (concurrent admit/resume on
   one package asserting the latest always wins; concurrent
   begin/end on the hold asserting the count never goes
   negative or leaks) would pin the contract the comments
   claim.

7. **Harness reporting hides all but the first failure per
   check, and failure exits 0.** `run()` prints only
   `sFails.get(before)` (`:29`), so a check with five broken
   expectations reports one; `main` prints no `ALL PASSED`
   on failure but still exits 0 (`:367`), and `run()` catches
   only `RuntimeException`, so an `Error` from the policy
   kills the run mid-list. The Python harness mitigates all
   three in CI (it requires every `PASS` line, no `FAIL`
   substring, and a trailing `ALL PASSED`), so this is
   developer-experience only — but anyone running the check
   by hand, as the sibling audio check's README invites,
   gets a green exit code for a red run. The sibling check
   exits 1; this one should too. Also, the file header
   (`:7-12`) still describes only the original four topics
   (suspendable, caller, sync-while-frozen, caller death);
   roughly two-thirds of the checks (ordering, players,
   freeze rounds, AudioFlinger) postdate it.

8. **The NEVER list is duplicated with no parity pin.**
   `NanoAppSuspendPolicy.NEVER` (Java, system_server) and
   `nano/NanoFocus.h`'s `kSystem` (C++, Nano) are the same
   four packages, each tested against its own copy (here at
   `:40-43` and `:116-119`; `NanoFocus_test.cpp` on the C++
   side). Adding a fifth never-suspend package to one side
   only — the exact change a new Nano system component would
   need — passes both suites while the overlay and
   system_server disagree about whether it is an app. This
   is the shared-core/platform-seam shape the loop keeps
   finding: one list, two homes, no pin. The Python harness
   already reads both the patch and the tree, so a parity
   assertion there is cheap.

## Checked / cleared

- Exact status values: this file pins only distinctness and
  `OK == 0` (`:66-73`, `:285-296`), but
  `test_nano_app_control.py`'s wiring test pins every value
  0–7 against `NanoAppSuspendClient.h`'s constants, so a
  renumbering is caught where the contract actually lives.
  Not a gap.
- Check-name sync with the harness: the Python `CHECKS`
  tuple lists all 30 names; a renamed or deleted check
  fails on the missing `PASS` line, and an added failing
  check fails on the `FAIL` substring. An added *passing*
  check not listed in `CHECKS` would go unnoticed by name
  but still runs — acceptable.
- Discriminating interleavings, credited in the verdict:
  equal-time re-admission across rounds, older close not
  lowering the latest, `takeUpTo` boundary through the
  player move, late suspend after resume and old resume
  after newer suspend both superseded, superseded suspend's
  players handed to the newer suspend, resume-check dropped
  by a suspend that began since, rapid raise cycles ending
  thawed (50 iterations, `:359-366`).
- `appHasFocus` truth table for the non-launched arm is
  complete over its inputs as used (overlay, cold-boot,
  NEVER/empty/no-dot/null top package), and the policy rule
  is pinned here even though its PhoneWindowManager wiring
  is not (the earlier `test_nano_rescue.py` finding).
- Refusal coverage: every NEVER member, system uid,
  persistent, input method, empty/null/no-dot package, and
  three allowed apps including a `com.gammaos.*` package
  (at base) — the list membership is fully pinned; only
  the uid boundary and reason strings are not (finding 4;
  reason text is log-only in the service).
- Seam shape: policy in the patch, decisions with no
  Android types, host check in the build repo, service as a
  thin caller — this is the platform seam done right, and
  the check tests the contract (statuses, ordering,
  ownership) rather than the freezer mechanism, which the
  wiring tests cover textually. The one seam leak is
  finding 8's duplicated list.

## Refactors, in leverage order

1. Registry shapes: differing pid sets across suspends
   (state union vs replace), shared-package caller death,
   multi-package death content.
2. AudioFlingerHold count discrimination (`frozen(pkg,
   false)` between two ends), end-without-begin, and a
   stated shared-uid/multi-user assumption (or key the hold
   by uid).
3. Ordering robustness: future/negative timestamps and
   equal-time close pinned or clamped; consider evicting
   per-package entries on close.
4. Boundary table: `DENIED`/unknown in `keepPlayersPaused`,
   negative caller uid, uid 10000, exactly-1500 ms pending
   (and fix the comment or the code), exact
   `RECHECK_DELAYS_MS` and freeze timing constants,
   `killAfterResume` over the full info word,
   `appLaunched` overriding each other condition,
   `suspendRound` total 0.
5. Run `NanoAppSuspendPolicyAudioCheck` from the Python
   harness or fold its cases in, so PausedPlayers and
   `requestTime` are CI-pinned.
6. One concurrency hammer per synchronized class; harness
   exit 1 on failure and all failures printed; header
   comment brought up to date; NEVER/`kSystem` parity pin
   in the Python harness.

## Gaps

The policy and service were read as extracted from the base
patch, not from a built AOSP tree; whether
`CachedAppOptimizer`'s freeze-info word can actually carry
bits above 7 (finding 4), whether shared-uid packages exist
in the shipped image (finding 2), and whether any client
can send a non-BOOTTIME timestamp today (finding 3 — the
native client's `requestClockNs` is BOOTTIME) are tree/device
questions this single-file review did not settle. Mutants
were run against the extracted policy with JDK 17 on this
machine, not through the Python harness or CI. The tip delta
was checked for this file only; the policy's form at tip
(the base patch no longer exists there in the same shape)
was not re-extracted, so findings are stated against base
policy text with the file-level delta noted above.
