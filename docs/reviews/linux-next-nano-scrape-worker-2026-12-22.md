# Adversarial review: `nano/NanoScrapeWorker.cpp`

Queue base `373eaef6` (528 lines). The file is
byte-identical at current `linux-next` tip
`3f3bc53d`, so every finding stands at tip.
Review only; no fixes.

Evidence: the file, `NanoScrapeQueue.h`,
`NanoScraper.h` and `NanoScrapePlan.h` read in
full at base; the home side in
`NanoMenuScraper.cpp` (`scraperStartBackground`,
`scraperBgPoll`, `scraperApplyResults`) and
`addRequest`/`screenScraperMaxThreads` read for
contract use; the `[scrape]` partition in
`nano/build/sources.txt` checked. The TU
syntax-checks clean (`-Wall -Wextra`) against
stub cutils/log headers. No test in the tree
links this TU (`NanoScrapePlan_test.cpp` covers
the plan header only). Deduped against the
NanoScrapeQueue review (`jobKey` identity, lock
failure, claimed-request crash states, ledger
and progress-format weaknesses, credential
truncation), the NanoScraper review (matching,
transport, temp files, extra-media caps) and
the NanoMenuScraper review (journal offset,
index merge); the Linux wakelock write failing
by design is decision W37-screen-3, not
re-filed.

Verdict: the orchestration shape is right — one
small service process, requests claimed and the
run ended under the queue lock, cancel re-read
under the lock at the boundary, the reporter
joined before the final progress is written,
jobs grouped by account with the account's own
thread limit, covers published before the extra
media follow, failures forgotten from the ledger
so a re-queue retries them, and a timed wakelock
that lapses if the service dies. The weaknesses
are failure honesty at the edges: the results
file is truncated before the run is known to
exist and its write failures are then ignored
while the scrape burns quota unrecorded, there
is no exception boundary anywhere in a process
whose whole job is allocation-heavy parsing and
downloading, and several pieces of run state
(slots, totals, the error string) are stale or
sticky in ways the progress line then reports
as fact.

## Medium-high

1. **The results file is truncated before the
   first request is claimed, and results/progress
   write failures are ignored while the scrape
   proceeds unrecorded.** `main` opens
   `kResultsPath` with `O_TRUNC` and writes the
   running progress under the lock (:441-450),
   and only then claims a request. A start that
   finds no queue — a stale `scrape_run` token, a
   request the home cleared, a manual restart —
   has already destroyed the previous run's
   results that a home may not have applied yet,
   overwrites its final progress with
   "could not be started", unlocks the wakelock
   and returns 1. Claiming first, still under
   the same lock, would lose nothing. Worse, if
   the open itself fails (`resultsFd < 0`, logged
   once at :444) the run continues anyway:
   every `append` fails, `finish` still counts
   hits, art is downloaded and quota spent, and
   no home ever learns the results, so the next
   scrape redoes the library. A mid-run append
   failure (full `/data`) is the same shape:
   logged, the torn line terminated, the result
   dropped, the count kept, no latch, no
   `p.error`, exit 0. `writeProgress`'s return
   is likewise ignored at every call site,
   including the final one, so a run can end
   with progress still saying `running` and only
   the home's dead-service check to notice. The
   `errno` in `append`'s log is also stale when
   `resultsFd < 0` or the write was short.

2. **There is no exception boundary in the
   process.** No `try`/`catch` in `main`, `go`,
   `pool` or `reporter`. `prepare` copies every
   job and credential, `identify` allocates
   outcomes and extra-media lists for the whole
   request before pass 2 runs, and the pool
   spawns threads per group: a `bad_alloc` on a
   large library (the 1 GB devices the thread
   cap exists for) or a failed thread creation
   propagates out of a pool slot or `main` and
   terminates the service. In `pool` (:184-188)
   a throwing `helpers.emplace_back` additionally
   destroys joinable `std::thread`s, which is
   `std::terminate` even if a caller caught it;
   the reporter thread's creation (:463) is the
   same shape. The claimed request has already
   been unlinked by then, so its games are gone
   with no result lines, progress stays
   `running = true` for the home's dead-run path
   to clean up, and the wakelock lapses on its
   60 s timeout rather than being released.
   Nothing here is exotic: the queue review
   already filed that a claimed request is never
   reclaimed, and this is the in-process way to
   reach that state without a kill.

