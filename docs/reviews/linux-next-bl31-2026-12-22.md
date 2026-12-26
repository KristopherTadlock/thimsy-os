# Adversarial review: `installer/engine/crates/thimsy-engine/src/bl31.rs` (1,610 lines)

Reviewed at queue base `373eaef6`. Current linux-next `6a4f8450` is
+26/−11 in this file (dangling-`default` reachability fix in `swap`,
three more golden cases, header text); it fixes none of the findings
below and still leaves the dangling `default` prop itself in the
output. PR #164 (`af0ddc04`) does not touch the file. Review only; no
fixes.

Dedupe: the BL31-required card write reporting success while the swap
is still owed (cli.rs, filed MED in the first pass) and the documented
OP-TEE / Phase-0 open questions are known and not re-raised. The
Python reference `linux/tools/bl31_fit.py` shares most of these
defects, so the golden parity tests cannot catch them.

## Architecture verdict

A careful port with the right instincts — capped single-open reads,
hash-verified source BL31, extract provenance record, read-back of
the result, byte-identical goldens against the Python reference, and
several places where the Rust is stricter than the reference. The
weakness is the trust model around the edges: identification,
metadata, and configuration references are taken at face value, the
signature refusal misses the conventional node name, and size bounds
are applied to inputs but not to what parsing/aliasing expands them
into. `swap`'s read-back verifies the output against the same
untrusted interpretation that produced it, so whole classes of
wrong-but-self-consistent FITs pass.

## Medium-high

1. **`has_signature` misses conventional `signature@1` nodes.**
   `:372-376` matches only `signature` and `signature-*`; mkimage
   FITs also (in older/vendor tooling, typically) name them
   `signature@1`, `signature@2`, … — `hash@1` is covered only
   incidentally by the `hash` prefix check. Swapping such a signed
   FIT retains the configuration's `signature@1` verbatim over a
   rewritten config/image set (an image-level one on old BL31 is
   silently dropped, since `new_bl31_nodes` copies only hash
   children), read-back passes, and success is reported for a FIT
   whose signature no longer verifies — a verified-boot SPL rejects
   a card the installer said was fine. Verified against the Python
   reference's identical predicate: `signature@1` swaps,
   `signature-1` is refused. The in-file test named
   `swap_refuses_signed_and_bl31_less_fits` never constructs a
   signature node at all, so the refusal is untested despite the
   name. Converse: any descendant named `signature-*` false-positives.

2. **Mixed embedded/external data: precedence is opposite U-Boot's,
   stale external props retained.** `image_data:330-332` prefers
   embedded `data`; U-Boot's `fit_image_get_data` prefers
   `data-position`/`data-offset` when present. In `swap`, a non-BL31
   image with a `data` prop is skipped by the external relayout
   (`:1051-1054`), so its stale `data-position`/`data-offset`/
   `data-size` survive pointing into the old payload layout while the
   payload is rebuilt around it; read-back reads the embedded bytes
   and passes, SPL loads whatever now sits at the stale position
   (unless a hash over the external bytes happens to bail). Source
   extraction has the same inversion: a BL31 image with both forms
   is hash-verified over bytes the unit may not boot.

## Medium

3. **Config references beyond `firmware`/`loadables` are neither
   remapped nor validated.** `fix_config:898-932` rewrites only
   those two; configurations can also reference images via
   `kernel`, `fdt` (possibly a stringlist), `ramdisk`, `fpga`,
   `script`, or custom props. If any names an old BL31 image, the
   image is deleted and the reference dangles. Nothing validates
   that references resolve at all: zero configurations
   (`fit_parts:399-417` only requires the node), a dangling
   `default`, or a default config naming nonexistent images all
   swap "successfully", because read-back (`:1110-1116`) checks
   only image hashes and BL31 segment equality — not config
   existence, reference resolution, or BL31 reachability.

