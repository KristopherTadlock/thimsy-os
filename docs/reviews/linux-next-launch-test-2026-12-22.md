# Adversarial review: `linux/src/thimsy-session/tests/launch_test.cpp`

Queue base `373eaef6` (1,954 lines, 51 tests). Current `linux-next`
`54a8247f` grows the file +96 lines (2,050): `close_grace_ms` spec
tests, a power-off grace test, and two Keep Running grace tests (the
then-drop/replace/power waits follow the closing launch's grace,
including a not-yet-dropped assertion at the old wait). That partially
closes finding 9 for those waits and fixes none of the findings below.
PR #164 (`af0ddc04`, DraStic-wrapper removal) is byte-identical to base
for this file. Review only; no fixes.

Dedupe: the `Launch.cpp` review earlier today
(`docs/reviews/linux-next-launch-cpp-2026-12-22.md`) filed the
production findings; below cites them as prior MH/M/L and assesses
only whether this suite would catch them or their regressions. The
e2e review's session-level gaps are likewise not re-raised.

Run evidence: none. A fetch of the repo in this session tripped an
execution-risk check, so the file was read as plain text (GitHub
connector at base/current/PR #164 refs) and no repo code was compiled
or run. Mutation escapes below are by reading, not demonstrated.
Wiring was checked textually (finding 10).

## Architecture verdict

A strong state-machine suite on the happy paths it chose: direct vs
stage launch, next-in-same-launch, Quick Resume's core matrix, and
Keep Running park/resume/replace/switch/evict are all driven through
`ModuleHost` over a real socketpair with a real `ConfigStore`, exact
stage argv, exact refusal strings, and genuine ordering oracles
(`qrPreparedAtEnd`). Its false confidence concentrates in the fakes:
the child setup that confines a game never executes, no failure can
be injected anywhere, the fake cgroup has no process effect, and the
fixture hand-supplies events (Nano held, stage answers, deaths) that
production was supposed to earn. Almost every prior `Launch.cpp`
finding would pass this suite green today.

## Medium-high

### 1. Fake spawn + `fakeHw` invert the security-critical child setup; it is never executed

`FakeServices::spawn` (`:221-232`) forks a `pause()` child and records
the `SpawnSpec`; it never runs `preExec` and ignores
argv/env/logFile/logMustExist/newSession/nice/oom/ioprio. `launchJail`
(`:265-271`) is counted (`jailCalls==1/2`, `:869`, `:939`), never
applied, and its mask/dirs are never asserted; `preExec` is asserted
only non-null (`:849`). Because `fakeHw()` is hard-coded true,
production sets `asNano = kRunAsNano && !fakeHw()`, so the uid/gid
drop, groups/uinput, jail application, cgroup join, `chdir`,
rtprio/limits, `keepFd/keepAs`, channel fd 3, lease fd, log opening,
and cwd never run in any fixture test — the port test (`:1151-1161`)
sets `cwd` and asserts only `LD_PRELOAD` + `ok`. Mutations that pass:
swap uid/gid, empty the jail, chdir-as-root (prior M3), uinput to the
stage instead of the game, wrong limits, ignore cwd, leak inherited
fds, nonexistent/non-executable argv, `preExec` always failing. Two
further divergences: the child is `setpgid`, not `setsid`, and because
it never execs it inherits every session fd including CLOEXEC ones
(channel both ends, watched fds, store), masking channel-EOF/hangup
and fd-leak bugs; it also inherits the runner's signal dispositions,
so an ignored/blocked SIGTERM hangs `endChild` in `waitpid` instead
of failing. The suite proves spec fields were recorded, not that a
child is confined.

### 2. No failure injection exists, so every `failStart`/spawn-failure path is unexercised

`spawn` always succeeds, `watchFd` always true (`:260-263`),
`giveNanoLog` always true (`:274-277`), the channel pair always
succeeds (`:127-132`; `testPair` even returns true if its `dup`
fails), and the fake cgroup tree is never made to fail. Untested:
cgroup `makeLaunch` failure and partial-failure rollback,
wayland-without-stage, stage socketpair/spawn failure, direct game
spawn failure, next-game spawn failure (prior M7), spawn fd-count
mismatch, `spawned`-ack/pidfd failure, channel-watch failure (prior
Low: launch answers ok, times out 15 s), `close`/`next` send failure
(prior M5), freeze/thaw cgroup-write failure, `removeLaunch`/`events`
failure (prior M9), and all of `failStart` cleanup (prior M12 —
not answering, not calling `launchEnded`, leaking the channel,
orphaning a started stage all pass). The stage path also enshrines
answering `ok` before any game exists (`:917`) with no test of the
subsequent failure notice.

### 3. Kill/reap fidelity is inverted: fake cgroup is never populated, real-hw kill branch is the opposite one

Fake children never join the fake cgroup, so `cgroup.events` is always
unpopulated (writing procs `12\n34` at `:812` does not change it) and
`checkEnded`'s populated/reap/warn/re-kill loop (prior M9) is dead
code here — deleting the populated check passes. `cgroup.kill`/
`cgroup.freeze` are file writes with no process effect: SIGTERM to a
"frozen" game works in tests and would pend until thaw on device,
and a module writing `cgroup.kill` to the wrong directory (or not at
all) still ends cleanly because the test hand-calls `reportKilled()`.
`killLaunchOf` returns after `cgroup.kill` on real hardware but falls
through to process-group kills under `fakeHw`, so the tests prove
group-kill on exactly the branch the device does not take; prior M10
(cgroup escapees/`setsid` helpers) is untestable as written. Worse,
`reportKilled` (`:290`) does a blocking `waitpid` with no timeout: if
the module fails to kill, tests hang (CI timeout) rather than go red.
`endChild` silently returns if no exit callback is registered, and
`endChildCode` fabricates `code<<8`, so a child the module already
killed wrongly is reported as the intended code; exit delivery is
synchronous at the test's call site, so channel/exit ordering races
(prior M8) are only testable in the order the author thought of.

### 4. `tempDir()` failure turns the fixture loose on production paths

`tempDir()` returns `""` if `mkdtemp` fails (`:73-79`) and nothing
asserts non-empty. `FakeServices` then roots at `""`, so `SetUp`
writes `/usr/share/thimsy/emulators/*.json`, `/run/thimsy/launch.json`,
and cgroups under `/sys/fs/cgroup/thimsy` — as root in a container/CI
that clobbers real paths; the `Cgroup` test similarly gets
`CgroupTree("/sys/fs/cgroup", true)` (`:794`). `ConfigStore::open`'s
result (`:205`) is likewise unchecked before `store()` dereferences
it. One `ASSERT_FALSE(root.empty())` in both places closes it.

### 5. Nano-hold sequencing is bypassed; resume/replace/switch never prove Nano was held

`holdNanoForLaunch` (`:247-252`) only counts `holds` and auto-readies
if `nanoUp` is false — but the Keep Running slice never touches
`nanoUp`/`holdRefusal`, never asserts `holds`/`cancels`/`requests`,
and every test calls `host->launchReady()` unconditionally (`:1561`,
`:1639`, `:1839`, `:1946`). A mutation where resume or replace never
holds Nano, ignores a hold refusal, or starts while Nano still holds
master passes the whole slice: the test manually supplies the event
production was supposed to earn. Nano-refuses/never-exits is tested
only for a plain launch, not resume/replace/switch. `FakeServices`
more generally has no state machine: a second hold while one is
active, double `launchEnded`, `launchEnded` without hold, and
cancel-after-ready all pass unless a later counter assertion happens
to catch them; `answer()` records without checking the request was
deferred or answered once, and `gamePgid()` is always 0.

### 6. `next`/switch and sleep coverage miss the prior M5–M8/MH2 failure modes

`next` has three shapes: happy (`:1217-1256`), before-between
(`:1258-1272`), refused definition (`:1274-1295`). Untested:
`next-failed`, second `next` while StartingNext, `next` with an
argument or in Idle/Starting/Ending, send-failure wedge (prior M5),
next spawn failure leaving the new spec installed (prior M7), stage
exit during StartingNext, `between` while the old game still lives
(prior M6 — at `:1231-1234` it has already exited, so removing any
liveness check passes), stale `closedHow` carried into the next game.
`NextBeforeBetweenIsRefused` never checks no `close` was queued — the
stray packet is silently discarded by the unchecked `stageRecv()` at
`:1270`, so "refuse but close anyway" passes; the happy path asserts
only `argv[0]`, pid/definition keys, and same cgroup dir, so reusing
the old game's env/identity passes.

Sleep tests pre-queue the stage's answer before the request (`:946`,
`:950`, `:960`, `:1095`), so answer-during-wait, late answers after
the 500 ms fallback, and correlation are untested — accepting a stale
`frozen sleep` from a previous cycle is enshrined. `freeze-failed`/
`thaw-failed` never appear at module level (parse only), so
session-freezes-on-failure and "failed ≠ silent, don't kill as hung"
are unverified: treating `thaw-failed` as hung and killing the launch
passes. `SleepWaitsForTheSpawnInBetween` (`:1318-1349`) pre-queues
`spawn`+`frozen sleep`, so the 20 s blocking wait (prior MH2) is
never actually waited: shortening it to zero, or never waiting for a
spawn that arrives after the suspend request, passes; no
Between-without-spawn timeout, no launch ending during the wait, no
thaw counterpart, no channel EOF during any wait.

