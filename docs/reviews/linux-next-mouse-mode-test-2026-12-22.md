# Adversarial review: `linux/src/thimsy-padd/tests/mouse_mode_test.cpp`

Reviewed at queue base `373eaef6` (436 lines, 17 tests: 12 `MouseMode`
unit, 5 `RouterMouseMode`). Current `origin/linux-next` tip when checked:
`6ec58779c`; the file changed there (+46/−4: a `keysGone` combo test with
the matching `MouseMode::keysGone`, `RouterHost` renames
`mirrorEvents`→`playerEvents` / `createMirror`→`createPlayer`, the
browser d-pad step expectation 6→2 for the slow start, and a
cursor-mode-outlives-the-menu test). Findings below say where the tip
already closes a base gap; the rest stand at tip. Review only — no fixes.

Evidence: read the file, `core/MouseMode.{h,cpp}` (still in the queue
itself), the Router composition (`emitPad` browser→mouse, `updateMouse`,
`hookFor`, `attachPad`, `applySettings`), the padd Makefile/CMake test
wiring (wildcard-globbed, ASan/UBSan), and `traces/mouse.trace`. Built
and ran the suite at base in an extracted tree: **17/17 pass** under
ASan/UBSan. Probe-verified the untested shapes below with a small driver
against the base `MouseMode.cpp`, and mutation-probed the headline
assertions (six mutations, all survive — finding 2). No device run.

Dedupe: the Router.cpp review already filed (1) Browser/Mouse handoff
axis desync and (2) the mouse combo toggling after the pad is gone or
the gate closes — the tip's `keysGone` + new test close (2) at unit
level; cited, not re-raised. The BrowserMode review already noted
MouseMode's tick reading RX/RY unconditionally (finding 6), the
configure-under-live-state shape for BrowserMode (finding 10), and the
face-tag reordering shape for BrowserMode's filter (finding 7); this
file's failure to pin the MouseMode side is the new material.

## Verdict

The centre is genuinely pinned: exact output sequences for
turn-on/turn-off releases, click OR-ing within a class, trigger
hysteresis points, the source tag dropping with its button, full-tilt
step sizes, combo once-per-hold, and the Router gates (launch in front,
Bindings off, shared device with Browser Mode). The false confidence is
in the numbers and the seams: the assertions that name a curve (squared
response, Boost ramp, configured speeds) do not actually pin it — six
targeted mutations all leave the suite green — and the shapes the
fixtures cannot express (axes held across activation, staggered combo
presses, a second device's events next to a tag, Router-level sticks or
config rows) are exactly the shapes nothing checks. No critical;
several medium.

## Medium

### 1. Axes held across activation drive the pointer at once; the test sets one up and never ticks

`TurningOnLetsTheGameGo` (`:127-141`) deflects `ABS_RX` to 30000 and
pulls `ABS_Z` before `setActive(true)`, then asserts the game's
releases — and stops. It never ticks. Probe at base: hat right + right
stick full held across activation gives `nextDeadlineNs() == activation
time` and a first tick of `mouse REL_X 18` (12 stick + 6 d-pad). So the
held-across contract is asymmetric by input class: a face button held
across never clicks (`suppressed_`), a trigger pulled across is latched
until let go (`triggerLatched_`), but a stick or hat held across moves
the pointer from the first tick, at full speed, with the Boost clock
restarted (`dpadSince_` reset then re-armed in `setActive`). The header
promises only the key half ("a key held across a switch is dropped
until it is let go"), so this may be intended — but nothing in the file
pins it either way, and the sibling BrowserMode got "hat zeroed on
activation" at tip, which suggests the held-across axis was considered
a bug there. One tick assertion in `TurningOnLetsTheGameGo` would have
forced the decision into the open.

### 2. The numeric assertions do not pin the curves they name (six mutations survive)

Mutation-probed against the base suite; every one leaves 17/17 green:

- **Linear instead of squared stick response** (`stickSpeed * m` for
  `stickSpeed * m * m`): survives. `TheRightStickMovesThePointer`
  (`:191-195`) comments "Half tilt is slower than half speed (the
  squared response)" but bounds the 16-step total only to
  `(-96, 0)`; linear gives ≈ −72, squared ≈ −27, even no dead-zone
  rescale gives ≈ −48. All pass.
