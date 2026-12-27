# Adversarial review: `linux/tools/gpt_check.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,123 lines). The file is
byte-identical at current linux-next `5567085d`, and PR #164
(`af0ddc04`) does not touch it, so every finding stands at tip and
survives #164.

Evidence: static review of the file, its callers
(`board/common/post-image.d/40-gpt-check.sh`, `test_layout.py` via
`check_genimage`, `card_image.py`/`catalog.py` importing
`pinned_guid`), and host probes against images/cfgs built with
`test_gpt_check.py`'s independent writer. The existing suite at
base: 64 tests, OK, 2 skipped (the sfdisk cross-checks; sfdisk not
present in this VM). Probe-verified findings are marked.

## Architecture verdict

The shape is right and unusually disciplined: one independent GPT
reader (no genimage/sfdisk code), one shared `check_layout` so an
image and a `genimage.cfg` are held to the same E.6 rules, both
headers and both entry arrays CRC'd and compared byte-for-byte,
the vold rule, the tail rule and the pinned-GUID rule each stated
once with their decision references. The weaknesses are at the
edges of that core: card mode's vold rule is only half stated,
entry attributes are parsed and reported but never judged, the
idbloader check can be satisfied by nothing at all, and the
genimage.cfg reader is a permissive re-implementation whose
silences (duplicate keys, a second `hdimage`, unknown options)
diverge from what it is meant to mirror.

## Medium-high

### 1. Card mode accepts zero vold-mounted entries: retired `info`, no `games`

The docstring's rule is "exactly one" (`:33-38`), and
`check_thimsy_layout` allows `info` retyped Linux reserved in card
mode (`:389-391`) while `games` is only expected if a sixth entry
exists (`:378-379`). But `check_vold`'s card branch only errors
on *more than one* public entry (`:514-516`). Probe-verified: a
card with `info` retired and no `games` entry passes `--mode
card` with no errors. That is precisely the state OA-2 exists to
prevent — no volume vold can mount, Android offers to set up
(format) the card — reached by an interrupted D60firstboot that
retyped `info` before `games` was ready, or by `games` being
deleted later. The pre-games card the tests pin
(`test_card_before_games_is_made`) has `info` still basic data;
the retired-without-games state is the one combination of the
2×2 (info basic/retired × games absent/present) that is never
valid, and it is the one not checked. The same hole exists with
`--layout none`: a card with no public entry at all passes.

### 2. GPT entry attributes are never checked, in images or in cfg

`parse_entries` reads `attrs` (`:682-693`) and `as_dict` reports
them (`:214`), but no check reads them; `check_genimage` likewise
ignores genimage's `bootable` option and any attribute-setting
key. Probe-verified: `info` with hidden + read-only +
required-to-function attributes passes image mode, `root` with
the legacy-BIOS-bootable bit passes, and `bootable = "true"` on
the `info` partition passes the cfg check. Nothing in the tree
sets attributes deliberately (no `bootable`/attribute key in
either board cfg, no attrs in D60firstboot's or the updater's
sfdisk use that the checker models), so the layout's implicit
contract is attrs = 0 — but a basic-data `info` carrying the
hidden/no-drive-letter bits is exactly the kind of entry Windows
will not surface, undercutting OA-2's "anyone who opens it on a
PC finds README.TXT", and required-to-function/no-block-io bits
change how other tools treat the entry. A checker that parses a
field, prints it in JSON, and never judges it invites the next
genimage/sfdisk change to set it unnoticed.

### 3. The idbloader check is satisfied by an empty or absent loader

`find_idbloader` with a size returns a region of
`max(1, ceil(size/ss))` sectors (`:703-706`), and the only
content check is a *warning* if the magic is not `RKNS`
(`:815-819`). Probe-verified: `--idbloader-size 0` and
`--idbloader-size -5` on an image with no loader bytes at all
both pass (one warning). `40-gpt-check.sh` passes the size of
`idbloader.img` genimage took, so a zero-byte or truncated-to-
nothing loader artifact — present, so the script's `[ -f ]` test
passes — ships an unbootable card through the step whose job is
to stop it, with the warning buried in build output. Relatedly,
omitting `--family` on an image whose parent directory is not
named for a family silently disables the idbloader rules
entirely (`family_from_path`, `:1040-1043`; probe-verified pass
with no loader), so the manual invocation the docstring invites
is weaker than the build's. A non-positive size is never
validated in `main` either (`:1076-1078`).

