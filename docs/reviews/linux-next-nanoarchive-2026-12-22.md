# Adversarial review: `nano/NanoArchive.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,000 lines). Current linux-next
`b9d9665c` adds six lines: a `nanoshared::mayWriteIn` check on the
destination before extraction. PR #164 (`af0ddc04`) does not touch the
file. Findings below are at base unless marked tip; the tip check
narrows finding 4 but does not close it.

Deduped against the main adversarial review and the NanoFileJob /
NanoMenuEsdeMenu reviews (same-uid props, theme-download extraction
through this file) — cited, not re-raised. Evidence: static review of
the file, `NanoArchive.h`, callers (File Explorer, comic manuals,
ES-DE theme download) and `nano/test/archive/NanoArchive_test.cpp`;
one host probe replicating `validUtf8`. No build/run: the TU needs
libziparchive + the LZMA SDK closure.

## Verdict

The extraction core is genuinely careful — cleaned names, fd-relative
`O_NOFOLLOW` subdirectory opens, `O_CREAT|O_EXCL` leaves, capped
writers against declared sizes, saturating space pre-check, a capped
7z allocator with a cancel stream, partial-file unlink, new-folder
rollback. The weaknesses are around that core: entry identity is a
cleaned string recomputed in three places with no duplicate handling,
entry count is unbounded outside the 7z decoder cap, compress walks
by path where extract walks by fd, and several "nothing happened"
outcomes report success.

## Medium-high

### 1. Entry count and index memory are unbounded

`ZipSource::open` (`:235-255`) and `SevenZSource::open` (`:430-455`)
push every entry into `mEntries` (plus `mZips` for zip) with no count
or total-name-bytes cap; `openArchive` then copies the cleaned list
into `Index` (`:648-655`), and `extract` builds `Item` vectors and a
folder set on top (`:688-716`, `:744-765`). The 7z allocator cap
(`kSzMemCap`, `:285`) bounds the decoder's own structures, but
`RawEntry` strings are allocated outside it, and a 7z header is
compressed — a small archive can declare a very large file list.
Zip's central directory is uncompressed, so its count is proportional
to file size, but there is still no cap against device RAM, and a
comic `Archive` keeps the whole table for as long as it is open.
RAR is the exception: its reader caps the list (`NanoArchive.h`
`rar::open`). A cap in `Source::open` (entries + name bytes), shared
by all three sources, is the missing piece.

### 2. Identity is the cleaned name, and duplicates are first-wins silently

Cleaning is recomputed at `openArchive` (`:650`), `readEntry`
(`:667`) and `extract` (`:694`), and nothing detects two entries
cleaning to the same path: `a/b`, `a\b`, `a//b`, `a/./b`, or a plain
duplicate (append-updated zips carry these routinely). Consequences:

- `readEntry` returns the **first** match (`:665-676`) even when that
  one is a link, encrypted, unsupported or over `maxBytes` and a later
  duplicate is readable — the comic reader asks by the path the index
  showed, and both rows show the same path.
- `extract` writes the first and counts the rest `existing`
  (`:749-752`, `:838`), so selecting the second row in the explorer
  extracts the first entry's bytes. A file and a folder with the same
  cleaned name similarly shadow each other.
- On a case-insensitive destination (exFAT SD), `A`/`a` collide the
  same way, counted as pre-existing rather than as an archive
  conflict.

No count in `ExtractResult`/`Index` surfaces that this happened.

### 3. Compress walks by path; a swapped directory escapes the tree

Extraction is fd-relative throughout, but `compressToZip`'s walk
(`:938-961`) is path-based: `lstat` a child, then `opendir(path)` /
`open(path)` later. A directory replaced by a symlink between the
two is followed (`opendir` has no `O_NOFOLLOW` equivalent here), so
the zip can include files outside the chosen tree; `seenDirs` was
checked against the pre-swap inode. The top-level source has the
same shape (`lstat` link check `:907`, then `stat`/`walk` by path).
File leaves are opened `O_NOFOLLOW` (`:564`), so the escape is
through directories. This is the same same-uid/writable-folder threat
model `NanoSharedFiles.h` (tip) was written for; extract got the
tip check, compress did not. Related walk gaps: recursion depth is
unbounded (`walk` calls itself per level; ~2,000 one-character levels
fit in `PATH_MAX`), and non-regular non-link children (FIFO, socket,
device) are silently omitted from the zip with no count — only links
are reported (`:952-958`), while a top-level special file is `Read`.

