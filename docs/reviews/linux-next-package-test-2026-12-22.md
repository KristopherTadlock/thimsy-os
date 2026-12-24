# Adversarial review: `installer/engine/crates/thimsy-engine/src/tests/package.rs`

Queue base `373eaef6` (575 lines, 8 tests). The test, `package.rs` and
`pack.rs` are byte-identical at linux-next tip `14b93135`; all findings
stand at tip. Review only; no fixes.

Evidence: full read of the test, `package.rs` (parse/validate/open/
verify), `pack.rs` (`dev pack`), the `tests/build.rs` fixture and
`write_package`, `job.rs`'s package open/verify/download ordering, and
`bundle.rs` indexing. Ran from a base extract (`installer/engine` +
`installer/catalog`): **8/8 passed** (182 s). A combined mutation run —
unpack-format check, duplicate/reserved member-id check, the
`MAX_MANIFEST` cap, the `lp_write` unknown-member check and the
empty-`release` check all disabled in `package.rs`, plus `pack::make`
writing a wrong `device`, a zeroed `reference_sha256` and no
`PacSetInfo` step — also passed **8/8**. Deduped against the
build.rs-test, job.rs, catalog and fetch reviews: split picked
packages, `delete_downloads` after a split download and catalog split
packages are filed there, not re-raised. `parse_version` ordering/bad
forms are unit-tested inside `package.rs` itself.

## Verdict

A strong end-to-end acceptance suite: it drives the real `job::build`
against a synthetic device, so refusals are pinned with their exact
error code, hint and message and with "nothing was downloaded", old-
and new-format packages both build to the reference hash, a damaged
download is deleted and re-downloaded, and `dev pack`'s shared DTBO
delta is asserted exactly (entries, artifact, in/out hashes, and the
patch actually rebuilding the patched image). The weaknesses are
presentation breadth: `validate()` is sampled one arm per family,
the `dev pack` manifest is asserted only where the DTBO story needs
it, member-integrity damage is one shape (same-size corruption of the
first member), and the tar the fixture writes is always the one
well-formed dialect — `pack.json` first, exactly the listed members,
plain names.

## Medium-high

### 1. `validate()`/`parse()` are sampled one arm per family; whole checks are deletable green