3. **Duplicate destinations within one request
   run concurrently.** `prepare` dedupes only
   against earlier requests (:115-123, by
   design, so one folder in two systems is
   looked up for both), and `addRequest` likewise
   checks only the ledger as it stood before the
   request, so exact duplicate jobs in one
   request — and same-ROM jobs whose art falls
   back to the shared cache file
   (`cacheDir/cacheKey(romPath)`) or whose extra
   stems coincide — are both kept. Jobs sharing
   an account then run on up to four pool threads
   with only the response scratch name made
   unique (`tmpTag` is the job index, :310): the
   destination cover/fan file and any duplicated
   extra stem are written by two threads at once,
   each result line reporting its own outcome
   for the same path. The two-systems case is
   safe only where the ES-DE destinations really
   differ per system; the cache fallback and
   exact duplicates are not separated by
   anything.

## Medium

4. **The account thread limit is fetched over
   the network per group per request, including
   when no lookup will happen.** For every
   ScreenScraper group, `go` calls
   `screenScraperMaxThreads` (:392-394), which
   is a live `ssuserInfos` request (30 s bound,
   no cache — the `cacheDir` parameter is
   unused in the callee) before pass 1 has
   decided whether any job in the group needs a
   lookup at all; a group whose games all have
   their art and metadata still pays the request
   and the delay. Groups are split by a key
   (:375-376) that includes fields irrelevant to
   the limit (`tgdbKey`, `ssDevId`) and omits
   `ssDevPw`/`ssSoftname`/`region`, so one
   account can be split into several groups each
   re-asking its limit, while the key's
   `\x1f`-joined fields can in principle alias
   two different accounts into one group whose
   limit is read from the first. The group key
   also copies every password into a vector that
   lives for the whole `go()`.

5. **Download slots are never cleared, so
   progress reports phantom downloads.** `slots`
   is sized by the widest pool the run has used
   and entries are only overwritten by a later
   callback on the same slot index. A four-thread
   pass 1 followed by a one-thread pass 2, a
   later group, or the next request leaves
   `slots[1..3]` holding their last `what`/`bps`;
   every subsequent reporter callback sums them
   in (:168-175), so `p.what` never clears and
   `p.bps` includes speeds from downloads that
   finished groups ago. A callback with an empty
   `what` and positive `bps` likewise contributes
   speed while counting as not busy. Only the
   final progress write zeroes the fields.

6. **Progress accounting is transiently wrong
   and the error state is sticky.** While a
   claimed next request is being parsed outside
   the lock, the reporter still counts the old
   `q.jobs` in `before + q.jobs.size()` and the
   claimed file in `queuedJobCount` (which
   counts claimed files), so `total` double-counts
   the incoming request until the swap under `m`
   (:502-508); `prepare`'s filtering then drops
   it again. `p.error` set by an unreadable
   request (:456, :497) is never cleared by a
   later request that reads and scrapes fine, so
   a successful run ends reporting the earlier
   error, and `main` returns 0 however the run
   went — all games failed, results unwritable,
   error set — leaving the exit code meaningful
   only for the no-queue start. Cancelled jobs
   that never ran, and in-flight jobs a cancel
   cut short, increment `done` without landing
   in hits/fail/skip, so the summary counts do
   not sum to `done` on exactly the runs a user
   is watching.

7. **Some failure shapes write no result at all,
   so what was learned is lost.** When a cover
   was published and every offered extra then
   fails to download, `finish` counts a failure
   and forgets the ledger key but appends no
   second result (:262-272: only `anyExtra ||
   unusable` writes), so the home never records
   the attempt. When the lookup matched but art
   and extras all failed, the final branch
   appends only a not-found/kept-art line
   (:292-308), so the extras' tried/missing/
   unusable state computed in `identify` is
   discarded and the next scrape asks the
   service again from nothing. Conversely a
   matched job whose wanted cover failed but
   whose fan art was already there is recomputed
   `ok` (:316) and counted a hit, with the
   missing cover left for a future run to notice
   from the index rather than from this run's
   accounting.

