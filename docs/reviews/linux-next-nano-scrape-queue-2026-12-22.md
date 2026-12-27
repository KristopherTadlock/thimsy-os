# Adversarial review: `nano/NanoScrapeQueue.cpp`

Queue base `373eaef6` (575 lines). Byte-identical at linux-next tip
`3f3bc53d`; all findings stand at tip. Review only; no fixes.

Evidence: full read of the file and `NanoScrapeQueue.h`, the callers in
`NanoScrapeWorker.cpp` (claim/read/progress/ledger) and
`NanoMenuScraper.cpp` (add/clear/end-dead-run/results), `NanoJson.h`
accessor semantics, `nano/build/sources.txt` placement (`[core]`, and
again in `[scrape]`), and the Android.bp scrape service target. No test
in the tree links this TU. Probe-verified from a base extract (stub
`cutils/properties.h`/`log/log.h`, ASan/UBSan): `jobKey` equality across
system/platform/art/needMeta/extra-stem changes, directory and zero-byte
files counting as present extra media, uppercase `.PNG` not counting,
`romStamp` unchanged after a same-size replace with preserved mtime, a
directory producing a stamp, and `Result.when` clamping at `INT_MAX`.

Deduped against the `NanoScraper.cpp` and `NanoMenuScraper.cpp` reviews
already on PR #160 (download temp files, `existingArt` empty-file
counting, index lost updates): cited where this file is the other half,
not re-raised.

## Verdict

The protocol shape is right: request files in a private queue directory,
claim by atomic rename, oldest first, a per-run ledger so a game already
in the run is not queued twice, progress and results as separate files a
home can follow, run tokens validated before they name files, and the
built-in developer credentials kept out of everything serialized. The
weaknesses are identity and failure semantics: what makes two jobs "the
same scrape" omits fields that change the scrape, the lock that the whole
protocol rests on can silently not be held while callers proceed anyway,
and the crash states (claimed-but-never-read, unreadable request,
torn ledger) lose games or retain credentials with no recovery path.
Architecturally it is a grab-bag in `[core]` — queue protocol, progress
format, results format, credential loading including the obfuscated dev
secret, extra-media presence, an icon-mark check, a ROM stamp and a
thread cap — with Android property/path assumptions compiled in and
papered over on Linux by the compat property shim and the session's prop
emulation, rather than a seam. Nothing here can be unit-tested without
the real `/data/system/nano_scrape`, which is presumably why nothing is.

## Medium-high

### 1. `jobKey` identity omits system, platform, art destination, needMeta and extra stems

`jobKey` hashes romPath, queryName, engine, account, the box/fan
intersection and the extra *types*. It does not include `sysName`,
`plat.ss`/`plat.tgdb`, `art.box`/`art.fan`/`art.keep`, `needMeta`,
`displayName`, `cacheDir`, or the extras' stems (probe-verified: changing
all of those leaves the key unchanged). The comment in `addRequest`
promises "one game in two systems (one folder) is a job for each", and
within a single request that holds, because dedupe is only against the
ledger. Across two requests in the same run it does not: queue the SNES
system, then add the same folder as Genesis, and every shared romPath is
dropped as already-in-this-run — scraped once, under the first system's
platform ids, into the first system's art destinations. The same applies
to a re-queue after the ES-DE folder moved (new art dest, same key) and
to a `needMeta` re-ask. The worker's `prepare()` reuses the same key for
its `seen` set, so the drop is consistent, just wrong. On top of that the
ledger stores only the `size_t` hash: on a 32-bit build a large library
hits birthday collisions at tens of thousands of games, and a colliding
game is silently never scraped in that run; even on 64-bit there is no
way to tell a collision from a true duplicate, and the account is folded
in as a non-cryptographic `std::hash` of user+password+key.

### 2. The queue lock can fail and the protocol proceeds anyway; acquiring it can block forever

