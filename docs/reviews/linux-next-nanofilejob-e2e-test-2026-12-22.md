# Adversarial review: `nano/test/e2e/NanoFileJob_e2e_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,542 lines, 62 tests) against
`nano/NanoFileJob.h/.cpp` (1,169 lines). The test, header and production TU
are byte-identical at current linux-next `6a4f8450` and on PR #164
(`af0ddc04`, DraStic-wrapper removal), so every finding stands at tip.
Deduped against PR #160: the `test_nano_units.py` review already filed that
this suite runs in CI with no sanitizers and that its cross-filesystem skip
is unchecked — cited below, not re-raised as new; the `NanoSdMove.cpp`
review's config-follow failure (relocate hook reporting success while
configs still name old folders) is caller-side and likewise not re-raised.

## Architecture verdict

This is one of the strongest suites in the tree: real scratch trees, real
threads, failure injection through `CopyIo`, exact counters and full
content-tree equality in the big cases, and the safety invariants that
matter (never overwrite, rollback what was created, never follow a link,
a short copy never deletes the source) each have a named test. False
confidence concentrates in three places: the fixture is one filesystem
where production is internal-storage-to-FAT-card; several named guarantees
are exercised only in their easiest form (empty destination, different
sizes, source-side links); and the harness would not notice losing a
third of the suite. Whole production surface used by `NanoSdMove.cpp` /
`NanoMenuPS3Folder.cpp` / the File Explorer never appears here at all.

## High

