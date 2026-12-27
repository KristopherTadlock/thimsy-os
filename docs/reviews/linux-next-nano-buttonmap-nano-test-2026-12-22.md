# Adversarial review: `nano/test/unit/NanoButtonMapNano_test.cpp`

Queue base `373eaef6` (643 lines, 19 tests). At linux-next tip
`fe5b0e7a` the file differs only by the DraStic-removal edits (header
comment, the `drastic` profile row, one test name); every finding
below stands at tip. Review only; no fixes.

Dedupe: the `NanoButtonMap.cpp` review (Linux virtual-pad seam,
vid:pid identity), the `NanoButtonMap_test.cpp` review (drift guards
skipping in CI, no compiled `NanoMenuButtonMap.cpp` test, layout/
golden Soong-only), and the arcade/readers/layout test reviews are
already filed. Sibling coverage in `NanoButtonMap_test.cpp` (two-%s
and numbered-slot translation, migrate-all-face-taken, axes-only
triggers) is credited, not re-filed. Below is what this file itself
fails to pin.

Run evidence: compiled from a `git archive 373eaef6` extract (unit
closure from `nano/build/unit-closure.txt`, compat/libbase stand-ins,
gtest stand-in) with ASan+UBSan against repo fixtures and the repo
`nano/ps3xmb` overlay: **19/19 passed**. Six mutation/data probes
stayed green; one (launch-file stamp check removed) went red, as it
should. CI wiring is genuinely good: `tests/unit/test_nano_units.py`
builds and runs the whole program twice (`bmapcore`, `bmapnano`),
skipping only when OpenSSL/zlib headers are absent.

## Verdict

Exact where it looks — the built-in pad's buttons against a fixture,
the chord keycode against the shared PhoneWindowManager cases,
gammapad/swap collision arithmetic, Disc Swap taking/migration,
menu/over-app context resolution, the launch record and its
long-path file, and every retropad label/chord row being
translatable. The weakness is floors and dialects: the fixtures and
row sets it checks can shrink, swap, or lose members without going
red, and several identity/failure shapes are presented in exactly
one form.

## Medium

### 1. The cross-language chord cases have no floor or schema

`ChordKeycodeSameCasesAsPhoneWindowManager` (`:176-190`) asserts
only that `button_map` is a non-empty array. Deleting 16 of the 17
cases from `test/fixtures/devkeys/cases.json` stayed green
(probe-verified). A case missing fields is silently defaulted:
`getBool`/`getString` return false/"" and `strtol("")` is 0, so a
malformed case can pass against `want` 0; the case `name` appears
only in the failure message. This fixture is the contract with
PhoneWindowManager's `ThimsyDeviceKeys.buttonMapKeycode` — the one
place shrinkage must be loud.

### 2. The pad-table comparison is partial

`TableIsTheBuiltInPad` (`:124-142`) compares the fixture against
`pads.json`'s front entry for id, vendor, product, and each button's
phys/label/evdev/android — but axes by size only, and `name`,
`drawing`, `motionSensor`, and each button's `gammapadLinux` not at
all. Mutating the shipped `pads.json` axis code to 999, renaming the
pad, and flipping `motionSensor` together stayed green
(probe-verified). The fixture is a hand copy, so uncompared fields
drift in either direction silently. `specs()` having exactly the
one built-in entry is also unasserted beyond `front()`.

### 3. `EveryChordRowIsTranslatable` pins translation, not the rows

The test (`:622-643`) asserts each action translates and that keys
mentioning Volume/Start/Hold change under the marker. Swapping the
Start/Select rows (Applications on Select) and deleting the
Brightness row together stayed green (probe-verified). Row count,
order, and the actual keys are unasserted; the `actions` map omits
`disc_next`, so the Next disc row is never generated, and
`ReaderEnv` is default-constructed, so property-driven rows
(hotkeys disabled, custom buttons, combo, bindings off) are one
dialect.

### 4. Retropad-label exemptions swallow real labels

