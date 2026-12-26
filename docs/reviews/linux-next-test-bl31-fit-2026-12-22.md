# Adversarial review: `linux/tests/test_bl31_fit.py` (416 lines)

Reviewed at queue base `373eaef6`. Tip `6ec58779c` is +48/−0 in this
file (commit `29ba805b3`): three configuration tests for the
default-config-named-no-BL31 fix in `bl31_fit.py`, plus a
`GoldenFixtureTest` tying the installer's golden fixtures to
`swap()`. 17 tests pass at base, 21 at tip (both run locally).
Review only; no fixes.

Dedupe: the `bl31.rs` and `bl31_fit.py` reviews already filed the
tool-side defects (signature@1, mixed layouts, dangling references,
segment validation, unbounded I/O, crash-on-malformed-input, ELF
thinness, `_fix_config` partial-reference rewriting) and listed this
suite's missing cases in passing. Not re-raised. What follows is
what this file itself fails to pin, established by mutation: each
"survived" below is a one-line mutant of `bl31_fit.py` at base that
the full 17-test suite still passes.

## Architecture verdict

The independent FDT writer is the right idea and the three-layout
coverage is real — alignment, ELF entry-first ordering, loadables
insertion position, new-segment entry, extract sha256 and
source-hash verification mutants are all killed. But the fixture
only ever builds one shape of FIT (one config, firmware `atf-1`,
loadables present naming `atf-2`…, sha256 on BL31, crc32 only on the
never-replaced fdt, `vaddr == paddr`, every entry `0x40000`), so
several of the tool's headline promises are asserted against values
identical to the input and cannot fail. For the reference
implementation whose output the installer port is golden-tested
against, that is false confidence in exactly the safety-critical
arms (entry point, partition bound, firmware reference).

## Medium

1. **The firmware rewrite is unpinned: old name equals new name.**
   Every fixture config has `firmware = atf-1` and the swap renames
   the entry segment to `atf-1`, so deleting the
   `cfg.set("firmware", …)` line entirely survives the suite
   (mutant). Same class: deleting the configurations `default`
   prop, deleting `load`/`entry` from every kept image, and
   clearing all root props all survive — `check_swapped` asserts
   kept images' data bytes but not their load/entry, the config's
   `fdt` (that one is asserted), or `default`. The installer's
   byte-identical goldens catch the byte-shape versions of these
   if the fixtures are not regenerated, and tip's
   `GoldenFixtureTest` now ties fixtures to `swap()`; but no test
   anywhere builds a config whose firmware names a non-first BL31
   image, so the rewrite semantics themselves remain unpinned at
   tip too.

2. **Extract entry points are never asserted.** The round-trip
   test compares `(load, data)` only and checks `meta` loads,
   `source_kind` and `source_hashes_verified`, never `entry`.
   Mutant: `write_extract` recording `entry = load` survives —
   the extract then swaps in BL31 whose `atf-2` entry prop is its
   load address (`0xfdcd0000` in the fixture) instead of
   `0x40000`, with every test green. There is no extract golden
   (noted in the `bl31.rs` review), so nothing else pins this.
   `make_fit` hardcodes `entry = 0x40000` for every atf image,
   which further masks entry propagation from a FIT source.

3. **The 8 MiB partition bound, its boundary, and CLI exit codes
   are unpinned.** `test_too_large_refused` passes an explicit
   `max_size=8192`; mutants raising the default
   `UBOOT_PARTITION_BYTES` a thousandfold, changing `>` to `>=`
   (exact-fit refused), making `show` always return 0, making
   `CheckError` exit 2 instead of 1, and garbling `describe`
   output all survive. `show`/`extract`/`swap` stdout is
   redirected and discarded throughout, so the operator-facing
   report of what was put on the card is asserted nowhere.

4. **The ELF fixture cannot distinguish paddr from vaddr, and only
   the machine field is exercised.** `make_elf` sets
   `vaddr = paddr` for every segment; mutant `elf_segments` using
   vaddr survives, although paddr is the documented binman
   semantic and the whole point for a vendor ELF that lays out by
   vaddr. Dropping the ELF class/endian check and ignoring
   `e_phentsize` also survive; `test_not_aarch64_refused` mutates
   only `e_machine`. Non-entry segment order is untestable with
   the two-segment `VENDOR` fixture.

5. **`fit_segments` firmware-first ordering is unpinned.**
   Mutant removing the sort in `_bl31_segments` survives: in every
   fixture the default config's firmware is already the first BL31
   image in `/images` order, including the vendor-FIT source
   test. A vendor FIT listing `atf-2` before its firmware image
   would extract in the wrong order — entry segment second —
   with the suite green. (The ELF entry-first sort, by contrast,
   is properly pinned: `VENDOR` puts the entry segment second in
   the file and removing that sort is killed.)