- **Boost as a step function** (1× until 1 s, then full Boost) instead
  of the linear ramp: survives. `TheDpadSpeedsUpToBoost` samples only
  t=0 (6 px) and t=1000 ms (12 px); the ramp's midpoint (≈9 px at
  500 ms) is never observed.
- **Configured speeds ignored entirely** (tick hard-codes 12/6/4):
  survives. `setConfig` is never called in the file, and no Router
  test changes a speed row, so `mouseConfigFrom` parsing (`:87-106`)
  is pinned but its wiring through `Router::applySettings`
  (`Router.cpp:504`) to actual pointer/scroll speed is not — a broken
  `setConfig` call or a swapped row would ship green.
- **TL2 does not click** (`buttonOf(BTN_TL2)` → 0): survives (finding 4).
- **No horizontal wheel** (`REL_HWHEEL` emission removed): survives
  (finding 5).
- **Combo clock starts at the first button** instead of the second:
  survives (finding 3).

The exact-sequence assertions elsewhere are strong; these bounds are
the weak class. Each needs one exact-value assertion at a
discriminating point (half-tilt total, 500 ms d-pad step, a non-default
config applied end to end).

### 3. Combo timing shapes are unpinned; one comment claims a case the test never runs

`TheComboHeldTwoSeconds` presses Select+R1 in one batch at t=0, and the
Router test presses both at the same millisecond. Probe: the clock
correctly starts at the second press (Select at 0, R1 at 1900 ms →
deadline 3900 ms, no toggle at 2000 ms; deadline −1 after firing) —
but the first-press-clock mutation survives the suite (finding 2), so
a regression to "Select held 1.9 s, tap R1, instant toggle" would not
be caught. Also unpinned: release of one button before 2 s at Router
level, re-press after firing without full release, and the deadline
interaction when a pointer step and the combo are both pending
(`nextDeadlineNs` min). Separately, `ControllerBindingsOffTurnsItOff`
comments "the combo does nothing meanwhile" (`:398`) but never presses
the combo while Bindings is off — the claimed case is not run. (The
pad-gone/gate-closes-mid-hold shape is Router review finding 2; tip
adds `keysGone` and its unit test, closing the gone half. The
gate-closes half — Bindings off / game ends / browser fronts mid-hold
with no key edge — is still only as covered as that finding left it;
this file adds nothing on it.)

### 4. Click-source coverage holes: TL2 never pressed, cross-class OR never held together

The four click sources are bottom button + R2 (left) and left button +
L2 (right), each as key and/or axis. The file presses `BTN_SOUTH`,
`BTN_TR2`, `BTN_WEST`, `ABS_RZ`, and `ABS_Z` (only through the latch
path) — **`BTN_TL2` is never pressed anywhere**, and deleting its
click survives the suite (probe: TL2 correctly gives `BTN_RIGHT` at
base). The OR test (`:146-149`) holds two *keys* (`BTN_SOUTH` +
`BTN_TR2`); the layout deliberately declares both `BTN_TR2` and
`ABS_RZ`, but key+axis holding the same mouse button together
(probe: correct — release of one while the other holds emits nothing)
is never exercised, nor is axis+axis. Repeat events (value 2) and
spurious releases while active are also untested (probe: both
correctly emit nothing). `WhatItTakes` asserts `consumes()` only for
codes present in the layout plus one absent d-pad key; a layout *with*
d-pad keys (the ARC shape) is covered only behaviourally through the
Router, one direction, one step.

