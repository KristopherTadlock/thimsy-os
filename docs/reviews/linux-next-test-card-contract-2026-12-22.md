# Adversarial review: `linux/tests/test_card_contract.py`

Review only; no fixes. Reviewed at queue base `373eaef6` (702 lines, 40
tests). At linux-next tip `b7f38abd` the test, the fixtures and
`devicejson.py` are byte-identical; the only subject delta is
DraStic-mention removal in `LIBRARY-FORMAT.md` and one `card.schema.json`
description, so every finding stands at tip. Evidence: full read of the
test, the nine card schemas, `devicejson.py`, the three fixture cards, and
the `prefs.json` theme rows. The suite was **not executed** in this pass
(an execution-risk notice on the fetched tree limited this review to
plain-text reading), so mutation claims below are by construction from the
assertions, not run. Deduped against the `test_card_image.py` review
(golden-fixture coverage, FAT reader) and the `test_post_image.py` review
(fake filesystem, argv subsets) — neither covers the card contract. The
suite does run in CI (`linux/tests/run.sh` discover).

## Verdict

A thorough contract-vector suite: nine schemas checked against a
keyword-restricted validator, wide rejection tables for the new files
(card/emu-set/picks/theme), unknown-field keeping pinned, five
Android-owned files byte-identical across the visit, added files confined
to an allow-list regex, saves pinned beside their ROM. The false
confidence is that both fixture cards are hand-authored — no writer ever
runs — and several of the visit's headline actions, deletions, and
unknown-tag survival are not actually asserted, so the vectors can shrink
or revert while staying green.

## Medium-high

### 1. The visit's headline actions are deletable from the fixture

The docstring's Linux visit does a favourite, a play, and a collection
add. None is asserted to have happened: `test_labels_and_unknown_tags_survive`
only requires favourite/hidden/name to *equal* Android's for tags Android
already had (the added Spyro favourite is on a game whose Android entry
has no `<favorite>`, so it is never compared), `test_play_stats_only_move_forward`
is `>=` only, and `test_collections_keep_every_line` is a prefix check
with no new line required. Reverting the linux-written psx gamelist and
collection to the Android bytes stays green. Contrast saves/states, whose
existence *is* asserted. The same shape elsewhere: the multi-device
vector's claimed cases are asserted weakly (platforms present, ≥2 Android
sets, a partial exists, a random exists, some model repeats) — deleting
one Cube set, or the ARC-D Linux set, can stay green; no fixture
inventory or file count is pinned anywhere, and there is no test-count
floor (recurring theme, noted once).

### 2. Nothing asserts that Linux deleted nothing, and unknown tags are not checked

`test_linux_adds_only_what_the_contract_lets_it_write` diffs only the
added direction. A file present on android-cube and missing on
linux-written is caught only where another test happens to read it (the
five byte-identical files, psx gamelist, collection, save-adjacent ROMs);
deleting e.g. the 3do ROM or a future Android file is invisible. Empty
directories are invisible too (`files_under` yields files only, and
`os.walk` does not descend symlinked dirs), so an added/removed empty
folder — including an empty partial set — never appears.
`test_labels_and_unknown_tags_survive` checks only a named tag list
(`altemulator`, `mainlineOnlyTag`, `hidden`, `favorite`, `name`) and only
the first occurrence (`findtext`); a genuinely unknown tag being dropped
or rewritten by the visit is green, despite the docstring. Games are
keyed by path into a dict, so duplicate `<game>` entries collapse;
systems are keyed by id the same way, so a duplicated system entry in
either `systems.json` is invisible, and non-launch system fields are
uncompared even though the fixtures are byte-identical there.

### 3. The allow-list regex is broader than the contract, and parts are unpresented

`LINUX_MAY_ADD` alternatives never presented as added files include
`retroarch/(saves|states)/`, PPSSPP `SAVEDATA`/`PPSSPP_STATE`, ScummVM
saves, `PortMaster.img`/`PortMaster/`, `downloaded_media/`, and a newly
added collection — widening any of them stays green (some are probed as
regex strings only). As written it also allows: any file at all under
`emulator_config/devices/linux-<set>/` (the set-id shape is
`[a-z0-9._-]+`, so `linux-../` and trailing-dot ids match; shared-data
exclusion rests on the separate case-sensitive `test_a_set_holds_no_shared_data`
regex, which misses `.sav`, `.rtc`, `.state.auto`, upper-case folder
names, and a `bios/` folder), any file under `PortMaster/` and
`downloaded_media/`, core-kept folders (`opera|yabasanshiro|mame|fbneo|cdata`)
at any depth under any system with any filename, `scd_*.brm` under any
system, and orphan saves (stem-matching is asserted only for added
save-extension files in the saves test). Conversely an upper-case `.SRM`
save — the same file on the FAT/exFAT card this contract describes —
matches nothing. `SHARED_SAVES` is defined and never used.

### 4. Schema checking has holes the validator already has tools for

`schema_nodes` descends only `properties`/`patternProperties`/`definitions`,
dict-valued `items`/`propertyNames`/`additionalProperties`, and `anyOf`;
a dangling `$ref` in an unreferenced definition, or in a branch no
fixture document reaches (e.g. `copies`/`writers` if absent), passes —
`devicejson.unresolved_refs` exists and is never called. `CARD_SCHEMAS`
is hand-listed via `SCHEMA_FOR`: a new card schema dropped into
`linux/schema/` but not added there is never parsed, keyword-checked, or
doc-checked. The validator is Python `re`, not ECMA: every anchored
pattern's `$` also matches before a trailing newline, so
`"linux-abc123\n"` satisfies the set-id pattern (likewise slug, date,
emu-key) — no rejection case presents a control character. Duplicate
JSON keys are last-wins in every `json.loads` here (fixtures and
schemas), so a duplicated key in a schema or card file is invisible.
Rejection coverage is thin outside the new files: systems/names/index
get scraper fields and one relative path each, so deleting the version
consts, id pattern, `scanSources` shape, index `when` bounds, or
`format.json`'s `additionalProperties: false` stays green; invalid
calendar dates (`2026-99-99`) satisfy the date pattern; `aliases: []`
satisfies card.json. `bad()` asserts only that *some* error occurred,
not which rule fired.

