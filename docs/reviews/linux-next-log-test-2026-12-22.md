# Adversarial review: `nano/test/host/compat/log_test.cpp`

Date: 2026-12-22 · Review #477 · Review only, no fixes
Reviewed at queue base `373eaef6` (370 lines, blob `72b201dd8`).
The file is byte-identical at current linux-next tip `0d1b6b608`
(empty diff; tip unchanged since #476), so every finding stands
at tip. No existing report or commit for this file on the review
branch and no Review #477 comment on PR #160 (absence-checked;
review head was `409212d33`, clean tree; the two PR #160
comments mentioning `log_test.cpp` are the NanoLaunch_test and
NanoBiosCatalog_test reviews cross-referencing it).

Evidence: full read of the file, the code under test
(`nano/compat/src/log.cpp`, `nano/compat/include/log/log.h`,
`android/log.h`, `utils/Log.h`, the log controls in
`nanocompat/nanocompat.h`), the three `log_ndebug_*.cpp`
translation units, `compat.mk` wiring, `compat_test_util.h`,
and the production callers (`main_linux.cpp` `setLogFile`/
`endProcess`, `HostPlatform.cpp` `setLogFile`; no production
caller of `setLogMinPriority`/`setLogSink`). No probe was run:
relay resources were red (tiny jobs only, no compile class) and
no local extract was built, so mutation claims below are by
reading the assertions, not by executing mutants. That is the
main gap; see Gaps.

Deduped against PR #160: the `display_test.cpp` finding 7
(log sink capturing a stack vector, left dangling by an
`ASSERT_*` early return) is the opposite shape here — this
file's `Captured` fixture clears the sink in `TearDown`
(`:62-66`), which runs on assertion failure too, and that is
credited below, not re-filed. The `compat/properties.cpp`,
host `Makefile`, and `stubs_test.cpp` reviews touch `log.cpp`
only as a linked dependency / stub split; none files the
coverage gaps below. `giveNanoLog` (launch_test) and
`nanoLogOwner` (Session.cpp) are the session-side log channel,
a different mechanism from this compat logger.

## Verdict

This is a strong test of a platform seam doing exactly what a
seam test should: it pins Android's semantics, not the
implementation's accidents — `LOG_NDEBUG` in all three
configurations across separate translation units (`:187-208`,
arguments of compiled-out verbose forms never evaluated),
`_IF` conditions evaluated once with false-form arguments
unevaluated (`:137-148`), SLOG and NDK entry points landing in
the same sink, a 5,000-char message surviving whole past the
1,024-byte stack buffer (`:180-185`), the ring file's two
halves, a planted symlink/FIFO at the ring path being dropped
rather than followed or waited on (`:254-275`), the
ring-file-is-stderr arrangement thimsy-session actually uses,
with rotation moving stderr (`:287-323`), fatal forms
aborting with the condition text (`:325-349`), and
`endProcess` flushing stdio without destroying globals
(`:353-370`). The fixture hygiene is right: sink, file, and
minimum priority are all reset in `TearDown`.

What it does not test is the logger under the conditions
production actually runs it in — many threads, a pre-existing
or oversized ring, a failing log directory — and several
assertion blocks check counts where they mean to check
priorities, so a swapped priority in the SLOG family or a
wrong null-message body would pass green. Nothing here needs
a hostile input; a second logging thread or a long stack
trace is enough.

## Medium-low

