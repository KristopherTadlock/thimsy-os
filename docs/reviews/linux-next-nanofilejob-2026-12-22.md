# Adversarial review: `nano/NanoFileJob.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,169 lines). The file and header are
byte-identical at current linux-next `5567085d` and on PR #164
(`af0ddc04`, DraStic-wrapper removal), so every finding stands at tip and
survives #164. Host probes compiled the extracted TU with stub headers and
ran targeted cases; probe-verified findings are marked. Deduped against
the `NanoFileJob_e2e_test.cpp` review (merge rollback leaving the new file
with a pre-existing destination + `saveReplaced`, size-only delete-time
verification / same-size substitution, destination/backup parent link
swaps, special files silently ignored by a `run()` move,
`replaceOlder` mtime-seconds and no mtime preservation, the
`renameNoReplace` check-then-rename fallback race, shallow `srcRoot`,
empty-`backup` conflict silently staying) — cited below only where this
review extends them with a new mechanism or trigger.

## Architecture verdict

The right shape in outline: one platform-free engine (`[core]` in
effect — no Android UI, hooks for progress/cancel/relocate/restorecon/
rawPath), descriptor-based link-safe walks and deletes, exact counters
counted in job order at any thread count, same-destination serialisation
that is case-insensitive for FAT, flush-before-delete and
backup-before-delete ordering on the main paths. The weaknesses are
that the safety invariants are unevenly held inside the engine itself:
`run()`'s walk/delete are descriptor-based while `treeCopyRec`,
`makeDirs` and the destination side are path-string based; several
failure results are logged and then treated as success
(`removeFirst`, delete/rollback unlinks); and the commit sequence
(relocate → link → backup → delete) is not atomic in either direction,
so mid-sequence failures leave states the result object describes as
"left as it was" or "nothing was deleted" when neither is true.

## Medium-high

### 1. `removeFirst` failure is only logged; the stale staging copy is relocated as if freshly copied
`NanoFileJob.cpp:418-429`: if `removeTreeAt` fails or partly succeeds
(or the parent path contains a link, so `openNoFollow` fails and
nothing is even logged), nothing marks the pair or group bad. The
leftover files at `dst` then hit the exists-skip in `copyOne`
(`:792-793`, result 1, not a failure), the job is clean, and relocate
runs. For the actual callers `removeFirst` *is* the destination
staging copy (Vita3K/Azahar/hakuX bring-back, `NanoSdMove.cpp:2125,
2177,2379`), so a failed or partial removal yields a mixed-age or
wholly stale copy swapped into place and reported as success.
Triggers: any unlink/rmdir/open error during removal — I/O error,
permission, a deep tree (finding 8), card/internal FS hiccup. This is
the most dangerous silent-wrong-data path in the file. Removal also
runs before the cancel check, room check and `groupsApart` dropping,
so a cancelled or dropped group still loses its earlier copy
(probe-verified: `cancelled()` true from the start still deletes the
leftover tree), and the engine does no confinement check on the
`removeFirst` paths themselves — a broad path would be recursively
deleted as root; safety rests entirely on caller construction.

### 2. Cross-group duplicate destination + failed group ⇒ successful group's file silently missing
Group A creates `dst/f` (result 0); group B sees it exists (result 1,
conflict). If A then fails relocation/link/empty-dir creation, A's
created file is removed (`:1054-1055`). B relocates successfully, B's
original is moved to backup as a conflict (`:1073-1104`), and the
delete loop never verifies result-1 destinations (`:1112-1123` checks
only results 0/4). Net: B's program points at a folder where `f` does
not exist, B's only copy is in Nano Backup, `committed=1`,
`incomplete=0`, conflict marked `sameJob=1` (probe-verified exactly).
Reachability needs two groups writing one destination — user-chosen
folders make this possible (e.g. PPSSPP/Flycast/SeedlessDS custom
dirs) — or the same via an empty-dir failure instead of a relocation
failure.

