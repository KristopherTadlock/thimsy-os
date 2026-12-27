# Adversarial review: `tests/unit/test_arcade_inputs.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,064 lines, 64 tests). The file is
byte-identical at current linux-next `5567085d` and untouched by
PR #164 (`af0ddc04`), so every finding stands at tip and survives #164.
Subjects: `tools/arcade-inputs/*.py` (merge.py 1,013 lines plus seven
readers, ~2,500 lines total) and the committed tables in
`mods/buttonmap-arcade/` (mame 13,201 rows, fbneo 8,907,
mame2003_plus 6,022).

Deduped against PR #160: the NanoButtonMapReaders test review (arcade
fixture is a 99-line excerpt, regenerated shipped-table breakage fails
nothing there), the NanoButtonMap test review (arcade-table presence
guards skip in CI), the Android.bp review (tables installed by
`mods/51-buttonmap-arcade.sh`) and the main review (core-options
readers not routed through `coreOptFor`) are cited, not re-raised.
What follows is this suite's own false confidence.

Evidence: suite run at base from an archive extract — 64 tests,
62 passed, 2 skipped (`Profiles.test_shipped_source`,
`Committed.test_regenerated_tables_match`). CI runs
`tests/run.sh quick` (host-tests.yml), which is the mode both skips
happen in. Line coverage of the subjects under this suite (trace):
merge.py 538/1,013 lines, the readers 55–69% each. Committed-table
mutations below were run against a scratch copy; the green ones are
named as such.

## Verdict

Strong where it looks: exact layouts/labels for hand-checked games in
all three tables, first-match profile order, parent compaction,
button-order proof by port bit, CANON group discipline, licence hash
pinned, and cross-table name agreement measured, not assumed. The
false confidence is that the two tests which would tie the committed
tables to the generators and the pinned upstream sources never run
in CI, the committed-table checker is materially weaker than Nano's
reader it claims to mirror, and several provenance/identity checks
are wording- or sorted-multiset checks that a wrong table passes.

## Medium-high

### 1. Regeneration and shipped-source tests skip in every CI mode that runs

`test_regenerated_tables_match` (`:323-347`) is `@util.slow`, so
`tests/run.sh quick` (CI) skips it; in slow/all it still skips unless
`work/arcade-inputs` was fetched by hand, and nothing in CI fetches
it. `Profiles.test_shipped_source` (`:124-136`) has the same shape.
So the generators are tested on excerpts (listxml 78 lines,
input_retro 74, controls.c 56, fbneo_dump 139) and the committed
28k rows are tested for shape and ~30 hand-checked games, but
nothing in CI proves the committed tables are what the generators
produce from the pinned sources — a hand edit, a stale table after a
pin bump that also updates the lock, or a generator change that only
fires on real-scale input all stay green. Even when fetched, fbneo
regeneration is optional: `:341-342` inserts fbneo only if
`fbneo_dump.txt` exists, silently, although the fbneo clone check
above it is a hard skip. There is no fail-if-missing path and no
skip floor, so the suite reports the same green with 62 or 64 tests
running.

### 2. `parse_table` does not check the shape Nano's reader checks

The docstring (`:38`) says "checking its shape as Nano's reader
does". It doesn't. Nano's reader (`nano/NanoButtonMapArcade.cpp`,
`NanoButtonMapArcade.h:39-43`) refuses: lines over 1,024 bytes,
headers over 64 KiB, tables over 16 MiB, layout headers that aren't
exactly 3 fields / name over 32 / more than 32 ids, game lines with
more than 9 fields, class over 16 chars or non-lowercase, players/
ways over 16, buttons over 255. `parse_table` (`:37-55`) checks none
of these, and duplicate `#layout`/header lines silently overwrite
(dict assignment) where the reader also overwrites — so the test
cannot distinguish the intended layout from a shadowed one.
Mutation-verified green at base: deleting the committed
`#soSha256`, `#generator`, `#licence`, `#mame` and `#columns`
headers from mame.tsv; a wrong `#soSha256` value; a duplicate
`#layout std` header; extra 9th/10th fields on a game line (reader:
`kBadTable` for the whole table); `bogusclass` with players=99,
ways=99 (reader refuses the line); a bogus token in the `std`
layout used by thousands of rows. Committed-header assertions cover
only core/lockSha256 (`:231-232`) and upstream/soSize (`:316-320`);
soSha256/generator/licence/mame/columns presence is asserted only
on the fixture render (`:193-194`), never on the shipped tables —
yet `mods/51-buttonmap-arcade.sh` and Nano both key off header
values, and the header is the provenance record D4-D6 rely on.

### 3. Provenance checks are wording checks; identity checks are multiset checks

`test_only_allowed_files_from_allowed_sources` (`:261-312`) proves
the tables don't *name* forbidden sources (a regex over the text,
with `controls.c` stripped first) — a table copied from
controls.ini with the names kept and the citation dropped passes,
which the thimsy-names test itself concedes for its file
(`:883-887`) but this test's name does not. The D5 cross-check in
the same test only covers sets named in both tables (570 of ~6k
mame2003 rows; floor `both > 200` at `:310`), skips thimsy-marked
sets on either side, and for the renumbered sets asserts only
sorted-name equality (`:308`): mutation-verified, reversing blitz's
or nemesis's mame2003 labels (wrong button for every name) passes
the whole suite; only mk/mk2/mk3 are position-pinned elsewhere
(`:579-586`). Sets named in one table and not the other are never
counted. Similarly `test_thimsys_names_in_each_core` (`:1056-1064`)
asserts sorted labels for fbneo/mame2003 — a permutation of
Thimsy's own names in those cores is green except for the two
hand-checked sets.

