# Adversarial review: `libthimsy/src/config.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (673 lines). At current linux-next
`fe5b0e7a` the only change is the run/ro value-file read cap
(`kMaxKeyFileBytes`, 64 KiB) — the uncapped read already filed in the
subsystem report, now fixed at tip and not re-filed (but see finding 3
for what the cap interacts with). Everything else below stands at tip.

Deduped against: the subsystem report's HIGH on this file (runtime/ro
writes race cache vs file, observers out of order, ro write-once
check-then-write, `config.cpp:515-550`), its MEDIUM on persist parse
dropping unknown data on rewrite / seeded defaults indistinguishable
from user choices, and the `config_test.cpp` review (suite false
confidence; its probe-verified parser dialects are cited, not
re-filed). The races are not re-derived here.

Evidence: full read of `config.cpp` and `include/thimsy/config.h` at
base, `atomic_file.h` contract, base→tip diff. Probe programs built
from a base extract (config/atomic_file/watch) under ASan/UBSan
exercised hand-edited persist files, no-op writes, empty defaults
against a FIFO persist file, oversize/symlink replacement of the
persist file, and planted directory names. No device run.

## Verdict

The careful parts are real: persist read-modify-write under flock
with atomic durable replace, no-follow/capped reads of nano-writable
names, lock file opened without following links and created O_EXCL,
secret-key modes, observers that cannot veto. The weaknesses are
reconciliation-shaped: a failed persist re-read serves the stale
cache forever (against the header's own contract), the persist
parser accepts values the writer refuses, no-op writes still rewrite
the file, and several identity checks are by name/stamp rather than
by the object actually used.

## Medium

### 1. A persist file that becomes unreadable serves stale values forever

`refreshPersistLocked` (`config.cpp:237-246`): when the stamp
changes but `readRegularFile` fails (oversize, link, FIFO), it
returns without updating `persistStamp` or the cache — "next time".
But there is no next time that helps: every later `get()` retries
the same failing read and serves the same stale cache. Probe-verified:
open with `persist.x=old`, replace the file with a >1 MiB file
carrying `persist.x=new`, and `get()` returns `old` indefinitely;
same after replacing it with a symlink. The header promises the
opposite: a bigger file "reads like a link or a FIFO at its name:
get() gives the defaults". That is true only for a store opened
after the bad file appears; a long-lived store (the session) keeps
the last good values with no signal, and serials never bump, so
`waitChange` waiters also never learn. The write path does fail
closed (`updatePersist` returns IoError), so the store can be in
the state "reads serve stale, writes refuse" until the file is
fixed or the process restarts. Watching mode has the same shape
(the watch event calls the same refresh).

Sibling: the stamp is (dev, ino, size, mtime) — an in-place edit
that preserves size and restores mtime (the file is nano's; its
owner can `utimensat`) is invisible to a non-watching store forever.
Identity by stamp, not content.

### 2. The persist parser accepts what the writer refuses

`parsePersist` (`config.cpp:58-76`) validates keys but not values.
Probe-verified at base: a 200-byte value is read and served
(`trySet` of the same value back returns ValueTooLong — the store
holds a value it cannot write); a value containing a NUL byte is
served with the NUL embedded, though `trySet` rejects NUL as
InvalidValue; a duplicate key whose later line is empty
(`persist.dup=first` then `persist.dup=`) reads `first`, because
empty values are skipped rather than erasing — so the "empty is
unset" rule does not hold in the file dialect, and a hand edit
meant to clear a key silently keeps it (until the next write
rewrites the file from the map, resurrecting it as the stored
value). CRLF values keep their `\r` (already noted in the test
review). None of this is reachable through `trySet`; all of it is
reachable through the hand-edited file the format explicitly
tolerates, and through any other writer of the file. A value over
91 bytes also breaks the header's size reasoning for the 1 MiB cap
("thousands of keys at kMaxValueLength") only mildly, but the
NUL/empty-duplicate cases change semantics, not just size.

### 3. ro.* values are unbounded on write; at tip the read cap makes a big ro value overwriteable

`trySet` exempts ro.* from `kMaxValueLength` entirely
(`config.cpp:517`), and the set-once check is "current value
non-empty" via `readValueFile`. At base the read was uncapped
(filed, fixed at tip with the 64 KiB `kMaxKeyFileBytes`). At tip
the two compose badly: an ro value over 64 KiB is written
successfully, then reads as empty in every fresh process, so the
set-once check passes again and a second `trySet` overwrites it —
write-once holds only for values the reader can see. Probe at base
confirmed the write side (70,000-byte ro value stored and read
back; second set refused); the tip cap changes the read side, by
construction. Either ro needs its own write bound at or under the
read cap, or the set-once check needs to test existence, not
readability. Same conflation in miniature at base: a planted
directory at `ro/<key>` reads empty and the set fails IoError
rather than ReadOnly (probe-verified), and removing a runtime key
whose name is a directory returns IoError while `get` reports it
unset — error and absence are one value throughout `readValueFile`.

### 4. No-op persist writes rewrite the file; empty defaults can fail

`writePersist`'s edit always returns true (`config.cpp:330-342`):
removing an absent key, or setting the value already stored,
rewrites the whole persist file (probe-verified: removing an
absent key creates the file where none existed). Every such call
is a durable fsync'd replace on storage, churns the stamp (other
processes re-read), and — combined with the filed
parse-drops-unknown behaviour — a no-op removal is enough to
delete hand-edited comments/unknown lines from the file. The
defaults path has the mirror problem: `trySetDefaults({})`, or
defaults all already present, still opens the lock, removes stale
temps, and reads the file first, so it returns IoError when the
persist name is a FIFO/link/oversize even though nothing was to be
stored (probe-verified with a FIFO: open succeeds, empty defaults
return IoError). A boot-time defaults seed can thus fail — and
presumably log/branch as a failure — over a file it did not need
to touch. `removeStaleTemps` also runs before the edit decision,
so even a declined write deletes temp files; safe under the flock
by contract, but it means "nothing written" in the header is not
"nothing changed".