### 3. Delete/rollback `unlink` results are ignored — incomplete moves report complete
`:1009` (non-clean rollback), `:1055` (failed-group created files),
`:1123` (result 0/4 originals), `:1132` (merged), `:1135` (junk),
`:1011`/`:1063` (`rmdir`): none set `dstMissing`/`incomplete`/`fail`.
Probe: original swapped for a non-empty dir at relocate time ⇒ unlink
fails, `committed=1 incomplete=0 fail=0`. Probe: rollback unlink
fails ⇒ a stale destination remains with no signal beyond the original
copy error — precisely the "a later move keeps it over newer
originals" hazard the comment at `:1052-1053` says the removal exists
to prevent. Real triggers: card pulled or FS error between the
`lstat` check (`:1118`) and the unlink, permission change. Data is
not lost (the original survives), but the caller is told the move
finished; the next move then treats the stale destination as the
conflict winner.

### 4. Space check undercounts in three independent ways
- **`counted` is inserted before the skip decision** (`:654` before
  `:656-658`). A first pair that will skip (destination exists, move,
  no overwrite) or whose source vanished blocks a later pair writing
  the same destination from being counted at all — including a later
  `overwrite` pair. Probe: avail 9 MiB, a 20 MiB overwrite copied and
  committed. Reachable via duplicate-destination conflicts feeding
  kind-5 overwrite pairs (`NanoSdMove.cpp:4349-4355` can emit two
  pairs for one `dst`).
- **`peak` is one file's temp, but 4 threads write temps
  concurrently** (`:666-669`, `:704-706`, threads `:866,881-896`).
  Four simultaneous overwrites need up to 4× the counted peak
  transiently (probe: formula passes at avail 14 MiB for
  4×(1 MiB→2 MiB) while transient extra is 8 MiB over the old files).
  Conversely the formula overcounts by the delta (`want=delta` plus
  `peak=full`), so it can false-refuse a single large overwrite.
  `saveReplaced` is worse: the backup copy of the old file
  (`:797-816`) is written *in addition to* the temp, on a drive the
  check never looks at (ARMSX2: dst on card, backup internal,
  `NanoSdMove.cpp:2028`) — internal-full surfaces as a copy
  failure/group-out, not no-room, and same-drive transient need is
  undercounted by roughly the old file's size.
- **Conflict backups that cross devices are never counted.**
  Existing-destination move items are skipped at `:658`; if source
  and backup are on different drives, `:1092-1096` copies the
  original into backup after commit. ES-DE media on the card
  (`NanoSdMove.cpp:1076-1079`, backup internal) and SeedlessDS from
  another volume are the reachable cases; internal-full then becomes
  finding 6.

### 5. `groupsApart` is defeated by global halt/flush for groups on other drives
ENOSPC sets a job-wide `halt` (`:890`), and every never-started group
is classified `kGroupCardFull` (`:942-949`) regardless of its
destination drive. Same-card behaviour is intended and tested; but
kind 4 mixes to-card groups with bring-back-to-internal groups in one
job, so a full card also blocks Vita3K/Azahar/hakuX returns that
could have copied, mislabelled as card-full (probe-verified).
Likewise one drive's `syncDir` failure sets `clean=false` for the
whole job (`:982-998`): all groups roll back, `problems` is empty,
`allGroupsOut=false` (probe-verified) — the summary cannot say which
emulator or why, and internal groups that flushed fine are aborted
too.

### 6. Commit sequence is non-atomic in both directions
- **Relocate runs before `linkFolder`** (`:1025` then `:1034-1039`);
  a link failure marks the group `kGroupNotSet` and deletes its
  created destination files (`:1054-1055`), but the relocation is
  not undone. For Dolphin/Watermelon relocate is a no-op, but
  hakuX's relocate is `hakuxFinish()` (folder swap,
  `NanoSdMove.cpp:1647,3932`) — after a link failure the summary
  says "could not be set / left as it was" while the swap already
  happened. Same shape for a relocate hook that fails part-way
  through sequential settings writes (Mupen/PPSSPP): created files
  are removed while the program may already point at the
  destination. When *every* group fails relocation, `committed=true`
  (`:1013-1015`, set before any relocate) and `allGroupsOut` stays
  false (`:979` only covers pre-copy/copy failure); the caller then
  adopts the card and sets the emulator-SD property on
  `committed && !cancelled` (`NanoSdMove.cpp:4053-4060,4168`) even
  though nothing moved.
