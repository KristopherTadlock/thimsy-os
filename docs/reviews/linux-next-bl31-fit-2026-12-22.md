# Adversarial review: `linux/tools/bl31_fit.py` (749 lines)

Reviewed at queue base `373eaef6`. Current linux-next tip `b7f38abd`
is +13/−10 in this file: `_fix_config` gains an `is_default` arm so
the default configuration gets the new BL31 in its loadables even
when it named no BL31 image (base: nothing would load it; read-back
still passed). That closes one base-case below; everything else
stands at tip. PR #164 (`af0ddc04`) does not touch the file.
Review only; no fixes.

Dedupe: this is the reference the installer's `bl31.rs` port
follows, and that review already filed the shared defects —
`signature@1` not refused, mixed embedded/external precedence
inverted vs U-Boot with stale external props retained, config
references beyond `firmware`/`loadables` dangling, aliasing
amplification, unauthenticated load/entry/order metadata, BL31
identified by `os=` not by config reference, first-image template,
duplicate props/configs first-wins, ELF BSS dropped, crc32-only
source trust, 8-byte cells, vacuous `check_hashes`. Those are not
re-raised; what follows is where the Python is weaker than its own
port, or wrong in ways the port review did not cover. Evidence:
full read plus `linux/tests/test_bl31_fit.py` (17 tests, all pass
locally at base) and probe runs against the base file; every
"probe" below was executed.

## Architecture verdict