### 5. Scroll is pinned in one direction only

`TheLeftStickScrolls` checks up-scroll totals 3–4 notches over 1 s
(reasonably tight). Never checked: `REL_HWHEEL` at all (removing it
survives), scroll down (negative wheel), diagonal scroll (probe:
down-right full tilt gives HWHEEL +2, WHEEL −2 over 1 s), scroll
dead zone, or fractional carry across a direction reversal. The
one-stick test likewise checks only `ABS_X` full tilt for one step and
the absence of wheel in that step; left-stick Y as pointer and
scroll-absence over time are unpinned.

### 6. One-stick mode: the merge-room right stick also drives, doubling speed — unpinned

`OneStickIsThePointer` uses the two-stick layout (RX/RY declared, as
the merged layout always declares them) with `rightStick=false`, then
deflects only `ABS_X`. Probe: deflecting `ABS_RX` alone in one-stick
mode moves the pointer (`REL_X 12`), and both sticks full gives
`REL_X 24` — double the configured Stick Speed, with no scroll stick.
The BrowserMode review already filed the unconditional RX/RY read as
the sibling contrast; what is new here is that this file's one-stick
test is shaped so it cannot see it. Whether an external pad's right
stick *should* drive (and sum) on a one-stick device is a design
question the test should pin either way.

### 7. Source-tag shapes beyond the one happy path

`TheSourceTagGoesWithItsButton` pins tag-before-consumed (dropped) and
tag-before-passed (kept), then asserts other devices' events "pass
whatever they are" — with no tag present. Probe at base:

- Tag, then a `Dev::Keys` event + its SYN, then a passed pad key: the
  tag is emitted **after** the Keys report, detached from the button
  it tagged (`keys KEY_F1 1; keys SYN_REPORT; pad MSC_SERIAL 1; pad
  BTN_EAST 1; …`). In production BrowserMode's filter runs first and
  inserts Keys events into the same batch, so this ordering is
  reachable in composition, not just in the unit.
- Two tags before a consumed button: the first tag leaks through with
  its own SYN_REPORT (`pad MSC_SERIAL 1; pad SYN_REPORT; mouse
  BTN_LEFT 1; …`).
- Tag + SYN alone passes through as a lone tag report.

The BrowserMode review filed the same reordering shape for that
filter (its finding 8); MouseMode's filter has the identical
structure and this test's "whatever they are" claim covers none of it.

### 8. Router section: history-search assertions and a buttons-only fixture

- `Host::has()` searches the whole call history, so counts, order and
  duplicates are invisible: a double `mouse made`, a double
  `BTN_LEFT 1`, or a release emitted twice all pass. The browser
  handoff test scans for the *last* made/gone but never counts them —
  re-making the shared device on browser close would pass.
- `OnlyWithALaunchInFront` presses `BTN_EAST` and `BTN_NORTH` and
  never releases either; game-end asserts only `calls.front()` and
  `has("mouse gone")`. The full release sequence, the pad-side state
  of the still-held NORTH, and EAST's release after the game ends
  (suppressed? passed?) are unpinned. Select+R1 reaching the game
  during the 2 s hold is likewise never asserted.
- The `Arc` fixture loads the real ARC-D device JSON with
  `EXPECT_TRUE` (not `ASSERT_TRUE`) and indexes `caps[buttons]` where
  `buttons = sourceIndex("gpio-keys-control")` is −1 if the load or
  the source name breaks — a fixture failure becomes UB instead of a
  clean test failure.
- Fixture caps are buttons-only, so Router-level stick pointer,
  scroll, speed-row changes, stage-pid swap to another game without
  an empty gap, and pad detach while Mouse Mode is on have no Router
  coverage here (`mouse.trace` covers the ARC buttons/d-pad/combo
  path through replay goldens, which is the same shape again).

### 9. Config ranges: the header's promise is untested and wider in code

