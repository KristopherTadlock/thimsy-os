# Adversarial review: `nano/NanoButtonMapNav.cpp`

Date: 2026-12-22 · Review #479 · Review only, no fixes
Reviewed at queue base `373eaef6` (368 lines, blob `f095e600f`).
At current linux-next tip `0d1b6b608` the file is byte-identical
(empty diff), so every finding stands at tip. No existing report
or commit for this file on the review branch and no Review #479
comment on PR #160 (absence-checked; review head was `d9af253d9`,
clean tree; the one prior `NanoButtonMapNav` mention on PR #160 is
the `NanoMenuButtonMap.cpp` review, issuecomment-7982439411).

Evidence: full read of the file and `NanoButtonMapNav.h`, the
model producer (`bmart::Layout::nav()` in `NanoButtonMapArt.cpp`),
the caller (`NanoMenuButtonMap.cpp`: key/hat/stick/touch/tick
paths, view toggle, relayout), `PadModel`/`padModel` remap logic
in `NanoButtonMap.cpp`, the gesture original (`NanoTouch.cpp`),
and `ButtonMapNav*`/`ButtonMapNavInput*` in
`nano/test/buttonmap/NanoButtonMapLayout_test.cpp`. Verified on
an exact-base extract under `~/workspace/projects/`: compiled
this file with a probe program (stub `physFor` over the public
`sends`) and ran the sequences quoted below; one ASan/UBSan build
for finding 6. Extracts were cleaned up afterwards.

Deduped against PR #160: the layout-test review already filed
`apply`/`tapped`/`touchCancel`/`topItem`/`setModel`-clamp and
`navConfigFor` ok/edit being untested, and Nav/Art having no CI
coverage; the `NanoMenuButtonMap.cpp` review already filed held
repeat never being invalidated (confirm box, keyboard,
disconnect) and one shared `NavInput`/stick state across pads.
None of that is re-filed; the findings below are behaviours of
this file itself, several of which those test gaps would have
caught.

## Verdict

A clean, small, pure state machine, and the seam is the right
shape: layout produces items/sections/view height, this file
owns scroll/page/section/touch/repeat, the caller is thin, and
the real-layout tests pin paging at every size (every item
wholly on screen on some page, page up/down symmetric from page
starts, line-by-line reaching the same end). Buttons-by-position
through the pad model (Back follows BTN_EAST under ABXY swap)
is exactly the shared-core/platform-seam split the loop wants.

The weaknesses are at the joins between its three input modes
and at model edges the producer currently guarantees but this
file only half-defends: one held-direction slot shared by
buttons and stick with no angular hysteresis, gesture state
that survives a model/view change, section actions that report
moves they did not make, and a page model that cannot reach
the bottom of a taller-than-view last item. Nothing here is
reachable by a hostile caller; all of it is reachable by a
thumb, a diagonal stick, or a rotation.

## Medium-low

1. **The stick has magnitude hysteresis but no angular
   hysteresis, and one held slot serves buttons and stick.**
   `stick()` (`:335-358`) picks vertical when `ay >= ax`, else
   horizontal, with no margin around the diagonal. Probe:
   `(0.60,0.61) → LineDown`, `(0.61,0.60) → NextSection`,
   `(0.60,0.61) → LineDown`, `(0.61,0.60) → NextSection` —
   each 0.01 wobble across 45° is a fresh edge action and
   resets the repeat delay, so a stick held diagonally (the
   natural way to hold "down" on a worn stick) alternates
   line-down with section jumps at event rate. The release
   threshold (0.35) only guards magnitude. Separately, the
   single `mHeld` slot loses the still-held input on any
   takeover, within one pad (the cross-pad sharing is the
   earlier `NanoMenuButtonMap` finding): hold DDown, deflect
   the stick right, release the stick — `tick()` is `kNone`
   though DDown is still down (probe); hold the stick down,
   tap DDown, release it — repeat is gone though the stick is
   still deflected and, since the caller only calls `stick()`
   on ABS events, a steady stick sends nothing to re-arm it;
   hold DDown then DRight, release DRight — DDown's hold is
   forgotten. A direction stack, or re-deriving the held
   direction from current button+stick state each tick, plus
   an angular margin (keep the held axis until the other axis
   exceeds it by, say, 1.4×) would close both.

