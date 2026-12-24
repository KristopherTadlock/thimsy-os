# Adversarial review: `linux/tools/fit.py` (698 lines)

Reviewed at queue base `373eaef6`. Current linux-next tip `b7f38abd`
does not touch the file (empty diff), so everything below stands at
tip. Review only; no fixes.

Dedupe: the sibling FDT tool `bl31_fit.py` was reviewed earlier in
this queue, and its parser-laxity findings (any `version >= 17`,
`last_comp_version` ignored, name search past the structure block,
unbounded symlink-following reads, non-atomic writes) apply here in
near-identical code and are not re-raised except where this file's
consequence differs. Evidence: full read, the caller
(`linux/board/rk3566/post-image.d/25-boot-img.sh`), the consumer
(`linux/board/rk3566/uboot/boot.cmd`), `linux/tests/test_fit.py`
(32 tests, 31 pass + 1 skip for missing mkimage/dtc, run locally at
base), and probe runs against the base file; every "probe" below was
executed.

## Architecture verdict

The shape is right — family facts in one table, device facts from
the schema JSON, golden `.its`, read-back after mkimage, a DRAM-map
check, and the board-identity node validated on the way in. The
weakness is that the read-back verifies the FIT *resembles* the
design rather than that it *is* the family's boot image: `check`
takes `--family` and then never compares the FIT against that
family's load address, arch, bootargs rules or board-node rules,
and the payloads are checked by magic prefix only. So the tool
that is supposed to refuse a card that will not boot — or will boot
the wrong thing — says "ok" for several such cards, and `wrap`
does not check at all.

## Medium-high

1. **`verify_fit`/`check` never bind the FIT to the family.**
   `check_boot_img:609` has `fam` in hand but passes nothing of it
   to `verify_fit:224`, which checks only that `load`/`entry`
   exist (`:262`), never their values, and never checks `arch` on
   either image, the fdt image's `compression`, or the kernel
   image's name. Probes, all `problems == []`: kernel `load`
   mutated to `0x00000000`; `arch` mutated away from `arm64`.
   boot.cmd decompresses to the FIT's load address and bootm jumps
   to its entry, while the DRAM map the header/FIT addresses were
   reasoned under (`check_map`) assumes `0x02000000` — a FIT built
   for another family, or with a hand-edited `.its`, passes
   `check --family rk3566` and then decompresses over the FIT or
   jumps into nowhere. The same gap covers the documented
   bootargs contract: `resolve:361-366` refuses `root=` and
   requires `init=/init` on the way in, but `verify_fit:270-272`
   requires only non-empty bootargs. Probe: bootargs
   `init=/init root=/dev/mmcblk0p1 init=/bin/sh` verifies clean.
   And the `/thimsy` board node is returned unvalidated
   (`board_node:288-293`): probe `enforced="yes"`,
   `fdtfile="bogus"` verifies clean, while boot.cmd treats
   anything but `"1"` as unenforced — so a corrupt or hand-made
   node silently downgrades the board check to a printed warning
   on a card `check` called ok. `read_board_id` validates all of
   this on the write path; none of it is re-checked on the read
   path, which is the path a foreign or stale `boot.img` takes.

2. **Payloads are verified by magic prefix only; a corrupt kernel
   or DTB builds and checks clean.** `verify_fit:256` requires the
   kernel data to start with the 4-byte zstd magic and `:266`
   requires the DTB to start with the FDT magic; neither is
   parsed further (the DTB is never run through `read_fdt`, the
   kernel frame is never decompressed or even length-checked).
   Probes: a 4-byte kernel (magic only) and a 4-byte DTB (magic
   only) both verify with no problems. In `build` this is not
   backstopped: `prepare_kernel:520-531` accepts any file starting
   with the zstd magic as pre-compressed (truncated frame
   included) and compresses any other file whatever it is (no
   arm64 Image magic required), and `verify_fit`'s
   `expect_kernel`/`expect_dtb` comparisons only prove mkimage
   embedded the same bytes that were handed in. So a truncated
   `Image.zst` download or a DTB cut short by a bad copy produces
   a `boot.img` that passes build, passes `check`, and fails at
   bootm — the exact failure the read-back exists to catch, on
   the one partition with no fallback. The test fixture itself
   relies on this: `KERNEL` in test_fit.py is magic + header +
   filler, and `test_mkimage_build_reads_back` expects success.