### 4. Pins are counted, not verified

`test_generator_pins_match_the_headers` (`:314-321`) checks upstream
repo/commit and soSize from `pins.txt` against the headers, and
that `fetch_sources.sh` contains exactly 8 lines ending
`|<64 hex>"`. It never checks that those hashes are the pins'
hashes, which files they belong to, or the headers' soSha256.
Mutation-verified: zeroing the first fetch hash passes. A fetch
script that downloads different bytes than the tables were generated
from — the exact failure the pins exist to prevent — is green as
long as the count stays 8. `read_pins` itself is exercised only
through this test, on the real file.

## Medium

- **Floors far below actuals.** Rows > 5,000 (`:232`) against
  13,201/8,907/6,022 actual; fbneo > 8,000 (`:432`) is the only
  close one. Crosscheck floors (`:611-613,622-624`): sets > 300
  (actual 570), same-count ≥ 75% (actual 77.2%), names ≥ 85%
  (actual 93.2%) — the names floor allows ~8 points of parser
  regression. `MARKED_FLOOR = 80` (`:1041`) against 94 marked.
  `len(names) >= 95` (`:881`). Deleting a test or a table section
  is green; there is no count floor anywhere (64 tests, 2 skipped,
  same green).
- **Self-oracles.** The D5 check canonicalises through
  `merge.canon_labels`/`labels_field` (`:302`) — the subject under
  test — so a CANON regression that maps both sides to the same
  wrong words is invisible there (the Canon class pins groups, but
  not every synonym). `Vocabulary` (`:630-644`) compares
  `merge.terms(tables)` to the patch's arcade_terms.txt, which was
  generated by the same function; a terms() that drops a class of
  words regenerates both sides green except the VOCAB subset.
  `CrossCheck` asserts on `merge.crosscheck`'s own accounting.
- **Subject coverage is excerpt-shaped.** merge.py 538/1,013 lines
  under this suite: `main()`'s per-core paths, `so_from_zip`,
  `read_table`, `write_terms`, the `*_for(src)` source walks
  (`:899-933`) and most error branches run only in the skipped
  regeneration test. The readers' `main()`s and survey/ tools are
  never run. fbneo_dump.cpp / build_fbneo_dump.sh are substring
  pins (`:447-456`); fetch_sources.sh is the count above.
- **Licence test is line-membership, not verbatim** (`:434-446`):
  every licence line must appear somewhere in NOTICE — reordered,
  duplicated or interleaved lines pass, and the empty line is
  trivially present. Donation-link regex covers three files and a
  fixed host list; the tables and licence file themselves are not
  scanned.
- **Known-game checks are first-6 / on-layout only** for mame
  (`:266-277`): off-layout, extras, players/ways/buttons of the
  hand-checked sets are mostly unasserted (puckman ways and kof98
  class excepted), so the layout a 6-button-panel-less pad actually
  gets is pinned for none of them.
- **Fixture realism.** Excerpts are in upstream shapes but tiny and
  well-formed: no malformed listxml/dump/controls.c refusal cases
  beyond a cut dump and an unknown profile test (`:121-122`,
  `:540-547`); `merge.render` refusal is two cases (`:208-212`).
  Duplicate set names, duplicate layout names in render input, and
  header values containing tabs/newlines are untested — render is
  the one writer whose output ships.

## Checked / cleared

- Exact hand-checked layouts/labels (sf2/kof98/samsho2/4/mk2/tekken3,
  fbneo SF/NeoGeo/mk/kinst/outrun/robotron/ddonpach/opwolf) and
  parent-compaction one-step rule (`:200-206`).
- Button-order proof: untied ports, one-anchor and disagreeing-anchor
  refusals, reviewed-unit table, mask/fbneo conversion (`:751-781`).
- CANON whole-group-only renaming, mame2003 Capcom exception,
  synonym word-boundary discipline (`:646-730`).
- Sorted-by-bytes rendering and header-first shape on fixtures;
  committed tables sorted, CR-free, lock hash matches
  retroarch-cores.lock, `=parent` targets exist and are not
  themselves aliases, label count equals button count, labels
  panel-fit (`:224-259`).
- fbneo console/BIOS/device exclusion, licence hash pinned,
  thimsy-names bad-line refusals (7 cases), fbneo-mark refusals
  (source/count/empty/thimsy/swapped/Capcom-group).

## Refactors, in leverage order

1. Make regeneration/shipped-source fail-not-skip somewhere CI runs
   (fetch the pinned sources in a job, or a checked-in digest of
   generator output), and make fbneo's dump mandatory there; add a
   skip/count floor so 62-vs-64 is visible.
2. Make `parse_table` mirror Nano's reader caps exactly (line/
   header/table size, field counts, class/players/ways/buttons
   ranges, layout shape, duplicate header/layout refusal), and
   assert every committed header key and value, soSha256 included.
3. Verify fetch_sources.sh hashes against pins.txt by file, not by
   count.
4. Position-exact label equality for renumbered/thimsy sets (the
   order proof exists — assert the permutation, not the multiset),
   and count one-sided named sets in the D5 check.
5. Raise floors to near actuals (rows, crosscheck, marked) or pin
   exact counts with a deliberate-update path.

## Gaps

Static review + base run + committed-table mutations in a scratch
copy; no fetched upstream sources (the same absence the suite
skips on), no device/Nano reader run — reader caps read from
source. Dedupe by prior report text.
