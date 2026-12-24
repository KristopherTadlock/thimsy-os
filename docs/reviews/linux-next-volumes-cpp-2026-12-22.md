# Adversarial review: `nano/platform/linux/Volumes.cpp`

Reviewed at queue base `373eaef6` (443 lines). Current linux-next tip
`e3bf46149` (verified by `ls-remote` through the relay): the file is
byte-identical there, so every finding stands at tip. Review only — no
fixes.

Deduped against prior PR #160 reports, cited not re-raised: the
present/absent/rawRoot predicate divergence, `writableFolders` ignoring
`read_only`, stale-list-on-missed-serial-bump and read-failure retry
under the mutex (NanoPlatform.h review, finding 9); duplicate-id
first-match vs any-match semantics, unknown `ownership` failing open,
`present("")`/`absent("")`, non-volume-id path traversal in
present/absent, `isSlot` prefix/trailing-slash shapes, the
`defaultStoreFolder` ES-DE symlink, and `drivesSettledIn`'s null-`inUse`
asymmetry (volumes_test review). Evidence: the base file compiled
against stub platform headers plus the real `libthimsy` JSON parser and
probed (parse shapes, `writableFolders` rel escape, FIFO volumes file);
writer/caller shapes read from `VolumePolicy.cpp` (`toJson`),
`NanoEsdeStore.cpp`, `StorePaths.cpp`, `SyncthingPaths.cpp` and
S00base. No device/session run.

**Verdict:** the centre is right — the session's list, not `/storage`'s
folders, is the truth; a drive counts only while listed mounted *and*
its folder really is a mount; serial-gated re-reads with the dirty flag
surviving a bump that lands mid-read; ownership-held drives excluded
from the writable answers; version-1 gate with duplicate keys rejected
by the JSON parser. The weaknesses are identity and absence at the
joins: a mount is identified by path plus "not /storage's device", the
default store is created after its drive check with nothing rechecked,
and several "not yet" states have no give-up.

## Medium-high

1. **Mount identity is path + st_dev inequality; the entry's device is
   never read.** `inUse` (`:190-192`) is state `mounted`, non-empty
   id/path, and `stDevDiffers` (`:71-76`): the path is a directory whose
   `st_dev` differs from `/storage`'s. The writer emits `dev`, `disk`
   and `partition` (`VolumePolicy.cpp:636-638`); the reader's
   `VolumeEntry` has no field for them. The stated purpose is not
   believing a list the session has not rewritten after a card was
   pulled (`Volumes.h`) — but the check proves only that *some*
   filesystem is mounted at that path, not that it is this entry's
   drive. A different drive (or any mount: tmpfs, a bind of another
   partition, the rootfs) appearing at `/storage/<id>` before the list
   is rewritten is believed as the listed drive, with its `kind`,
   `boot_disk` and `ownership` answers attached; `cardRoot`,
   `bootGamesDrive` and `defaultStoreFolder` then hand that path out
   for writing. `path` itself is unconstrained — nothing requires it
   to be `storageDir + "/" + id`, so a stale or corrupt entry naming
   e.g. `/persist` or `/run` passes `inUse` on st_dev alone. The
   session is a trusted writer, but the stale-list window is exactly
   the one this check exists to close, and it closes only the
   nothing-mounted case.

2. **`defaultStoreFolder` creates the store after its drive check,
   with no recheck — the data-partition outcome its contract forbids.**
   `bootGamesDrive()` snapshots and checks `access(W_OK)` (`:211-215`);
   `defaultStoreFolder` then `stat`/`mkdir`s `<drive>/ES-DE`
   (`:424-437`). `/storage/<id>` is a permanent folder on the data
   partition when no drive is mounted (`Volumes.h`), so a card pulled
   between the check and the `mkdir` — first start is exactly when a
   user may still be seating cards — creates `ES-DE` on the data
   partition and returns it as the default store, against the header's
   "only ever under a drive that is in use, so never on the data
   partition (G12)". The same window lets a pre-existing data-partition
   `ES-DE` be adopted. Separately, an existing `ES-DE` directory is
   returned on `stat` alone (`:429`): only the drive root's writability
   was checked, so an `ES-DE` the nano user cannot write (made on a PC
   under another uid on an ext drive) becomes the default store and
   every later save fails there. (The symlink-to-elsewhere shape is
   filed in the volumes_test review.)

