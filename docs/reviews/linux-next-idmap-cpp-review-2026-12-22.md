# Adversarial review: `linux/src/thimsy-session/src/io/Idmap.cpp`

Queue base `373eaef6` (391 lines). At current `linux-next` tip
`ee99a5853` the file differs by `kNoSymFollow` joining
`kPerMountFlags` and `makeIdmapUserns` splitting into a
map-text overload (header adds `kPrivateStageDir` and the
overload declaration; `Mounter.cpp` learns `nosymfollow`).
Every finding below stands at tip; the tip delta is assessed
where it touches one. Review only; no fixes.

Evidence: full read of the file at base, `io/Idmap.h`,
`io/Mounter.h`/`.cpp` (the `MountSys` seam, `stageFor`,
prepare-once, `splitMountOptions`), the production callers
(`Session.cpp` prepare/mount/take-ownership actions and the
stage path, `VolumePolicy.cpp` ext4 options and
`mountsForNano`), `libthimsy` `makeDirs`, and
`tests/idmap_test.cpp`'s subject surface. The real syscall
layer was probed from a base extract compiled with g++
(stubs only for `makeDirs` and a copy of
`splitMountOptions`' flag table) inside a private mount
namespace: the user-namespace child protocol
(`makeIdmapUserns(0, 0)` returned a live ns fd, child
reaped), `prepareStage`'s private bind, a root-owned tmpfs
presented idmapped (`rw,nosuid,nodev,noexec,noatime,idmapped`
in mountinfo, top folder showing 1000:1000, a uid-1000
create succeeding with its setuid bit preserved), the
read-only fallback on proc (idmap `EINVAL`, mount moved
`ro,nosuid,nodev,relatime` — relatime survives the bind
remount), and the specific behaviours cited in findings 2,
3 and 5. Deduped against PR #160: the `idmap_test.cpp`
review (the fake's flag blindness, the real layer and
`CommandMounter` being unpresented, cleanup-detach failures
being unpresented and their results ignored, the fake's
set-of-points mount model, FsError/Owned precedence and
`stageFor` shapes being unpresented, the options dialect),
the ShareMounts and Volumes/VolumePolicy reviews (drive
identity by kernel name/serial upstream of this file,
adoption, prompt state), and the Session review. Findings
below are the subject behaviours those reports did not
raise; where a deduped weakness is the trigger, that is
said rather than re-counted.

Verdict: a strong centre, and the probe confirms the core
mechanism does what the header says. The staging bind is
made private before Nano's namespace exists and prepare
runs once (caller-enforced); nosuid/nodev are forced on
every drive mount whatever the options say; the idmapped
copy is an `open_tree` clone with `MOUNT_ATTR_IDMAP` plus
nosuid/nodev/noexec re-asserted, moved into place, staging
detached; the child protocol uses `O_CLOEXEC` pipes,
async-signal-safe calls only in the child, `setgroups`
deny before the maps, the child held alive while `/proc`
is written (no pid-reuse window) and always reaped; every
idmap step's failure lands in the per-mount read-only
fallback with the step named; taking ownership chowns only
the top folder and swaps mounts by detach-then-move so
open files survive; errno is captured before cleanup calls
can clobber it. The weaknesses are the staging point's
exposure, the absence of identity checks at the destructive
joins, and ownership/flag definitions that are narrower in
the subject than in the documents around it.

## Medium

1. **The private staging point is not root-only, so the
   transient writable staging mount is reachable by Nano.**
   `RealMountSys::makeDir` is `makeDirs(dir)` with its
   default mode 0755 (subject to umask; nothing in the
   subject or in `Session.cpp`'s directory creation asks
   for 0700), and the parents are `/run/thimsy` (1775,
   group nano) and `/run/thimsy/session` (0755). The stage
   path is predictable (`<stage>/<dev>`), so a game running
   as nano can poll and open files on the drive while it
   sits mounted read-write at the staging point — before
   the idmap/read-only/FsError decision is applied, and
   including on paths where presentation then fails and the
   drive is never offered at `/storage/<id>` at all. An
   open descriptor survives the subsequent move/detach;
   the read-only fallback's bind remount refuses later
   writes through it, but reads and any writable shared
   mapping made in the window are not revoked by anything
   here. The same exposure makes the deduped
   cleanup-detach-failure residue a standing Nano-reachable
   mount at a known path rather than a private leak. At
   tip the header calls the stage "under its own root-only
   run folder" (`kPrivateStageDir`), but no mode change
   accompanies the comment, and `makeDirs` on an existing
   directory keeps whatever mode a previous session left,
   so even a future 0700 at creation would not repair a
   respawned tree. `MountSys::makeDir` is called only for
   staging paths, so the seam can carry the stricter mode
   without touching other callers.

2. **No identity or mountpoint verification at the joins:
   mounts stack, and taking ownership detaches and chowns
   whatever it is pointed at.** `mountExtForNano` never
   checks that `stage` or `dir` is unmounted, and
   `takeExtOwnership` never checks that `dir` is the
   read-only mount of `dev` (or a mount at all) before
   mounting `dev` writable, chowning its top folder and
   detaching `dir`. Probe-verified at subject level: a
   second `mountExtForNano` on the same stage and dir
   succeeds and stacks an idmapped mount over the first,
   and `takeExtOwnership` pointed at an unrelated mount
   succeeds, chowning the new device's top folder and
   detaching the unrelated mount. The production caller
   normally guards this — `VolumePolicy`'s state machine
   owns which drive is where (its identity weaknesses are
   deduped above) — but the subject's own contracts
   ("nothing is then left mounted", "after a ReadOnly
   mount") are unenforced, and the triggers are already in
   the tree: a cleanup detach that failed leaves `stage`
   mounted for the next mount of that device to stack
   over (revealing the residue again when the top mount
   moves), a respawned session re-presenting a drive, or
   a duplicated mount action. The destructive half is
   taking ownership: its chown is irreversible and lands
   on whatever `dev` mounts at that moment, with no check
   that the top folder's owner is the one the user was
   prompted about.

## Medium-low

3. **"Owned" is a uid-only predicate; the gid half of
   ownership is ignored.** `mountExtForNano` moves the
   drive as `Owned` when `ownerUid == kNanoId`, whatever
   `ownerGid` is. Probe-verified: a top folder at
   1000:0 is presented `owned`. `linux/docs/session.md`
   defines the `nano` ownership state as "uid and gid
   1000", and `takeExtOwnership` chowns both, so the
   subject disagrees with its own documentation and with
   its sibling function. Consequences both ways: a
   1000:0 (or 1000:27, 1000:999) top folder is reported
   as nano's while its group is foreign — setgid
   inheritance and group access on the drive then operate
   on that group — and a top folder whose access for Nano
   would come through the group (e.g. 0570 1000:500, or
   2770 with gid 1000 and a foreign uid that the uid check
   sends to idmap anyway) is never given the mapping that
   would make the group side work, because the uid check
   short-circuits first. The result fields carry both ids
   to the caller, so the information to decide correctly
   is already read; only the predicate drops half of it.

4. **The forced-flag set is narrower than the protection
   the header describes; noexec and (at tip) nosymfollow
   are policy-string-deep.** `kDriveMountFlags` forces
   only `MS_NOSUID | MS_NODEV`. `noexec` reaches every
   ext mount today because `VolumePolicy::mountOptions`
   spells it, and at tip `nosymfollow` likewise; the
   subject neither forces nor verifies either. In the
   idmap step, `mountAttrsFor` re-asserts only
   nosuid/nodev/noexec — `MOUNT_ATTR_NOSYMFOLLOW` is never
   set, so the idmapped copy's symlink protection is
   purely inherited from the staging mount (sound today,
   since the subject just made that mount, but it is
   inheritance, not the re-assertion the comment claims
   for nosuid/nodev). The fallback remount at tip does
   preserve nosymfollow via `kPerMountFlags`. So a future
   options change in `VolumePolicy` — or any other caller
   of `mountForNano` — silently presents an exec-allowed,
   symlink-following drive, and nothing in this file would
   notice. The seam split is the issue: the security
   flags live half in the subject (forced) and half in a
   caller's option string, with the header's W8-IDMAP-13
   framing covering only the forced half. (The fake
   hardware `CommandMounter` forces none of them; that
   path mounts nothing real and is not counted.)

5. **The single-extent mapping leaves root unmapped on the
   presented drive, and the privileged-owner artefacts
   persist on the medium.** Only `owner -> 1000` is
   mapped, so uid 0 in the session's namespace has no
   mapping on an idmapped mount. Probe-verified on tmpfs:
   root can read, append, unlink and chmod through the
   idmapped mount, but creating a new file or directory
   fails `EOVERFLOW`. Any root program that creates
   anything on a presented drive — a folder, a temp file,
   a lock — fails on idmapped drives while succeeding on
   owned and read-only-fallback ones, an access-dependent
   behaviour nothing in the header or `session.md`
   mentions; the design silently assumes Nano is the only
   writer. The mirror image is documented for uid (the
   header notes Nano's creates are stored as the owner,
   "setuid ones included", with nosuid/nodev as the
   mitigation) but not for gid or for persistence: a
   fresh ext4 top folder is commonly 0:0, so Nano
   routinely creates files stored as root:root, setgid
   bits preserved (probe: a 04755 create through the
   idmapped mount kept its setuid bit), and nosuid/nodev
   protect only this mount on this device — the artefacts
   travel with the card to whatever mounts it next. That
   may be the right OA-29 tradeoff, since refusing
   privileged owners would defeat the feature for the
   common case, but the gid half and the cross-host half
   are nowhere stated as accepted.

## Low

6. `isReadOnly`'s result is discarded: if `statvfs` on the
   just-mounted staging point fails (drive yanked or
   erroring between `ownerOf` and the check), `readOnly`
   stays false and a filesystem-error drive is presented
   as idmapped/owned writable, or reaches the ownership
   prompt, instead of `FsError`. Recovery exists
   downstream (`Session.cpp` re-checks mountinfo after a
   failed take-ownership), so this mislabels rather than
   loses the drive, but the header's step 2 presents the
   read-only check as a decision input, and a failed
   `statvfs` on a mount made one call earlier is itself
   evidence about the drive. The same shape, smaller:
   `takeExtOwnership`'s chown clears any setgid bit (and
   file capabilities) on the top folder as a side effect
   of `chown(2)`, so taking ownership silently changes
   group inheritance for everything created afterwards,
   where the idmapped presentation preserved it; and a
   top folder with mode 000 stays inaccessible to Nano
   under every access outcome, including after the user
   agrees to take ownership, with no outcome naming that.

   At tip, the new map-text `makeIdmapUserns` overload
   writes its two strings to `uid_map`/`gid_map`
   unvalidated. Its only caller builds them from a launch
   plan, so this is a seam note rather than a reachable
   hole: the function that was previously incapable of
   writing anything but a single `owner -> 1000` extent
   can now write arbitrary extents, and nothing in the
   subject states who may ask for that.

## Gaps

Probed in this VM's nested user namespace (uid_map
`0 131072 65536`) with tmpfs and proc standing in for
ext4, inside a private mount namespace; not on a device,
not in the initial namespace, and not with a real ext
filesystem, removable card, or Nano slave namespace, so
propagation of the moved mount into Nano's namespace,
respawn adoption, journal replay on the writable staging
mount, and `EOVERFLOW` creation semantics on ext4
specifically are assessed from the code and the tmpfs
probe, not observed. The probe's `splitMountOptions` was
a copy of the base flag table and `makeDirs` a stub, so
option-splitting behaviour is read, not run, evidence.
Cleanup-detach failure was not injected into the real
layer. Tip assessed by diff; the probe was not re-run at
tip. Extract cleaned up.
