# Adversarial review: `installer/app/test/safety_test.dart` (1,233 lines, 37 tests)

Reviewed at queue base `373eaef6`. The test file is byte-identical at
current linux-next `975da983` and on PR #164 (`af0ddc04`); tip changes to
its subjects are only the preseed-force consumption in `app_state.dart`
and a `storageFailed` field in `fake_engine.dart`, neither touching a
finding here. Review only, no fixes.

Run evidence: `flutter test --no-pub test/safety_test.dart` from a base
archive extract, **37/37 passed** (~28 s). Several escapes below are
mutation-verified in that extract (mutations listed; each run was the
whole file unless noted). CI genuinely runs it: `installer.yml` App job
(ubuntu/windows/macos) runs `flutter analyze` + `flutter test` (whole
suite) on `installer/**` changes.

Dedupe: the `app_state.dart` review's test-false-confidence section
already covers profile switching being untestable with the fake, card
stop/close confirmation having zero coverage, flash/card/storage/preseed
busy-lock matrix, `loadPlans`/`loadCatalog` error paths, the App job's
`needs:` gating, and the absence of a coverage/test-count guard (deleting
this file, or any group in it, passes CI silently). Those are cited, not
re-raised. Subjects: `lib/state/app_state.dart`,
`lib/screens/home_shell.dart`, `lib/screens/install_screen.dart`,
`lib/screens/review_screen.dart`, `lib/engine/fake_engine.dart`,
`lib/engine/process_engine.dart`; sibling suites `flow_test.dart` and
`final_review_test.dart` checked before claiming a gap is suite-wide.

## Verdict

A strong, deliberately adversarial suite: held runs with late events,
confirmation invalidation by journey/mode/dry-run, stop/close
confirmation in both directions, stale-answer dropping for plans and
driver checks, and prepare gating are all pinned with exact engine-call
sequences. Its false confidence is in what the harness cannot express:
cancellation is instantaneous and always succeeds, no successor run is
ever started while a replaced run's stream is still open, several
confirmation fields are masked by the invalidation that clears them,
and the gates are keyed so same-device supersession cannot be staged.

## Medium-high

1. **Cancellation is modelled as instant and infallible, so the
   await-the-kill guards are unpinned.** `HeldRun.cancel()` (`:32-33`)
   only sets a flag: it never closes the stream, never errors, and
   completes immediately. The real `_ProcessRun.cancel()`
   (`process_engine.dart:404-412`) kills the process and waits up to
   5 s for exit (500 ms drain after cancel), then synthesizes a
   `cancelled` error + failed result if none arrived. Every stop/close
   test here therefore asserts only that cancel was *requested*
   (`run.cancelled`), never that exit/Stop waited for the engine to
   die. Mutation-verified: removing `await` from
   `await s.shutdown()` in `home_shell.dart:91` (`_onExitRequested`)
   passes the close-while-writing test — the window would exit with a
   real flash process still being killed, free to keep writing.
   The same shape covers `InstallScreen._stop` awaiting
   `cancelFlash()` (`install_screen.dart:13-14`) and
   `shutdown()` awaiting the handle cancels (`app_state.dart:1443-1450`):
   a slow, failing, or never-completing cancel is inexpressible.
   Relatedly, post-stop state is never asserted: the stop tests finish
   the held run with a fabricated failed result and `pumpAndSettle()`
   with no check of `busy`, step, `canRunAgain`, or whether Run again
   is offered after a user stop during writing — the exact state a
   user who stopped a real install lands in. The dispose/onDetach
   paths (`home_shell.dart:65,70-73`) fire `shutdown()` unawaited by
   design; the test at `:721-734` proves the request was made, and
   with an instant fake cannot distinguish "engine stopped" from
   "engine asked, app gone".