3. **`snapshot()` reads the file unbounded, following links, under the
   mutex — a FIFO hangs every Volumes call.** `readText` (`:46-67`)
   opens with no `O_NOFOLLOW`/`O_NONBLOCK`, no size cap and no
   regular-file check, and `snapshot()` holds `mu_` across the read and
   the JSON parse (`:241-259`). Probe-verified: with `volumes.json`
   replaced by a FIFO, `cardRoot()` blocks in `open` indefinitely
   (killed by timeout), and because the mutex is held, every other
   thread's Volumes call blocks behind it — cardRoot is on launch,
   seeding and store paths. A merely huge or slowly-written file is
   allocated whole and parsed under the same lock. `/run/thimsy` is
   root-owned, so planting the FIFO needs a session/init bug; but the
   failure mode converts that bug from "no drives listed" (the
   documented fail-closed answer) into a wedged Nano, and there is no
   bound that would keep a corrupt multi-GB list from being read into
   memory on every retry. (Retry-on-every-call itself is filed.)

4. **"Mounted but not a mount" and "checking" have no give-up, while
   an unknown state settles instantly.** `drivesSettledIn` (`:407-411`)
   and `slotVolumePresent` (`:186-189`) treat a `mounted` entry whose
   folder is not a mount, and any `checking` entry, as "on its way"
   forever. If the session misses the pull uevent, dies after writing
   `checking`, or lists `mounted` with a path that never becomes a
   mount, ROM seeding's readiness (`drivesSettled`) never becomes true
   for the boot and every launch waits on a slot card that is not
   coming — unlike the first-scan wait, which has the 300 s give-up
   (`BootMarks.h`). The vocabulary is also fail-open in the other
   direction: probe-verified, `parseVolumesJson` accepts an entry with
   state `"mounting"` (and even `{}`), and `drivesSettledIn` then
   returns true and `slotVolumePresent` false for it — a future
   checking-like state added within version 1 reads as "settled, no
   card coming", so seeding runs before the card mounts. Known states
   are a closed set in the writer (`VolumePolicy.h:122`); the reader
   validates none of state/kind/ownership against it. (Unknown
   `ownership` failing open is filed; this is the state half.)

5. **`writableFolders` concatenates `rel` unchecked — the excluded
   volume and the drive itself can both be escaped.** `cand = v.path +
   rel` (`:165`) with only a writable-directory check after.
   Probe-verified: `writableFolders("BBBB-0002",
   "/../../elsewhere/ES-DE")` returns the escaped folder. In production
   `rel` is the tail of the persisted ES-DE dir after `/storage/<vol>`
   (`NanoEsdeStore.cpp:195-204`), i.e. property-derived, so a store dir
   of `/storage/AAAA-0001/../../emulated/0/ES-DE` (or a `rel` naming
   the excluded volume itself, `/../AAAA-0001/ES-DE`) makes the
   follow-card logic adopt a folder on the internal storage or on the
   very card that went away, and persist it as the store. A `rel`
   without a leading slash silently names a sibling (`<path>ES-DE`).
   The interface contract is "`/storage/<id><rel>` for each removable
   volume but `vol`" — nothing here keeps the result on a removable
   volume, or off `vol`.

## Medium

