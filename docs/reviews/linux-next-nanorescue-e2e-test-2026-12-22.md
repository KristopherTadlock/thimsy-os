# Adversarial review: `nano/test/e2e/NanoRescue_e2e_test.cpp` (1,224 lines, 36 tests)

Reviewed at queue base `373eaef6`. The test file and its subjects
(`NanoRescueCore.cpp/.h`, `NanoGpuStall.h`, `NanoRescueMenu.h`,
`NanoCpuRaster.cpp`, `NanoRescueAsyncSurface.h`, `NanoRescueShm.h`,
`NanoFocus.h`) are byte-identical at current linux-next `975da983`, so
every finding stands at tip. PR #164 (`af0ddc04`) touches the file
+9/−9, renaming the drastic-nano session input to a generic native
session; the native-game findings below carry over verbatim. Review
only, no fixes.

Run evidence: built from a base archive extract with the repo gtest
stand-in, `-Wall -Wextra -Werror -fsanitize=address,undefined`:
**36/36 passed**, sanitizers clean. Two escapes mutation-verified
below (Restart power argument, native pid dropped), each still 36/36.

Dedupe: the Android.bp review (this target is in no presubmit list;
CI runs it only through the hand-maintained list in
`tests/unit/test_nano_rescue.py:40`), the NanoMenuOverlay review
(overlay-side rescue deferral/heartbeat freshness), and the
NanoOverlayPause_test review (suspend queue semantics behind the
Actions seam) are cited, not re-raised. Subjects read alongside:
`NanoRescueCore.cpp` (406 lines), `NanoGpuStall.h`, the Python harness
`tests/unit/test_nano_rescue.py`, and the sibling suites
`NanoGpuStall_test.cpp` (28 tests) and
`nano/platform/linux/tests/rescue_test.cpp` (29 tests).

## Verdict

One of the better e2e suites in the tree, and it earns the name for
the core: a real heartbeat file (`NanoRescueShm.h` mapped twice), a
real overlay thread wedged in a fake GPU call, the real stall
detector, menu, confirm dialog and CPU rasterizer, exact row/dialog
pixel checks, and a genuinely stuck AsyncSurface render thread for
the SurfaceFlinger-wedged cases. It is run in CI through
`test_nano_rescue.py`, which also pins 26 of the 36 test names via
`expect_passed`. False confidence concentrates in three places: what
the recording fakes cannot express (identity, ordering, the native
pid), verdicts and result codes the rig never drives, and the device
implementations behind the seams, which this file never links.

## Medium-high

1. **The native game's pid is invisible to the suite, and closing a
   native game is never driven.** `FakeActions` (`:266-302`) records
   only `f.pkg` for suspend/resume/terminate/killDirect/thawDirect;
   the `nativePid` argument is discarded. The two drastic/native
   tests (`:683-747`) only Resume. Mutation-verified: replacing
   Core's `mNativePid = … ? in.nativePid : 0` with `mNativePid = 0`
   passes 36/36 — on device that is the cgroup freeze and the direct
   kill aimed at pid 0 / no process, i.e. the DS/native close path
   silently doing nothing while the menu reports it closed. The
   same blindness covers `targetAlive(f, nativePid)` (`FakeEnv:259`
   ignores both arguments, one bool for every target): asking about
   the wrong app, or the right app with the wrong pid, passes.
2. **Restart's Yes is never taken; the test named for it only powers
   off.** `RestartAndPowerOffAskAndThenGoThroughInit` (`:894-909`)
   answers No to Restart, then Yes to Power Off and asserts
   `powers[0] == false`. Mutation-verified: `power(true)` →
   `power(false)` in `Core::key` passes 36/36. A user confirming
   Restart and getting a power-off (or vice versa after a row-order
   change) is exactly the class this dialog exists to prevent, and
   the row indices are navigated by counting Downs, so a row swap
   plus this gap composes.
3. **Two of five verdicts never reach the menu end to end, and the
   eligibility inputs are never set.** No test sets
   `setupActive`, `overlayAlive=false`, or `summonDuringHold`
   (0 occurrences each), so `Verdict::OverlayDead` and
   `Verdict::GpuUnavailable` are exercised only in
   `NanoGpuStall_test` as detector outputs — never through
   `Core::open` (suspend? status line? recovery watch after Close
   when the overlay is already dead, where `restartOverlay` after
   5 s is the only way back). Likewise `eligible()` =
   `screenOn && !setupActive` is untested at this level: a summon
   during setup or with the screen off opening the CPU menu over
   the setup wizard passes here. `HoldNoSummon` is driven once
   (`:683-712`) with every condition already true; the negative
   arms (summon during hold, system answering) are unit-only.