2. **No successor run is ever started while a replaced run's stream is
   still open, so the handle-identity guards are unpinned.** The one
   replaced-run test (`:328-352`) proves generation-dropping for a
   build whose result arrived before its stream closed — then changes
   device and finishes the old stream *before* any successor exists.
   But `_follow`'s `onDone` identity checks
   (`app_state.dart:876-883` build, `:944-946` unlock, `:1113-1115`
   flash, `:902-905` prepare) exist precisely for the interleaving
   this file never stages: old result arrives, user starts the next
   run (Run again after a failed/stopped flash is the realistic one —
   `flashRun.running` clears at the `ResultEvent`, `app_state.dart:92`,
   while the engine process may still be draining), then the old
   stream closes. Without the identity check that close nulls the
   *successor's* `_flashHandle`, and Stop (`cancelFlash`,
   `app_state.dart:1139-1141`) and `shutdown()` silently do nothing
   during a real write. Late events from the old stream after the
   successor starts (error/log/second result overwriting the new
   run's state) are likewise unstaged for flash/unlock/prepare;
   generation-dropping is proven only pre-successor, for build and
   detect (`:802-830`).

3. **Confirmation binding is masked by invalidation: the confirmed
   job/mode/dry fields themselves are never distinguished from current
   state.** Journey/mode/dry-run changes clear `_confirmed` entirely
   (`app_state.dart:722-732,1048-1061`), so every negative test here
   passes whether or not `canRunAgain` checks the job and whether or
   not `_startConfirmed` repeats the confirmed values. Mutation-
   verified together, whole file green: deleting `c.job == job` from
   `canRunAgain` (`app_state.dart:1073`), and making
   `_startConfirmed` flash with current `flashMode`/`dryRun` (and set
   `flashRunDry = dryRun`) instead of `c.mode`/`c.dry`
   (`app_state.dart:1106-1108`). The positive repeat in this file is
   only the dry space-retry (`:487-498`); a failed *update* is never
   repeated here (full and dry repeats live in `final_review_test`
   and `flow_test`), so "repeats only what was confirmed" is pinned
   for invalidation, not for identity. Same masking on the entry
   side: mutation-verified, replacing `install()`'s
   `!dryRun && !canInstallForReal` guard with only the prepare arm
   (`app_state.dart:1092`) passes — the matched-device arm is never
   exercised at state level (no direct `install()` with nothing
   detected, no unplug while the Review confirmation dialog is open;
   the dialog at `review_screen.dart:25-52` re-reads state on
   confirm, and only the button's `onPressed` at `:232` is ever
   shown disabled, in `flow_test`).

## Medium

4. **Same-device supersession cannot be staged with this harness, and
   one generation guard is mutation-dead because of it.** Gates are
   keyed by device (`resolveGates`, `:64`) or are single shared
   completers (`driverGate` `:57`, `spaceGate` `:61`): two overlapping
   loads/checks for the *same* device wait on the same gate and
   complete in start order, so "newer answer wins, older lands last"
   is inexpressible for plans, driver, and space. Mutation-verified:
   removing the generation check from `checkDriver`'s `current()`,
   keeping only the device check (`app_state.dart:1015`), passes the
   whole file — the stale-driver test (`:915-933`) only varies the
   device. The language test (`:882-913`) has the complementary
   weakness: the fake's plans are language-invariant
   (`fake_engine.dart:436-539` ignores `language`), so it asserts
   counts and last-resolve language only — that new plans actually
   replaced old ones, and that `profileId` survived the reload, are
   never asserted; a reload that kept the old map would pass if it
   still resolved and cleared `plansLoading`.

5. **Shutdown coverage is three runs wide.** Close/dispose are tested
   for flash and build, `shutdown()` directly for prepare
   (`:1088-1093`). Mutation-verified: deleting `stopDetect()` from
   `shutdown()` (`app_state.dart:1447`) passes — closing the window
   from Connect/Review with the watch running is never staged, and
   neither is closing during unlock. Also unpinned: shutdown
   idempotence, the starts-nothing-new guards after shutdown
   (`startBuild`/`install`/`runAgain`/`startUnlock`/`startDetect`
   `_shutDown` checks), and prepare starting from a build's `onDone`
   after shutdown began (build result lands while close is waiting on
   a slow cancel). Card/storage shutdown is the app_state review's
   busy-matrix item, cited not re-raised.

6. **The fake's flash stage sequence diverges from the protocol, and
   the stop/title stage matrix is mostly unsampled.** Real flash
   streams `check, driver, prepare, wait_device, flash, reboot`
   (`installer/docs/engine-protocol.md`, flash section;
   `flash.rs` stage calls) — there is no `backup` stage.
   `FakeEngine.flash` invents one (`fake_engine.dart:813-814`,
   full mode, *before* `prepare`/`wait_device`), and `backup` is in
   `_writingStages` (`app_state.dart:424`), so every fake full
   install transiently passes through a "writing" stage before the
   device is even connected, with the Install page showing the
   installing title for it (`install_screen.dart:38-47`).
   Mutation-verified: shrinking `_writingStages` to `{'flash'}`
   passes this file (the app_state review already noted
   `backup`/`reboot` unpinned; the fake divergence is the new part —
   no test can catch the app and engine disagreeing about stage
   names, because the tests hand-feed the same invented strings).
   Stop confirmation and page titles are sampled at `check`,
   `prepare`+`wait_device`, and `flash` only; `driver`, `reboot`,
   and no-stage-yet are never staged, and the prompt's clearing on
   the `flash` stage is not asserted (`:1095-1131`).

7. **The device watch is tested at its edges, not in live
   transitions.** Covered: watch ends, watch errors (with late
   lines), restart from Connect, leaving Review forgets the list.
   Never staged: unplug while sitting on Review (empty
   `DevicesEvent` after a match — Install must disable and
   `install()` must refuse; see finding 3), a list with only another
   device or several devices (`matchedDevice` selection,
   `app_state.dart:365-366`), the restarted watch failing again,
   `restartDetect()` while already running (the `_detectHandle`
   guard is only indirectly pinned by the detect-count assertions
   at `:958-988`), and a watch error arriving on Review rather than
   Connect (the notice + Install state there).

8. **Prepare edges beyond the happy gate.** Covered: starts on build
   finish without locking, real Install waits, failed prepare still
   allows install without raising the space dialog, dry run never
   waits, new build/device stops it, close stops it, Review button
   state. Never staged: prepare for an update-mode journey or a mode
   change while prepare runs (app_state finding 12 territory — the
   test-side gap is that `prepare` is only ever asserted as
   `prepare full`), the export-only/on-Android/wrong-host gates in
   `_startPrepare` (`app_state.dart:890-892`), build failure starting
   no prepare, prepare stream ending without a result (engine
   crash), Run again / space Check again while prepare is running
   (`canRunAgain`'s prepare arm, `app_state.dart:1073`), the dry-run
   Install button being enabled on Review while preparing (widget
   level; state level is covered), and late prepare events after a
   cancel/successor (finding 2).

9. **Call recording drops the arguments that identify the job.**
   `ControlledEngine` and the fake record `flash full`,
   `prepare full`, `build <device> <profile>` — never the job path
   (`:99-182`; `fake_engine.dart:691,744,768`). A regression flashing
   or preparing a different job than the one confirmed/built passes
   every call-sequence assertion in this file; `buildOk` (`:184-189`)
   also fixes one job path per device regardless of workspace or
   profile, so job identity is constant across the whole suite.
   Held builds likewise don't record workspace/imports/
   delete-downloads, `resolve` overrides are dropped by the override
   (`:74-83` calls `super.resolve` without them), and the
   `failFlashes` run (`:166-175`) is not tracked in `flashes`, so its
   cancellation is unobservable. Only two devices, the `medium`
   profile, and `connectFirst` true/false for one device are ever
   exercised (profile limitation deduped to the app_state review).

## Medium-low / low

- **`until()` silently gives up** (`:191-196`): after 2 s it returns
  whether or not the condition held. Most callers backstop with an
  `expect`, so this is fragility rather than a hole, but the
  negative assertions after fixed `settle()` waits (20 ms, `:187`)
  — plans dropped (`:935-956`), late detect lines (`:802-830`) —
  can pass vacuously on a loaded CI machine if the stale answer
  hasn't been delivered yet; the file's own comments (`:479-497`)
  record fixed waits already being too short on slow CI.
  `pumpAndSettle` in the shared helpers (`:238-290`) similarly turns
  a prepare that stops completing into a timeout rather than an
  assertion (the known-fraction workaround at `:1185-1199` shows
  the shape).
- **One viewport, one locale, no teardown.** All widget tests run at
  1600×1400, English, `onAndroid: false` (`:238-251`); the
  confirm-stop/install dialogs are never shown at a small size,
  large text scale, or RTL. `AppState`s are never disposed and held
  runs are left open in several state tests (prepare held at
  `:1060-1070`, detect at `:958-988`), so a leaked timer/subscription
  regression has nothing to trip over.
- **Retry-after-failure state is thin outside flash.** Cancelled
  unlock: `canProceed(unlock)` and restarting unlock are unasserted
  (`:859-880`). Build failure: no safety test fails a build and
  checks `canProceed(build)`, furthest, no-prepare, and retry.
  Journey-change Run again: the step afterwards is not asserted
  (the comment at `:430` says it goes back to Review; with
  `furthest` pulled to journey, `goTo(review)` is in fact refused
  and the wizard stays — the test doesn't pin either behaviour).
- **Double-action re-entrancy** (double Stop, double window-close
  request stacking confirm dialogs in `home_shell.dart:82-93`,
  stage advancing while the stop dialog is open) is never staged;
  the modal barrier covers taps, but OS close requests are not
  taps.

## Checked / cleared

- Build lock (device/journey/step/rail/Back/Next) and unlock lock,
  with release after completion/cancel.
- Replaced-build late log/result dropping; device change during the
  space check starting no build and showing no stale space answer.
- Confirmation invalidation by journey, mode, and dry-run both ways,
  including furthest pull-back and fresh confirmation for the new
  mode; dry space-retry repeats dry, dry-off retry starts nothing
  and returns to Review.
- Stop without asking during checks/waiting and for dry runs; stop
  asking while writing, keep-then-stop; window close asking while
  writing, not asking during checks, macOS default not asking but
  still cancelling, Windows/Linux guard defaults, dispose cancelling.
- Dry run never proceeding past Install or claiming installed.
- Watch end/error forgetting devices, error surfacing, restart;
  Review re-watching instead of trusting a stale list.
- Language reload keeping plans during the load and queueing a
  second pass so the last language wins (call counts); stale-device
  plans and driver answers dropped, fresh driver check landing.
- Prepare gating real install at state and widget level, failure
  not blocking, dry run not waiting, cancellation on new
  build/device/close; Install page stage titles and the macOS
  accessory notice appearing only at `wait_device`.
- CI wiring: whole-suite `flutter test` on three OSes (gating and
  count-floor caveats deduped to the app_state review).

## Refactors, leverage order

1. Make `HeldRun.cancel()` completable/failable by the test (a gate
   the test releases, stream close + synthesized cancelled result
   like `ProcessEngine`), and assert post-stop state. This pins the
   await-the-kill guards on close/Stop/shutdown.
2. Stage successor interleavings: start the next flash/build/unlock
   while the previous stream is open, then close/emit on the old
   one; assert handle identity (Stop still works) and state purity.
3. Record full call arguments (job, workspace, imports) in
   `ControlledEngine`/fake, and add a positive update-mode Run
   again plus direct `install()` with no matched device, so
   confirmation identity is pinned rather than masked.
4. Per-call gates (queue of completers) for resolve/drivers/space
   so same-device supersession and language-content replacement
   are stageable.
5. Drive the stage matrix from the protocol samples (one table:
   stage × stop-confirmation × page title), and align
   `FakeEngine.flash`'s stages with the protocol (drop or rename
   the invented `backup` stage; decide whether `_writingStages`
   should contain it).
6. Live-transition detect tests (unplug on Review, wrong/multiple
   devices, second failure) and shutdown-matrix tests (detect,
   unlock, after-shutdown starts).

## Gaps

Static review plus local run and the mutations named above, all in a
base archive extract; no device, no real engine process, no
Windows/macOS run (the macOS variant is a platform override on
Linux). Mutation escapes are for this file; sibling suites were
checked by reading, not re-run under mutation. Dedupe by prior
report text.
