# Adversarial review: `installer/engine/crates/thimsy-engine/src/bundle.rs`

Queue base `373eaef6` (423 lines), review #413. Byte-identical at
linux-next tip `6ec58779c` (also `package.rs`/`archive.rs`), so all
findings stand at tip. Review only; no fixes.

Evidence: full read of the file, its callers in `package.rs`
(`Package::open`/`verify`), `thimsy-installer/src/main.rs`
(`dev bundle`/`bundle-list`), `archive.rs` (`Span`/`sub_spans`/
`MultiVolume`), `util.rs`, and `installer/tools/make-thimsy-build.sh`.
Ran from a base extract (`installer/engine` + `installer/catalog`,
cargo 1.100.1): the module's own 4 tests pass, plus 5 probe tests
(pax panic, zero-size member, pax `size=`, stale parts,
backslash/`/dev/zero` inputs) confirming the behaviours below;
Python `tarfile` and GNU tar 1.35 cross-checked the pax-size and
signed-checksum cases. Deduped against PR #160: `--part-size 0`
non-termination, empty file list, duplicate base names, `--out`
naming an input, and no `pack.json`-first check are the
installer-main review finding 1; duplicate/extra/nested tar members
and trailing garbage after the end marker are the package-test
review finding 4; the unsigned package and `verify` binding paths
rather than bytes are the package review findings 1/5; terminal
escapes in `bundle-list` names are the installer-main review —
cited, not re-raised. What follows is this file: the tar reader's
pax handling, the zero-size seam, and the producer's output folder.

## Verdict

The core is careful: every header checksum is verified, member data
is bounds-checked against the total span length before indexing,
padded offsets are checked arithmetic, GNU base-256 sizes overflow
to an error (unit-tested), `L`/`x` headers are capped at 1 MiB,
links and other non-regular types are skipped rather than followed,
writing is deterministic (fixed order/mode/zero times and owners),
and split parts are hashed and `sync_all`ed. The weaknesses are at
the dialect edges: the pax parser can be panicked by a 2-byte
crafted record in an untrusted package, pax support is half-done
(`path=` honoured, `size=` ignored, so the engine and a standard
tar tool disagree about a member), a zero-size member the writer
happily produces cannot be opened back through the span seam, and
`make` leaves stale part files in the release folder on a rerun.

## Medium

### 1. A crafted pax record panics the installer instead of erroring

`pax_path` (`:58-73`) parses each record's length prefix and slices
`&rest[sp + 1..len]` after checking only `len == 0 || len > rest.len()`.
A record whose declared length is at most the space index — e.g. an
`x` header of size 2 containing `1 ` — makes the slice start (2)
exceed its end (1) and panics: probe-verified,
`slice index starts at 2 but ends at 1` at `bundle.rs:69`.
`Bundle::index` is reached from `Package::open` on a picked or
downloaded package, so a hostile or merely corrupt tar crashes the
engine (no `BadPackage` code/hint, GUI process dies mid-open)
instead of producing the "not a tar archive" error every other
malformation gets. The crafted-size test shows the intended
contract — errors, never panics, on untrusted headers — and this is
the one parser path that breaks it. Validate `len > sp + 1` (and
that the record ends in `\n`) or slice with `get`. Relatedly, a
malformed first pax record makes `pax_path` return `None` for the
whole header and `index` silently falls back to the header name
(`:126-130`), so a damaged `path=` record is masked rather than
reported.

### 2. Pax `size=` is ignored: engine and standard tar tools disagree

