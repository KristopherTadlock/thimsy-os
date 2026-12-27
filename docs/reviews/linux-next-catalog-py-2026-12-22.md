# Adversarial review: `linux/tools/catalog.py` (1,806 lines)

Reviewed at queue base `373eaef6`. Byte-identical at current linux-next
`6a4f8450` and on PR #164 (`af0ddc04`, which does not touch it), so every
finding stands at tip. Review only; no fixes.

Run evidence: in an archive extract of the base tree, `catalog.py check`
exits 0 (115 devices, 14 families, 2 imported, **0 installable**),
`catalog.py build --check` exits 0, and `linux/tests/test_catalog_tool.py`
passes 103/103. Several findings below were demonstrated by mutating the
committed catalog in `/tmp`; the rest are by reading. No network fetch, no
device, no release run.

## Architecture verdict

One 1,806-line monolith holding five jobs: `build` (index + families +
hardware/components + overrides → committed `catalog.json` + `.board-id`
files), `check` (schema + section-4.5 rules + OA-63 info sizing), `lock`
(release-time fetch/pin of firmware, part compression + bmap, parity
against genimage's image), `export` (catalog + lock → the installer's
cards file), and the FAT fit model. Sharing is good where it exists — FAT
geometry is `card_image.fat_geometry` (one copy, said so), schema
validation is `devicejson.validate`, firmware entries/patterns are
`fwmod`, layout/pinned GUIDs are `gpt_check` — and determinism of the
committed output is real (sorted, no timestamps but the explicit epoch).
The weaknesses are at the trust seams between its own stages: `check`
does not recompute what `build` derived, `lock` trusts `check`, `export`
trusts the lock plus whatever layout/README is in the tree today, and the
cards file's consumer (`installer/.../linuxcat.rs`, cited in the
docstring, the cards schema and the tests) does not exist at base, so the
cross-field validation the format promises is delegated to a facade.
Calibration: with no device installable, `lock`/`export` are latent; the
findings bite at first release, which is also when they are hardest to
notice. Device identity is also duplicated across
`installer/catalog/devices/*.yaml` and this catalog (same ARC-D, different
`min_bytes`: 4 GiB vs 7,000,000,000) with no cross-check anywhere.

## High

1. **Duplicate/clashing firmware paths pass `check`, then silently
   collapse in `lock`/`export` — wrong bytes can be pinned for a path.**
   `check` (`:1036-1052`) only flags case-*differing* paths in the device
   list; exact duplicates, pack-internal and device-vs-pack
   duplicates/case-clashes, pack path validity (`../evil.bin`,
   `brcm/A:B.bin`) and unexpanded pack patterns are never checked —
   demonstrated: mutating a pack entry's path to `../evil.bin`, to a
   case-clash of a device file, and to an exact duplicate of one each
   gave zero problems, as did an installable device whose default pack
   holds all three plus `rt*/*` unexpanded. Downstream `lock` keys
   `dfw[e["path"]]` (`:1410`) and `sizes` by path and `export.locked_fw`
   looks up by path (`:1656`), so a second entry with the same path but a
   different source overwrites/is overwritten: cards.json carries the last
   source's sha256/urls under the first entry's `source` metadata.
   Reachable from `build` itself: override `add` is not deduped
   (`:215-251`), and scoped-to-pack entries whose path already exists in
   the pack are silently dropped (`:246-250`). Link targets are validated
   against device + *all* packs combined (`:1049`), so a device link
   whose target lives only in a non-default pack passes and dangles on a
   card made without that pack. File-vs-directory prefix clashes
   (`firmware/foo` + `firmware/foo/bar`) also pass; `clusters_needed`
   counts both, `card_image._lay_out` would refuse at write time.