## Medium

### 7. Quick Resume matrix has a clean mutation escape and stale-state blind spots

`QrCase` (`:1355-1360`) always presets `qr_closed=""` (`:1371`) and
the graceful case always sets shutdown. Mutation that passes:
`recordQuickResume` ignoring `shutdown_started` and keying only on
`closedHow`+autosave — graceful-without-shutdown (should disarm) is
never tested. Also untested: pre-existing stale
`qr_closed="graceful"` on a disarm (the preset `""` hides that the
else-branch never clears it), autosave missing/other values,
`qr_prepared` initially `0`/absent, autosave cleared on the graceful
path, switch/`then` finish skipping the record, parked-close QR
(prior M6), direct no-stage QR, `close now`, duplicate `closed`
overwriting graceful, `closed` from a previous `next` game. Covered
well: term/killed/no-report/autosave-off disarm,
record-before-`launchEnded`, drain-on-stage-exit (prior M8's benign
case only — drain packets that park/spawn/fail-unpark are untested).

### 8. `closeGame`, stage-first exit, and channel abuse are barely exercised

`closeGame` is tested only idle, Running-with-stage, Running-no-stage,
and QR's Running case. Untested: Starting, Between, StartingNext,
WaitingForReplace, channel closed/stage dead, send failure, and
WaitingForNano — prior M14 (launch starting during power-off when
Nano then exits) passes. `kStageCloseNowWaitMs` is only compared to
itself (`:1032`); mutating the close-now wait to 7000 passes. Every
stage-path test ends the game before the stage (except hung/
spawn-wait), so stage exiting with a live game — `stageExited` must
end the launch and kill the game — has no test; leaving the game
running and Nano down passes. Channel EOF, invalid packet, wrong
hello version (several tests spawn with no `hello` at all, e.g.
`:1060`, `:1264`, `:1304`, so hello enforcement is untested either
way), >16 queued packets, and unknown/duplicate pid exits are
unexercised. `stageRecvOn` (`:163-195`) returns `""` for timeout,
`POLLHUP`, recv error, and empty packet alike, leaves `*gotFd`
untouched on timeout/EOF, truncates at 256 bytes with no `MSG_TRUNC`
check, closes only the first fd per `SCM_RIGHTS` header, and its
`gotFd` bool proves some fd arrived, not a pidfd/lease — passing
`/dev/null` satisfies every lease/pidfd assertion (`:935-937`,
`:1641-1642`, `:1896-1897`). The lease test's two `/dev/null` fds are
indistinguishable, so swapping game/overlay fds passes, and its
"module hears the end before Nano restarts" comment (`:978-979`) is
asserted only as final counts (`:1007-1008`) — swapping the order
passes. No fd-count assertion exists anywhere, so channel/pidfd/
lease/packet-fd leaks pass except `watched.empty()` at `:975`.

