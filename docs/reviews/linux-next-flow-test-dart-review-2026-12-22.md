# Adversarial review: `installer/app/test/flow_test.dart` (735 lines, 25 tests)

Reviewed at queue base `373eaef6`. The file is byte-identical at current
linux-next `b7f38abd` (735 lines, empty diff), so every finding stands at
tip. Review only, no fixes.

Dedupe: the `app_state.dart` review already covers profile switching
being untestable with the fake (only `medium` is ever available), the
busy-lock matrix, and gate-revocation not pulling back `furthest`; the
`safety_test.dart` review covers instant/infallible cancellation, the
device watch's live transitions, one-viewport/one-locale staging, and
call recording dropping job-identifying arguments; the
`fake_engine.dart` review covers dry-run running the write script,
catalog drift, and asymmetric failure injection; the `common.dart`
review covers dialog identity and suppressed local-error details.
Those are cited, not re-raised. Sibling suites (`safety_test.dart`,
`final_review_test.dart`, `device_screen_test.dart`,
`build_options_test.dart`, `linux_card_test.dart`, `l10n_test.dart`)
were checked before claiming a gap is suite-wide. CI genuinely runs
this file: `installer.yml`'s App job runs `flutter test` (whole suite).

## Verdict

A good end-to-end smoke suite: the full walkthrough, both journeys,
needs-Windows in both directions, dry-run containment, Unisoc
connect-after-install on Windows and Linux, disk-space dialogs, clean
defaults, and language switching/RTL are all driven through the real
widget tree. Its false confidence is that it mostly asserts presence —
text on screen, a call somewhere in the log — rather than exactness:
the profile step is never operated as a control, extra destructive
engine calls pass, and several "the other half" assertions (engine
language after reverting to system, build identity on the export path,
retry after a failed build) are missing.

## Medium

1. **The profile step is displayed, never operated.** The only
   profile-specific test (`:179-187`) asserts two "Not published yet"
   labels and the ARMSX2 exclusion text. No test taps an unavailable
   profile card, and none selects an available one — every walkthrough
   accepts the default `medium` (`pickAndBuild`, `:46-67`, never touches
   a `profile-*` key; grep confirms no `profile-` key or
   `selectProfile` anywhere in the test tree outside the Linux-card
   keys). Mutating `profile_screen.dart`'s
   `onTap: available ? onTap : null` to always call `onTap` — letting a
   user select an unpublished profile and build it — passes this file
   and the whole suite. The app_state review noted switching is
   untestable with the fake because only `medium` is available; the
   unavailable-card tap is testable today and still untested.

2. **Engine-call assertions are `contains`, so extra destructive calls
   pass.** `expect(engine.calls, contains('flash full'))` (`:169`,
   `:304`, `:406`), `contains('build anbernic-rg-cube medium')`
   (`:144`, `:502`), `contains('prepare full')` (`:403`),
   `contains('drivers anbernic-rg-cube install')` (`:430`), and the
   clean-path `contains` (`:603-608`) all pass if the app additionally
   flashes a second time, builds twice, or cleans extra paths, as long
   as the expected string appears once. Exactness exists only where a
   count was the point (`detect` once, `:171`; dry-run twice and no
   real flash, `:359-360`). The full walkthrough never asserts
   `flash update` is absent (the returning-journey test does,
   `:305`), and no walkthrough asserts the build/flash happened
   exactly once. Safety_test pins exact sequences for its scenarios;
   the headline happy path does not.

3. **Reverting to system language never asserts the engine follows.**
   The picker test (`:615-637`) asserts `engine.language == 'de'` and
   a catalog re-fetch after choosing Deutsch, then taps `lang-system`
   and asserts only the English title and `store.value == null`
   (`:634-636`). If `useEffectiveLocale` failed to push the resolved
   system locale back to the engine — UI in English, engine text and
   `--lang` stuck in German — this test stays green. The catalog
   re-fetch count is likewise asserted for the switch to German
   (`:631`) but not for the revert. A saved invalid/unknown language
   code in the store is also never staged (`MemoryStore` is only fed
   valid codes, `:639-680`).

