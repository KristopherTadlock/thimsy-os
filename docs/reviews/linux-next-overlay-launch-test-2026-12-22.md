# Adversarial review: `nano/platform/linux/tests/overlay_launch_test.cpp`

Date: 2026-12-24. Queue base: `373eaef6` (445 lines, 13 tests). Current
`origin/linux-next` tip when checked: `e3bf46149`; there the test differs
only in `FakePause` signatures (the pid argument dropped from
`pause`/`resumeTarget`/`held`/`closeGame`) and the subject
`OverlayLaunch.cpp` delegates its stage request to the shared
`gamepause::requestStageVerb` instead of its own copy. Findings stand at
tip. Review only; no fixes.

Evidence: read the test, the seam `platform/seams/OverlayLaunch.h`, the
subject `platform/linux/OverlayLaunch.cpp`, `GamePause.cpp`'s
`stagePath`/`sendStageVerb`, `LaunchWatch.cpp`'s drawn key, the mk
fragment, and `compat_test_util.h`'s `StoreTest`. Built and ran the suite
from a base worktree extract under `~/workspace/projects/` with the
platform.mk rules (ASan/UBSan; the memory-guard floors lowered for the
extract only, single job): 13/13 passed. A combined run of nine disjoint
subject mutations also passed 13/13 (below). Extract cleaned up after.

Dedupe: the NanoMenuOverlay review already filed the launch worker's
unbounded waits and partial generation guard in the shared caller, and the
main review filed the two parallel seam systems. Those are cited, not
re-raised. New material is this suite's own identity, dialect and
absence shapes.

## Verdict

The centre is exact where it names things: `close keep` reaches the stage
before `stopping()` opens the gate and before the first `status`, with no
`resume`; an `error` reply and a missing stage both refuse with the game
left held and the reason carried out; a stage that exits or says
`state=gone` ends the launch; `start` is the launcher's switch and never
a shell command (the gate recorder stays empty across close, two starts
and give-up, with Android's `am start` and `cmd package` strings handed
in); a kept app is parked only after the session has the next launch, a
failed park falls back to `close`, a refused launch parks nothing;
`giveUp` sends `close now`; drawn/in-front read the stage's and session's
keys, not the package. Weaknesses are identity and dialect at the joins:
the fake stage speaks one reply dialect, the started definition is never
varied, and several subject branches are indistinguishable from their
absence. Nine combined mutations stayed green: the status-failure
threshold 3→1, the `state=gone` branch deleted, the empty-definition
guard in `startedDrawn` deleted, an extra `resumeKept()` after
`stopping()`, the 8 s close timeout cut to 800 ms, the started definition
hardcoded to `"ppsspp"`, the definition equality in `startedInFront`
deleted, a stale `why` written on the Gone path, and the
`sys.gammaos.nano.killing` clear moved before the switch.

## Medium-high

1. **The fake stage has one dialect, so reply parsing is presented in one
   shape each.** `FakeStage` answers `statusReply` to `status` and the
   same `closeReply` to every other verb; the suite presents `ok`,
   `error no game`, `state=between` and `state=gone`, each exactly once
   and always immediately. Never presented: a close reply that is neither
   `ok` nor `error…` (the subject treats anything not starting `error` as
   accepted, opens the gate and polls), bare `error` / `error ` /
   `errorx…` (the prefix test plus `substr(6)` mangles the last), a
   `status` that says running and later between (the transition the poll
   loop exists for), an error or garbage status, status failures that
   recover before the threshold, and the 8 s timeout itself. Deleting the
   `state=gone` branch stayed green because the timeout returns the same
   `Ended` and the test asserts neither `why` nor elapsed time; cutting
   the timeout to 800 ms and the failure threshold to 1 were likewise
   invisible.

2. **The started definition's identity is never varied.** The fake
   launcher's `nextDefinition` is reset to `"ppsspp"` in `SetUp` and never
   changed by any test, and every start asks for a package whose
   definition is that same string. Hardcoding the started definition to
   `"ppsspp"` in the subject stayed green, as did deleting the definition
   equality in `startedInFront` (no test changes the definition key to a
   different game while a pid is set after a start). The pkg-blindness of
   both facts is likewise unnamed: `startedDrawn`/`startedInFront` ignore
   `pkg` entirely, so a session that started a different definition than
   the package asked about still reads drawn/in-front; no test presents
   that mismatch, so the suite codifies it silently rather than as a
   decision. A switch that succeeds without writing the definition key
   (empty or stale from the previous game) is also unpresented.

