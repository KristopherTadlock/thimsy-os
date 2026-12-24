# Adversarial review: `nano/NanoPadTransform.h`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (616 lines). The file is byte-identical
at current linux-next tip `14b93135`, so all findings stand at tip.

Deduped against the PS3-menu review (calibration wizard capturing the
wrong axes on Linux, centre-at-an-extreme making a direction full-scale —
not re-filed) and the padd Merger/Mirror/router reviews. What follows is
this header's own parsing, pipeline-state and resolve semantics.

Evidence: full read of the header, `NanoPadRemap.h` (the parsers it
composes), `NanoPadTransform_test.cpp` + `cases.json` (15 pipeline cases),
and the consumers (`thimsy-padd` `Xform.cpp`, `Merger.cpp`, `Mirror.cpp`)
at base. Behaviour claims marked probe-verified were run from a base
extract of the two headers under ASan/UBSan (plus
`-fsanitize=float-cast-overflow` for finding 1). No device run; gammapad's
base `InputTransformer.cpp` is not in this tree, so the documented
guesses (both-axes invert, hysteresis fraction, combo window, converted
input resting) are taken as written, not re-litigated.

## Verdict

The shape is right and is the architecture the tree asks for: one pure,
header-only, dual-licensed pipeline over a pad's whole state, shared by
Nano, padd and (after the AOSP job) gammapad, with the guesses named in
one place and both builds held to the same `cases.json`. The weaknesses
are at the edges the cases don't present: the calibration parser accepts
values its own contract excludes (one of them undefined behaviour), the
resolve step's positional fallback runs in only one direction, combo and
hysteresis state is invented on first sight of a held button and goes
stale across gaps in `apply` calls, and duplicate/conflicting rules —
which `configFrom` does not reject — resolve by container order rather
than by any stated rule.

## Medium-high

### 1. `parseUserCal` accepts NaN/inf (UB), trailing garbage, and out-of-range fields that truncate

`:172-193`. The sensitivity is read with `std::strtod` and only checked
for "no digits at all": `"0,-32768,32767,0,nan,0"` and `...,inf,...`
parse successfully, and `static_cast<long>(sens * 1000.0 + 0.5)` on a
NaN/inf/huge value is undefined behaviour — probe-verified with
`-fsanitize=float-cast-overflow` (`:188: nan is outside the range of
representable values of type 'long int'`; on x86 it happens to land on
the 100-permille clamp, which is luck, not a contract). Trailing garbage
is likewise accepted (`1.0junk` → sens 1000), as are hex floats
(`0x1p1` → 2000) and scientific notation (`1e2` → clamped 4000), none of
which the wizard writes. The four integer fields are checked as `long`
but stored by truncation to `int32_t` with no range check, so the
`max > min` validation runs on values other than the ones kept:
probe-verified, `"0,4294967296,4294967297,0,1.0,0"` is accepted as
min 0 / max 1 (every positive input full-scale, every negative
full-scale the other way), and a deadzone of `4294967295` is stored as
-1, shifting every output by one count instead of being refused or
clamped. This is a store value read by padd (root) and by Nano; the
header's own contract is "False for a value that is not one", and
`cases.json` presents only `abc`, too-few-fields and max≤min as refused
shapes. Fix shape: whole-field parse for the sensitivity (reject
non-finite and trailing text, as `parseCode` does for integers), and
range-check the four fields against the normalised range before
storing.

## Medium

### 2. Resolve's positional fallback is one-directional: generated d-pad/trigger keys vanish on hat/axis-only devices

Step 9 (`:560-596`) converts a hat axis to `BTN_DPAD` keys and a trigger
axis past half travel to its L2/R2 key when the device lacks the axis,
but nothing converts the other way. A button rule whose target is a
d-pad key or L2/R2 — Button Remap, a combo emit, an Axis-to-Button
button — is dropped by the `caps.keys` filter on a device whose d-pad is
the hat or whose triggers are axes, even though the position exists.
Probe-verified: `remap_btn 304:544` with hat-only caps produces no key
and a resting hat; `remap_btn 304:312` with axis-only trigger caps
produces a resting trigger axis. The header documents step 9 as "a
target the device lacks goes to its position where it has one", and the
cases present only the axis→key direction (btn_axis onto digital
triggers, swap onto d-pad keys). The same asymmetry in miniature:
remapping a stick onto the hat (`remap_axis 0:16`) writes the raw
normalised value onto the hat axis (probe: 16000), which the consumer's
`fromNorm` against a -1..1 hat range turns back into 0 — the remap is
dead except near full travel, where the axis→key path would have fired
on any nonzero value.

