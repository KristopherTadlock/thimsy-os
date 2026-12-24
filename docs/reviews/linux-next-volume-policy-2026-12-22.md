# Adversarial review: `linux/src/thimsy-session/src/core/VolumePolicy.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (652 lines). At current linux-next tip
`fe5b0e7a` the file differs only in mount-option strings (FAT group/masks,
ext `nosymfollow`); no finding below is touched, so all stand at tip.

Deduped against the `volume_policy_test.cpp` review, which already filed
this subject's behaviours as unpresented shapes: `byId` naming the wrong
clone, clone stranding after check/mount failure or eject, stale duplicate
error text, same-id early return ignoring read-only/dirty changes, adopted
id mismatch and adopted-then-ignored, double eject/take-ownership,
completion callbacks in wrong states, fsck exit-code allowance unpinned,
id-shape and kept-list dialects, mountinfo edges, JSON subset. Those are
not re-filed; what follows is subject-level design and contract issues the
test review did not claim.

Evidence: full read of `VolumePolicy.cpp`/`.h`, the producers
(`io/Sysfs.cpp` `blockDev`/`isEmmc`, `io/Blkid.cpp` table/filesystem
probes) and the consumer (`Session.cpp` adopt/coldplug/runVol/request
paths) at base, fetched as plain text. Static review only — an
execution-risk notice on the local checkout limited this pass to reading;
nothing was built or run, and behavioural claims are by construction from
the named code paths. No device run.

## Verdict

The pure-policy shape is right: classify, clone resolution and the
check→mount→eject/ownership state machine are host-testable, actions are
explicit, and the safety defaults that exist are the right ones (GPT type
allowlist, boot-disk games-only, info stub, nosuid/nodev/noexec mounts,
all-zero serial rejected, monotonic fsck job ids). The weaknesses are
identity and failure semantics at the edges: a drive is its kernel name
plus a 32-bit-or-UUID serial, adoption is a dev+id note with no expiry or
verification, an unreadable partition table fails open, and several
"terminal" states (checking, check-failed, ejected) have no exit the
policy itself provides.

## Medium-high

### 1. An unreadable partition table fails open — a corrupt-GPT card's system partitions become drives

`classify` (`:99-122`) allowlists GPT types and excludes MBR extended
entries, but when `dev.table` is empty the only exclusions are partitions
named `uboot`/`boot`/`root`/`data`. The producer cannot distinguish "no
table" from "table present but unreadable": `readPartTable`
(`io/Blkid.cpp`) fails on a protective MBR without a readable GPT, on GPT
header/entry CRC mismatch, and on an unreadable entry array, and
`Session::handleBlock` then leaves `table`/`partType` empty (partName
still arrives from the uevent). So a non-boot card whose GPT is corrupt —
exactly the card most likely to need care — has every partition classified
Drive unless it happens to carry one of the four names: its ESP (FAT,
serial present) is fsck-repaired if dirty and mounted read-write, its
Linux root (ext4) gets `e2fsck -p` and an ownership decision prompt, and
a `games` partition mounts with no type check at all. The boot disk is
protected by the games-only rule (`:109-116`); every other disk is not.
The same fail-open shape recurs in the producer facts the policy trusts:
`emmc` is false when the sysfs `device/type` read fails
(`Sysfs::isEmmc`), so internal-storage partitions are eligible whenever
that read and the boot-disk name both miss; `diskHasPartitions` false on a
scan race makes a partitioned disk's whole-disk node a drive candidate;
`readOnly` false on a failed read sends a read-only device down the
fsck-and-mount-rw path. Only `sizeBytes` fails closed (0 is "under
1 MiB"). Nothing in `BlockDev` distinguishes "known false" from "not
read", so the policy cannot fail closed even where it wants to.

### 2. Adoption is an unverified dev+id note with no expiry; a stale one fabricates or orphans a mount

`adoptMounted` (`:603-607`) records `{dev, id, ownership}` and
`onDevice` (`:443-452`) honours it if the next volume on that dev has the
same id, setting `extra.mounted` so `start` reports Mounted with no mount
action. There is no check that the mount still exists, is still the
topmost at `/storage/<id>`, still has the options the ownership was
inferred from, or was ever verified to carry nosuid/nodev/noexec.
Reachable shapes:

- The adopted device is already gone at session start (mount of a removed
  card still in mountinfo, sysfs node absent): coldplug never presents
  it, no removal event clears the note (`onRemoved` is the only eraser
  besides consumption), and a clone inserted later into the same slot
  inherits `mounted=true` — Nano is told the drive is mounted at a path
  that holds the old card's stale mount or an empty directory, eject
  unmounts whatever is there and reports "still mounted" forever.
- The device's first presentation probes transiently wrong (filesystem
  probe failure, different id): the note is consumed and erased
  regardless of match, the real mount is orphaned at `/storage/<id>`, and
  the later correct presentation checks and mounts *over* it. Eject then
  unmounts the top mount and publishes Ejected while the orphan remains
  mounted and reachable at the same path.