### 4. Rollback and destination opens are path-based (tip: check-then-open)

At base, `extract` opens `dest` / `parentOf(dest)` by path following
links (`:728`, `:785`), so a destination folder that is (or becomes)
a link into Nano's own places is written through. Tip adds
`mayWriteIn(...)` before that open, but the check and the open are
separate path resolutions — swapping the folder for a link between
them reopens the hole, where `NanoSharedFiles.h`'s own design holds
the checked folder open. Rollback has the same shape at both
revisions: `madeFiles`/`madeDirs` are removed by relative path
through `root` (`:876-877`), so an intermediate directory swapped
for a symlink after extraction makes rollback unlink outside the new
folder. Only paths this run created are named, but the intermediate
components are not held.

### 5. "Nothing extracted" usually reports success

`extract` errors only when every selected file is encrypted/
unsupported (`:712-715`). A selection that matches nothing — `inner`
not in the archive, the archive replaced between index and extract,
an unclean `inner` such as `a//b` — returns `Err::None` with
`extracted == 0`, and with `newFolder` creates (and keeps) an empty
folder. Selecting only links, only unsafe names, or only bad names
also succeeds with zero extracted. Callers treat `err == None` as
success (File Explorer `op->ok`, ES-DE theme install), so a vanished
selection looks like a completed extraction.

## Medium

- **Compress has no free-space check.** Extract pre-checks with
  margin (`:733-772`); compress writes up to ~4 GB beside the source
  and only unlinks on failure (`:985-994`), filling the card (and
  starving other writers) on the way. It also never fsyncs, and
  neither does extract — success is not durable across power loss,
  unlike `NanoFileJob`'s copy path which fsyncs.