4. **Aliasing amplification: an 8 MiB input can force
   hundred-GB-to-TB allocation.** Bounds are on input size, not on
   expansion. (a) `parse_fdt` clones the full property name from the
   strings block per property (`name_at:181-191`, `:219-224`) with
   no cap or interning: ~4 MiB strings + ~350k zero-length props
   referencing one long name ≈ 1.4 TB attempted. (b) Many images
   aliasing one external region are each copied into the data map
   and payload (`:984-991`, `:1067-1085`), with `max_size` checked
   only after the output is built (`:1103-1109`). (c) ELF/FIT
   sources cap neither segment count nor total (extract caps both,
   `:719,747-750`): `phnum=65535` PT_LOADs aliasing one 4 MiB range
   ≈ 256 GiB of copies. Rust allocation failure aborts the
   installer rather than erroring. A crafted/wrong file handed to
   the installer is the realistic trigger; consequence is a crash,
   not a bad card.

5. **Load/entry/order metadata is never authenticated or
   sanity-checked.** Hash verification covers segment bytes only:
   a source FIT's `load`/`entry`/`os`/`compression` props are
   outside every hash (`:492-518`); an extract's sha256 covers only
   the `.bin` data, not `load`/`entry`/order/`source_kind` in
   `bl31.json` (`:756-765`), and `source_sha256`/`size`/`name` are
   ignored. `swap` validation (`:934-963`) checks non-empty,
   address overflow, `segs[0].entry` in some segment, and mutual
   overlap — not alignment, loads against the template's old BL31
   or retained U-Boot/OP-TEE/FDT load ranges, DRAM/reserved
   ranges, or that `segs[0]` is the entry segment (later entries
   copied verbatim, `:827-859`; extract order is trusted as
   listed, unlike FIT/ELF which sort entry-first). A single-bit
   corruption of a `load` prop in the unit read-back — exactly the
   bad-read scenario the hash rule exists for — or another unit's
   extract is laundered into fresh hashes and a no-boot card, with
   read-back confirming the wrong values against the same input.

## Medium-low

6. **BL31 identification is "every `os=arm-trusted-firmware`
   image", not "what the default configuration loads."**
   `is_bl31:368-370` + `bl31_segments:476` collect all ATF-os
   images; the config is consulted only to sort firmware first.
   Multi-config vendor FITs merge per-board variants (caught only
   incidentally by overlap, or both loaded); a referenced segment
   whose `os` is missing/corrupt is silently dropped and BL31
   boots missing a piece; a stale unreferenced ATF image is
   silently included. Fail-closed only when zero match.

7. **Template is the first BL31 image in `/images` order**, not the
   default config's firmware (`:992`); `new_bl31_nodes:842-896`
   copies its props and hash set to every segment. An atypical
   first image (unreferenced spare, `atf-2` before `atf-1`) lacking
   hash nodes or `type`/`arch` silently weakens every new image
   (read-back then vacuous for them); a compressed or
   unsupported-hash first image refuses a swap whose actual
   firmware is fine. Stale segment-specific props
   (`data-size-unciphered`, `description`, `timestamp`) are copied
   to all segments; non-hash template children are dropped without
   comment.

8. **Duplicate properties/configs accepted and propagated.**
   `get`/`set` are first-occurrence (`:44-61`); duplicate image
   names are refused but duplicate props and duplicate config
   names are not. Duplicate `firmware`/`loadables` keep the stale
   second value naming a deleted image; duplicate `data-size`
   keeps the stale second size (only the first is rewritten,
   `:1057-1064`); duplicate config names make `default` resolution
   parser-dependent. Output meaning depends on first-wins vs
   stricter consumers, and read-back with the same parser can't
   see it. Node/prop names are also lossy-UTF8 decoded, so invalid
   names are silently rewritten on rebuild.

## Low

9. **ELF BSS dropped.** `elf_segments:556-577` keeps only
   `filesz`; `filesz==0` PT_LOADs (pure BSS) vanish (`:562`), and
   overlap checks use file-size spans. If the vendor BL31 expects
   loader-zeroed BSS, FIT loading copies `data-size` bytes and
   nothing zeroes beyond — stale DRAM. Matches binman's split and
   the Python reference; TF-A may self-zero, but for the *vendor*
   BL31 (the point of decision 18) it is an unexamined assumption.
   Also no `e_type` check and the entry segment need not be
   executable (`p_flags` unread).

