# Adversarial review: `linux/src/thimsy-session/tests/idmap_test.cpp`

Queue base `373eaef6` (557 lines, 14 tests). At current
`linux-next` tip `3f3bc53d` the file differs only by the
`nosymfollow` option joining `kOptions`, `flagNames` and the
two expected mount strings (subjects: `kNoSymFollow` in
`kPerMountFlags`, a `nosymfollow` split entry, a
map-text `makeIdmapUserns` overload, `kPrivateStageDir`);
every finding below stands at tip, and the new overload is
itself unpresented here. Review only; no fixes.

Evidence: full read of the file at base, `io/Idmap.h`,
`io/Idmap.cpp`, `io/Mounter.h`/`.cpp`, the session
Makefile wildcard wiring (`tests/*_test.cpp`, ASan/UBSan,
run by `tests/run.sh`'s thimsy-session suite) and
`io_test.cpp`'s `splitMountOptions` case. Suite built from
a base extract under ASan/UBSan: **14/14 passed**; a
combined run of **12 disjoint subject mutations also
passed 14/14** (named in the findings). Deduped against
PR #160: the volume-policy test review (options/ownership
decisions upstream of this file), the module-host review
(the session Makefile's missing test-count floor, not
re-raised), and `io_test.cpp` (`splitMountOptions`
dirsync/ro/rw/data and `setImmutable`'s neighbours are
its surface; only the entries it does not present are
raised here).

Verdict: a strong centre. The fake records every call and
the happy paths are asserted as exact ordered sequences —
staging, owner/statvfs reads, the move for an owned drive,
the whole user-namespace dance (setgroups deny, uid/gid
maps with the owner's own ids, ns open, child ended,
open_tree, setattr, move_mount, both fds closed, staging
detached), nosuid/nodev forced on every mount whatever the
options say (idmapped, fallback remount, owned, taking
ownership, plain mount), a read-only superblock as
FsError vs asked-for ro vs statvfs failure, all eight
idmap steps failing into the read-only fallback with exact
`idmapError` text, nothing left mounted on the presented
failures, fd/child leak checks, taking the top folder
(chown only it, ro dropped, detach-then-move), the private
stage bind with respawn detach and private-failure
rollback, prepare-once/refuse-unprepared semantics with a
journal that outlives the mounter, per-device staging, and
the access names. `kNanoId` is pinned by literal 1000s in
the map/chown strings, not self-oracled. The weaknesses
are the bits the fake cannot render, the two subject
halves it never touches, and failure shapes presented
once per entry point.

## Medium-high

1. **The exact sequences pin only the ten flags
   `flagNames` knows.** Every other mount bit is invisible
   in the recorded strings, so adding or dropping it stays
   green (mutation-verified together): `MS_REC` on the
   stage bind and on the private remount (recursive bind
   copies a predecessor's staged submounts; private+rec
   changes propagation for everything under the stage —
   the exact property step 0 exists to control),
   `MS_NODIRATIME | MS_RELATIME` dropped from
   `kPerMountFlags` (the fallback remount silently resets
   atime policy), and by construction `MS_SYNCHRONOUS`,
   `MS_SLAVE`/`MS_SHARED`/`MS_UNBINDABLE` added beside
   `MS_PRIVATE`, `MS_STRICTATIME`, `MS_LAZYTIME`,
   `MS_SILENT`, and `MNT_FORCE` beside `MNT_DETACH` (the
   fake renders only "detach"). Tip's `nosymfollow` needed
   a manual `flagNames` addition to become visible at
   all, which is the shape of the hole: a new per-mount
   flag is unpinned until someone remembers the table.

2. **The real system-call layer and the command mounter
   are never presented.** No test in the tree references
   `makeRealMountSys` or `makeCommandMounter`. Swapping
   `kMountAttrNosuid`/`kMountAttrNodev` in `Idmap.cpp`
   stays green (mutation-verified): the fake records
   `setattr … nosuid,nodev` in `MS_*` terms, so the
   translation to `MOUNT_ATTR_*` — the security flags on
   the idmapped mount — is asserted nowhere. Likewise
   unpresented: the fork/pipe/unshare child protocol
   (status byte, hold pipe, reaping, destructor cleanup
   of `holds_`), the shared syscall numbers and
   `mount_attr` packing, `writeFile` partial writes,
   `ownerOf` stat, `makeDir` errno, and the whole
   `CommandMounter` (argv/env/log/timeout, its fabricated
   Owned 1000:1000 result — mutating it to ReadOnly stays
   green — prepare-always-true, take-ownership refusal).
   Fake-hardware behaviour is therefore pinned by nothing
   here or elsewhere.