- **Backup failure happens after relocate/link, breaks mid-list, and
  prune still runs.** The backup loop breaks on first failure
  (`:1105-1109`) after relocation/linking and `syncAll` (`:1067`).
  Earlier conflicts are already in backup (and in `conflicts`);
  later conflict originals remain in place but their program now
  points at the destination, and they appear in no conflict list.
  The prune loop (`:1139-1148`) is outside the `if (!backupFailed)`
  guard, so empty source folders — including folders emptied by the
  conflicts that did reach backup — are removed despite the error
  text "Nothing was deleted" (`:1158`). Probe-verified
  relocate-before-backup-failure with `incomplete=1`. (Extension of
  the deduped empty-backup item: this is the non-empty,
  partial-progress mechanism.)

### 7. `treeCopyRec` trusts a pre-existing destination directory — writes through symlinks, "copies" onto regular files
`NanoFileJob.cpp:185-187`: `mkdir(to, mode&07777)` tolerates `EEXIST`
without checking what is there; children are then written by path
(`:196`, `:210`). Probe: `treeCopy` with `dst/sub` a symlink to an
outside dir wrote `outside/f.txt`, returned `true`; same with `dst`
itself a symlink. Probe: empty source dir onto an existing regular
file returns `true`, and `treeMove` then **deletes the source dir**
— the "copy" is a plain file. This contradicts the header's "never
through a link" (`NanoFileJob.h:168-170`). Reachability: File
Explorer's `feUniqueDest` makes the top-level dst fresh at paste
time, so this needs a swap between that check and the copy, or
swapping a just-created empty subdir for a link while siblings copy
— the dst parent is app-writable (shared storage /
`Android/data/<pkg>`), and Nano is root, so a polling app can
redirect the write into another app's folder, after which
`treeMove` deletes the originals. The source side has the mirror
flaw: `lstat` at `:184` then `opendir(from)` at `:188` by path — a
subdir swapped for a link between them is traversed and copied out
as root (small window; pre-planted links are correctly copied as
links). Architecture point: `run()`'s walk and `removeTreeAt` are
descriptor-based and link-safe; `treeCopyRec` is path-based and is
not — the invariant lives in callers, not the engine. (Extension of
the deduped destination-link-swap item to the Explorer surface,
with the static pre-existing-destination case needing no race at
the top level if a caller ever passes an existing dst.)

## Medium

- **Space/groups decided before `stopPrograms`, re-collected without
  re-deciding.** Space check and no-room group drops use the first
  collect (`:647-718`); programs are then stopped and sources
  re-collected (`:738-741`) with only unreadable-group drops
  re-applied. Files a program writes/grows on close are copied with
  no room recheck — probe: 20 MiB appearing in `stopPrograms`
  copied under a 9 MiB avail. Symmetrically, a group dropped for
  no-room is never reconsidered if stopping programs frees space.
  The `spare` guarantee for internal bring-backs is only as good as
  the pre-stop snapshot.
