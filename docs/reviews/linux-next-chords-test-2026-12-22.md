# Adversarial review: `linux/src/thimsy-padd/tests/chords_test.cpp`

Reviewed at queue base `373eaef6` (1,344 lines, 79 tests). Current
linux-next `975da983` grows it +63 lines (4 tests) alongside a
`Chords.{cpp,h}` change (`fnOverGame_`); that delta closes finding 2
below and is noted where relevant. PR #164 (`af0ddc04`) doesn't touch
the file or its subjects. Review only — no fixes. Deduped against the
padd `main.cpp`, NanoMenuInput, NanoButtonMap(_test) and main
adversarial reviews; extensions are marked. Static review; no code
executed, no device run.

## Architecture verdict

One of the stronger suites in the tree. The fixture (`:44-82`) drives
the real `core/Chords` layer on a fake ms clock and pins exact action
sequences including originating controller, sampled withholding, and
several exact timing boundaries (hold-to-quit 3999/4000, go-home
2999/3000 and 4499/4500, shared-Back tap 999/1000). It genuinely runs
in CI, sanitized: `host-tests.yml` → `tests/run.sh cxx` → the padd
Makefile wildcard builds it against the ASan/UBSan `libpadd.a`, with
trace goldens and `--check` alongside. Shared Android rules are
additionally held by `shared_cases_test.cpp` (Nano's `cases.json`) and
five `chords*.trace` goldens through the Router, so several gaps below
are gaps in this file's pinning rather than in total coverage; that is
noted where it applies.

The false confidence concentrates at the seams the fixture cannot
express: it sends exactly one edge per call on an ideal clock, so the
batched, late, multi-device and mid-hold-transition shapes production
actually feeds the layer are the shapes nothing pins. The harness also
diverts two action kinds out of the main assertion stream, so most
tests cannot see them at all.

## Medium-high

1. **Multi-edge batches are never tested — the main production
   shape.** `key()` always sends a one-element batch (`:55-61`); the
   only direct `.keys()` calls are single-edge too (`:539-542`). But
   Merger/Mirror batch all releases+presses from one report
   (`Merger.cpp:368-387`, `Mirror.cpp:163-182`), and `Chords::keys`
   has dedicated batch logic: tick first, all releases before
   presses, function presses before other presses, keep-set returned
   in device codes (`Chords.cpp:542-566`). Untested: function+R1 in
   one report (chord vs R1-to-game — the comment at `Chords.cpp:550`
   claims this works), Start+Select in one report, Back+other-key,
   release-of-R1+press-of-function, function-release+hotkey-press,
   and a multi-code keep-set. Shared cases and traces are also
   one-edge-at-a-time, so nothing covers this anywhere.

2. **Menu closing under a held function button chorded over the game
   (base bug, fixed at tip).** At base, `setMenuShown(false)`
   (`Chords.cpp:113-129`) left `armed_` set, so a hold begun under
   the menu made hotkeys run, Start/ButtonMap summon, and
   `triggerChord()` true after it closed. No base test closed the
   menu under a hold and then pressed a chord key
   (`TriggerChordFollowsTheFunctionButton:1264-1278` presses over
   the game first — the opposite order). Tip's `fnOverGame_` plus its
   4 new tests close the headline behaviour, including emergency
   retention at 9900/10000 and a second pad re-chording. Residual
   tip gaps: `fnStates`/`holdStates` unchecked in the new tests
   (clean-hold publication after the menu closes — the
   rescue-relevant bit — is unpinned), no `nextDeadlineNs` assert
   for the preserved emergency, Select-shader/disc/combo/Back under
   the leftover hold untested, and after `controllerGone(2)` no key
   press verifies keys actually reach the game.

## Medium

3. **Function/FunctionHold actions are invisible in most tests.**
   `take()` (`:68-76`) diverts them to `fnStates`/`holdStates`,
   asserted in only ~8 of 79 tests. A mutation emitting spurious,
   missing or duplicated `Function`/`FunctionHold` actions in the
   other ~70 scenarios (menu shown, Toolbox off, Back, combo,
   pad-gone) survives; interleaving with `actions` is discarded, so
   "hold ends before quit" vs after is unpinned. `fmt()` (`:23-41`)
   also drops the `Back`/`GoHome` controller and every unused field,
   and `holdStates` encodes both "began at 0" and "ended" as
   `"hold 0"` (`:72`).

4. **Withholding is checked for one code, sometimes.** `key()` returns
   only `keep.count(code)` (`:57-62`); extra codes spuriously added
   to the keep-set are never detected, and ~308 bare `key(...)` calls
   discard the return entirely — most releases and many presses have
   unchecked withholding. A mutation that withholds releases, or
   stops withholding a specific key, survives wherever unchecked.

5. **Mid-hold config changes are mostly unpinned.** The Router
   re-applies the whole config on any watched store change,
   potentially mid-hold (`Router.cpp:498-501`). Tested mid-hold:
   combo change (`:434-446`), `fnUsed` (`:780-793`), overlay
   (`:899-918`). Not tested: `hotkeysEnabled`/`quitHold`/`fnToSystem`
   toggled during a hold. Armed deadlines are not recomputed and
   `tick` doesn't re-check them (`Chords.cpp:414-418,618-626`):
   disabling Hold-to-Quit or Universal Hotkeys mid-hold still quits
   at 3 s; enabling them mid-hold leaves only the 10 s emergency.
   Whether that is intended is undocumented; either way it is
   unpinned. Remapping hotkey/disc/button-map buttons mid-chord is
   likewise untested (release re-evaluates against current config,
   `Chords.cpp:466-503`).

6. **`controllerGone`/`keysGone` partial-state resets.** Only
   function-held-alone (`:448-471`), code-family forgetting
   (`:575-592`) and function-state publication (`:762-767`) are
   tested. Untested branches (`Chords.cpp:568-610`): combo armed
   with one button on the gone pad (armed and its deadline stay —
   stale `nextDeadlineNs`, tick consumes it as a no-op); Quit Game
   Button held by the gone pad; Back/go-home via `keysGone`;
   gone keys while another pad's function button is still held
   (stale `fnController_` attribution for later Quit/Emergency/
   summon); clean-hold end publication on pad-gone (function-state
   is checked, hold-state isn't); `keysGone` with
   non-standard-family codes.

7. **Combo/Back state across menu and game transitions.**
   `setMenuShown` cancels hold/quit/combo-hold timers but not
   `combo_.armed`, `emergencyAt_` or `backEmergencyAt_`
   (`Chords.cpp:113-129`): combo armed, menu opens and closes with
   Start+Select still held, then a hotkey press — does it chord
   without a re-press? Back pressed with the menu shown, menu
   closes and reopens before 10 s — the emergency still dates from
   the original press, and `nextDeadlineNs` reports the stale
   deadline meanwhile. `forget()` on game start/end is tested only
   for the function chord and Back go-home (`:362-369,1061-1067`),
   not combo/quit-button/emergency/long-Back with the game
   restarting before the deadline. Keys pressed on the home and
   still held when a game starts are only partially asserted (e.g.
   `NoCleanHoldWhereTheRescueCannotUseIt:888-893` never checks
   `actions` for the release).

8. **Quit Game Button paths.** Only function+quit-button,
   release-before-1 s and the exact-1 s tick (`:266-276`). Untested:
   quit button via the combo (`Chords.cpp:306-313,281-285`);
   function (or combo) released while the quit button stays held —
   `tick` only checks the button is held, so quit still fires
   (`:627-630`); same code released on a different pad; re-press on
   another pad overwriting the recorded controller/code; release
   exactly at the 1 s deadline (keys() ticks first, so quit wins —
   unpinned).

9. **Timing edges: late, simultaneous, sub-ms.** Exact-boundary
   coverage is good where it exists, but there is no −1 ms check for
   combo-hold, function emergency or quit-button; no
   release-at-deadline ordering for Back/go-home/function-tap; the
   combo window is sampled at 150 ms (arms) vs 500 ms (doesn't), so
   a 200→300 ms window mutation survives here (shared cases may
   cover it); no late tick jumping past several deadlines at once
   (fixed firing order and `quitSent` interplay in one tick,
   `Chords.cpp:612-662` — tests always step through intermediate
   deadlines); no repeated-tick idempotence; and the fixture is
   whole-ms only while production `nowNs` is arbitrary, so sub-ms
   truncation (`Chords.cpp:297,364,484`) is unexercised.
   `nextDeadlineNs()` is sampled ~15 times; a mutation omitting the
   menu-shown emergency or quit-button timer survives because tests
   tick manually — but the daemon would never wake to fire them.

10. **Name/body and comment/body mismatches.**
    `TheComboNeedsBindingsAndHotkeys` (`:424-432`) never disables
    hotkeys — only `bindings=false` — so a mutation making the combo
    ignore `hotkeysEnabled` survives this file.
    `AChordEndsTheCleanHold`'s comment (`:821-823`) claims
    Select/shader ends the clean hold; the body tests only R1, a
    second function button, `fnUsed` and a pre-held key, so Select,
    Start, button-map, disc or Back failing to end it survive — and
    `actions` is unchecked in most segments, so whether the hotkey
    even fired is assumed. Size-only assertions (`:341,810,1007,
    1020,1024,1132,1136,1219`) and the count-only check at `:1051`
    verify cardinality, not identity, at exactly the "nothing else
    happens" points.

## Medium-low / low

11. **Self-referential oracles.** `kMs = Chords::kMs` (`:19`) scales
    both inputs and expected deadlines, so rescaling the ns constant
    passes everything. `kLongBackMs` is used in expectations
    (`:954,992`) and tick times move with it; only coarse bounds pin
    it (tap at 300 ms, quit present by 500), so 500→400 survives.
    `EXPECT_STREQ(kHotkeyComboKey, hkcombo::kProp)` (`:516-517`) pins
    only that two constants agree, not the literal key — contrast
    `:1251-1252`, which use literals.

12. **No count/skip guard.** The Makefile sums `N tests, M failed`
    but asserts no expected total per file (`Makefile:113-140`):
    deleting tests, renaming the file, or adding `GTEST_SKIP()` all
    pass with a smaller total (the gtest stand-in counts skipped as
    not-failed and its summary doesn't mention skips), and
    `GTEST_FILTER` is inherited rather than cleared, so a stray env
    filter could silently run 0 tests. The CMake path is weaker and
    unused by CI: `THIMSY_BUILD_TESTS` defaults OFF, and if enabled,
    sanitizers apply only to the test TU, not `padd_core`, so
    `Chords.cpp` itself is uninstrumented there (extension of the
    padd-main verdict on the CMake path).

13. **Release order, repeats, spurious edges.** Nearly every sequence
    releases the chord key before the function button. Untested:
    function released while the chord key is still held (does the
    game then see it? is its later release swallowed? re-press
    without function?), combo hotkey after one combo button is
    released, Back pressed before the function button. Duplicate
    presses (double `save_state`?), release without press, evdev
    repeat edges, and re-tick after quit/emergency/go-home while
    still held are all unmodelled — the fixture cannot express
    repeat edges at all.

14. **Multi-device attribution and precedence collisions.** A second
    function button is tested for function-state/clean-hold only;
    chord-key attribution after the first is released, function on
    one pad with Back on the built-in, duplicate combo buttons on
    two pads, and Select-shader under a code-family pad are not.
    Collisions are never configured: disc == a hotkey button (disc
    wins, `Chords.cpp:256-263`), quit == save (save wins, quit never
    arms), button-map == Start/Select/disc, button-map = NONE
    (disc NONE is tested), hotkey = Start/Select. Combo blockers are
    sampled with BTN_SOUTH only (`:393-406`; shared cases cover
    d-pad/BTN_C/Z), and only TL as the pre-held canceller.

15. **Config defaults and parsing edges.** Empty-store defaults are
    checked only for fnToSystem/gameWithoutStage/overlay/back/
    fallback (`:1224-1233`), not the hotkey buttons, enabled,
    quitHold, bindings or swap. Invalid boolean spellings, an
    invalid combo string, and NONE/bogus for save/quit/button-map
    are untested here. `overlayReaches` delimiters (`;`, tab,
    leading space, `None`, `nonexistent`) are unsampled
    (`:643-651`). `setControllerCodes(..., Standard)` — the common
    production call for standard external pads (`Router.cpp:319`) —
    is never called. Cross-list drift against Nano's `chordRows`
    defaults/bool spellings/stickClicks fallback is filed Nano-side
    (NanoButtonMap medium-low #12–14, NanoButtonMap_test high #1);
    the absence of a padd-side pin is the new angle, cited not
    re-raised.

## Checked / cleared

- Exact action sequences with controller attribution, including
  cross-pad chords (`:132-138`) and per-pad code families with the
  legacy Xbox Bluetooth pad and family forgotten on
  `controllerGone` (`:551-597`).
- Position-vs-swap semantics for button-map, disc and hotkeys
  (`:152-201`); disc off / hotkeys off / combo disc (`:185-229`).
- Store-key mapping field-by-field with distinct values
  (`:475-518`), Y-is-top/X-is-left and bogus/d-pad names mapping to
  none (`:520-549`).
- Menu-shown chords, Toolbox switch off (game and menu), no-overlay
  and no-stage games, shader hidden/shown/off, function-state and
  clean-hold publication including late-overlay restart
  (`:599-932`).
- Back and shared-Back tap/long-press/go-home/emergency matrices,
  including menu-opening and game-ending under the hold
  (`:944-1222`).
- Trigger-chord gate matrix: menu, no game, hotkeys off, Toolbox
  off, combo armed/one-released/re-pressed, bindings gating the
  combo but not the function button (`:1264-1344`).
- CI wiring is real and sanitized (above); no skip/DISABLED exists
  in the file at base. Chords emits hotkey names only — profile
  parsing is HotkeyRouter's, correctly out of scope here.
- Already filed, cited not re-raised: chord timing is
  processing-time not event-time in the daemon (main adversarial
  §2 / padd-main low #14 — this file's ideal fake clock enshrines
  the semantics and structurally cannot catch it); hotkey profiles
  read blocking/unbounded on the event loop (padd-main high #2);
  HotkeyRouter latching and Button Actions pre-empting chords (main
  adversarial §2 — downstream of the emitted names asserted here);
  no test links the daemon TU and the CMake path is unbuilt in CI
  (padd-main verdict).

## Refactors, in leverage order

1. A batch-capable fixture (`keys()` with several edges, full
   keep-set assertion) and batch cases for the orderings in
   finding 1 — the production shape.
2. Assert the whole action stream in one list (Function/FunctionHold
   inline, all fields) so no kind is invisible by default.
3. Mid-hold transition cases: config toggles, menu/game flips with
   combo/Back/emergency armed, partial `controllerGone`/`keysGone`
   — and document whether mid-hold deadline behaviour is intended.
4. Deadline assertions for every timer (the daemon's wake source),
   plus late-tick and release-at-deadline ordering cases.
5. Per-file test-count/skip floor in the Makefile summary check and
   clear `GTEST_FILTER`; instrument `padd_core` in the CMake path
   or drop it.

## Gaps

Static review only: no code executed, no mutation run (surviving
mutations are by reading), no device run. Shared-cases/trace coverage
was checked by subject, not line-by-line, so a gap claimed here may
be pinned there beyond the cases noted. Dedupe is by prior report
text.