`EveryRetropadLabelIsTranslatable` (`:580-620`) exempts any label
with no lowercase letter as "printed" and any label starting with
an anchor-like prefix (`btn-`, `dpad`, `stick-`, `c-`, `key-`,
`rpad`, `touch`). Changing a shipped label to an untranslatable
uppercase phrase ("LOW BATTERY WARNING") stayed green
(probe-verified); a new anchor-prefixed word label would too. The
only floor is `words >= 30` over a deduplicated set, so losing
labels wholesale is green, and the per-label oracle is weak:
`t != l` and `t[0] == '<'` passes a partially translated string.

## Medium-low

### 5. `takeButton` is presented with exactly one holder

Every case asserts `out.size() == 1` (or empty). Making
`takeButton` stop after the first holder (`break` after the push)
stayed green (probe-verified). With pre-existing duplicates — two
hotkeys and the map all on the south button — a probe shows all
three displaced rows are given the same replacement (`BUTTON_R1`),
so the "no two hotkeys share a button" invariant is not restored;
the suite neither pins nor excludes that shape. Negative row index
and the all-face-buttons-held fallback (give `NONE`) are likewise
unpresented.

### 6. History recency boundary and shapes are sampled

`historyMtime >= launchTime` counts a same-second history as newer;
changing `>=` to `>` stayed green (probe-verified) — the suite
presents 1200 vs 1000 and 900, never equality. The `history()`
helper is one dialect (two well-formed items); first item missing
`core_path`/`path`, `items` not an array, escaped paths, and a
newest entry that is not first are unpresented. Malformed history
is only truncated JSON and an empty array.

### 7. The long-launch-game file is one dialect

`LongLaunchGameComesFromTheFile` presents the exact
`"<time>\n<rom>"` shape and stamp mismatches. A probe shows a
trailing newline or extra line becomes part of `launchRom`
(`"/sdcard/g.chd\n"`, `"/sdcard/g.chd\nextra"`), and a stamp with a
trailing space is accepted for the file while `launchTime` parses
to 0 — the two halves of the record disagree. CRLF, an empty rom
after the stamp, and a rom containing a newline are unpresented.

### 8. Pad identity and profiles are presented in one shape each

`ModelPerDevice` covers built-in, virtual, real-Xbox, no-device,
and unknown — but not the virtual device with an empty spec list
(probe: falls through to a generic Xbox model, south evdev 304,
label "A"), duplicate spec entries, a name override on a known
spec, or vendor-only/product-only ids. The `profiles()` list is
hand-invented (including a `"*"` fallback) rather than read from
the shipped `mods/hotkeys/*.json`, so context resolution is tested
against a profile set production may not have.

## Low

### 9. No count floor; the harness names 6 of 19 tests

Deleting a whole test (e.g. either Disc Swap test or a Translate
test) leaves the program green, and `test_nano_units.py` asserts
only five named tests in `bmapnano` plus one in `bmapcore`.
`cat()`/`specs()` cache behind statics with `EXPECT_TRUE` inside
the initializer, so a catalogue load failure is recorded once and
every later test runs against the empty result; `slurp` of a
missing file returns "" silently.

### 10. Menu/over-app contexts: one dialect per branch

A game row without `gameEmu`, a recent row with an unknown package,
a standalone whose `launchApp` is empty (started outside Nano with
no record — only the mismatched-app shape is presented), and
browser detection beyond two packages (Brave in menus, Fulguris
over-app) are unpresented.

## Cleared

Gammapad/swap collision arithmetic in both directions, Disc Swap
taking and migration order, off/`NONE`/`OFF` handling, the
launch-record precedence (record over `launch_core`, plain-app
clearing, Quick Resume fallback, junk `launch_time`), stamp
mismatch rejection (removing the check goes red), format-string
translation with translated arguments, and composed-text splitting
by `·`, `/`, and `+` are all pinned exactly.

## Gaps

Host run from an archive extract, not the Makefile/CMake/Soong
builds; named mutations only, not exhaustive. PhoneWindowManager's
side of the devkeys cases was read as fixture data, not executed.
No device run; catalogue/profile production loading
(`NanoMenuButtonMap.cpp`) is outside this file and already filed.