- **No final sync after backup/delete/link/prune; pure copies never
  flush.** `syncAll` is before backup/deletion (`:1067`); nothing
  syncs after `:1073-1148`. The cross-device backup copy fsyncs the
  file (`:1095`) but not the backup directory entry, while the
  source unlink that follows can persist across a power cut
  independently — the one ordering that can lose a conflict
  original outright. Link creation and prune have the same exposure
  (resurrected `.nanomove`/missing link). Separately, flush is
  gated on `anyMove` (`:982`), so the kind-1 ES-DE media copy
  returns unflushed and the caller immediately switches the media
  folder setting (`NanoMenuPS3Folder.cpp:1025`); source is kept, so
  durability/consistency, not data loss. File Explorer Copy
  (`treeCopy:374-376`) likewise never syncs, and `copyFd` fsyncs
  only >256 MB / `COPY_FSYNC` with no parent-dir fsync after rename
  (`:339-352`) — a "Copy completed" can vanish or zero on power
  cut. `treeMove` is protected by `syncDir`+`syncfs` (`:382-386`)
  except probe-verified `syncDir(missing)=0` (`:284-294` falls back
  to syncing the parent): if dst is deleted between copy and sync,
  the move still deletes sources. `syncfs` may also be a no-op
  success on FUSE/network shares, after which sources are deleted
  against server-cache durability.
- **`copyFd` metadata: root-owned `0664` replacements;
  `COPY_EXCL_DIRECT` preserves setuid/setgid.** `:310-311,347,
  350-352`: `COPY_NEW`/`COPY_REPLACE` files are created `0664`
  (umask permitting), root-owned, no mode/owner/xattr preservation,
  then renamed over the destination. Replacing an app-owned `0600`
  config on a raw internal path yields a world-readable file the
  app may no longer be able to write. Already known in-tree:
  `NanoMenuPS3Folder.cpp` has `raRepairDefaultConfigOnce` repairing
  a root-owned `0600` RetroArch config from an earlier move.
  Card/FAT and FUSE-shared destinations mask owner/mode, so impact
  is conditional on raw-path destinations (copy-back pairs, hakuX
  internal copy, backup). Conversely `COPY_EXCL_DIRECT` does
  `fchmod(out, sst.st_mode & 07777)` with failure only logged
  (`:347`): probe — `treeCopy` of a `04755` root binary produced a
  root-owned `4755` dst. File Explorer copy can mint a new
  setuid-root executable in an app-writable folder (SELinux/noexec
  may blunt execution; still a privilege artifact cp-as-root
  normally avoids). Directory modes likewise preserve setgid/sticky
  (`:186`). Distinct from the deduped mtime item.
- **Deep trees defeat descriptor recursion via fd-per-level.**
  `removeTreeAt:129-145`, `pruneAt:113-127`, and `run()`'s
  `walk:446-488` each hold an fd per nesting level plus C++
  recursion. Probe: a 6000-deep tree — `treeRemove` returned
  `false`, tree remained (host `RLIMIT_NOFILE=4096`; Android limit
  unverified). An app can create arbitrarily deep nesting in its
  own folder with iterative `mkdirat`/`chdir`; consequences: File
  Explorer delete fails, `removeFirst` fails into finding 1, `walk`
  hits `EMFILE` → `bad(pi)` → whole job fails or group dropped,
  `pruneAt` leaves folders. Stack exhaustion is secondary.
- **`.nanocopy` temp name breaks long filenames and is permanently
  blockable.** `copyFd:310,313-316`: dst name >246 chars makes
  `dst+".nanocopy"` exceed `NAME_MAX`. Probe: 250-char name —
  `COPY_NEW` fails `ENAMETOOLONG`, `COPY_EXCL_DIRECT` succeeds — so
  `run()` copies/moves of long-named files (screenshots, states
  named after games) always fail while File Explorer copy works.
  Probe: a *directory* named `x.nanocopy` at the destination makes
  every copy of `x` fail `EEXIST` forever — `unlink` can't remove
  it and there is no recovery path (a planted dir in an
  app-writable dst is a permanent DoS for that file).
- **`sameJob` and space `counted` use exact strings while copy
  serialisation is case-insensitive.** Serialisation keys on
  `sameFileKey` (`:862`), but `written`/`sameJob` (`:1069-1071,
  1104`) and space `counted` (`:654`) compare exact paths. On
  FAT/exFAT, duplicate destinations differing only in case
  (`Cover.png` vs `cover.png`, plausible in ES-DE art/media pairs)
  produce a conflict with `sameJob=false`: the clash prompt then
  offers "Delete Internal Copies"/"Overwrite on SD Card" for what
  is actually a within-move clash, either choice discarding one of
  the two files — the exact outcome `sameJob` exists to prevent
  (`NanoSdMove.cpp:4338,4346-4348`). Analytic only (host FS is
  case-sensitive).