2. **Gesture state survives `setModel`/`scrollTo`; a fling or
   drag continues into the new view.** `setModel` (`:31-34`)
   only clamps the scroll; `mFling`, `mDown`, the drag anchor
   (`mY0`/`mScroll0`) and velocity all carry over. The caller
   relayouts on rotation/resize in `renderButtonMap` and on
   view toggle does `bmapLayout` + `scrollTo(0)` with no
   `touchCancel`. Probe: flick, then `scrollTo(0)` (the
   toggle path), `tick(+16ms)` scrolls the new view to 48 and
   keeps flinging; shrink the model under a fling and it is
   still `flinging()` at the clamped end, dying only on the
   next tick's boundary check (`:283-287`, which also kills a
   fling whose first tick lands in the same millisecond as
   the lift at an exact end: `dt=0`, `mScroll <= 0`). A drag
   across a relayout likewise re-anchors against the old
   model's `mScroll0`, so the first move after rotation jumps
   by the layout delta. `setModel` should cancel fling/drag
   (or the caller should `touchCancel` on toggle/relayout);
   the header's "keeps the position, clamped" says nothing
   about keeping the gesture.

3. **Section actions report moves they did not make, and
   `prevSection`/`nextSection` are asymmetric.** `touchUp`'s
   swipe path (`:252-257`) discards `apply(a)`'s result and
   returns the action unconditionally, against the header's
   "the section move it made": swipe left at the last section
   returns `kNextSection` with the scroll unchanged, swipe
   right at the top returns `kPrevSection` (probe). Today the
   caller only checks `kClose`, so this is a contract lie
   waiting for a consumer (edit mode already branches on
   `tapped()` beside it). With no sections at all,
   `prevSection()` jumps to the top from anywhere
   (`target` defaults to 0, `:157-164`) while `nextSection()`
   does nothing — DLeft as an undocumented Home key. And when
   the last section's first item sits below `maxScroll`
   (sections `{0,19}` over the test model), `nextSection()`
   clamps to the end and returns true, but `section()` still
   reports 0 (`topItem` is 18) while the hotkeys title is on
   screen; `section()` has no production caller today, which
   is the only reason that is cosmetic.

## Low

4. **The page model cannot reach the bottom of a
   taller-than-view last item, and the page indicator lags
   tall-item paging.** `pageStarts()` (`:37-48`) only starts a
   page at an item top and `maxScroll()` is the last page
   start, so a single 500px item in a 200px view has
   `maxScroll()==0`, one page, and `pageDown()`/`lineDown()`
   both refuse (probe); a tall last item stops at its top
   with its bottom 300px unreachable. `pageDown` even has a
   tall-item branch (`:128`, scroll a view at a time) that
   `clamp()` then defeats exactly when the tall item is last.
   With a tall first item, three `pageDown()`s move
   0→200→400→500 while `page()` reads 1,1,1,2 of 2 — the
   rendered "1/2" is wrong for most of the travel, and from a
   dragged 539/540, `pageUp()` lands on 360 still reading
   page 3/4. The layout test asserts every item fits the view
   (`it.h <= L.body.h`) for its scenes/sizes, so production
   reachability rests on that producer invariant — but the
   wrapped hint/badge item and the drawing item (chips can
   extend it past `availH`) are the two producers that can
   break it, and at rest the renderer skips any item not
   wholly visible, so a too-tall item is not merely
   unreachable but invisible except while a finger holds the
   drag. Either `maxScroll` should be
   `max(lastPageStart, contentBottom - viewH)` or the
   invariant should be asserted in `setModel`.

5. **The touch gesture is a second copy of `NanoTouch`'s, and
   the copies have already diverged.** The constants are
   copied with a comment ("NanoTouch's values", `:24-28`):
   0.3 px/ms, 80 ms stale, 60 ms EMA break with 0.4/0.6
   weights, friction 325, stop 0.05, 100 ms tick clamp — all
   identical literals in `NanoTouch.cpp`, no shared header or
   parity pin, so retuning Nano's lists silently desyncs the
   button map's feel. The logic around them differs in ways
   that look accidental rather than chosen: velocity here is
   measured from the slop crossing (`:225-231` resets the
   anchor and returns), in `NanoTouch` from the touch-down;
   a stopped fling here suppresses the whole tap, there it
   still presses a button outside the flinging zone; there is
   no hold gesture here, so a long press inside is a tap on
   lift and a long press outside closes on lift, however long
   held. This is the shared-core challenge in miniature: one
   gesture tracker (down/move/up, axis, velocity, fling)
   parameterised by what a tap/drag does, instead of two.

6. **Model invariants are defended inconsistently; the
   undefended paths are memory-unsafe or poisoning.**
   `pageStarts()` bounds-checks `i < itemH.size()`, but
   `topItem()` (`:68`) and `pageDown()` (`:125`) index
   `itemH[i]` for every `itemY[i]`: a model with
   `itemY={0,30,60}`, `itemH={30}` is a heap-buffer-overflow
   in `pageDown()` under ASan (verified). The producer always
   pairs them, so this is a contract that exists only by
   convention in a public struct. Same shape elsewhere:
   `scrollTo(NaN)` poisons the scroll permanently (`page()`
   1, `canDown()` false, `lineDown()` refuses; probe), a NaN
   touch coordinate sets `mMoved` and NaNs the scroll, and
   `viewH <= 0` makes `pageDown()` dead while `lineDown()`
   still walks 20 pages of snaps. One validation pass in
   `setModel` (pair the vectors, sort/clamp, finite scroll)
   would make the contract explicit.