### 1. Merge rollback is tested only with an empty card, masking a non-restore
`MergeNewestStaysAsItWasWhenThePointingFails` (`:329-343`) starts with
nothing on the card, so relocate-failure rollback only deletes newly
created files. Production marks a replaced file `created=false`
(`NanoFileJob.cpp:822`, `it.created = !exists`) and rollback unlinks only
created items, so with a pre-existing older card file and `saveReplaced`,
a failed relocate (or cancel, or a later file's write failure) leaves the
**new** file on the card and the old one only in backup — not "as it was"
— while the program still points at the original. Whether that is
acceptable is a design question; the test name claims it is restored and
no test can tell. Needs the pre-existing-destination variant for
relocate-fail and cancel, asserting destination content.

### 2. Same-size content substitution escapes everywhere
The move-conflict card file is 6 bytes against the source's 4 (`:138,154`),
so `sameContent` (`NanoFileJob.cpp:93,791`) short-circuits on size:
deleting the `memcmp` (same-size different card file treated as identical,
source deleted with no backup and no conflict) passes the whole suite.
There is also no identical-content case (result 4) in a plain move.
Delete-time verification is size-only (`NanoFileJob.cpp` delete phase);
tests cover missing (`:448`) and truncated (`:459`) destination, not
same-size garbage or a destination swapped for a link to a same-size file
during `relocate` — either deletes the only good source. Fixture contents
are homogeneous (`10000×'b'`, `4MiB×'h'`, `:100,239`), so offset,
duplication or reordering corruption inside `copyFd` is invisible to the
size check and to the tests; patterned data (`bigText`, `:756`) only
arrives in the later thread tests.

### 3. Destination-side link swaps are untested; only the source-delete side is
`FolderSwappedForALinkBeforeDeleting…` (`:412-431`) is good, but
`copyOne`/`copyFd`/`ensureDirs` and Explorer `treeCopyRec`
(`NanoFileJob.cpp:180-217,306-360,775-822`) operate on path strings: a
destination parent, backup parent or destination folder swapped for a
link to outside during the copy writes outside the card tree. No test for
destination-is-a-link, destination-parent-is-a-link,
backup-parent-is-a-link, or `removeFirst` through a linked parent (the
link itself is tested, `:185-200`). On device the card tree is
app-writable, so this is the same threat model the delete side defends.

### 4. Production surface with zero coverage
Absent from the file entirely, all set by production callers:
`Pair::linkTo` (link replaces source, `NanoSdMove.cpp:2252`) with
`Hooks::restorecon`/`rawPath`/`committed`
(`NanoMenuPS3Folder.cpp:965-970`); `Pair::mergedInto` (ES-DE staging,
`NanoSdMove.cpp:1070`) — `merged` is tested (`:570-583`) **without** it,
i.e. source deleted on trust, the waiting-file guard untested;
`Pair::spare` (internal-storage room, `NanoSdMove.cpp:2127,2179,2382`);
`Pair::overwrite` (`NanoSdMove.cpp:1098,4354`); Explorer `treeCopy`
(`NanoMenuFileExplorer.cpp:516` — only `treeMove`/`treeRemove` run) and
`treeRemoveAt` (`NanoSdMove.cpp:1597`); `COPY_REPLACE`/`COPY_FSYNC`
direct, the >256 MiB flush threshold, `sizeText`, `unlinkNoFollow`,
`realParent`, `syncDir` direct. Also absent: single-file pair,
`src==dst`, destination inside source, empty source, 0-byte file,
hardlink source/destination (the same-inode guard at
`NanoFileJob.cpp:788-790`), and `required` anywhere except the
groupsApart missing case (`:1518`).

## Medium-high

### 5. One filesystem for a cross-drive engine
Internal, card, backup and outside all live under one `TempDir`
(`:93-104`), so rename-vs-copy backup, per-drive `syncDir` dedup,
`EXDEV`, and FAT/exFAT semantics (case-insensitivity — `x.NANOCOPY`
`:935`, `Config`→`config` `:1396-1423` — 2-second mtime granularity, no
`renameat2(RENAME_NOREPLACE)`, no links/permissions) are unexercised.
The sole cross-drive test (`:628-652`) skips when `/dev/shm` shares a
device (already filed in the `test_nano_units.py` review) and even then
only checks fsync failure — not a successful cross-drive backup+delete,
card contents, or conflicts. `ManyFilesAreFlushedOncePerDrive`
(`:604-626`) proves once-per-*one*-drive. Durability is doubly untested:
`testHooks` makes `syncAll` a counter (`:39-44`) and the host harness
links a no-op `sync()` (`tests/fixtures/nano_filejob/nosync.cpp`).

### 6. The harness would not notice losing a third of the suite
CI does run it once, unsanitized (filed already), via
`HostTests.test_filejob` (`tests/unit/test_nano_units.py:336-359`), but
the harness accepts any `\d+ tests, 0 failed` (`:330-331`) and name-pins
only 20 of 62 tests. Unpinned include essentially all cancel, thread and
temp-file coverage: `ManySmallAndAFewBigFilesMoveWhole:822`,
`LeftoverTempFilesInTheSourceAreJunk:849`,
`TempNamesAreJunkOnlyWhenTheMoveGoesThrough:897`, both
`CancelledPartWay*:952,974`, `OneFailingFileKeepsEveryOriginal:993`,
`FullDestinationStopsAtTheSameFileAtAnyThreadCount:1019`, both
`FileJobThreads.*:1046,1095`, `AFileThatFailsIsNotTakenForAFullCard:1473`.
Deleting, renaming or `GTEST_SKIP`-ing any of those stays green; skipped
counts as not-failed and the harness never checks for `SKIPPED`.
Python-level skips (missing g++/OpenSSL/zlib headers,
`test_nano_units.py:266-267,284-286`) are likewise green, with nothing
asserting `test_filejob` actually ran.

### 7. Helpers fail open
`countFiles`/`listFiles` treat a missing or unreadable directory as empty
(`:78-89,729-744`), so every `EXPECT_EQ(0, countFiles(card))` rollback
assertion (`:340,357,387,409,473,493,524`) also passes if the card tree
is missing or the path is wrong; empty directories are invisible to both.
`get()` conflates missing/link/unreadable as `"<none>"` and truncates
silently on read error (`:64-72`). `mkdirs` ignores failures (`:51-54`);
`fdPath` failure returns `""`, which in `CancelGate` collides in
`heldFiles` and can misclassify held vs started-after files (`:803-812`).
`ASSERT_*` inside `put`/`putSparse` records a fatal failure but the test
body continues on a broken fixture.

## Medium

- **Backup-failure ordering.** Only cross-drive fsync failure with one
  conflict (`:628-652`). Same-drive rename backup with a pre-existing
  backup file (the `a (2).sav` naming), backup parent being a file, a
  second conflict failing after the first already renamed into backup,
  and empty `backup` with a conflict (original silently stays,
  `committed=true`, `incomplete=false`) all escape.
- **Space check is two points, not a boundary** (`:478-510`): 400 KB vs
  16 MB, `f_bsize==f_frsize` in both (swapping them in production
  passes), no exact-margin boundary, cluster rounding, existing-
  destination exclusion, `spare`, or `statvfs` failure (production
  proceeds when unknown). `freeSpace` ignores the path — every drive
  identical (`:1151-1158`). Error-substring checks (`:486,539`) are
  i18n-brittle and the host stub is identity-English, so they cannot
  catch localization breakage.
- **Replace-older timing masked.** Gaps are epoch-1000 vs now
  (`:260-268,273-303`); production compares `st_mtime` seconds only.
  Sub-second/FAT-granularity newer source, plain `replaceOlder`
  older/equal, `saveReplaced` backup-copy failure and 100-name
  exhaustion (`NanoFileJob.cpp:797-818`) are untested; the equal-ages
  case hand-resets mtimes (`:318-326`), masking that copies do not
  preserve mtime, so a second real merge sees the destination as newest.
  `ReplaceOlderOnlyReplacesWithANewerFile` asserts nothing about the
  result.
- **Special files in `run()`.** FIFO is tested only for Explorer
  `treeMove` (`:585-594`). In the `run()` walk, FIFO/socket/device and
  copy-mode links are silently ignored: a move containing a FIFO commits,
  deletes the regular files, leaves FIFO and folders, `incomplete=false`
  — no test pins whether that is intended. Directory link inside source
  (copy and move), dangling link, link-only folder also absent;
  `LinkInsideACopyIsSkipped` (`:391-397`) asserts no counters.
- **Cancel tests can silently weaken.** `if (!gate.fallback)
  EXPECT_GE(done, …)` (`:963,981`) — on the deadlock-guard path there is
  no lower bound and nothing asserts `fallback==false`, so CI could
  always take the weak path. The early cancel tests (`:202-214,364-376`)
  cancel before/at the start of tiny jobs; no partial `.nanocopy` is
  ever in flight there. `CancelGate` busy-waits unboundedly (`:798`) —
  a polling regression hangs to the harness's 300 s timeout, losing
  per-test attribution.
- **Subset and self-referential assertions.** `CopyNeverOverwrites`
  checks one `.nanocopy` absence and one source file (`:121-135`);
  `MoveCountsItsBytes` passes if `progress` is never called (`:218-234`,
  `last` never asserted; same shape `:828-838`); `ManyFiles…` counts 303
  files and reads none of the 300 distinct contents (`:604-626`) —
  copying one file 300 times passes; `LeftoverTempFiles…` spot-checks 2
  of 27 files per thread count (`:856-892`); determinism tests compare
  against the 1-thread run plus loose bounds (`skip >= 78`, `:1076`)
  with no exact expected counters, and "stops at the same file" never
  identifies the file (`:1019-1091`); most EmuMove tests omit
  counters/`failedGroups`/`relocated`, weakest
  `AnEmulatorLeftOutMakesNoFoldersOnTheCard:1533-1542`, which never
  asserts the small emulator moved. Card-full group attribution is only
  tested at `copyThreads=1` (`:1444,1480`).
- **I/O error model is thin.** No close error (no hook exists),
  read error/`EINTR`, short-positive-write loop, write-returns-0, source
  growing/shrinking during copy, rename `EEXIST`-appeared-meanwhile, or
  the `renameNoReplace` unsupported fallback (`NanoFileJob.cpp:268-282`;
  host has `renameat2`, the card filesystem may not — the
  check-then-rename race is untested). `OpenNoFollow` (`:703-711`)
  checks no errno and misses `.`, relative, `//`, trailing slash, loop.
- **Metadata unasserted.** No destination mode (`.nanocopy` mode vs
  source; `COPY_EXCL_DIRECT` `fchmod` can be dropped green),
  executable/readonly source, or mtime preservation anywhere.
- **Azahar tests reimplement the caller.** Pairs and backup paths are
  hand-built mirroring `emuMoveStart` (`:1363-1376,1405-1412`) instead
  of calling the real wiring; `relocated` count checked but not group
  id; `treeOf` compares size+mtime-seconds only (`:1160-1178`), so
  same-size corruption of the sparse games tree passes.
- **Timing/threading fragility.** `ABigFilesBytesCountAsTheyAreWritten`
  (`:237-258`) depends on 40 ms sleeps against ~100 ms progress polling
  and `writes>=16` does not pin the 256 KB buffer its comment claims.
  Plain `int`/`bool` hook state (`:220-250,364-369,512-525`) is safe
  only if production's "progress on run thread" contract holds; with no
  TSan anywhere (filed), a mutation calling hooks from copy threads is a
  data race this suite would not reliably catch. The RLIMIT fork test
  (`:654-670`) has no parent timeout; the `/dev/shm` test leaks its
  temp dir if a `.nanocopy` remains (`:649-651`).
- **`srcRoot` check is shallow** (`:433-445`): no sibling-prefix
  (`/internal2` vs `/internal`), `src==srcRoot`, trailing slash, or
  symlinked-root alias.

## Checked and cleared

Never-overwrite copy with counters and no `syncAll` for a copy; move
conflict keeps the card copy, backs up the original, conflict record
fields, relocate once, `syncAll` once, source pruned (`:121-157`).
Relocate-copy keeps its source and the copy is whole before the relocate
hook; `removeFirst` removes a stale tree and a link itself without
following it (`:162-200`). Byte totals including the already-present
file, monotonic, ending at total (`:218-234`). Merge-newest: newer wins
both directions, replaced file kept, earlier backup not overwritten
(`.nanosave1`), equal ages no-op, card-only/source-only preserved
(`:273-327`). Rollback of created files **and** made folders on write
failure; pre-existing card file preserved on cancel (`:347-376`). Link in
move source fails the move; source-is-link refused; swapped-in link at
delete time deletes nothing outside at same names/sizes (`:380-431`).
Missing/truncated destination at delete keeps that source with
`incomplete` set (`:448-466`). Space precheck blocks before
`stopPrograms`; `syncfs` failure means no relocate and full rollback;
ENOSPC naming and temp cleanup; silent short write caught by size
(`:478-558`). Empty folders recreated, `skipDirs` left in place
(`:560-583`). Explorer FIFO skipped and kept, flush failure and RLIMIT
full-drive keep the source, link copied as link, delete never follows a
link, `renameNoReplace` EEXIST, `openNoFollow` refuses intermediate/final
link and `..` (`:585-711`). Exact counters and full content-tree
equality at 1,206 files, one-failing-file at 1/4/8 threads, and
two-moves-into-one-folder (`:822-845,993-1017,1095-1135`). All 14
EmuMove tests except `AFileThatFailsIsNotTakenForAFullCard` are
name-pinned by the harness; thread-count sweeps are genuinely exercised.

## Refactors, in leverage order

1. Pin the suite in the harness: exact test count (62) or name-pin all,
   fail on `SKIPPED`, assert `test_filejob` ran. One-line class of fix,
   protects everything below.
2. Fail-closed helpers: `countFiles`/`listFiles`/`get` distinguish
   missing/unreadable from empty; assert empty directories explicitly
   where rollback claims them.
3. The three missing safety variants: merge/replace rollback with a
   pre-existing destination; same-size-different-content conflict and
   destination swap at delete; destination/backup parent link swaps.
4. Cover the production-only surface (`linkTo`+`restorecon`/`rawPath`,
   `mergedInto`, `spare`, `overwrite`, `treeCopy`, `treeRemoveAt`) or
   delete the dead parts of it.
5. A non-skippable second filesystem for the fixture (tmpfs mount in CI
   or explicit failure), so cross-drive backup, per-drive flush dedup
   and `EXDEV` run every time; FAT semantics need a loop image or a
   documented gap.
6. Exact expected counters in the determinism tests instead of
   1-thread self-comparison; assert `gate.fallback==false` (or report
   it) and bound `CancelGate`'s wait.

## Gaps

Static review only: no code executed, no device run, mutation escapes by
reading, dedupe by prior report text. Production behaviours cited from
`NanoFileJob.cpp` at the same base; caller wiring in `NanoSdMove.cpp` /
`NanoMenuPS3Folder.cpp` read for surface coverage only, not audited.
