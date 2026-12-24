# Adversarial review: `linux/tests/test_fit.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (475 lines, 32 tests). The test and
its subject `linux/tools/fit.py` are byte-identical at current
linux-next tip `3f3bc53d` (empty diff), so the findings stand at tip.

Deduped against the `linux/tools/fit.py` review (read-back not bound
to the family, payloads checked by magic prefix, `wrap` checking
nothing, duplicate nodes/props last-wins, the FCS-less kernel-size
guard, `--bootargs-append` second `init=`, parser crashes, in-place
outputs) and the `bl31_fit.py` review. Cited, not re-raised; what
follows is this file's own false confidence.

Run evidence: base extract (test, subject, fit fixtures, rk3566 board
devices): **32 tests, 31 passed, 1 skipped** (`mkimage`/`dtc` absent
here). A combined run of seventeen disjoint subject mutations (below)
also passed 31 + 1 skip. CI shape checked against
`.github/workflows/host-tests.yml` at base.

## Verdict

The centre is exact: golden `.its` text per fixture device through
both `write_its` and the CLI, board `device.json`s resolving with the
DTB basename in the `.its`, bootargs `root=`/`init=/init` refusals,
header layout and FlipBase magic words, an independent FDT writer
feeding the read-back (embedded and external data, hash-node and gzip
refusal, missing bootargs, wrong kernel), DRAM-map limits, zstd/arm64
header sizes, the `/thimsy` board node written, read back and refused
in its shell-hostile spellings, and the build's exit-3 shapes. The
weaknesses are identity and dialect: the fixture FIT always uses the
same node names, the same load/entry value, one FDT dialect and one
zstd-header dialect, several subject checks are never discriminated,
and the one end-to-end build test skips everywhere it is gated.

## Medium-high

1. **The mkimage build test skips in CI, not just here.**
   `test_mkimage_build_reads_back` (line 464) is
   `skipUnless(mkimage and dtc)`, and `host-tests.yml`'s apt list
   installs neither `u-boot-tools` nor `device-tree-compiler`, while
   `tests/run.sh linux` runs this suite. So the only test that runs
   mkimage, reads its output back and compares kernel/DTB bytes,
   bootargs and board node against what was written never runs in
   the gate; the docstring frames the skip as a Windows/WSL shape.
   Everything downstream of that is unpinned in CI: the
   `SOURCE_DATE_EPOCH=0` reproducibility env (deleting it is green),
   the dtb copy's *contents* (`test_its_only_without_mkimage`
   asserts only `isfile` for the DTB while asserting the kernel's
   bytes — emptying the copy is green), a failing mkimage/zstd
   subprocess (`CalledProcessError` → exit 2), and compressing a raw
   kernel with a real zstd (`ZSTD_ARGS` — the FlipBase-tuned
   `--ultra -22 --zstd=wlog=18,mml=6 --no-check` — can be replaced
   wholesale, green; only raw-without-zstd is presented).

2. **Seventeen disjoint subject mutations pass 31 + 1 skip.**
   Deleting the kernel `os` check, the fdt `type` check, the
   `expect_dtb` comparison (wrong-DTB is never presented; only
   wrong-kernel is), the signature-node half of the hash/signature
   refusal (only a `hash-1` child of the kernel node is presented),
   the `data-position` branch of `image_data` (only `data-offset`
   external data is assembled), `check_map`'s boot-slot check and
   its 2 MiB-alignment check, `parse_header`'s nonzero-tail refusal,
   and `_dts_str`'s escaping; hardcoding the configuration and image
   names (`conf`/`kernel`/`fdt`, ignoring `configurations/default`
   and the conf's `kernel`/`fdt` pointers — the fixture never uses
   any other names, a second configuration, or extra images);
   padding `wrap` with `0xff` instead of zeros (the wrap test
   asserts length and the FIT prefix, never the pad or the header);
   flipping `read_board_id`'s missing-`BOARD_ID_ENFORCED` default
   to `"1"`; `arm64_image_size` returning 0 instead of `None` for a
   zero `image_size`; narrowing the device-id validation to
   `is None` (empty and non-string ids are never presented); and
   the zstd-args, dtb-copy and epoch mutations in (1). Each is a
   behaviour the subject claims and the suite cannot see.

3. **One dialect per parser.** The FDT writer emits exactly one
   shape: version 17, no reserve-map entries, no NOP tokens,
   deduplicated string table, `#address-cells = <1>`, kernel/fdt/
   conf under fixed names, `load` and `entry` the same value
   (`0x02000000`, so swapping them — in `write_its` or the reader —
   is invisible; `res["kernel"]` does not even carry entry), arch
   `arm64` on both images, no fdt `description` (which `write_its`
   emits). The zstd fixtures are both single-segment with no window
   descriptor and no dictionary id, so `zstd_content_size`'s
   window-byte and `did_flag` offsets are never exercised (ignoring
   both is mutation-green above), and the 1-byte and 8-byte
   Frame_Content_Size forms are never presented. The board-id
   fixtures are clean `KEY=value` lines: duplicate keys (last
   wins), spaces around `=`, CRLF, inline comments, missing
   `BOARD_ID_KNOWN`, missing `BOARD_ID_ENFORCED`, and empty
   `BOARD_ID_MODEL` are all unpresented. The two DTB-name regexes
   also diverge untested: `SCHEMA_DTB` allows `+` in the name and
   forbids `_` in the vendor, `BOARD_FDTFILE` the reverse, so a
   device whose DTB name carries `+` resolves and then its board-id
   is refused — no fixture crosses the two.

