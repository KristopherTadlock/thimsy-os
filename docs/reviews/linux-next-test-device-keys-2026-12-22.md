# Adversarial review: `tests/unit/test_device_keys.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (486 lines, 27 tests: Table 3,
KeyLayouts 2, JavaResolver 17, ChordHoldWiring 5). At current
linux-next tip `3f3bc53d` the file differs in two comments only
("Nano and drastic-nano" → "Nano", the DraStic-wrapper removal);
all findings stand at tip. Deduped against PR #160: the
`test_gammapad.py` review filed wiring-text-counted-not-reachability
and AOSP-skip shapes for that file, the `test_romseed.py` review
hunk-text pins and hand-list censuses there, and the
`test_controls_linux.py` review text-identity joins there — cited,
not re-raised. Below is this file: what its 27 tests actually pin
about `mods/device-keys.json`, the Java resolver parity with Nano,
and the PhoneWindowManager chord wiring.

Evidence: base extract (the test, `tests/`, `mods/device-keys.json`,
the Cube key layout, `tools/nano-tree/nanotree`) run here: Table
3/3 passed, KeyLayouts 2 skipped (no AOSP tree), JavaResolver 17
skipped (no javac here; with a JDK but no AOSP tree the same class
skips on the missing `org.json`), ChordHoldWiring errored in
setUpClass for want of the patch series in the extract. Table-shape
mutations below were run against the Table class in that extract.
The Java resolver, Nano's C++ resolver and PhoneWindowManager were
not run; their behaviour is assessed from the fixtures, the
`DeviceKeysCheck.java` harness and the table.

## Architecture verdict

The centre is right and unusually well aimed: the shipped table is
shape-checked where it lives, the Cube entry is pinned to the keys
Thimsy always used and to its key layout, and the Java resolver is
not reimplemented in Python but compiled from the patch's own
`ThimsyDeviceKeys.java` and run over Nano's own fixture cases, so
the two resolvers are held to the same inputs and expected outputs
— including back/function release and hold, the Button Map Button
keycode, the hotkey combo and its chord, trigger-pad buttons, and
the fn-hold/armed-press decisions. The real table gets a case per
device (29 cases, 20 devices plus default), each pinning the
resolved id, linux/android function keys, gamepad-only flags, back
linux codes, shared-back, home-function and prompt. Weaknesses are
the skip shape (most of the file does not run without an AOSP
tree), identity at the hand-edited joins (the table validator
accepts spellings the resolvers will silently ignore or misread),
and optional-field coverage that is thinner than the field list
suggests.

## Medium-high

### 1. 19 of 27 tests skip without an AOSP tree, including in CI quick; no floor

`JavaResolver.setUpClass` sets one `build_error` for three
different absences — no javac, the patch carrying no
`ThimsyDeviceKeys.java`, or no `libcore/json` org.json in the AOSP
tree — and every one of the 17 tests then skips on it, including
the ones that need no Java at all in principle
(`test_every_device_has_a_prompt_case`, `test_home_function_devices`
read only JSON fixtures). Both KeyLayouts tests skip the same way:
the GammaPad 02fd layout genuinely lives in AOSP, but
`test_button_map_pad_matches_the_rg_cube_layout` reads
`pads.json` from the AOSP path although the repo carries the same
file at `nano/ps3xmb/buttonmap/pads.json`, so the pads↔keylayout
tie-out never runs in a plain checkout or CI either. What always
runs is Table (3) plus ChordHoldWiring (5, patch permitting). There
is no skip floor and no test-count/name pin, so the Java parity
suite can shrink or vanish from a run — a renamed fixture section,
a patch section that stops matching `shipped_text`, an AOSP tree
synced without libcore — and the run stays green on the remaining
eight. The misleading half: when the resolver is missing from the
patch but org.json exists, the skip reason still says "no AOSP
tree", sending the reader to the wrong absence.

### 2. The table validator accepts the spellings that silently change meaning

`test_shape`/`check_key` check the fields they know and ignore
everything else, so hand-editing errors in `device-keys.json` pass
exactly where a resolver would drop them. Probe-verified green
against the Table class: a typo'd `fallbak: "back"` (the device
silently loses shared-back), a typo'd match property
(`ro.product.vendor.modle`, the device never matches on hardware
while its fixture case, written with the same typo, still
resolves), an empty want list (`{"ro.product.vendor.model": []}`
— the inner loop simply never runs), a duplicate function key, a
back key identical to the function key (same linux code and
android name), `linux: true` (bool is an int subclass, in range),
`version: true` (equals 1), non-string `name`/`verified`, and a
duplicate `"version"` key in the raw JSON (2 then 1; `json.load`
keeps the last, and nothing checks the raw text the two resolvers
parse with their own JSON readers). Unknown fields at every level
— entry, key, top level — are likewise unexamined, so `soc`-style
documentation and a misspelled load-bearing field are
indistinguishable to the validator. The android name is checked
for shape only (`^[A-Z][A-Z0-9_]*$`, not `KEYCODE_`-prefixed): a
typo'd `BUTTON_MOD` passes Table, and only the fixture cases stand
between it and PhoneWindowManager seeing a name no keycode table
has — for back keys that fixture cover is thin (finding 4).

