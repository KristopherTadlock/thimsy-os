# Adversarial review: `tests/unit/test_dual_focus.py`

Date: 2026-12-22 · Review #472 · Review only, no fixes
Reviewed at queue base `373eaef6` (373 lines, blob `4b367db43`,
verified on the laptop review branch at `af0e78cdd`, clean tree).
At linux-next tip `37b9da6ac` the file differs by exactly one line
(blob `10d021ff0`): the pinned `bmapOpenForChord` call gains its
`fd` argument (`:96`). Every finding below stands at tip.
Evidence: full read of the file (26 tests, 3 classes), its helper
`test_dual_screen.Sections`/`function()`/`left()`, the decision in
`nano/NanoOverlayPause.h` (`raiseTreatment`, `dualTouchOnlyKind`,
`isPadEvent`), the host cases in `NanoOverlayPause_test.cpp`
(`DualFocus.*`, `SecondPad.*`), and the subject wiring in
`nano/NanoMenuOverlay.cpp`, `NanoMenuInput.cpp`,
`NanoDisplayTarget.cpp`, `gammaos-nano.rc`, `rescue/nano_rescue.cpp`,
plus the patch-hunk copy of `NanoImeService.java`. Static review
only: no suite run and no mutation probes were executed for this
file, so every "stays green" below is a substring/slice argument
checked against the assertion text, not a run. Deduped against
PR #160: the `test_dual_screen.py` review (`left()` is patch-hunk
new side only, so "gone" is checked only inside hunks;
`function()` is first-match and brace-naive; no count floor — all
inherited here, cited not re-filed), the `NanoOverlayPause.h` and
`NanoOverlayPause_test.cpp` reviews (decision-body and
`raiseTakesMouse` coverage), the `test_dualcrash.py` review
(touch-only menu waiting out a screen swap, swap constants), the
DualScreen module / `dual_screen_test.cpp` / SecondScreenSeam /
secondscreen-test reviews (framework dual-screen behaviour), and
the NanoMenuOverlay, NanoMenuPrompt, gammaos-nano.rc and
nano_rescue reviews. No prior PR #160 report covers
`test_dual_focus.py` itself (absence-checked on the review branch).

## Verdict

The split of labour is right: the decision table itself is run on
the host over every raise kind × focus, and this file pins the
wiring a host build cannot run — both raise paths asking
`raiseTreatment`, the pad gate's exact text and neighbour, the IME
hand-off, the touch holds and their recovery clears, and the
ctlfocus absences. Several pins are genuinely exact (the input
gate string, `SWITCH_CHECK_MS = 500`, the two `ime_away` re-reads
counted, a handful of `assertLess` orderings).

The weakness is the usual one for this suite family, but with
sharper instances than most: assertions are presence of substrings
in a function, a file's patch hunks, or an index slice, so
polarity, guards, reachability and fall-through are mostly
invisible. In the IME half that is not theoretical — deleting the
`return` that keeps Nano from being asked, or removing one `!`
from the second-screen decision, leaves every assertion green.
And the condition sets pinned for `dualGameOnMain` /
`overlayTouchOnlyReconcile` have fallen behind the subject: the
monitor/mouse/created-size/clock conditions and the 1500 ms bound
that now decide R1 are not in the file at all.

## Medium-high

1. **The IME hand-off pins the words, not the control flow.**
   `test_a_field_on_the_second_screen_goes_to_the_system_keyboard`
   (`:146-161`) slices the route as
   `ime[ime.index("if (fieldOnSecondScreen(info)) {"):ime.index("mInfo = info;")]`
   and asserts `switchAway();`, the `ime_away` set, and no
   `osk_req` *inside that slice*. The subject's route ends with
   `return;` before `mInfo = info;` and the `osk_req` write below
   it — deleting that `return` (Nano is then asked for its 1-px
   keyboard under Brave's address bar, the exact build-49 failure
   the next test recounts) changes nothing the slice asserts.
   Likewise `switchAway();` under a false guard, or after the
   property set, stays green. The decision slice has the same
   shape: it asserts the substrings `"dual".equals(mode)`,
   `"dual".equals(arranged)`, `displayId != Display.DEFAULT_DISPLAY`
   and `fieldPkg.equals(panelApp)` occur between
   `secondScreenField(` and `switchAway()`. The subject is
   `if (!"dual".equals(mode) || !"dual".equals(arranged)) return false;`
   — removing either `!` keeps the asserted substring and inverts
   the gate; negating `fieldPkg.equals(panelApp)`, joining the
   conditions with `&&`, or moving a condition into a dead branch
   or a comment also stays green. `fieldOnSecondScreen`'s own
   argument wiring (which mode/arranged/display/pkg values it
   passes) is not pinned at all. This is the only pin for the
   route: `test_ime_choice.py` explicitly leaves the fallback to
   this file.

