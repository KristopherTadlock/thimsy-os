# Adversarial review: `linux/src/thimsy-session/tests/volume_policy_test.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (796 lines, 34 tests). At current
linux-next `b7f38abd` the test and subject differ only in mount-option
strings (FAT group/masks, ext `nosymfollow`, with the test's literals
updated to match); no finding below is touched. PR #164 (`af0ddc04`)
carries test and subject byte-identical to base, so every finding stands
at tip and survives #164.

Deduped against the ShareMounts review (its mountinfo use) and the Nano
`volumes_test.cpp` review (a different subject: Nano's store paths). What
follows is this suite's own false confidence.

Evidence: full read of the test, `VolumePolicy.cpp`/`.h`, the producers
(`io/Sysfs.cpp` `blockDev`, `io/Blkid.cpp` partition-table/filesystem
probes) and the consumer (`Session.cpp` adopt/eject/take-ownership paths,
`tests/run.sh`, the session Makefile). Standalone ASan+UBSan build of the
base closure (test + `VolumePolicy.cpp` + libthimsy `json.cpp`, gtest
stand-in): **34/34 passed**. Eighteen subject mutations: the control went
red, **the other seventeen stayed green**. Probes for unpresented shapes
are marked as such. No device run; the full session `make check` was not
run.

## Verdict

Where it looks, it is exact: info-stub boundaries in both table states,
clone first-attached/mounted/adopted shapes, exact mount-option strings,
ownership decision/decline/error flows, mountinfo optional fields and
topmost-wins. It runs in CI (`tests/run.sh cxx` → thimsy-session `check`,
wildcard test discovery, sanitized). The false confidence is identity and
transitions: the GUID constants are a self-oracle, `byId` can name the
wrong clone, terminal states strand clones, several device transitions
are never presented, and whole classify branches are deletable green.

## Medium-high

### 1. The partition-type GUIDs are a self-oracle

Every fixture types its partition with the subject's own constants
(`kTypeBasicData`, `kTypeLinuxData`, `kTypeLinuxReserved`,
`kTypeLinuxHome`, test `:79-160`), and `classify` compares against the
same constants. Mutating a digit of the basic-data or Linux-home GUID in
`VolumePolicy.cpp:10-13` stayed green — yet those strings are the whole
contract with the GPT on real cards (`io/Blkid.cpp` formats the on-disk
GUID upper-case and hands it over). A typo'd constant would make the
boot card's games partition, or every Linux-data drive, silently not a
drive, and this suite would still pass. Only the root GUID is a literal
(`:86`), and it is asserted merely to differ. The same shape, smaller:
`cfg.gamesName` is never varied (hard-coding `"games"` in `classify`
stayed green), and `PolicyConfig`'s `storageDir`/`mediaRwDir` defaults
are pinned only through the one JSON case.

### 2. `byId` names the lexicographically first clone, not the used one

`byId` (`VolumePolicy.cpp:282-287`) returns the first map entry with the
id — kernel-name order. Every clone test happens to make that the used
drive (`mmcblk2p1` before `sda1`). Probe: USB clone `sda1` attached
first and mounted, `mmcblk2p1` duplicate — `byId` returns the duplicate.
The consumer depends on the distinction: `Session.cpp`'s eject path
checks `byId(...)->state == Mounted` before asking modules to release
the drive (the USB MTP slot), then re-reads `byId` to decide success;
take-ownership likewise re-reads `byId(...)->ownership`. With the probe's
shape, eject skips the module release and then reports the duplicate's
error as the result even when the unmount succeeded, and a successful
take-ownership reports failure. No test presents a used clone whose name
sorts after its duplicate.

### 3. A failed or ejected used drive strands its clones; promotion order is unpinned

Clone tests cover removal of the used drive (one clone waiting) and
removal of a duplicate. Probe-verified unpresented shapes: the used
drive's check fails (exit 4) — the waiting clone stays `duplicate`
forever, error still claiming the failed drive "is used"; same after
mount failure by the same rank logic, and after eject (the clone is not
promoted, which may or may not be the intent for an eject-by-id, but
nothing pins it). With three clones, removing the used one promotes the
earliest waiter (probe), but the remaining duplicate's error still names
the removed drive — `resolveDuplicates` skips volumes already
`Duplicate` (`VolumePolicy.cpp:371`), so their error text is never
refreshed. The arrival-order tie-break itself is deletable: reversing
the `seq` comparison stayed green, because in every test the first
arrival is already checking/mounted (higher rank) before a clone appears,
so `seq` never decides anything.

### 4. Device transitions after first sight are mostly unpresented

Presented: reserved→basic-data, reformat (fs and id both change),
ejected repeat, same-device repeat while checking. Never presented, all
probe-verified behaviours with no pin:

- A drive that becomes ignored (retyped, table now read as a system
  type): the release-and-promote-clone path in `onDevice` — deleting it
  wholesale stayed green.
- Adopted mount whose device reappears with a different id (card swapped
  while the session was down): no unmount of the old mount is emitted;
  the new filesystem is checked and mounted over the same device while
  `/storage/<old-id>` stays mounted from it.
- Adopted mount whose device first reappears as ignored, then as the
  same drive: the stale adoption survives the ignored sighting and is
  honoured later (probe: mounted with no check), however old the mount
  actually is by then.
- Same id and filesystem, changed facts: read-only appearing, dirty flag
  appearing, label/size change. The early return (`:423-431`) updates
  only label/size — deleting even that stayed green — and ignores
  `readOnly`/`dirty`/`kind`/`partn`/`bootDisk`, so the published JSON
  keeps saying `read_only: false` for a drive that went read-only
  (probe). A check-failed or mount-failed drive re-presented unchanged
  likewise never retries; only removal/reinsertion does, unpinned.
- Raw→formatted and mounted→raw/no-serial on the same device
  (unsupported/no-id transitions in both directions).

### 5. Whole classify branches are deletable green

Mutations that stayed green: the virtual-device list reduced to just
`loop` (ram, zram, dm-, md, nbd, mtdblock, sr, fd never presented —
only `loop0` at `:176`); the under-1-MiB check removed (the one small
fixture, `:179-184`, is also an extended partition, so the size branch
is never isolated); MBR extended types `0f`/`85` removed (`ee` protective
also unpresented; only `05` and `0c` appear, and the producer emits
lower-case two-hex, a dialect the suite never states); the unread-table
system names reduced to just `data` (`uboot`/`boot`/`root` unpresented);
`cfg.gamesName` ignored (finding 1). Also unpresented: boot-disk whole
disk, unknown boot disk, a table scheme that is neither `gpt`/`mbr`/empty
(probe: `table="dos"` named `data` is a drive — the producer only emits
the three, but the contract is unstated), GPT type empty with the table
read, and case sensitivity of names/types (`Info`, `Games`, lower-case
GUID) against the producers' exact casing.

### 6. Request idempotence and completion guards are sampled once

Probe-verified: `eject` twice before `onUnmountDone` returns two
Unmount actions; `takeOwnership` twice returns two TakeOwnership
actions (the session would chown/remount twice). Eject/take-ownership/
keep-read-only against checking, duplicate, check-failed and ejected
drives are unpresented (only unknown id and mounted-but-no-decision).
Completion callbacks against unknown devices and wrong states
(`onMountDone` on a duplicate/ejected/mounted drive, `onUnmountDone`
twice, `onTakeOwnershipDone` with `ok` but `stillMounted=false`, fsError
precedence) are unpresented. The ext4 fsck exit-code allowance is
unpinned: `okMax` 3→1 stayed green (e2fsck 2/3, "fixed, reboot advised",
never presented; vfat fsck completion is never presented either — the
dirty-FAT test stops at the Fsck action). Removing the `changed_` flag
on check failure stayed green; `takeChanged` is asserted in only two
places, so most publish-worthy transitions could stop publishing
unnoticed.

## Medium

- **Volume-id shape validation is one dialect deep.** FAT: upper-case
  hex presented; lower-case (probe: rejected), malformed length/dash/
  non-hex unpresented — the producer always emits upper-case, unstated
  here. ext4: anything 36 chars and not all zeros is an id (probe:
  36 `z`s accepted; a 36-char string containing `/` would become a mount
  path component). The producer formats a real UUID, so this is a
  contract pin, not a reachable path today. Unknown filesystem types
  with a serial, and `mountOptions`/`fsckNeeded` for unknown types
  (mutation: fsck-needed for everything non-vfat stayed green), are
  unpresented; `mountsForNano("ext2"/"ext3")` likewise (probed as
  `ext4` by design, unstated in the suite).
- **Kept-read-only list dialect.** Round-trip and junk lines presented;
  CRLF (probe: the id is dropped), surrounding spaces, duplicates, the
  64-char cap boundary (cap 64→1000 stayed green), and degenerate ids
  (`--` is accepted, probe) are not. `keptReadOnlyText` writes whatever
  set it is given unvalidated, and `setKeptReadOnly` after a mount is
  already `NeedsDecision` does not apply until the next mount — both
  unpresented (the session sets it before coldplug, unstated here).
- **Mountinfo parser edges.** Optional-field counts and topmost-wins are
  pinned; starting the `-` search at field 0 instead of 6 stayed green,
  extra fields after super-options are ignored unpresented, and escaped
  mount points (`\040`) are never presented even though the header
  promises escapes are kept and `superblockReadOnlyAt` is called with
  the unescaped point. `hasMountOption` trailing/leading commas and
  `ro=1`-style values unpresented. `ownershipOfMount` idmapped+ro
  precedence and empty options unpresented.
- **JSON surface mostly unasserted.** One mounted volume's id/state/
  path/media_rw/dev/boot_disk/label/partition are pinned; `version`
  (1→2 stayed green), `disk`, `fs`, `kind`, `read_only`, `size_bytes`
  (zeroing it stayed green), unsupported/no-id/duplicate/ejected shapes
  (empty id/path, duplicate listing the used drive's path, ejected still
  listing a path) are not. Nano consumes this file; the suite pins a
  subset of one state.
- **Harness conflations.** `stateOf` returns `Unsupported` for a missing
  volume, so `NoFilesystemOrNoSerial`'s unsupported assertion would pass
  if the volume were absent entirely. `checkedExt` returns a sentinel
  Fsck action on mismatch and several callers don't assert on it, so a
  missing Mount action can still lead to a passing `onMountDone`.
  `byId(...)` is dereferenced without a null check in several places.
  No test-count floor: the Makefile totals tests across programs but
  asserts no per-suite count, so deleting a `TEST` stays green in CI.
- **Action fields asserted by existence.** `count`/`find` check kinds;
  Fsck/KillFsck `dev`/`id`, Unmount `id`/`mountPoint` on eject, Mount
  `dev`/`fs`/`id` for FAT, and duplicate-promotion action order
  (unmount-then-fsck on reformat is counted, not ordered) are sampled
  or unasserted.

## Cleared

- Runs in CI, sanitized, with wildcard discovery — a new test file
  cannot be silently unlisted.
- Exactness where it looks: info-stub size boundaries both table states,
  mount-option strings byte-exact (and updated in lockstep at tip),
  clone first/mounted/adopted winners, stale fsck job after removal and
  after adoption, ownership decision/decline/fs-error flows including
  reinsertion and respawn, mountinfo optional fields and topmost mount,
  kept-list round-trip.
- The one mutation control (info-stub cap) went red, as did the
  baseline's exact-string assertions by construction.

## Refactors, in leverage order

1. Pin the GUID constants as literals (and `gamesName`/config defaults),
   so the fixture stops being a self-oracle for the on-disk contract.
2. Present the used-clone-sorts-last shape and pin `byId` (or fix it to
   prefer the mounted/started clone) against the eject/take-ownership
   consumer reads.
3. Clone terminal states: check-failed/mount-failed/ejected used drive
   with a waiter, three-clone promotion order and duplicate error
   refresh; make `seq` decide a test.
4. Transition table for one device: ignored↔drive, raw↔formatted,
   adopted-id mismatch, adopted-then-ignored, read-only/dirty/label
   changes on a known drive, failed-drive re-presentation.
5. Classify branch table: every virtual prefix, min-size isolated, MBR
   `0f`/`85`/`ee`, unread-table system names, casing, unknown scheme.
6. Idempotence/guards: double eject/take-ownership, requests in every
   state, completion callbacks in wrong states, fsck exit codes per
   filesystem (ext4 2/3/4, vfat 1/2), `takeChanged` per transition.
7. Dialect pins: id shapes, kept-list CRLF/cap, mountinfo escapes and
   dash position, full JSON shape per state; a test-count floor.

## Gaps

Standalone closure build, not the full session `make check` (all core/io
objects plus the fake-hardware E2E) and not a device run; producer and
consumer behaviour was read, not executed. Mutations were subject-only
and one-at-a-time. Tip assessed by diff, PR #164 by blob identity.