The shape is right — a small stdlib-only reference, hash-verified
FIT sources, an extract format that records whether its source was
verified, read-back after swap — and the test writer is genuinely
independent. But the reference is the *least* defensive copy in
the tree: the Rust port added capped single-open reads, segment
validation, extract caps and symlink refusal that never flowed
back, so the oracle the goldens are generated from accepts inputs
the installer refuses, and several of its own documented promises
("external data keeps its kind", "everything else kept byte for
byte", exit code 2 for input errors) do not hold. A reference
that is laxer than the port inverts the parity argument: matching
it proves less than the port already guarantees, and diverging
from it looks like a port bug.

## Medium-high

1. **`swap` performs no segment validation at all.** The Rust
   port checks non-empty, entry-in-segment, mutual overlap and
   address overflow; `swap:597-662` checks only `segs` non-empty
   (the list, not the segments). Probes, all successful swaps
   with read-back passing: two overlapping segments, one empty
   segment (`data-size 0` BL31), entry point `0x99990000` outside
   every segment, load address 0. `read_extract:511-521` feeds
   this directly: no segment-count or total cap (the port caps
   both), duplicate `file` entries accepted (same segment twice,
   probe), `int(s["load"], 16)` accepts negative loads (probe:
   `-0x10` round-trips into a segment; `write_extract` then
   formats it as `0x-0000001`), plus the usual `int()` dialect
   (leading `+`, spaces, underscores). Entry-first ordering is
   trusted from the extract exactly as in the port, but here
   there is not even the port's entry-in-some-segment check to
   catch a reordered or corrupt index — the first thing SPL
   jumps to is whatever `atf-1` says.

2. **All file I/O is unbounded, symlink-following and
   non-atomic.** `read_source:537-538`, `cmd_show:675-676`,
   `cmd_swap:696-697` and `read_extract:488,517-518` read whole
   files with no size cap and no regular-file check: a FIFO
   blocks forever, a wrong/huge file is loaded into memory
   whole (then copied again by `image_data` per image and again
   into the payload). The port's `read_regular_capped`
   (`O_NONBLOCK`+`O_NOFOLLOW`, single open) exists precisely
   because these inputs are partition reads and user-picked
   files; the reference has none of it. On the write side,
   `write_extract:550-571` creates the directory `exist_ok` and
   overwrites `atf-N.bin`/`bl31.json` in place, following
   symlinks (probe: a pre-planted `atf-1.bin` symlink's target
   was overwritten with BL31), leaves stale higher-numbered
   segments from a previous larger extract in place (probe:
   `atf-3.bin` survived a 1-segment re-extract, so the directory
   no longer matches its own index for any consumer that globs),
   writes segments before the index with no fsync, and sets no
   mode on a directory the header says must never be
   redistributed. `cmd_swap:700-704` writes to the predictable
   `out + ".tmp"` following symlinks (probe: victim file
   overwritten, exit 0), no fsync of file or directory before
   `os.replace`, and a failed write leaves the partial `.tmp`
   behind. A crash mid-extract leaves a directory whose index
   describes segments that were never fully written — and whose
   sha256s then fail, or worse, whose old index matches old
   segments under a new source record.

3. **Malformed input crashes with tracebacks, not the documented
   exit 2.** `main:731-739` catches `InputError`/`CheckError`/
   `OSError` only. Probes: truncated property header →
   `struct.error` (`parse_fdt:212` unpacks past the buffer);
   extract `bl31.json` that is a list, a segment that is a
   string, a missing `load`, or bad hex →
   `AttributeError`/`KeyError`/`ValueError` out of
   `read_extract:491-521`, uncaught even through `main`;
   a segment file name with a trailing newline passes the
   `re.match(r"^atf-[0-9]+\.bin$")` check (`$` matches before
   `\n`) and dies `FileNotFoundError` — an `OSError`, but raised
   outside any handler that names the extract. Node/property
   names are lossy-decoded with `errors="replace"` (`:195,216`)
   and then `build_fdt:245` encodes strict ASCII, so a FIT with
   a non-ASCII name parses, then `swap` dies
   `UnicodeEncodeError` mid-rebuild (probe). Depth is uncapped
   in the iterative parser and recursive everywhere else:
   `has_signature:348` and `build_fdt`'s `emit:240` both
   `RecursionError` on a few-hundred-deep tree (probes at 500/
   2000; the port caps depth at 64). `struct.pack(">I", …)` at
   `:614,640,652` raises `struct.error` for a ≥4 GiB image or
   payload offset instead of an input error. For a tool whose
   inputs are explicitly "a truncated or misread unit FIT", the
   error contract is part of the safety story, and it leaks.

4. **External-data kind is not kept per image, despite the
   header.** `position_mode:608` is "any image has
   `data-position`", and `:640-652` then rewrites *every*
   external image to that one kind. Probe: a mixed FIT (uboot
   `data-offset`, rest `data-position`) swaps to all-position.
   The new BL31 nodes' kind is decided by the template alone
   (`:613`, `external=not template.has("data")`): a template
   with embedded data makes all new segments embedded even when
   every other image is external (probe), and a mixed old BL31
   (atf-1 embedded, atf-2 external) is silently unified to
   atf-1's kind. Converting kinds is probably harmless to
   U-Boot, but it falsifies the documented contract, changes
   the size/alignment arithmetic the partition budget was
   reasoned under, and means the golden parity tests pin a
   normalisation nobody declared. Relatedly, "everything else
   kept byte for byte" holds for image *payloads* only: the
   FDT is fully reserialised (`build_fdt:229-256` — props
   before children, strings rebuilt, `boot_cpuid_phys` zeroed,
   version normalised, NOPs dropped, external placeholders
   delete-and-append so `data-size`/`data-position` move to the
   end of the prop list), and anything in the blob that is not
   an image payload — trailing partition content, non-image
   external regions — is dropped without comment.

5. **`read_extract` trusts the directory it is handed.**
   Segment files and `bl31.json` are opened by path, following
   symlinks (probe: symlinked segment read through), with no
   count/total caps, no duplicate-name refusal, no check of
   `size` or `source_sha256` against anything, and the
   recorded `name` ignored — the port refuses symlinks (Unix),
   caps segments and total, and refuses duplicates. The
   sha256 in the index proves the file matches the index; with
   symlinks and duplicates allowed, *which* file that was is
   not pinned. Re-extracting an extract also loses provenance:
   `cmd_extract:685-688` hashes the source only if it is a
   file, so an extract-of-extract records `source_sha256: ""`
   while keeping `source_kind`/`source_hashes_verified` — the
   chain of custody the format exists for silently thins.

## Medium

6. **ELF checks are thinner than the port's.** `elf_segments:
   457-482` does not check `memsz >= filesz` (probe: accepted),
   entry inside any segment, segment overlap, or `e_type`;
   a `paddr` of 0 with a nonzero `vaddr` yields load 0 (probe)
   rather than a refusal or a vaddr fallback — for a vendor ELF
   that lays out by vaddr, BL31 is written to load at 0 and
   read-back confirms it. Extended program-header numbering
   (`e_phnum == PN_XNUM`) is read as 65535 headers and refused
   as out of range, or, with a large enough file, parsed as
   garbage segments. Non-entry segments keep program-header
   order, not load order.

7. **`_fix_config` rewrites configs into loading BL31 they
   never loaded (base), and the tip fix is partial.** At base,
   a config whose firmware is U-Boot but whose loadables named
   an old BL31 segment gets *all* new segments inserted,
   including the entry segment it never loaded (probe:
   loadables `[uboot, atf-1, atf-2]`); a config with
   `firmware = atf-2` is promoted to `atf-1` plus the rest as
   loadables. Tip `b7f38abd` deliberately adds the
   default-config-named-none case, but the non-default
   partial-reference cases still change what a config loads
   beyond replacing the names it had. Nothing checks that the
   result's default config actually reaches BL31 at base
   (tip covers the named-none arm only).

8. **Signature refusal misses the root, and other parser
   laxity.** `swap:601` searches only `/images` and
   `/configurations` for signature nodes; a root-level
   `signature-1` swaps cleanly (probe). `parse_fdt:174-178`
   accepts any `version >= 17` (probe: 99), ignores
   `last_comp_version`, does not require block alignment or
   non-overlap, and node names are searched with
   `blob.index(b"\0", pos)` over the whole blob (`:194`), so a
   name can run past the structure block into the strings/
   payload and still parse (probe). `image_data:300-314`
   accepts `data-position 0` (the FDT header as image data)
   and zero-size external images. `--max-size` negative is
   accepted by argparse and reported as a check failure
   ("the uboot partition holds -1", exit 1) instead of a usage
   error. `hash_value:356-362` supports sha384/sha512 the
   header doesn't mention, so a template using them swaps
   here and is refused by anything implementing the documented
   set.

## Test false confidence

17 tests, an independent FDT writer, all three layouts, TEE
kept, loadables order, signed (`signature-1` only) refused,
BL3X refused, too-large refused, extract round-trip with
provenance, unverified source refused. Not presented: any
malformed FDT/extract/ELF (every crash in finding 3 is
untested), mixed external kinds, embedded-template/external-
rest, overlapping/empty/entry-outside segments, duplicate or
symlinked extract entries, stale-file re-extract, root-level
signature, `signature@1`, multi-config or firmware-not-BL31
configs, deep nesting, non-ASCII names, CLI exit codes for bad
input, `--max-size` edges. Because `gen_golden.py` generates
the installer's parity fixtures from this file, each untested
laxity here is also an untested divergence there: parity is
only ever checked on inputs both implementations already
handle the same way.

## Checked / cleared

FIT-source hash verification before extract/swap (the core
decision-18 guard) and the extract provenance record, including
refusing pre-record extracts and preserving ELF honesty on
re-extract; three data layouts with 512-byte external
alignment and totalsize padding; loadables order preserved
around the replaced names; new-name clash with a non-BL31
image refused; template hash algorithms recomputed, unsupported
reported; compressed BL31 refused; read-back hash check plus
segment byte comparison; ELF class/endianness/machine and
program-header bounds; FDT magic/version/range checks and
reservation terminator; BL3X refusal with reason.

## Refactors, leverage order

1. Back-port the port's defences into the reference, then
   regenerate goldens: capped single-open regular-file reads,
   segment validation in `swap` (non-empty, entry, overlap,
   order), extract count/total caps, duplicate/symlink
   refusal, depth cap.
2. Make the parser total: every malformed-input path raises
   `InputError` (bounds-checked unpacks, name search confined
   to the structure block, ASCII-name refusal at parse,
   schema-validated extract index with strict hex).
3. Atomic, private writes: `O_EXCL` temp in the target
   directory, fsync file and directory, explicit mode on the
   extract directory, stale-segment cleanup or refusal to
   extract into a non-empty directory.
4. Keep external kind per image (or refuse mixed kinds
   explicitly), and correct the header's byte-for-byte claim
   to payloads.
5. Tests for the crash/laxity matrix above, so the goldens
   pin refusals as well as successes.

## Gaps

Static review plus local probes at base; no device, SPL or
real vendor FIT/ELF run, and tip assessed by diff. U-Boot
kind-conversion tolerance is asserted from the FIT format, not
boot-tested. Dedupe is by the `bl31.rs` report text; the two
files were not diffed line by line.
