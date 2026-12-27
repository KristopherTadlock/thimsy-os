# Adversarial review: `tests/unit/test_data_lint.py`

Date: 2026-12-24. Queue base: `373eaef6` (447 lines, 23 tests). Current
`origin/linux-next` tip when checked: `e3bf46149`; the file differs there
only by dropping the `drastic-nano` exemption in
`test_button_map_emulators_have_profiles` (the DraStic wrapper removal), so
the findings below stand at tip. Review only; no fixes.

Evidence: read the file against its subjects — `scripts/bundled_roms.py`,
`scripts/esde_config.py`, `scripts/nano_systems.py`, `scripts/modlib.sh`
(`wanted_cores`), `mods/40-added-apps.sh`, `mods/50-nano.sh`,
`mods/10-update-emulators.sh`, `mods/55-hotkeys.sh` and the data files
themselves. Ran the suite from a base extract under
`~/workspace/projects/review-data-lint/` (tests/scripts/mods/README/NOTICE/
tools): 23 tests, 20 passed, 3 skipped (no AOSP catalog/readers in the
extract — the same skips CI gets, see finding 6). Then mutated the
extract's data and re-ran the single relevant test each time; every
mutation below passed unless stated. Extract cleaned up after posting.

Dedupe: the `test_hotkey_profiles.py` review covered the Linux hotkey
profiles and the `NanoMaliSx2Upgrade_test.cpp` review covered that table's
CRC self-oracles; neither is re-raised. New material is this file's own
identity/dialect/absence shapes.

## Verdict

The centre is exact where it names things: the six list files are an exact
set, Azahar/MaliSX2/Dolphin/PanVK pins are tied across added-apps.txt,
README, NOTICE, the mods and the upgrade table by identity, the three core
parsers are run against each other and against a shared edge-case fixture,
hotkey action sets are exact per profile, and the boot animation's stored
(not deflated) frames are checked. The weaknesses are the usual joins:
shapes instead of identities (unanchored hashes, counts instead of which
lines matched), duplicates collapsing in dicts/sets before any assertion
sees them, fields the consumers interpolate into shell never being
charset-checked, and absence/skip reading as success. No critical; six
medium-high, three medium. All probe-verified by data mutation.

## Medium-high

### 1. Hashes and URLs are shapes, not identities — `SHA` is unanchored

`SHA = re.compile(r"[0-9a-f]{64}")` (line 13) is used with
`assertRegex`, which searches: a 65-hex-digit sha256, or 64 hex digits
with junk either side, passes in `test_added_apps`, `test_bundled_roms`,
`test_pack_in_media` and `test_cores_lock` (probe: appended one hex digit
to the Dolphin sha; appended `zz` to a lock row — both green). The build
does not search: `40-added-apps.sh` caches by the literal string and
`sha256sum -c` compares the whole field, so the lint passes exactly the
typo (a pasted extra digit) it exists to catch, and the failure surfaces
at download time instead. Same shape for `url`: `^https://` with no end
anchor and no whitespace/quote exclusion, so a URL carrying a space or a
shell quote passes; `released` in pack-in-media is anchored but
digit-shaped only — `2026-99-99` passes (probe), and
`bundled_roms.media_files` re-checks the same digit shape, so the invalid
date reaches the ES-DE game list.

### 2. added-apps.txt: duplicates, placeholder placement and shell-interpolated fields are unchecked

- **Duplicates invisible.** Nothing asserts file or package uniqueness
  across lines. Probe: duplicating the Dolphin apk line verbatim passes
  `test_added_apps`. Two lines with the same file and different sha/url
  pass too; `40-added-apps.sh` installs both to `/system/etc/<file>`, the
  second silently winning, and setup installs it twice. (The
  single-entry unpacks in the Azahar/Dolphin/PanVK tests catch duplicates
  only for those three packages.)
- **Placeholder logic is inverted.** The comment says a line prepared
  before its build "fails its own test until filled", but the test skips
  the sha check when `TO-FILL-AFTER-BUILD` appears *anywhere inside* the
  sha field, and never looks for it in `url`/`source`/`name`/`dest`.
  Probe: placeholder in the URL with a real sha passes. The build is the
  strict one — `40-added-apps.sh` refuses the whole line if the marker
  appears anywhere — so lint green / build red is the reachable state,
  the opposite of the comment. A sha of `xTO-FILL-AFTER-BUILDx` also
  passes.
