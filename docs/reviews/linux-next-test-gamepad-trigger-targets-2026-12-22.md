# Adversarial review: `tests/unit/test_gamepad_trigger_targets.py`

Reviewed at queue base `373eaef6` (435 lines, 16 tests: 3 `Rules`, 13
`Wiring`; the Java harness inside carries 114 `check(...)` calls).
Current `origin/linux-next` tip when checked: `6ec58779c`; the file
changed there in exactly two lines (the no-pad DS4/Xbox-360 identity
expectations flipped to `false`, "identity ignored (padmerge56 Q3)"),
and the tip version passes 16/16 against the tip patch series. The
findings below stand at tip except where the identity fallback is
mentioned. Review only — no fixes.

Evidence: read the file, the subject it exercises
(`GamepadTriggerTargets.java`, 389 lines, extracted from the patch
series; `TriggerThreshold.h`), the call sites in the patch
(`GamepadRemapDialogFragment`, LineageParts/TvSettings
`GamepadSettings*`, `GamepadTestFragment`, Toolbox), and
`tests/util.py` / `test_screen_arrangement.py` (`new_file`,
`section_post`, `shipped_text`). Ran the suite at base in an extracted
tree (tests + `tools/nano-tree/nanotree` + `patches/thimsy`, JDK 17):
**16/16 pass**. Mutation-probed the wiring pins and skip shapes on
copies of the extract (below). No AOSP tree, no device run; whether
the two apps' `Android.bp` srcs actually pick up the new helper file
could not be verified from the patch (no `Android.bp` section for
either app), and the TvSettings copy is never compiled — mitigated by
the exact-equality-modulo-package-line pin, which is genuinely strong.

Dedupe: the generic "whole class skips without a JDK/AOSP tree, no
floor" shape was already filed in the `test_back_hold.py` and
`test_device_keys.py` reviews; finding 4 keeps only what is specific
to this file. gammapad's own trigger behaviour (step 2t drop,
btn_axis parsing) belongs to the `test_gammapad.py` review and is
cited, not re-raised.

## Verdict

The centre is genuinely pinned: capture/press/release boundaries
(50% / 37.5%, both trigger aliases, left-wins), the btn_axis rule
string algebra, the sysfs capability-bitmap word order, live-pad-wins
precedence over switch and identity, a thorough `digitalTriggers`
table (octal/hex/sign/overflow/junk), the two helper copies held
identical, and the threshold constants regex-pinned against
`TriggerThreshold.h`. A helper mutation (`PRESS` 0.5 → 0.6 in both
copies) is caught twice. The false confidence is at the seams: the
harness calls the helper with correct arguments in isolation, while
the wiring half pins substrings — so argument order, inversion, and
even commented-out wiring all pass — and the constants that must agree
with gammapad/Nano (phys name, property name and read semantics) are
pinned on this side only. No critical; several medium.

## Medium

### 1. Wiring pins don't pin call-site arguments: swapped axes, inverted verdict, swapped vid/pid all pass

The harness proves `captureSource(lt, brake, rt, gas)` and
`padTriggerKeys(root, digital, vid, pid)` behave when called
correctly; the wiring tests then check only that the call exists.
`test_remap_capture_takes_a_trigger_pull` pins
`GamepadTriggerTargets.captureSource(` and each
`event.getAxisValue(MotionEvent.AXIS_*)` line separately, not their
order; `test_remap_targets_are_trigger_axes` pins
`axisTargetsFor(source, keys)` but not how `keys` is computed;
`test_analog_only_is_read_from_the_live_pad` pins the first two
`padTriggerKeys(...)` arguments and stops before vid/pid;
`restoreOnStop(isRemoving(), mListening,` leaves the remaining three
arguments unpinned. Mutation probes on the extract, each leaving the
named tests green:

- capture call site reordered to `(RTRIGGER, GAS, LTRIGGER, BRAKE)` —
  a left pull would capture as source 313 and vice versa;
  `test_remap_capture_takes_a_trigger_pull` passes.
- `final boolean keys = !padTriggerKeys();` in `triggerTargets` —
  the analog-only pad would be offered the 312/313 key targets and
  denied the axis targets, exactly inverted;
  `test_remap_targets_are_trigger_axes` passes.
- `device_vid` / `device_pid` swapped in every `padTriggerKeys()`
  wrapper in the patch; `test_analog_only_is_read_from_the_live_pad`
  passes (at tip the identity is ignored, which defuses this one
  there, but the pin shape is the same).

### 2. Substring/count pins are satisfied by dead code and see only the patch hunks

`text()` is `new_file(...)` or `section_post(...)`: for the modified
upstream files (remap dialog, both settings pages, test page) the
pins search only the post-image of the patch's hunks, not the shipped
file. So every `assertNotIn` (`"L2 (312)", "R2 (313)"`,
`digitalTriggers()`, `getBoolean(...PROP_DIGITAL_TRIGGERS`,
`mRemaps.put(mCapturedEvdevCode`) is a statement about the hunks, not
the file — an unfiltered target list elsewhere in the shipped page is
invisible. And presence pins don't distinguish live code from dead:
commenting out the first
`final List<Integer> emitCodes = GamepadTriggerTargets.keyTargets(...)`
line in the patch (substring and count unchanged) leaves
`test_settings_pages_offer_no_trigger_key_target` green. The
`count == 4` `ruleSources` pin likewise doesn't identify which four
lists (global combo, per-app combo, mouse combo, mouse buttons) are
filtered — a fifth filtered list plus an unfiltered mouse-button list
in a different shape keeps the count at 4.

