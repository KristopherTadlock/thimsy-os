# Adversarial review: `linux/src/thimsy-session/src/modules/ShaderCompile.cpp`

Date: 2026-12-22 · Review #482 · Review only, no fixes
Reviewed at queue base `373eaef6` (367 lines, blob `b770ca810`).
The file is unchanged at the current linux-next tip `0d1b6b608`
(same blob; its header and `shader_compile_test.cpp` also
unchanged; `nano/shade/ShadeCompile.h` changed at tip only
below the `linuxsession` section, so the job/result contract
this module speaks is the same). Findings are the base file's
and stand at tip. No existing report or commit for this file
on the review branch and no Review #482 /
`modules/ShaderCompile` comment on PR #160 (absence-checked;
review head was `42e055e9f`, the Review #481 commit; a staged
deletion of the #481 report found in the worktree was restored
to HEAD before this review was added).

Evidence: full read of the file, its header, the
`linuxsession` section of `nano/shade/ShadeCompile.h`, the
Nano side (`nano/platform/linux/ShaderCompile.cpp`,
`ShaderCompileIo.h`, `platform/seams/ShaderCompile.h`), the
io seams it uses (`io/Cgroup.h/.cpp` helper path,
`io/Privileges.h`, `io/Proc.h/.cpp` spawn, `io/RunPaths.h`),
the module host's start/stop, and
`linux/src/thimsy-session/tests/shader_compile_test.cpp` at
base. Verified on an exact-base extract under
`~/workspace/projects/`: the file compiles clean
(`-std=c++17 -Wall -Wextra -Werror`), and a probe harness
linked against the extracted object confirmed the `endOf` /
`rssKbOf` behaviours quoted in finding 6. The extract was
cleaned up afterwards. The session test suite was not run
(the Makefile's memory guard refuses on this machine as
loaded; no override was attempted).

Deduped against PR #160: the `ShadeCompile.h` review already
filed the shared launcher's publish/lookup weaknesses and its
missing liveness bound on the Nano side; the Syncthing-module
review already filed pid-plus-substring leftover identity and
group-kill escalation there; the module-core/host reviews
already covered host start/stop and exit delivery. None of
that is re-filed; the findings here are this module's own
spawn, kill, cgroup and result handling.

## Verdict

The shape is right and mostly well defended: policy stays in
the shared `ShadeCompile.h`, this file is only the Linux
spawn seam, the job file can name only what Nano chooses
(cache, meta, status and every limit are fixed by
`linuxJob`), the job is read without following links or
waiting on a FIFO, shaderc joins its cgroup as root and only
then drops to Nano's user, its stderr is opened after the
drop with `O_NOFOLLOW`, and one compile at a time with a
newer job replacing (and the dropped one still answered
under its own id) is cleanly implemented and unit-tested at
the module level.

The weaknesses are around the edges of the child's life:
the module treats the leader's exit as the whole compile's
end, has no deadline once it has decided to kill, leaves
the previous job's stderr (and status) in place for the
failures where Nano reads them, prepares Nano's folder
exactly once, and its fake-hardware side cannot actually
kill or watch the process it started — which is also the
side no test exercises, because the unit test's fake IO
bypasses `SystemShaderCompileIo` entirely.

## Medium

1. **The leader's exit is treated as the compile's end;
   descendants are orphaned, and one leftover disables the
   cgroup limit for every later compile.** `ended()`
   (`:327-340`) publishes and immediately `begin()`s the
   queued job when the spawned pid is reaped, whatever else
   shaderc started is still doing. `removeCgroup()` then
   tries `rmdir` on a cgroup that may still be populated,
   logs the failure, and clears `dir_` anyway (`:210-215`),
   so the module forgets the cgroup while its processes
   keep running — writing the same cache, meta and status
   paths the next compile is now using, which breaks the
   one-at-a-time invariant for everything except the leader.
   Worse, the next `makeCgroup()` reaches
   `CgroupTree::makeHelper`, which refuses to reuse a
   populated helper dir, so `makeCgroup` fails and `begin()`
   falls back to the RSS watch (`:283-287`) — for that job
   and every job after it, until the leftover exits on its
   own. A single daemonised or merely slow-to-die helper
   thus silently downgrades the memory limit from
   `memory.max` to a 1 s RSS sample of the leader for the
   rest of the session. The kill path has the same shape in
   miniature: SIGKILL is sent to the cgroup, but `ended()`
   fires on the leader's reap, not on `cgroup.events`
   populated going to 0, so the next compile can start
   while the killed one's children are still exiting.
   Wait for the cgroup to empty (or kill and confirm) before
   publishing/starting the next job, and keep `dir_` (and
   retry removal) when removal fails instead of forgetting
   a populated cgroup.