- Ownership is inferred once, at adopt time, from mount/superblock option
  strings (`ownershipOfMount`, `:201-207`): superblock `ro` means
  FsError, mount `ro` means NeedsDecision. That distinction rests
  entirely on the mounter having used a bind-ro rather than a superblock
  remount for the decision state — a contract recorded nowhere in the
  policy — and on nobody having remounted since. A decision-pending drive
  adopted as FsError can never be taken (`takeOwnership` refuses FsError
  outright), and an FsError drive adopted as NeedsDecision gets a
  take-ownership attempt against a read-only superblock.

### 3. Release-by-lazy-detach plus immediate recheck: fsck can run against a still-mounted filesystem

`release(v, lazy=true)` is used not only for removal but for in-place
replacement: a device that reappears with a different id, or becomes
ignored, is lazy-detached (`onDevice`, `:391-397` and `:428-431`), and the
new volume on the same dev is then started in the same call — fsck first
for exFAT/ext4/dirty FAT. A lazy detach leaves the old mount alive for
any open file or dirty page cache; `e2fsck -p`/`fsck.exfat -p` repairing
the device while a detached mount of (in the reformat-in-place case) the
same filesystem can still write back is the classic fsck-on-mounted-fs
corruption shape. The policy has no state for "old mount not yet gone"
barring the new check, and `onUnmountDone` for the detached mount arrives
after the volume record has been erased, so nothing ever reconciles it.
The same identity-by-mountpoint weakness applies to demotion in
`resolveDuplicates` (`:371-378`): a mounted clone that loses is unmounted
by path, non-lazily; if two clone mounts are stacked at `/storage/<id>`
(both adopted, say), the unmount removes the topmost — which may be the
winner's — while the bookkeeping marks the loser unmounted and the winner
mounted. If that unmount instead fails busy, `onUnmountDone` overwrites
the duplicate error with "still mounted", `extra.mounted` stays true, and
the loser's rank (mounted=2) wins the next resolution: the two clones
oscillate, each demotion unmounting by path.

### 4. Checking has no deadline and no kill confirmation; a wedged or unkillable fsck blocks the drive and can overlap its replacement

The policy issues Fsck and waits forever: no timeout action, no
progress, and eject/take-ownership require Mounted, so a check wedged on
a failing card leaves the drive in Checking, its clones Duplicate, with
removal as the only exit. The consumer adds no watchdog either
(`Session::runVol` spawns and records the pid; nothing reaps on a timer).
Removal issues KillFsck, which the consumer implements as a single
`kill(-pid, SIGTERM)` and immediately forgets the pid; the policy
likewise clears `fsckJob` at release and has no "killing" state. Reinsert
the same card and `start` issues a fresh job — if the old fsck ignored or
had not yet acted on SIGTERM (a process in uninterruptible I/O on the
very card that wedged it is the likely case), two auto-repairing fscks
run concurrently on one filesystem. Job ids are monotonic so completions
cannot cross-talk; the processes themselves can.

## Medium

- **MBR types are unrestricted where GPT types are allowlisted.**
  `classify` (`:105-108`) excludes only extended (`05`/`0f`/`85`) and
  protective (`ee`) MBR entries. An MBR ESP (`ef`), Windows recovery
  (`27`), swap (`82`), LVM (`8e`) or RAID (`fd`) partition whose contents
  probe as FAT/ext4 becomes a read-write drive, dirty-flag fsck repair
  included — the header's "only the types Android's vold mounts" holds
  for GPT only. Symmetrically, GPT basic-data partitions named like
  system partitions on a non-boot disk are drives; the name exclusions
  apply only when the table is unread.
- **Auto-repair precedes consent.** exFAT and ext4 are checked with
  repair (`-p`) on every insertion, dirty FAT with `-a`, before any
  ownership decision: a drive the user then keeps read-only — or a clone
  that turns out to be a duplicate only after its check started — has
  already been written to. `fsckNeeded` also keys repair solely off the
  dirty flag for FAT, so a clean-flagged but corrupt FAT is mounted
  unchecked, and a spawn failure is reported as "the check was killed"
  (`onFsckDone` exit −1), indistinguishable from a real kill and equally
  terminal.
- **Terminal states strand clones by rank design** (behaviour filed in
  the test review; the root cause is here): `started` stays true through
  CheckFailed, MountFailed and Ejected, so those volumes outrank a
  waiting clone (rank 1 > 0) forever, and `resolveDuplicates` is not
  called from `onFsckDone`/`onMountDone`/`onUnmountDone` at all, so even
  a rank fix alone would not promote on failure. Eject-by-id likewise
  never promotes the clone the user could have been offered.