2. **Presence and order, never the guard: the raise, hide and
   input paths.** Concrete mutations that keep every assertion in
   the named test green, by substring inspection:
   - `overlayShow` (`:47-63`): `overlayGameHold(kReasonMenu, true)`
     dedented out of `if (treat.freeze && raiseHolds(...))` — the
     game freezes under a touch-only menu (R2 broken); a later
     unconditional `mDualTouchOnly = true;` or a second
     `drop_input` write in another spelling after the pinned
     ternary; an early return between the decision and the writes.
     The `secondPad` argument is pinned as a variable name at both
     call sites (`:49`, `:72`), but its computation
     (`secondPadMenu()`: `secondIsMonitor()`,
     `monitorMenuPlace() == SecondPad`, `dualGameBehind()`) and
     `mSecondPadRaise` appear nowhere in the file, so an inverted
     or stuck-true `secondPad` — which unfreezes single-screen
     menus via `raiseTreatment` — is invisible here.
   - `promptToSecond` (`:263-277`): the monitor exclusion
     `if (!nanoroles::promptOnSecond(secondIsMonitor(), true)) return false;`
     and the `!mOverlayMode || !mDualPanel` guard are unpinned;
     deleting either sends pop-ups to a monitor that cannot answer
     them by touch, green. The empty-package-before-fg-compare
     order is likewise unpinned.
   - `overlayHide` (`:119-124`): the fence guard and flag clear
     are pinned, their order against the `drop_input` restore is
     not; moving the fence after the restore (the Back-bleed bug
     the fence exists for) stays green, as does dropping
     `mSecondPadRaise = false;`.
   - Input gate (`:130-138`): the gate text and its touchscreen
     comment neighbour are exact, but the claimed position after
     the Anbernic/Start+Select chords is asserted only by
     `pairMarkUsed(-1);` occurring *anywhere* in the file. Moving
     the gate above the chord/pair handling — eating the Start of
     Anbernic+Start, since `BTN_START` is a pad event — keeps the
     gate, the comment adjacency and the pair substring all green.
   - The take-pad-back in `panelAppTick` (`:126-128`) is pinned by
     a two-line substring of its guard; dropping the
     `(!mOverlayMode || mOverlayShown) &&` conjunct, or the
     `property_set(..., "1")` body changing value, is invisible.

## Medium

3. **The pinned condition sets lag the subject.**
   `test_touch_only_needs_the_second_screen_to_show_the_menu`
   (`:78-105`) asserts eight condition substrings in the
   *concatenation* of `dualGameOnMain()` and `dualGameBehind()`,
   so a condition can move to the wrong function, a dead branch or
   a comment. Worse, conditions the subject now has are absent
   from the file: `mSecondaryCreatedSize.empty()`,
   `mPspClockStandalone`, `!mOverlayMode`, the empty-paused-package
   arm, and the whole monitor branch (`secondIsMonitor()`,
   `monitorMenuPlace() == SecondTouchOnly`, the touch-input
   property being panel-only). `overlayTouchOnlyReconcile` is
   pinned by six substrings (`:107-117`); the 1500 ms
   no-UI-on-panel bound, `mSecondaryCreatedSize`, mouse-unplug
   (`pointerPresent()` vs `mTouchInputOff`), the
   `mPromptToSecond = false;` reset, and the
   `menuOnMonitor`/`mSecondPadRaise` hand-off are unpinned —
   deleting the bound (pad taken back instantly on a slow panel,
   or never) stays green. The swap-wait itself is covered by
   `test_dualcrash.py` (cited, not re-filed); the rest is not
   covered anywhere found.

4. **"Every recovery lets go of the touch holds" does not cover
   the mouse hold, and one recovery does not let go of it.**
   `mouse_hold` appears nowhere in this file: `panelTouchSync`'s
   mouse-hold write, its `raiseTakesMouse(mRaiseKind)` gate (zero
   coverage anywhere, per the NanoOverlayPause_test review — this
   file is a sibling instance, not a new filing), and the
   `setprop sys.gammaos.nano.mouse_hold 0` clears are all
   unpinned. The rc test (`:225-247`, `:295-303`) checks only the
   two `=stopped` blocks; the `gammaos-nano-overlay=restarting`
   block that clears all three holds for a crashed overlay can be
   deleted green. And the subject itself: rescue's
   `setDropInput(false)` clears `touch_hold`/`touch_only` but not
   `mouse_hold`, so a wedged overlay rescued without a restart
   leaves the dispatcher dropping mouse events — the test name
   claims every recovery, the assertions codify the two holds
   rescue happens to clear. The hold *values* are likewise
   unpinned: `hold = secondDisp` under the pinned condition,
   `touchOnly`'s computation, and the swap-pending hold retention
   (`touchOnlySecondPending()`) can each change green.