4. **Action ordering is unassertable.** `FakeActions` keeps a
   separate vector per verb and counters for the rest; nothing
   records interleaving. Suspend-before-show, rescueActive/
   dropInput before suspend, clearSummon vs setDropInput vs
   setRescueActive order on close, raiseHome vs rescueActive
   clearing (the framework raises the home "once rescue_active
   clears" per `NanoRescueCore.h`) — any reordering passes. For a
   subsystem whose bugs are sequencing bugs against
   system_server/init props, the e2e fake discards the sequence.

## Medium

- **Result-code matrix is half-driven.** Terminate is tested Ok /
  TimedOut / Refused but not `Failed` (the other killDirect arm in
  `doClose`); resume only Ok / TimedOut, not `Failed`/`Refused`
  (both thaw in `close()`); suspend `Refused` never (only Ok /
  TimedOut / Failed). Each untested arm is a one-line branch
  deletion that passes.
- **Recovery is only proven via frameSeq.** `Core::tick` also
  accepts a new overlay pid or progressSeq movement with no GPU
  section; neither is driven (the fake overlay always recovers by
  completing its frame in the same process). A restarted overlay
  whose first frame is slow — the exact case the pid arm exists
  for — could be restarted again at 5 s, untested. Blind mode
  likewise never recovers: frames presenting late after `blind()`
  (SurfaceFlinger unwedging) and a second summon after a blind
  close are undriven; `mBlind`/`mPostedMs` reset paths rest on
  `close()`/`doClose()` bookkeeping no test re-enters.
- **Re-entry is thin.** Summon cleared before the stall fires
  (`onSummonCleared`), show_overlay dropping while the menu is up,
  a second stall after a recovered close, screen-off/setup while
  shown, keys while not shown, and `wantsTick()`/`openedAtMs()` —
  the device loop's actual contract — are never asserted. Summon
  codes other than 1 and 3 (0 = power-hold menu, unknown codes,
  forced + button-map code, where forced must *not* fire) are
  undriven; `mapRequested`'s HoldNoSummon exclusion is untested.
- **Keys are A/B/Down/Right only** (38/9/7/12 uses). Up/Left wrap,
  dialog Left back to No, and held/repeat keys never occur; menu
  navigation correctness rests on `NanoRescueMenu_test`/`NanoConfirm_test`,
  with this file proving only the happy path through them.
- **`showsText` is a self-oracle with a clipping hole** (`:356-372`):
  it renders the expected label with the same `BitmapText` and
  `Theme` the production paint used, checks only fully-covered and
  fully-empty pixels, stops at `r.right() - inset`, and passes if
  `checked > 0`. A label truncated to a correct prefix, drawn at
  the wrong scale with matching glyph shapes, or overflowing its
  row passes. The dialog body (the "%s will be closed…" line, the
  only place the target's name is spelled out) is never pixel- or
  text-asserted; the translator is `nullptr` in every rig, so
  `format1`, `translatedName`, long/translated labels and
  `gameName` (0 occurrences) never run here.
- **The async fakes race the assertions.** `StuckBackend::canvas()`
  (`:114`) and `MovingBackend::canvas()` (`:168-171`) hand out a
  raw pointer into `px` with no lock held during `showsText`, while
  the AsyncSurface render thread can repaint — and in
  `MovingBackend::follow` `px.assign` can reallocate under a
  concurrent `rowShows` (`:1094-1160` polls it via `eventually`).
  That is a data race / potential UAF *in the test*, invisible
  because CI builds this target without TSan (the Python harness
  adds no sanitizers at all; Soong's ASan/UBSan target is the
  un-run one from the Android.bp review). `eventually` also has
  the usual shape: side-effect-free here, but `tickUntil` advances
  fake time inside the predicate, so the number of ticks a move
  took is unasserted.
- **Fake fidelity gaps that mask device behaviour.**
  `FakeSurface::lock` ignores the dirty-rect list and always
  returns stride == width, so partial-repaint corruption and
  padded-stride bugs pass; `presented` increments synchronously in
  `post()` (or never), so present-fence timing is a flag, not a
  fence. `FakeEnv::overlayRunning` does a real `kill(pid, 0)` on
  the heartbeat pid — the test process itself, or a `deadPid()`
  (`:306-312`) that the OS may have already reused, making the
  dead-overlay tests theoretically flaky and pid-reuse behaviour
  (a real device concern) untestable. `tempHb()` (`:314-320`)
  mkstemp-unlinks then lets `map()` recreate the path, a
  predictable-name race in `/tmp` (test-only, but the heartbeat
  file's permissions/ownership on device are part of the trust
  story and are asserted nowhere here).
- **Count floor is partial.** The Python harness's
  `build_and_run_sources` accepts any `\d+ tests, 0 failed` and
  inherits the environment (`GTEST_FILTER` unscrubbed);
  `expect_passed` name-pins 26 of 36, so the other 10
  (direct-kill-finds-nothing, setting-at-home, resume-lowers,
  browser target, dialog-cancel, controller-view, rotated panel,
  layer-following, dialog-during-move, GPU-lock-during-connect)
  are deletable green, several of them the only coverage of their
  scenario. No skip path exists in the C++ file itself (cleared),
  but the harness skips the whole program if g++ is absent.

## Medium-low / low

- Timing boundaries are sampled, not pinned: stall at 700/850 ms
  around the 750/800 ms caps, blind at 1100 ms around 1000,
  recovery at 4900/5100 around 5000 — a cap drifting by ~10%
  passes. The display-change cap test (`:1177-1191`) re-marks
  every 100 ms, so it cannot distinguish cap-from-first-mark from
  cap-from-last-mark extensions within its window.
- `AHealthyOverlayIsNeverReplaced` draws one frame then runs 5 s
  with show_overlay still up and no further frames: it passes
  because the summon was answered, but a detector that re-armed
  on the still-up overlay would only be caught by this one shape.
- Header/status assertions are weak where they exist:
  `header.size() >= 2` for the controller-view line (`:883`),
  log substring searches (`:662-665`, `:1114`) that any log line
  containing the phrase satisfies.
- `Rig`/`AsyncRig`/`MovingRig` triplicate summon/run/rowShows with
  small divergences (MovingRig forces `forced=true`, AsyncRig has
  no rowShows); a fix to one rig's defaults silently desyncs the
  others. `FakeClock` starts at 100000 ms, so any production
  assumption about small/zero monotonic values (e.g.
  `displayChangeMs == 0` sentinel interactions at boot) is
  unexercised.

## Checked / cleared

- The GPU-lock spine is genuinely end to end: heartbeat written by
  a second thread through the real shm layout, stall verdict,
  suspend, confirm-on-No reflex A, Close, recovery watch, no
  spurious restart — with pixel-level row/dialog checks.
- Blind mode, stuck-in-lock and stuck-in-post, no-buffer, refused
  close, direct-kill-finds-nothing (both still-alive and
  gone-anyway arms), suspend-timeout-still-resumed, app-dies-under-
  menu home-raising, stale fg_pkg, browser-as-target, and
  monitor-move relayout are all driven through the real Core.
- No `GTEST_SKIP`, no disabled tests, no sleeps on the fake-clock
  path; real-time waits are bounded `eventually` polls.
- CI does run it (via `test_nano_rescue.py`, name-pinning 26/36);
  the Soong-target/presubmit gap is the Android.bp review's
  finding, not re-raised.

## Refactors, leverage order

1. Record actions as one ordered log of (verb, pkg, nativePid) and
   assert sequences; drive a native-game Close (Ok and
   TimedOut→killDirect) and assert the pid. This closes findings
   1 and 4 and most of the result-matrix gap in one move.
2. Drive the remaining verdicts and eligibility through Core
   (OverlayDead, GpuUnavailable, setupActive, screen-off summon,
   summon codes 0/unknown, forced+button-map), plus Restart-Yes.
3. Recovery-by-pid and recovery-by-progress cases; blind-then-
   presents; second stall after recovery; `wantsTick`/
   `openedAtMs` contract assertions.
4. Make canvas snapshots copy under lock (or quiesce the render
   thread) and run this target under TSan in the Python harness;
   pin all 36 names (or a count floor) and scrub `GTEST_FILTER`.
5. Assert the dialog body text with a stub translator and a long
   target name; make `showsText` fail on truncation (require the
   full label width to fit and be checked).

## Gaps

Static review plus local ASan/UBSan run and two mutations; no
device run, no Soong build, no TSan run (the async-fake race is by
inspection), dedupe by prior report text. The device
implementations behind the seams (`nano/rescue/nano_rescue.cpp`,
Linux `RescueLinux.cpp`) were read only to scope what this file
cannot prove; they are their own queue entries.