`MouseMode.h` documents Nano's offered lists (stick 4..30, d-pad
2..20, boost 15..40 tenths, scroll 1..30) and "a value that is not a
number, or out of range, is the default". `mouseConfigFrom` actually
accepts 1..100 / 1..100 / 10..100 / 1..100. Probe: stick `"100"` and
`"31"`, boost `"10"` (1.0×, no boost) and `"41"` are all accepted
as-is. The test checks defaults, in-list values, and one non-number —
no out-of-range case in either direction, so neither the documented
lists nor the implemented ranges are pinned. If another writer can put
`"100"` in the store, the pointer runs at 100 px per 16 ms. Also
unpinned: `mouseWanted` variants (probe: `"TRUE"`, `"True"`, `"01"`,
`" 1"` all false — only `"1"`/`"true"` true, matching gammapad as
documented).

### 10. Smaller unpinned shapes (probe values at base)

- **Opposite d-pad keys held together**: `moving()` stays true, tick
  emits nothing, deadline advances every 16 ms — a wake loop for as
  long as both are held. Same for key+hat cancelling.
- **Diagonal speed inconsistency**: d-pad diagonal gives (6, 6)
  (√2× per-axis speed, unnormalised) where stick diagonal gives
  (8, 8) (normalised, ≈11.3 total vs 12 straight). Neither pinned.
- **Hat direction flip mid-hold keeps the Boost clock** (flip at 1 s
  → immediate −12); key+hat same direction clamps to one step (6) and
  releasing the key while the hat holds keeps moving. None pinned.
- **Trigger in the 0.4–0.5 band across activation** (110/255):
  latched, must drop below 0.4 before a pull clicks (probe: correct).
  The test only latches from 200/255.
- **`setActive` no-ops**: on-when-on, off-when-off, and on-with-
  nothing-held all emit nothing and set no deadline (probe) — Router's
  device-made/gone logic keys off `active()` transitions, so the
  empty-out contract is worth one assertion.
- **Reconfigure under live state**: `configure()` clears only the
  layout; probe with a click held and a new layout lacking
  `BTN_SOUTH`: the release passes to the game (which never saw the
  press) and `BTN_LEFT` stays down until `setActive(false)`.
  Production calls `attachPad` once (`Daemon::present` guards on
  `router_.merger()`), so this is a contract gap, the MouseMode
  sibling of BrowserMode finding 7; the test never reconfigures.

## Cleared

- Exact sequences for turn-on releases/centring, turn-off mouse
  release + axis restore, suppressed-key release dropping, and
  re-press after suppression.
- Same-class click OR-ing and trigger hysteresis (down past ½, up
  under 40 %) with exact boundary-adjacent values.
- Full-tilt step sizes (stick 12, d-pad 6, boosted 12), dead-zone stop
  clearing the deadline, first step immediate on deflection, and no
  catch-up burst after a late tick (the 1000 ms tick emits one step).
- Combo once-per-hold, not-allowed press, deadline value; Router
  gates for launch-in-front, Bindings off/on, tile-while-Bindings-off
  waiting, padd-start clearing a stale `"1"`, and the shared mouse
  device surviving Browser Mode taking over and handing back.
- Probe-confirmed correct but untested: TL2 click, cross-class OR,
  repeat/spurious-release silence, staggered combo clock, band-latch,
  `setActive` no-ops.

## Gaps

- Suite built and run at base (17/17, ASan/UBSan) in an extracted
  tree; probe driver and six mutations run against base
  `MouseMode.cpp`. The full padd `make check` (all suites + trace
  goldens) was not run; `mouse.trace` was read, not replayed.
- No device run: uinput mouse behaviour, real ARC pad, and Nano's
  rows writing the store are unverified here.
- `MouseMode.cpp`/`.h` remain in the queue for their own review;
  subject-code shapes above are filed as this test's failure to pin
  them, with the reachable path named.