4. **The export-only path never asserts what was built.** In the
   needs-Windows walkthrough (`:189-220`), after `start-build` the test
   taps Next and asserts the Done screen (`:211-219`) without checking
   `build-complete`, the `build anbernic-rg557 medium` call, or any
   exported artifact identity. The Next tap indirectly pins that the
   gate opened, but a build of the wrong device/profile — or a second
   build — passes. The host-refusing variant (`:248-270`) similarly
   asserts the dialog and Done screen but not that flash was attempted
   exactly once. (Export artifact identity is also the app_state
   review's confirmation-binding theme, cited there; the missing
   assertions here are this file's.)

5. **A failed build is shown once and never retried.** The crashing
   engine (`:96-124`) stages a catalog failure (retried successfully,
   `:693-694`) and a build crash whose translated error is asserted
   (`:703-709`) — then the test ends. No second `start-build` tap, no
   assertion that the workspace/journey selections survive, no
   build-complete after a recovered engine. Build is the longest,
   most failure-prone step in the real flow; its recovery path through
   the widget tree is unpinned. (Generic flash-failure retry is
   covered in safety/final_review; build retry is not.)

## Medium-low / low

- **Back navigation is exercised once, through the state API, not the
  UI.** The only back-step is `s.goTo(...); s.back()` in the Unisoc
  test (`:408-412`). The Back button, rail taps, changing device or
  journey after a completed build, and unchecking "backed up" /
  unlock-confirm after proceeding are never driven in this file
  (gate revocation itself is app_state finding 9, cited).
- **Automated unlock is a state test with a silent poll.**
  `:434-450` polls `unlockRun.ok` for up to ~500 ms and asserts the
  call was made; no widget, progress, failure, or cancel path, and no
  assertion about what the wizard does next. Unlock failure through
  the UI is unstaged anywhere in the suite.
- **Android notice asserts presence only** (`:722-735`): not that the
  device step is unreachable or that no engine call was made.
- **Space-dialog recovery is half-asserted.** "Choose another folder"
  (`:506-526`) asserts the re-check call and the new path text, but not
  that the dialog closed or that a subsequent build in the new folder
  completes. The clean test (`:575-612`) asserts defaults and the exact
  default path list, but never unchecks scratch/downloads or checks
  image (backup deletion itself is covered in final_review).
- **`pumpAndSettle` + zero-step fake means intermediate states are
  never observed**: no building spinner/progress, no detect polling
  interval, no disabled-Next-while-building in this file (safety_test
  covers the rail/Back lock; the flow file's `build-complete`
  assertion at `:65` is effectively "instant build finished").
  One viewport (1600×1400, `:24`) throughout — cited from the
  safety review, noted here because flow is where small-window
  step layouts would break first (device_screen has one small-window
  test; no other step does).

## Checked / cleared

- Journey gating is genuinely pinned both ways: first-time shows
  unlock (`:329-337`), returning skips it and defaults to full with
  update offered but not chosen (`:272-307`), update selectable with
  its requirement text (`:309-327`), and first-time offers no update
  mode at all (`:162-163`).
- Dry-run containment is exact: run-again repeats dry, no real flash
  call, turning dry-run off without a detected device leaves Install
  disabled (`:339-370`).
- Space arithmetic text (need/free, drive letter), delete-downloads
  propagation to both space and build calls, and flash-space
  check-again retry with the engine hint vs Details split
  (`:453-573`) are all asserted at the string level.
- Language rendering: de switch + persistence + engine notification,
  saved zh-tw at start, ar/he RTL with rail position, ja LTR
  (`:614-680`) — the gap is only the system-revert half (finding 3).
- Translated app-raised errors: catalog `no_answer` and build
  `engine_crashed` render in French with the hint naming the Copy
  details button beside it (`:682-720`).

## Refactors, in leverage order

1. Tap the unavailable profile card and assert selection/build are
   unchanged; give FakeEngine a second available profile (app_state
   refactor 6) and drive a non-default selection through
   `pickAndBuild`.
2. Assert exact call sequences (or at least exact counts of
   build/flash/clean/prepare) in the walkthroughs, including absence
   of the other flash mode.
3. Complete the language test: engine language and catalog re-fetch
   after reverting to system; stage an unknown saved code.
4. Assert build identity/completion on the export path and
   flash-attempt count on the host-refusing path.
5. Retry-after-build-failure walkthrough; drive Back/rail and
   change-of-mind through the UI; unlock failure through the UI.

## Gaps

Static review at base and tip (file identical); sibling suites checked
by reading/grep, not re-run under mutation. A local `flutter test
test/flow_test.dart` run from a base archive extract was started but
did not finish compiling under VM contention and was interrupted by a
runtime restart, so no local pass is claimed (CI runs the whole suite
in the App job). No device, real engine process, or Windows/macOS
run. Dedupe by prior report text.
