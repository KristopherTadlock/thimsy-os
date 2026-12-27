# Adversarial review: `tools/nano-tree/tests/test_padcodes.py`

Date: 2026-12-22 · Review #481 · Review only, no fixes
Reviewed at queue base `373eaef6` (368 lines, blob `57867e96f`).
The file changed before the current linux-next tip `0d1b6b608`
(blob `1789295ce`, 365 lines, commit `e6ad616c7`): the consumer
list in `test_padd_and_nano_read_by_family` shrank (Mirror.cpp,
main.cpp and UinputSink.cpp dropped; Router's pattern changed)
and the docstring followed. `drivers.json` is unchanged base to
tip; `NanoPadStandard.h` changed in the players merge. Findings
below are the base file's and all stand at tip; the tip's smaller
consumer list is noted where it matters. No existing report or
commit for this file on the review branch and no Review #481 /
`test_padcodes` comment on PR #160 (absence-checked; review head
was `b35199bc8`, the Review #480 commit).

Evidence: full read of the file, `nano/NanoPadStandard.h`,
`nano/test/fixtures/padcodes/drivers.json` (14 rows) and
`nano/test/unit/NanoPadStandard_test.cpp` at base; the
`tests/run.sh nano` wiring (this file is discovered there, not in
`quick`). Verified on an exact-base extract under
`~/workspace/projects/` (the test, header, rows and the eight
consumer files): the suite passes 7/7, then fifteen mutations
were run against it; the green/red results quoted below are
those probes. The extract was cleaned up afterwards. No kernel,
AOSP or SDL source was re-read: the vendored lines are taken as
given, which is itself one of the findings.

Deduped against PR #160: the shared-cases review already filed
that fixture's family oracle defaulting unknown families to
Standard and positions being absent there; the merger-test
review already noted the remaining families are left to the
shared fixture; the evdev-source review already filed the
driver-name attribution deciding the family; the mirror-test
review already filed `padCodesOf` assignment being padclass's
test, not tied there. None of that is re-filed; the findings
here are about this file's own oracles.

## Verdict

The idea is the right one and the centre holds: one shared
fixture (`drivers.json`) run by Nano's C++ test, padd's
shared-cases test and this file, with the external truth
(driver mappings, AOSP layouts, SDL fields) vendored here in
the sources' own form so a crossed North/West cannot be
"fixed" by editing the header and the rows together — the
crossed-pair test and the driver-face check see to that, and a
header-only L1/R1 swap went red in the probes.

The weaknesses are at the edges of that centre: coverage can
shrink silently (thresholds below the actual counts, no pin on
the row set), several oracles are partial copies of the thing
they check (the header's keycode column, order, main/alt and
tokens are not read; the SDL/KL vendoring is a subset whose
identity fields are not tied to the row), and the consumer
check is name-presence in a hand-maintained list. It is a good
tripwire for the specific cross it was written for, and a much
weaker one for everything around it.

## Medium

1. **Coverage can shrink silently: thresholds, no row-set pin,
   no completeness.** The three count assertions are floors
   below today's counts (`checked >= 5` driver rows, actual 6,
   `:256`; `>= 7` KL rows, actual 9, `:273`; `>= 6` SDL rows,
   actual 7, `:290`), and nothing pins the row ids, their
   uniqueness, or each row's position set. Probes: deleting the
   whole `xbox-one-s-bt-legacy` row — the only XboxBtLegacy
   row — stayed green, as did deleting `hid-sony-ds3`, deleting
   five positions (L3/R3/Start/Select/Home) from the DS3 row,
   and duplicating the xpad-360 row verbatim. `test_rows_and_
   header_agree` only checks the positions a row happens to
   list, so a row can also quietly stop claiming a button.
   The C++ side has the same shape (`rows >= 10`), so the two
   do not cover each other. Pin the exact id set (or a count
   plus per-family counts) and the expected position set per
   family/row kind, and raise the floors to the actuals so a
   deletion is a deliberate, reviewed edit to this file too.

2. **The header oracle reads only half the header.**
   `header_tables` (`:201-212`) extracts evdev numbers and
   discards the rest of each Standard row: the `akey::` keycode
   and the `"BUTTON_*"` name are matched by the regex and thrown
   away, so `POSITION_KEYCODE` (`:190-193`) is checked against
   the vendored KL lines but never against the header it
   purports to mirror. Probe: swapping North/West's keycode
   name and `akey::` in `kStandardButtons` stayed green (the
   C++ test catches the name against the KL keycodes when it
   runs, but nothing anywhere checks the numeric `akey::`
   column, and this file exists for when builds are paused).
   The same partial reading misses: row order (tables become
   dicts by `Phys`, but `familyButton(codes, i)` is index-
   based and assumes the family tables are in
   `kStandardButtons` order — probe: swapping the XInput
   North/West rows, labels intact, stayed green); main vs alt
   (`code in table[pos]`, `:300`, accepts either — probe:
   swapping XInput Select's main 314 and alt 158 in the header
   stayed green, though `evdevOf`/`toStandard(alts=false)`
   treat them differently); and the phys tokens (the Python
   oracle hardcodes `"x"`/`"l"` at `:223`, the header's
   `padCodesToken` is never read — probe: changing the header
   token to `"xi"` stayed green; the C++ test pins the tokens,
   again only when it runs). Parse the whole row, assert order
   against `kStandardButtons`, distinguish main from alt
   (rows should say which they claim), and read the tokens.

