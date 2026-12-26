# Adversarial review: `linux/src/thimsy-padd/src/core/BrowserMode.cpp`

Date: 2026-12-24. Queue base: `373eaef6` (456 lines). Current
`origin/linux-next` tip when checked: `e3bf46149`; the file changed there
(+145/−63 across the .cpp/.h/test: gammapad's own speeds/dead zones instead
of Mouse Mode's rows, `NanoTriggerGate` press/release points, trigger latch
across a chord, hat zeroed on activation, `moving()` narrowed to what a tick
would actually move, cursor mode persisting across a switch-off, cursor-toggle
reporting). Findings below say where the tip already fixes the base shape;
the combo, held-across, and shared-output findings stand at tip. Review
only; no fixes.

Evidence: read the file, its header, `browser_mode_test.cpp`, the Router
composition (`emitPad` browser→mouse, `updateBrowser`, `attachPad`,
`applySettings`), MouseMode as the sibling copy, `NanoHotkeyCombo.h`'s
`step`/`resolve`, and Merger's layout (d-pad is hat-only, merge room always
declares RX/RY). Probe-verified the shapes below by compiling the base file
against a small driver under
`~/workspace/projects/browsermode-review-extract/` (mixed-combo asymmetry,
late-pair re-press, hat-during-chord arrow, stick held across activation,
hat wake loop, diagonal speed, Select+cursor+d-pad, Ctrl tap over held
Enter, Select F13 split, empty pad SYN, combo change during chord).

Dedupe: the Router.cpp review already filed Browser/Mouse handoff axis
desync (sequential consumption, `setActive` outputs bypassing the other
filter) and `attachPad` freezing stick-click/right-stick identity for a late
source; the Router.h review filed the unstated time/lifecycle contract.
Those are cited, not re-raised. New material is this file's own combo,
held-state, output-identity and tick shapes.

## Verdict

The centre is right: a pure filter/tick pair mirroring gammapad's table,
consumed inputs never reaching the pad while active, face tags dropped with
their button, click sources OR-ed per mouse button, chord start releasing
every held output, switch-off releasing keys/clicks and suppressing held
inputs, low-memory tab silence. The weaknesses are identity at the joins:
"armed" stands in for "physically down" in the combo logic (and only for
stick clicks), held state resumes or not depending on which input class it
is, chord taps are emitted over other held output keys with no refcount on
the shared Keys device, and `moving()`/right-stick identity describe a
different pad than the tick drives. No critical; several medium-high.

## Medium-high

### 1. The combo window is applied to one press order only, and "armed" is used as "down"

`press()` (146-181) checks `hkcombo::kWindowMs` only when the *partner*
already down is a stick click (`partnerThumb`, 164-172). `hkcombo::resolve`
allows any two of Start/Select/L3/R3, so a mixed pair behaves asymmetrically
(probe-verified, combo Start+L3):

- Start first, L3 500 ms later: `partnerDown = startArmed_`, no window check
  → chord; A pressed then is consumed as the hotkey layer's.
- L3 first, Start 500 ms later: window check fires, thumb disarmed,
  `partnerPressed` set — but Start then falls into the switch and sets
  `startArmed_`, so its release fires Ctrl+L. No chord.

`hkcombo::step` applies the window to the pair whichever button is second
(`c.window()`, downAt of the other). The same armed-as-down substitution
loses physical state after a late stick pair: L3 at 0, R3 at 500 (both
disarmed), L3 released and re-pressed at 600 while R3 is still held —
`partnerDown` reads `thumbArmed_[partner]`, which is false, so the re-press
arms and its release fires Ctrl+W with the other combo button still down
(probe-verified). Start/Select partner checks use real held state
(`startArmed_`/`selectHeld()`); only thumbs use the armed flag, and
`thumbAt_` is never compared against a still-held partner once disarmed.

### 2. Held-across a switch or chord resumes by input class, not by rule

The header promises an input held across a switch is dropped until let go,
and nothing pressed during the chord does anything until both combo buttons
are up. Keys and (at base) triggers honour that; sticks and the hat do not:

- Stick held deflected across activation: keys are suppressed and the
  trigger latched (284-306), but axis values are kept, `moving()` is true,
  `nextStep_ = nowNs`, and the first tick moves the cursor (probe: RX at
  full tilt before activation, REL_X 12 on tick 0). The browser fronts
  while the stick is held over from a game and the pointer/scroll starts
  immediately. Tip still does this (it zeroes only the hat).