- **`validUtf8` is not UTF-8 validation** (`:168-184`, probe-verified
  replica): overlong forms (`C0 AF`), encoded surrogates
  (`ED A0 80`), code points above U+10FFFF (`F4 BF…`) and `F5` leads
  all pass into `ZipWriter`. Names containing `\`, control characters
  or trailing dots/spaces also pass: a Unix file literally named
  `..\..\evil` is stored as-is, this extractor then refuses it as
  unsafe, and a Windows extractor may traverse with it. Round-trip
  through Nano's own pair is not identity.
- **Changed-under-compress is silent.** `writeZip` stops at the
  scanned size (`:570-580`): a file that grew is truncated in the
  zip, one that shrank is stored short, both `Err::None`. mtime is
  the scanned one either way.
- **`ioErr` trusts stale `errno`** (`:560-561`): a `ZipWriter`
  failure that is not an I/O failure (over-long entry name — deep
  trees produce names past 65,535 bytes, unchecked in `add`) reports
  whatever `errno` a previous call left, including a spurious
  `NoSpace`.
- **Space/progress accounting overcounts.** Duplicate entries are
  charged twice in `need`/`total` (`:744-765`) though the second is
  skipped, so a duplicate-heavy archive can fail `NoSpaceCheck`
  needlessly; folders that already exist or will be refused are
  charged a cluster each; `prog.total` includes files later skipped
  as bad names / link-blocked, so progress never reaches total. When
  `statvfs` fails (`known == false`, `:737-742`) extraction proceeds
  with no space bound at all rather than refusing.
- **Special-file entries become regular files.** Zip/7z entries whose
  Unix mode is FIFO/device/socket are neither dir nor link
  (`:245-248`, `:440-444`), so they extract as regular files with
  whatever content/size the archive declares, and list in the index
  as ordinary files. RAR's `Item::isLink` explicitly covers this;
  zip/7z do not. Executable bits are also dropped (0664 & umask)
  without note.
- **Index hides encrypted/unsupported.** `Entry` carries no such
  flags (`NanoArchive.h:67`), so the explorer and comic page list
  show entries that can only fail on read; extract counts them only
  after the fact.
- **`readEntry` rescans and re-cleans every name per call**
  (`:665-668`): a comic reader paging through N entries pays O(N²)
  name cleaning with an allocation per entry, because `Archive`
  retains raw entries but not the cleaned index it already built.
- **RAR refusal is a side channel.** `RarSource::open` refuses when
  `prog` is non-null (`:521`) — extract is refused because it passes
  a `Progress`, not because the API says so. Any future caller
  passing progress to a memory read, or extract growing a no-progress
  path, silently changes the OA-42 rule. `write()` returning
  `Err::Rar` (`:540`) is unreachable as written.
- **7z decode assumes the folder invariant.** `decode` indexes
  `mFolderState[fo]` without the `k7zNoFolder` check `open` and
  `blockSize` make (`:467-470`, `:430-448` vs `:490`); it is safe
  only because empty files return early and the SDK gives streamless
  files size 0 — an invariant from the SDK, not checked here.
  `szAlloc` returning null for size 0 (`:292`) likewise depends on
  the SDK never asking.

## Low

- `formatFromMagic` misses spanned zips (`PK\x07\x08`) and
  self-extracting prefixes; `formatFromName` requires the name to be
  longer than the suffix, so a file named exactly `.zip` is `None`
  (`:39-43`). Comic content-sniffing covers the cases that matter.
- Trailing-slash paths break the string helpers: `compressToZip("a/b/")`
  computes base `""`, parent `a/b`, and would create `a/b/.zip` with
  entry names `/kid`; `extract` with a trailing-slash `newFolder`
  dest tries to create `""`. `compressToZip("/")` / `"."` are
  similarly unguarded. Callers do not pass these today.
- Entry-count limit in compress is 65,534, one under the format's
  65,535 (`:930`); `add`'s `total` addition is unchecked before the
  limit test (unreachable with real file sizes).
- Progress counts a chunk before reporting cancel (`:60-65`), so a
  cancelled extract's `done` includes bytes that were rolled back.

## Cleared

Unsafe-name refusal (absolute, `..`, NUL, backslash separators);
`O_NOFOLLOW` subdirectory descent with link/file distinction;
`O_EXCL` leaves, never overwriting; capped zip writers enforcing
declared size against bombs; saturating space arithmetic and the
single-entry-over-free-space early refusal; 7z memory cap, block cap
checked before writing, cancel during solid-block decode, cached
block dropped after a failed decode; partial file unlinked on any
write failure; new-folder rollback touching only created paths;
compress destination `O_EXCL` with numbered fallbacks, tmpfs-parent
refusal, zip64-limit pre-check during the walk, directory-loop
detection by inode; `formatFromContent` not hanging on a FIFO;
RAR extract refused on every build as documented.

## Refactors, in leverage order

1. Clean names once at the `Source` boundary and store the cleaned,
   duplicate-checked entry table in `Archive`; `readIndex`,
   `readEntry` and `extract` all consume it (fixes findings 2, the
   rescan, and lets `Entry` carry encrypted/unsupported/link state).
2. Entry-count and name-bytes caps in `Source::open`, shared by zip,
   7z and RAR.
3. Fd-relative compress walk (`openat`/`fdopendir`, `O_NOFOLLOW`),
   bounded depth, counted special-file skips — mirror extract.
4. Hold destination/parent fds from the `mayWriteIn` check through
   the write, and roll back through held directory fds.
5. An explicit `Err` (or a `matched` count callers must check) for a
   selection that matched nothing; compress free-space pre-check and
   fsync parity with `NanoFileJob`.
6. Replace the `prog`-non-null RAR refusal with an explicit
   extract-vs-read mode on `Source::open`.

## Gaps

Static review only; no build, device, or hostile-archive run. SDK
invariants (streamless 7z file size, `SzArEx_Extract` buffer reuse
after failure, libziparchive length/CRC checking on success) taken
from the code's comments and the header contract, not verified
against the libraries. Tip delta read as a diff, not re-reviewed
whole.