### 4. The genimage.cfg reader silently absorbs constructs it should refuse

`genimage_layout` keeps the *first* `hdimage` section
(`:912-915`), collapses duplicate keys last-wins in every options
dict (`:916-917`, `:921`), and ignores unknown options and
nested sections entirely. Probe-verified against the real
rk3566 cfg: appending a second `hdimage { partition-table-type
= "mbr" }` passes, a duplicated `offset` whose last value is
correct passes, `bootable = "true"` passes (finding 2), and
pointing `info`'s `image` at `rootfs.erofs` passes the cfg
check (the image-mode sniff would catch that one later;
`test_layout.py` pins image names separately, cited not
re-raised). Whether libconfuse/genimage rejects duplicates and
a second `hdimage`, takes the first, or takes the last was not
verified here — but in every case the static check and the tool
it mirrors can disagree, and `test_layout.py`'s green then
certifies a cfg genimage reads differently or refuses. A mirror
checker should refuse what it does not model: duplicate keys,
duplicate sections, and options outside an allowlist.

## Medium

- **Filesystem "carries" is signature-only** (`sniff_filesystem`,
  `:559-574`). A boot sector with `FAT12   ` and `0x55AA` and
  nothing else — which is literally the test fixture — passes as
  `info`'s FAT; an `EXFAT   ` OEM string passes as `games`. No
  BPB geometry, FAT table, exFAT boot checksum or backup boot
  region is examined, so a corrupt-but-signed `info` (the state
  vold would report unmountable, risk 13) passes. The build's
  other steps verify the real `info` FAT's contents; the card
  mode check, where no other step runs, is where this bites.
- **`--sector-size 4096 --genimage` is broken by a hardcoded
  LBA.** `check_genimage` passes `entries_end_lba=33`
  (`:964-966`, the 512-byte/128-entry layout) regardless of
  `ss`; probe-verified, the real rk3566 cfg at `ss=4096` fails
  with "the idbloader (LBA 8) overlaps the primary GPT entry
  array (ends LBA 33)". The image path is sector-size generic;
  the cfg path only pretends to be.
- **Malformed cfg input escapes as tracebacks, not exit 2.**
  `main` catches only `OSError` (`:1094-1097`). Probe-verified:
  a non-UTF-8 cfg raises `UnicodeDecodeError`, a
  `gpt-location = "banana"` raises `ValueError` from the
  unguarded `parse_size` at `:985` (the guarded call is only
  around `genimage_layout`, `:946-949`), and ~3000 nested
  sections raise `RecursionError` from the recursive `block()`
  (`:873-899`). All exit 1 with a traceback, contradicting the
  documented "2 usage error or the input could not be read" —
  and in a build log a traceback reads as a checker bug, not a
  bad cfg.
- **CLI flags are silently ignored in combination.**
  `--genimage --mode card` checks as a written image
  (`check_genimage` hardcodes `mode="image"`, `:965`;
  probe-verified exit 0 on the rk3566 cfg), `--idbloader-size`
  is ignored with `--genimage`, and `--release/--device` in
  card mode do nothing (the card branch of `check_guids` never
  reads them, `:546-553`). Each is a plausible operator
  invocation that reports "ok" for a check that was not run.
- **Card-mode pinned-GUID check covers only the image's five
  names.** `check_guids` flags version-5 GUIDs only for entries
  named in `THIMSY_LAYOUT` (`:548-550`); probe-verified, a
  `games` entry carrying a name-based GUID passes card mode,
  and `uboot_next`/`boot_next`/`root_next` are likewise exempt.
  The disk GUID is covered. If D60firstboot/the installer
  randomises only what OA-9 lists, a trial entry created from a
  pinned template would share its GUID across cards unnoticed.
  (The version test itself is also one-directional: any v5 is
  flagged even if not Thimsy's, while a v1/v3 GUID — equally
  not the random v4 D60 writes — passes.)
- **Protective-MBR and header checks stop short of the spec
  they cite.** MBR boot code and the CHS fields are unchecked
  (probe-verified: boot code + `FE FF FF` CHS passes); the
  entry array may be far below the UEFI 16 KiB minimum
  (`n_entries` ≥ 1, `entry_size` ≥ 128 is all that is required,
  `:648-654` — the thimsy layout's nine entries bound this in
  practice, `--layout none` does not); primary and backup
  header sizes may differ. None of these breaks the current
  images; all are places a future writer change passes a
  checker whose docstring claims the protective MBR and headers
  are checked.

