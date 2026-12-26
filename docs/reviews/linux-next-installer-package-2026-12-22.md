# Adversarial review: `installer/engine/crates/thimsy-engine/src/package.rs`

Queue base `373eaef6` (549 lines). Byte-identical at linux-next tip
`3f3bc53d`, so all findings stand at tip. Review only; no fixes.

Evidence: full read of the file, its callers in `job.rs`
(open/verify/run_op), `pack.rs` (producer), `bundle.rs` indexing,
`archive::MultiVolume`, and `fetch::download_package`. Ran from a base
extract: the module's own 2 unit tests pass, and a probe test confirmed
the parse behaviours claimed below (duplicate keys, system-by-id,
`pac_fix_crc`-only, unpack-on-delta, control/padded strings, huge
format/min_installer, unused artifact + duplicate writes). Deduped
against PR #160: unbounded op/member counts and delta sizes, absent
manifest device/profile, and the unsigned package in the DoS context
are `job.rs` finding 6/10; duplicate/extra/nested tar members are the
`tests/package.rs` review finding 4; unknown-size/no-hash package
downloads are the `fetch.rs` review — cited where they interact, not
re-raised. What follows is this file: what `parse`/`validate` accept,
and what `open`/`verify` actually bind.

## Verdict

The shape is careful where it looks: `format`/`min_installer` are read
before the strict schema so a newer package gets the "update the
installer" hint instead of "malformed", unknown fields are refused at
every level, member ids/files are unique and plain-named, every hash
is shape-checked, delta steps must name a real artifact with in/out
hashes, and `verify` hashes every member against the manifest before
the firmware download. The weaknesses are that the header's protection
claim overstates what typed steps plus a self-asserted reference hash
prove, `validate` checks the manifest's spelling far more than its
meaning, and `open`/`verify` bind paths and names rather than the
bytes that were checked.

## Medium-high

### 1. Typed steps plus the reference hash are consistency, not authenticity — and the steps are not restricted

The header (`:9-13`) says a package "isn't signed; what protects the
device is that the build only takes typed steps, every patch checks
the firmware it is applied to, and the result must be the reference
firmware the manifest names". None of those three authenticates
anything: `reference_sha256` is in the same unsigned manifest as the
steps, so a hostile package is self-consistent by construction; the
typed steps include `LpWrite` of an arbitrary image to any named
partition and `PacDelta` against any named PAC entry (bootloader,
vbmeta, dtbo — `validate` has no entry/partition allowlist, only
non-empty strings, `:287-333`); and the delta in/out hashes only prove
the patch was made against the official firmware, which the attacker
also has. The one external anchor is `Want.source_sha256` from the
signed catalog, and it only proves the package *starts* from the right
official firmware. For a picked package that is a deliberate
third-party-package feature; for a downloaded one the catalog pins
only the URL (no size/hash — `fetch.rs` review), so whoever controls
what that URL serves today controls the firmware that gets flashed,
with device/profile/source checks all passing because the attacker
sets them correctly. The design may be intended, but the header
should not claim protection it does not provide, and nothing in the
manifest distinguishes "the catalog's package" from "any package that
names this device".

### 2. `validate` accepts builds that install nothing, and members nothing uses

Probe-verified: a manifest whose only step is `pac_fix_crc`, with a
0-byte system member and no artifacts, parses. So do unused artifacts
and duplicate/conflicting writes to the same partition (last wins).
There is no requirement that any step write `@system`, that the system
member be non-empty, that every artifact be referenced, or that
`reference_sha256` differ from `source_sha256`. Combined with
finding 1, a package can be official firmware with only the version
strings changed (`pac_set_info` + `pac_fix_crc`), pass `open` and
`verify`, build, "match the reference build exactly", and be recorded
in `job.json` under the selected device/profile/release. `dev pack`
always writes a real system image and refuses when the system
partition didn't change (`pack.rs:196`), but the consumer accepts
far less than the producer emits — the format's floor is not the
producer's floor.

### 3. `unpack` is honoured by exactly one step kind and verified by nobody

`validate` allows `unpack` on any member (`:265-274`), but only
`job::run_op`'s `LpWrite` arm decompresses; a delta artifact carrying
`unpack` parses (probe-verified) and its compressed bytes are then fed
to `delta::apply` as if they were the patch, failing late — after
the firmware download and any earlier steps have mutated the working
image. `Package::verify` hashes only the stored (compressed) bytes:
the unpacked `size`/`sha256` are checked in `job.rs` *after*
`sup.replace` has already written the partition, so a zstd member
whose decompressed content disagrees with the manifest is discovered
only once it is in the image (the final reference hash is the
backstop, with the "delete the jobs folder" hint). A 0-byte unpack
size, or an unpack size unrelated to the compressed size, also
passes. The field's meaning — "this member is stored compressed" —
is a property of the member, but it is implemented as a property of
one op, and the manifest check that could catch it early
(decompress-and-hash during `verify`, or refuse `unpack` on
delta-only artifacts) does not exist.

## Medium

### 4. Duplicate JSON keys are last-wins everywhere, including identity fields