2. **`check` trusts `installable`/`blockers` instead of recomputing
   them; `lock` trusts `check`.** `check` verifies only
   `installable == not blockers` (`:1023`), board-check-enforced,
   firmware non-null, unexpanded in the *device* list, and board_id.
   Demonstrated: real catalog with RG ARC-D set `installable=true,
   blockers=[]`, family enforced, level still `imported`, unexpanded
   pattern in its pack → `check` and `check --release` both pass. `lock`
   calls `check(linux, doc=cat)` without `release=True` (`:1362`) and
   locks whatever is marked installable, and never checks the catalog is
   fresh against build inputs. So a stale/hand-edited/buggy catalog.json
   bypasses the blocker logic in `build` (`:645-672`) — the one place
   level/status/layout/info-size/unexpanded-in-packs are derived.
   Related: `build` never validates its output against
   `catalog.schema.json` before writing, and an unknown descriptor level
   (a typo, anything not `none`/`imported`) counts as "built or better"
   for blockers (`:649`), so `build` can emit a schema-invalid,
   installable-marked catalog plus board-id files and report success;
   only a separately run `check` catches it. `check` alone also never
   compares against a fresh `build()`, so a hand-edited but
   self-consistent catalog passes the documented release gate.

3. **The cards-file consumer does not exist; `export`/`layout_doc` skip
   the cross-field checks the format promises.** No `linuxcat.rs` (nor
   `fatpack.rs`, cited at `:765`) exists at base and
   `installer/docs/engine-protocol.md` has no cards-file section, so the
   only validation is the schema subset. `export` does not check part
   `image_bytes` against region size, layout entry order/overlap,
   `recommended_bytes >= min_bytes`, or that a locked device is
   installable/has a board identity (`boot_doc` `:1586` returns a boot
   doc with `board_id: None`). `layout_doc` (`:1521`) computes
   `games_start` from `entries[-1]`, assuming offset order
   `genimage_layout` does not guarantee (it returns file order) —
   out-of-order entries put `games_start` *inside* an earlier-listed
   partition, so games would be written over data. In-table partitions
   with an unknown image silently get no `part` (`:1528-1536`; only raw
   regions raise), `lock` silently skips unknown-image partitions
   (`:1453-1455`) and `parity` only compares regions it was given — a
   whole partition can vanish from lock/cards with success reported.
   `parity` also skips the info partition when `info.vfat` is absent
   (`:1483`) and never checks the backup GPT.

## Medium-high

4. **Non-atomic in-place writes everywhere; stale artifacts survive
   failures.** `write_files` (`:1715`), lock's part/bmap/tar/lock writes
   (`:1467-1468`, `:1492`, `:1509`), export's two cards files
   (`:1707-1709`) and the download cache (`:1162`) all `write_bytes`
   directly, sequentially, no temp+rename, no fsync. Interrupted `build`
   leaves new catalog.json with stale/missing `.board-id`s (catalog is
   written first, `:717`); interrupted `export` breaks the "same bytes"
   invariant; a failed `lock` leaves orphan parts and, worse, a
   *previous* same-release lock untouched in `--out` which `export` will
   happily use if the catalog sha still matches — while the fixes tar
   (fixed name per release) may already have been overwritten, so the
   old lock's tar sha no longer matches the file on disk and nothing in
   `export` verifies asset existence/hashes. The cache case is silent
   corruption: a truncated cache write is thereafter authoritative for
   that URL, and for single-URL sources there is no expected size/hash,
   so truncated firmware is pinned by its own sha256 and faithfully
   installed. `build --check` never flags stale generated files either:
   a device that becomes non-imported or leaves the index leaves its
   `.board-id` committed forever (demonstrated: a planted
   `stale-removed-device.board-id` passes both the freshness test and
   `build --check`), and post-image/fit consume board-ids by filename.

5. **`source_key` collisions silently merge distinct sources.**
   `source_key` (`:1166`) is `kind|package|tag-or-commit|path` — no
   `repo`, no `made_from`/`replaces`, and `|` in a field can forge a
   collision. Two upstream sources with the same package/commit/path
   from different repos get one key: in `lock` the second is never
   fetched and the first's bytes/urls are pinned for both
   (`:1384-1409`); same for two `thimsy-release` entries with one path
   from different patches (`fixes` is also keyed by path, `:1404`).
   `pick_firmware`'s duplicate-path guard (`:319-323`) compares only
   `source_key`, so it misses repo/made_from/licence/link_to differences
   — first pattern wins, the rest dropped silently.

## Medium