4. **The board-device census skips what it cannot classify.**
   `test_board_device_jsons` continues past any board device whose
   `family` is not in `fit.FAMILIES` or whose `dtb` is falsy, with
   only a `seen >= 2` floor. A typo'd family on a third rk3566
   device, or a `dtb` accidentally nulled, is silently skipped
   while the two ARC devices keep the floor green — the test whose
   docstring says "every board device.json with a DTB resolves"
   cannot distinguish "no FIT by design" (the qemu device) from
   "FIT device broken by a typo". The fixture side is exact
   (`test_devices_present` pins both names), which makes the board
   side's looseness the odd one out. Partial CLI overrides are
   likewise unpresented: only device+dtb together override the
   JSON; device-only or dtb-only (the other half from the JSON)
   never occurs.

5. **Problem assertions are `any(substring)`, and whole refusal
   families are absent.** Hash, gzip, missing-bootargs and
   wrong-kernel assert that *some* problem mentions a word, never
   the exact problem list, so extra spurious problems ride along
   green (only the good FIT pins `problems == []`). Structural
   refusals are presented once (`verify_fit` of 64 zero bytes):
   no `/images` or `/configurations`, a `default` naming no
   configuration, a conf naming a missing kernel/fdt image, an
   image with neither `data` nor `data-size`, external data running
   past the file, a short header blob, and `check`/`wrap` FitError
   exit codes (1) and OSError exit code (2) are all unpresented.
   The CLI surface is similarly partial: `its -o` to a file,
   `check` of a bare FIT (no header) through the CLI, `check
   --json` fields beyond header magic and fdt size (ok, problems,
   bootargs, kernel, board unasserted), `wrap` of an oversize or
   non-FDT input, and argparse failures (which raise `SystemExit`
   through `run()` rather than returning a code) never occur.

## Medium

6. **Golden-content checks are substrings over a glob.**
   `test_golden_content` iterates whatever `*.its` files exist and
   asserts presence/absence of substrings (`"hash"`, `"signature"`,
   `compression = "zstd";`, the load line, a bootargs regex). An
   extra golden for a device with no fixture JSON gets only this
   subset check, never the exact-text comparison; a `hash` word
   inside a description or bootargs would false-positive. The two
   real goldens are exact-compared elsewhere, so this test's
   marginal value is the extra-file case it handles weakest.

7. **Shared mutable state and hand-copied constants.**
   `test_bootargs_rules` mutates the global
   `fit.FAMILIES["rk3566"]["bootargs"]` (restored in `finally`, but
   the suite's other tests read the same table, and `MapTest.cfg`
   is the live family dict as a class attribute). The load address
   `0x02000000`, magic `THIMSFIT`, DTB compatible string and board
   identity are hand-copied into fixtures rather than read from
   `FAMILIES`/the board files, except where a test happens to cross
   them (`check` against the family magic, the catalog board-id).
   `BOARD` duplicates the ARC-D board-id contents by hand; if the
   catalog file changes, `test_catalogs_board_id_gives_the_node`
   fails against the copy, which is the intent, but the fake-FIT
   board tests would keep passing against the stale copy.

8. **No count/name floor.** Nothing pins the 32-test census, so
   deleting a test (or a fixture device, beyond the exact-names
   test) is green at 31; the skip in (1) is likewise uncounted, so
   CI cannot tell "mkimage absent" from "mkimage test deleted".

## Checked / cleared

Golden `.its` exact text for both fixture devices via function and
CLI; fixture device census exact; board devices resolving with DTB
basename and CLI override; bootargs `root=` refusal in append and
`init=/init` requirement against a mutated family table; resolve
refusals (no-FIT family, unknown family, dtb path shape, missing
device, family mismatch, missing/`device`-key id, null dtb, dtb
shape) with message regexes and CLI exit 2; header layout, sector
rounding at 512/1000, magic words both magics, short-magic refusal;
read-back good/external/hash/gzip/bootargs/wrong-kernel and the
check/wrap CLI round trip including wrong magic and short sector
count; map fit/over-header/kernel-over-fit and both header-size
parsers' presented forms; board node write/read-back, enforced and
model-default, unknown-identity `None` both ways, seven refusal
spellings plus a malformed line; build its-only outputs, missing
mkimage exit 3, raw kernel without zstd exit 3.

## Gaps

Base extract only; `mkimage`/`dtc` absent here and in CI, so the
real mkimage output shape (external-data layout, timestamp,
node/property spellings) is assessed from the subject's comments,
not observed — in particular whether mkimage emits `data-offset`
as the fixture assumes or `data-position`, which the suite cannot
discriminate. Mutation evidence is one combined run of seventeen,
not each isolated. Tip assessed by diff (empty for both files), not
re-run at tip. Whether any shipped board device beyond the three
at base would trip the census skip is by construction.