10. **A sole weak hash satisfies source verification.** crc32/md5/
    sha1-only BL31 is trusted (`hash_value:378-389`, `:492-497`).
    Adequate for random bad reads, and no FIT hash is authenticity,
    but the doc language reads stronger than a crc32-only FIT
    delivers. Any child whose name merely starts with `hash`
    counts (`:415,492,861`). Related small gaps: 8-byte
    `data-size`/`data-offset`/`data-position` accepted though
    U-Boot reads single cells, so extraction can verify a
    different range than the unit boots; non-NUL-terminated
    `os`/`compression`/`algo`/`firmware` accepted; `check_hashes`
    vacuous for hashless images, so cli show can report `ok: true`
    for a signed/config-less/dangling FIT; `build_fdt` zeroes
    `boot_cpuid_phys` and normalizes version fields (harmless, not
    byte-preserving despite `swap`'s doc).

## Test false confidence

Nine in-file tests, golden parity for `swap` only, one segment set
(entries all `0x40000`, ascending loads, uniform template).
`swap_refuses_signed_and_bl31_less_fits` tests neither signature
spelling; `fit_segments_refuses_unverified_bl31` promises an
unknown-algorithm case its body doesn't test; no multi-config,
dangling-reference, mixed embedded/external, duplicate-prop,
aliasing, crc32-only, or entry-not-first cases; ELF fixture sets
`memsz == filesz` and `vaddr = 0`, leaving BSS/overlap/wrong-machine
untested; extract tests are single-segment (no sha mismatch,
duplicate, >16, reorder; symlink refusal Unix-only, Windows reparse
path unverified); no tests for `read_source`/`read_fit`/
`read_regular_capped` (FIFO, too-large, BL3X); malformed-input
truncation runs only through `fit_parts`/`check_hashes`, not
`fit_segments`/`swap`. Source extraction has no Python-parity
golden, so Rust-stricter divergences are unpinned.

## Checked / cleared

FDT header/structure bounds (magic, version, ranges, reservation
terminator, token/prop bounds, depth cap 64, unbalanced/two-root);
checked arithmetic in `image_data` and segment span/entry/overlap;
`data-offset` base matches U-Boot; mixed offset/position external
images unified with placeholder-width FDT stability; `fix_config`
core (firmware replacement, rest inserted at first old loadables
position, non-referencing non-default configs left alone, default
forced reachable); new-name clash and duplicate image names
refused; template hash algos recomputed, unsupported/missing
reported; compressed source/template BL31 refused; source BL31
requires ≥1 verifying hash while `fit_segments_raw` correctly
exempts read-back. `read_regular_capped` single-open
`O_NONBLOCK`+`O_NOFOLLOW`/reparse-point discipline closes the
path-swap/FIFO/huge-file races it claims; extract names strict,
duplicates refused, provenance matrix exact. ELF LE64/AArch64,
checked `phoff`, table bounds, `memsz < filesz` and
entry-in-segment refused — stricter than Python, as are extract
caps and duplicate-node refusal.

## Refactors, leverage order

1. One FIT validity pass shared by source, template, and read-back:
   signature detection by node-name family (`signature`/`signature-`/
   `signature@`), config existence + every reference resolves,
   BL31 reachability from default, duplicate props/configs refused,
   embedded-vs-external exclusivity matching U-Boot precedence.
2. Bound expansion, not just input: intern/cap property names,
   segment count + total caps for ELF/FIT sources matching extract,
   aliasing-aware payload accounting before materializing, partition
   check before building.
3. Authenticate/sanity-check metadata: segment order normalization
   for extracts, load alignment and overlap against retained images
   and template BL31 ranges, entry-segment-first invariant in
   `swap` itself.
4. Identify BL31 by default-config reference cross-checked against
   `os`; template from the default firmware image; hash set is the
   union over old BL31 images, with a floor (sha256) for sources.
5. Tests: both signature spellings, multi-config/dangling/mixed-mode
   fixtures, aliasing caps, extract reorder, ELF BSS — and make the
   signed-refusal test construct a signature.

## Gaps

Static review; no device/host run, no real vendor FIT/ELF/extract,
no SPL boot. Signature@1 behaviour verified against the Python
reference's identical predicate, not the Rust binary. Dedupe by
prior report text. U-Boot precedence/cell-width claims from
`fit_image_get_data` behaviour as documented, not re-verified
against a running SPL.