6. **`urls_for` interpolates unvalidated source fields; mutable refs
   accepted** (`:1172-1195`). `source.path`, linux-firmware `tag`,
   extra-firmware/upstream `commit` and upstream `repo` are
   unconstrained strings in the schema (only the ROCKNIX commit is
   pinned `^[0-9a-f]{40}$`), and `check` validates only the destination
   `e["path"]`, never `source.*`/`made_from`. Spliced raw into URLs:
   path `a/../../b?h=evil`, commit `../../other/repo/main`, tag with
   `&` all go out verbatim (demonstrated), and FAT-legal `#`/space/`+`
   fetch the wrong URL or 404. `commit: "main"` or a moved
   linux-firmware tag is accepted, so bytes can change between catalog
   review and `lock` with no diff — and whatever is fetched is then
   sha256-pinned (`:1409`) and hash-trusted by the installer. Generated
   entries derive from upstream ROCKNIX/linux-firmware data, so this is
   the import-to-release provenance seam. `_reading_firmware` also
   ignores its `rocknix_commit` parameter and hardcodes the
   extra-firmware commit `925dfb5…` (`:197`), and reading-family fixes
   are filtered with empty `kernel_config`/`firmware_packages` facts
   (`:558-562`), so condition-dependent fixes silently vanish for
   un-imported families.

7. **Fetch is unbounded, redirect-downgrading, single-mirror-trusting**
   (`:1148-1163`, `:1198-1216`). `r.read()` has no size cap and the 60 s
   timeout is per socket operation, so a huge/slow-drip response OOMs or
   fills disk on the release machine before `pack_fits` runs — despite
   firmware having to fit a ≤256 MiB info FAT, an obvious cap. The
   default opener follows redirects with no final scheme/host check,
   including https→http downgrade. The two-mirror agreement check only
   bites when *both* linux-firmware URLs succeed; one failure silently
   accepts the other alone and drops the failed URL from the lock/cards
   (report line only). Single-URL kinds have no cross-check, and by
   design there is no expected hash/size in the catalog: first fetch
   defines truth. (This is the already-filed trust-on-first-use /
   unbounded-download class from the installer and `test_packages.py`
   reviews, on a new surface: this is the producer that pins what the
   installer later trusts.) The cache compounds it: keyed by sha256(URL)
   only, no integrity/revalidation, symlink-following on read and write
   (`:1150-1162`).

8. **Info-FAT size model undercounts what the installer must write;
   licence texts are in no list and nothing blocks on it.** No component
   pattern matches `LICENCES/*`, so no device/pack list contains licence
   entries (known as TODO:1937, but `check`/`lock` have no
   blocker/warning — only build's unused-pool report, which at base
   lists 236 unused RK3566 pool entries, licences first). `info_use`
   (`:814`) adds `LICENCE_BOUND` only in measured/bound mode; with exact
   fetched sizes (the `lock` path) licences count as zero.
   `firmware.json` is estimated `200 + 220/file` (`:836`), not an upper
   bound (456 bytes actual for one long-path/long-source file vs 420
   estimated; README's 4096-vs-1017 over-estimate masks some of it).
   Bound mode's `+64` clusters for folders is not a bound for
   deep/unique directory chains, and `LICENCE_BOUND` (20 files /
   80,000 B) is a historical observation untied to the `licence_files`
   actually referenced. Net: `lock` can succeed and the installer later
   cannot fit the info FAT, or omits licences. The FAT *content* model
   (`clusters_needed`/`_dir_entries`/`info_use`) reimplements what
   `card_image._lay_out`/`fat_plan` already computes exactly, and has
   drifted from the writer (see also Low).

9. **"Right size" can be a size the list does not fit.** FAT cluster
   steps make capacity non-monotonic (96 MiB: 24,547 clusters; 160 MiB:
   20,467). `fit_step_mib`/`right_size_mib` (`:873-896`) return step+32
   without verifying fit at the returned size: 30,000 one-byte files →
   step 128, right size 160, `pack_fits@160` false, free −82 MiB, yet
   `info_report` calls 160 "the right size" and non-fixed `check`
   *requires* `info_mib == 160`. Real lists are hundreds of files, so
   this needs a many-small-files list/bound to bite, but the OA-63
   invariant as stated is false. Also `pack_fits` returns `True` on
   unknown sizes (`:852`, "not counted", warning only) and `check`
   passes families whose size is entirely unknown (`s is None:
   continue`, `:1088`) even with `info_mib: null`; build blockers don't
   include missing `info_mib` when a layout exists (`:665-672`), so
   installable + unchecked info size is possible until lock's
   fetched-size count. `check --release` alone gives false assurance.

10. **Silent no-ops in overrides and pack picking.** Override
    `remove`/`replace`/`scope` patterns matching nothing are silently
    ignored (`:215-251`) — a typo'd path means the intended change never
    happens and build succeeds; duplicate `replace` paths last-win;
    overlapping `scope` patterns resolve by JSON key order.
    `device_lists` picks packs with `strict=False` (`:433`): a pack
    component pattern matching nothing silently shrinks/omits the pack —
    for a USB-adapter Wi-Fi device its default pack can vanish entirely
    and the device stays installable, where device-list patterns are
    strict errors. `unused_report` accounting also misses the empty-pack
    branch (used indexes merged only when items are non-empty,
    `:434-437`).

11. **`export` reads un-locked inputs; lock freshness is only the
    catalog sha.** `export` re-reads the layout (`genimage.cfg`) and
    README from the current tree (`:1614-1627`), neither hashed in the
    lock, so changing either after `lock` silently changes cards.json
    under the same release/manifest_version, with parts possibly no
    longer fitting regions. `catalog_sha256` itself re-reads the catalog
    file (`:1505`) rather than hashing the bytes `cat` was parsed from,
    so a mid-run edit binds the lock to a catalog it wasn't built from.
    `--previous` pointing at a missing file silently resets
    `manifest_version` to 1 (`:1496`); `--min-installer` is unvalidated
    and the cards-schema pattern lacks `$`, so `0.1.0evil` passes;
    `--assets-url` accepts query/fragment/credential forms and
    concatenation is the join; the lock's `release` is interpolated into
    the output filename without re-applying lock's regex (`:1610`,
    `:1707`).

