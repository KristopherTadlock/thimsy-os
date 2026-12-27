# Adversarial review: `nano/test/archive/NanoArchive_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (837 lines, 33 tests). Byte-identical
at current linux-next `b7f38abd` and on PR #164 (`af0ddc04`), so
findings stand at tip and survive #164. Deduped against the
`NanoArchive.cpp` review — its findings (duplicate identity,
nothing-extracted success, unbounded entry count, compress path walk,
space accounting) are cited here only where this suite fails to pin
them. Evidence: full read of the test, subject, `archive.mk`, the CI
workflow and `tests/run.sh`; no run — the libziparchive/LZMA sources
the suite needs are downloads not in the repo and absent on this VM
(finding 1).

## Verdict

Where it runs, this is one of the better hostile-input suites in the
tree: zips built byte-by-byte so names/flags/modes/declared sizes are
exact, a symlink already in the destination, a declared-size bomb
with rollback, encrypted-mix extraction, cancel-before and
cancel-during, 7z fixtures for damaged/truncated/AES/oversized-block,
read-into-memory caps checked at the boundary (4999 vs 5000), and the
comic path end to end in both RAR build flavours. The false
confidence is structural: nothing in CI runs it, several whole
subject branches have no fixture that can reach them, and the index
is asserted by membership, never by exact contents.

## Medium-high

### 1. The suite runs in no CI mode, and its skip is silent success

`check-archive` / `check-archive-rar` / `check-archive-fuzz` exist
only as `nano/test/host/archive/archive.mk` goals. `tests/run.sh`
never invokes them (its cxx mode runs check-unit etc.), and
`.github/workflows/host-tests.yml` installs libarchive-dev and
mentions "archive" in its header but runs no archive goal; the CMake
job even builds Nano "but zip/7z". The libraries under test are
downloads (`work/archive-src/`, not in the repo), and when they are
missing `archive.mk` prints `SKIP check-archive: missing ...` and
exits 0 — a green run that built nothing. Android's
`gammaos_nano_archive_tests` is the other build of this file and
likewise outside this repo's CI. So the hostile-archive coverage
above can rot, or the pinned libziparchive/LZMA sources can drift,
with every gate green. `ARC_RUN` also accepts any
`[  PASSED  ]` line with no test-count floor, so a filter or a
deleted test file shrinks the suite silently; `CompressRoundTrip`
additionally `GTEST_SKIP`s on tmpfs (`:380`), which is the normal
case outside `archive.mk`'s TMPDIR pinning.

### 2. Whole subject branches no fixture can reach

Deletable-green by inspection (no test presents the input):

- **Space pre-check**: `Err::NoSpaceCheck`, `needBytes`/`freeBytes`
  accounting (`NanoArchive.cpp:733-772`) — despite `archive.mk`
  pinning TMPDIR "for the free-space tests", there is none.
- **Unsupported method**: no zip entry with method ≠ stored/deflate
  and no 7z folder with an unlisted coder, so `res.unsupported`,
  the `Err::Method` extract outcome and `readEntry`'s Method arm are
  never asserted; the `folderState` method table could lose entries
  (BCJ/Delta/LZMA2…) green.
- **Bad names**: `res.badNames` / `nameRefused` (colon, over-long
  component) never presented.
- **7z cancel**: cancel is tested on zip only; the `CancelStream`
  under the look-ahead buffer and `SZ_ERROR_PROGRESS` mapping could
  be deleted green. Compress cancel likewise.
- **Compress guards**: tmpfs-destination refusal (the test skips
  there instead), `validUtf8`/`Err::BadName`, zip64/count `TooBig`,
  directory-loop `seenDirs`, special-file children silently omitted,
  changed-under-compress truncation — none presented.
- **`Err::NoFreeName`** (1000 taken names) and missing/not-a-folder
  destination or parent for `extract`.

### 3. The prior review's identity/success findings are unpinned

No duplicate cleaned names (`a/b` vs `a\b` vs `a//b`, plain
duplicates, file-vs-folder same name, case collision), so
first-wins shadowing in `readEntry`/`extract` is neither caught nor
enshrined. No selection that matches nothing (missing `inner`,
unclean `inner`, link-only or unsafe-only archive), so
"nothing extracted reports `Err::None` and keeps an empty folder"
stays invisible. No many-entry archive, so the unbounded index is
unmeasured. Selected extraction is tested for one folder only
(`:259-266`) — selecting a single file, a trailing-slash or unsafe
`inner` are absent.

### 4. Index asserted by membership, never exact contents

`hasEntry` checks presence; no test asserts the exact entry list,
count, order, sizes, or `isDir`/`isLink` flags for zip (7z link
count is the exception, `:551-557`). An index that drops, duplicates
or invents entries, or reports wrong sizes, passes wherever extract
counts don't happen to catch it — e.g. `ZipIndexAndExtract` would
pass with `dir/` and extra phantom entries present. Hostile-names
index check (`:279-282`) asserts no `..`/leading `/` but not which
entries survived cleaning, so over- and under-filtering both pass
as long as extraction counts (`unsafe >= 3`, a floor, not exact)
hold.