- **`settled()` pairs a list with another read's `readOk_`.** It takes
  `snapshot()` and then re-locks to read `readOk_` (`:196-205`). Two
  threads racing a failing and a succeeding re-read can pair the
  empty failure stand-in list with the other thread's `readOk_ ==
  true`, and `drivesSettledIn` on an empty list is true: seeding
  proceeds on a list that was never read. The interface promises "any
  thread" (`NanoPlatform.h`). The reverse pairing only delays, so the
  unsafe direction is the one that exists.
- **One wrong-typed member discards every drive, while missing
  members default silently.** Any entry member of the wrong type fails
  the whole parse (`:331-353`), so a single future field whose type
  changes within version 1 (a numeric `label`, say) empties the list
  and unsettles seeding until the writer is fixed; meanwhile an entry
  missing `id`/`state`/`path` parses with empty defaults and is then
  filtered piecemeal by each predicate (probe-verified `{}` accepted).
  Fail-closed is documented for wrong types; the asymmetry — strict
  about types, silent about absence and vocabulary — is what makes
  writer/reader drift land as either total outage or quiet
  misclassification, never as a named error.
- **`bootGamesDriveIn` identifies the games drive by `boot_disk` and
  lexical path only.** Kind, partition and label are not consulted
  (`:398-405`); if the session ever lists two mounted partitions of
  the boot disk (the writer marks every partition of that disk
  `boot_disk`, `VolumePolicy.cpp:410`, and relies on classification
  to ignore the rest), the default store and Syncthing's folder go to
  whichever path sorts first. The reader cannot tell the games
  partition from any other because it drops the `partition` field the
  writer sends.
- **Lock-held callbacks and I/O.** `firstScanDone` holds `mu_` across
  breadcrumb file I/O, the injected `uptime`/`sessionDeferredDone`
  callbacks and logging (`:222-238`); `snapshot` holds it across read
  and parse (finding 3). An injected callback that re-enters any
  Volumes method deadlocks; production defaults do not, but the
  options struct invites replacement and states no such rule.
- **`requestTakeOwnership`/`requestKeepReadOnly` report enqueue as
  success.** `sendDriveRequest` returns true once the verb is handed
  to the session-request function (`:373-384`); a dropped or refused
  request is indistinguishable from an accepted one at this seam, and
  the id is not checked against the current list (any well-shaped id,
  including a lowercase spelling of an uppercase FAT serial, is sent;
  the session's lookup is by exact id). The session validates
  mounted/pending on its side, so this is honesty of the return value,
  not a safety hole.

## Medium-low / low

- `rawRoot("")` returns `storageDir + "/"` (probe-verified), and
  `rawRoot` of an entry with an empty id returns that entry's path;
  the empty-id family is otherwise filed.
- `cardRoot`'s ordering puts any `sd` drive before a boot-disk USB
  drive (boot is only a within-kind tiebreak, `:125-130`); the comment
  ("the slot's first, then the boot card's") reads as if boot outranks
  other kinds. Behaviour may be intended; the comment does not say so.
- `readText` does not retry `open` on `EINTR` (read does), and ignores
  `close` failure; both only feed the fail-closed path.

## Checked / cleared

Serial/dirty race (a bump during the read leaves `dirty_` set, so the
next call re-reads; the observer captures the flag by `shared_ptr`, so
destruction cannot dangle); version gate and duplicate-key rejection
via the JSON parser; known ownership states excluded from `cardRoot`/
`writableFolders`/`bootGamesDrive`; `access(W_OK)` catching a
read-only remount the list has not caught up with; `/storage` and its
mountpoint folders are root-owned (S00base), so a same-uid game cannot
replace a mountpoint with a symlink to fake `inUse`; the
first-scan latch and give-up themselves (BootMarks.h, reviewed with
the volumes test).

## Refactors, leverage order

1. Bind mount identity to the entry: keep `dev`/`partition` in
   `VolumeEntry`, require `path == storageDir + "/" + id`, and check
   the mount's device (mountinfo or `st_dev` against the block
   device's `st_rdev`) before believing a stale list.
2. Make `defaultStoreFolder` re-verify in-use after `mkdir` (and check
   the folder's own writability), or create through a dirfd opened
   while the drive is verified mounted.
3. Bound and type-check the list read: `O_NOFOLLOW`, regular file,
   size cap, read outside the mutex and swap under it.
4. Give `checking`/mounted-not-mounted the same give-up shape as the
   first scan, and validate state/kind/ownership against the writer's
   closed sets at parse, naming the offending entry.
5. Normalise `rel` in `writableFolders` (must be empty or start with
   `/`, no `..` component) so results stay on the candidate drive.

## Gaps

Probe-compiled from a base extract with stub platform/property/log
headers and the real JSON parser; not the platform.mk harness, no
session/device run, so mount-identity and pull-race windows are
assessed from the code and the writer's contract, not observed on
hardware. Tip assessed by diff (empty). The `settled()` race is by
reading, not reproduced.