## Medium-low / low

- `find_idbloader` without a size scans from LBA 64 to the
  first entry reading every sector (`:707-720`); on a corrupt
  card whose first entry sits far out (or an empty table, where
  the limit is the whole disk) that is an unbounded read of a
  possibly multi-GB device before any layout error is reported.
  The build path always passes a size; manual card checks do
  not.
- `Image` opens the path without checking it is a regular file
  or block device (`:585-589`): a FIFO blocks forever on open,
  and short reads are never length-checked (`read`/`read_at`,
  `:594-600`) — mostly fail-closed via CRC/signature errors,
  but the failure mode is a hang or a misleading message rather
  than "could not be read".
- `pinned_guid` joins release/device/what with bare colons
  (`:245`), so `("a:b", "c")` and `("a", "b:c")` pin the same
  GUIDs. Release and device ids are controlled strings today;
  the namespace derivation is load-bearing for OA-9 and worth
  length-prefixing before a device id ever contains a colon.
- `parse_size` accepts hex and `k/K/M/G/T` suffixes
  (`:902-910`) — a superset of what the board cfgs use; if
  genimage's size grammar is narrower, the cfg check passes
  sizes genimage refuses (fail-closed at build time, false
  confidence in `test_layout.py`). `_truth` similarly maps any
  unrecognised `in-partition-table` value to false, turning a
  typo into a raw region — caught downstream by the layout
  check, but reported as a layout error, not a parse error.
- Entry names with lone UTF-16 surrogates decode without error
  (`:685-688`) and would raise on printing the error report;
  names are compared exactly, so this is cosmetic.

## Checked and cleared

Both headers' signature/revision/size/CRC/reserved/trailing
bytes, self/alternate LBAs, usable range, entry-array placement
in both directions; both arrays' CRCs and byte equality; hybrid
MBR refusal; entry usable-range, table-order-equals-disk-order,
adjacent-overlap and 1 MiB alignment (with the games-to-end
exception); the E.6 tiling, pair halves in both modes, trial
entries 7–9 (slot, type, exact spare half, pairwise overlap
including against active entries); `info` placement and size
rule in both `--info-mib` and free forms; the tail/games-gap
arithmetic in image and card modes; vold public/private types
and the entry-7 cap; GUID zero/duplicate refusal and pinned
values in image mode, hand-set GUID refusal in board cfgs;
cfg required explicit offset/size, type-GUID shape, sector
alignment, `info` naming an image. Region sizes other than
`info` are deliberately relative (tiling derives from the
entries' own sizes): absolute sizes are pinned by
`test_layout.py` against the board cfgs and by genimage
refusing an image that does not fit its partition, so the
checker not re-pinning them is a reasonable split, noted here
because it is invisible from the file alone.

## Refactors, in leverage order

1. State card mode's vold rule as the 2×2 it is: exactly one
   public entry, and `info` retired implies `games` present
   (and vice versa) — one check in `check_vold`/`check_layout`,
   with the missing combination added to the tests.
2. Judge attributes: thimsy entries must carry attrs 0 in
   images, and the cfg reader must model or refuse
   `bootable`/attribute options. Same change: make the cfg
   reader refuse duplicate keys, a second `hdimage`, and
   unknown options (allowlist), so the mirror cannot silently
   diverge from genimage.
3. Idbloader: reject non-positive `--idbloader-size`, treat a
   zero-length loader region as an error, and make the magic
   check an error when a size was supplied (the build path);
   consider requiring `--family` for image mode instead of
   guessing from the path.
4. Error discipline: cfg read/parse failures (decode, size,
   nesting depth) become report errors / exit 2; derive
   `entries_end_lba` from `ss`; refuse or honour the
   `--genimage`/`--mode`/`--release` combinations instead of
   ignoring them.
5. Deepen or rename the filesystem sniff (BPB/exFAT boot-region
   sanity) for card mode, and extend the card-mode v5-GUID
   check to every entry, `games` and trial entries included.

## Gaps

Static review plus host probes with the test suite's writer; no
genimage/libconfuse run, so duplicate-key/second-`hdimage`
semantics on the genimage side are unverified and finding 4 is
framed as divergence risk; no device/vold run, so attribute and
signature-only-filesystem consequences are from platform
semantics; the sfdisk cross-check tests skip in this VM.
Deduped against the main adversarial review and the
sdcard/storage/catalog reviews (build-step and installer-side
GPT handling cited there, not re-raised).
