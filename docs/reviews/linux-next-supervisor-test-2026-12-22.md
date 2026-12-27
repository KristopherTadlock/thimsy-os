# Adversarial review #428: `linux/src/thimsy-session/tests/supervisor_test.cpp` (406 lines)

Reviewed at queue base `373eaef6` (sha256 `c6dc4775…`, verified
against the laptop worktree; review branch head `046162a7a`, clean).
At linux-next tip `128b5ee5c` the only change to this file is one
comment word (`park_restart, restart-nano` → `restart-nano`);
`core/Supervisor.{h,cpp}` are unchanged, so every finding stands at
tip. Review only, no fixes.

Evidence: full read of the test, `core/Supervisor.{h,cpp}`, the
callers in `Session.cpp` (`runSup`, `nextDeadline` in the epoll loop,
`nanoPid`/`scrapeRunning`/`shuttingDown` uses), and
`launch_test.cpp`'s `SupervisorLaunch` section (compensating
coverage, deduped below). Standalone build of just this test +
`Supervisor.cpp` with the tree's gtest shim, ASan/UBSan, `-Werror`:
**21/21 passed**. CI-wired: `tests/run.sh` → thimsy-session
`make check`, whose wildcard picks up every `tests/*_test.cpp`
(sanitized in tree). Forty-eight subject mutations in
`Supervisor.{cpp,h}`: **thirty-nine stayed green**, nine went red
(controls: back-off start default changed, launch-loop window
`>=`→`>`, quit pgid floor, padd back-off reset on exit, scrape pid
kept on exit, Nano spawn disabled in `onTick`, quit-kill and
deferred-fallback exact-time `>=`→`>`).

Dedupe: the `Session.cpp` review already filed the supervisor-side
behaviours themselves — `firstFrame` running deferred services with
no Nano running (stale `first_frame`, also while held for the charge
screen), `restartNano`'s single SIGTERM with no escalation and
restarting over a running game, and `quitGame`'s single kill slot
being overwritten/postponed. The `launch_test.cpp` review filed that
file's `SupervisorLaunch` oracles; that section does cover
pending→BeginLaunch, request-after-exit, game-wins, cancel, and
shutdown refusing `launchRequested`, so none of that is refiled as
missing here. This review is this suite's own false confidence.

**Verdict:** the launch-loop and back-off core is genuinely strong —
exact doubling to the cap, free-restart counting, act-time vs
user-trying-games, charge-screen hold. The false confidence is
around it: the deferred-services fallback anchor, `nextDeadline`'s
completeness, spurious/duplicate events, the shutdown and precedence
matrix, failed-spawn lifecycles for padd/scrape, and the accessors
`Session.cpp` actually gates on are mostly unpresented, and
mutations there stay green.

## Medium

1. **The deferred fallback anchor and first-frame identity are
   unpinned.** Mutations that stayed green: re-anchoring
   `firstNanoStart_` on every `nanoStarted` (a crash-looping Nano
   that respawns inside 30 s then never runs rcD — no SSH, no
   drives, the exact failure the fallback exists for), `firstFrame`
   updating `nanoShownAt_` on every call instead of the first (a
   repeated/stale `first_frame=1` shrinks the measured act time and
   holds back a user who was browsing), and `firstFrame` requiring
   a running Nano before running deferred services (the suite pins
   neither direction; the current no-Nano behaviour is the
   `Session.cpp` review's finding, and a fix for it would land
   green here either way). No test respawns Nano before the
   fallback deadline, presents a second frame before a launch, or
   calls `firstFrame` with no Nano and deferred still owed (the
   one such call has deferred already done).

2. **`nextDeadline` completeness is unpinned.** Deleting the quit
   deadline and deleting the padd deadline from `nextDeadline`
   both stayed green; the suite asserts deadlines only for Nano
   back-off and the deferred fallback. `Session::loop` sleeps in
   `epoll_wait` until `sup_.nextDeadline()` (capped at 60 s), so a
   regression there makes the quit SIGKILL (due at 3 s) and padd
   restarts wait for an unrelated wakeup or the 60 s cap, while
   every `onTick` exact-time assertion here still passes. The
   earliest-of-several case (quit vs back-off vs fallback) is
   likewise unpresented.

3. **Spurious and duplicate events are unpresented.** Green
   mutations: `gameExited` ignoring `waitingForGame_` (a stale or
   duplicate game-exit during crash back-off spawns Nano at once,
   bypassing the back-off), `launchEnded` ignoring `launchActive_`,
   `cancelLaunch` also clearing an active launch, and removing the
   `nanoStarting_`/`paddStarting_` guards from `onTick` (a second
   tick before the spawn result is reported spawns a second Nano/
   padd). `Session.cpp` bounds some of this today — spawn results
   are reported synchronously inside `runSup`, the game pidfd is
   one-shot — but the supervisor's own contract ("started again
   when that game ends", one spawn per restart) is pinned nowhere,
   and a double `launchRequested` while pending is also
   unpresented in either suite.