3. **Drawn/in-front key shapes are one dialect.** The pid is always a
   plausible number (`1234`/`4321`) or empty; `pid=0`, a non-numeric pid,
   or a previous game's pid left beside a new definition are never
   presented, though any non-empty string counts. Deleting the
   empty-definition guard in `startedDrawn` stayed green: no test sets
   pid with both definition and drawn empty, the shape where
   `drawn() == def` is `"" == ""`. `between()` keeps the definition, so
   the between-games test never presents the keys fully cleared either.

4. **Absence assertions are subset-shaped.** The Gone test checks first
   occurrences (`close keep` < `stopping` < `status`) and that `resume`
   never appears, but not verb counts, not exactly-one `stopping`, and not
   the absence of `resumeTarget`/`resumeKept`/`park`/`abandon` — adding a
   `resumeKept()` after `stopping()` stayed green. `why` is asserted only
   on the two Refused paths; writing a stale reason on Gone stayed green.
   The Ended tests assert neither `stopping` nor the verbs sent. The
   park-success arm checks the shared log immediately but never that no
   stage verb followed (the fake notes verbs asynchronously, so an extra
   `close` could land after the check), and the refused-park arm never
   re-arms `sys.gammaos.nano.killing`, so clearing it before the switch
   — unguarding a launch that then refuses — stayed green.

## Medium

5. **Fixture state leaks between tests by construction.**
   `FakePause::parkOk` is a static reset only inside the kept-app test,
   not in `SetUp`; an assertion failure between setting it false and
   restoring it leaves every later park failing. The subject's
   `gStarted` is likewise never reset in `SetUp` — masked today by the
   fresh property store (no pid) and by each in-front test clearing it
   through `closeForSwitch`/`parkOld` first, so the suite's order is
   load-bearing without saying so. `installPlatform()` leaks the platform,
   launcher and pause for the process, which is fine for one file but
   makes the fakes' other answers (`held` false, `waitSent`/`letRun`
   true, `closeAsksFirst`/`parks` true) unchangeable per test.

6. **The fake stage's own edges are unchecked.** Its constructor
   `memcpy`s the socket path into `sun_path` with no length check — the
   subject guards `path.size() >= sizeof sun_path`, the fake does not, so
   a long `TMPDIR` overflows the fake's stack buffer instead of failing
   the test cleanly. `closeReply`/`statusReply` are plain strings written
   after the accept thread starts (only `dieAfterClose` is atomic), and
   `listen_` is written by the thread on the die path and read by the
   destructor: data races by construction, unobserved under ASan/UBSan.
   The reply `send` result is unchecked, one `recv` of 256 bytes stands
   in for the protocol, and a second verb on one connection would be
   silently dropped — the subject's one-verb-per-connection shape is
   assumed, not presented against a stage that answers otherwise.

7. **No-stage and give-up failure shapes are single.** Refused-with-no-
   stage presents only a nonexistent socket path in the env var; env
   unset (the `/run/thimsy/stage.sock` default), env empty, and an
   over-long path are unpresented. `giveUp` is presented only with a live
   stage; with no stage its dropped `close now` is silent in the subject
   and unasserted here, and `giveUp` for a different package than the one
   started still closes whatever runs, unnamed. `why=nullptr` on
   `closeForSwitch`/`start` is never presented.

8. **No test count or name floor.** platform.mk sums the counts the
   binaries print; deleting a test from this file (or the file's
   registration in `mk.d/overlay-launch.mk`) shrinks the total silently.
   The Python source pins in `tests/unit/test_overlay_launch.py` hold the
   shared wiring, not this suite's inventory.

## Cleared

- A duplicate `close keep` is caught (the refused test's exact verb list
  and the die-after-close test both fail), as are a `resume` in place of
  `stopping`, a wrong give-up/park-fallback verb, and a shell command
  reaching the gate.
- `StoreTest` gives each test a fresh property store and asserts its
  scratch directory exists, so the store side does not leak; the env var
  is unset in `TearDown`.
- The kept-app ordering (switch before park), the killing-flag clear on
  the park path, and the refused launch parking nothing are each pinned
  by exact log slices.

## Gaps

Base extract only: the suite ran under the platform.mk ASan/UBSan rules
with lowered memory-guard floors and one job, not through CI or the full
platform check; mutation evidence is one combined run of nine, not
isolated runs. No real stage, session or device run: whether the stage
ever replies in the unpresented dialects (non-`ok` non-`error`, bare
`error`, running-then-between timing) is assessed from the subject's
parsing and the seam contract, not observed. Tip assessed by diff; the
suite was not re-run at tip.