12. **Input parsing: duplicate JSON keys and NaN silently accepted;
    most malformed inputs traceback.** `read_json` (`:115`) —
    `{"a":1,"a":2,"b":NaN}` parses to `a=2, b=nan`, and `jdump`
    re-emits bare `NaN`, invalid JSON for a Rust consumer. Duplicate
    keys in families/components/hardware/catalog are silent data loss.
    Beyond components/hardware (schema-checked) and overrides
    (key-checked), inputs are largely unvalidated: missing
    `cfg["soc"]`/`cfg["card"]`, unknown question id (`:568`), bad
    `boot.board_id` shape, non-object roots, wrong-shaped `--sizes`,
    negative sizes (counted as fitting), non-UTF8 patch files — uncaught
    `KeyError`/`TypeError`/`ValueError` tracebacks (main catches only
    `CatalogError`, `:1799`). `SOURCE_DATE_EPOCH=banana` crashes every
    subcommand including `--help` (default evaluated at parser
    construction, `:1745`); negative `--epoch` produces a lock that only
    fails at export schema validation. Semi-trusted JSON fields also
    reach paths unchecked: `entry["product"]` → descriptor read
    (`:594-595`), family/device id → `.board-id` write with no
    containment check in `write_files` (`:700`, `:1715-1724`),
    `made_from.patch` → local read under `--rocknix` (`:1395`).

13. **Whole images in memory in `lock`.** Each part is `read_bytes()`
    whole, compressed by piping the whole image through `zstd -19 -T0`
    with stdout captured whole (`:1257-1263`, `:1460-1468`), and
    `bmap(raw)` walks it in memory; `parity` reads each part and region
    whole again. Rootfs/data parts are the large ones; the release
    machine needs several× the largest part in RAM, and zstd has no
    timeout. `zstd -T0` also makes part bytes toolchain-dependent
    (identical across thread counts on this machine/data, but not a
    reproducibility guarantee), and the part filename's 48-bit hash
    prefix (`:1464`) has no collision check — a second part would
    overwrite the first's `.zst`/`.bmap`.

14. **Export drops information the consumer must re-hardcode.** Question
    `text` is dropped (`:1681-1694`; schema has id+answers, id enum
    `ddr|panel`), so the installer must duplicate question wording by id;
    a non-null question `picture` — allowed by the catalog schema — is a
    hard export error discovered only at release time. Upstream
    `package`, firmware `comment`/`note`, device
    `product`/`hardware`/`name_source` are dropped (some by design;
    package/question-text are provenance the cards file otherwise
    carries). Non-locked devices export `firmware: []` even when the
    catalog has a list — indistinguishable from "no firmware". Orphan
    lock parts/fixes-tar export even if no device references them.
    `declared_by` from the catalog is discarded when lock ran without
    `--modinfo` (`:1410`, `:1662`).