6. **Hash-algorithm coverage is sha256-only where it matters.**
   BL31 images carry only sha256; crc32 appears only on `fdt-1`,
   which swap never replaces. Mutants skipping crc32 in
   `check_hashes` and recomputing only sha256 (leaving other
   algorithms' values stale) both survive. The golden fixtures
   carry crc32+sha256 on atf images, mitigating crc32 via the
   Rust parity test and tip's `GoldenFixtureTest`; md5/sha1/
   sha384/sha512 templates are pinned nowhere.
   `test_bad_hash_reported` flips a U-Boot byte and asserts only
   that some problem mentions "uboot".

## Low

7. **Fixture expressiveness and independence limits.** The writer
   cannot express reservations (16 zero bytes), multi-config FITs
   (at base), `hash@1` naming, multiple hash nodes per image,
   two-cell load/entry, or a non-17 FDT version; embedded-mode
   fixtures have an unaligned totalsize (`len % 4 == 2`), teaching
   the parser to accept what mkimage does not emit; position mode
   hardcodes the payload base at `0x1000` behind an assert that
   will fire as a fixture failure, not a test failure, if the
   tree grows. Two tests (hashless template, no-hash-node source)
   build their fixture with the tool's own `parse_fdt`/
   `build_fdt`, and tip's `swap_configs` does the same with
   `Node`/`enc_strlist` — the docstring's "independent of the
   tool's" writer claim does not hold for those, and a
   parse/build round-trip bug can silently reshape the fixture.
   `test_round_trip_of_untouched_fdt` asserts only the first
   image's data and hash validity.

8. **Lax behaviour pinned as correct.** `test_loadables_order_
   kept_around_bl31` deliberately includes `"extra"`, not an
   image, and asserts the dangling reference is carried through
   (comment admits it). Tip's variant test likewise pins a config
   naming only `atf-2` in loadables gaining the entry segment
   `atf-1` it never loaded — the partial-reference rewriting the
   `bl31_fit.py` review flagged, now enshrined as expected.

9. **Tip's `GoldenFixtureTest` is fragile in partial checkouts.**
   It execs `installer/…/gen_golden.py` by relative path with no
   skip: running `linux/tests` from a subtree copy without
   `installer/` errors instead of skipping, and `exec_module`
   runs that script's top level (path insertion, imports) inside
   the test process. It is the right tie to add; it wants a
   `skipUnless` on the file existing.

10. **Swap read-back is unpinned.** Mutant removing the
    `check_hashes(out)` read-back arm survives (the segment
    byte-compare arm remains). Defence-in-depth that no test can
    fail is the first thing a refactor deletes; it needs fault
    injection (e.g. monkeypatching `build_fdt`) to pin.

## Checked / cleared

All three data layouts with 512-byte external alignment and
totalsize padding (align-to-64 mutant killed); loadables order
around replaced names (append-at-end mutant killed); TEE kept;
more-segments-than-before; signed (`signature-1`) and BL3X
refusal; unverified/hashless FIT source refusal and extract
provenance record, including pre-record extracts refused and ELF
honesty preserved on re-extract (source-verify-skipped and
extract-sha256 mutants killed); new-segment entry from ELF
(entry=load mutant killed via `atf-2`); swap idempotent in all
three modes (probe). Tip's three config tests correctly pin the
default-named-none, variant-left-alone and unusable-default arms
of the `_fix_config` fix.

## Refactors, leverage order

1. Vary the fixture's identity values: firmware naming a
   non-first BL31 image, `vaddr != paddr`, per-segment distinct
   entries, crc32/md5/sha1 hash nodes on BL31, a second config —
   then assert `default`, kept-image load/entry, root props and
   extract `entry` in meta and after round-trip.
2. Pin the defaults and CLI contract: default `max_size` value,
   exact-fit boundary, `show` exit 1 on bad hash and its output
   lines, `CheckError` exit 1 vs `InputError` exit 2.
3. A vendor-FIT fixture with firmware not first in `/images`
   order, pinning `fit_segments` ordering; three-segment ELF for
   non-entry order; class/endian/phentsize refusals.
4. Extend the independent writer (reservations, hash@1, two-cell
   addresses, multi-config) and stop building fixtures with the
   tool's own parse/build; `skipUnless` for the golden test.
5. Fault-injection test for the swap read-back arms.

## Gaps

Mutation and probes run locally against base extracts; tip
assessed by diff plus a local 21-test run with the golden
fixtures. No device, SPL, real vendor FIT/ELF, or mkimage output
was available; fixture realism claims are from the FIT/FDT format
as documented in the tool header. Cross-coverage claims (goldens)
are from the fixture generator and `bl31.rs` test text, not a
Rust test run.