3. **The consumer check is name-presence in a hand list.**
   `test_padd_and_nano_read_by_family` (`:332-368`) asserts
   regexes occur somewhere in eight named files. A match in a
   comment, a string or dead code satisfies it — probe:
   renaming every `toStandard(` call in Chords.cpp and adding
   `// toStandard(` stayed green — and it says nothing about
   the arguments, whether the result is used, or whether the
   same file also reads raw codes elsewhere. The list itself
   is manual: a new reader of pad codes is unchecked until
   someone remembers to add it, and the tip shows the list
   shrinking (Mirror/main/UinputSink dropped in `e6ad616c7`)
   with nothing recording whether those readers stopped
   reading codes or merely stopped being checked. This is the
   shared-core challenge in miniature: the family tables are
   shared, but "everyone goes through them" is asserted by
   enumeration. A sweep (no raw face codes / `BTN_NORTH`-style
   literals in padd and Nano's Linux input outside the header
   and tests, with an allowlist) plus keeping the named-call
   checks would invert the default.

## Medium-low

4. **Only face buttons are held to the drivers; the rest is
   circular, and phantom buttons pass.** `DRIVER_FACES`
   (`:66-71`) covers the four face buttons for four drivers.
   Every other position (L1/R1/L2/R2/L3/R3/Start/Select/Home)
   is checked only against the header table — the thing under
   test — plus whatever KL/SDL lines the row carries; rows
   with neither (xpad-third-party, DS3, thimsy-gamepad, both
   mirrors) have their non-face codes checked against nothing
   external. The Xbox-Bluetooth rows' driver strings
   (`microsoft`, `hid-generic`) are not in `DRIVER_FACES` at
   all, so even their faces rest on KL/SDL. And capability is
   not pinned: probe — adding L2/R2 key codes and a phantom
   key `999` to the xpad-third-party row (xpad sends its
   triggers as axes) stayed green; `keys` is only required to
   be a superset of `codes` (`:301`), never exact, sorted or
   duplicate-free, though SDL numbering is derived from it.
   (The same phantom on xpad-xbox360 did go red, but only
   incidentally, by shifting SDL indices.) Vendor the drivers'
   full button lists, or at least pin each row's exact
   `codes`/`keys` sets.

5. **The KL/SDL vendoring is a subset, and its identity fields
   are not tied to the row.** The SDL dict (`:163-180`) holds
   only some fields per GUID — no `a`/`b` for the Xbox-BLE
   rows, no back/start/guide or stick fields for the
   PlayStation/Nintendo rows — and `SDL_FIELD_POSITION` has no
   stick/trigger fields at all, so L3/R3 are never SDL-checked
   and a field dropped from both row and dict is invisible.
   The GUID is never parsed against the row's bus/vendor/
   product: probe — swapping the DualSense and DS4 GUIDs
   stayed green (their vendored fields are identical). The KL
   side is the same shape: the layout file name is not checked
   against vendor/product/version (probe: pointing
   gammapad-virtual at `Vendor_045e_Product_028e.kl` instead of
   Generic.kl stayed green), `kl_lines` silently overwrites
   duplicate code lines (last wins, `:196-200`), and `skip`
   is unvalidated — probe: adding West/North to the Nintendo
   row's skip set stayed green; nothing requires skip keys to
   be real positions, the reason to be present, or the skipped
   code's actual keycode to be the documented mismatch.
   Android's layout selection and SDL's GUID structure are
   both mechanical; model them, vendor complete lines, and
   validate `skip` against the vendored line it excuses.

6. **The Python `padCodesFor` oracle diverges from the C++ on
   malformed phys.** The regex at `:219` requires `/` or end
   after the player digits; the C++ `padCodesFromPhys` accepts
   any `thimsy-padd/p<digits>` prefix and returns Standard for
   a non-token remainder, and a phys that names a family wins
   over vendor/driver. Probe: for phys `thimsy-padd/p1x/usb`
   with vendor 045e the Python oracle says XInput (it falls
   through to the vendor rule) where the C++ says Standard.
   No current row has such a phys, so nothing is wrong today;
   but the oracle is the specification this file checks rows
   against while builds are paused, and a future row (or a
   mirror-phys change) would be validated against the wrong
   rule and only caught when the C++ test next runs. Mirror
   the C++ token rule exactly, and add negative phys cases
   (the C++ test has several: `p3/xhci/...`, `thimsy-padd/`,
   empty) to the rows or as direct oracle cases.