`QueueLock` ignores `mkdir`'s result (and `kQueueDir`'s parent is never
created here, so a missing `/data/system/nano_scrape` makes every lock
fail), does not check that the directory is a directory or tighten an
existing one's mode, follows symlinks for both directory and lock file,
and blocks in `flock(LOCK_EX)` with no timeout — a holder doing the
64 MiB ledger read plus a full queue serialize inside `addRequest` (the
documented usage) stalls the home and the service for as long as that
takes, and a wedged holder wedges both permanently. Worse, failure is
only a log line plus `held() == false`, and most callers never check:
the worker's three `QueueLock` sites ignore it entirely, as do the
menu's cancel/clear paths. The header's contract ("taking the last
request and the final progress happen under QueueLock, as does a home
adding a request, so a request added as the run ends is never lost")
therefore holds only when the lock happened to succeed; when it does
not, add-vs-claim and add-vs-final-progress race exactly as the design
says they must not, with duplicate scrapes or a lost request as the
outcome and nothing surfaced to the user.

### 3. Crash states lose games and keep credentials; nothing reclaims a claimed request

Claiming is rename to `.taken`; only the worker that claimed it unlinks
it, after reading. If the service dies between claim and unlink, the
`.taken` file — which can hold a per-system account password in
plaintext — stays in the queue directory indefinitely: `claimRequest`
skips claimed files, `queuedJobCount` still counts its games in the
progress total (so the run can never reach its total), and no path
re-queues, expires or deletes it except a later run's
`clearOtherRequests`. The same shape on the read side: a request that
fails `readClaimed` is unlinked and an error is shown, but its jobs'
keys stay in the run ledger, so re-adding those games in the same run is
refused as "already in this scrape" even though they were never scraped;
`ledgerForget` exists for failed jobs but is never applied to an
unreadable request. And `claimRequest` itself, when the rename fails for
any reason (I/O error, permission, a racing claim), unlinks the waiting
request and moves on — a transient rename failure deletes games instead
of leaving them for the next attempt.

### 4. `writeFileAtomic` is neither durable nor safe against its own concurrent writers

One fixed `<path>.tmp` name, opened `O_TRUNC` following symlinks, mode
0600 only if it creates the file (a pre-existing tmp keeps its wider
mode), a single `write()` whose short count is treated as failure
rather than resumed, no `fsync` of file or directory before or after the
rename. So a power loss can roll back a request or progress file that
`addRequest`/`writeProgress` reported as written — the ledger append
that follows a request write is likewise unsynced, so the pair can come
back in either order. The fixed tmp name also collides between the
file's own callers: progress is written by the worker's reporter thread,
by the worker main thread, and by a home in `endDeadRun`, not all under
the queue lock; two writers share `progress.tmp`, truncate and interleave
each other's text, and one rename publishes the mixture or fails because
the other already renamed it. The queue directory being 0700 when this
code creates it mitigates the symlink angle only if it created it (see
finding 2); the credential-bearing request file relies on that entirely.

## Medium

### 5. Request-file naming and parsing trust the name too much, and order by boot time

`parseRequestName` accepts any `<anything>-<run>-<anything>.json|.taken`:
the timestamp is never checked to be the 20 digits the format promises,
the run is not checked against `validRunToken`, and `games` is `atoi` of
whatever follows (negative counts, and overflow is UB, feeding
`queuedJobCount`'s `int` sum). Any stray file matching the shape is
counted, claimed, or deleted as a request. Ordering is lexicographic on
a `CLOCK_BOOTTIME` nanosecond stamp, which resets at reboot: requests
left from before a reboot sort *after* newer ones from after it, so
"oldest first" inverts across a restart within a run. Two `addRequest`
calls in the same boot-time tick with the same run and job count produce
the same filename, and the second silently overwrites the first request
while both sets of keys enter the ledger. `newestWaitingRun` compares
runs with `strtoll`, so a waiting `none` run (the worker's fallback
token) is invisible (0 is not > 0), `007` and `7` tie and readdir order
decides, and an over-long digit run saturates rather than being refused.

### 6. `removeRequests` deletes foreign files and trusts an unvalidated keep-token

With `keep=true` it unlinks every non-dotfile in the queue directory
that is not the kept run's — intended to catch a crash-left tmp holding
an account, but it also deletes anything else that ever lands there, and
it leaves dotfiles (the one shape a tmp could plausibly take) forever.
Neither `clearRequests` nor `clearOtherRequests` validates the token:
the menu passes the progress file's `run` string and the
`sys.gammaos.nano.scrape_run` property value straight in, so an empty
`live` value (service running, property not yet set or cleared in a
race) makes `clearOtherRequests("")` delete the live run's waiting
requests and ledger. Deletion races are only excluded by the lock of
finding 2; a file replaced between `readdir` and `unlinkat` is deleted
under its new identity.

### 7. `parseQueue` accepts almost anything and reports success

The run inside the file is never checked against the claimed filename's
run or `validRunToken`; a queue whose jobs are all skipped (non-object
entries, empty `rom`) or whose `jobs` array is empty still returns true,
so the worker runs an empty scrape and reports success. `engine` and
platform ids are arbitrary ints, extra-media `stem`s and `haveDirs` are
arbitrary paths the worker will write under / probe, and non-string
elements in `haveDirs`/`haveNames`/`xwritten` become empty strings via
`asString()`, turning presence checks into probes of `/<subdir>/.png`
and friends. The 64 MiB cap is on the file; the `njson` DOM expansion of
a crafted request is unbounded beyond that, in a service that also holds
the account. `readFile` compounds it: one `read()` against the `fstat`
size, so a file that shrinks or grows between stat and read, or a short
read for any other reason, is "unreadable" — and per finding 3 that
request's games are then un-requeueable for the run. The same
single-read shape gates the ledger and progress reads.

### 8. The ledger is unbounded, append-fragile, and its failure is silent

`ledgerAppend` returns void and `addRequest` reports success whether or
not the keys were recorded; a failed or partial append means the next
add duplicates the scrape, and a torn final line (no newline) both
records a truncated key and corrupts the next append by concatenation.
Parsing is equally forgiving in the wrong direction: any line not
starting with `-` inserts `strtoull` of its prefix (garbage inserts 0),
with no shape check. The file only ever grows within a run, is read
whole (up to 64 MiB) under the queue lock on every `addRequest`, and
past 64 MiB `readFile` fails and dedupe silently turns off entirely —
every re-add duplicates, and the ledger keeps growing. There is no
compaction, cap, or fsync (finding 4).

### 9. Progress format: last-wins duplicates, partial counts, NaN, and a size cliff

`readProgress` accepts duplicate keys (last wins), a `counts` line with
fewer than five numbers (the rest keep defaults, indistinguishable from
real zeroes), negative counts, and `bps` as `nan`/`inf` via `strtod`
(`writeProgress` will happily write `inf`/`nan` back out with `%.0f`).
The `run` value is any string and flows onward as a token (finding 6).
A progress file over 64 KiB — a long status/error string is enough —
fails to read at all, which homes interpret as "no progress", not as an
error. `putLine` flattens newlines but nothing bounds or escapes
anything else; the format has no version marker, so a future field
change is indistinguishable from corruption. `endDeadRun` checks the
service property, then reads, then writes, with the write's result
ignored: a service starting in that window can have its live progress
overwritten with "stopped", and a failed write leaves the dead run
reported as running forever.

### 10. Credentials: property truncation, plaintext per-system passwords, no region/softname validation

`globalCredentials` reads user, password and TGDB key from properties
into a `PROPERTY_VALUE_MAX` buffer: anything over 91 bytes is silently
truncated and authentication fails with no hint why (on Linux the same
cap comes from the compat shim, whatever the session's prop store
allows). `region` and `ssSoftname` are taken as-is into requests.
Per-system credentials are serialized in plaintext into the request file
by design; the exposure window is the file's whole life, which finding 3
shows can be unbounded for a claimed file, and `clearOtherRequests`'s
tmp-file sweep (finding 6) is the only cleanup for the write side. The
dev-credential XOR decode is fine as obfuscation, but it lives in the
queue TU, so every consumer of the queue protocol links the secret and
its decoder whether it scrapes or not.

### 11. `extraMediaPresent` / `isAndroidGamesIcon` / `romStamp` / `scrapeThreadCap` edges

`extraMediaPresent` indexes `kExtraMedia[type]` with no range check
(the parse side validates, the public API does not — a negative or
oversized type is UB). Presence is `access(F_OK)`: a directory named
`game.png` and a zero-byte `game.png` both count as the medium already
being there (probe-verified), so a placeholder blocks that extra
forever, while an uppercase `game.PNG` does not count (probe-verified)
and is re-fetched every run. The `haveDirs` trailing-slash contract is
nowhere stated in the header; without it every probe silently misses.
The check is dirs × names × extensions `access()` calls plus an
open+read for every existing PNG, per job per extra type.
`isAndroidGamesIcon` trusts a fixed offset: it never validates the tEXt
chunk length or CRC, and an icon whose PNG carries any ancillary chunk
before the tEXt is not recognised and counts as scraped media.
`romStamp` is size + mtime-seconds only (probe-verified unchanged after
a same-size replace with preserved timestamps — exactly what extracting
a revised ROM from an archive produces), so a replaced game can keep its
"not found" answer indefinitely; it also happily stamps directories.
`scrapeThreadCap` fails open: unreadable `/proc/meminfo` means maximum
threads on the 1 GB device the cap exists for.

## Medium-low

- `Result.when` round-trips through `getInt`: values past `INT_MAX`
  clamp (probe-verified 3000000000 → 2147483647), a 2038 cliff baked
  into the results format; negative `extrasTried`/`kept`/`plat` are
  accepted as-is.
- `jobCredentials` cannot express "this system has no account": an empty
  per-system field always falls back to the global one, so clearing a
  system's credentials in settings re-arms the global account for it.
- `QueueLock`'s `mFd` is uninitialised until the constructor assigns it
  (fine today, brittle), and the warning logs `strerror(errno)` even
  when the failure was `flock` after a successful open with `errno`
  possibly stale from `mkdir`.
- `serializeQueue` omits empty `query`/credential fields, so "explicitly
  empty" and "absent" are the same on the wire — consistent with the
  fallback above, but it makes the format unable to grow that
  distinction later.
- No version field in the request JSON, progress file or results line:
  home and service are versioned together in one image today, but the
  queue directory and progress survive across an update with a request
  in flight, and a shape change would parse as silent field loss
  (finding 7) rather than a refused request.

## Refactors, leverage order

1. Split the TU by contract — queue protocol, progress/results formats,
   credentials (with the dev secret), media presence — and put paths,
   properties, clock and meminfo behind a small platform seam so the
   protocol can be unit-tested against a temp directory; today nothing
   links it in a test.
2. Make `jobKey` cover everything that changes the scrape (system,
   platform ids, art destinations, needMeta, extra stems) or store the
   identity tuple in the ledger instead of a bare hash.
3. Give the lock a timeout and make `held()` impossible to ignore
   (factory returning an optional, or `addRequest`/`claimRequest`
   taking the lock as a parameter); create and verify the queue
   directory (mode, not a symlink) once.
4. Reclaim or expire `.taken` files on service start, forget ledger keys
   for an unreadable request, and never unlink on a failed claim rename.
5. Unique tmp names per writer plus fsync file and directory in
   `writeFileAtomic`; loop the write.
6. Validate on parse: filename shape and counts, queue run vs claimed
   run, non-empty jobs, engine/platform ranges, string-array element
   types; version the three formats.

## Checked and cleared

Run-token validation before a token names files in `addRequest` and the
ledger; request/progress files created 0600 in a 0700 directory when
this code creates them; claim by rename is atomic and oldest-first
within one boot; dedupe only against earlier requests preserves the
two-systems-one-folder case inside a single request; extra-media types
range-checked on parse; progress values newline-flattened so a game name
cannot forge a field; empty result fields omitted rather than written as
empty strings; developer credentials never serialized into requests,
progress or results; `validRunToken` rejects empty, over-long and
non-digit tokens (other than `none`).

## Gaps

Static review plus the probe above; no device or service run, no
Android property/SELinux behaviour observed, Linux prop-cap behaviour
taken from the compat shim's shape. Whether a second home can actually
write progress concurrently with the reporter, and how often
`CLOCK_BOOTTIME` ticks coarsely enough for a name collision, are by
construction from the call sites, not measured. The worker and menu
callers were read for contract use, not reviewed here.
