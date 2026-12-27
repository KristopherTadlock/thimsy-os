# Adversarial review: `linux/src/thimsy-padd/src/core/MouseMode.cpp`

Queue base `373eaef6` (391 lines, review #448). At `linux-next` tip
`ee99a5853` the target changed +8/−0 only: `MouseMode::keysGone`
(clears a combo button whose pad went, resets the combo clock unless
both buttons are still held), with its header declaration, a unit test,
and the Router call site beside the other `keysGone` consumers. That
closes the pad-gone half of the Router review's combo finding at unit
and call-site level; everything below stands at tip, where the combo
gate and `updateMouse` are otherwise unchanged. Review only — no
fixes, no merges.

Evidence: read the file in full, `MouseMode.h`, `mouse_mode_test.cpp`,
the Router composition (`emitPad` browser→mouse, `updateMouse`,
`updateBrowser`, `hookFor`, `attachPad`, `applySettings`, `tick`,
`nextDeadlineNs`, `setIntercept`), `BrowserMode.{cpp,h}` as the
sibling, Merger's layout/output contracts (`computeLayout`,
`targetFor`, `setIntercept`, diff-based `emitTo`), and DECISIONS
CU-PADD-MOUSE-1 to 6. Probe-verified the new shapes below by compiling
the base `MouseMode.cpp` against stub `Merger.h`/`padd_protocol.h`
headers matching the extracted definitions, under ASan/UBSan. The
shipped suite was read, not rerun (the `mouse_mode_test.cpp` review
ran it 17/17 at base); no device run.

Deduped against prior PR #160 reviews, cited not re-raised:
`mouse_mode_test.cpp` (axes held across activation driving the
pointer at once; one-stick mode's merge-room RX/RY also driving and
summing; source-tag reordering shapes; config ranges wider in code
than the header's lists; d-pad diagonal √2×, hat-flip Boost clock,
opposite-direction wake shape; reconfigure-under-live-state click
shape), `Router.cpp` (Browser/Mouse handoff axis desync from
sequential consumption and `setActive` outputs bypassing the other
filter; combo toggling after the pad is gone or the gate closes
mid-hold — pad-gone closed at tip by `keysGone`, gate-closes still
open), and `BrowserMode.cpp` (the same held-across asymmetry,
`configure()` under live state, filter ordering/report shape,
right-stick identity). Finding 1 is the one gate the Router review's
list does not name; finding 3 corrects the production reachability
of one shape the test review filed.

## Verdict

The state machine itself is careful: suppressed keys, latched
triggers, click OR-ing by source, exact release/centre/restore
sequences, and a combo clock that starts at the second press all hold
up under probing, including repeats, spurious releases, and
cross-class click sources. What is left is at the seams: the combo
is not gated on the overlay the way every neighbouring hotkey path
is, the file is a near-copy of BrowserMode's pad-state half and the
two have already drifted in exactly the places a shared core would
have kept one rule, and a third of its d-pad machinery is dead in
every layout the daemon can produce. No critical or high; two
medium-low, the rest low.

## Medium-low

### 1. Select + R1 pressed entirely inside the Quick Menu still toggles Mouse Mode

`comboKeys` (`:287-301`) takes its gate from the caller, and the
Router's hook passes `bindings && launch in front && !browserInFront`
(`Router.cpp:79-82`) — no `!intercept_`. `updateMouse`'s on-condition
(`Router.cpp:50-52`) likewise has no intercept term, while
`updateBrowser` steps aside under the intercept lease explicitly
(`:64-66`) and the chord layer is told the menu is shown
(`chords_.setMenuShown`, `Router.cpp:681`). The hook still hears key
edges while intercept is on — Merger's `noteEdges` runs on physical
keys regardless of which stream (Pad/Tap) the output goes to — so
holding Select + R1 for 2 s with the Quick Menu open over a game
flips `mouse_active`, makes or destroys Thimsy Virtual Mouse behind
the menu, and the new state takes effect the moment the menu closes
(axes flushed deflected at intercept-off then drive the pointer, the
held-across shape already filed). Staying *active* under the menu is
right — it resumes cleanly, and while intercept is on the mode is
inert because Merger's neutral batch centres its axes and Tap events
pass the filter untouched — but *toggling* there is a hotkey firing
in the one state every other hotkey path is suppressed in, with no
visible feedback until the menu closes. This is distinct from the
Router review's gate-closes-mid-hold finding (press starts in the
game, gate closes under it): here the whole press is in the menu.
Unchanged at tip. The fix is one term in the hook's `allowed`
argument; a Router test pressing the combo under intercept would pin
it either way if the behaviour is intended.

