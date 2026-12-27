# Adversarial review: `linux/src/thimsy-padd/src/core/PadSpec.cpp`

Queue base `373eaef6` (387 lines, review #453). At `linux-next` tip
`37b9da6ac` the target is unchanged; `PadSpec.h` gains only
`playerVersion()` and `NodeInfo::usbInterface` (+11/−3, neither read by
this file), so every finding below stands at tip. Review only — no
fixes, no merges.

Evidence: read the file in full, `PadSpec.h`, `padspec_test.cpp`, the
pad block of the schema (`linux/schema/device.d/pad.schema.json` plus
the shared `match` definition), and the consumers that give the parsed
spec its meaning: `Merger::computeLayout` and its constructor,
`main.cpp` (`loadPadSpec`/`--check`, `takeSource`/`scan`'s required
gate, `rumbleNode`/`vibrate`), `Calibrate.cpp`'s range resolution,
`InputCodes.cpp`'s name tables, `PadClass::faceTagFor`, and Chords'
function-button test. Probe-verified the shapes below by compiling the
base `PadSpec.cpp` with the real `InputCodes.cpp` and libthimsy JSON
reader under ASan/UBSan (leak detection off) and feeding it synthetic
device documents; the shipped suite was read, not rerun, and no device
run was done.

Deduped against prior PR #160 reviews, cited not re-raised:
`Merger.cpp` (pass-through Back never reaches the pad or the hook —
the `parsePadSpec` Back conversion and its pass-through warning
exemption are that finding's other half; the pad/keys slot-key
convention `parsePadSpec` currently upholds), `main.cpp` (name-only
source matches can be spoofed by a same-name uinput device and grabbed
as the built-in pad; scan re-opening candidates `pickSource` will
reject), and `EvdevSource.cpp` (node identity/failure handling around
the `Match`/`SourceCaps` contracts). What follows is what this file
itself accepts, rejects, or fails to check. Framing for severity:
device.json is a trusted, schema-validated build artifact, so these
are authoring errors that slip past the parser and padd's own
`--check` gate (the padd Makefile runs `--check` over the board
device files, and warnings still exit 0) and then fail silently at
runtime — not attacks, and no shipped device file was found that
triggers them (`padspec_test.cpp`'s `load()` asserts warning-free
parses for the ARC-D, ARC-S, QEMU and generated H700 specs).

## Verdict

The centre is careful: duplicate source ids, duplicate button
mappings, axis targets used twice, unknown codes/sources, role checks
for buttons and sticks, the kernel-joypad single-input rule, Back
validation, and exact-match node identity all hold up, and the
calibration values it passes on cannot overflow `Calibrate.cpp`'s
int64 arithmetic. What is left is asymmetry between the three things
a source can be asked to do — buttons, axes, rumble — in both the
parser and `checkCaps`, plus a parser that is noticeably laxer than
the schema it claims to read. No critical or high; two medium-low,
the rest low.

## Medium-low

### 1. `checkCaps` gates on role, not on what the spec asks the source to do: triggers and rumble-on-an-input-source are never capability-checked

Buttons and sticks are role-checked at parse time (`:204`, `:237`)
and capability-checked in `checkCaps` (`:352-368`), but triggers are
neither: the trigger loop (`:248-256`) never calls `roleHasAxes`, and
`checkCaps`' axis loop is inside `if (roleHasAxes(s.role))`. Probe: a
trigger mapped from a buttons-only source parses with no warning, and
`checkCaps` returns `""` for a node with no ABS codes at all, so
`pickSource` binds it and `computeLayout` declares `ABS_Z` on Thimsy
Gamepad for a trigger that can never move. A trigger on the rumble
source is likewise accepted; that node is not grabbed (`takeSource`
skips the grab for `Role::Rumble`), so even if it did emit the axis,
other readers would see it too. The mirror image is rumble: `pad.rumble`
may name any source (`:258-263`), but the `FF_RUMBLE` check runs only
for `Role::Rumble` (`:351`). Probe: rumble on a buttons+sticks source
whose node has no FF passes `checkCaps`, `computeLayout` sets
`l.ff = spec.rumbleSource >= 0`, games are offered force feedback on
the virtual pad, and every upload is forwarded to a node that cannot
take it, failing silently unless `--verbose`. The comment at `:350`
anticipates a combined input+rumble source that may lack FF ("then
there is no rumble") — but the layout still advertises it, which is
the part that is wrong. Checking the axes and FF the spec actually
assigns to a source, rather than the ones its role implies, closes
both halves; a parse-time `roleHasAxes` check in the trigger loop
matches the stick loop beside it.

### 2. A required source with no mapped buttons parses with a warning, then can never bind — the pad never presents; an empty spec presents an empty pad

An input source nothing maps from is only a warning (`:322-330`), but
for a buttons or buttons+sticks source `checkCaps` then demands "at
least one mapped button" (`:354-360`) and returns `"none of its
mapped buttons"` for every possible node. Probe: an unused required
buttons source (the default `required`) parses, `--check` exits 0
with the warning, and at runtime `scan()`'s gate — present only when
every required source is open — can never be satisfied, so Thimsy
Gamepad never appears and the only trace is the startup warning and a
rejection line per scan. A sticks-only unused source has the opposite
shape: no button check applies, so it binds, is grabbed and hidden,
and contributes nothing. The same missing floor at the top level: a
`padd` spec with `"sources": [], "buttons": []` parses warning-free,
the required gate is vacuously true, and padd presents a pad with
only the layout's unconditional `ABS_X`/`ABS_Y` (plus merge-room's
standard set) and no hotkey. The schema sets no `minItems` either, so
nothing upstream catches a device file whose pad section was emptied
or whose buttons were moved to another source. Making a required
source with no mapped buttons or axes (rumble and pass-through
excepted) a parse error, and requiring at least one input source for
producer `padd`, turns both into `--check` failures where the author
can see them.

## Low

### 3. The parser is laxer than the schema it reads, and `--check` inherits the gaps

Several schema constraints have no parser counterpart, and the typed
JSON reads default silently on a type mismatch (`asBool`/`asInt`/
`asString` return the default for a non-matching type). Probe, all
accepted with at most an unrelated warning: `"required": "false"`,
`"grab": "false"` and `"hide": 0` all become true — the opposite of
what the author wrote, for the three flags that decide waiting,
grabbing and hiding; `"face_buttons": 5` and `"face_layout": "sega"`
are stored unchecked, and an unknown layout silently takes the Xbox
face tag in `faceTagFor`; a non-string button `label` becomes `""`.
Unknown properties are ignored everywhere, so a typo in an optional
section (`"triggres"`, `"hotky"`) drops sticks, triggers, rumble or
the hotkey with no error and no warning, where the schema's
`additionalProperties: false` would reject it; source ids are not
checked against the schema's pattern, and calibration values are not
checked against its `minimum: 0` for deadzone/fuzz/flat (a negative
deadzone is clamped away in `resolveRange`, a deadzone larger than
the range makes a permanently dead axis, and `min > max` makes the
range invalid so raw values pass through clamped — all silent). The
catalog/import tooling validates shipped device files against the
schema, so this is a second-line gap: it bites when a device file is
hand-edited on a device, generated by a new tool, or checked only
with `thimsy-padd --check`, which is exactly the gate the padd
Makefile presents as the device-file check. It also cuts the other
way for dead fields: `faceButtons`, `quitCombo` and `ButtonMap::label`
are parsed (and `quit_combo` entries validated, so a bad one fails
the load) but have no consumer anywhere in the tree — the schema
itself says `quit_combo` has not been read since STAGE-2 — and
`pad.labels` is not read at all.

### 4. The same source axis can be mapped twice, and stick pairs are not checked as pairs

Duplicate button mappings are a parse error (`:211`), and axis
*targets* used twice are a parse error (`:222-229`), but axis
*sources* are never checked. Probe: one stick whose `x` and `y` both
read `ABS_X` (to `ABS_X` and `ABS_Y`) parses warning-free, so one
physical axis drives both outputs and the stick moves on a diagonal;
a stick axis and a trigger reading the same source code is the same
shape. The pair is not validated either: `x` to `ABS_RY` with `y` to
`ABS_RX`, or a `"left"` stick targeting the right stick's axes, is
accepted — `readAxis` checks each target against the allowed set
(`:140-142`), never that the two halves of a stick agree. Some of
this could be deliberate flexibility for rotated hardware, but the
button side of the same file treats a twice-mapped source as an
error, and nothing documents the axis side as intentionally freer.

### 5. `KEY_RESERVED` and a d-pad direction are accepted as the hotkey; Back rejects the d-pad but neither rejects code 0

`readPadButton` accepts any known `KEY_*` (`:120-126`), including
`KEY_RESERVED` (0) and `KEY_UNKNOWN`. Probe: a button mapped to
`KEY_RESERVED` becomes a `KeysKey` target with code 0 declared on
Thimsy Keys, and `"hotkey": {"button": "KEY_RESERVED"}` parses with
`hotkey == 0` and no unmapped warning when a button targets it — a
function button that can never fire (Router's exemption test is
`hotkey > 0`, and no node emits code 0 as a press). Back is stricter
in one direction and not the other: a d-pad Back is rejected
(`:271-273`), but a d-pad *hotkey* is accepted even though its target
kind is `Hat`, so it is folded into `ABS_HAT0X/Y` and the key hook
never sees a `BTN_DPAD_*` edge for Chords to match. Relatedly,
`button`, `back` and `fallback: "back"` may all be present together
(the schema's `anyOf` permits it and the parser sets both `hotkey`
and `backFallback`), although the schema describes the fallback as
"the device has no function button" — Chords then treats both Back
and the named button as function buttons. Each is a one-line check
in the hotkey block; together they are the difference between a
device file that cannot work failing `--check` and failing on the
device.

### 6. Ambiguous matches are resolved by file order, with no warning

`pickSource` returns the first untaken source whose match and caps
fit (`:372-387`); there is no specificity ranking and no parse-time
check for overlapping matches. Probe: two required sources with
identical matches parse warning-free — with two identical nodes both
bind (a legitimate twin-node setup), but with one node the second
required source never opens and the pad never presents, with no
diagnostic naming the ambiguity. The subset shape is quieter: a
name-only source listed before a name+vendor source for the same node
name takes the node the second source was written for, provided
`checkCaps`' any-one-mapped-button test passes, and the caps test is
weak enough (one mapped code present) that it usually will. This is
distinct from the `main.cpp` review's spoofing finding (a hostile
same-name device); here both sources are the author's own, and a
warning when one match is a subset of another — or preferring the
match with more fields given — would make the binding the one the
file describes.

