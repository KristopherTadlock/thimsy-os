# Adversarial review: `tests/unit/test_dtbo.py`

Reviewed at queue base `373eaef6` (1,471 lines, 68 tests). Byte-identical at
current linux-next `975da983` and on PR #164 (`af0ddc04`, doesn't touch it);
subjects `scripts/patch_dtbo.py`, `scripts/avb_footer.py`, `scripts/build.sh`
and `tests/fixtures/dtbo.py` likewise unchanged in the delta. Review only —
no fixes. No prior PR #160 finding covers this file or its subjects (grep of
the review corpus for dtbo/avb_footer/patch_dtbo/vbmeta/dt_table: no hits).

Run evidence: subjects fetched via relay and run in a sandbox — 68 tests, 62
pass, 5 skipped (3 fdtoverlay merge checks, 2 RealAvbtool), 1 sandbox-only
error (`test_nano_side_is_dormant_without_it` needs the Thimsy patch, absent
from the sandbox). A laptop run was held by the relay (drive <5% free), so no
in-tree run is claimed. Mutation spot-checks below were run against the
fetched subjects; escapes marked verified.

## Verdict

A strong suite where it runs: exact patched-tree equality, change counts,
idempotence from stock/patched/test-40/per-source-ma states, refusal matrices
(partial core set, fix-A reference counts, jeita mix/unknown), independent
fixture tables, a fake avbtool whose JSON footer pins parameter passthrough,
and a re-sign-reproduces-input gate that makes most footer misparses fail
closed. False confidence concentrates at the edges the fixture cannot reach:
the build.sh step that installs the result, the real-image/real-tool oracles
that skip in CI, single-valued fixtures, and `check`'s claim to certify
arbitrary images.

## High

1. **build.sh's dtbo step is substring-tested; the actual slot write is
   unasserted.** `Build.test_build_sh` (`test_dtbo.py:1420-1442`) asserts the
   block contains extract/patch/check and `for slot in DTBO DTBO_B; do`, but
   never the loop body `pactool.py replace "$pac.partial" "$slot"
   "$dtbo.patched"` (`build.sh:474-475`). Verified escapes: replacing
   `"$dtbo.patched"` with `"$dtbo"` (stock dtbo into both slots, every gate
   still green — build.sh has no post-replace verification), appending
   `|| true` to the patch/check/early-`tested` lines, neutering the
   fdtoverlay guard body, and turning the `DOCK_FIX` invalid-value arm into a
   no-op (`DOCK_FIX=2` then silently ships stock; only the `0)` arm is
   asserted). Same shape in `test_pr_swap_switch` (`:1444-1465`): removing
   `DOCK_FIX` from build_144.sh's pass-through list or deleting its
   `env_args+=(-e "$v")` line passes — `PR_SWAP=1`/`DOCK_FIX=0` via
   build_144.sh would silently not reach the container.
2. **The byte-exact shipped-image pins and merge check do not run in CI.**
   `RealAvbtool` (`:1344-1416`) skips without `out/.dock/dtbo_a.img`, avbtool
   and `AVB_KEY`; CI provides none, and its apt list installs neither
   device-tree-compiler nor avbtool, so the three fdtoverlay merge tests
   (`:529,845,912`, via `util.need`) depend on whatever the runner image
   preinstalls. TH2/DK1/PRSWAP sha256 reproduction and merge verification
   are dev-machine-only, despite `test_shipped_image`'s docstring claiming a
   regression "fails here rather than late in a build". No fail-if-missing
   guard and no test-count floor anywhere (plain unittest discover), so
   shrinking coverage is silent. Worse, `:1393-1395` converts a re-sign
   mismatch into a **skip** — exactly the symptom of a
   `footer_info`/`add_footer` regression on the one machine that has the
   real image, masked as "different avbtool".

## Medium-high

3. **FORBIDDEN list is tautologically tested.** `test_limits` (`:475`)
   generates its cases `for name in pd.FORBIDDEN`; verified: deleting
   `"sprd,support-pd-pps"` from `FORBIDDEN` passes. No independent pin of
   the three fast-charge switch names `check` exists to reject (contrast
   `JEITA_EDITS`, pinned at `:666`).