## Low

7. **No row schema validation.** Missing keys raise `KeyError`
   (an error, not a failure naming the row), extra keys are
   ignored, vendor/product go through `int(..., 16)` which
   accepts `0x`-prefixes, signs and whitespace, `bus` is never
   read (the C++ ignores it too, but the fixture documents it
   as part of the node identity and the SDL GUID encodes it),
   and duplicate ids are only silently collapsed by the
   crossed-pair test's `by_id` (`:305`). A small schema check
   (exact key set, hex shape, unique ids, known family/driver/
   position names) would turn fixture typos into named
   failures instead of green runs or tracebacks.

8. **Regex parsing fails as noise, and formatting is load-
   bearing.** `header_tables` and the enum/count extraction
   (`:355-362`) call `.group(1)` on possibly-`None` matches, so
   a renamed table is an `AttributeError`, not a message; a
   table row split across lines, or a Standard name with
   characters outside `\w+`, silently drops the row and
   surfaces as a position-set mismatch elsewhere. The enum
   parse also assumes every value is written `Name = int`
   (an implicit value crashes the unpack at `:359`) and pins
   declaration order as well as values, though the wire
   contract is the values — reordering with explicit values
   would fail here while changing nothing on the tap record.
   These are false-positive risks in a file whose value is
   being believed when it goes red.

9. **Vendored snapshots are unpinned.** Kernel mappings are
   "torvalds/linux master, read 2026-12-01", SDL is a dated
   reading of `gamecontrollerdb.txt`, AOSP is the
   `android14-release` branch: no commit, no hash, and the KL
   blocks are excerpts (only the key lines the rows need), so
   an omitted layout line — e.g. a second mapping for a code
   a row claims — cannot be detected, and refreshing the
   vendoring has no recorded baseline to diff against. That
   is inherent to vendoring, but recording the exact upstream
   revisions and vendoring complete layout files would make
   the next refresh auditable.

## Checked / cleared

- The crossed pair itself: xpad West/North vs DualSense
  North/West are pinned against each other and against the
  driver faces, KL lines and SDL fields independently; no
  single-file edit un-crosses them quietly.
- `sdl_order`'s boundary (BTN_JOYSTICK 0x120 and up first,
  then low codes — which is what makes 02fd's KEY_BACK/
  KEY_HOMEPAGE land at b15/b16) matches the rows it checks.
- Alt codes are exercised for real by the 02fd row
  (Select 158, Home 172) through KL and SDL, not just present
  in the header.
- The enum values and `kPadCodesCount` are pinned (0/1/2, 3),
  matching the tap record's stability requirement.
- Wiring: discovered by `tests/run.sh nano`; fork-only and
  correctly absent from `quick`/Android gating, as documented.
- Header-only non-face swap (Standard L1/R1) went red, via
  the rows; the tables and rows do hold each other for the
  positions both list.

## Refactors, in leverage order

1. Pin the fixture: exact row-id set, per-row position sets,
   exact `keys`, schema validation; raise the count floors to
   the actuals.
2. Parse the header whole: keycode name and `akey::`, row
   order, main vs alt, phys tokens — one oracle, no partial
   copies (`POSITION_KEYCODE` and the token map should be
   read from the header, not restated).
3. Invert the consumer check: sweep for raw code reading
   outside the shared header, allowlist the exceptions, keep
   the named-call assertions as documentation.
4. Vendor complete external lines (full driver button lists,
   complete KL files, complete SDL fields incl. sticks) with
   upstream revisions recorded; tie GUID and KL file to the
   row's identity; validate `skip`.
5. Make the Python `padCodesFor` a faithful copy of the C++
   token rule and add the negative phys cases.

## Gaps

No upstream source was re-read, so whether the vendored driver/
KL/SDL lines are themselves correct (and complete) is taken on
the file's word — finding 9 is about exactly that. The C++
tests were read but not run (builds paused is this file's
premise); claims about what they catch are from reading
`NanoPadStandard_test.cpp`, and padd's shared-cases test was
not re-read beyond the dedupe. The tip header/Abxy changes
(players merge) were diffed for stat only; whether the tip's
smaller consumer list reflects readers removed or coverage
dropped was not settled. Mutations were run on the base
extract; tip behaviour is argued from the diff, not probed.