1. **Entirely single-threaded, for a logger whose whole state
   is one mutex, a sink invoked outside it, and a `dup2`
   rotation.** `log.cpp` holds `mu` across the file append and
   the stderr write, copies the sink `shared_ptr` under the
   lock, then calls the sink unlocked (`log.cpp:223-231`);
   rotation closes, renames, reopens, and `dup2`s stdout/
   stderr under the same lock (`log.cpp:149-164`). Nano logs
   from its UI, worker, and emulator threads concurrently,
   and children inherit the ring as their stderr. No test
   logs from two threads at once, so none of these is pinned:
   one message's lines staying together in the file/stderr
   (the "one write per message" comment), rotation racing a
   concurrent append or a child's stderr write, a sink that
   itself logs (re-entrancy — safe only because the sink call
   is outside `mu`, a property a refactor could silently
   break), a sink that calls `setLogSink`/`setLogFile`, or
   `setLogFile`/`setLogMinPriority` racing in-flight messages.
   The fork arm is likewise untested in its dangerous form:
   `runChild` (`:92-114`) forks a quiescent single-threaded
   process, but a fork while another thread holds `mu` (Nano
   spawning a child while a worker logs) leaves the child with
   a permanently locked mutex if it logs before `exec`. A
   two-thread hammer test with per-thread sequence numbers
   checked for interleaving/loss across a rotation, plus a
   re-entrant sink case, would pin the contract the header
   implies.

2. **The ring bound the header promises is not the bound the
   tests pin, and two realistic inputs break it untested.**
   `nanocompat.h:80-82` says the two halves together stay
   under `maxBytes`. `RingFileKeepsTwoHalves` (`:236-249`)
   checks each half ≤1,000 for `maxBytes=2000` with ~40-byte
   lines — the friendly case. (a) A single message larger
   than half the ring: `appendToFileLocked` rotates, then
   writes the whole oversized line anyway (`log.cpp:149-166`),
   so one >128 KiB message in production (a long stack trace
   or a dumped config) makes the current half exceed the
   total budget, and the next message rotates it into `.1`,
   keeping it. `LongMessagesAreWhole` proves 5,000 chars
   reach the sink but never sends a long message to the file.
   (b) A pre-existing ring file: on first append the size is
   taken from `fstat` (`log.cpp:137-140`), so a file left by
   a previous run (the host build's `cfg.logFile` persists;
   `/run` does not) is appended to and counted — untested,
   including a pre-existing file already over half, and
   whether old content survives a restart at all.
   (c) The stderr-is-the-ring test itself enshrines the
   overshoot: halves may reach 1,100 for a 2,000 budget
   (`:320-322`, i.e. 2,200 total) because stdio writes are
   only counted at the next log append (`log.cpp:145-148`).
   That may be the right trade-off, but then the header's
   "stay under maxBytes" is wrong and no test states the real
   bound (budget + whatever stdio writes between two log
   lines, which a chatty child makes unbounded). Either cap
   oversized lines in the file (truncation marker) or restate
   the invariant; add the oversized-message and
   pre-existing-file cases either way.