### 3. Reachability of a device entry is one fixture case, not the match order

Only the Cube's position is pinned (`devices[0]`, "nothing can
match before it"). For the other 19 devices nothing checks that an
earlier entry's broader match does not shadow a later one, beyond
the single props set each fixture case happens to present: a case
can distinguish two entries with a prop the real device also
reports differently, and the shadowed entry still resolves in the
fixture. Probe: appending a copy of `anbernic-t820` under a new id
with only its broad second alternative
(`ro.board.platform=ums9620` + manufacturer) — fully shadowed by
the original — passes Table; it would be caught only if someone
also wrote its fixture case, and `test_every_device_has_a_prompt_case`
requires a case per id but resolves the prompt through
`by_id.get(case["id"], doc["default"])`, so a case with a typo'd id
is checked against the default entry's prompt and the missing
device is reported only as a set difference with no name attached
to the typo. Duplicate cases for one id, and a case for a
nonexistent id whose prompt matches the default's, both pass.
Match values are likewise one dialect: only a trailing `*` prefix
star is validated, but nothing ties the property names to the set
the resolvers actually read, and an alternative that can never
fire (empty want list, finding 2; a prop no build sets) is
indistinguishable from a live one.

### 4. Optional fields are checked only where a case remembers to state them

`check_cases` always compares the six `FIELDS`, but
`back_android`, `home_function`, `function_prompt` and
`stick_clicks` only `if f in case`. In the shipped fixtures that
is: `back_android` in 5 of 29 real-table cases and 0 of 17 Nano
cases, so most devices' back android names are pinned by nothing
but the shape regex; `stick_clicks` in 0 of 29 real-table cases
(no shipped device sets it false, and a resolver that inverted it
would be caught only by the 4 Nano cases that state it);
`home_function`/`function_prompt` are complete (29/29, 17/17) only
because two other tests require them. The harness emits all ten
fields every time, so the optionality is purely the fixture's
choice, and a new resolved field added to both resolvers and the
harness would be compared nowhere until a case states it. The
same shape recurs in the section tests: `hotkey_combo`,
`combo_step` and `fn_hold` carry count floors (≥10, ≥10, ≥15),
but `back_release` (11), `function_release` (14), `function_hold`
(4), `button_map` (17, `assertTrue` only), `combo_other_buttons`
(2), `trigger_pad_button`, `armed_press` and `fn_hold_home` have
none, and `test_combo_other_buttons` zips cases with results
without a length check, so a harness that returned one list for
two cases would pass on the first. Sections the Nano fixture
carries that this file never reads (`ra_combo` 22, `chords` 28)
are parity the docstring's "the same fixture cases" does not
cover on the Java side.

### 5. Key-layout pins are existence of a line, not the layout's meaning

`test_rg_cube_keys_unchanged` requires the three exact lines to be
present in the Cube `.kl`; probe-verified, appending conflicting
`key 68 HOME` / `key 158 HOME` lines after them still passes,
although a later mapping is exactly the kind of edit that changes
what PhoneWindowManager sees. The GammaPad test is the same shape
(one regex over the AOSP file). `test_button_map_pad_matches…`
parses the `.kl` into dicts — duplicate codes last-wins, silently
— matches `key` lines by prefix (trailing flags ignored), reads
only hex `axis 0x…` lines, and then checks the subset direction
only: every pads.json button/axis must match the layout, but
layout keys/axes with no pad entry are unexamined, only `pads[0]`
is read (later pads in the file are unchecked), and the south
button is the first `phys == "south"` found. So the tie-out proves
the built-in pad agrees with one reading of the layout, not that
the layout the device ships maps those codes to those keycodes
and nothing else.

## Medium

- **The harness is part of the subject.** `DeviceKeysCheck.java`
  reimplements pieces of the composition it feeds: fn-hold's
  "summon takes the hold" (`owned = true` on a raising chord),
  combo_step's held-pair derivation and same-pair test, the
  keycode table for combo keys (six names, everything else −1).
  A divergence between that glue and PhoneWindowManager's real
  glue is invisible here; ChordHoldWiring pins some of the real
  glue by substring, but the two are never run against each other.
  Props are read with `optString`, so a non-string prop value in a
  case is coerced rather than rejected, and a missing `props`
  object resolves as the empty set.