- **Fields interpolated into shell are not charset-checked.** `dest`,
  `name`, `package` and `file` are checked for presence (and `file` for
  no `/` and an `.apk` suffix), but `40-added-apps.sh` interpolates
  `dest`/`file` into `setup-steps.sh` inside double quotes and `file`
  unquoted into `pm install /system/etc/<file>`. Probe:
  `dest=Download";id;echo "` passes the lint; in the generated setup
  script that is a command. The data is repo-trusted, so this is a
  typo/blast-radius finding, not an attacker one — but a lint whose job
  is catching bad lines before a build should bound the fields it knows
  become shell. Single spaces inside `file`/`package` (the split is on
  2+ spaces) likewise pass and word-split at install time.
- **game=1 identity is a count.** The test compares how many lines the
  `50-nano.sh` grep pattern matches against how many parsed entries have
  `game=1`, not *which* lines. A real game line the grep misses (e.g.
  `game=1` not preceded by two spaces after a reformat the parser still
  accepts) plus a non-game line whose `name=` text contains `  game=1`
  keeps the counts equal while Android Games lists the wrong app.

### 3. Dict/set collapse hides duplicates in every other list too

The parsers under test build dicts/sets, and the lint asserts on the
collapsed result, so duplicate keys are unobservable: duplicate
`esde-emulators.txt` system (probe: second label wins, green — ES-DE
then gets the bogus label and `esde_config.check_emulators` is the first
to notice, at build time), duplicate bundled-roms target (probe: green;
the later entry overwrites the earlier in the pack), duplicate
pack-in-media game section or field (`parse_media` overwrites silently),
duplicate nano-systems fields (the parse dict), duplicate hotkey
`packages` across profiles (ids are checked unique, packages are not;
`test_button_map_covers_every_nano_system` builds its own
package→profile dict last-wins, so two profiles claiming one package is
exactly the ambiguity the button map would resolve by glob order).
`test_retroarch_cores` is the honourable exception — it checks the awk
list for duplicates because that parser returns a list.

### 4. Hotkey profiles: hand-copied vocabulary, driver fields unchecked

`HOTKEY_ACTIONS`/`HOTKEY_DRIVERS` are hand copies of the controller's
vocabulary with nothing tying them to `ThimsyHotkeyController` (in the
AOSP patch) or HOTKEYS.md: renaming a driver in the controller, or
adding an action, leaves this lint green and the profiles wrong. Within
a profile, only `key`/`keys`/`repeat`/`gap_ms`/`then` are shape-checked,
and only for some drivers: probe passed with `timeout_ms: "soon"`,
`mods: ["bogus"]`, `then: "key"` with no key for the then-driver, and an
`intent` driver with no target field at all. `key_sequence` accepts a
negative or string `gap_ms`? — no: `assertIsInstance(..., int)` catches
the string, but a negative gap passes, and `repeat` is the only numeric
field with a lower bound. Profile-level fields other than `id`/`actions`
(`name`, `packages`, `provision`, `pause`) are unchecked here; only
Azahar's provision rules get the deep treatment, so a malformed
provision rule in any other profile is first seen by Nano at runtime.
(This is the Android set; the Linux profiles' equivalent gaps were filed
in the `test_hotkey_profiles.py` review.)

### 5. Boot animation: names and counts, never the frames

`test_bootanimation` checks stored compression, a positive
width/height/fps, part type/count/pause digit shapes and that *some*
`.png` exists under each part prefix. Probe: desc rewritten to
`9999 9999 999` with part counts of 99 and every frame replaced by the
bytes `not a png` — green. So frame decodability, actual PNG dimensions
vs desc, frame count vs the part's count field, duplicate zip entries
(`names` is a set), extra unlisted parts/directories, and a part name
that is a prefix of another (`part0` matching `part01/...` via
`startswith(p[3] + "/")` — that one is actually safe) all pass. The
prefix check's real hole: `any(n.startswith(...))` is satisfied by one
frame however many desc claims. Android's bootanim is the first checker
of everything else, on device, as a black screen.

### 6. Absence and skip read as success

- `test_cores_lock` skips if the lock is missing — deleting
  `retroarch-cores.lock` is green here and a hard build failure in
  `10-update-emulators.sh`. The lock's row set is also only
  subset-checked: names not ending `.so.zip` are unrestricted beyond
  `info.zip`/`PPSSPP.zip` being present, so an extra `evil.zip` row with
  a buildbot URL passes (probe). Nothing here reads
  `retroarch-cores.src.lock` at all (that is `test_core_sources.py`'s
  job — noted, not filed).
- The three AOSP-dependent tests (`test_nano_players_in_catalog`,
  `test_button_map_emulators_have_profiles`,
  `test_button_map_covers_every_nano_system`) skip whenever
  `~/gammaos-src` is absent, which includes CI (`host-tests.yml` runs
  `tests/run.sh quick` on a stock runner). There is no count floor, so
  the button-map coverage these tests exist for is unexercised in the
  gate that runs on every push, and a rename of the catalog path would
  turn them into permanent skips without a red anywhere. Inside
  `test_button_map_emulators_have_profiles`, the reader set is scraped
  with one spelling (`if (e == "...")`): deleting a reader branch
  *removes* its profile requirement, and an `else if`/table refactor of
  `readEmulator` shrinks the set silently — only `retroarch` is pinned.