- **Empty-dir failure strands an overwrite; group failure
  double-counted.** Extension of deduped merge-rollback with a new
  trigger: probe — group overwrites `dst/f` (result 0,
  `created=false`), then its empty-dir creation fails (`:959-965`)
  ⇒ group out, original kept, but destination already holds the
  new content and is not restored; the other group commits. `fail`
  is also double-counted for that group (empty-dir `c.fail++` at
  `:960` plus per-failed-group at `:1151`; probe `fail=2` for one
  group — same double-count applies to copy-failed groups, where
  item failures were already counted at `:846`).

## Medium-low / low

- `treeCopyRec` ignores `readdir` errors (`:191-197`): error is
  treated as EOF, so a card/share disconnect mid-listing yields a
  silently truncated copy returning `true`; `treeMove` then deletes
  what was copied. `run()`'s walk does this correctly (`:458-460`)
  — inconsistency within the same file. Not probed (needs fault
  injection); code-evident.
- Torn copies of live files: `copyFd:322-346` verifies only total
  size vs the initial `fstat`; a same-size in-place rewrite during
  copy passes, and `treeMove` (File Explorer has no stop-programs
  step) syncs and deletes the source — torn data becomes the only
  copy. A continuously growing file never copies (`total !=
  sst.st_size` after writing it all). In `run()`, `walk` records
  only `rel`+size (`:440,477`); files are reopened by path later,
  so a swap between collect and copy is copied/deleted as if it
  were the counted file, with room/byte accounting from the stale
  size; a file vanishing between `readdir` and `fstatat` is
  silently not `bad` (`:464,475` — `ENOENT` ignored), so a move can
  relocate onto a copy missing a file that existed at plan time.
  `stopPrograms` mitigates emulator files; other writers aren't
  stopped.
- `renameNoReplace` (`:268-282`): probe — renaming a dir into its
  own subdir returns `EINVAL` and sets `*unsupported=true`, after
  which every later rename in the job uses the racy
  check-then-rename fallback (deduped race) even on filesystems
  supporting `RENAME_NOREPLACE`. Production trigger inside `run()`
  is weak (file renames), but the flag conflates "this rename is
  invalid" with "filesystem lacks the feature". Conversely only
  `EINVAL`/`ENOSYS` fall back; a filesystem returning e.g.
  `EOPNOTSUPP` for the flag would fail every `COPY_NEW` —
  unverified on device filesystems.
- No overlap/breadth guard in the engine: `treeCopy/treeMove/
  treeRemove:374-406` do no src/dst overlap or breadth check.
  Probe: `treeCopy(src, src/sub)` created 1016 nested dirs before
  `ENAMETOOLONG`, returned `false`, left the partial tree (no
  rollback — also true for ENOSPC partial copies generally; sparse
  files expand fully, `:322-338`, and File Explorer copy has no
  room pre-check). File Explorer's paste guard and
  `fileCopyStart`'s overlap check cover normal UI flow; bind
  mounts inside a copied tree (e.g. copying `/storage`, which
  contains bind-mounted shares/emulated) are not excluded by
  string-canonical checks in all spellings, and `treeRemove` of a
  broad path rests solely on the delete confirm / `nanoRemovePath`
  callers.