15. **Test false confidence concentrates exactly on the seams above.**
    The suite is strong on the synthetic-family core (103 tests, ~82% of
    executable lines; fake-fetcher hash/URL-dropping/disagreement,
    parts-once-by-hash with independent hashlib checks, parity
    corruption, fixes-tar determinism, stale-lock refusal, hand-worked
    FAT geometry, byte-freshness of emitted files, no silent skips, CI
    wiring real via `host-tests.yml` → `tests/run.sh linux`). But: the
    entire CLI and real I/O paths are untested and nothing in-tree calls
    them — `main()` (`:1728-1806`), `UrlFetcher`, `zstd_cli`,
    `write_files(check_only=True)`; no script/Makefile/workflow invokes
    `catalog.py` in any mode, so argument wiring, exit codes, `--sizes`,
    `SOURCE_DATE_EPOCH`, `board-id`, real HTTPS/cache and real zstd
    framing are first exercised at release time, by hand. Mutation demo:
    simultaneously breaking `build --check`'s return code, `zstd_cli`
    flags, the cache key, `path_problems`' 255-char rule,
    `BOARD_ID_KNOWN=0`→`=1`, `read_modinfo` comment skipping and
    `made_from_text`'s fix branch → all 103 tests still pass.
    `CheckRulesTest` only ever mutates the device list, never a pack
    (finding 1). `linux/generated/*` inputs have no freshness gate
    against their producer — hand-editing `generated/rk3566/firmware.json`
    and rebuilding passes everything; measured sizes in `families.json`
    are pinned by tests copying the same numbers (transcription pins).
    The cards golden is produced by `export()` itself and validated by
    the project's own validator against the hand-mirrored schema
    (finding 3); export's questions/boot-none/rocknix/upstream branches
    and lock's fetch-patch default path are unexercised.
    `THIMSY_REGEN_GOLDEN` makes the golden test self-pass and rewrite the
    fixture. The "Python 3.8+" claim (`:51`) is false —
    `Path.write_text(newline=...)` (`:1509`) is 3.10+ — and CI's single
    3.12 interpreter can't catch that class. CI caveats: only
    `linux-next` pushes/PRs into it run the suite, and the Linux step
    sits behind earlier suites in the same job with no `if: always()`,
    so an earlier failure masks catalog results; `installer.yml` never
    runs it.

## Medium-low / low

- **Board-id newline injection via model name** (`:738-758`):
  `BOARD_ID_MODEL` is written unescaped and build doesn't
  schema-validate first; model `X\nBOARD_ID_DEVICE=other` wins the
  device line in S04board's last-wins parse (injected `ENFORCED=0` is
  overridden by the real line after it; `fit.py` rejects bad models).
  Identity confusion / build failure, not enforcement bypass.
- **FAT path rules incomplete** (`path_problems`, `:969`): reserved DOS
  names (`CON`, `AUX`, `COM1`…) pass; component length counted in
  characters not UTF-16 units (200 astral chars = 400 units passes,
  `card_image._split` would refuse); case-clash via `.lower()` misses
  FAT upcase equivalences (ß/SS class). `_dir_entries`' 8.3 regex is a
  subset of `card_image.exact_short`'s — overcounts (safe direction)
  but is a second copy of the rule.
- **`bmap` last partial block** checksum is over the short chunk, not
  zero-padded to BlockSize (`:1236-1245`). No consumer exists yet to
  confirm which the installer/bmaptool expects — pin it down before
  linuxcat lands. Range checksums are pinned only via the self-generated
  golden; empty/all-zero inputs untested.
- **Determinism soft spots:** `jdump` has no `sort_keys` and passthrough
  objects (boot merge, notes, fixes, measured, firmware entries)
  preserve input key order, so semantically identical input with
  reordered keys churns catalog.json/`--check`. `test_build_is_deterministic`
  builds twice in one process — no cross-process/`PYTHONHASHSEED` check
  (no set-iteration leaks found by reading).
- **Variant/name edges** (`_variant` `:147`, `:614-620`): suffix rules
  strip sequentially and can overwrite the same question; a variants
  family with no matching suffix/defaults yields `variant_of == product`,
  empty variant, name `"Foo ()"`; model name is discarded for the
  generated base name on variants unless overridden.