- **Malformed-table cover is four spellings.** `""`, `"{"`, `"[]"`,
  `"null"` must fall back to the Cube builtin, asserted on three
  fields only (id, function_linux, shared_back). Valid JSON of the
  wrong shape — `{"version": 2}`, `{"devices": {}}`, a device
  entry missing `match`, a table file that does not exist — is
  unpresented, as is a table that parses but whose entries the
  Java and Nano resolvers would read differently (the duplicate-key
  and empty-want shapes of finding 2 are exactly that class).
  `test_no_table_is_the_rg_cube` pins more fields but still not
  `back_linux`/`stick_clicks`.
- **`prompt_of` is a third implementation.** The Python reading of
  the prompt rule is compared against the fixture, and the fixture
  against Java, so parity is transitive only where both comparisons
  run — and the first runs in a class that skips without Java
  (finding 1), while `test_prompts_are_printed_names` runs always
  but only against `prompt_of` itself. Its edges differ from a
  resolver's plausible reading: an entry with `"function": []`
  yields "Anbernic" and fallback-back with `"back": []` yields
  "Back" by construction here, unpinned against either resolver;
  the first key with a prompt *or label* wins, so a long label on
  the first key shadows a short prompt on the second. The PROMPT
  regex bounds characters (1–10, no space/slash/parens), not
  rendered width or script.
- **ChordHoldWiring is hunk text.** `section_post` reconstructs
  PhoneWindowManager from the patch's `+`/context lines, so the
  pins prove presence and first-occurrence order in the hunks, not
  reachability in the composed file: `pm.index(...)` finds the
  first spelling (a comment carrying the same text would satisfy
  the ordering), the helper body is sliced to the first
  four-space `}`, and `assertNotIn("mNanoChordArmed = false;",
  body)` covers that slice only. Counts are pinned for two summon
  calls and the three `nanoFunctionOverApp` uses, which is the
  strong part; the screen-swap guard is "the last guard spelling
  before the property set", not that the guard governs that set.
  If the patch section disappears the class skips; if the patch
  series itself is absent, setUpClass errors rather than skips
  (observed in the extract), so the failure shape differs by which
  absence it is.
- **Build shape.** The Java compile takes org.json from whatever
  AOSP tree is present, unpinned against the shipped libcore, with
  four hand-written annotation stubs; a javac failure raises in
  setUpClass (all 17 error, and the temp work dir is left behind
  because tearDownClass does not run), while every other absence
  skips. Each section test re-runs the whole `DeviceKeysCheck`
  over all sections, so one section's crash fails unrelated tests
  and the suite pays the JVM start per test; `resolve()` parses
  stdout as pure JSON with the default 120 s timeout.
- **Cube pin is exact but narrow.** Function/back tuples, fallback
  absence, one match alternative and first position are pinned;
  the Cube's other two match alternatives, its `name`/`verified`,
  and the default entry's keys (the fallback every unknown device
  gets, including the HOME third function key) are shape-checked
  only — the default's prompt is pinned ("Function"), its key
  list is not, except through the builtin-fallback tests which
  assert the *builtin*, not the table default.

## Cleared

- The parity design itself: compiling the patch's resolver rather
  than a copy, running Nano's cases rather than a Python
  re-derivation, and requiring a fixture case per shipped device
  are the right joins, and where they run they are exact
  (field-by-field, step-by-step, with case names in messages).
- `check_cases` length-checks before zipping; combo/hotkey/fn-hold
  floors exist where the authors added them; trigger cases cover
  vendor/product/injected/key identity in all four directions and
  pin the held keycodes [313, 314] beside them.
- Table shape does catch: duplicate device ids, id spelling,
  empty match list, non-`ro.*` props, interior `*`, fallback
  values outside {none, back}, fallback-back with no back keys,
  linux codes outside 0–0x2FF, `KEYCODE_`-prefixed android names,
  empty labels/prompts, and a prompt that is a description rather
  than a printed name (renaming `prompt` to `promt` on the t820
  entry fails, because the label "Anbernic / Home" then becomes
  the prompt and breaks the regex).
- ChordHoldWiring's count pins (one Applications summon, one
  ButtonMap summon, three hold-home reads, no armed-chord-home
  spelling) are exact as far as they go.

## Gaps

Static review plus the extract run and Table mutations above; no
javac/AOSP tree here, so the 17 JavaResolver tests and both
KeyLayouts tests were not observed passing, and whether CI's
quick run has a JDK (it still lacks the AOSP org.json either way)
was assessed from the skip conditions, not a CI log. The Java and
Nano resolvers' handling of the malformed/duplicate/empty-want
table shapes is by construction from the validator and harness,
not observed; PhoneWindowManager composition beyond the pinned
substrings was not traced. Tip assessed by diff (two comment
lines). Extract cleaned up.
