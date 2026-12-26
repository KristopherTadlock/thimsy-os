# Adversarial review: `linux/tests/test_gpt_check.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (692 lines, 64 tests). The test file and
its subject `linux/tools/gpt_check.py` are both byte-identical at current
linux-next `b7f38abd`, so every finding stands at tip.

Evidence: the suite run from a base extract (64 tests, OK, 2 skipped — the
sfdisk cross-checks; sfdisk is absent in this VM but CI installs
util-linux, so they run there), 24 named mutation probes against the
subject, and direct probes of fixture shapes the suite never builds.
CI wiring verified by reading: `tests/run.sh linux` → `linux/tests/run.sh`
→ unittest discovery over `linux/tests`, run by host-tests.yml on
linux-next pushes/PRs. Deduped against the `gpt_check.py` subject review:
the retired-`info`-without-`games` hole, unchecked entry attributes, and
signature-only filesystem sniffing were filed there; below is what this
suite fails to pin, not those findings re-raised.

## Verdict

A genuinely independent writer — images built byte by byte from the UEFI
layout, not through the reader — and the layout/vold/tail/GUID/trial rules
are pinned case by case with exact `errors == []` on the good shapes.
The weakness is the fixture's one geometry: 512-byte sectors, 128×128-byte
entries, 92-byte headers, every tiled region exactly 1 MiB. Whole arms of
the header/MBR/entry validation are never presented, so they can be
deleted green; and several constants are only bounded from one side.
19 of 24 mutation probes stayed green.

## Medium

### 1. Header, MBR and entry validation arms are deletable green

The writer only ever emits well-formed headers, so the checks for
revision, reserved field, trailing header bytes, my/alternate LBA,
usable-range sanity, entry-array placement (both directions),
entry-size/n-entries bounds, the MBR bootable flag, MBR start LBA and
MBR length, entries outside the usable range, duplicate/empty names,
ends-before-starts, size alignment (only start alignment is presented),
empty-slot-with-nonzero-bytes, and bytes after a name's terminator can
all be switched off and the suite stays green (each mutation-verified,
grouped). What is pinned: signatures, both CRCs, backup array equality,
hybrid MBR, MBR type, backup header missing/truncated image. A future
writer (genimage, sfdisk, D60firstboot) drifting in any of the unpinned
fields would pass the checker whose docstring claims those fields are
checked, and this suite would not notice the checker losing them either.

### 2. One geometry: unequal tiled regions never presented

Every fixture region is 1 MiB, so `region_pairs` advancing by
`2 * p.sectors` is indistinguishable from advancing by a fixed 2 MiB —
that mutation stays green. A valid image with uboot 2 MiB, boot 1 MiB,
root 3 MiB (probe-verified: checker accepts) is never built, nor an
invalid one whose tiling only breaks when sizes differ. The real boards'
regions are not all 1 MiB; the shrunk layout shrank away the dimension
the tiling arithmetic exists for. Same shape: sector size is always 512
(the `--sector-size 4096` path and `ss`-scaled LBAs are unpresented
here; the cfg-side 4096 breakage was filed in the subject review), and
entry count/size never vary from 128/128.

### 3. Constants bounded from one side only

- `INFO_MAX_MIB` 256→128 stays green: 64 MiB passes and 288 MiB fails,
  but the 256 MiB boundary itself (probe-verified valid) is never
  presented, nor is 32 MiB, the smallest step.
- The public-entry cap is only presented from above (games in slot 8
  fails); a public entry at exactly entry 7 (probe-verified valid,
  thimsy=False card) is never built, so the cap's lower side is pinned
  only by the error message's wording.
- `VOLD_PRIVATE_TYPES`: only Android expand is presented; deleting the
  Android meta entry stays green.
- `sniff_filesystem`: NTFS, EROFS and FAT32 branches can be deleted
  green; only FAT12, exFAT, ext4 and none are presented. (The
  signature-only depth is the subject review's finding; this is the
  branch coverage.)
- A zero unique GUID on an entry (only a zero disk GUID and a repeated
  GUID are presented) can be allowed green.

### 4. Trial-entry and CLI arms sampled, not covered

`check_next` is pinned for boot_next/root_next slot, type and spare-half
placement and for overlap with the active entry, but skipping
uboot_next's slot/type/placement checks entirely stays green, and
trial-vs-trial overlap, duplicate trial names, and a trial entry with
the right start but wrong size are unpresented. On the CLI side:
`family_from_path` can be ignored (every test passes `--family`
explicitly; the path-derived family is the manual invocation's whole
point), `--mode card`, `--layout none`, `--genimage`, `--sector-size`
and `--idbloader-size` never go through `main` here (genimage and the
post-image invocation are covered by `test_layout.py`/`test_post_image.py`,
cited not re-raised), the qemu-with-idbloader warning is deletable
green, and JSON output is asserted for five fields of one good image —
errors/warnings/info shape on failure is unpinned. `assertFails` is
substring-only with no error-count assertion, so spurious extra errors
in every failing case would stay green; warnings are asserted in only
three tests.

## Medium-low / low

- Self-oracle seams in an otherwise independent writer: `updated()`
  takes trial slots from `gpt_check.NEXT_NAMES`, so the good-trial test
  cannot catch a wrong slot table (the wrong-slot test pins boot_next's
  8 by message; uboot_next/root_next slots are unpinned), and `pinned()`
  builds fixtures from `pinned_guids` — mitigated by
  `test_pinned_guid_values` recomputing the derivation independently,
  which is the right pattern and makes the NEXT_NAMES borrowing stand
  out.
- The sfdisk cross-checks (the only truly external writer) cover a good
  image and one basic-data failure, both as qemu (no idbloader), with
  GUID randomness/version unasserted; they skip wherever sfdisk is
  absent, which includes this VM and any non-CI run without util-linux,
  with no count floor anywhere to notice the suite shrinking.
- `entry()` supports `attrs` but no test ever passes it — the fixture
  hook for the subject review's attributes finding exists and is unused.
- Image-size-not-a-sector-multiple and too-small-image guards are
  deletable green; a truncated-to-header image is presented only via
  the backup-header path.
- `tearDown` ignores rmtree errors and the missing-file CLI test swaps
  `sys.stderr` by hand; cosmetic.

## Checked and cleared

Good rk3566/qemu images with exact error lists; GUID mixed-endian known
vector; UTF-16LE names; primary/backup CRC and array-difference
detection; overlap, wrong name/type/order, missing spare, uboot not at
16384; idbloader missing/runs-into/fits-exactly/no-RKNS-warning; info
missing/unformatted/exFAT/misplaced/sized, 1/64 MiB and `--info-mib`
agreement both ways, 48/3/288 MiB refused; vold rule in image and card
modes including formatted-basic-data, Linux-fs and expand types,
two-public-volumes, unformatted games, games past entry 7; tail too
short/too long and games-too-early at two starts; pinned GUID values,
release/device sensitivity, zero disk GUID, repeated GUID, booted card
still pinned; second-half active regions, neither-half, uboot-second-
half warning, waiting trial, trial after earlier update, trial on the
active half, trial in a written image; CLI exit codes 0/1/2 and the
release/device pairing refusal.

## Gaps

Suite run from a base extract, not via `tests/run.sh linux` in-tree;
sfdisk tests skipped here (present in CI). 24 named mutations, not an
exhaustive pass. No genimage/vold/device run. Subject findings deduped
against the `gpt_check.py` review; genimage-cfg coverage credited to
`test_layout.py`/`test_post_image.py` by reading, not re-run.