4. **Real device table partially unpinned; `cmd_patch` guards untested
   because Patch mocks DEVICES.** Name/tested_sha256/tested_jeita/prswap are
   pinned (`:923,1330`), but verified typos in `Device.partition`
   ("dtbo"→"dtbo_a"), `partition_size` (8388608→4194304) and a
   PATCHED_INPUTS sha all pass; only the skipped shipped-image test catches
   the first two. Likewise deleting `cmd_patch`'s footer partition/size
   check, its `check_entry` call, or hardcoding the re-sign partition size
   passes, because the mock device always matches the fake footer.
   Board-id and signed-result prefix/length checks have no failing case.
   All fail closed at build time via the footer/sha gates, but late.
5. **Several refusal guards have zero coverage** (verified deletion
   passes): connector `power-role != "dual"`, `connector_of` count check
   (zero/two connectors never built), "a fragment already targets
   pmic_typec" (fixture `typec=True` always includes the c2c prop, so a
   bare pmic_typec fragment is never tested), the `__local_fixups__`
   creation branch (fixture always has it), `patch_entry`'s
   rebuild-byte-for-byte gate, `parse_table` header validation, and the
   vendor_boot version check (`test_vendor_boot_dtb_errors:573` covers bad
   magic only). `vendor_boot_dtb`'s happy path is asserted only inside the
   fdtoverlay-gated merge test, so in fdtoverlay-less CI its
   alignment/entry logic is entirely unexercised; raw-FDT dtb section, ≠1
   entries, version 3 and non-4096 page are untested though fixture
   parameters exist.
6. **Single-valued fixtures make footer pass-through unprovable.** Every
   footer in the suite has the same salt, one prop, SHA256_RSA4096, and
   flags/rollback/location all 0 (`DTBO_INFO:16-40`, `Patch.sign`). The
   fake avbtool (`:44-87`) stores parameters as JSON — no digest, no vbmeta
   structure — so verified: hardcoding the salt in `add_footer` passes, as
   would swapping rollback index ↔ location or taking the hash descriptor's
   Flags instead of the image's (both 0; last-wins mutation passes).
   `test_footer_info_needs_every_field` (`:978-985`) removes only 5 of 8
   required lines; Algorithm/Rollback missing-field refusal is untested,
   and removing "Flags:" removes both Flags lines at once. Multiple props
   and multiple hash descriptors (salt/partition last-wins silently) are
   untested. Backstop: the re-sign-reproduce gate, so impact is a late
   build failure, not a wrong signature.