### 5. Cross-file identity is mostly unasserted

Picks' system keys are never checked against `systems.json` ids, game
keys against ROMs or gamelists, or the informative `key` against the
launch fields it describes; a game key ending in `/..` satisfies the
pattern. Card.json alias `kind` is never checked against the id's shape
(a `serial` kind on a Cube index id passes), `copies` from/to existence
is unchecked, and writers are not tied to the sets present. The Cube
prefix scan reads every Android fixture file as UTF-8 text — it works
only because the ROM fixtures are text placeholders — and only recognises
the mount-order prefix form, not a FAT-serial `/storage/9602-C755/`
prefix. `test_nothing_thimsy_owns_holds_an_absolute_card_path` searches
raw text for four prefixes, missing `/mnt/shares/` (which the names/index
schemas' own `legacy_path` includes), `content://`, `%CARDID%`, and
JSON-escaped forms (`\/storage\/`, `\u002fstorage\u002f`); and because it
reads every `Thimsy/` file as UTF-8, adding the contract's own
`Thimsy/PortMaster.img` to a fixture would crash it — the binary owned
file is unpresentable. Playlist entries are checked relative and
on-card by string prefix (`startswith(str(LINUXW))`, which a sibling
`linux-written-evil/` also satisfies), never for existence — the
fixture's own entries point at `Music/` files that are not on the card —
and an upper-case `HTTP://` entry passes the scheme check. Collection
additions may be `%ROMPATH%/../…` escapes.

## Medium

- `THEME_KEYS` is a hand-copied list whose source of truth is
  `tools/nano-tree/prefs.json` rows marked `card: "theme"`; the test
  never reads prefs.json, so drift between the two (or a value outside a
  row's enum/bool encoding — any string passes) is undetected. Wallpaper
  keys are presented in no fixture, and wallpaper-file existence is
  unchecked. Doc presence checks are substring searches: a key or schema
  name appearing anywhere in `LIBRARY-FORMAT.md`, in any context, passes;
  the withdrawn-design tests pin exact prose phrases, so rewording is red
  while a semantic reversal keeping the phrases is green.
- The fixture tree lives on a case-sensitive filesystem, but the contract
  is a FAT/exFAT card: case-colliding names (`Theme.json`/`theme.json`),
  trailing dots/spaces, and reserved DOS names in a fixture would all
  pass here and collide or vanish on the card. XML parsing covers only
  `ES-DE/*.xml` (the multi-device PPSSPP shared-prefs XML is unparsed),
  comments/PIs are dropped by ElementTree so their survival is
  untestable, and `playcount`/`lastplayed` are compared as int/string
  with no format or plausibility bound (a malformed count crashes the
  test rather than failing it cleanly).
- Set rules: `source: "serial+fp"` collision-id shape is never tied to
  `fp` presence, a serial set may carry `fp` unchecked, `model` is
  schema-optional but the multi-device test indexes it directly, and the
  partial set's contents are validated as if complete while the contract
  says a partial set is never used as truth — no writer behaviour is
  exercised anywhere in the file, so both fixtures can encode the same
  misunderstanding of the contract and agree.

## Cleared

- Rejection breadth for the new files (card aliases/copies, set-id
  shapes including FAT-hostile characters and trailing dot, picks keys
  and game-key forms, theme key/value shapes) and unknown-field keeping
  for Android-owned files and per-entry picks.
- Five Android-owned files byte-identical across the visit; retired
  files/folders (settings.ini, systems.linux.json, per-platform `linux/`,
  held/conflicts/fallback, save-sweep artefacts) pinned absent in both
  fixtures and the doc's layout tree.
- Saves/states beside their ROM with stem and system checked; core-kept
  and RetroArch-own-folder regex probes in both directions; complete
  sets named by id with platform/random-source consistency.
- Shared schema definitions must agree across files; only
  validator-known keywords allowed; the suite runs under CI discover.

## Refactors, in leverage order

1. Assert the visit happened (favourite added, playcount/lastplayed
   advanced, collection line added) and pin a fixture inventory (file
   list per card, set list for multi-device) so coverage cannot shrink
   silently.
2. Diff both directions (added, deleted, modified) with per-file rules,
   and compare gamelist children generically so unknown tags are covered.
3. Present every `LINUX_MAY_ADD` alternative as an added file or narrow
   the regex to the set-id/save shapes the contract states; delete or use
   `SHARED_SAVES`; make the shared-data check case-insensitive and
   extension-complete.
4. Call `unresolved_refs` on every schema, discover card schemas from
   `linux/schema/` instead of hand-listing, present control-character
   and duplicate-key cases, and assert which rule each rejection fires.
5. Tie picks/card/sets to the files they name, compare `THEME_KEYS`
   against prefs.json, and check playlist/collection/wallpaper targets
   exist on the card.

## Gaps

No writer (Android or Linux) is exercised by this suite or this review;
contract correctness against real builds is assessed from schemas, doc
and fixtures only. Suite not executed this pass (execution-risk notice);
mutation claims are by construction. Tip delta assessed by diff.
