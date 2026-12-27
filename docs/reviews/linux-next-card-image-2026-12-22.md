# Adversarial review: `linux/tools/card_image.py`

Review only; no fixes. Reviewed at queue base `373eaef6` (674 lines). The
file is byte-identical at linux-next tip `fe5b0e7a`, so every finding stands
at tip. Evidence: full read of the subject, `docs/linux/info-fat.md` (the
spec it implements), the `gpt_check` layout/GUID helpers it calls, and its
callers (`28-info.sh`, `30-genimage.sh`, `catalog.py`); the existing suite
run at base from an extract (24/24); targeted probes for the shapes below.
Deduped against the `test_card_image.py` review (golden-fixture coverage,
reader blind spots, deletable boundary arms, `firmware_json` input trust,
CLI failure arms, `struct.error` API misuse, reserved DOS names), the
`gpt_check.py` and `test_post_image.py` reviews — findings here are new
mechanisms in the subject, not re-filings of those.

## Verdict

A careful spec writer: geometry, short/long names, cluster allocation and
the boot sector follow info-fat.md closely enough that the golden fixture
holds two writers to the same bytes, and `pin_cfg` refuses hand-set GUIDs
and read-back-checks its output. The weaknesses are at the seams where a
second, weaker interpretation of the same input is trusted: `pin_cfg`
inserts GUIDs by line regex into a file it parsed properly, `cmd_info`
identifies the info partition by name alone, and the planning/manifest APIs
accept shapes `make_fat` would refuse — or silently drop.

## Medium-high

### 1. `pin_cfg` inserts by regex into sections the parser does not see

`pin_cfg` parses with `gpt_check.genimage_layout` (a real tokenizer), then
inserts `disk-uuid`/`partition-uuid` by scanning lines for
`^\s*hdimage\s*\{\s*$` and `^\s*partition\s+([^\s{]+)\s*\{\s*$`, anywhere in
the file. Probe-verified divergences, all returning success:

- A `partition info {` in a *different, non-hdimage* `image` block before
  the card image gets the pinned `partition-uuid` too (2 insertions for one
  table entry). `cmd_cfg`'s read-back does not catch it:
  `check_genimage` only examines hdimage images, so the extra GUID — in an
  image genimage will also build — passes.
- A raw (`in-partition-table = "false"`) partition sharing a table entry's
  name gets the entry's UUID inserted as well; the read-back ignores raw
  regions' UUIDs, so this also passes `cmd_cfg`.
- A `partition info {` nested inside the `hdimage {` block (which the
  parser treats as an hdimage sub-section and ignores) gets a UUID; the
  read-back's hdimage options dict drops list values, so it passes too,
  leaving genimage to reject or misread a section neither checker modelled.
- The mirror image fails closed but wrongly: a quoted partition title
  (`partition "info" {`, which the parser reads as `info`) and a one-line
  `hdimage { partition-table-type = "gpt" }` are refused as missing,
  because the regex is the authority for placement while the parser is the
  authority for content.

The read-back check is real but checks the parser's view, not the text that
was actually produced; the two views differ exactly where the regex is
looser than the grammar.

### 2. `cmd_info` identifies the info partition by name alone

`cmd_info` picks partitions whose name is `info` and checks nothing else
about them: not `in_table`, not the basic-data type GUID, not the entry
index. Probe: a cfg whose only `info` is `in-partition-table = "false"`
and typed Linux-reserved still gets a 64 MiB FAT written and exit 0. The
caller (`28-info.sh`) checks only that the size matches `CARD_INFO_MIB`,
and the type/index rules are only enforced later by `40-gpt-check.sh` on
the finished image — so a board cfg that retypes or raw-marks `info`
produces a plausible `info.vfat` that vold will never mount (the exact
OA-2 failure the partition exists to prevent), discovered a full image
build later instead of at the step that made the filesystem. (The
unaligned-offset flooring is already filed in the test review.)

## Medium

### 3. `fat_plan` does not refuse as `make_fat` would

The docstring promises "refuses as it would", but a negative `FatFile.size`
is never checked: probe, `fat_plan(1 MiB, [FatFile("a", size=-100000)])`
returns `(-195, 2003)` — negative clusters *used* — and a large negative
size offsets real files, so an over-full pack plans as fitting
(`size=-10**9` plus a 100 MB file on 64 MiB plans at -439,452 clusters).
`make_fat` refuses the same input via the size/data mismatch check.
No production Python caller uses `fat_plan` today (tests only; `catalog.py`
uses `fat_geometry`), but it is the named Python mirror of the installer's
`fatpack::plan` fit count, so the contract other code is written against
is the one that is wrong.

### 4. A manifest without firmware is silently dropped