2. **Once a kill is decided there is no deadline, and a
   child that never reports its end wedges the module for
   the session.** `killSent_` latches (`:269-275`,
   `:305-317`): the 1 s timer keeps rescheduling but never
   re-kills, never checks whether the pid or cgroup is
   actually gone, and never gives up. A leader in
   uninterruptible sleep, a kill that did not reach it
   (no cgroup and it left the process group, finding 5),
   or a lost exit callback leaves `pid_ > 0` forever:
   every later job queues, replaces the queued one
   (publishing `not_started` for it), and never runs, while
   Nano's 90 s grace expires per job with no hint that the
   session side is stuck rather than slow. `stop()`
   (`:240-244`) has the same unfinished shape: it kills
   but publishes nothing for the running or queued job,
   does not remove the cgroup, and does not clear `pid_`,
   so a stopped-then-started module would queue against a
   stale pid and `kill(-pid)` a possibly reused process
   group. (The host currently stops modules only at
   session shutdown, which bounds the second half; the
   wedge needs no restart.) Add a kill deadline: re-kill,
   then abandon the pid (publish `signalled`/`not_started`
   under its id, clear state, keep the cgroup tracked per
   finding 1) so later jobs can run.

3. **The previous job's stderr and status survive into the
   failures where Nano reads them, and the real reason is
   discarded.** The stderr file is truncated only inside
   `preExec`, after the cgroup join and the privilege drop
   have both succeeded (`:148-167`). Every earlier failure
   — fork failure (`pid_ <= 0`, `:290-297`), cgroup join,
   privilege drop, the stderr open itself — leaves the
   previous compile's stderr in place, and Nano's
   `pollEnd` reads that file's tail for any non-`exited`
   end, including `not_started`, so the user is shown the
   last job's compiler errors as this job's. The actual
   reason goes nowhere: `SpawnSpec::logFile` is never set,
   so `io/Proc.cpp` points fd 2 at `/dev/null` and the
   pre-exec/exec error line is written there (only an exec
   failure after the stderr redirect lands in the file).
   The status file is likewise never cleared by the
   session; the shared launcher reads it when the end is
   `exited`, so a shaderc that exits 0 without writing
   status is read as the previous job's status. Truncate
   or unlink stderr and status at `begin()` (as Nano's
   user / through the run-dir descriptor discipline), and
   give the spawn a log destination for the pre-exec
   reason, or fold it into the published result.

