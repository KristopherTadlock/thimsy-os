# Adversarial review: `linux/tests/test_card_image.py`

Review only; no fixes. Reviewed at base `373eaef6` (769 lines, 24 tests).
The test and its subject `linux/tools/card_image.py` are byte-identical at
linux-next tip `b7f38abd` and on PR #164 (`af0ddc04`), so every finding
stands at tip and survives #164. Evidence: full read of the test, the
subject, `docs/linux/info-fat.md` and the fwpack fixture spec; the suite run
at base (24/24, 2.9 s); fourteen subject mutations run against copies of the
tree, seven stayed green; probes for unpresented shapes. Deduped against the
`test_post_image.py` review (fake genimage, argv subsets, failure arms there)
and the `test_defconfig.py` review (fragment-merge oracle) — neither covers
this file's FAT reader or fixture. The suite does run in CI
(`tests/run.sh linux` in host-tests.yml).

## Verdict

One of the strongest suites in the queue: an independent FAT reader written
from the spec, literal geometry/short-name tables, and a golden fixture held
byte-for-byte (sha256 plus sector dumps) across five cases, which is also the
parity contract with the installer's `fatpack.rs`. False confidence is at
the fixture's edges: the golden's *coverage* is not pinned, the reader is
blind to duplicates and slack, and several validation/boundary arms are
deletable green.

## Medium-high

### 1. The golden fixture's coverage is not pinned, and it regenerates itself

`--write-fwpack` (in this same module) rewrites `spec.json`, the expected
manifest, the sector dumps and every hash from the current writer. The tests
then prove the writer reproduces whatever the spec now says. What is pinned:
the five `(size, firmware)` case combinations (`test_each_case_byte_for_byte`,
a subset assertion that happens to equal today's five cases) and that some
`link_to` entry exists. What is not: the firmware inventory (19 paths today —
deleting an entry and regenerating stays green, shrinking the
Python/Rust parity surface silently), case names, `packs` (one element, so
pack order/duplication parity with `fatpack.rs` is unpresented; sorting
`packs` in `firmware_json` is a green mutation, though the spec leaves order
to the writer, so the two writers could diverge), epoch/model/release/
manifest_version values. `test_inputs_are_the_spec_s` also checks the spec's
serial and label against the subject's own `volume_serial`/`INFO_LABEL`
(self-oracle; the literal `"THIMSY-INFO"` in the read-back test and the
golden hashes are what actually pin them today).

### 2. The independent reader is blind to duplicates and slack

`read_fat` is the shared oracle — `test_post_image.py` imports it too, where
no golden hash backs it up. Probe-verified blind spots: a duplicated
directory entry silently overwrites in the `files`/`shorts` dicts (same
path, or two paths sharing one short name — short-name uniqueness per folder
is never asserted); nonzero slack after the root terminator, in a file's
last cluster, in unused FAT entries/clusters and in the boot sector's
unused bytes all pass, though info-fat.md 6 says "everything else is 0";
the OEM name and the not-bootable bytes are never read (mutating either is
red here only because the golden hashes catch it, not the reader); a chain
ending in any value `>= 0xFFF8`/`0xFF8` is accepted rather than the spec's
exact end mark. The reader's internal checks are bare `assert`s, so under
`python -O` they vanish while the dict-based assertions remain (CI does not
use `-O` today).

### 3. Boundary and validation arms deletable green (mutation-verified)

- Root-area exact fit: 255 long-name files plus one exact name is exactly
  512 entries and fits (probe); changing the refusal to `>= ROOT_ENTRIES`
  stays green — only the 300-file overflow is presented.
- `hidden_sectors` range check: deleting it stays green (no out-of-range
  call presented; the value would wrap in `struct.pack`).
- `volume_serial`'s `or 1`: deleting it stays green — the zero-serial
  release/device pair the spec calls out is never presented.
- `pin_cfg` indentation: emitting two spaces instead of a tab before
  `disk-uuid` stays green (the added-lines check is a substring test);
  genimage accepts it, but the byte-identical-rebuild claim rests on
  formatting nothing pins.
- `readme_text` substitution order: swapping the `@MODEL@`/`@VERSION@`
  replaces stays green. Probe: a model string containing `@VERSION@` is
  expanded, and one containing `@FOO@` is refused as an "unknown
  placeholder" in the template — values are substituted into, not treated
  as literal text, and no test presents a placeholder-shaped value.

### 4. `firmware_json` inputs are trusted, not validated

The one format test and the fixture present only well-formed entries.
Probe-verified accepted: negative `bytes`, negative `manifest_version`, a
non-hex `sha256`, extra keys silently dropped, duplicate/unsorted `packs`.
Duplicate paths keep the first (asserted) — but which duplicate is "first"
depends on the caller's list order for equal paths, since the sort key is
the path alone. If `catalog.py`/the installer are the only callers and they
validate, that contract is neither stated in the docstring nor pinned here;
the parity fixture cannot catch the two writers disagreeing on any of it.

### 5. CLI failure arms sampled once

`cmd_info` is presented only with the two real board cfgs and a too-big /
unknown-placeholder README. Unpresented: a cfg with no info partition or two
of them, an info offset not a multiple of 512 (silently floored into
`hidden_sectors`), `--model` omitted (device id used), negative `--epoch`
(clamped, unpresented at the CLI), and a pre-existing output file surviving
a refusal. `cmd_cfg`'s check-fails arm (pinned text written to `.tmp`,
`gpt_check` rejects it, tmp unlinked, refusal) is never presented — e.g.
the rk3566 cfg pinned with `--family qemu-aarch64-virt`; only the
hand-set-GUID refusal and the success path run. An `OSError` mid-write
leaves the `.tmp` behind in both commands, also unpresented.

