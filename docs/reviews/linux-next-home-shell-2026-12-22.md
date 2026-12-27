# Adversarial review: `installer/app/lib/screens/home_shell.dart`

Date: 2026-12-22 · Review #474 · Review only, no fixes
Reviewed at queue base `373eaef6` (371 lines, blob `3c563748c`,
verified on the laptop review branch at `11a24ed08`, clean tree).
The file is identical at linux-next tip `37b9da6ac` (empty diff),
so every finding stands at tip. Evidence: full read of the file,
its only production caller `main.dart`, the `AppState` surface it
drives (navigation, `busy`/`stopNeedsConfirmation`, `hostError`/
`spaceProblem`, language, shutdown), the dialog helpers in
`widgets/common.dart` and `widgets/free_up_space.dart`,
`l10n/languages.dart`, and the shell-touching tests
(`flow_test.dart` language/rail/space, `safety_test.dart`
close/dispose, `device_screen_test.dart`/`final_review_test.dart`
dialogs). A probe widget test was run on this VM against an exact
base extract of `installer/app` (Flutter 3.50.3): dialog
arbitration, folder-picker re-trigger, language re-tap, narrow
widths, state swap, and double-tap Next; outcomes quoted below.
No desktop window, native picker, or real engine was exercised.
Deduped against PR #160: `app_state.dart` (clean/driver outside
`busy`, shutdown one-shots, `exportAnyway` without a busy guard,
gate revocation vs `furthest`, unlock `not_enough_space` filed as
a build problem), `common.dart` finding 4 (dialogs return bare
values, stop confirms stack), `device_screen.dart`,
`linux_card_screen.dart`, and `safety_test.dart` (close/dispose
coverage three runs wide, stacking never staged) — cited where
they interact, not re-filed. No prior PR #160 report or comment
covers `home_shell.dart` itself (absence-checked on the review
branch and in the PR's comments).

## Verdict

The shell's shape is right: one window, rail mirrors for RTL,
screens are a pure switch over `WizardStep`, Next/Back/rail all
delegate to `AppState`'s gates rather than re-deriving them, the
window-close question reuses the Stop dialogs (card vs install),
and shutdown is wired to exit-request, detach, and dispose.
Against the single-dialog, single-activation happy path it is
correct, and the safety tests cover that path well.

The weakness is that the shell is the app's only dialog
coordinator and it coordinates with one bool and build-time side
effects. Two engine-raised dialogs (needs-Windows, not-enough-
space) can arrive in any order relative to each other and to the
language/confirm dialogs, and the arbitration loses one,
strands the other, or re-opens a third after the user already
answered it. The same unbound-activation pattern recurs in
navigation: Next is not bound to the step it was rendered for, so
a double activation walks two steps. None of this needs a hostile
input — a flash that fails with `unsupported_host` while a space
dialog is up, or a double-click on Next, is enough.

## Medium

1. **Dialog arbitration loses the needs-Windows dialog and
   strands the space dialog.** `build` (`:221-236`) schedules a
   post-frame callback per rebuild for each pending problem, but
   the two are handled asymmetrically. For `hostError` the
   callback clears the error *before* `_needsWindows` checks
   `_dialogOpen` (`:110-122,223-228`): if the space dialog (or a
   needs-Windows dialog from `_next`) is already open,
   `_needsWindows` returns immediately and the error — with its
   export-anyway offer — is gone, never re-shown. Probe-verified:
   space dialog open, set `hostError`, pump — `hostError` null,
   no needs-Windows dialog, and cancelling the space dialog does
   not bring it back. The reverse order strands instead of
   losing: a `spaceProblem` arriving while the needs-Windows
   dialog is open is not scheduled (`_dialogOpen` true at build),
   and `_needsWindows` clearing `_dialogOpen` on completion
   triggers no rebuild or notify, so nothing re-checks the
   pending problem. Probe-verified: after tapping OK the space
   dialog is still absent with `spaceProblem != null`; it appears
   only after an unrelated `notifyListeners`. In production that
   notify usually comes from the next progress event — but a
   finished/failed run may emit no more, leaving the user on a
   step whose space problem is silently pending. This extends
   `common.dart` finding 4: the pair is not merely stackable, it
   is lossy in one order and stuck in the other. Two aggravators
   in the same code: the host callback never identity-checks the
   error it captured (the space callback does, `:233`), so an
   error replaced before the frame is cleared unseen and the
   dialog text/export offer are computed from whatever
   `s.device`/`s.step` are current at callback time; and neither
   `_needsWindows` nor `_space` resets `_dialogOpen` in a
   `finally`, so a dialog future that completes with an error
   (e.g. the route is torn down under it) leaves the flag set and
   suppresses both dialogs for the rest of the session.

2. **"Choose another folder" re-opens the space dialog behind
   the picker, and its answer then acts on a cleared problem.**
   `_space` sets `_dialogOpen = false` *before* the switch
   (`:154`), and the `chooseFolder` arm clears `spaceProblem`
   only *after* `pickDirectory()` returns (`:160-163`). During
   the whole native-picker wait the problem is still pending and
   the guard is down, so the next rebuild — the dialog's own pop
   animation is enough — schedules `_space` again for the same
   problem. Probe-verified with a held picker future: after the
   picker completes with `/big`, `workspace` is updated and
   `spaceProblem` is null, yet a space dialog is on screen. Its
   answers are unbound (the `common.dart` finding-4 shape, here
   reachable without stacking tricks): "Check again" calls
   `recheckSpace()` with no problem, which falls into the build
   arm and calls `startBuild()` — a build the user never asked
   for, from a dialog about a folder they already replaced;
   "Cancel" clears whatever problem is current by then, possibly
   a newer one; "Choose another folder" reopens the picker and
   overwrites the workspace again. The `freeUp` arm shows the
   intended discipline (flag held across the second dialog,
   `:148-153`); the picker arm just doesn't follow it. The
   `checkAgain` arm has the milder form: the flag drops before
   `recheckSpace()` is awaited, so a fresh problem raised during
   the recheck opens its dialog while the first `_space` is
   still in flight.

## Medium-low

3. **Next is not bound to its step: a double activation skips a
   step.** The button is the same widget at the same position on
   every step (`:330-337`), `_next` (`:169-180`) re-derives the
   step from current state, and neither it nor `AppState.next()`
   checks that the activation belongs to the step that rendered
   it. Where the following step's `canProceed` is already
   satisfied — returning-user flow: profile/journey chosen, build
   current, backup ticked, unlock confirmed or route `none`,
   first-boot always — the second click of a double-click (or
   Enter/Space key-repeat on the focused button, focus never
   moves on step change) advances again. Probe-verified: built,
   rail back to Journey, two taps on Next land on Backup, the
   Build step never shown. The blast radius is bounded — Review
   hides Next and Install has its own confirmation, so this
   cannot start a flash — but it can blow past the backup/unlock
   attestations' screens in a returning flow, and the device-step
   arm is worse: `deviceNext()` has no busy/canProceed recheck at
   all, so a stale activation there acts on whatever device is
   selected when it lands. Back has the symmetric shape (double
   activation goes back two), which is benign by comparison.

4. **The language dialog is outside the dialog discipline, and
   re-tapping the current language does nothing.** `_pickLanguage`
   (`:182-215`) doesn't set `_dialogOpen`, so an engine-raised
   space/needs-Windows dialog stacks on top of it (and a window
   close stacks the stop confirm), leaving the picker underneath
   with a stale `groupValue` snapshot; the button is also enabled
   mid-run, so a language change during a flash/card write
   triggers the catalog/plans reload and switches
   `engine.language` under the running job (the reload races
   themselves are the `app_state` review's). Separately,
   `RadioGroup.onChanged` only fires on a *change*: tapping
   "System" when already on system, or the current language,
   leaves the dialog open with no feedback — probe-verified both
   ways. The only exits are picking a different language or
   barrier/Esc dismiss, which a user who opened the dialog to
   confirm the current setting has no reason to guess. After the
   await there is also no `mounted` check before `setLanguage`.

5. **The shell captures `AppState` once and never rebinds.**
   `initState` reads the state, conditionally kicks off
   `loadCatalog`, and binds `onDetach`/`dispose` shutdown to that
   instance (`:53-74`); `build` and `_onExitRequested` read
   whatever the provider currently holds. If the provider value
   is ever swapped under a retained `HomeShell` state (embedding,
   a future restart-flow, tests pumping a second app), the new
   state's catalog is never loaded — probe-verified: after the
   swap the device screen spins forever (`pumpAndSettle` times
   out) — while dispose/detach shut down the *old* state and
   exit-request shuts down the new one. In today's `main.dart`
   the state is created once and provided by value, so this is a
   contract bug rather than a reachable user path; it is also
   exactly the shape that makes widget tests pump a fresh tree
   instead of reusing one, hiding it.

## Low

6. **Layout and rail semantics assume the desktop default.**
   The rail is a fixed 240px with no collapse and the runners set
   no minimum window size; probe at 400px wide overflows the
   shell's own bottom row (`:320`, 8.4px) on top of the device
   screen's overflows (that screen's review). 480px and 2× text
   at 1280×720 are clean. The rail's leading icon shows
   `check_circle` for every step before `furthest` — including
   the current step when the user has gone back, and steps
   reached by jumping (export-only Done) rather than completing
   — so "done" means "furthest passed this index", and the
   current step loses its distinct marker exactly when revisiting.
   Disabled rail entries (future steps, or everything while busy)
   give no reason and are not focusable; step changes move no
   focus and announce nothing, so a screen-reader user activating
   Next hears the same button label on the new step. The catalog
   version footer renders from a stale catalog even when
   `catalogError` is set (the error itself is the device
   screen's surface).

## Checked / cleared

- Window-close guard defaults: Windows/Linux ask, macOS doesn't
  (documented, tested per-platform); no iOS/web runner exists, so
  the `kIsWeb`/mobile arms of `defaultGuardWindowClose` are dead
  but harmless, and `AndroidNotice` is the only Android surface.
- Close during card write asks the card question, flash writing
  stages ask the install question, everything else stops without
  asking — consistent with the screens' own Stop buttons
  (unlock/storage stops are likewise unconfirmed there). The
  one-shot/shutdown gaps behind that are the `app_state` review's
  finding 8, not re-filed.
- Rail/Back/Next delegate to `canGoTo`/`canProceed`/`busy`
  rather than re-deriving gates; tapping the current rail entry
  re-enters the step but `startDetect` is handle-guarded, so no
  duplicate device watch. Skipped steps are hidden from the rail
  and skipped by Next/Back consistently.
- RTL mirroring is real: rail moves to the right under Arabic
  (tested), directional padding in the header; the language list
  itself renders native names, and `zh-cn`/`zh-tw`/`system`
  round-trip through `languageByCode` validation in `AppState`.
- `_screen` is exhaustive over `WizardStep` with const screens;
  no per-step state is held in the shell to leak across steps.
- Space-dialog message selection: build problems with need/free
  or a drive reason get the sized text, flash problems get the
  engine hint; FAT32/probe-failed correctly suppresses Free-up.

## Refactors, in leverage order

1. One dialog coordinator in the shell (or `AppState`): a queue
   of pending dialog requests with identity, single-flight,
   `finally`-reset, and completion that re-checks the queue —
   kills findings 1, 2, and the stacking half of 4, and gives
   `common.dart` finding 4 its missing owner. Clear `hostError`
   only when its dialog is actually shown.
2. Hold `_dialogOpen` across the whole `_space` resolution
   (picker and recheck included), and clear/bind the problem
   before awaiting anything user-paced. Subsumed by 1, but a
   two-line interim.
3. Bind Next/Back activations to the rendered step (pass the step
   into `_next`, ignore if `s.step` has moved; same for the
   device arm), or debounce navigation activations.
4. Language dialog: pop on re-tap of the current value (use
   `onTap` on the tiles or compare before delegating to
   `RadioGroup`), register it with the coordinator, `mounted`
   check after the await.
5. Rebind on provider change (`didChangeDependencies`): load the
   catalog for, and shut down, the state actually in use.
6. Small: minimum window size in the runners or a collapsing
   rail; rail icon distinguishes current from completed; focus/
   announce the new step heading on navigation.

## Gaps

Probe-verified on this VM from an exact base extract; no real
desktop window close (the OS exit-request path is covered by
`safety_test.dart`'s `handleRequestAppExit`, not re-run here), no
native folder picker (held future substituted — the re-trigger
needs only a pending picker plus a rebuild, both reproduced), no
real engine raising `unsupported_host`/`not_enough_space`
concurrently (the arbitration inputs were set directly on
`AppState`, which is what `_follow` does). Existing
`flow_test`/`safety_test` suites were read, not re-run; the
probe's narrow-width case also surfaced device-screen overflows
already covered by that file's review. Whether language switching
mid-run is a supported feature or an accident is a product
question the code currently answers by leaving the button live.