### 2. The pad-state half is copied from BrowserMode, and the copies have already drifted

`configure`'s axis table and rest rule (`:68-87`), `stickPart`
(`:95-102`), `triggerPart` (`:104-109`), the trigger thresholds
(`:54-55`), the click refcount (`setButton`, `:131-138`, vs
BrowserMode's `setClick`), the consumed key/axis tables (`:30-32`),
and the filter's tag/SYN scaffolding (`:208-285`) are BrowserMode's
code with the names changed; neither file includes a shared core for
any of it. The drift the architecture rule exists to prevent is
already visible at tip: BrowserMode's trigger now reads
`NanoTriggerGate`'s press/release points while MouseMode still
hard-codes 0.5/0.4; BrowserMode zeroes the hat on activation and
narrows `moving()` to what a tick would move, MouseMode does
neither; BrowserMode's cursor curve was replaced with gammapad's
constants while MouseMode keeps the squared response and its own
dead zone. Each change was presumably right for its mode, but the
held-across, trigger-point, and wake-loop rules are properties of
the pad, not of the mode, and they now differ by which copy a fix
landed in — the Router review's "one pad-state owner" refactor is
the same conclusion from the handoff side. Extracting the shared
axis/held/click state (or feeding `setActive` output through the
sibling filter, as that refactor proposes) would make the next
held-across fix land once.

## Low

### 3. The d-pad-key arms and `consumes()` are dead in production; one filed wake shape is unreachable

`kKeys` includes `BTN_DPAD_UP..RIGHT` (`:30-31`), and `dpadHeld`,
`filter`, and `tick` all carry key arms for them (`:111-116`,
`:256`, `:326-327`). No layout the daemon produces declares those
keys: `targetFor` maps d-pad codes to `TargetKind::Hat`,
`computeLayout`'s merge-room standard set has no d-pad keys, and the
output stage writes only declared slots, so a remap to a d-pad code
is dropped. Probe with a production-shaped layout:
`consumes(EV_KEY, BTN_DPAD_UP) == false`, hat consumed. The key arms
are exercised only by the test review's fixture layout, which
Merger cannot emit — the MouseMode side of BrowserMode finding 7's
note. Consequence for an earlier finding: the test review's
opposite-d-pad-keys wake loop (both keys held, `moving()` true, tick
emits nothing, deadline re-arms every 16 ms) cannot occur in
production — opposite keys never arrive, and a single hat axis
cannot be both directions; key+hat cancelling is likewise
unreachable. The arms are harmless, but they are the reason
`dpadHeld`/`tick` read as if two d-pad identities need reconciling,
and they keep a test-only identity alive. `consumes()` (`:89-93`)
has no production caller at all — only the test calls it.

### 4. A stick held just past the dead zone wakes padd every 16 ms for seconds before anything moves

`moving()` (`:123-129`) is true for any stick past `kDeadZone`, and
`tick` re-arms `nextStep_` whenever `moving()` holds (`:373-380`),
even when the step emits nothing because the fraction has not yet
reached a pixel or a notch. Probe at base, default config: right
stick at r ≈ 0.21 (just past the 0.2 dead zone, squared response
≈ 0.0019 px/step) — first `REL_X` at tick 533, 8.5 s of 16 ms
deadlines with empty output; left stick up at the same tilt —
first wheel notch at tick 1251, 20 s. The wakes are not wasted in
principle (the fraction accumulates in `fx_`/`fw_`), but at the
dead-zone edge the accumulated motion is below one pixel for longer
than any real hold, so the daemon is on a 62.5 Hz timer for a stick
that is effectively at rest — the same moving-vs-tick mismatch
BrowserMode's tip narrowed, in the milder form where the tick would
eventually emit. A minimum-rate floor, or not arming the deadline
until the fraction can emit within a few steps, closes it; as
written it also means a drifting stick resting just past the dead
zone keeps padd waking indefinitely.

### 5. Turning on releases only the consumed keys; CU-PADD-MOUSE-4 says every button

DECISIONS CU-PADD-MOUSE-4: "Turning on releases every button the pad
held (their later releases are swallowed)". `setActive(true)`
(`:166-175`) releases only `held_`, which `filter` populates solely
for consumed keys (`:242`). Probe: EAST + SOUTH held, activate —
output is `pad BTN_SOUTH 0; pad SYN_REPORT` only; EAST stays down
for the game and its later release passes while Mouse Mode is on.
That is the header's documented rule ("every other button still
reaches the game", `MouseMode.h:26`) and plainly the intended
behaviour — the decision record overstates it. Worth correcting in
DECISIONS before someone "fixes" the code to match it, since
releasing EAST/NORTH/Select/Start on activation would break the
combo buttons reaching the game (CU-PADD-MOUSE-5).

### 6. Reconfigure loses the axis restore, not just the click (extension of the filed contract gap)

The test review filed `configure()` under live state for the click
shape (release passes to a game that never saw the press, `BTN_LEFT`
stuck until `setActive(false)`). The axis half is worse: probe —
RX deflected, activate (game axis centred, deadline armed),
`configure()` with the same layout, tick, then deactivate. Output:
tick empty, deadline −1, and the deactivation emits nothing — the
axis values were reset to rest in `configure` (`:85`), so
`setActive(false)` sees `value == rest` and never restores the
deflected axis to the game, and the pointer stops until the stick
next changes (Merger is diff-based and will not re-emit an unchanged
axis). Production calls `attachPad` once, so this remains a contract
gap rather than a live path, but it means `configure` is not safe to
call for a layout change (a second pad presenting, a spec reload)
without first deactivating and re-feeding state — nothing in the
header says so.

## Cleared

- Click OR-ing across classes (face key + trigger key + trigger
  axis, distinct source codes in `buttons_`), trigger hysteresis
  and the latched-across-activation band, repeat (value 2) and
  spurious-release silence, and the suppressed-key lifecycle across
  both switch directions all probe correct.
- Combo clock starts at the second press, fires once per hold,
  re-arms only after a release; tip `keysGone` preserves a combo
  both of whose buttons are still held and resets it otherwise —
  read at tip, no flaw found in the new code.
- Click events are appended after the kept pad report in the same
  batch (`:279-282`): a SOUTH+EAST batch emits `pad BTN_EAST 1;
  pad SYN_REPORT; mouse BTN_LEFT 1; mouse SYN_REPORT`. This is
  pinned as intended by `TheSourceTagGoesWithItsButton`'s expected
  sequence, so it is a documented ordering choice, not a finding.
- Axis identity: output `ABS_Z`/`ABS_RZ` are always triggers
  (Merger maps a right stick on Z/RZ to RX/RY), ranges are the
  standardised layout ranges, and `stickPart`/`triggerPart` clamp —
  the unchecked `filter` store and the `value - rest` arithmetic
  are safe for every producer that honours the layout, which
  Merger's scaling does. ABXY Swap and Button Remap act before this
  filter, so clicks follow the swapped/remapped identity by
  position, as BrowserMode's header states.
- Intercept composition, apart from finding 1: activation state
  freezes at rest under the menu (neutral batch in, Tap events
  pass), clicks release on menu open, and keys held across menu
  close stay suppressed by Merger with no click — no stuck button
  or axis found on that path.
- `mouseConfigFrom` parsing is strict about trailing junk
  (`"30 "` → default) though it accepts leading space and `+`
  (`" 12"`, `"+6"` parse) via `strtol`; store writers are local and
  trusted, and the range question is already filed.
- No security surface: no I/O, no allocation beyond per-batch
  vectors, config and switch read through the caller's store
  getter, output bounded by the consumed set.

## Gaps

- Probe driver compiled the base file against stub headers matching
  the extracted `Merger.h`/`padd_protocol.h` definitions (ASan/UBSan,
  clean); the shipped `mouse_mode_test.cpp` suite and the replay
  trace were read, not rerun, and the full padd `make check` was not
  run.
- No device run: uinput mouse behaviour, the real ARC pad, Nano's
  rows writing the store, and the Quick Menu combo path on hardware
  are unverified here.
- Tip delta taken from diff (`keysGone` +8 in the target; Router and
  BrowserMode tip shapes read at the relevant lines only, not
  re-reviewed).
