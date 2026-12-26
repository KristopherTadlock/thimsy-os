# Adversarial review: `nano/test/buttonmap/NanoButtonMapLayout_test.cpp`

Reviewed at queue base `373eaef6` (1,286 lines, 28 tests). Byte-identical
at current linux-next `975da983` and on PR #164 (`af0ddc04`, which does
not touch it or its subjects). Review only — no fixes.

Dedupe: the `NanoButtonMapArt.cpp` review already filed the Soong-only /
red-if-run wiring, the tautological `rowsPlaced`/`hotkeysPlaced`
counters, `scenes()` silently dropping rejected scenes, the
`checked >= 1400` floor, lossy `dump()` determinism, `render()` called
once with only its bool checked, the Python callout-model drift, and
non-production fonts/art. The `NanoButtonMap_test.cpp` review filed the
same wiring from the other side. Below is new or materially extended;
filed items are cited, not re-counted.

Run evidence: built the Android.bp closure by hand in `/tmp` from a
`git archive 373eaef6` extract (compat shims, repo gtest stand-in,
system FreeType, Flutter's Roboto-Regular + system Noto Sans Hebrew —
not AOSP's recovery fonts, so pixel-adjacent results carry that caveat):
**28 tests, 26 passed, 2 failed**. `ButtonsByPositionThroughThePadModel`
fails at `:485` exactly as TODO.md documents (expects Back=East with
ABXY Swap on; `padModel` sets `swapped = gp.running && !gp.swap`,
`NanoButtonMap.cpp:406`, so Back stays South). `CalloutsReadable` also
fails, with three problems not in `kCalloutExceptions` and not recorded
in TODO.md: `switch 1280x720 labelled` and `switch 1920x1080 labelled`
(leaders of `btn-zr` and `btn-r` cross) and `wii_classic 720x720
labelled` (leader of `btn-plus` runs over `btn-l`). Either these are
real regressions the red suite has been hiding, or the callout rules are
font-metric-sensitive enough that a Roboto build change flips them —
both readings mean the suite currently provides no green baseline
(extension of the filed red-if-run finding). With
`NANO_CALLOUTS_ALL=1` the same run passes (finding 2).

Wiring, extended: the exclusion from host CI is structural, not just
unlisted — `nano/CMakeLists.txt` and `nano/test/host/Makefile` build
unit programs only from `unit-closure.txt` with a hardcoded
`test/unit/${p}.cpp` path, so even a closure line cannot build this
file (it lives in `test/buttonmap/`); `NanoButtonMapArt.cpp`/
`NanoButtonMapNav.cpp` are `[core]` but not `[test-unit]`, so no host
program links them except `nano-headless`. The only callout coverage
in CI is the Python model over a 22-of-52 "readable" subset. The ABXY
failure is also not an open either/or internally:
`NanoButtonMap_test.cpp:94-115` (CI-run) pins evdev-code invariance
across off/on/swap ("Nano reads them by print in every state"), so
"fixing" `padModel` to satisfy this test would break the CI suite;
the common state `running=true, swap=false` is never checked here.
Scene count overstates distinct coverage: `ps2_page2.json` differs
from `ps2_hotkeys.json` only by `"page": 2`, which `sceneFromJson`
ignores (only the golden tool honors it), and `snes_dsi`/`snes_minima`
differ only by palette — 27 distinct layouts, not 30, and page-2
scroll state is never layout-tested.

## Verdict

The strongest layout-invariant suite in the tree on paper — 30 golden
scenes × 12 sizes, 52 drawings × 4 variants × 7 sizes of callout rules,
exact Nav timing/geometry pins — but it cannot fail a PR (Soong-only,
filed), is red for at least one documented and possibly three
undocumented reasons, and its assertions systematically check
containment/counts rather than identity: content can be dropped,
duplicated, transposed or exiled to the strip while every rule passes.
The production Nav entry points the caller actually uses (`apply`,
`tapped`, `touchCancel`) are never called.

## High

1. **Identity is never checked; content can vanish or duplicate
   green** (extension of the filed counter tautology). Even if
   `rowsPlaced`/`hotkeysPlaced` were honest, they are counts
   (`:217-218,621,675,736,846`): drop one row, duplicate another, and
   every size passes. Nowhere is the multiset of row console/keys/label
   texts, hotkey texts, header/footer/section titles, or chip anchor
   ids compared to the scene. `CalloutsReadable` never asserts
   `labelled + stripRows == rows`, so a chip dropped entirely by
   `fitChips` (neither placed nor stripped,
   `NanoButtonMapArt.cpp:939-940`) produces no "problem";
   `N3dsCallouts:1189` inspects only chips still on the drawing item,
   so a chip exiled to the strip is invisible there too (`stripRows`
   unasserted in that test; the labelled variant is `-1`/uncounted at
   `:1048-1051`). `StickLabelThatFitsIsWhole` collects chip texts into
   a `std::set` (`:1261-1265`), deduplicating away missing/duplicate
   chips. `calloutProblems` (`:1001-1003`) assumes
   `anchors`/`lines` parallel to `chips` and `dr.find()` non-null — a
   production break crashes the test instead of failing it — and
   duplicate-anchor chips are exempt from the crossing check
   (`an[i] != an[j]`, `:1008`). Grid reading order (column- vs
   row-major, `addGrid`) and `Layout::nav()`'s model mapping
   (`slop`/`swipeMin` formulas, itemY/H identity,
   `NanoButtonMapArt.cpp:385-396`) are likewise never identity-checked:
   a transposed grid or wrong swipe threshold passes everything, and
   swipe/drag on a real layout is never tested (the synthetic model
   `:344-354` sets its own slop/swipeMin).

2. **`NANO_CALLOUTS_ALL` turns failures into prints** (`:1123-1127`).
   With that env var set, every callout problem is `printf`'d and the
   test passes — verified in the run above (3 problems, OK). A leaked
   env var in a test environment silently disables the entire callout
   suite; nothing asserts the variable is unset. Same shape, smaller:
   `NANO_CALLOUTS_SCALE` prints are harmless, but the tuning escape
   hatch needs a guard (e.g. fail if set under `atest`, or require a
   second explicit opt-in).

3. **Masking assertions let Nav lie.** `:311`
   `EXPECT_FALSE(nav.nextSection() && nav.nextSection())` with the
   conditional `:310`: if the first `nextSection()` wrongly returns
   false and the second moves, the test passes; `nav.section()` is
   never checked after moving. `:382`
   `EXPECT_FALSE(small.nextSection() && small.scroll() > 0)` allows
   `nextSection()` to return true without moving — a return-value lie
   the caller acts on (`apply()` result drives `dirty`,
   `NanoMenuButtonMap.cpp:1225,1418`). `:435`
   `ASSERT_TRUE(nav.flinging() || nav.scroll() == nav.maxScroll())`:
   the finger-stops-a-fling scenario passes without a fling ever
   starting. `:851` `EXPECT_TRUE(labelledChip || L.labelled == 0)`:
   `ChipsWithLabels` passes at any size where no chip is labelled on
   the drawing — precisely the regression cases 23/24 claim to guard.

4. **The two largest drawings have zero callout coverage.**
   `CalloutsReadable:1114` skips `dr.dynamicLabels` — `keyboard`
   (72 anchors) and `keyboard_mouse` (76 anchors), the largest
   drawings in the catalog; no golden scene uses them either. Their
   layout (39–41 north-side + 33–34 south-side chips, the exact shape
   the filed `fitChips` 64-round cap finding worries about) is
   exercised nowhere in this file. The skip is silent: nothing counts
   or names the skipped drawings, and the `checked >= 1400` floor
   (52 × 28 = 1456 actual) also lets one whole fixed drawing vanish
   from the catalog green.

5. **Production Nav entry points never called.** `Nav::apply` (the
   caller's actual dispatch, `NanoMenuButtonMap.cpp:1225,1418`; a
   line/page/section swap inside `apply`, `NanoButtonMapNav.cpp:166-176`,
   passes — only swipe exercises two of six actions), `Nav::tapped`
   (edit-mode row selection, `NanoMenuButtonMap.cpp:1365`;
   inside/outside/stopped-fling/multi/drag coordinates and the
   `mTapped` reset unasserted), `Nav::touchCancel`
   (`NanoMenuButtonMap.cpp:801,1347`; cancel mid-drag/mid-fling/multi
   untested), `Nav::topItem`, `Nav::canUp` (`canDown` once, at the
   end, `:283`). `setModel`'s documented "keeps the position, clamped"
   (`NanoButtonMapNav.h:61`) is never tested — every `Nav` is fresh, so
   resize/rotate/table-toggle re-clamping is uncovered.

6. **Silent-shrink floors, extended.** Beyond the filed
   `scenes()`/`AssetsPresent >= 10` (of 30): if the parser dropped
   `hotkeys` from every scene, `SectionsWithTheDpad` (`:300-317`)
   `continue`s past all of them and passes with zero assertions; if it
   dropped `drawing`, `RulesAtEverySize`/`PagingAtEverySize` happily
   lay out tables. `labelledScene()` (`:683-693`) doesn't assert
   `wii_nunchuk` was found (unlike `LongArcadeLabels:604`):
   `ConfirmBox`/`ChipsWithLabels` on an empty base pass vacuously and
   `EditModeHighlightAndDefault:767` indexes `rows[2]` out of bounds.
   `TapOutside…:322` uses `scenes().front()` (alphabetically
   `arcade.json` today) with no identity assert, UB if empty. No
   exact-set check of scene names or drawing ids anywhere.

## Medium

7. **Paging is self-referential.** `PagingAtEverySize` derives `pages`
   from `nav.pageCount()` and asserts steps == pages−1 (`:264,281`);
   `EXPECT_EQ(nav.maxScroll(), nav.scroll())` (`:294`) compares the
   implementation to itself. Only one synthetic geometry pins absolute
   values (uniform 30px items). Untested: non-uniform heights/gaps,
   zero-height items, empty model, `viewH==0`, invalid/duplicate
   section indices, `page()`/`section()` mid-scroll, `lineDown` step
   identity (`:295` only `lines <= items` — jumping to the end in one
   "line" passes), `pageUp`/`lineUp` intermediate positions (count +
   final 0 only), key movement from a fractional drag/fling position.

8. **Overlap/containment holes in `RulesAtEverySize`.** Chip texts are
   excluded from overlap boxes (`:197`) and never checked inside their
   own chip rect; fixed texts never checked against body items;
   `drawBox` checked only in x (`:185-188`, no y/height/aspect/
   `drawScale>0`); leader endpoints get ±1px slack and `segHits`
   samples 32 inset points (`:118-125`), missing corner clips;
   leader crossing/over-control only in synthetic callout scenes, not
   golden scenes. Non-centred branch (`:166-170`) never asserts
   `!L.centred` or panel x/y; centred branch has no size lower bound.
   Font monotonicity (`:212`) is conditional and covers only `bodyPx`.
   `contentH`, `sections` validity, item `section`, `pageBox`, and
   footer page-hint inclusion (`NanoButtonMapArt.cpp:1233`) are never
   asserted — the hint could appear on one page or vanish on many.
   Determinism `dump()` omits leaders/anchors/`lit`/`selected`/
   `drawBox`/role/px/sections/`stripRows`/`rowItem`/confirm (filed);
   nondeterminism there is invisible.

9. **Stale-exception blindness.** `kGrazes` (`:965-980`) and
   `kCalloutExceptions` (`:1057-1090`) are never checked for still
   occurring; exceptions rot into permanent blind spots. The `0x0`
   "monitor" exception (`:1093`) applies to every non-720×720 size
   including 640×480 and 1024×768, broader than its comment.
   `N3dsCallouts` order check runs only unlabelled (`:1191` break)
   with a 20-unit tolerance. Strip is unchecked in 988 of 1,456
   combos (`stripAllowed` returns -1 for labelled at every size and
   not-mapped/hotkeys at non-Cube sizes), the labelled variant halves
   the leader-over threshold for all controls, and `chipKeys`
   (`:893-905`) maps only 23 anchor ids — 210 of 480 callout rows fall
   back to the anchor's own name as its "keys", so chip widths for
   ~44% of controls don't resemble production labels. Allowances are
   layered (graze + exception for the same pair, four cases) and
   scoped by neither size nor variant (grazes) — indicative
   instrumentation with substituted font widths showed several
   exceptions/grazes never firing. Callout scene construction narrows
   production inputs: `calloutScene` (`:919-943`) folds `dpad-dir`
   anchors, never produces colon anchors (`stick-l:up`), unknown
   anchors (strip path), duplicate anchors, or empty-anchor rows;
   callout sizes (`:1043`) include no portrait size (portrait
   drawing-height branch gets no callout coverage for any drawing);
   RTL callouts never laid out (RTL checked only for table column
   order and confirm No/Yes).

10. **`sceneFor`/`navConfigFor` mostly unasserted.**
    `sceneFor` (`NanoButtonMapArt.cpp:94-153` vs `:531-593,644-677`):
    `kDefaults` badge, `kUnknown`, browser+kConfig notes on empty
    badge, `padName` subtitle join, title/drawing/hotkeys identity,
    footer construction (back/toggle/edit conditions, toggle
    suppressed without drawing, `labelsEditable` gating), `pageHint`,
    `labelsWhyNot` conditions — none checked. Row identity
    (anchor/console/`rowKeys`/offPad, label precedence, `labelUser`,
    `labelDefault`, `control`, `aliases`, `labelTranslatable`) is
    unasserted; the "motion" case (`:574-584`) presets `dim`/`keys` in
    the input, proving only copying. `navConfigFor` ok/edit
    (`NanoButtonMapNav.cpp:300-303`) never asserted — an ok/edit swap
    is invisible here yet drives edit mode; also swapped toggle,
    missing ev-keys → `kCount`, duplicate `physFor` first-wins.
    `NavInput` gaps: `DUp`/`DLeft` as buttons, unmapped buttons,
    back/toggle colliding with D-pad/L1/R1 precedence, second-direction
    press/release ordering, button↔stick hold interplay, repeat on
    page/section holds, close/toggle not arming repeat, custom
    repeat/deadzone/release values, exact 0.5/0.35 boundaries, diagonal
    tie, NaN/>1 stick values.

11. **Touch branches thin.** Tap boundary semantics (exclusive
    right/bottom), sub-slop move then release, long-press duration
    (ignored by production, unpinned), anisotropic/zero/negative
    `setTouchSpace`, scaled drag/swipe (only tap is scaled), axis-lock
    diagonals/tie, drag starting outside panel, bottom clamp on drag
    (only top), swipe at last section (action returned even if no
    move), exact `swipeMin`, RTL swipe direction, multi-finger
    mid-drag/mid-fling, same-ms/backwards-time velocity branches,
    downward fling to exactly 0, stale-finger vs low-velocity
    isolation, velocity threshold, `tick` dt clamp/backwards/
    while-down, exact friction distance (only monotone decay — any
    decay passes).

12. **No negative/variant layout tests.** No `w/h<=0`, missing/corrupt
    font, unknown drawing/null catalog (table fallback), empty rows
    (hint/badge fallback item), hotkeys-only, empty/long footer/title.
    `fontScale` probed only via `bodyPxFor(640,480,0.5f)` (`:146`),
    which hits the 14px floor and passes for any scale ≤0.875; scene
    `fontScale>1`, shrink-loop/`chipPx` interaction, unclamped
    `fontScale` from `sceneFromJson` untested. `render` once, pixels
    never inspected (filed): scroll offset, `moving` cut-vs-whole,
    page indicator, arrows, selected bar, `lit`, greyed alpha,
    `confirmYes` highlight (never set in any test), palette values —
    no assertion in this file.

13. **Labels/edit/confirm/translate specifics.** `ThreeColumnTable`
    checks row 0 order + row 3 dash only; `rowItem` only `>=0` (all
    rows could point at one item); header identity and keys-column
    position unasserted. Edit: `selRow` out of range/−1, editing with
    no labels, selected row with `labelUser=false` or
    default==label, `defaultFormat` without/with two `%s` untested;
    `:786` absence check is near-vacuous (row neither selected nor
    user-labelled). `ConfirmBox`: `confirmTexts.size()>=3` with no
    text identity/order or No/Yes text-in-box, long `confirmText`
    wrapping, confirm without editing. `chipLabel`: 4-byte codepoints,
    invalid UTF-8, exactly-14/15, `chars=0` untested.
    `ChipTextSizeAndLabelFit:1238` compares whole-chip byte length to
    a `chipLabel` self-oracle. `translateScene` covers label rules +
    subtitle, not title/badge/hint/headers/notes/console+keys/hotkeys/
    footer splitting/`defaultFormat`/confirm translation.
    `sceneFromJson` asserted only for notes filtering (`:661-662`);
    palette/fontScale/rtl/editing/selRow/confirm/colors/row fields and
    malformed/oversize rejection unasserted here.

## Checked and cleared

- Exact pins that do exist are genuinely exact: `PanelTargets`
  geometry, `FontSizeFormula`, synthetic Nav page/scroll arithmetic,
  drag/fling/swipe/multi-finger sequences, repeat/stick timing
  boundaries (349/350/440, deadzone/release hysteresis), chip-label
  clipping incl. 3-byte Japanese, translate label rules, arcade
  long-label and header-notes layout at all 12 sizes.
- `CalloutRulesCatchALineThroughAButton` tests the checker itself
  (outer-half graze, chipless control, keypad one-key allowance) — the
  right instinct, just not extended to exception staleness.
- Callout coverage breadth: 52 fixed drawings × 4 variants × 7 sizes
  with per-exception reasons; keys-only scene has no exceptions.
- Assets are real (catalog, scenes, pad fixture, fonts) rather than
  hand-copied oracles, and layout is run twice for determinism
  (within `dump()`'s limits).

## Refactors, in leverage order

1. **Green, CI-run baseline**: resolve the ABXY-swap expectation on
   device, disposition the three unexcepted callout problems (fix or
   except with reasons), wire the suite into a harness CI actually
   runs, guard `NANO_CALLOUTS_ALL`, exact scene/drawing identity sets
   instead of floors. Kills findings 2, 4 (partially), 6 and the
   filed red-if-run.
2. **Identity assertions**: row/hotkey/chip-anchor multisets vs scene,
   `labelled + stripRows == rows`, grid order, `Layout::nav()` model
   identity, exception-staleness check (every graze/exception still
   occurs). Kills 1, 9.
3. **Drive production entry points**: `apply`/`tapped`/`touchCancel`/
   `setModel` re-clamp, `navConfigFor` ok/edit, `sceneFor` footer/
   badge/row identity. Kills 5, 10.
4. **Unmask and pin absolutes**: replace `a && b` masking asserts,
   absolute page/scroll values on non-uniform models, portrait/RTL/
   dynamic-label callout scenes. Kills 3, 7, 4.

## Gaps

Static review plus one host build/run as above; no AOSP/Soong run, no
device run, Roboto build differs from AOSP recovery fonts (the three
callout failures need re-checking with the Soong fonts before being
called regressions), no mutation runs (escapes are by reading), dedupe
by prior report text.