The combined mutation run above stayed green with five checks
disabled at once: unknown `unpack.format`, duplicate/reserved
(`@system`) member ids, the 1 MiB `MAX_MANIFEST` cap, `lp_write`
naming an unknown member, and empty/whitespace `release`. The same
one-dialect pattern covers the arms not mutated: member `file`
repeated, equal to `pack.json`, `.`/`..`, containing `\` or over 100
bytes (only `../vb.bsdiff` is presented); member and `unpack` sha256
malformed/uppercase (only `reference_sha256` and one `out_sha256` are);
`source_sha256` malformed (a valid-but-wrong hash is presented, so the
shape check can go and the refusal just changes hint); empty `build`;
empty entry/partition/version/alias per op; `lp_delta`/`pac_delta`
naming `@system` or an unknown artifact (only `lp_delta` unknown is
presented); empty `device`/`profile` (which would fall through to the
"another device" hint, not "malformed"); `pack.json` that is invalid
JSON or not an object; `min_installer` as a non-string. A regression
that drops any of these refusals — accepting a package the format
says to refuse before download — is invisible here.

### 2. The `dev pack` manifest is asserted only around the DTBO delta

`dev_pack_patches_a_changed_dtbo_in_both_slots_with_one_delta` pins
the `PacDelta` steps, artifact ids, `min_installer` and one patch's
bytes. Everything else `pack::make` writes is unasserted, and the
mutation run proved part of it: a wrong `device`, a zeroed
`reference_sha256` and no `PacSetInfo` step (the fixture's version
strings differ, so the step should exist) all stay green. Likewise
unasserted: `profile`/`release`/`format`/`source_sha256`, the system
member (file, size, sha256, `unpack` size/sha256) and its `LpWrite`
step, `LpGrow` (the fixture system partition does not grow),
`PacFixCrc`, artifact file names/sizes/hashes, and the written
`pack.json` on disk (the returned `Manifest` is checked, not the
file). Shapes never presented: A/B slots that differ from each other
(two different DTBO deltas), a changed super partition beyond system,
layout-mismatch and system-unchanged error paths, and `make` into an
output directory that already holds a previous pack's files. The
hand-written fixture manifest in `tests/build.rs` means the build
tests do not backstop any of this: nothing in the suite builds a
package that `dev pack` actually produced.

## Medium

### 3. Member-integrity damage is one shape; "nothing downloaded" checks three names

Corruption is presented as a same-size byte flip in the system image
(the first member `verify` checks) and, for downloads, a flip at the
tar's midpoint. A corrupt artifact (`vb.bsdiff`/`odm.bsdiff`), a
member whose tar size disagrees with the manifest (longer or shorter
in an otherwise valid tar — `verify`'s size branch), and an `unpack`
size/sha256 that disagrees with the system image are never presented,
so `verify`'s per-member loop and size arm are pinned only at the
first member. `nothing_downloaded` asserts absence of `fw.7z.001`
(the fixture source has three parts), the package file and its
`.partial` — not `.partial.json`/`.ok`, the other firmware parts, a
published image or job record, and not that the picked file the user
chose is still on disk untouched after a refusal.

### 4. The tar composition is one dialect

`write_package` always writes `pack.json` first, then exactly the
manifest's members under plain names. Never presented at the package
level: duplicate members (bundle indexing is last-wins by base name,
so a second `pack.json` or `vb.bsdiff` silently replaces the first),
extra unlisted members (ignored), members under nested paths
(flattened to base name, so `sub/pack.json` counts), `pack.json` not
first, and trailing garbage after the end-of-archive marker.
`bundle.rs`'s own tests cover long names, split parts and header
damage, but not duplicates/extras, and this suite does not pin which
manifest wins when a package carries two.

### 5. Identity fields are all-present or all-absent

Old format removes `format`/`device`/`profile`/`release`/
`min_installer` together; every other case has all of them. A package
with `device` but no `profile` (or vice versa), case/whitespace
variants of device/profile, and any `release` value at all (the log
line asserted, "Thimsy Test, package format 1, 7 build steps", names
the same string as the catalog release, so which source the log used
is unpinned) are unpresented. `min_installer` is presented absent,
equal to the current version, and in the future (test and release
forms) — not older-but-present at a test boundary, and not with
leading zeros (`0.01.0` parses).

### 6. Downloaded-package cleanup is pinned for two refusal kinds

A damaged download and a wrong-device download are deleted and not
kept. A downloaded package refused as malformed, unknown-format or
needing a newer installer is never presented, so the
`forget_package`-on-any-open/verify-error behaviour in `job.rs` is
pinned for two of its arms; leftover `.ok`/`.partial.json` sidecars
after a refusal are unasserted (see finding 3).

## Medium-low

- No test-count/name floor: CI runs `cargo test --workspace`, so
  deleting one of these 8 tests stays green by construction.
- The `format-bad` loop reuses one name, overwriting the same picked
  file and workspace three times; the corrupt-byte offset
  (`2048 + sys_size/2`) assumes `bundle::write`'s member order/layout
  rather than locating the member.
- Hint/message assertions are substring matches; the exact
  user-facing text is pinned only in fragments.

## Cleared

Old-format (pre-`format`/`device`/`profile`/`release`/`min_installer`)
and new-format acceptance building to the reference hash, renamed
copy and `min_installer` equal to the current version accepted;
wrong source firmware (new and old format), device and profile
refused with code/hint/message and nothing downloaded; format 2,
0, `"1"` and 1.5, future `min_installer` (test and release) and
malformed `min_installer` refused; unknown top-level/op fields,
missing `build`, unknown op (`run_command`), missing `in_sha256`,
weak `out_sha256`, unknown delta artifact, `../` member path, bad
`reference_sha256` and a listed-but-missing member refused;
same-size corruption, truncated tar, non-tar and missing `pack.json`
refused without downloading; a patch whose `in_sha256` does not match
the firmware stops the build with `HashMismatch`; a damaged download
is deleted, the firmware is not downloaded for it, and the next try
re-downloads and builds; a wrong-device download is not kept;
`dev pack` gives both DTBO slots (and both vendor_boot slots) one
shared delta each with exact in/out hashes, unchanged entries get no
step, and the DTBO patch rebuilds the patched image byte-for-byte.

## Gaps

Ran from a base extract with `cargo test -p thimsy-engine --lib
tests::package::` (8/8, 182 s), not the full workspace suite or CI;
the mutation evidence is one combined run (eight mutations across
`package.rs`/`pack.rs`, listed in the header), not each mutation
isolated — they touch disjoint checks, but a masking interaction
cannot be ruled out from that run alone. No real device package,
catalog download over HTTP, or `dev pack` CLI run; tar duplicate/
extra-member behaviour assessed from `bundle.rs` indexing code, not
presented to `job::build`. Extract cleaned up.