### 5. The persist lock's identity is its name; replacing it splits the lock

`openLock` (`config.cpp:285-296`) opens `persist.lock` by path on
every update and flocks that fd. If the lock file is unlinked and
recreated between two writers' opens, each flocks a different
inode and the read-modify-write is no longer mutually exclusive —
both read, both write, last rename wins, one update lost. On a
device S00base makes the lock root-owned in a sticky root:nano
1770 folder, so nano cannot unlink it; but when the lock is absent
the first writer creates it (0600, its own uid) — if that first
writer is nano (before S00base's boot creation, or on any root
where S00base did not run), nano owns the lock, can unlink/replace
it in the sticky folder, and root's next open locks the new inode
while a nano writer still holds the old one. Nothing checks that
the fd opened is still the file at the path (no fstat-vs-stat
inode comparison after flock, the standard guard), and nothing
verifies the lock file is a regular file at all — a directory at
the name fails every persist write with IoError (fail-closed, but
permanent until boot cleanup), and the 4-try EEXIST loop gives up
under churn. The flock itself blocks with no timeout: a holder
that is stopped (SIGSTOP, hung FUSE/NFS-backed config dir) hangs
every persist writer behind it, including on the session thread.

## Medium-low

- **`open()` creates directories with modes that can lock the other
  user out.** `makeDirs(persistDir, 0700)` / `makeDirs(roDir, 0755)`
  (`config.cpp:441-448`): whichever uid opens first on a fresh root
  decides ownership; a root-first open leaves a 0700 root persist
  dir nano cannot traverse, a nano-first open leaves ro/ nano-owned
  (nano can then plant/remove `.sealed` and ro key files — the
  seal's authority is the directory's owner, and `sealed()` is
  `access(F_OK)` on any object at that name). On a device S00base
  pre-creates these, so this is the tools/tests/first-boot-ordering
  shape; nothing in `open` repairs or even checks existing dir
  owner/mode. Same for the persist file itself: `keepOwner`
  preserves a wrong owner forever.
- **`list()` and open rescan read everything, every time.**
  Non-watching `list()` does a full `rescanLocked`: both directory
  scans read every validly-named regular file (per-file capped at
  tip, count uncapped). The run dir is group-nano writable; a few
  thousand planted key files make every `list()` — and every
  watcher-overflow rescan — read them all into cache, and the
  cache/serials maps then retain every key ever seen (serials are
  never pruned, observers' patterns aside). A polling caller of
  `list()` pays this per call; there is no stamp shortcut for the
  run dir as there is for persist.
- **Watcher start/stop edges.** A second `startWatching` returns
  true and discards the passed watcher even if the first watcher
  has died (its `wait` failing loops at 50 ms forever, cache
  silently frozen, `watching()` still true, and `get` therefore
  never falls back to read-through). `startWatching` publishes the
  rescan changes while holding `watchCtlMu`, so an observer that
  calls `startWatching`/`stopWatching` from that publish deadlocks
  (the header only forbids `stopWatching`); destroying the store
  from an observer on the watcher thread joins itself. Observer
  ids are a bare `int` counter; patterns are not validated
  (`sys*` is a prefix matching `sysx.…`, by construction).
- **`waitChange` polling shape.** Without the watcher it polls
  `serial()` every 20 ms, and each poll of a persist key stats the
  file; a negative timeout waits forever with no way to interrupt
  except a change. Serials are `uint32_t` and wrap silently — a
  waiter holding an old serial across 2^32 changes of one key
  compares equal; noted for completeness, not reachable in
  practice.
- **Classification is prefix-only** (bare `persist` is a runtime
  key creating `<runDir>/persist`, bare `ro` collides with the
  `ro/` directory and returns IoError, case variants are runtime
  keys) — probe-verified in the test review; the subject-side
  consequence is that a mistyped key lands in a different store
  with no error, including `Persist.x` becoming a tmpfs key that
  vanishes at boot instead of persisting.

## Cleared / done well

Persist flock + atomic durable replace with keepOwner; no-follow
capped reads of persist and (at tip) value files; lock creation
O_EXCL without following links; secret-key file modes and
redaction; value/key validation on the write path; observers
called after store, lock released, exceptions swallowed;
read-through get for short-lived processes; seal persisted across
processes. The filed HIGH races are the main known debt and are
not re-filed here.

## Gaps in this review

Probes ran from a base extract on this VM as one user; cross-user
behaviour (root vs nano ownership, sticky-folder lock replacement,
protected_regular) is by construction from the code and S00base's
documented setup, not exercised. The tip read-cap interaction
(finding 3) is by construction from the base→tip diff, not probed
at tip. No device run; watcher/inotify behaviour read through
`watch.h`'s contract, not re-reviewed. Callers (thimsy-prop,
session modules) were not audited for how they handle the stale
read / IoError states.