4. **Nano's folder is prepared once and never repaired.**
   `start()` calls `io_->prepare()` and, on failure, logs
   and returns true anyway (`:233-238`); nothing ever
   retries. The folder is Nano-owned and replaceable by
   design (the header says so), so if it is deleted,
   renamed or replaced by a link after start — or simply
   could not be made at start because the parent was not
   ready — every subsequent job fails as `error:no job`
   (`readJob`'s `why` is discarded, `:111-119`) or dies in
   `preExec` opening stderr, until the whole session
   restarts. This is the one piece of state the module
   could re-establish per job at trivial cost: `ownDir`
   already refuses links on the descriptor. Re-run prepare
   on request (or on a `readJob`/spawn failure) and surface
   its error in the reply instead of the generic `no job`.

## Medium-low

5. **The fallback limits watch only the leader, and even
   the cgroup path limits only memory.** Without a memory
   cgroup, the RSS watch samples the leader's `VmRSS`
   every second (`:188-192`, `:310-317`): children shaderc
   forks are uncounted (each gets its own `--max-mem`
   rlimit, so N children hold N times the limit), a spike
   between samples is invisible, and the kill is then
   process-group only (`:174-182`), so anything that
   `setsid`s survives the timeout and keeps writing the
   cache. With a cgroup, memory is bounded but nothing
   else is: no `pids.max`, no CPU limit, and `SCHED_IDLE`
   is applied only to the leader's threads as enumerated
   at that second (`:194-208`) — child processes and
   threads created after the scan keep `SCHED_OTHER`
   (inheritance covers threads forked from an idled thread,
   not helpers spawned before the game started), and every
   `sched_setscheduler` failure, here and in `preExec`
   (`:152-155`), is silently ignored, so "idle while a game
   runs" can quietly not hold. Shaderc parses
   user-supplied presets; the documented limits (4.10)
   are the design, but the gap between the documented
   limit and the enforced one should be closed or written
   down: sum RSS over the cgroup/group in the fallback,
   set `pids.max` with `memory.max`, idle the whole
   cgroup, and log scheduling failures once.

6. **`endOf` precedence mislabels ends that raced the
   kill, and non-exit statuses read as success.** Probed
   on the base extract: exit 0 with `killedFor=TimedOut`
   reports `timed_out`, exit 0 with the oom flag reports
   `out_of_memory`, and exit 126 with the oom flag reports
   `out_of_memory` rather than `not_started` (`:42-61`).
   So a compile that finished and wrote its bundle just
   as the 60 s timer fired, or whose helper was oom-killed
   while the leader still exited 0, is reported as killed
   and Nano discards/retries work that succeeded; the
   oom_kill delta also cannot distinguish "the compile
   died of memory" from "a child did". And a wait status
   that is neither exited nor signalled (stopped/continued
   encodings) falls through to `Exited 0` — a false
   success if the host ever delivers one. Prefer the
   observed exit when the process exited on its own
   (126/127 first, then the exit code), use
   `killedFor`/oom only for signal deaths, and treat
   unknown statuses as `signalled`/`not_started`, not 0.
   `rssKbOf` has the same loose edge: probed, a negative
   `VmRSS` is returned as-is (not the -1 sentinel), junk
   after the number is accepted, and a malformed first
   `VmRSS:` line falls through to a second one.

7. **The fake-hardware side cannot kill or watch what it
   started, and no test exercises the system side at all.**
   Under `--fake-hw` the spawned tool is a real process,
   but `kill()` skips both the per-process and the
   process-group SIGKILL when `fake_` (`:174-182`),
   `setIdle()` returns at once (`:194-196`), and `rssKb()`
   reads `<fake-root>/proc/<pid>/status` (`:188-192`),
   which never exists, so the RSS watch can never fire —
   while `setIdle` reads the real `/proc`, the opposite
   convention in the same class. Paths are split too:
   cache/meta/status/stderr are prefixed with the fake
   root (`:259-261`, `:143`) but preset, roots and
   builtin-dir are passed through unprefixed, so a fake
   job reads presets from the real filesystem and writes
   its cache under the root. The unit test cannot catch
   any of this: its `FakeIo` replaces
   `ShaderCompileIo` wholesale, so `SystemShaderCompileIo`
   (prepare, readJob, spawn/preExec, kill, idle, RSS) has
   no direct test, and there is no shaderc case in the
   session E2E. The seam is drawn for testability and then
   the real side of it is the untested part — the same
   shared-core challenge as elsewhere, one level down.
   Make fake mode kill and watch the real pid (only the
   cgroup join and privilege drop need skipping), prefix
   or explicitly document the preset paths, and add one
   fake-hw E2E compile that times out.

8. **A job is accepted from whoever wrote the file, under
   whatever id, with no tie to Nano's claim.** The
   one-driver-at-a-time lock (`nano.lock`) is advisory on
   the Nano side; the session never checks it, so a second
   Nano process (the documented overlap moment, or a
   restarted one) that writes the job file and sends
   `shaderc` replaces the claimed driver's compile, and
   the claimed driver waits out its 90 s grace. Ids are
   likewise unchecked for uniqueness: a resubmitted id
   equal to the queued job's gets the dropped-job
   `not_started` published under the very id the new job
   will later publish under, so Nano can read the drop as
   its own job's end and give up on a compile that is
   running. The preset/roots/builtin-dir are any absolute
   paths Nano names — same uid, so no privilege boundary
   is crossed, but a FIFO preset blocks shaderc until the
   timeout and a planted builtin-dir can offer prebuilt
   bundles the cache lookup then trusts. At minimum,
   refuse an id that is already running or queued, and
   consider checking the lock holder (or recording the
   writer) before replacing a running compile.

## Low

9. **Inherited process state and silent failures.** The
   spawn sets no environment, cwd, umask or rlimits, so
   shaderc inherits the root session's environment
   (including `HOME` and any loader variables, honoured
   after the uid drop since the binary is not setuid) —
   Syncthing's module sets `HOME` explicitly; this one
   relies on shaderc not caring. `ramBytes()` duplicates
   Nano's `linuxConfig` sysinfo reading (the limit itself
   is shared, the reading is not), `readJob` discards its
   `why`, `publish()` cannot tell whether the store write
   landed, and the log line at `begin()` prints the preset
   path but not the limits actually applied when
   `limited_` is false beyond "(RSS watch)". None of these
   bites today; together they are the kind of drift that
   makes the next platform's spawner copy the wrong half.