### 9. Keep Running gates, park fidelity, and thresholds are shallow or self-referential

The slice varies only marker, MemTotal, and package list. Never
varied: `sys.thimsy.display.leases` (constant `"1"`, `:1530`), stage
presence, plane-hook/Wayland kind, Dual-Screen lease; `FakeKms`'s
`masterHeldElsewhere`/`refuseLeases` knobs are used nowhere, so the
leases-work probe failure is unexercised. `:1725` asserts
`kms.master == false` as "RetroArch is never kept", but
`kRetroarchLaunch` has no `package` field — it would not be kept
merely for being off-list, so deleting the never-kept rule, the
leases-work check, or the display-lease gate passes everything.
`io.open` returns `/dev/null` for any path (`:1538`) and
`FakeKms::ioctl` ignores the fd, so opening the wrong card passes.
`parkIt` just sends `"parked"`; no assertion reads `cgroup.freeze`,
so a park that never freezes passes (test-side complement of prior
M11); lease assertions are `kms.master` + `leases.size()` only, so a
lease with the wrong plane/connector or extra objects passes, and
only the env string `THIMSY_DRM_LEASE_FD=9` is checked, not fd 9 in
the child. No `unpark-failed`, lease-creation failure on resume,
revoke/master-drop failure on park, parked game exiting/OOM-killed
while its stage lives (the thing `oom_score_adj=900` invites), resume
while another launch is active, resume/replace of a closing parked
launch, `closeGame(true)` with a parked launch, `stop()` while parked
or mid-resume (prior M12), or a second park→resume cycle. The PSI
trigger is compared to itself (`:1782`, `kPsiTrigger`) — a threshold
that never fires passes; timers advance by the production constants
(`kEvictGapMs`, `kMemPollMs`, `kThenWaitMs`, `kReplaceWaitMs`) with no
just-before-deadline assertion, so waits firing at half duration pass
(current linux-next fixes this only for the grace variants);
MemAvailable eviction is bracketed only by 900,000 kB (no) vs 65,536
kB (yes). PSI is driven by manual `fdReady` on a regular file with
`watchFd` a set insert, so wrong poll events/re-arm/open mode on the
real PSI fd are unexercised.