- `makeDirs`/`linkFolder` static-symlink and rollback-strand
  issues: `makeDirs:67-72` mkdirs by path string `0775`,
  root-owned, no chown; a pre-planted symlink component (no race
  needed) is created through, and `linkFolder:160-164` then
  `stat`-follows `linkTo` and links through it (extension of
  deduped parent-link-swap to the static case; card FAT holds no
  symlinks, internal `Android/data/<pkg>` does). Volume-root guard
  covers only `/storage/<vol>` and `/mnt/media_rw/<vol>` (via
  `NanoScraper.h` — engine coupled to the scraper header for one
  inline), not e.g. `/mnt/shares/<share>`. `linkFolder:169-176`
  rollback: if `symlink` fails and src was recreated non-empty
  meanwhile, rename-back fails and the original is stranded at
  `<folder>.nanomove`; rename-back onto a recreated empty dir
  silently replaces it. `lstat`-then-`rename` aside selection can
  likewise clobber a just-created empty `.nanomove` dir.
- Counting/cancel minors: `copiedBytes` counts every write through
  the copy `io`, including `saveReplaced` backup copies,
  duplicate-destination copies, and partial writes of failed
  files; `count()` then adds the full size again for non-zero
  results (`:834-848`). The cap at `bytesTotal` hides overflow, but
  progress can sit at 100% while files remain (probe reached total
  during the backup copy). Cancel does not interrupt an in-flight
  file (by design — "B cancels between files"), but a worker
  already waiting on its `after[]` predecessor copies its file even
  after `halt` is set (`:885-889` — no halt recheck after the
  wait), so up to `threads-1` extra files start after cancel/ENOSPC.
  A leftover `<dst>.nanocopy` occupies space the check counts as
  unavailable although `copyFd` would unlink it first; near-full
  destinations false-refuse with "Nothing was copied".
- API contract holes (internal callers currently safe): relative
  paths resolve against `/` — `dirOf:54-57` returns `/` for
  slash-less paths, probe `realParent("relprobe")=="/relprobe"`, so
  `unlinkNoFollow("name")`/`treeRemove("name")` act on `/name` as
  root. `openNoFollow` (`:233`, header `:156`) takes flags but no
  mode — passing `O_CREAT` is UB (missing vararg). `treeRemoveAt:
  398` with a `name` containing `/` or `..` escapes `dfd`
  (internal caller passes a constant). Probe:
  `openNoFollow(file+"/", O_RDONLY)` succeeds (trailing slash on a
  file should be `ENOTDIR`); `unlinkNoFollow` with trailing slash
  always fails (`nameOf` empty), so a `removeFirst` path with
  trailing slash would silently not be removed. Header states none
  of these preconditions.
- Reporting/structure: `treeMove` with a FIFO returns `true` with
  source dir+FIFO remaining (probe) — File Explorer reports "Move
  completed" though the source tree remains; the bool doesn't
  distinguish. `walk` `any`/`emptyDirs` logic (`:461-488`): a
  folder containing only skipped-extension/link/special files is
  not recreated at dst (structure loss); temp-only folders are.
  `collect` holds every item in memory with no cap (`:440-441`); a
  million-file tree is hundreds of MB in root Nano. `dropGroups`
  re-walks the whole tree per drop (`:544-563`). `sizeText:
  223-231` renders TB as thousands of GB and <512 B as `0 KB`.

## Checked and cleared