5. **Absences are scoped to named files' patch hunks, and the
   raise-path census is two paths.** Inherited from `left()`
   (test_dual_screen review), but the specific claims here are
   broad: no Controller Focus row/setting is checked in four named
   files plus `NanoScreenChoice.h` (`:350-359`) — the row moving
   to another menu/settings TU, or outside the hunks of the named
   four, is invisible; `mPanelRaisePending` in three files,
   `mBmapOverTouchOnly` in three, `dockNotice` in two functions,
   `mNanoBackDisplayId`/`mNanoChordDisplayId` and
   `controllerDisplay` in one file each. The monitor-plug-in test
   (`:279-287`) slices between two comment anchors, so a second
   raise copy outside the slice stays green. And "every raise
   path asks the decision" (docstring) is pinned for
   `overlayShow` and `overlayMenuRaised` only: the other direct
   `drop_input` writes in the same TU (Back-hold go-home,
   launch-failed, reconcile, panelAppTick) are neither censused
   nor asserted touch-only-aware, so a new unconditional
   `drop_input=1` on a path reachable under a touch-only menu
   breaks R1/R2 with the suite green. `assertNotIn` count is 31;
   none of them enumerates writers.

## Low

- Argument identity truncates at the asserted prefix in the
  framework pins: `keepsTaskOnItsScreen(taskRoot.getDisplayId(),`
  and `fallbackLaunchDisplay(stockDisplayId, appCaller)` (`:289-293`)
  — swapping the remaining arguments stays green; the USB pop-up
  body slice (`:305-312`) pins the uid check's text but not that
  the mismatch branch refuses, nor that `app_pkg` is not
  overwritten later in the body. The render pin
  `oskOnSecondary = mPs3Xmb && !setupBlankDual && !mDualPanel &&`
  (`:140-144`) leaves the rest of the expression free.
- `dualTouchOnlyKind` absence is checked for ButtonMap/Keyboard/
  Prompt only (`:40-45`); Toast/ControlCenter/Clock joining the
  touch-only set is caught by the host `DualFocus` cases, not
  here — fine while that gate runs, worth one line to make this
  file self-contained. The header-declaration test (`:214-218`)
  is a checklist; initialisers and the `mSecondPadRaise`/
  `mTouchOnlySinceMs` declarations are absent from it.
- `import re` (`:13`) is unused. No count floor (26 tests;
  deleting a whole test is green — inherited, cited above).

## Checked / cleared

The decision table is not this file's burden and is well covered:
host `DualFocus.*` runs every raise kind × focus for single
screen, touch-only kinds, pad-keeping kinds, pop-up provenance
and no-game, and `isPadEvent` is table-tested including BTN_MODE,
Back, Power, touch and mouse exclusions. Within this file, the
exact pins that do bite: the input gate's full text and comment
adjacency, `SWITCH_CHECK_MS = 500`, enabled-list-before-all-list
order, `ime_away` re-read count == 2 with
`selectImeNow` before the last `selectDefaultIme`, surfaces-made
before the decision in `overlayShow`, `mPromptToSecond` assigned
before `mPromptRaise`, Button Map row order in
`bmapOpenFromQuickMenu`, `uiOnPanel`'s touch-only rule before the
over-game rule, and the rc stopped-block slices. The
`raiseTreatment` call-site argument lists (including
`!mPromptToSecond` vs literal `true`) are exact.

## Refactors, in leverage order

1. Pin control flow in the IME route and decision: assert the
   `return;` in the route slice (and no `osk_req` after it in the
   enclosing function), assert the decision's negations and
   joiners as whole lines, and pin `fieldOnSecondScreen`'s
   argument wiring. Better, run `secondScreenField` on the host
   like the other pure decisions and keep only the wiring here.
2. Assert guards, not just calls: whole-line pins for the freeze
   hold's enclosing `if`, `promptToSecond`'s monitor/mode guards,
   hide's fence-before-restore order, the input gate's position
   relative to the chord handling (index order, not presence),
   and `secondPadMenu()`/`mSecondPadRaise` at both raise sites.
3. Bring the condition sets up to the subject: created-size,
   PSP-clock, monitor place, pointer presence, the 1500 ms bound
   by value, `mPromptToSecond` reset and the menu-on-monitor
   hand-off; assert each condition in its own function, not a
   concatenation.
4. Census the holds and their recoveries: `mouse_hold` write and
   clears (rc stopped *and* restarting, rescue), hold/touchOnly
   value computations, swap-pending retention; fix or explicitly
   except rescue's missing `mouse_hold` clear.
5. Census writers: enumerate `drop_input`/`mDualTouchOnly`
   writes in the overlay TU and assert each is decision-asked or
   touch-only-guarded, so "every raise path" is a checked census
   rather than two pinned paths; widen the ctlfocus absence to
   the menu/settings TUs that could host the row.
6. Small: full argument lists for the TLPM/USB/render pins,
   Toast/ControlCenter/Clock in the kind absence, drop the
   unused `re` import, add a test-count floor.

## Gaps

Static review only — no suite run, no mutation probes executed,
no device, framework or IME service run; "stays green" claims are
substring/slice arguments against the assertion text. Framework
and IME subjects were read as patch hunks (their only form in
this tree); Nano subjects as the `nano/` tree copies, with
patch/tree sync left to the nano-tree tests. Whether the rescue
`mouse_hold` gap is reachable without an overlay restart (which
clears it via rc) was not traced through every rescue path.
Dedupe by prior report text.