- `test_every_list_has_a_parser` pins `mods/*.txt` at the top level
  only; a new list in a subdirectory, or a new `.lock`/`.json` data
  file, needs no parser and no test. `test_mod_scripts` likewise globs
  `mods/*.sh` + `scripts/*.sh` only: `mods/joey64/seed.sh`,
  `scripts/aosp/*.sh` and the three `mods/*.hook` files are never
  syntax-checked, and the `set -euo pipefail` requirement is a substring
  search — probe: moving it inside an `echo "..."` string passes, as
  would a heredoc or a comment block containing the exact line.
  Executable bits are unchecked (the build runs mods via the glob in
  `scripts/build.sh`, so a lost +x is a build-time surprise if it execs
  them directly).

## Medium

### 7. nano-systems / esde-emulators: presence, not values

`test_nano_systems` checks keys exist, not that `name`/`short`/`package`/
`intent` are non-empty (probe: `name=` empty passes), that the icon
names an existing builtin/retroarch icon (that check lives in
`nano_systems.py` main, which the lint never runs), or that `exts`
entries are extensions rather than `.`, `..` or `.zip/evil` (all start
with a dot). A system with both `player=` and a stale `package=` takes
the player branch and the package is never looked at. Rom-dir identity
is uniqueness only — `../` shapes pass. `test_esde_emulators` checks the
system token's charset and a non-empty label, but label identity against
ES-DE's command labels is build-time only.

### 8. Bundled roms / pack-in media: targets and licences by existence

`folder` entries skip every check in `test_bundled_roms` (the parser
validates `base=`; target shape, duplicates and fields are unchecked).
Non-folder targets are not checked for traversal or absoluteness, and
`local` targets are checked with `os.path.isfile` on the joined path, so
`local ../../README.md` passes if the file exists. `license_for` is
called for its exit, return ignored — an empty licence file passes, and
the licence *name* in fields is never compared with the file found.
Pack-in media: image `file=` is joined unchecked (traversal reads
outside `pack-in-art/`), remote images check sha shape only (finding 1),
and neither the image's licence field nor duplicate sections (finding 3)
are examined. `test_files_the_mods_install` is existence-only: empty or
corrupt keylayout/idc/shader files pass, and the keylayout/idc contents
are never tied to the Vendor/Product in their filenames.

### 9. Pin tests: exact where they look, substring where they don't

The Azahar/MaliSX2/Dolphin/PanVK tests are the strongest in the file, but
their document ties are substring/regex presence: a README with both the
correct Azahar row and a stale second row passes (`assertIn` one exact
row); the Dolphin stale-claim sweep covers root `*.md` + `mods/*.sh|txt`
only, so the same claim in `docs/**` is invisible; NOTICE ties are
substring presence in whitespace-normalised text. `dolphin_commit`
asserts inside a helper (a bare `assert`, removable under `python -O`,
and its failure is an AssertionError with a tuple, not a test failure
message), and the MaliSX2 earlier-releases regex only sees well-formed
rows — a malformed extra row in the upgrade table is invisible here
(the CRC fields are captured and discarded; filed already in the
`NanoMaliSx2Upgrade_test.cpp` review, cited not re-raised). Azahar
hotkeys: `bound` is a dict comprehension over rules, so a duplicated
binding across two rules collapses last-wins, and an extra rule with
empty `values` passes the subset check.

## Cleared

- The three core parsers genuinely agree on the shared fixture, including
  the `D -` prefix, tabs and trailing comments; duplicate cores in the
  real list are caught via the awk list.
- Single-entry unpacks make duplicate Azahar/Dolphin/PanVK lines fail.
- `test_added_apps` does catch a misspelled required field name
  (`sha256`/`url`/`package`/`dest`/`name` typos all fail a presence or
  shape check) — the holes are extra/duplicate/malformed values, not
  missing ones.
- Boot animation stored-vs-deflated, the one property Android's mmap
  reader actually requires, is checked exactly.

## Gaps

Extract run only: no AOSP tree, so the three catalog/button-map tests
were read, not executed, and whether CI's runner image happens to carry
`~/gammaos-src` was assessed from `host-tests.yml`, not observed. Data
mutations were one at a time against the extract; consumer consequences
(setup-steps injection, ES-DE label, bootanim black screen) are from the
consumer code, not a build or device run. Tip assessed by diff.
