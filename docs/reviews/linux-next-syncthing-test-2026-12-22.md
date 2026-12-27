# Adversarial review: `linux/src/thimsy-session/tests/syncthing_test.cpp`

Queue base `373eaef6` (399 lines, review #442). At `linux-next`
tip `128b5ee5c` the target grew +74 (the daemon's own uid/gid,
`newDrive`, drive-restart cases) and the subject
`Syncthing.cpp`/`.h` changed +105/−16 and +38/−20 for the same
work; none of the findings below is touched by that delta
(verified by diff: the new tests use the same rig, constants and
fake), so every finding stands at tip. Review only — no fixes,
no merges.

Deduped against prior PR #160 reviews, in particular
`Syncthing.cpp`'s own (unauthenticated pack, sandbox keeps,
running-on-spawn, leftover identity, stop-is-leader-exit, slave
propagation, environment/limits, backoff soft spots, message
shaping, and "the entire system side has no test at all"),
NanoMenuSyncthing/NanoSyncthing, the session e2e review, the
broken CMake test path and the recurring session-Makefile
missing test-count floor. Those are noted where verified, not
re-filed; the findings below are test-side blind spots with
new mechanisms.

Evidence: full read of the target, `Syncthing.h`/`.cpp`,
`tests/session_sys_fake.h`, the session `Makefile` and
`CMakeLists.txt`, and CI wiring (`host-tests.yml` →
`tests/run.sh cxx` → session `make check`; the Makefile
wildcard `tests/*_test.cpp` picks this file up, ASan/UBSan,
no skips in the file). Built `syncthing_test` alone from a
base extract (extract removed after): **20/20 passed**
sanitized (leak detection itself fatal-errors under this
VM's ptrace, so mutation runs used `detect_leaks=0`).
21 targeted mutations of the subject, each rebuilt and
re-run: **19 survived** (named per finding); two were
killed — `kStopTimeoutMs = 1`, and `folderProblem` dropping
a colon-less reason.

## Verdict

A clean supervision suite: the pure rules are pinned (switch
values, back-off ladder, argv/env shape, message fitting),
and the module tests drive a real `ModuleHost` through
off/on, no-pack, back-off, planned exits, restart key,
SIGKILL escalation, leftover stop, prepare failure, log
trimming and session end. But the rig observes the module
through its own constants, its own fake spawn and any-match
signal checks, so the shared contract with Nano, the failure
branches that only fire on a bad day, and most cadences are
unpinned. 19 of 21 mutations surviving is the summary.

## Findings

### Medium

1. **The Nano-shared contract is used, never pinned**
   (whole file; pure pins at `:116-121`). The rig sets and
   reads `kEnabledKey`/`kRestartKey`/`kStateKey`/`kErrorKey`
   through the constants on both sides, so renaming
   `persist.gammaos.syncthing.enabled` — the key Nano and
   Android's `syncthing.rc` write — **survived 20/20**, as
   did changing `kBinaryInPack`. Only `kPackFile`/`kHome`
   are pinned as literals, with a comment explaining Nano
   shares them; the keys, `kRunDir`, `kPackMount`,
   `kPidFile`, `kLogFile`, `kNice`, `kOomScoreAdj` and
   `kRunAsNano` get no such pin, and the fake's `start()`
   (`:38-43`) rebuilds argv/env itself from
   `"/pack/usr/bin/syncthing"`/`"/home"`, so the real io
   side's binary path, home, credentials, nice/oom, log
   file and `preExec` sandbox are never observed (the
   system-side gap is the subject review's; the fake
   duplicating the spawn is this file's mechanism). The one
   module-level argv check is `spawned[0].argv[1] == "serve"`
   (`:163`). Fix: literal pins for every shared key/path/
   constant, and assert the full spawned argv/env.

2. **Spawn failure and the bad-exit branches are untested**
   (whole file). `svc.failSpawn` is never set, so
   `io_->start()` returning −1 — `kNoStartProblem`, the
   failure count, the retry — has no case: deleting that
   branch's retry **survived**. Likewise exit 127's special
   60 s delay: removing the ternary **survived** (127 is
   only a pure `exitProblem` substring), 126 never occurs
   at module level, and signal death cannot occur at all —
   `FakeServices::finish` only encodes exit codes, so
   `finish(0, 137)` is exit-137, not the `code < 0` path
   the header documents. Fix: `failSpawn` on/off cases,
   module-level 126/127 with the 60 s advance, and a
   signal-status finish in the fake.

3. **Two of the restart key's three branches are dead in
   the suite** (`TheRestartKeyRestartsAndIsReset`
   `:259-285`). Deleting both the while-stopping branch
   (`restartAfterStop_ = wanted_`) and the
   wanted-but-not-running branch (cancel back-off, start
   now — also the recovery path out of the no-pack
   `failed` state) **survived**, as did dropping the
   `value == "1"` check entirely, so a restart key of
   `"0"`/`"2"` restarting the daemon is unpinned, as is a
   stale `restart=1` already in the store at `start()`
   (reset there, never set up) and restart during a
   leftover stop. Fix: restart while stopping, while in
   back-off, while failed-no-pack, with non-`1` values,
   and pre-set at start.

4. **Failure-count resets are unpinned in three places**
   (`AnEndedDaemon…` `:212-237`, `ItsOwnShutdown…`
   `:239-250`, `AFolder…` `:344-355`). Removing
   `failures_ = 0` on a switch toggle **survived**;
   removing it on a planned exit **survived** (the planned
   case starts from zero failures); not counting a
   `prepare` failure **survived** (one failure, then
   success, at the first rung either way). Repeated
   prepare failures, prepare-after-crash counter
   continuity, the ladder past rung two at module level,
   and a run just under `kStableRunMs` are all absent.
   Fix: fail–toggle–fail, fail–planned–fail, and
   prepare-fail-twice sequences asserting `failures()`
   and the exact delay each time.

5. **Leftover and session-end edges** (`ALeftover…`
   `:313-342`, `TheSessionEnding…` `:387-398`). A leftover
   still alive after SIGKILL is never reached: making the
   module poll it forever instead of starting anyway
   **survived**. Switching on or off during the leftover
   wait, `clearPid` after a leftover and at a clean
   `start()` (deleting the latter **survived** — the fake's
   `pidFile` starts at 0, so a stale pid file is never
   modelled), and `stop()` in any state but running are
   untested: deleting all four timer cancels from `stop()`
   **survived**, because nothing advances time after it.
   Fix: alive-through-second-deadline, toggle-during-
   leftover, stale `pidFile` at start, and stop during
   back-off/stopping/leftover with a post-stop advance.

6. **Cadences are symbolic, so they can drift**
   (`:246`, `:326`, `:334`, `:377-384`). Tests advance by
   `kQuickRestartMs`, `kLeftoverPollMs`, `kStableRunMs`
   and `kLogCheckMs` themselves: setting the first three
   to 1 ms together **survived**, `kLogCheckMs = 1`
   **survived**, and rescheduling the log timer at 1 ms
   **survived** (the fake's `tick()` runs each due timer
   once per `advance()`, however far past due — a
   600,000× log-check wakeup rate passes). Only
   `kStopTimeoutMs = 1` was killed, incidentally by the
   leftover-kill case. The back-off ladder is pinned
   numerically (`:99-107`); the other five constants
   deserve the same. Fix: literal pins, plus
   `nextDeadline()` equality after each tick.

### Medium-low / low

7. **The fake cannot see ordering or extra work**
   (`FakeSyncthingIo` `:27-62`, `signalled` `:73-78`).
   No call counters for `packPresent`/`prepare`, so
   calling `prepare` before the pack check **survived**,
   and "nothing is mounted, read or started while off"
   (header) is asserted only for spawns and timers — a
   pack check or home-making while off or pack-less is
   invisible; the both-bad case (no pack *and* prepare
   fails: `failed` vs `starting`) is never set up.
   `signalled()` is any-match with no count or order, so
   signalling SIGTERM twice **survived**; extra signals
   to wrong pids would too. `alive()` answers only for
   the leftover pid, and `leftover()` conflates dead with
   absent. Fix: call counters/order log in the fake,
   exact signal-sequence assertions.

8. **Stale-callback and publish safety nets unpinned.**
   Deleting the `pid != pid_` guard in `daemonEnded`
   **survived** — the fake erases each exit callback on
   `finish`, so a duplicate or previous-daemon exit
   cannot be delivered. Deleting `publish`'s `fitProblem`
   cut **survived** (every message is pre-fitted; the
   safety net for a future long message is untested, and
   the real store would refuse it whole). A stale
   `state` key at start (only stale `error` is set up,
   `:145`), `folderProblem` with an empty or
   trailing-`": "` reason, and `exitProblem` for codes
   other than the sampled five are likewise absent (the
   last-`": "` and UTF-8 cuts are the subject review's).
   Fix: a re-deliverable exit in the fake, a long-message
   publish case via `prepareError`, stale-state setup.

9. **Rig soft spots.** Several tests read `svc.pids[0]`
   with no size assert first (`:261`, `:289`, `:392`), so
   a spawn regression is UB/a crash, not a named failure.
   `startModule()` leaves `mod`/`io` dangling if called
   twice, and the two leftover tests hand-build the rig
   instead of parameterising `startModule`. No count
   floor exists for this suite (recurring theme, noted
   not re-filed): deleting a TEST, or the file, shrinks
   CI green via the Makefile wildcard; the CMake path
   globs the same way and remains the already-filed
   broken path, untouched at tip.

## Cleared

- Pure rules: switch values including `On`/`enabled`/`2`
  as off, the full back-off ladder including rung 50,
  exact argv/env, planned-exit codes, message fitting at
  91/92 bytes with the ellipsis shape, the real folder
  error reaching Nano whole, pack/home literals.
- Module: off starts nothing and sets no timer (stale
  error cleared), on-at-start, switch stop with pid-file
  record/clear and no restart, no-pack `failed` with no
  retry until the switch moves, back-off rungs one and
  two at exact boundaries, stable-run reset at exactly
  `kStableRunMs`, planned 0/3 quick restart, off during
  back-off, restart key reset with the module's own `0`
  ignored, SIGKILL after the stop timeout, on-again-while-
  stopping, leftover stopped before start, leftover
  SIGKILL, prepare retry, log trims while running only,
  session end SIGTERMs and keeps the pid file.
- Wiring: Makefile wildcard + ASan/UBSan in CI via
  `tests/run.sh cxx`; no skips in the file; the two
  killed mutations above. The broken CMake test path and
  missing count floor are already filed elsewhere and
  verified still true at tip, not re-filed.

## Gaps

- No device, real Syncthing daemon, pack mount, namespace
  or Nano run; Nano's side of the keys is represented only
  by the header's documented names, which is finding 1.
- Mutations were 21 hand-picked ones, not a mutation-tool
  sweep; leak detection could not run in this VM (above),
  and the tip delta was verified by diff, not by building
  the tip version of the suite.
- Whether `prepare`-while-off or a stale pid file can
  actually occur on device depends on Session/S00base
  behaviour read, not executed, here.
