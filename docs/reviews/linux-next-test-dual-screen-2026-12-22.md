# Adversarial review: `tests/unit/test_dual_screen.py` (654 lines)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (32 tests). At current linux-next
tip `fe5b0e7a` the file differs only by PR #164's DraStic removal
(the `drastic_nano.session` alternative dropped from one assertion);
every finding below stands at tip.

Evidence: full read of the suite, `tests/util.py`'s patch reader,
`test_monitor_audio.sections/added`, and the patch sections it
asserts on. Suite run at base in a detached worktree:
**32 tests, OK, 1 skipped** (the TaskMove host model — no javac on
this VM; CI's ubuntu runner has one, and `tests/run.sh quick`
discovers this file, so it is CI-wired). Eight subject mutations
were run against the patch series: **six stayed green**, two went
red (controls). Deduped against the dual_screen_test.cpp,
NanoMenuMonitorMode and test_input_mode coverage: the C++ module's
identity/settle/lease findings and the 15 s trial self-oracle there
are that suite's; this file is the Android/patch-text half.

## Verdict

A thorough contract checklist over the Thimsy patch text: the
second-screen property's single publisher, controller-never-names-
a-display with the old Controller Focus identifiers asserted gone,
per-display wait/prune, Main Screen swap/trial wiring, Move to
Other Screen's rules actually compiled and run on the host
(≥115 checks, count floor present), shell-command uid gate, and
21-language string presence. Its weakness is the medium: almost
everything is substring presence in patch hunks, so it pins that
the right *text* was added somewhere in the series, not that the
composed result does it once, in reach, with the right constants.

## Medium-high

1. **Cross-process constants are not pinned.** `TRIAL_MS = 15000`
   → 99000 stayed green, `SWAP_GAP_MS = 3000` → 0 stayed green:
   the suite asserts the trial/gap *mechanisms* by name
   (`GammaosScreenArrangement.TRIAL_MS`, `swapSettled`) but never
   their values, although 15 s is the contract Nano's Keep prompt
   counts down from (the DUAL2 strings even say "shows for 15 s",
   asserted as text) and the gap is the anti-flap pacing. Same
   shape: `kTrialSecs`/`kGuardMs` on the Nano side are named, not
   valued. (The C++ suite's trial self-oracle was filed there;
   here there is not even a self-oracle.)

2. **Presence in the series ≠ presence in the result.**
   `sections()` concatenates every series part's section for a
   path (`setdefault` + append), and `added()` keeps every `+`
   line from every part. A line added in an early part and
   removed or superseded in a later part still satisfies
   `assertIn`. Probe-verified in miniature: appending
   `SystemProperties.set(GAMMAOS_SECOND_PROP, "-1");` immediately
   after the asserted publish line stayed green — the suite
   cannot see a second, later write to the property it exists to
   keep single-sourced. The same applies to every exact-line
   assertion: duplicates, later overrides and dead copies are
   invisible; only absence is caught.

3. **"Gone" is only checked inside hunks.** `left()` is the new
   side of the patch's hunks (context + added lines). Every
   removal claim — Controller Focus identifiers, old properties,
   `mGammaosKeyTargets`, old strings, `ProtoLog.` — is
   `assertNotIn(..., left)`, i.e. absent from the neighbourhoods
   the patch touched, not absent from the file. An identifier
   surviving elsewhere in `InputDispatcher.cpp` outside every
   hunk, or reintroduced by a later series part in a hunk this
   file doesn't read, passes. For a suite whose headline is
   "the controller never has focus on the second screen, the old
   machinery is gone", the composed-file check is the one that
   matters and it is never done (the patch is never applied).

4. **The dispatcher tests are names, not tests.** All 25
   `DISPATCHER_TESTS` are asserted as `TEST_F(...) {` lines in the
   added text; inserting `GTEST_SKIP();` as the first body line
   stayed green (probe-verified), and empty bodies would too.
   These are the only behavioural tests of the input-routing
   rules — everything else here is text — and they run only in a
   later AOSP build (plan §7), so a skipped/emptied case is
   invisible in both CI here and, unless someone reads output,
   there. No assertion on the fixture's setup helpers beyond one
   fake-policy signature line.