### 3. Combo/hysteresis state is invented on first sight and stale across `apply` gaps

`comboStep` (`:488-496`) stamps `downAt` for every held button the first
time it sees it, so enabling a combo (or a pad appearing, or the stage
being reset by `setDevice`/calibrating) while both buttons are already
held fires the combo immediately, however far apart they were actually
pressed — probe-verified at first apply. Symmetrically, state only
advances when `apply` is called: a button released and re-pressed
during a gap (pad gone, stage inactive, calibrating on the mirror side)
keeps its old `downAt`, so a genuine fresh chord after the gap is
refused (probe-verified: 314 seen at t=0, both held at t=10000 after an
unseen release/re-press → no combo, both buttons pass through), and
`holdOff`/`axisDown_`/`dpad_` similarly resume from before the gap. The
header defines no "state unknown" entry point other than `reset()`, and
nothing in the `Pipeline` contract tells callers they must call it when
the input stream breaks; Merger resets on calibrating, `XformStage` on
`setDevice`, but a config that goes identity→active is the only
self-resetting path. The d-pad and axis-button hysteresis have the same
first-sight shape (a stick already past threshold at first apply is
"held" with no on-crossing), which is benign there but is the same
missing notion of a fresh observation.

### 4. Duplicate and conflicting rules resolve by container order; `configFrom` doesn't reject them

`configFrom` (`:261-275`) filters identity/zero remaps but passes
combos, axis-buttons, button-axes and the blacklist through as parsed,
duplicates included, and the steps then resolve conflicts silently:

- Two `btn_axis` rules for one axis: the later in the string wins the
  axis, and the earlier rule's button is still dropped from games
  (probe: `312:2:1000,304:2:2000` with both held and the physical
  trigger at 30000 → axis 2000, both buttons gone). A single rule also
  overwrites a physically held trigger with a lower value rather than
  taking the greater — "sets the axis" as documented, but combined with
  the duplicate case the earlier button is consumed for an axis value
  that never appears.
- Two `axis_btn` rules on one axis, one `b` (keep) and one `h` (hide):
  hide wins regardless of order, so the keep rule's axis rests anyway
  (probe-verified).
- Overlapping combos sharing a button: first in the string wins, the
  other can never start while the shared button is held (and `holdOff`
  then blocks it after), with no stated priority.
- A blacklisted button is only removed at step 8, so it still works as
  a remap source, a `btn_axis` trigger and a combo ingredient — only
  its own code is kept from games, which is narrower than "those
  buttons never reach games" reads, and the one blacklist case pins
  only the output-code behaviour.

None of these shapes is in `cases.json` (each rule kind appears once,
singly). Either `configFrom` should normalise (dedupe by target/button,
first-or-last stated) or the steps' precedence should be documented as
the contract.

### 5. Trigger-alias collision picks the smaller code, not the greater travel; both-alias devices get a resting second name

`resolve`'s `put` (`:567-570`) keeps the first nonzero value by axis
code. When both names of a trigger are in the state and only one is in
caps, the surviving value is whichever code sorts first, not the one
further pressed: probe-verified, Z=100 with BRAKE=20000 and BRAKE-only
caps resolves to 100. (Step 4 states first-off-rest-wins for remaps;
step 9 states no rule.) And when caps contains both names, only the
name present in the state is driven — the other rests at 0 (probe: Z
driven, BRAKE in caps at 0), so a game reading the second name sees a
dead trigger on a device that declares both. The same single-name
shape applies to hat-vs-dpad-keys and trigger-axis-vs-L2-key when caps
has both forms: only the form in the state is emitted.

## Medium-low

### 6. Hysteresis can be configured away to a sticky latch