- Hat pressed during the chord: `hatX_/hatY_` update in `filter` (395-396),
  `hatChanged` suppresses the arrow while `chord_`, but the combo release
  calls `hatChanged` (230-237) and the arrow is emitted with the d-pad
  still held from during the chord (probe-verified). A face button pressed
  during the chord and held past it does nothing until re-pressed
  (`chordDown_`); the hat resumes without a re-press. Same for a stick
  deflected during the chord: tick fractions are cleared, motion resumes
  on chord end. At base a trigger pulled during the chord clicks on its
  next axis change after the chord (no latch); tip fixes that one.
- Select held before a chord it is not part of (combo L3+R3): `startChord`
  releases F13 via `releaseOutputs`, but Select is not in `chordDown_`, so
  `selectHeld()` stays true after the chord — Select+L1 closes a tab and
  Select+A toggles cursor while the tab bar F13 was never re-emitted
  (probe-verified). The modifier identity and its visible output split.
  Conversely Select pressed *during* a chord stays in `chordDown_` after
  the chord ends, so `selectHeld()` is false and arrows resume under a
  physically held Select until it is re-pressed. Which behaviour is
  intended differs by press timing, not by state.

### 3. Chord taps are emitted over held output keys; the Keys device has no refcount

`chord()` (65-73) taps Ctrl(+Shift)+code without suspending keys already
held in `keysOut_`. A held (Enter down) then X: the sequence is Enter 1,
Ctrl 1, R 1/0, Ctrl 0 with Enter still down — the browser sees Ctrl+Enter
as well as Ctrl+R (probe-verified). Same shape for Start-release Ctrl+L
over a held Enter/Back/arrow/F13, and L1's Ctrl+Shift+Tab over a held
arrow (word-select/jump semantics in a text field). Only `startChord`
releases outputs first.

Across producers it is the same identity problem: `keysOut_` tracks only
BrowserMode's own keys, but Dev::Keys is shared — Merger routes spec
buttons to KeysKey targets (e.g. `KEY_ENTER` in device.json) and
ButtonActions taps on the same device, and `filter` passes Dev::Keys
events through untouched (340). A mapped KEY_LEFTCTRL/KEY_ENTER held from
the pad is released by BrowserMode's tap/release with no re-emit until the
physical button is re-pressed, and vice versa. `outputKeys()` declares the
set to uinput but nothing arbitrates ownership of a code.

### 4. `moving()` and right-stick identity describe a different pad than `tick()` drives (base; partly tip-fixed)

At base `moving()` (323-330) is true for any hat deflection and either
stick past 0.2, while `tick()` only moves for cursor-mode/Select hat, the
chosen cursor stick, and left-stick scroll when `rightStick_`. Holding the
d-pad for arrows therefore keeps a 16 ms deadline forever with empty ticks
(probe: deadline re-armed every tick, no output) — a permanent wake loop
in padd while navigating by arrows, and likewise during a chord with a
deflected stick. Tip narrows `moving()` to what a tick would move and
stops the chord deadline; that part is fixed there.

What stands at tip: `rightStick_` is the *built-in* pad's shape
(`Router::attachPad`, `own.padAbs.count(ABS_RX)`), but `configure` takes
axes from the merged layout, which always declares RX/RY for merge room.
On a device whose own pad has no right stick, a merged external pad's
right stick is consumed from the pad (axes_ contains RX/RY) yet drives
nothing: tick uses the left stick for the cursor and, with
`rightStick_ == false`, there is no scroll stick either. MouseMode's tick
reads RX/RY unconditionally and adds the left stick only when there is no
right one; BrowserMode's identity choice makes the merged stick dead
instead of the scroll/cursor it physically is.

## Medium

### 5. `setCombo` drops only part of a chord in progress

`setCombo` (93-100) clears `chord_`, `chordDown_` and `thumbArmed_`, but
not `startArmed_`, held outputs, or the hat, and emits nothing (it has no
`out`). Changing the combo during a chord with the hat deflected: the
arrow released by `startChord` is not re-emitted until the next hat event,
while `selectHeld()` immediately becomes true for a Select still held from
the chord, so the next A is read as Select+A cursor-toggle rather than
Enter (probe-verified). A Start armed under the old combo still fires
Ctrl+L on release under the new one. `setLowMemory` has the same timing
shape in miniature: a thumb shortcut armed before low-memory turns on is
silenced at release, and one pressed while silent fires if it turns off
before release — the decision is taken at release, not press, unlike
L1/R1's tap.

### 6. Response curve overshoots on diagonals; dead zone is a step, not a rescale