`parse` first deserialises to `serde_json::Value` (`:342`), which
silently keeps the last duplicate key, and the strict pass then reads
that already-collapsed value. Probe-verified: a manifest with
`"device":"other","device":"rg-cube"` opens as an rg-cube package,
and a duplicated `reference_sha256` (first malformed, second valid)
parses. The same applies inside member and op objects (`size`,
`sha256`, `artifact`, even `op`). JSON names are supposed to be
unique; here the manifest an auditor or a first-wins tool (some JSON
viewers, other languages' defaults) reads can name a different
device, reference hash, or member hash than the one the installer
acts on. For an unsigned format whose only checks are these fields,
the ambiguity is in exactly the wrong place. `deny_unknown_fields`
does not help: the duplicates are known fields.

### 5. `open`/`verify` bind paths, not bytes; `spans()` can panic

A `Package` holds the manifest and a `Bundle` index of
path+offset+length spans. Every later read — `verify`, `read_member`,
`LpWrite` — reopens the package files by path. Nothing binds the
bytes `verify` hashed to the bytes `run_op` consumes after the
firmware download: swap or edit the picked/folder package in between
(removable media, a synced folder, another process) and the build
runs on unverified members. The final reference hash catches a
different result, so this is late failure and confusion rather than
silent wrong firmware — but `LpWrite`'s own hash check also runs
after the write, and delta in/out hashes are the only per-step
guard. Relatedly, `manifest` is a public mutable field and
`spans(&self, a: &Member)` (`:437-444`) `expect`s the member to be in
the bundle: mutate the manifest after `open` (or pass any other
`Member`) and the library panics instead of returning an error.
`parse` likewise has no size cap of its own — the 1 MiB
`MAX_MANIFEST` check lives in `open`, so the public entry point's
contract depends on the caller.

### 6. Manifest strings are unbounded and unfiltered, and are embedded in errors and logs

Beyond non-empty-after-trim, no string field has a length or character
restriction: `device`, `profile`, `release`, member `id`, step
`entry`/`partition`, `pac_set_info` version/alias can each approach
the 1 MiB manifest cap and can contain newlines and terminal escapes
(probe-verified: `release` with ESC[31m and a newline parses).
Those strings flow into `rep.info("Using …: {release}, …")`, error
messages (`is a package for {dev}`, `step {n} writes unknown member
{artifact:?}`), progress labels, and `job.json`. The `format` and
`min_installer` pre-checks embed the raw JSON value (`{f}`, `{mi}`),
so a 1 MiB string there becomes a 1 MiB error message. A picked or
downloaded package can therefore forge log lines, drive the terminal,
and bloat every surface that renders the error — the same
unbounded-string shape the catalog review filed for catalog fields,
here for the untrusted file. Length caps (the PAC version/alias
fields `pac::set_info` enforces are tens of characters, but only at
op time, after earlier steps ran) and control-character refusal
belong in `validate`.

### 7. Identity spellings that validate but cannot match, and one that should match but cannot

`validate` checks `device`/`profile`/`release` and step
entry/partition with `trim().is_empty()`, but the values are compared
and looked up untrimmed: `" rg-cube "` passes validation and then
fails `open` as "a package for  rg-cube , not rg-cube" with the
another-device hint (probe-verified), and `" super "` passes and
fails at op time as a missing entry. In the other direction, the
system member has a validated unique `id`, but `Manifest::member`
only resolves `@system` or an artifact id, so `lp_write` naming the
system by its own id is refused as "unknown member" (probe-verified)
— the id is required, checked for collisions, and unusable. Member
files and ids that differ only by case (`A.bin`/`a.bin`,
`Pack.json` beside `pack.json`) are distinct to the exact-match
checks and the bundle index, and collide the moment a user extracts
the tar on a case-insensitive filesystem to inspect it.

## Medium-low

- Huge numbers are misclassified: `format` beyond u64 deserialises
  as a float, so `as_u64` fails and a far-future package is "unknown
  format 1e+26" (not-a-package hint) instead of needs-newer-installer;
  a `min_installer` component beyond u64 is "malformed" likewise
  (both probe-verified). `parse_version` also accepts leading zeros
  and `test0`, so `0.01.0-test01` equals `0.1.0-test1` — harmless
  ordering, but the written form is not the canonical one the docs
  describe.
- `open` checks listed members exist by name but not that their tar
  size equals the manifest size; that is `verify`'s job, which for a
  picked package runs after the disk-space check. IO errors while
  reading the manifest in `open`, and while hashing in `verify`,
  propagate raw (`?` on `MultiVolume::open_spans`/`read`) without the
  `BadPackage`/`HashMismatch` code and hint every other package
  failure gets, so a package deleted or truncated between indexing
  and reading reports differently from one that was always damaged.
  A short read inside `verify` (file shrank after indexing) hashes
  the partial content and reports a sha256 mismatch rather than a
  truncated member.
- `verify` stops at the first bad member and its `downloaded` flag
  is caller-asserted; a cached package is verified with
  `downloaded=true`, so its message says "the download is damaged"
  for bytes that may have sat in the cache across installer versions.
- `name_ok` allows trailing spaces/dots and Windows reserved names
  (`CON`, `NUL`, `COM1`) as member files. The engine reads members
  in place so it never creates them, but the tar is explicitly meant
  to be opened with 7-Zip/Windows `tar`/Finder (`bundle.rs` header),
  where those names extract badly or not at all.

## Cleared

Format/min_installer pre-check ordering and hints; unknown-field
refusal at manifest/member/op level; member id/file uniqueness and
plain-name rules; sha256 shape checks on reference/source/member/
unpack/delta hashes; delta steps refusing `@system` and unknown
artifacts; device/profile/source binding in `open` (absent-field
hole deduped to `job.rs`); manifest size cap in `open`; `verify`
hashing every member's stored bytes with size gate and progress;
version ordering including test-before-release (unit-tested in-file,
2/2 pass).

## Gaps

Base extract only: module unit tests plus the probe test above, not
the full workspace suite or CI; no real device package, download, or
flash run. The authenticity finding is about the stated model and
the catalog's URL-only pin, not a demonstrated host compromise;
whether `latest`-URL mutability is an accepted release process is
the owner's call. TOCTOU window assessed from the reopen-by-path
code, not raced on a live filesystem. Extract cleaned up.