## Cleared

- Identity and duplication checks that do exist are exact: source
  ids, `(source, code)` button mappings, axis targets, unknown
  source ids/codes/roles/producers, match `bus`/`vendor`/`product`
  range-checked to 16 bits, and `matches()` compares every given
  field exactly (names case-sensitively), with `phys`/`uniq` optional
  only when absent, not when empty.
- `targetFor`'s ranges are sound for every code `readPadButton` can
  produce: no `KEY_*` name in `InputCodes.inc` falls inside the
  `BTN_MISC..KEY_OK` or `BTN_TRIGGER_HAPPY` ranges, the d-pad range
  is tested first, and numeric code strings are not accepted by
  `keyCodeByName`/`absCodeByName` (a `KEY_`/`BTN_`/`ABS_` prefix is
  required), so no truncation through the `uint16_t` casts is
  reachable from the parser.
- Calibration cannot overflow or divide by zero downstream:
  `resolveRange` clamps the centre into the range, floors a negative
  deadzone at 0, and `scaleStick`/`scaleTrigger` do their arithmetic
  in int64 with span checks — the finding above is silent wrong
  behaviour, not memory safety. The probe run was ASan/UBSan-clean.
- The Back conversion rewrites every button targeting Back from
  `KeysKey` to `PadKey` and warns when nothing targets Back or the
  hotkey (pass-through excepted — that exemption is the Merger
  review's finding, not re-raised); `back == hotkey` and a fallback
  without Back are parse errors, as `BackErrors` pins.
- `loadPadSpec` fails closed: unreadable file, JSON syntax error and
  parse error all return false with the path prefixed, and `main`
  exits 1 before constructing the daemon; warnings are printed, not
  swallowed. `parsePadSpec` builds into a local and only assigns
  `*out` on success, so a failed parse leaves the caller's spec
  untouched (warnings are likewise only assigned on success).
- Shared-core/seam shape: the file is pure parsing and matching over
  `thimsy::json::Value` and `InputCodes` names, with no I/O beyond
  `loadPadSpec`'s file read and no platform detail — the one seam
  smell is the schema/parser divergence in finding 3, where the same
  contract is stated twice and only one copy is enforced at runtime.

## Gaps

- Probe driver compiled the base file with the real `InputCodes.cpp`
  and libthimsy JSON reader (ASan/UBSan, clean); the shipped
  `padspec_test.cpp` suite was read, not rerun, and the full padd
  `make check` (including its `--check` loop over board device
  files) was not run.
- No device run: real node caps, grab/hide behaviour, FF upload
  failure on a combined source, and the required-gate presentation
  path on hardware are unverified here; the `main.cpp`/`Merger.cpp`
  consequences are read from those files at base.
- Shipped-spec coverage is the four specs `padspec_test.cpp` loads
  plus the board device files visible in the tree; generated device
  files for other boards were not each parsed against the findings.
- Tip delta taken from diff (`PadSpec.cpp` unchanged, `PadSpec.h`
  +11/−3 for `playerVersion`/`usbInterface`); tip consumers of the
  new header fields were not re-reviewed.