### 5. Compress is verified only through Nano's own reader

`CompressRoundTrip` round-trips through `readIndex`/`extract` — the
same code pair whose name-cleaning disagreements the subject review
flagged (backslash names stored as-is, then refused on extract) are
exactly what a self-oracle cannot see. No external unzip, no
CRC/method/mode/mtime assertions on the produced zip, no
backslash/control-character filename in the source tree. The 7z
fixtures have the mirror problem: opaque binaries whose generator
is not in the tree (only `make_comic_fixtures.py` is), contents
asserted partially (`folder/inner.bin` by size only, `:447`), no
hash pin — a regenerated or corrupted fixture that still decodes to
the same sizes passes.

## Medium

- **Zip builder speaks one dialect**: version 20, no zip64, no data
  descriptors, no extra fields, no archive comment, no prepended
  junk/spanned signature, no truncated/overlapping central
  directory, no CRC-mismatch payload (the bomb is declared-size
  only), no special-file modes (FIFO/device extracting as regular
  files is unpinned), encrypted entries are plaintext with the flag
  set — fine for the flag gate, but no real encrypted shape.
  Builder itself truncates silently (`declSize`/name length to
  32/16 bits) and `writeFile`/`readFile` ignore stream failure, so
  a failed fixture write reads back as `""` — which is also an
  expected value (`empty.txt`).
- **Rollback only in the new-folder shape**: failure/cancel into an
  existing folder (`newFolder=false`) leaving partial results, and
  dir-vs-file collisions in the destination (`existing` via
  ENOTDIR), are untested; `rolledBack == false` cases never
  asserted.
- **Progress never asserted**: `prog.total`/`done` values unchecked
  (cancel test only uses `done > 0` as a trigger), so the
  overcounting the subject review noted is invisible.
- **RAR expectations are permissive where they should pin**:
  stub may be Corrupt or empty, entry Open or Corrupt
  (`:155-176`) — libarchive version drift is masked rather than
  caught. Real RAR coverage is one stored comic; encrypted/link/
  unsupported RAR entries and RAR `readEntry` caps are absent.
  `ComicFixtureCbr` asserts `x.dest.empty()` but not that no folder
  was created.
- **7z read paths sampled once**: `bad.7z`/`trunc.7z` never through
  `readEntry`, `copy.7z` never through `readEntry`, multi-solid-block
  cache invalidation untested (`OpenSevenZipKeepsItsBlockBetweenReads`
  goes back and forth within what is presumably one block), AES
  index error shape unasserted.
- **Format edges**: file named exactly `.zip`, uppercase `.7Z`/`.RAR`,
  `.cbz` via `formatFromName`, spanned `PK\x07\x08`, and
  `formatFromContent` on a FIFO — the subject's O_NONBLOCK
  must-not-hang comment (`NanoArchive.cpp:613`) has no test.
- **Comic assertions are shallow at the edges**: `pngWidth` checks
  IHDR width only (no CRC/decode), `kindOf` checked for cbz only,
  page ordering with mixed-case/zero-padded/nested duplicates
  beyond the one fixture shape unpresented here (NanoManual's own
  tests may cover; not traced).

## Cleared

Hostile zip names (absolute, `..`, backslash-as-separator, link
entries) refused/counted with nothing written outside; destination
symlink never followed, including nested; declared-size bomb
detected and rolled back with the folder removed; encrypted-only
refused, encrypted-mixed extracts the rest; CP437 name reported as
`NameEncoding`; cancel before start writes nothing, cancel during
rolls back to zero extracted; 7z unsafe/link entries counted,
damaged stream corrupt+rollback, AES encrypted, 600 MB block
refused up front with `needBytes` over cap; `readEntry` cap boundary
exact, link/secret/bomb/unsafe refused by either spelling, folder
and missing names Open; open-archive reuse in any order, failed
read leaves it usable, null archive handled; content-over-extension
comic format both ways (cbr-is-zip, cbz-is-rar); RAR extraction
refused in both build flavours.

## Refactors, in leverage order

1. Run `check-archive` (and `-rar`) in CI with the pinned sources
   fetched, and make missing sources fail there instead of SKIP;
   add a test-count floor to `ARC_RUN`.
2. Fixtures for the unreached branches: unsupported method (zip +
   7z coder), bad-name entry, space pre-check (small tmpfs/loop
   image or injected statvfs), 7z cancel, compress bad-name/loop/
   special-file/tmpfs-dest.
3. Pin identity semantics: duplicate cleaned names and
   nothing-matched selections, whatever behaviour is chosen.
4. Exact index assertions (list, sizes, flags) replacing `hasEntry`
   membership; exact `unsafe` counts.
5. Verify compress output with an independent reader (system
   unzip / Python zipfile) and pin 7z fixture hashes + generator.

## Gaps

Suite not run: libziparchive/LZMA sources absent here and the
memory guard was not bypassed; deletable-green claims are by
input-absence inspection, not mutation runs. Android Soong test
execution and NanoManual's own suite not traced. Tip/PR #164 deltas
are empty for this file (verified by diff).