`index` honours pax `path=` but discards every other pax keyword,
including `size=`, which POSIX defines as overriding the header
size field. Probe-verified: a member with header size 3 and pax
`size=5` over `abcde` indexes in the engine as 3 bytes, while
Python `tarfile` reads `pack.json`, 5 bytes, `abcde`. Two
consequences. Crafted: an auditor extracting the package with
7-Zip/`tar`/Finder (the header comment's stated use) sees different
member bytes than the installer hashes and flashes; the manifest
hash binds only the engine's reading. Legitimate: tools that emit
pax format write `size=` for members over 8 GiB (header field
truncated or zero), so a package repacked by a standard tool at
that size is misindexed or rejected as cut short while `tar` opens
it fine — the reader claims other tools' tars (and tests GNU `L`)
but implements only half the pax dialect. Either implement the
`size=` override (indexing and advancing `pos` by it) or reject
`x` headers carrying semantic keywords (`size=`, `linkpath=`,
`GNU.sparse.*`) outright; silently ignoring them is the trap.
Sparse members (`S` type / `GNU.sparse.*`) are likewise skipped/
misread rather than refused by name.

## Medium-low

### 3. Zero-size members cannot be opened back

`write` produces a 0-byte member without complaint, but `index`
gives it `spans: sub_spans(.., data, 0)` = an empty vec (`:140-146`),
and every consumer opens members through
`MultiVolume::open_spans`, which bails `no archive volumes given`
on an empty span list. Probe-verified end to end. So an empty
`pack.json` fails `Package::open` with that misleading message
instead of a not-a-package error, and a manifest artifact of size 0
with the empty-input sha256 can never pass `Package::verify` or be
read by `job::read_member` — the format's writer and reader
disagree about a member shape both otherwise accept. Fix at the
seam (a zero-length span, or `open_spans` accepting empty as an
empty reader) or refuse zero-size members in both `write` and
`index`; the current state is a raw, wrong-message failure on a
shape `dev bundle` itself creates.

### 4. `make` leaves stale parts in the output folder on rerun

`make` (`:248-283`) writes `out` (or `out.001…`) in place and never
cleans parts from a previous run. Probe-verified: split into 4
parts, rerun unsplit into the same folder, and `pack.tar.001`–
`.004` remain beside the new `pack.tar` whose printed entry has no
`parts`. Splitting into fewer parts likewise leaves the higher
stale parts. This is the release folder shape:
`make-thimsy-build.sh` bundles into `$OUT/thimsy-build/` and then
globs `Thimsy-*.tar*` for both `bundle-list` and the verification
build's `--import` picks, and a manual upload globs the same way —
stale parts get listed, imported (indexing ignores trailing bytes
after the end marker, package-test finding 4, so the rebuild still
passes), and potentially uploaded as release assets the catalog
entry does not name. The same in-place pattern means a failed
`make` (disk full mid-split, member shrinking mid-write) leaves a
partial `out`/parts set indistinguishable by name from a finished
one, and there is no temp-file-plus-rename or parent-directory
fsync, so a crash can resurrect the removed `out` or lose a part
name after `make` reported success. Clean the known part pattern
for `out` before writing, or write to a temp name and rename.

## Low

- **`write` accepts non-regular files.** It stats each input for
  the progress total but never checks `is_file`. Probe-verified on
  Linux: `write(&[Path::new("/dev/zero")])` succeeds and bundles a
  0-byte member named `zero` (metadata length 0, nothing read) —
  a device or `/proc` file becomes a silently empty member with a
  printed sha256. A FIFO (also length 0) blocks forever in
  `File::open`; a directory errors only after its header is already
  written, leaving a partial tar. Symlinks are followed under the
  link's name, which may be intended, but is undocumented. The
  metadata is already in hand: refuse non-regular files there.
  Relatedly, a file that grows between stat and read is silently
  truncated to the statted size (only shrinking is caught, `:221`),
  so the tar can hold a torn prefix of a member being written
  concurrently with no error.
- **Reader dialect leniency/strictness is inverted in places.**
  The checksum is verified unsigned-only (`:98-110`): a tar with
  the historical signed checksum and a non-ASCII name, accepted by
  GNU tar and Python `tarfile` (probe-verified, `café.json`), is
  rejected as "bad header checksum". Conversely the ustar magic is
  never checked (the prefix field at 345..500 is read from any
  512-byte block with a valid checksum), and a single zero block
  ends the archive where the format writes two. None of these
  endanger the package flow (member names are plain ASCII and the
  hash binds contents), but "plain POSIX ustar, other tools open
  it" cuts both ways. `header()` also rejects only `/` in names:
  a Linux file named `a\pack.json` is written verbatim
  (probe-verified), indexes under that literal name so
  `Package::open` finds no `pack.json`, and extracts as a nested
  path on Windows — backslash belongs in the plain-name refusal
  alongside `/`.

## Cleared

Header checksum verification; member bounds vs total span length;
checked padded-offset arithmetic; base-256 size overflow as error
(unit-tested, fast); `L`/`x` 1 MiB cap; ustar prefix and GNU
long-name handling; non-regular types skipped, long-name state
cleared across them; empty-base members skipped; deterministic
write (byte-identical rerun unit-tested); members crossing split
boundaries read back in place (unit-tested); `MAX_ASSET` margin
under the 2 GiB asset limit and split only above it; per-part
sha256 in the printed entry; file `sync_all` before success;
member count/memory proportional to input size (each indexed
member costs at least a 512-byte header in the file).

## Gaps

Base extract only: module tests plus probes, not the full
workspace suite or CI; no Windows/macOS `tar`/Finder check of the
written dialect; no real ~2 GB package or >8 GiB member (pax
`size=` shown with a crafted header, not a tool-generated large
member); FIFO blocking inferred from metadata length 0 plus
`File::open`, not run (it would hang); crash-durability of the
output folder reasoned from the write pattern, not power-cut
tested. Tip delta checked: `bundle.rs`, `package.rs`, and
`archive.rs` are byte-identical between base `373eaef6` and tip
`6ec58779c`.