`tick` scales by magnitude (`dx *= mag`, 426-427) with no normalisation:
full diagonal gives REL_X 16, REL_Y 16 at the default stickSpeed 12
(probe-verified) — 41% over the configured per-axis speed, where MouseMode
normalises direction and caps the multiplier at 1. There is also no
dead-zone rescale: just past 0.2 the cursor jumps to ~0.044×speed and
scroll to 0.21×scrollSpeed (first wheel notch at ~1.18 s at 0.21 tilt,
probe), where MouseMode's `(r − dz)/(1 − dz)` starts near zero. Tip
replaces the speeds with gammapad's constants and per-axis scroll curve,
but the cursor diagonal still multiplies by `mag` (px·mag·12), so the
overshoot stands there; if gammapad parity is the intent, the header
should say the diagonal is faster by design. Tick timing is the same
class: `nextStep_ = nowNs + kTickNs` with one step per call however late,
so pointer/scroll speed halves if the host tick runs at 32 ms — MouseMode
at least re-anchors on its grid.

### 7. `configure()` resets the layout under live state, with no way to release outputs

`configure` (23-41) clears `keys_`/`axes_` and resets axis values to rest,
but leaves `held_`, `suppressed_`, `keysOut_`, `clicks_`, `chord_`,
`chordDown_`, armed flags, hat, trigger state, `cursor_` and `nextStep_`
untouched, and takes no `out` vector, so a reconfigure while active cannot
release a held Enter/click or re-centre the pad. Production calls it once
from `attachPad`, so this is a contract gap rather than a live path — but
nothing in the header says once-only, and the test layout itself configures
BTN_DPAD_* keys that Merger's layout never declares (d-pad is hat-only,
`computeLayout`/`kStandardButtons`), so the d-pad-key arms of
`press`/`release`/`filter` are dead in production and only exercised by a
layout shape the daemon cannot produce. Where both did exist, hat identity
is last-writer-wins between key and axis: releasing the d-pad key clears
`hatX_` even with the hat axis still deflected, and vice versa.

### 8. Filter output ordering and report shape differ from MouseMode's

`filter` appends everything it makes after everything it kept (408), so a
batch's pad SYN_REPORT precedes the Keys/Mouse events the same batch
caused, and a kept pad event (BTN_MODE) is reordered before a browser key
pressed earlier in the batch. Cross-device order is mostly harmless, but
the empty-report shape is not BrowserMode's to leave: a fully consumed
batch still emits the pad's SYN_REPORT with nothing before it (probe:
`[Pad SYN] [Keys ENTER 1] [Keys SYN]`), where MouseMode drops a report
left empty (`keptSinceSyn`). In production MouseMode's filter runs second
and drops it, so the daemon is masked by composition; BrowserMode alone
does not honour the "report left empty" rule its sibling documents. The
face-tag handling has the same one-dialect shape: a tag is flushed before
the next pad event or SYN, but a Dev::Keys/Mouse event in between is kept
first, so the tag reorders after it; and `hatChanged`'s trailing-SYN check
inspects `out->back()`, which is only correct because every other producer
into `made` happens to end with SYN — a fragile coupling if a new arm
forgets.

## Cleared

- Consumed keys/axes never reach the pad while active; repeats (value 2)
  do not re-fire presses; click sources OR correctly across face button,
  trigger key and trigger axis for the same mouse button.
- Chord start releases held keys and clicks, drops armed Start/thumb
  shortcuts, and buttons pressed during the chord stay inert on release
  while held past it (face-button class; hat/stick are finding 2).
- Switch-off releases Enter/Back/F13/arrows and both clicks, restores axis
  values to the pad, and suppresses held keys across the switch;
  switch-on releases the pad's held keys and centres its axes.
- Low-memory silence covers L1/R1 and both stick clicks including
  Select+L1/R1; `outputKeys()` matches every code `chord`/`keyOut` can
  emit, and io_test pins the uinput declaration against it.
- Trigger hysteresis at base (0.5/0.4) is at least self-consistent;
  tip aligns it to `NanoTriggerGate`'s press/release points.

## Gaps

- Probe driver compiled the base file directly; the shipped
  `browser_mode_test.cpp` suite was read, not run, and no device/Cog run
  was done — Ctrl+Enter and F13-split consequences are from the event
  sequences, not observed in Cog.
- Whether gammapad's Android BrowserMode shares the mixed-combo window,
  diagonal-speed and held-resume shapes was assessed from
  `NanoHotkeyCombo.h`'s stated rules and the header's parity claims, not
  from gammapad source (not in this tree).
- Tip assessed by diff (`e3bf46149`), not by re-running probes at tip;
  findings marked as standing there are unchanged code paths in that diff.