- **Dead/vestigial:** `merge` wrapper (`:124`), unused `rocknix_commit`
  parameter (`:164`), `right_size_mib` used only by tests, `plural`
  defined after use. Override `replace`/`add`, `_reading_firmware`
  `extra_firmware`, and several error branches are untested/dead in
  current data.

## Dedupe

The trust-on-first-use / unbounded-download class (finding 7) and the
installer-side URL-scheme finding were filed in the laptop pass and the
`test_packages.py` review; here they are the same class on the producer
surface, with the new evidence above, not re-raised as separate
installer findings. The LICENCES absence is TODO:1937 — the new part is
that `check`/`lock` neither block nor count it. CI-never-runs-it (the
`test_packages.py` class) does **not** apply: this suite is wired in,
with the caveats in finding 15. No prior PR #160 report covers
`catalog.py` itself.

## Cleared

Deterministic committed output (sorted/membership-only set use, tar
byte-identical under member reordering, epoch/owner pinned); two-URL
agreement when both mirrors respond; strict device-pattern matching;
hardware Wi-Fi/regdb consistency checks; override unknown-key and
id-vs-filename checks; export schema-validates before writing;
catalog-sha guard in export; `path_problems` itself for the paths it is
applied to; subprocess argv-list/no-shell for zstd; tar write-only with
sha256 member names and fixed mode/uid/mtime, no extraction anywhere;
JSON-only parsing, no YAML/pickle/eval; sha256 throughout; no credentials
sent; `--assets-url` https requirement (file:// is the documented test
escape); release string validated in `lock`; FAT geometry single-sourced
from `card_image`; hand-worked FAT arithmetic and exact per-family
info-size strings pinned in tests; no silent skips in the test file.

## Refactors, leverage order

1. One `derive_blockers(device, family, layout)` used by both `build`
   and `check`; `check` recomputes installable from facts, `lock` uses
   release semantics for locked devices, `build` schema-validates its
   output before writing. Kills finding 2 and most of 1's blast radius.
2. Validate the assembled card file-set once, in one place (device +
   each pack combination that can be on): exact/case duplicates, prefix
   clashes, pack paths, per-combination link targets, reserved names,
   UTF-16 lengths — reusing `card_image._lay_out`/`fat_plan` for both
   validation and exact cluster counting, with LICENCES/ and the real
   firmware.json modelled as entries. Kills 1, 8, and the duplicated FAT
   content model.
3. Atomic write helper (temp in same dir + `os.replace`, fsync) for
   write_files/lock/export/cache; lock stages into a temp dir and
   renames, refusing to leave a previous lock beside new assets; build
   deletes/flags stale `.board-id`s. Kills 4.
4. `source_key` as full source identity (repo, made_from, replaces);
   duplicate-path validation before path-keyed lock maps; error on
   override no-ops and pack-pattern misses (or an explicit `optional`
   flag in components). Kills 5, 10.
5. Hash layout+README into the lock (or embed `layout_doc` at lock
   time) and export from locked copies; validate
   min-installer/assets-url/previous existence; quote URL path segments
   and pattern-validate tag/commit/source paths. Kills 6, 11.
6. Strict JSON reader (reject duplicate keys, NaN/Infinity, non-object
   roots) shared via `devicejson`; wrap input-shape errors as
   `CatalogError` with file/field context; schema-validate
   families.json/index/descriptors at build. Kills 12.
7. Decide linuxcat's contract before more export surface: land the Rust
   reader with the promised cross-field checks, or move them into
   `export`/`layout_doc` (sort/validate entries, part-fits-region,
   unknown-image error, board_id required for locked devices,
   games_start = max end + gap). Carry question text and upstream
   package in cards format 1 while it is still unshipped. Kills 3, 14.
8. Split the monolith along existing seams (build/check vs lock/fetch
   vs export vs FAT sizing) once 1–2 land; stream part
   read/compress/hash; pin zstd single-threaded or document
   toolchain-dependent part bytes; full-hash part filenames. Addresses
   13 and the architecture verdict.

## Gaps

Static review plus `/tmp` mutation demos against the committed catalog;
no network fetch (redirect/CDN `..` normalization unverified offline), no
release lock/export run on real images, no device, dedupe by report
text. Whether raw.githubusercontent normalizes `..` before routing, and
which bmap last-block convention the future installer expects, are
unverified.