## Medium

- API misuse escapes as `struct.error`, not `Refused`: attribute bits
  `>= 256`, a serial `>= 2**32`, a file attribute carrying `ATTR_DIR`
  (reader then treats it as a folder and its chain walk asserts). Callers
  passing only spec-shaped values is assumed, not pinned.
- `BOARDS` is a hand-written two-family dict: a third board's
  `genimage.cfg` would never be pinned or info-tested by this suite, and
  nothing checks the dict against `board/` or `gpt_check.FAMILIES`.
- `make_fat` itself runs only at 1/64/96 MiB; the 16 MiB FAT12/FAT16
  boundary and 32/128/256 MiB are geometry-numbers only. `fat_plan`'s
  `dirs` parameter and folder-cluster accounting are presented once
  (one file, no folders).
- Duplicate `FatDir` entries merge attributes by OR (probe: hidden then
  system gives both); a `FatDir` for a path a file also claims is refused
  only via the file-side clash — the dir-side shapes are unpresented.
- Reserved DOS names (`CON.TXT`, `AUX`) are exact short names and written
  as-is (probe); the spec's path rules allow them, so this is a
  Windows-reader question the suite never presents, not a spec violation.
- No test-count floor: discovery silently running fewer tests (a renamed
  class, a collection error in a sibling module) is green. `read_dumps`
  overwrites duplicate sector entries and trusts hex line lengths.
- Astral-plane names (surrogate pairs) round-trip (probe) but are never
  presented; the 255-unit limit is presented only at exactly 255, not 256.

## Cleared

- The reader genuinely is independent: BPB fields, LFN checksum/order/
  padding, `.`/`..`, chain loops, cluster accounting and timestamps are
  checked from the spec, and literal tables pin geometry for ten sizes and
  short-name generation including `~10` overflow.
- Golden byte-for-byte over FAT12/FAT16, with/without firmware, 2 KiB and
  4 KiB clusters; read-back asserts every file, link copies, attributes
  and stamps.
- Red under mutation: end-mark value, OEM name, hidden/system attribute
  swap, label lower-casing, one-cluster folder cap, `..` always root,
  duplicate-path last-wins in `firmware_json`. Deep nesting, multi-cluster
  folders and the exact 512-entry root all work (probes) — they are
  unpresented, not broken.
- Determinism (same arguments, same bytes/text), serial name-basis,
  epoch clamping at both ends, clash refusals in both orders, and the
  hand-set GUID refusal at both API and CLI level.

## Refactors, in leverage order

1. Pin the fixture inventory: case names, firmware paths, and at least two
   packs in a stated order, so regeneration cannot shrink parity coverage
   silently.
2. Make `read_fat` exact: duplicate path/short detection, slack-is-zero,
   OEM/boot bytes, exact end mark; raise instead of `assert`.
3. Present the boundary arms: exact 512-entry root, zero serial,
   out-of-range hidden sectors, placeholder-shaped model text.
4. Present the CLI failure arms (no/duplicate info partition, unaligned
   offset, family mismatch check-fail, pre-existing output).
5. State and pin the `firmware_json` caller contract, or validate in the
   function; discover boards instead of hand-listing them.

## Gaps

No device or Windows/macOS mount run; `fatpack.rs` parity assessed from the
fixture and spec, not by running the installer; tip/#164 by diff (both
byte-identical for test and subject).