3. **`wrap` wraps anything that parses as an FDT.** `cmd_wrap:
   593-605` calls `read_fdt` and `check_map` (size only) and
   writes header + blob; it never calls `verify_fit`. Probe:
   wrapping a plain DTB (no `/images`, no kernel) exits 0 and
   writes a 1024-byte `boot.img` with the family magic. `wrap` is
   the documented route for "a FIT made elsewhere", i.e. precisely
   the input the tool did not produce and cannot trust; as
   written it mints a boot-partition image boot.cmd will accept
   the header of and then fail inside bootm, with no diagnostic
   from the tool whose job is to refuse that.

4. **Duplicate nodes/properties: reader is last-wins, libfdt is
   first-match.** `read_fdt:183` stores children in a dict keyed
   by name and `:195` props likewise, so a second `/images` node
   or a second `compression` property silently replaces the
   first. U-Boot's `fdt get value` / bootm path lookup finds the
   first match. Probes: a FIT whose first `/images` has
   `compression="gzip"` and whose second (duplicate) `/images`
   says `zstd` verifies clean; same for duplicate `compression`
   props (`gzip` then `zstd`) in one kernel node. dtc will not
   emit duplicates, but `check`/`wrap` exist for blobs from
   elsewhere, and here the checker and the consumer read
   different FITs from the same bytes — the checker approves the
   one U-Boot will not boot. (The bl31_fit review filed
   first-wins duplicates there; this file has the mirror-image
   bug, which is worse because it diverges from the consumer
   instead of merely being lax.)

5. **The kernel-size guard silently disengages for a
   pre-compressed kernel without a content-size field.**
   `prepare_kernel:524-526` returns `zstd_content_size(data)`,
   which is `None` when the frame header carries no
   Frame_Content_Size (probe) — and also for multi-frame or
   skippable-frame streams, where only the first frame is even
   looked at. `check_map:495` then skips the
   decompressed-kernel-vs-FIT-address check entirely. The raw
   path is safe (size from the arm64 header or file length), and
   this tool's own zstd invocation records the size, but
   `25-boot-img.sh` prefers `BIN/Image` and falls back to
   `BIN/Image.zst` — a pre-compressed kernel produced by anything
   that omits FCS (streaming compression, some distro kernels)
   gets no overlap check at all, and an oversized kernel
   decompresses over the FIT at `0x0a000000` at boot. A guard
   that cannot measure should refuse or decompress to measure,
   not pass.

## Medium

6. **`--bootargs-append` can override `init=` and smuggle
   structure.** `resolve:361-366` refuses a `root=` token and
   requires `init=/init` to be present, but appends are not
   checked for a second `init=`: probe `--bootargs-append
   init=/bin/sh` yields `... init=/init ... init=/bin/sh`, and
   the kernel takes the last `init=`. The check as written
   proves the family's init is *mentioned*, not that it is what
   runs. Append text is also not screened for newlines or
   control characters: probe append with an embedded newline is
   accepted and `_dts_str:432` escapes only `\\` and `"`, so the
   newline lands literally inside the DTS string (and a newline
   in `--device` likewise breaks the description line, probe;
   a newline in `--dtb` passes the basename/`.dtb` checks,
   probe). Today the caller passes fixed values, so this is a
   latent footgun rather than a live path — but bootargs are the
   one place this file explicitly decided to police (`root=`),
   and the policing is incomplete in the direction that matters.