7. **Fixture dt_table fidelity gaps.** Fixture entries always have
   rev/custom words 0 and header-short always 48 (`dt_table(short=)` never
   varied). Verified: hardcoding `short = 48` in `replace_entry` and
   zeroing the *replaced* entry's rev/custom words both pass
   (`test_other_entries_unchanged:419-433` asserts `e[2:]` only for the
   other entries). If the real entry's rev/custom participate in
   bootloader board matching, preservation is unproven in CI (the TH2 sha
   pin would catch it, but see #2). Alignment is never modelled either:
   fixture entries pack back-to-back at odd offsets and the test enshrines
   unaligned shifting; `page_size` is ignored by production. Harmless for
   the one real device (entry 2 is last, TH2 ran on hardware), unproven
   for a future device whose entry isn't last.

## Medium

8. **`check` certifies header-invalid images and has duplicate-property
   blind spots.** `parse_table` ignores `total_size`/`page_size`/`version`;
   `parse_fdt` accepts version >17 and any `last_comp_version`. Verified:
   `cmd_check` passes a patched image with `total_size=0`, `page_size=0`,
   `version=99`, and 700 bytes of garbage appended; `check_entry` passes
   `last_comp_version=99` (libfdt rejects it). Duplicate properties:
   `Node.prop` returns the first, so a second `source-pdos` of 9 V/3 A, or
   a second stock `dcp-jeita-temp-table` alongside thermal2, passes
   `check_entry` (verified by construction). Battery/variable PDOs
   (current `None`) and a 5 V/5 A sink PDO on another node also pass;
   `test_pdo_limits:446-453` covers fixed + PPS only, and shifting the
   battery/variable voltage bits passes. Bounded impact — `patch` is
   sha-pinned and build.sh checks the just-pinned image — but standalone
   `check` overclaims.
9. **Jeita check validates stepping, not magnitude, for unedited tables.**
   `jeita_problem` never looks at CV or current magnitude: probed, an sdp
   table at 9.0 V, sdp at 99 A, flash rows at 200 °C and a 1-row table all
   pass `check_entry` (edited kinds are exact-variant-matched, so this is
   sdp/fchg/flash only). `patch_jeita` on a mixed stock/thermal2 entry
   silently completes it while `check` refuses mixes — untested,
   unreachable via `cmd_patch`'s sha pin. The step oracle itself
   (`jeita_sim:599-643`) is a test-side reimplementation of the charger
   manager with no kernel oracle; if it mis-models `cm_*`, the thermal2
   step claims rest on the on-device readback in comments.
10. **Merge-check verification is thinner than it looks.** Verified:
    dropping sink/source-pdos from `expected_edits` passes (merge tests
    skipped here, and even with fdtoverlay no assertion names the merged
    PDO lines). Fixture phandle refs are only the 4 extcon cells at overlay
    level; subnode refs, multi-cell offsets, `live_path`/`label_phandle`
    failure exits and fdtoverlay-failure exit are untested. A later
    fragment rewriting connector PDOs is exactly what merge check should
    catch and no test exercises that shape (the extcon-rewrite shape is
    covered).
11. **Malformed input fail-closed but via tracebacks, coverage thin.**
    `Fdt.test_refusals` has 4 cases, `Table.test_refuses_other_layouts` 2,
    vendor_boot errors 1. Probed crashes (nonzero exit, traceback not
    `SystemExit`): huge `off_struct`/entry count (`struct.error`),
    non-UTF-8 node name (`UnicodeDecodeError`), truncated vendor_boot,
    `Salt:` with no value (`IndexError`), missing avbtool/src
    (`FileNotFoundError`), 2000-deep nesting (`RecursionError`).
    Accepted-but-unexamined: FDT version 18, oversized `size_strings`,
    `total_size=0`/garbage page-size+rev, `dtb_size=0xFFFFFFFF` (slice
    truncation saves it). No fuzz/truncation sweep.
12. **Output atomicity / stale dst / src==dst untested.** Failure tests
    assert dst absent only in a fresh tmp dir. Probed: with a pre-existing
    dst, a `--tested` gate failure leaves the stale file byte-identical —
    a caller keying on existence/mtime consumes the old image. Final write
    is `shutil.copyfile` (truncate in place, no temp+rename, no fsync,
    follows symlinks); `patch src src` succeeds and destroys the stock
    input.

## Low

- AVB parser first-vs-last-wins inconsistency (first Flags, last
  salt/partition/sizes); prop values containing ` -> ` or edge apostrophes
  mangled; avbtool missing/failing tracebacks never simulated; `add_footer`
  key-unset/too-small partition untested, and `test_add_footer` doesn't
  check an output file exists. All fail-closed via re-sign equality.
- `vendor_boot_dtb` bounds: inflated `dtb_size` and truncated dtb tail
  silently accepted; version 3 accepted with v4 `header_size`; `page=0`
  exits with a misleading message.
- FDT parser: duplicate nodes accepted first-wins (a second `__fixups__`
  invisible to production, not necessarily to fdtoverlay); `nameoff` into
  mid-string/empty name accepted; `check_entry` lacks `patch_entry`'s
  rebuild-byte-identical guard, so non-canonical layouts pass `check`.
- `cmd_check`'s prswap-pinned line deletable (verified); two expected
  strings built with `pd.show` itself (`:852,1168`); main() duplicate
  flags / `--source-ma=900` form untested (fail-closed usage).
- Platform: fake avbtool shebang + chmod, shim symlinks, `PATH=/nonexistent`,
  literal `\n` assertions on build.sh — suite is effectively Linux-only,
  fine for the Docker build.

## Checked and cleared

- Exact patched-tree equality + change counts (10/11/13/16) and
  prop_diff-only-what-changed assertions throughout Edits/Jeita/PrSwap/
  Patch; idempotence from stock, patched, test-40 and per-source-ma
  states; approved image refused as input; already-patched unknown input
  refused; patched-input re-patch equals direct patch.
- Partial core set: every single member and all-but-fix-A refused; fix-A
  reference-count matrix (0/1/2 × both labels, both bases) and extcon cell
  values; nodes found by label under renumbered fragments; fixture
  deliberately varies the VBUS phandle, fragment numbers, the 48-byte-short
  table header and the 16-byte-short vendor_boot entry.
- Source-ma boundaries/steps/over-rating and `--tested` exclusions
  (source-ma, allow-over-rating, jeita mismatch incl. invented thermal3)
  with dst-absent assertions; PATCHED_INPUTS offer-retention.
- Jeita: independent fixture tables vs production generators, exact DCP
  bytes hand-written in the test, band strings, charger-manager step
  simulation warming/cooling/plug-in, `jeita_problem` rule cases incl.
  equality edges, every-copy editing, mix/unknown/broken refusals.
- Footer `add_footer` exact argument pairs; fake-avbtool end-to-end patch
  equals hand-signed expected image; re-sign-mismatch refusal;
  unknown-image refusal via API and CLI; parameter passthrough (salt,
  colon-bearing fingerprint prop, algorithm/flags/rollback, key content)
  genuinely pinned by the fake's JSON footer + shim log.
- Table header-short preservation, other entries byte-identical incl.
  rev/custom, tail preservation, FDT round-trip incl. rsvmap and
  strings-block append offsets; check limits placed on a non-connector
  node; merge-check failure shapes (missing local fixup, no fix A,
  later-fragment extcon rewrite) when fdtoverlay exists — a real external
  oracle then.
- Endianness/field order spec-correct in fixture and production (FDT and
  dt_table big-endian, vendor_boot little-endian, dtb fields at 2096);
  DEVICES/PATCHED_INPUTS consistency assertions catch single-typo stock-sha
  changes; `tested`/`tested --pr-swap` unpinned refusals via mocked tables.
- Size limits probed correct: a jeita patch overflowing a barely-big-enough
  partition is refused with no dst written, despite the fake avbtool's
  overflow behaviour differing from the real one's.

## Refactors, in leverage order

1. Pin the build.sh slot-replace line (and `|| true`-proof the patch/check
   lines, the DOCK_FIX invalid arm, build_144 pass-through body) — or
   better, execute the dtbo step against a fake PAC and assert both slots.
2. Make the external oracles non-skippable where they matter: install
   device-tree-compiler in CI and fail (not skip) when fdtoverlay is
   absent; treat re-sign mismatch in `test_shipped_image` as failure, not
   skip; add a test-count/skip floor for this file.
3. Independent pins for the tautological/single-valued oracles: literal
   FORBIDDEN names, full Device tuples (partition, size), distinct
   flags/rollback/location values and a second prop/descriptor in the
   footer fixtures.
4. Failing cases for the untested guards (power-role, connector count,
   bare pmic_typec fragment, `__local_fixups__` creation, rebuild gate,
   table/vendor_boot headers) and for `cmd_patch`'s footer/board/result
   checks with a mismatching mock device.
5. Tighten `check` to its claim: reject duplicate properties, validate
   dt_table/FDT header fields, cap sink current and unedited jeita
   magnitudes — or narrow the docstring.
6. Atomic dst write (temp+rename) and src==dst refusal, with stale-dst
   failure tests.

## Gaps

Static review plus sandbox mutation/probe runs against relay-fetched
subjects; no in-tree run (relay held the laptop job, drive <5% free), no
real stock image/avbtool/fdtoverlay available here, so RealAvbtool and merge
behaviour are assessed from source. Dedupe by prior report text.