`info_tree` refuses firmware without a manifest, but the converse —
`make_info_fat(..., manifest=b"...")` with `firmware=None` — silently
produces the no-firmware volume: no `firmware.json` in the image
(probe-verified). Since `S00base` treats a missing `firmware.json` as "no
pack", a caller that builds the manifest and forgets the file list (or
passes an empty list from a failed enumeration upstream of the
`is not None` check) ships a card whose firmware is silently unused,
with no error at write time. The asymmetry is the finding: one direction
is a refusal, the other is silence.

### 5. Predictable `.tmp` output path follows symlinks

Both commands write `args.out + ".tmp"` with a plain `open(...)` and then
`os.replace`. Probe: with `info.fat.tmp` pre-planted as a symlink to a
victim file, `cmd_info` truncates and overwrites the victim with the
64 MiB image, then replaces the symlink itself onto `info.fat`, leaving
the output a symlink to the victim. Same shape in `cmd_cfg`. The build
directory is normally trusted, but `cards/<id>/` is also where linked-in
inputs land (`30-genimage.sh` links files into it), and neither command
uses `O_EXCL`/`O_NOFOLLOW`, fsyncs before the replace, or preserves the
replaced file's mode. (The leftover-`.tmp`-on-`OSError` arm is already
filed in the test review; the symlink mechanism is new here.)

## Medium-low

- **Attribute bits are unvalidated beyond the filed cases.** The test
  review filed `attr >= 256` and `ATTR_DIR` on a file; equally, a file
  with `ATTR_VOLUME|ATTR_LFN` is written with attribute `0x2f` — an entry
  readers treat as a long-name/volume entry, not a file — and a `FatDir`
  with `ATTR_VOLUME` likewise. Spec section 7 allows only hidden/system
  additions; nothing enforces that set.
- **`readme_text` only recognises upper-case placeholders.** A template
  containing `@model@` passes through unsubstituted and unrefused, though
  spec section 9 says a leftover placeholder is refused; a lone `\r` in
  the template also survives into the output (only `\r\n` and `\n` are
  normalised to CRLF). (Placeholder-shaped *values* are already filed.)
- **Quadratic folder handling.** `_folder` and the clash check rescan
  siblings with `upper()` per file: planning 5,000 files in one folder
  takes ~4.6 s here, so ~20k firmware files would be over a minute in
  `fat_plan`/`make_fat` before any bytes are written. Today's packs are
  far smaller; this bounds how large a pack the tool can be handed.
- **Exit-code contract leaks.** Invalid UTF-8 in the cfg or README exits
  2 ("usage") via the `ValueError` catch, not 1 ("refused"); a lone
  surrogate in a file name raises `UnicodeEncodeError` out of `_split`
  instead of `Refused`. Both are caller-visible only at the CLI/API edge.
- **GUID name ambiguity at the API level.** `pin_cfg`/`volume_serial`
  pass release/device into `pinned_guid`'s colon-joined string unchecked,
  so `("a:b", "c")` and `("a", "b:c")` pin identical GUIDs/serials
  (probe-verified). The CLI guards both fields, so this is API-only, but
  `catalog.py` calls `volume_serial` directly with values from its own
  files.

## Cleared

- Geometry across the spec table (1–256 MiB) and beyond matches
  info-fat.md section 2, including the 16 MiB FAT12/FAT16 switch and the
  cluster-count guard bands; sizes with no in-range cluster size refuse.
- Short/long name generation, exact-name priority, sorted order, root
  entry cap, pre-order cluster allocation, FAT12 packing and the
  13-unit no-terminator case all follow the spec; Unicode full-uppercase
  clash detection (`ß`/`SS`, `ﬁ`/`FI`) is as specified.
- `pin_cfg` refuses hand-set disk/partition UUIDs, multiple hdimage
  images, and missing placement lines; duplicate table names get the
  same UUID twice but `cmd_cfg`'s read-back rejects the duplicate entry.
- Determinism: same arguments, same bytes (suite-pinned); epoch clamping
  at both FAT ends; serial never zero.

## Refactors, in leverage order

1. Make `pin_cfg` insert by parser position (token offsets from
   `parse_genimage`), or verify the produced text inserts exactly the
   parser-visible sections — one interpretation of the cfg, not two.
2. Have `cmd_info` require the `info` partition to be in-table and
   basic-data typed (the OA-2 contract), refusing otherwise.
3. Validate `FatFile.size >= 0` in `_lay_out` so `fat_plan` and
   `make_fat` refuse the same inputs; refuse manifest-without-firmware
   in `info_tree`.
4. Write outputs via `O_EXCL|O_NOFOLLOW` temp files in the target
   directory, fsync before replace.

## Gaps

No genimage run (whether genimage rejects the extra-UUID shapes in
finding 1 is by its documented grammar, not observed); no device/vold
mount; `fatpack.rs` parity assessed from the spec and fixture, not by
running the installer. Suite run from a base extract with `TMPDIR` on
disk (24/24); probes as noted.