`dpad_threshold` 1 gives an off-threshold of `1*4/5 = 0`, and `hold`
then keeps the direction until the stick is at exactly 0 —
probe-verified, x=10 (drift) still holds the d-pad after x=400 pressed
it. `axis_btn` with `off` 0 is the same latch by explicit rule: release
only at exactly 0 travel (probe: axis at 100 keeps the button down).
`configFrom` clamps threshold to 1..100 and the parser clamps `off` to
0..|on|, so both latches are reachable from ordinary store values; a
floor of 1% on the off side (or documenting that 1/0 mean "until exact
rest") is the missing guard. `on` 100 likewise requires the exact
full-travel count (32767 / -32768), which a slightly short stick never
reaches.

### 7. A calibration-only config change resets the pipeline

`Config::operator==` includes `userCal` (`:247-253`) and `setConfig`
resets all pipeline state on any difference, although calibration is
explicitly not part of the pipeline. Probe-verified: adding a
`cal_axis0` value mid-combo returns "changed", and the button left held
afterwards passes through instead of staying held off. Merger already
tracks `calChanged` separately, so the reset is pure side effect; the
same applies to a `dpad_threshold` change while Analog-to-D-Pad is off.
Equality for reset purposes should cover only the fields the pipeline
reads.

### 8. Per-batch allocation in the input hot path

`apply` copies the whole `State`, builds an origin map for every held
button even when `origin` is null, copies the axes map again for
axis-buttons, and allocates combo sets/vectors per call — measured at
30 allocations / ~1.2 KB per apply on a modest state (8 axes, 2 keys,
one combo, one axis-button), before `XformStage`'s own maps. This runs
once per input batch per pad in padd. It also means the pure pipeline
can throw `bad_alloc` into the input path. The decision record's
"nothing per frame" is about when the stage runs, but a fixed-size
state (the code space is small and known) would make the header's
"pure pipeline" claim hold in cost as well as in semantics.

### 9. Out-of-contract inputs pass through unclamped; direct `Config` construction bypasses all validation

`apply` clamps only what it computes (invert, sensitivity, btn_axis,
trigger-negative). An axis already in the state outside the normalised
range reaches the output unchanged (probe: axis 3 = 100000 in, 100000
out), and the consumer's `fromNorm` then writes past the device axis's
maximum. The state contract says normalised and padd's `toNorm` clamps,
so this is latent for the future gammapad consumer rather than live on
Linux. Likewise `Pipeline::setConfig` accepts a hand-built `Config`
with none of `configFrom`'s filtering — e.g. an `AxisButton` with
`on == 0` (which the parser rewrites to 1) presses its button at rest
and flickers, remap targets of 0/negative and combo emits of 0 are
accepted. If `configFrom` is the only intended constructor, that wants
stating (or the validation moving into `setConfig`).

## Cleared

- Invert/sensitivity arithmetic: int64 throughout, `-32768` negates to
  a clamped 32767, sensitivity percentages and clamping as documented
  (truncation toward zero widens the centre dead zone by a count at
  -50%/-25% — noted, not filed).
- `applyUserCal` proper: centre/deadzone/end rescaling and rounding are
  consistent both directions, sensitivity clamped 100..4000 permille,
  output clamped; the defects are in the parser feeding it.
- D-Pad/Analog swap composition, analog-to-dpad OR-ing with the physical
  d-pad, opposite-direction cancellation to neutral, remap
  non-transitivity (swaps work), combo hold-off semantics as documented,
  blacklist-after-remap, origin for remap/combo in the single-source
  case, `identity()` excluding user calibration, key constants and
  `ruleFromStandard` crossing only 307/308.
- Architecture: header-only, no platform headers, no global state,
  dual-licence stated, guesses named in one place (`kInvertsBothAxes`,
  hysteresis fraction, combo window) for the AOSP comparison. The
  `android::` namespace and `persist.gammaos.*` keys in shared code are
  the documented code-space choice, not leakage.

## Gaps

No device run and no gammapad base to compare the guesses against (by
design, pending the AOSP job). The Nano test suite itself was not run
here; the shared cases were read, and the probe exercised the header
directly. Whether Nano's editors can actually write duplicate/conflicting
rules or a 1% threshold was not traced through the picker UI — findings
4 and 6 are stated at the `configFrom`/store level, which is the
contract padd and gammapad read.