4. **The shutdown and precedence matrix is sampled, not covered.**
   `NothingStartsAfterShutdown` presents nano/padd exit, scrape,
   and first frame only. Green mutations: `restartNano` ignoring
   shutdown, `endWait` ignoring shutdown (game/launch end after
   shutdown spawns Nano), removing the shutdown checks in
   `nanoExited`/`paddExited`, game-wins-over-restart precedence
   swapped (restart requested, then Nano exits leaving a game:
   WatchGame instead of immediate restart), and a pending launch
   requiring `launchOver` (the header says BeginLaunch whatever
   the exit status; both suites only present exit-0). Unpresented
   beside them: `quitGame` after shutdown (today it still signals
   and the SIGKILL still fires — plausibly intended for poweroff,
   pinned neither way), `restartNano` while waiting for a game or
   in back-off (both branches: dropping the waiting clear and
   keeping the back-off stayed green; the restart-over-game
   behaviour itself is the `Session.cpp` review's finding).

5. **Failed-spawn and padd/scrape lifecycles are thin.** Green
   mutations: `paddStarted` failure scheduling no restart (padd
   never comes back), `paddStarted` not recording `startedAt`
   (the second exit's uptime is measured from session start), a
   failed Nano spawn resetting the back-off (repeated spawn
   failure restarts every 1 s forever instead of doubling),
   `scrapeStarted` failure leaving `scrapeStarting_` set (one
   failed scraper spawn wedges every later scrape request), and
   `nanoStarted(pid=0)` treated as success. Padd's long-run reset
   and back-off cap are unpresented (shared `scheduleRestart`, but
   padd's state is separate; only two short exits are shown), as
   are a negative `gamePid` and `quitGame` with a negative pgid
   (0 and 1 are presented, and the floor mutation went red).

6. **The accessors `Session.cpp` gates on are unasserted.**
   `nanoPid()` always 0, `scrapeRunning()`, `deferredDone()`, and
   `shuttingDown()` always false all stayed green.
   `nanoPid` is what keeps `gamePgid()` from signalling Nano's own
   group and feeds `gamePidAllowed`; `scrapeRunning` holds doze
   while the scraper runs; `shuttingDown` gates launch and
   shutdown paths. The suite asserts `nanoRunning`,
   `waitingForGame`, `nanoBackoff`, and `quickLaunches`, but never
   these. Exact boundaries are likewise sampled: `minUptimeMs` and
   `launchLoopActMs` `>=`→`>` stayed green (exactly 30 s uptime,
   exactly 2 s on screen unpresented), while the launch-loop
   window boundary is pinned (control red).

## Low

- `quitGame`'s SIGCONT action: kind and pid unasserted (wrong-pid
  mutation green); only the SIGTERM pid and the SIGKILL are
  checked. The SIGKILL firing only once is unpinned (clearing
  `quitPgid_` removed stayed green).
- A second `start()` resetting deferred state / re-spawning padd
  stayed green; `Session.cpp` calls it once, and the one
  double-`start` test covers only the held-launch Nano arm.
- `SupervisorConfig` is never varied (constructor ignoring it
  stayed green); production default-constructs, so this is dead
  flexibility rather than exposure. `toString(SupKind)` is never
  called by the suite and has no caller in the session tree.
- No test-count floor: `make unit` requires each binary's summary
  line, so deleting a test from this file is green in CI as long
  as the rest pass.

## Cleared

Nano crash back-off exact sequence 1 s→30 s cap with deadline and
not-before tick checks, long-run reset and re-doubling; launch-loop
free restarts, hold-back doubling/cap, window-boundary reset,
game-ends-at-once counting, restart-request reset, user-trying-games
never held back over eight cycles both ways, act-time quick cycles
including a stale first frame not carrying to the next Nano;
deferred once at first frame, fallback at exactly 30 s, respawned
session not re-running; WatchGame pid and no spawn while the game
runs; quit SIGCONT→SIGTERM order and SIGKILL at exactly 3 s; scrape
single-flight while starting/running and re-request after exit;
charge-screen hold (no Nano, no deferred, `kNever` deadline,
restart ignored, clean start after) and launch-ended-before-start
starting exactly one Nano; the suite runs sanitized in CI.

## Gaps

No device run; `Session.cpp`'s execution of the actions (spawn,
signal, pidfd) is out of scope and deduped above. Verification was
the standalone two-file build, not thimsy-session's full
`make check` (memory guard; relay amber, tiny jobs only — used for
hash/head/tip verification and posting). Mutations were
subject-side in `Supervisor.{cpp,h}` only, against this suite
alone; where `launch_test.cpp` compensates, that is by reading, not
by running its mutations. Tip assessed by diff (comment-only), not
a tip rebuild.