5. **i18n checks presence, not format safety.** Each language
   must have each key with a non-empty value (`"[^"]+"`); only
   the Move strings must differ from the English key. Dropping
   the `%d` from the Japanese trial string stayed green, and
   adding a `%s` stayed green (both probe-verified) — a
   placeholder mismatch in a printf-style string is a crash or
   garbage countdown, and 21 languages × 3 string sets are
   checked for everything except that. The JSON is never parsed:
   duplicate keys, trailing commas the regex tolerates, and a
   value that is the English text (untranslated) all pass for
   DUAL2/NEW strings. Language count is `len(sections matching
   i18n/*.json) == 21` — a language file the patch stops
   touching drops out of the count and fails, but a 22nd language
   added to Nano without patch hunks for these strings is
   invisible until it touches the patch for another reason.

## Medium

- **`function()` extraction is first-match, brace-naive.** It
  takes the first occurrence of the signature and cuts at the
  first `\n}\n`. A declaration, comment or earlier overload
  containing the signature text, or a column-0 `}` inside the
  body (a nested namespace/class close, a raw string), silently
  re-scopes every assertion in `screenSwap`, `panelAppTick`,
  `moveAppRequest/Tick`, `buildQuickMenuItems` etc. Ordering
  assertions (`assertLess(index, index)`) likewise use first
  occurrences anywhere in the section, not within one function.
- **The TaskMove model is the strong part; its seam is sampled.**
  Rules compile and run with a count floor — good. But
  `GammaosTaskMover` (the framework half) is text-only: check
  ordering before first reparent, `catch (RuntimeException)`,
  reply shapes. A mover that reparents the partner before the
  task, or reports `swapped` from the wrong comparison, passes
  if the asserted lines remain. `exitCode(reply)` values are
  never pinned here.
- **One dialect of everything.** Property values (`"panel"`,
  `"dual"`), display ids (0/second), uid set, string keys: each
  asserted in the one shape the patch uses. `second <= 0`
  refusal, `disp = -1` Back command, trial answer parsing
  (`trial panel N` shapes) are NanoScreenChoice's unit tests,
  not presented here; the seam between Nano's parse and
  system_server's reply format is asserted from both ends as
  text, never round-tripped.
- **No count floor for the suite itself.** 32 tests; deleting
  one is green in CI (discovery only). The TaskMove check count
  has a floor; the file doesn't.
- `sections()` path regex `diff --git a/(\S+) b/` cannot match a
  path with a space; such a file would silently merge into the
  previous section. No such path today.

## Cleared

- The uid gate exact line is genuinely pinned: widening it
  breaks the asserted string (by construction; the asserted
  order ROOT/SYSTEM/SHELL matches exactly one of the three
  similar lines in the patch, the move command's).
- Dead-code guard on the key routing: `if (false && ...)` went
  red — the regex anchors the condition shape, not just presence.
- IDC exactness: an extra property line went red; the built-in
  pad's file is asserted whole, the one whole-file assertion in
  the suite.
- Move rules: host-compiled from the patch's own new files (not
  a stale AOSP copy), ≥115-check floor, `FAIL` absence, pure-Java
  import check — the model other patch-text suites should copy.
- Old-string absence in i18n is checked on the new side, and
  language count is exact (21), not a floor.

## Refactors, leverage order

1. Apply the patch (or read the composed tree the release
   builds) for the "gone" and single-publisher claims: assert
   identifiers absent from whole files and exactly one
   `GAMMAOS_SECOND_PROP` write in the composed
   LogicalDisplayMapper.
2. Pin the constants literally: `TRIAL_MS = 15000`,
   `SWAP_GAP_MS`, Nano's `kTrialSecs`/`kGuardMs`, and tie the
   "15 s" string to the same number.
3. Parse the i18n JSON; assert placeholder multisets match the
   English key and values differ from it (all three string
   sets); derive the language list from Nano's i18n directory,
   not from patch sections.
4. Assert dispatcher test bodies are non-trivial (no
   `GTEST_SKIP`, an expectation per case) or count them in the
   AOSP test run.
5. Brace-match `function()` and scope ordering assertions to
   the extracted body.

## Gaps

No AOSP build, no device run; the TaskMove model was skipped
here (no javac) and its ≥115 checks taken from the assertion,
not observed. Mutations were patch-text edits in a base
worktree, restored after each; the composed-result claims are
by construction from `sections()/added()/left()`. Nano-side
parsers (NanoScreenChoice, nanomove) read only where asserted.