## Checked / cleared

- Job-file trust boundary: only preset/roots/builtin/panel
  come from Nano; cache, meta, status, binary, memory,
  timeout and nice are fixed session-side by `linuxJob`,
  and an unknown line (e.g. `cache ...`) is refused.
- `readJob` refuses links/FIFOs/devices and caps the job
  at 64 KiB through `readRegularIn`; the run-dir prefix
  check on the constant paths is belt-and-braces but
  harmless.
- Privilege order in `preExec`: cgroup join as root, then
  drop, then stderr opened as Nano with `O_NOFOLLOW` —
  a planted stderr link is followed, if at all, with
  Nano's rights only.
- Replacement semantics at module level: newer job wins,
  dropped queued job answered under its own id, running
  job's result still published under its id; the 60 s
  timeout, RSS boundary (at the limit kept, past it
  killed), oom delta against a pre-existing count, idle
  toggling and stale-result clearing are all pinned by
  `shader_compile_test.cpp`.
- 126/127 as `not_started` is sound given shaderc's own
  documented codes (0, 1, 2, 64), and `oomBase_` is read
  after the fresh cgroup is made, so earlier runs' kills
  do not leak into the delta (when the cgroup is fresh —
  finding 1 is the case where it is not).

## Refactors, in leverage order

1. Make the compile's end mean the cgroup is empty: kill
   and confirm populated=0 before publishing/starting the
   next job; keep tracking a cgroup whose removal failed
   and retry, instead of falling back to RSS-only forever.
2. Add a kill deadline with abandonment, and finish
   `stop()` (publish for running/queued, remove cgroup,
   clear `pid_`).
3. Clear stderr/status at `begin()` and give pre-exec
   failures a log/result channel; re-run `prepare()` per
   job or on failure and surface its error.
4. Close the limit gaps: group/cgroup RSS in the fallback,
   `pids.max`, idle the whole cgroup, log scheduler
   failures; fix `endOf` precedence and unknown statuses.
5. Make fake-hw kill/watch the real pid and add a fake-hw
   E2E compile; refuse duplicate running/queued ids.

## Gaps

The session test suite was read but not run (memory guard
on this machine; the file itself was compiled and its pure
helpers probed on the exact-base extract). Whether
thimsy-shaderc actually forks helpers that can outlive the
leader, `setsid`, or exit 0 without writing status was not
checked in shaderc's own source — findings 1, 3 and 5 are
about what this module guarantees if it does, and the
cgroup design (kill the whole cgroup, watch
`memory.events`) suggests descendants were anticipated.
Nano-side behaviour is argued from `pollEnd` and the shared
launcher at base; the tip's `ShadeCompile.h` changes below
`linuxsession` were diffed for the contract only, not
re-reviewed. Device behaviour of `cgroup.kill` /
`memory.swap.max` on the target kernels was not exercised.