8. **Wakelock re-arming depends entirely on the
   reporter thread, which starts late.** The
   lock is armed once at startup (:436) with a
   60 s timeout, but the reporter that re-arms
   it every 15 s is only spawned after the first
   request is claimed, parsed and prepared
   (:463); a large first request on slow storage
   — parse, credential reads, the
   `queuedJobCount` scan in `updateTotal` — can
   outlast the timeout and let the device
   suspend mid-startup, the window the lock
   exists for. `stayAwake` also runs under `m`
   in the reporter (:142), so sysfs I/O there
   blocks every `finish`/`append`/status update,
   and `updateTotal`'s directory scan runs under
   the same lock four times a second.
   `sleepAllowed` unlocks by name
   unconditionally, including on the no-queue
   error path where this process may never have
   armed it, and `writeWakeNode`'s one shared
   `warned` latch means a failed arm suppresses
   the failed-release log (and vice versa), with
   `errno` stale on a short write.

9. **Pass 1 identifies the whole request before
   any extra media downloads, and retains it
   all.** Every job's outcome, metadata strings
   and offered-extra URLs stay in `work` until
   its pass-2 downloads finish (:197-205, freed
   per job only in `finish`), on top of the full
   job/credential/key vectors — on the ~1 GB
   devices this service is sized to run beside a
   game, a library-sized request holds all of it
   at once, which is also what makes finding 2
   reachable. It also means a cancel during
   pass 2 has already spent the lookup quota for
   every game in the group, and jobs with
   `downloads > 0` that a cancel strands never
   reach `finish`: no done count, no failure
   record, and for unpublished jobs no result,
   even though their lookup completed.

## Medium-low

10. `mkdir(q.cacheDir, 0700)` in `prepare`
    (:126) is unchecked and creates no parents:
    a cache dir whose parent is missing, or a
    planted symlink at the path, is discovered
    only as per-game download failures. The
    request's `cacheDir` itself is trusted as
    parsed (queue review, deduped); the worker
    adds no existence or volume-root check
    before writing covers into it.

11. Duplicate extra-media types within one job
    (the parser bounds the type but not
    duplicates) are counted twice in `downloads`,
    fetched concurrently to the same stem in
    pass 2, and collapse into one `tried` bit.
    `setStatus` from pool threads is
    last-writer-wins with no relation to which
    game is actually downloading, so the progress
    status routinely names a finished game.
    `append` never fsyncs, so a power loss can
    drop result lines for art already saved
    (the progress file's durability is the queue
    review's finding; the results journal is
    this file's).

12. The orchestration — grouping, pool, finish
    classification, reporter, claim/end — has no
    test at any level; only the pure plan header
    is unit-tested. The classification table in
    `finish` (:244-326) is exactly the kind of
    state machine the plan header was extracted
    to make testable, but it stayed in the
    worker, coupled to `m`, the results fd and
    the ledger.

## Cleared

- The claim/end protocol is honoured as
  documented: taking the last request, clearing
  on cancel and writing the final progress all
  happen under `QueueLock`, the cancel is
  re-read under the lock rather than trusting
  the reporter's last poll (:424-431, :478),
  and the reporter is joined before the final
  progress and results close, so no late
  reporter write can resurrect `running`.
- Per-account concurrency respects the
  account's stated limit capped by the device
  cap, TheGamesDB and unreadable limits get one
  thread, and a `threads <= 0` answer still
  runs serially on the calling thread rather
  than dropping the group.
- Covers are published as soon as they are
  saved instead of waiting for manuals/videos,
  extra media are fetched lightest-kind first,
  and a failed job is forgotten from both the
  in-run `seen` set and the ledger so a
  re-queue in the same run retries it.
- Not-found is remembered only when the service
  actually answered (`rememberNotFound` with
  network-fail and cancel excluded), kept art
  joins a failure result only when nothing was
  left to fetch (`keptArtAfterFailure`), and the
  run token is validated before it names files.
- The wakelock is timeout-armed so a killed
  service cannot hold the device awake, and
  re-arming is driven from the reporter rather
  than the download threads.

## Gaps

Static review plus a syntax-only compile
against stub headers; no service, device,
ScreenScraper/TheGamesDB or init run, so
thread-limit answers, cancel timing against
real transfers, and suspend behaviour are
assessed from the code and the home-side
contract, not observed. Whether exact duplicate
jobs or cache-fallback same-ROM jobs occur in
home-built requests is assessed from
`addRequest`/`prepare` shapes, not from a
captured queue. The Linux session's spawn and
doze handling of this binary were read only
where the home contract touches them.
Extract cleaned up.