- `openNoFollow:233-256` component-wise `O_NOFOLLOW`/`O_PATH`,
  `.`/`..` rejected; `openSource:76-84` nonblocking open +
  regular-file check (FIFO swap can't block); `copyFile:362-372`
  final-component `O_NOFOLLOW` + regular check.
- `removeTreeAt`/`pruneAt` descriptor recursion never follows links
  within the pinned dir; `removeTreeAt` collects names before
  deleting. `pruneAt` unlinking during `readdir` can only
  under-prune, not over-delete.
- `copyFd` write/close/fsync/size checks, `ENOSPC` preserved,
  temp-file `EEXIST` → unlink + `O_EXCL|O_NOFOLLOW` reopen (swap-in
  symlink fails safe).
- `sameContent` dst-symlink: caller `lstat` `S_ISREG` guard routes
  it to conflict/backup, not same-content deletion (probe: move
  with dst symlink to identical third file ⇒ `skip=1, conflicts=1`,
  original went to backup). Same-file dev/ino guard present.
- `walk` descriptor-based, `readdir` errno checked, move-with-link
  is `bad`, temp-junk and link-in-copy-skip intentional and
  e2e-tested. `collect` top-level: move-from-symlink refused,
  `srcRoot` checked on real parent, required-missing distinguished.
- Thread chain: no deadlock (predecessor always taken earlier),
  counting in job order under mutex with correct happens-before via
  `finished[]`; per-thread `CopyIo`/`noReplaceUnsupported` merged
  after join; `ensureDirs`/`madeDirs` ordering sound for reverse-
  `rmdir` rollback. Same-destination serialisation (case-insensitive)
  prevents concurrent `.nanocopy` writers; duplicate-destination
  second item correctly becomes conflict/same-content.
- `dropGroups` re-collects and rebuilds `canonDst`/`pairBad`
  consistently; space allocation in group order with dropped groups
  not consuming `counted`/`newDirs`. Flush-before-delete and
  backup-before-delete ordering on the main paths; merged
  originals deleted only after stage files are gone (given
  `mergedInto` set, per dedupe); prune never follows a link.
- Cancel before commit rolls back created files; cancel after
  `committed` correctly treated as finished by the caller.
  `dropGroups` group `-1` mass-drop not reachable in production
  (`groupsApart` only for kind 4, `NanoMenuPS3Folder.cpp:971`;
  `NanoSdMove` assigns groups to all its pairs).
- `linkFolder` chowns link to parent owner + `restorecon` hook;
  `sameFileKey:87-91` non-ASCII collapsing only causes extra
  serialisation, never false sharing. `treeMove` sync-before-delete
  ordering and reverse-order deletion correct.

## Refactors, in leverage order

1. Make failure results load-bearing: `removeFirst` failure marks
   the pair/group bad (and runs after cancel/group-drop decisions,
   confined to a caller-declared root); delete/rollback/merged/
   junk unlink and `rmdir` failures set `incomplete`/`fail`.
2. Verify result-1 destinations still exist before backup/delete,
   and re-check destination identity (not just size) at delete
   time; make `sameJob`/`counted` use `sameFileKey` like
   serialisation.
3. Reorder commit to be atomic per group: backup conflicts before
   relocate/link, or record enough to undo relocate on link/backup
   failure; `committed`/`allGroupsOut` reflect groups actually
   moved. Final sync after backup/delete/prune; flush pure copies
   whose caller switches a setting onto them.
4. Space model: count after the skip decision, peak = sum of
   concurrent temps (or cap concurrent overwrite bytes), count
   `saveReplaced` and cross-device conflict backups on their own
   drives, re-run the check after `stopPrograms` re-collect.
   Per-drive halt/flush failure attribution under `groupsApart`.
5. Descriptor-based `treeCopyRec`/`makeDirs` (openat + `O_NOFOLLOW`,
   verify pre-existing dst is a real dir), `readdir` errno check,
   overlap guard in the engine; iterative (explicit-stack,
   fd-bounded) tree walk/delete for deep trees.
6. Metadata policy in one place: preserve owner/mode (minus
   setuid/setgid) or explicitly chown to the destination parent;
   temp name that fits `NAME_MAX` (truncate + hash) and recovers
   from a planted `.nanocopy` directory.

## Gaps

Static review + host probes of the extracted TU (stub headers, host
FS); no device run. No FAT/exFAT/FUSE/SMB verification:
`renameat2(RENAME_NOREPLACE)` errnos, `fchmod`, `syncfs` durability,
symlink creation in shared storage, owner/mode presentation per
destination kind, and case-variant `sameJob` are analytic. Android
`RLIMIT_NOFILE`/stack size for Nano unknown; deep-tree threshold
measured on host only. SELinux labeling of files/dirs created by
`run()`/`treeCopy` (only the `linkFolder` link gets `restorecon`)
not assessed. Race windows assessed by inspection, not timed
exploitation; `readdir`-error path not fault-injected. Power-cut
durability is reasoning about sync placement. Dedupe by prior report
text.