3. **Failure shapes are presented once per entry point,
   and cleanup failures never.** `makeDir` failure is
   presented at no entry point: ignoring its error in
   `mountExtForNano` stays green (mutation-verified), and
   `prepareStage`/`takeExtOwnership` makeDir failures are
   likewise absent. `takeExtOwnership` presents chown and
   move failure only — the writable mount failing and
   detaching the read-only mount failing are absent, and
   mutating the detach-failure path to leak the staging
   mount and report `*stillMounted = false` stays green.
   The fallback's move failing after a successful
   read-only remount is absent (the presented move
   failures are the owned/FsError move and `move_mount`).
   Every cleanup detach's result is ignored by the
   subject and its failure unpresented: staging detach
   after a successful idmap (stage left mounted, next
   mount of that device stacks over it), owner-read and
   fallback cleanup, chown-failure cleanup, and
   `prepareStage`'s private-failure rollback detach —
   where a failed rollback leaves a shared bind that
   propagates staging into Nano, and `SyscallMounter`'s
   destructor will not retry it because `staged_` is
   false. The fake's failures are permanent prefix
   matches, so a call failing once then succeeding (the
   prepare loop's detach-until-failure shape) cannot be
   presented at all: shrinking the loop bound 8 → 2 stays
   green (mutation-verified), and a predecessor's stacked
   binds are unmodelled (finding 4).

## Medium

4. **The fake's mount model is a set of points.** No
   stacking (mount/move over an existing mount or over
   the staging point), no propagation (private is a call
   sequence, not a property), no per-mount flags or
   read-only state (the fallback remount's ro is a string;
   nothing checks the moved mount is the read-only one),
   no superblock identity (taking ownership's second mount
   of the same device is a fresh set entry; chown does
   not update the recorded owner), no directory existence
   (`move_mount`/move to a nonexistent or already-mounted
   `dir` succeeds — who creates `/storage/<id>` is a
   caller contract this file never states), `ownerOf`
   answers for any mounted path, `isReadOnly` is one
   global bool for any path, and `setIdmap`/`moveMount`
   accept any fd (fd identity is pinned only by the exact
   strings). Composition on top of that model is absent:
   mounting the same device/dir twice, a second drive
   while the first is staged, `takeOwnership` when `dir`
   is not mounted (the detach-failure path of finding 3).

5. **Identity and result fields at the joins.**
   FsError-vs-Owned precedence is unpresented: a drive
   owned by 1000 whose superblock went read-only takes
   neither presented shape (FsError presents owner 0,
   Owned presents a writable superblock), and swapping
   the precedence in the access assignment stays green
   (mutation-verified) — the difference is a filesystem
   error report vs a silent owned mount. Owned with
   asked-for `ro` is likewise absent. `res.ownerUid/Gid`
   are asserted only on the Owned path, `idmapError`
   only on Idmapped/ReadOnly; a failure result's fields
   and `err` on success are unasserted. `stageFor` is
   presented for `sda1`/`sdb1` only: same-basename devices
   colliding on one stage, a device with no slash, and a
   trailing slash (stage = root + "/") are absent. The
   plain `mount`/`unmount` pair presents one success
   each: failures and their `err` text are absent, and
   `unmount(lazy=false)` is never presented — always
   passing `MNT_DETACH` stays green (mutation-verified).

6. **Options and data are one dialect.** The staging
   mount's data string is never presented: dropping
   `data` in `mountExtForNano` stays green
   (mutation-verified) — only the plain mount's `utf8`
   shows data passthrough, through different code. An ext
   data option (`errors=…`, `commit=…`) reaching the
   staging mount, and surviving into taking-ownership's
   remount, is absent. `splitMountOptions` entries
   `sync` and `nodiratime` are presented nowhere
   (deleting both stays green; `io_test.cpp` covers
   dirsync/ro/rw/data), and the unrecognised shapes —
   `relatime` (falls into the data string), spaces after
   commas, duplicates, empty elements — are absent, so
   what a future VolumePolicy option would become is
   unpinned. `kOptions` is a hand copy of VolumePolicy's
   ext4 options (tip's `nosymfollow` had to be copied in
   by hand); nothing ties the copy to the source.

## Medium-low

7. `toString` of an out-of-range `NanoAccess` ("?") is
   unpresented; `err` is never asserted empty/cleared on
   success; the second `prepareForNano` after success is
   presented, but `prepareForNano` after a successful
   stage and a later failure state is not a shape the
   mounter can take. The pid/fd exactness is good, but
   both fakes count from fixed starts (4242, 10), so a
   subject that assumed small fds would not be caught —
   by construction only; nothing in the subject does.

## Gaps

Built and run from a base extract with direct g++
(ASan/UBSan), not through the session Makefile/`make
check` or CI (wiring read, not run); mutation evidence is
one combined run of 12 disjoint mutations, not each
isolated. No device, kernel idmapped mount, user
namespace, propagation or fake-hardware run: mount
semantics are assessed from the subject, its comments and
the fake's model. Tip assessed by diff, suite not re-run
at tip. Extract cleaned up.