### 10. CI wiring is real via Makefile, but the CMake test path is dead and broken

Actual chain: `host-tests.yml` (`tests/run.sh linux` + `cxx`, push to
linux-next / PRs into linux-next, stacked PRs run only at the bottom)
→ `tests/run.sh` suite `thimsy-session … check` → `Makefile`
`check: all unit e2e`, wildcard `tests/*_test.cpp` including this
file by construction, ASan+UBSan with leak detection, 300 s timeout,
and `unit` fails if any program fails or prints no summary line — a
silent no-run cannot pass. No `GTEST_SKIP`/`DISABLED_`/env gating in
the file. But CMake: `THIMSY_BUILD_TESTS` defaults OFF, CI never
enables it (its only CMake build is Nano), and enabling it would not
compile: the test targets' include dirs are `src tests
${_generated_dir}` and they don't link `thimsy_session_core` (the
only target carrying `${THIMSY_NANO_DIR}`), while
`src/modules/Launch.cpp` includes `"NanoLowMem.h"` from that dir. The
CMakeLists header admits "Written, not run here" — so that wiring
rots unobserved and flipping the option in the image build gets a
broken build, not tests. Wiring files are byte-identical
base→current.

### 11. Refusals/stop/leftovers/status-4 assert strings, not state recovery

`Refusals` (`:1125-1149`) checks exact error strings but never
`answers` (double-answering a synchronous error passes), never a
successful launch after refusals, and covers only kind mismatch one
direction, unknown definition, safe-mode user-def/port, argument, hold
refusal, missing file. Untested: malformed launch.json at module
level, malformed/unreadable user definition, user definition
shadowing a shipped one, shipped standalone succeeding in safe mode,
browser definitions, wayland, stage marker-without-exec /
exec-without-marker. `LeftoversAtStartAndTheSessionStopping`
(`:1180-1204`) uses one empty fake cgroup: no populated leftover,
kill/remove failure with `nextN_` bump, multiple leftovers, game-pid
key alive/dead/invalid, browser/package keys; stop only in
Running-direct (not WaitingForNano/Starting/Between/StartingNext/
Ending/Idle, with a lease, or twice — prior M12), omitting pid key,
watched set, cgroup removal, answers, cancels. `Status4` has no
non-4-exit toast-absence control and no status-4-while-game-running
case. Nano-timeout has a good 4999/5000 boundary but no post-timeout
relaunch; spawn-wait jumps exactly 15000 with no 14999 boundary.

### 12. Harness oracles are weak and setup is unchecked

`writeAt` ignores `makeDirs`/`writeFileAtomic` results and `readAt`
conflates missing with empty (`:81-92`), so a failed fixture write
makes refusal tests pass for the wrong reason. `TearDown` asserts
nothing about leaked children (`exits` silently reaped by
`~FakeServices`), leaked fds, leftover cgroup dirs, or store keys;
`ModuleHost::stop` unwatches leftovers itself, so a module that never
unwatches is invisible. `send()` uses `EXPECT_TRUE(parseRequest…)`
then calls `host->request(r)` anyway on parse failure and forces
`wantsAnswer=true`, masking the unanswered-request path.
`sessionEnd()` picks the lowest watched fd (`:433`) and Keep
Running's `run()`/PSI identification is "a newly watched fd" /
max-fd guesswork (`:1564-1566`, `:1775-1781`, `:1872-1875`) — any
extra watch makes tests drive the wrong fd. `run()` returns a zeroed
`Run` on failure and several callers don't `ASSERT_GT` before use:
`endChild(0)` → `kill(0, SIGTERM)` signals the test's own process
group. Many `stageRecv()` discards and unchecked `stageSend`s let
extra/missing/wrong packets pass; `answers.back()` without size lets
duplicate/stale answers pass (and is UB if none preceded it);
`logged()` substring-anywhere over merged log+kmsg pins neither
count, order, nor timing; `hasEntry`/`envValue` subset/first-match
lets duplicate env entries pass; direct-path argv asserted only at
`[0]`, so dropping `-L`/rom passes. Real-time dependence: unanswered
freeze/thaw burn real 500 ms each, the boundary itself is untestable,
and `stageRecv`'s 1 s poll returning `""` for both timeout and empty
turns "no message" assertions into passes on a loaded CI box.

## Medium-low / low

- **SupervisorLaunch** (`:454-527`): `count()` checks only `SupKind` —
  `WatchGame` pid (4242) and `SignalGroup` pgid/sig never asserted;
  action returns ignored where they matter (`:478`: the immediate
  `SpawnNano` that `launchRequested` must pre-empt). Untested here:
  request while pending/active, cancel while active, double/stray
  `launchEnded`, pending launch + Nano crash (`launchOver=false`;
  mutation requiring status 0 passes), shutdown while pending/active,
  `restartNano` while pending, request during Nano backoff (ticks only
  1 ms at `:481`), latched request resurrecting after `gameExited`.
  Hold-back asserts `nanoRestartAt()` (state, self-oracle) but never
  that `onTick` fires at/after it and not before, nor doubling/cap,
  window boundaries, or reset by a non-quick cycle. (Supervisor may
  have coverage in another test file; not verified.)
- **LaunchSpec oracles partial/self-referential** (`:529-749`):
  `ParsesTheContract` checks `argv[0]`, `env[0]`, `extra["rom"]` but
  not `argv[1..3]`, second env pair, `s.rom`, `s.text` (writeSpecBack
  depends on it), or defaults — dropping argv/env tails passes.
  `RefusesWhatItCannotRun` passes `out=nullptr` (partial mutation on
  failure unobserved) and conflates defects; version-absent-but-valid,
  version `"1"`/`1.0`, non-string/empty-later argv element, env name
  with `=`/newline, mistyped scalars, size/count bounds unpinned.
  `DefinitionIds`: 64-char valid boundary missing (off-by-one passes).
  Only port kind-mismatch is refused — spec `standalone` vs definition
  `port` and spec `retroarch` vs `standalone` mutations pass;
  `definitionDirs` asserts size + `[0]` against the same constants
  production uses, literal paths never pinned. Environment: only
  armhf lib paths exercised (always-32-bit mutation passes),
  hook-only/SDL-only/missing-one-lib conflated, `overlayEnvironment`
  always on an empty `Env` (clobbering a pre-existing `LD_PRELOAD`
  passes), exact env set unasserted, turn-copy tests enshrine
  `THIMSY_TURN_COPY=1` even with the hook library absent.
  `TheStagesArgv`: display never non-default (hard-coded `kms`
  passes), empty-output asserts only size 7.
- **LaunchChannel holes** (`:751-790`): no `between`, no
  `next-failed <why>`, no full `spawn stdin stdout stderr`, no
  `hello 0/2/-1/1 extra`, no wrong-scope `frozen launch`, no
  whitespace variants (tab-separated why truncation untested), no
  embedded NUL/over-long packet; `exitedMessage` only code 3/SIGKILL.
- **Cgroup parsing edges** (`:793-838`): `freeze(dir,false)` thaw
  write untested in-slice (always-write-`1` passes `:805-808`);
  `makeLaunch(delegate=true,uid,gid)` ownership ignored by fake;
  helper-cgroup API (`makeHelper/oomKills/removeDir/makeBase`, memory
  limits) untested; `parseCgroupEvents` single-key/malformed/duplicate/
  CRLF untested and `ev` not asserted reset on false (stale
  `populated=true` retained); `launchNumberOf` `launch-0`/`launch-01`/
  overflow untested; `joinSelf` failure path untested and its fake
  overwrite-`cgroup.procs` semantics diverge from the kernel move.
- **Keep Running serialization**: fixture `parkedJson` never checks
  `package`/`parked_at` (clock is 50,000; a 0/wrong-unit timestamp
  passes); pure test checks fields split across two entries, never
  all on one, and codifies a colon-bearing package
  `emu:portmaster-gui` (`:1494`, prior M4). Package-list matching only
  exact + `_1` continuation: prefix/substring, whitespace, empty
  entries, `_2`-only untested here. `parkedArg` lacks `resume:0`,
  `+1`, embedded spaces. `keepRunningHere` only canonical form +
  empty. Marker restored mid-run never rechecks
  `sys.thimsy.keep_running`. OOM restore checked against the test's
  own initial `"0\n"` and only for the game pid — hardcoded-0
  restore, or stage/helpers never adjusted, passes. Terminal-state
  assertions are light: replace-hang ends at spawn-count + log (a
  wedged new launch passes), switch-failed/dropped similarly.

## Refactors, in leverage order

1. **Make the fake spawn execute the confinement contract** (or a
   dedicated preExec test): run `preExec` in the child, assert
   uid/gid/groups/jail/cgroup/fd placement from inside, and add
   spawn-failure injection. This single change makes prior M3/M10 and
   the whole child-setup surface testable.
2. **Failure-injection knobs on `FakeServices`** (spawn/watchFd/
   giveNanoLog/channel-pair/cgroup writes) and drive every
   `failStart` branch, asserting answer + `launchEnded` + no leaked
   channel/cgroup/stage.
3. **Populated fake cgroup**: derive `populated` from procs, make
   kill/freeze act on the recorded pids (or at least assert the exact
   directory written), and give `reportKilled`/`endChild` timeouts so
   kill failures go red instead of hanging.
4. **Assert the fixture's own contract**: non-empty temp root,
   checked `writeAt`/`readAt`, teardown leak oracle (children, fds,
   cgroup dirs, keys), `answers` size before `.back()`, identified
   channel/PSI fds instead of lowest/newest/max guesswork.
5. **Drive the missing transitions**: stage-first exit, channel EOF/
   invalid/hello-version, `freeze-failed`/`thaw-failed`/`unpark-failed`
   at module level, `closeGame` in every phase incl. WaitingForNano,
   QR graceful-without-shutdown, Keep Running decideKeep gates
   (never-kept with a package, leases-work failure) and second
   park→resume cycle.
6. **Pin literals, not constants**: PSI trigger, close-now wait,
   definition dirs, env set, thresholds bracketed at the boundary,
   just-before-deadline timer assertions.
7. **Fix or delete the CMake test path** so `THIMSY_BUILD_TESTS=ON`
   either builds and runs this suite or is not offered.

## Checked and cleared

Direct vs stage happy paths with keys/cgroup dirs/jail counts;
second-launch refusal; one-game-per-launch; stage argv exact match;
answered and unanswered freeze/thaw with session fallback; both-silent
hung stage killed; spawn-wait and Nano-exit timeouts (Nano at exact
4999/5000 boundary); refusal error strings incl. safe mode; port hook
preload; empty-leftover cleanup; next happy/refused-definition;
sleep-in-Between with pre-queued spawn; QR core matrix (graceful
keeps, term/killed/none/autosave-off disarm, record-before-Nano,
drain-on-exit); close/close-now verbs and 7 s wait; supervisor hold
basics (pending→BeginLaunch, no SpawnNano while active, game-wins
WatchGame, cancel restoring exit-0 restart, 4th quick cycle held
exactly 1000 ms, shutdown refusing); spec refusals (version-2,
traversal definition, empty argv, bad env name, bad enums),
port-only-from-definition (OA-45), browser only from definition+app,
uinput only for a port's game; channel spawn-name order/duplicate
rejection and `closed`/`parked` arity; cgroup fake make/exists-refusal,
freeze/events round-trip, kill file write, procs parse, numeric
`launches()` sort, remove, `joinSelf`; Keep Running exact MemTotal
boundary (1,300,000 vs 1,300,001), `parkedArg` overflow/junk/negative
rejection, `parkedJson` quote escaping, park key-clearing/lease-revoke/
master-drop/oom=900, resume restoring `launch.json` byte-exact,
low-memory/marker/list gates incl. continuation, second launch beside
parked, sleep asking only the active launch, power-off closing both
ladders in parallel, parked reap not restarting Nano, PSI eviction
oldest-first/rate-limited/unwatch-when-empty, MemAvailable fallback,
replace waiting for ladder end, switch both directions. `removeTree`
uses `lstat`; `stageSendOn` framing is correct SEQPACKET/`SCM_RIGHTS`;
real `ConfigStore` under the temp root; no skips/disabled tests; CI
genuinely builds and runs this binary via the Makefile path.

## Gaps

No device/host run and no code executed in this review (execution-risk
notice on the repo fetch; plain-text reading only), so mutation
escapes are by reading, not demonstrated. Whether Supervisor/
parseSpec/pkg-list have compensating coverage in other test files was
not verified. Dedupe by report text. Prior `Launch.cpp` findings left
untested by this suite, in summary: MH1 (stage-trusting terminal
transitions — only spawn-wait and hung-sleep deadlines tested), MH2
(20 s Between sleep block), M3 (chdir), M4 (extra/package spoofing),
M5 (refuseNext wedge), M6 (between/closedHow), M7 (next spawn/ack
failure), M8 (drain reentrancy beyond `closed`), M9 (reap/events
failure), M10 (kill escape), M11 (park freeze unverified), M12
(stop/failStart cleanup), M13 (replace same-package/hold ordering —
replace-timeout overlap is codified at `:1951-1953`), M14 (closeGame
in WaitingForNano).