7. **Touch edges: axis lock, tap point, and velocity gaps.**
   The axis is decided once at slop crossing (`:224`) and
   never revisited: a drag that starts 15px across then goes
   250px up scrolls nothing and, `dx` being short of
   `swipeMin`, does nothing at all on lift (probe); the
   reverse (vertical first, then across) scrolls and cannot
   swipe. `NanoTouch` shares the lock, so this may be house
   style, but here the horizontal arm is a section jump, so
   a mis-locked start costs the whole gesture. A tap is
   judged at the touch-down point, not the lift: down 5px
   inside the panel, drift 9px out (within slop), lift —
   `tapped()` inside at the down point; down outside, drift
   in — `kClose` (probe). Edit-mode row selection inherits
   the down point. Velocity: one 1px move after a 68 ms gap
   replaces the EMA with ~0 (`:236`, gap > 60) and kills a
   flick the finger already made (probe); identical-position
   moves return before updating `mLastMs` (`:216`), which
   the 80 ms stale check mostly covers. All three are
   thumb-plausible and none is pinned by a test.

## Checked / cleared

- Paging/line/section movement from page starts over real
  layouts, scroll bounds, drag-follows-finger, fling decay
  and end stops, swipe sections, tap in/out, touch-space
  scaling, Back/toggle by position under ABXY swap, repeat
  delay/rate and late-tick-no-burst, stick deadzone/release
  magnitude hysteresis: all pinned by `ButtonMapNav*` tests
  and consistent with the code as read.
- Multi-finger: production never calls `pointers(2)` — the
  caller `touchCancel`s on `mTouchMulti` and the down-edge
  bookkeeping drops the remaining finger — so the header's
  "two or more fingers: dropped" holds in production by a
  different path than the test exercises. Equivalent today;
  worth a comment, not a finding.
- `navConfigFor` collisions (`back == toggle`, `ok == edit`,
  back on the D-pad): not reachable through `padModel`, where
  each physical button sends one evdev code after swap/remap,
  so the four roles land on distinct buttons unless the user
  remaps a direction onto BTN_EAST — in which case Close
  following it is the documented design. The magic 304–308
  are at least commented with their BTN_ names. Duplicate
  senders / first-wins was already filed in the layout-test
  review.
- `apply()` returning false for `kClose`/`kToggleView`/
  `kNone`: the caller handles those before dispatch; fine.
- Cost: `pageStarts()`/`snaps()` recomputed per clamp, line
  move and render (the renderer builds a fresh `Nav` per
  frame) is O(items) with a sort in `snaps()`; at button-map
  item counts this is noise, not a finding.
- Held Back/Start not clearing a held direction (`button()`
  returns `kClose` with `mHeld` intact): the map closes and
  reopening resets `NavInput`, so no production repeat leaks
  from this alone; the invalidation gaps that do leak are
  the earlier `NanoMenuButtonMap` finding.

## Refactors, in leverage order

1. Stick angular hysteresis + held-direction stack (or
   re-derive from live button/stick state); pin diagonal
   wobble and takeover/release sequences.
2. Cancel fling/drag in `setModel` (or on toggle/relayout in
   the caller); pin flick-then-toggle and rotate-mid-drag.
3. Swipe returns the action only if it moved; decide
   no-sections `prevSection` and `section()` at clamped end.
4. `maxScroll` reaches the content bottom (or assert the
   item-fits-view invariant in `setModel`); page indicator
   during tall-item paging.
5. Extract the shared gesture tracker from `NanoTouch` and
   this file, or at minimum share/pin the fling constants.
6. Validate the model in `setModel`: paired `itemY`/`itemH`,
   finite scroll/coords, positive `viewH`.
7. Revisit axis lock and tap point (lift point, or centroid);
   velocity gap handling.

## Gaps

No device run: stick wobble, touch event rates and rotation
mid-gesture are argued from the caller code and probes, not
observed on hardware. Whether any shipped scene actually
produces a taller-than-view item (finding 4) or a
section-below-`maxScroll` layout (finding 3) was not settled
— the layout test's scenes/sizes assert the former away.
Probes used a stub `physFor`; `navConfigFor` was read against
the real `padModel` but not run through it. The tip delta was
checked for this file only.