### 3. Constants that must agree with gammapad/Nano are pinned on this side only

- `PAD_PHYS = "gammapad-virtual"`: the harness hardcodes the phys
  strings it creates, and nothing pins the value against gammapad's
  definition — which is not even in the patch series (the
  `VirtualGamepad.cpp` section is a delta; the phys literal lives in
  the AOSP tree). If gammapad renames the phys, `readPadKeyCaps`
  silently never matches and every page falls back to switch/identity
  — offering dead 312/313 targets on the analog-only pad (or hiding
  live ones) with this suite green.
- `PROP_DIGITAL_TRIGGERS`'s value and its read semantics: the test
  pins the helper's reimplementation of `GetIntProperty(..., 0) != 0`
  against a table, but nothing pins that gammapad still reads it that
  way (patch `GamepadManager.cpp` does today) or that Nano's
  `virtualPadTriggerKeys` still agrees. A switch to a boolean reader
  on either side makes `"2"`/`"true"` diverge between pad creation
  and the pages, uncaught.
- `"gammapad-triggers"` / `"Thimsy Trigger Keys"` are pinned in the
  settings pages but not against gammapad's `kTriggerKeysPhys` /
  device name; `ABS_BRAKE`/`ABS_GAS` values and `FULL_PULL = 32767`
  are pinned as helper text, not against the kernel codes or
  gammapad's btn_axis value range (the parser side is
  `test_gammapad.py`'s territory; the agreement is nobody's).

### 4. Skip shapes specific to this file convert deletion into green

- `test_threshold_matches_gammapad` skips when the patch has no
  `TriggerThreshold.h` ("yet"). The header exists at base and tip, so
  the skip is now purely a deletion-mask: renaming the header in the
  patch series makes the test skip and the suite pass — the exact
  drift (pages' 50%/37.5% vs gammapad's 16384/12288) it exists to
  catch. Probe-verified.
- `test_toolbox_leaves_the_switch_and_marker` skips when Toolbox is in
  neither patch nor AOSP tree; and when an AOSP tree is present but
  the patch no longer touches Toolbox, `shipped_text` returns the
  upstream copy, where the `assertNotIn`s pass trivially.
- The behavioural half is a single test: with no JDK found, 1 of 16
  tests skips and all 114 harness checks vanish while the 15
  substring pins stay green (probe: `OK (skipped=1)`). The generic
  shape is deduped above; the concentration in one test is this
  file's.

## Low

### 5. Harness gaps around the live-pad read

`readPadKeyCaps` returns on the first `gammapad-virtual` node: a
second (stale) node, a matching node whose `capabilities/key` is
unreadable (returns `null` immediately rather than trying the next
node, so `padTriggerKeys` falls back to switch/identity), and
lexicographic node sort (`event10` before `event2`) are all
untested. A blank caps line yields `caps == ""`, which is not `null`,
so the verdict is "analog-only" with no fallback even if the switch
is on. Caps with only one of TL2/TR2 set (the `||` in
`padTriggerKeys`) is untested, as are `triggerKeyTargets(true)`,
`keepButtonUseful(312/313, true)`, `ruleSourceOk(313, ...)`, and
`digitalTriggers` shapes `"+0x1"`, tab-prefixed, and hex overflow
(`"0x80000000"` off / `"-0x80000000"` on).

### 6. Rule-string parsing asymmetries are untested

`withoutKey` matches the first field as a string, while
`triggerAxisRules`/`remappedOnto` parse ints: a stored
`"0304:10:32767"` (or `"+304:..."`) is recognised as 304's trigger
rule but survives `btnAxisForTarget`/`btnAxisForKeyTarget` removal,
leaving duplicate rules for one source whose winner is gammapad's
lookup order. Duplicate entries for a key, `remappedOnto`'s
duplicate-`from` overwrite (`"305:304,305:306"` reports nothing onto
304), and `triggerAxisRules` ignoring the value field
(`"304:10:0"` and `"304:10:abc"` still produce a rule and the
`" = LT (axis)"` suffix, though one pulls nothing and the other is
malformed) are likewise unpinned. The pages write these properties
themselves, so reachability needs another writer (Toolbox defaults,
Nano, a hand-set property) — hence low.

### 7. Small honesty gaps

`check(name, got, want)` compares `String.valueOf` both sides, so
`null` vs `"null"`, `312` vs `"312"`, and `true` vs `"true"` are
indistinguishable — a helper returning the wrong type with the right
spelling passes. The harness's fake sysfs temp directory is never
deleted. The module docstring claims 312/313 are never offered as a
target for "axis_btn, combos, per-app remaps, custom actions", but
there is no axis_btn-specific pin (`axis_btn` appears only in the
docstring); coverage rests on the `emitCodes` counts, whose purpose
the test never identifies.

## What is solid

Exact boundary checks on both trigger aliases with left-wins
priority; hysteresis points; rule replacement/removal including the
prefix-match guard (`3040` vs `304`); bitmap word-order checks
including bit 64 and past-the-words; live-pad precedence over a
just-set switch and a foreign identity; the `restoreOnStop` truth
table; exact-string pins where they exist (`btnAxisForTarget(mBtnAxis,
source, -target)`, the settings `keyTargets(btnCodes, padTriggerKeys())`
forms, `keepButtonUseful(btn, padTriggerKeys())`); and the
one-helper-two-apps equality. Helper mutations are caught; it is the
wiring and cross-component seams that are not.