3. **Several blocks assert counts where they mean priorities
   and bodies, so mutations pass.** `SystemLogMacros`
   (`:150-161`) checks only `lines_[0]`'s priority/tag/body;
   `SLOGW`/`SLOGI`/`SLOGD`/`SLOGE` could emit any priority
   (or each other's) and the test stays green — precisely the
   copy-paste error the five near-identical `NANOCOMPAT_SLOG`
   definitions in `log.h:179-202` invite. `NdkCalls`
   (`:163-178`) never checks `lines_[3].msg` (the
   nullptr-tag/nullptr-text `__android_log_buf_write` — the
   one case whose body is the point), nor `lines_[4].msg` /
   `lines_[5].prio`. `LogNdebugAsOnAndroid` checks verbose
   lines 0 and 3 but not 1 (`ALOGV_IF`) or 2 (`SLOGV`).
   `PriorityMacrosUseTheTag` omits `ALOGW`'s body and
   `ALOGI`/`ALOGW`/`ALOGE`'s tags. No test checks any NDK
   return value (`__android_log_print` returning the byte
   count, `_write` returning 1, and what either returns when
   the message is filtered out by `minPriority` — currently
   the count/1 regardless, `log.cpp:238-261`), and no test
   sends `ANDROID_LOG_UNKNOWN`/`DEFAULT`/`SILENT`/`FATAL`
   through `_write`/`_print`, so `priorityLetter`'s
   default-to-`D` and the `S` letter (`log.cpp:71-90`) and
   the question of whether a `SILENT` message is written at
   all (it is: `SILENT > VERBOSE` passes the filter) are
   unpinned. `MinPriorityFilters` (`:210-219`) likewise
   never pins that `__android_log_is_loggable` ignores both
   its tag and its `default_prio` argument (`log.cpp:288-290`)
   — it passes `ANDROID_LOG_INFO` as the default in both
   calls, so an implementation that honoured the default
   would also pass.

## Low

4. **Child-process and scratch plumbing can hang or misdirect
   instead of failing.** `runChild` (`:92-114`) has no
   timeout: a child that deadlocks (finding 1's fork arm, a
   fatal path that stops aborting and blocks on the pipe) or
   simply never exits blocks the parent in `read` until the
   outer `compat.mk` timeout kills the whole binary, losing
   every other result. It also ignores `dup2`/`close`/`read`/
   `waitpid` errors and `EINTR`, and the ring-is-stderr child
   ignores `open` failure (`:293-296`): `fd == -1` makes both
   `dup2`s fail silently and the test then asserts on a file
   the logger created by itself, a confusing partial pass.
   The planted-FIFO case's guard is `alarm(20)` (`:268`),
   which on regression kills the entire test process with
   `SIGALRM` rather than failing that one test — the comment
   says so, but a child-process version (as `runChild`
   already provides) would contain it. Separately, no test
   asserts `ScratchDir` succeeded: on `mkdtemp` failure
   `compat_test_util.h` leaves the path empty and
   `dir / "nano.log"` becomes `/nano.log`, so the ring tests
   would write to the filesystem root (succeeding, and
   polluting it, when run as root) instead of failing —
   `StoreTest` in the same header does assert this; these
   tests don't.

5. **Documented seam behaviours with no test, two of which
   are already shaky.** (a) `log.h:31-32` promises `LOG_TAG`
   "may be defined after the include", but `log.h:50-52`
   defines it to `NULL` at first include, so a later
   `#define LOG_TAG "X"` is a macro redefinition — accepted
   with a warning by GNU compilers, an error under
   `-Werror`, and in any case untested; this file defines
   `LOG_TAG` before including anything (`:20-25`), and no
   test covers the no-`LOG_TAG` empty-tag path either.
   (b) `LOG_FATAL` (as opposed to `LOG_FATAL_IF`) and a
   failing `ALOG_ASSERT` are never exercised live or compiled
   out; the `log_ndebug_*` units only assert true conditions.
   (c) Fatal messages truncate at 1,024 bytes
   (`log.cpp:301-304`) while ordinary messages are whole at
   5,000 — `AlwaysFatalAborts` uses only short messages, so
   the truncation (and `__android_log_assert` with a null
   format/condition, the `"fatal error"` fallback) is
   unpinned. (d) With a sink installed, stderr must get
   nothing (`log.cpp:229`) — untested; every stderr test
   clears the sink first via `runChild`. (e) `setLogFile` to
   an unwritable or missing directory: every message retries
   the open (`log.cpp:133-135`), stderr keeps working, and
   nothing reports the failure — untested, and it is the
   failure mode if `/run/thimsy/log/nano` is not created
   before Nano starts. (f) The planted-link defence is
   tested only at the ring path itself, not at `path + ".1"`
   (a planted directory there makes the rotation `rename`
   fail, after which the current half is truncated in place
   and the older half is silently lost, `log.cpp:151-156`),
   and the symlink victim does not pre-exist, so
   append-through-link to an existing file is distinguished
   only by creation, not by content.

## Checked / cleared

- Fixture hygiene: `TearDown` clears sink, file, and minimum
  priority (`:62-66`), so an `ASSERT_*` failure mid-test
  cannot leave the sink capturing a dead `lines_` — the
  `display_test.cpp` dangling-sink shape does not recur here.
  `SetUp` does not clear a log file left by a previous test,
  but every path that sets one goes through this fixture's
  `TearDown`, and `EndProcessLeavesTheGlobalsAlone` (the one
  non-fixture test) only forks.
- `runChild` clears the inherited sink before running `fn`
  (`:102`), flushes stdio before `fork` (`:95-96`) so
  buffered parent output is not duplicated into the capture,
  and the child `_exit`s (`:104`) rather than running
  destructors/`atexit` — the fatal and `endProcess` captures
  are therefore the child's own output.
- The `_IF` evaluation tests are genuinely discriminating:
  `bump()` in both condition and arguments (`:139-142`)
  distinguishes evaluate-once from evaluate-twice and from
  evaluating a false form's arguments; the three
  `LOG_NDEBUG` units similarly count evaluations, including
  `ALOG_ASSERT`'s condition vanishing when compiled out.
- The planted symlink/FIFO test distinguishes the real
  defences (`O_NOFOLLOW`/`O_NONBLOCK` + unlink-and-retry in
  `openRingFile`): following the link would create the
  victim, opening the FIFO plainly would block, and both are
  caught. The ring-is-stderr test checks the one property
  that matters most (line 099 exactly once across both
  halves, stderr's last write in the current half after
  rotations), even if finding 2(c) disputes its size bound.
- Shared-core/platform-seam shape: this is the seam's own
  test and it correctly pins the Android contract
  (macro names, `LOG_NDEBUG` defaults, priority values,
  fatal-with-condition) rather than Linux specifics; the
  only Linux-shaped assumptions are the ones production
  relies on (ring file, stderr ownership, `fork` children).
  SLOG collapsing into the main sink is asserted as
  behaviour, matching `log.h`'s stated design, not an
  accident. No production caller sets a minimum priority or
  a sink, so those two controls are test/host-only surface —
  which makes finding 3's unpinned filter semantics
  low-stakes today, but they are exactly what a future
  log-level setting would build on.

## Refactors, in leverage order

1. Add a concurrency case: several threads logging numbered
   lines through a small ring (forcing rotations) with
   stderr on the ring, asserting no interleaved/lost/
   duplicated lines; plus a re-entrant sink that logs, and
   `setLogFile` racing appends. This pins the mutex/sink/
   `dup2` contract production depends on.
2. Pin or fix the ring bound: oversized single message,
   pre-existing (including over-half) ring file, and a stated
   bound for stdio overshoot — then correct
   `nanocompat.h`'s "stay under maxBytes" to match.
3. Complete the assertion tables: every SLOG/ALOG priority,
   tag, and body; the nullptr message body; verbose lines
   1-2; NDK return values filtered and unfiltered;
   UNKNOWN/DEFAULT/SILENT/FATAL letters and filtering;
   `is_loggable` ignoring tag and default.
4. Contain child failures: timeout in `runChild`, checked
   `dup2`/`open`, `EINTR`-safe read/wait; move the FIFO case
   into a child instead of `alarm`; assert `ScratchDir`
   success in each ring test.
5. Cover the documented seam edges: `LOG_TAG` after include
   (or fix the comment), no-`LOG_TAG`, `LOG_FATAL` live and
   compiled out, failing `ALOG_ASSERT`, fatal truncation
   and null-format assert, sink suppressing stderr,
   `setLogFile` to a missing directory, planted `path.1`.

## Gaps

No probe or mutant was executed: relay resources were red
(tiny class only) at review time and no local extract was
built, so findings 2-3 are by assertion reading — the
mutations described would pass by inspection of what is
asserted, but were not run. The existing `log_test` binary
was not re-run in either ASan or release flavour, and
`compat.mk`'s timeout/limit wrapper behaviour was read, not
exercised. Whether Nano ever forks while another thread may
be logging (finding 1's fork arm), whether any caller logs
messages near the ring half-size, and whether `-Werror`
applies to the `LOG_TAG` redefinition (finding 5a) are
tree-wide questions this single-file review did not settle.
Android-side parity (real liblog's `SILENT` handling, fatal
truncation, `is_loggable` default semantics) is asserted
from the headers' own claims, not checked against AOSP.