7. **Parser crashes and silent truncation on malformed FDTs.**
   Beyond the bl31_fit dedupe items: `Node.walk:134-138` is
   recursive and depth is uncapped, so a ~3000-deep tree raises
   `RecursionError` out of `verify_fit` (probe), which `main:
   683-693` does not catch — traceback and Python's exit 1
   instead of the documented codes. `name_at:171-173` does not
   bounds-check `nameoff`: an out-of-range offset makes
   `strings.find` return -1 and the slice `strings[off:-1]`
   yield a wrong/empty prop name rather than an error (probe:
   corrupted nameoff surfaces as the misleading "image 'kernel'
   has no data"). `Node.u32:148-155` accepts any prop length:
   5–7 bytes reads the first cell and ignores the tail (probe),
   ≥8 bytes reads a 64-bit value, so a two-cell `load` of
   `0x1_02000000` (>4 GiB, probe) is accepted as a load address
   on a 32-bit-address family and reported in the JSON. And
   `check_boot_img` ignores everything past the header's sector
   count and past a bare FIT's totalsize: probe, 1 MiB of
   trailing garbage after a valid `boot.img` (and 100 KB after a
   bare FIT) checks ok — harmless to boot.cmd, which reads
   exactly the sector count, but it means `check` cannot detect
   a concatenated or mis-sliced image, and `check_map` is fed
   the padded sector length rather than the FIT's real length.

8. **Build outputs are written in place, and failure leaves
   plausible artifacts.** `cmd_build` writes `boot.img` by
   truncating in place (`:582-583`), `cmd_wrap`/`cmd_its`
   likewise, with no temp+rename or fsync; a crash or full disk
   mid-write leaves a partial `boot.img` indistinguishable by
   name from a good one. If mkimage or verification fails, the
   out-dir keeps the previous run's `boot.itb`/`boot.img`
   untouched. The current caller mitigates this (`25-boot-img.sh`
   `rm -rf`s the fit dir and dies on nonzero exit), so the live
   path is safe; the tool's own contract is not, and the next
   caller may not know to. Relatedly, `prepare_kernel` reads the
   whole kernel into memory and `cmd_check`/`cmd_wrap` read the
   whole image with no size cap, although the family slot is
   40 MiB — a wrong multi-GB file is loaded whole before any
   check runs. (Same family as bl31_fit finding 2; noted here
   because the cap is already known to this file.)

## Test false confidence

32 tests, golden `.its` per device, header layout and FlipBase
magic words, board-node write/read-back and refusals, bootargs
`root=` refusal, external-data FIT, hash-node and gzip refusal,
map limits, zstd/arm64 header size parsing. Not presented: any
wrong load/entry/arch, bootargs with `root=` or a second `init=`
in a FIT being checked, board node with garbage `enforced`,
truncated kernel/DTB payloads, `wrap` of a non-FIT, duplicate
nodes/props, deep nesting, nameoff out of range, odd-length
cells, trailing garbage, a pre-compressed kernel without FCS, or
the mkimage build itself wherever mkimage/dtc are absent (the
one end-to-end build test skips, including here). The read-back
tests assemble FITs with an independent writer, which is good,
but every fixture is a well-formed variant of the happy path, so
the checker's blind spots above are exactly the untested region.

## Checked / cleared

Header layout and sector rounding, magic-word endianness against
FlipBase's script, golden `.its` stability, device.json schema
handling (family match, `<vendor>/<name>.dtb`, null-dtb refusal,
CLI override), board-id write-path validation (device match,
fdtfile shape, enforced 0/1, shell-hostile model characters),
unknown-identity writes no node, hash/signature node refusal by
name prefix, external data-offset/data-position reading,
bootargs `root=` refusal and `init=/init` requirement on the
write path, DRAM-map arithmetic for the one family, reproducible
mkimage invocation (`SOURCE_DATE_EPOCH=0`), exit-code split for
missing tools (3) vs input errors (2) on the paths tested.

## Refactors, leverage order

1. Pass the family (and, for build, the resolved cfg) into
   `verify_fit` and compare: kernel load/entry equals
   `kernel_load`, arch equals family arch on both images, fdt
   compression `none`, bootargs pass the same rules `resolve`
   enforces (no `root=`, exactly the family's `init=` last), and
   a present `/thimsy` node passes `read_board_id`'s validation.
2. Parse the payloads: run the DTB through `read_fdt` (and check
   its totalsize equals the image size), and require the kernel
   frame to be a complete zstd stream — decompress it in
   `build`/`check`, or at minimum walk frame headers to the end
   and require the content size; refuse a pre-compressed kernel
   whose decompressed size cannot be determined.
3. Make `wrap` call `verify_fit` (with the family) before
   writing, same as `check`.
4. Refuse duplicate child names and duplicate property names in
   `read_fdt`; bounds-check `nameoff` and prop lengths against
   the structure block; cap depth; require cell props to be
   exactly 4 or 8 bytes and addresses to fit the family.
5. Screen `--bootargs-append`, `--device` and `--dtb` for
   control characters and a second `init=`/`root=` in any form;
   write outputs via temp+rename; cap input reads at the slot
   size.

## Gaps

Static review plus local probes at base; mkimage/dtc are not on
PATH here, so the one real build test skipped and mkimage's own
output shape was not exercised. No device or U-Boot run: claims
about bootm/libfdt first-match and last-`init=`-wins are from the
FIT/kernel conventions and boot.cmd's text, not boot-tested.
Whether any shipped `Image.zst` actually lacks a content-size
field was not checked against a real Buildroot output.