- **Identity is serial-only, and the kept-read-only list inherits it.**
  Two partitions on one disk with the same FAT serial (cloned partitions,
  a games+data pair imaged together) are "clones": the second never
  mounts. A keep-read-only decline recorded for one card applies to any
  later card with the same 32-bit FAT serial, and taking ownership erases
  the decline for all of them. The GPT partition UUID is read by the
  producer (`PartEntry::partUuid`) but never carried into `BlockDev`, so
  the policy could not distinguish these even where the table allows it.
- **Published label is unvalidated bytes.** `toJson` emits `label` as
  probed; an ext4 label is 16 arbitrary bytes and can be invalid UTF-8,
  so one card can make `volumes.json` unparseable for Nano's JSON reader
  and take every other drive's listing with it. Error text and ids are
  policy-generated and safe; the label is the one attacker/card-controlled
  string in the file.
- **Config is only half-real.** `storageDir`/`mediaRwDir` are policy
  config, but the consumer hardcodes `/storage/` in `adoptMounts` and
  creates the media_rw symlink under `/run/thimsy/media_rw` while the
  policy advertises `/mnt/media_rw/<id>` in JSON. Changing the config
  (or the constants) silently desynchronises adoption, the symlink and
  the advertised path; nothing asserts they agree.
- **Mount options are one dialect.** Unknown filesystem types fall
  through to the ext option string in the public `mountOptions`; ext4
  gets no explicit `errors=` policy (the superblock's stored setting
  decides whether an error remounts read-only — which the FsError
  inference then depends on); FAT gets `flush` but exFAT only `dirsync`,
  so the power-loss window differs by filesystem for no stated reason.
- **Bookkeeping edges.** `setKeptReadOnly` and `adoptMounted` do not set
  `changed_`; the kept list grows without bound or pruning (consumer caps
  the file at 64 KiB, after which saves fail and declines stop
  persisting, silently apart from a log line); `onUnmountDone` failure
  sets `changed_` and overwrites the volume's error even in Duplicate or
  Checking states, and its success clears errors it did not cause;
  virtual-device prefixes match without a digit boundary (`md`, `sr`,
  `fd`, `ram`) and the list omits `ubiblock`/`aoe`/`drbd`/`rbd`/`pmem`
  shapes, so classification leans on kernel naming staying as assumed.

## Cleared

- The four GPT type GUID constants are the correct well-known values
  (basic data, Linux filesystem, Linux reserved, Linux home).
- Boot-disk rule: only the basic-data `games` partition, and not even
  that when the type can't be read; info-stub size/name rule; eMMC
  hardware partitions (`bootN`/`rpmb`) recognised by shape.
- Clone winner intent (mounted > checking > earliest arrival, slot order
  at coldplug) is documented and implemented as documented; duplicate
  volumes are never started while a winner is mounted or checking.
- Mounts are nosuid/nodev/noexec with FAT ownership pinned to Nano;
  all-zero serials rejected for both id shapes; fsck job ids monotonic
  and completions for vanished drives ignored; mountinfo parsing requires
  the `-` separator at or after field 6 and `superblockReadOnlyAt` takes
  the topmost mount; kept-list parsing caps length and charset.

## Refactors, in leverage order

1. Make unreadable facts explicit in `BlockDev` (table state:
   gpt/mbr/none/unreadable; emmc/readOnly/diskHasPartitions as
   known/unknown) and fail closed in `classify` for a protective-MBR or
   CRC-failed GPT, as the boot-disk rule already does.
2. Adoption as a verified, expiring claim: re-check mountinfo at
   `onDevice` time (mount still topmost at the path, source dev matches,
   options carry nosuid/nodev/noexec), expire notes for devices absent
   at coldplug, and keep the note (or unmount the orphan) when the first
   presentation does not match.
3. A "releasing" state: no fsck/mount on a dev until its previous mount
   is confirmed gone (or the detach is known final), unmount identity by
   device+mount-id rather than path, and demotion that cannot oscillate.
4. Fsck deadline in the policy (timeout action, then kill with
   confirmation before the dev can restart), and a Checking exit the user
   can reach (eject-while-checking).
5. Call `resolveDuplicates` from every completion path and rank
   failed/ejected below a waiting clone, so promotion is a policy
   property rather than a removal side effect.
6. MBR type allowlist to match the GPT one; carry `partUuid` into
   `BlockDev` and use it (with the serial) for clone/kept identity.
7. Sanitise the label at publish (valid UTF-8 or empty), single-source
   the storage/media_rw paths between policy config and consumer
   constants, and prune or bound the kept-read-only set.

## Gaps

Static review only (execution-risk notice on the checkout): no build, no
test run, no device, no mount/fsck execution; consumer and producer
behaviour read at base, not observed. Whether `/mnt/media_rw` is bound
elsewhere (init scripts) was not checked. Tip assessed by file diff;
dedupe by prior report text.
