# Adversarial review: `linux/src/thimsy-session/src/modules/Launch.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,218 lines). Current linux-next
`54a8247f` changes the file +34/−13: `close_grace_ms` in launch.json
(0–60000) feeding per-spec close/replace/then limits instead of the
fixed 7 s/10 s waits, `closeGame` returning the max over ladders
actually started, and `SDL_JOYSTICK_DISABLE_UDEV=1` in the kms overlay
environment. That fixes fixed-wait-vs-definition-grace on those paths;
it does not fix the already-filed conflated `closeGame` return (below),
and one nuance is new there: parked launches already `closing` are
skipped by the returned wait, so power-off may not wait for ladders
already running. No finding below is fixed by the delta. PR #164
(`af0ddc04`) does not touch the file.

Deduped against PR #160, cited not re-raised: the critical
unauthenticated `launch` verb with attacker argv/env/`LD_PRELOAD`
(laptop pass) and its Session-review scope extension (all module verbs,
no rate limiting, no shutdown gate); parked launches never closed on
power-off and the `parkedWait` conflation that leaves an active game
unsignalled (Session review MH1 — `closeGame:1656-1691` here);
jail-snapshot propagation and modules starting before node policy
(Session M12/M13); spawn seam fail-open root with inherited env/PATH
(Session architecture verdict — `io/Proc.cpp` `execvp` + inherited
`environ` under `spec.env`); user definitions read before shipped,
opposite Nano (adversarial review); e2e/launcher-test coverage gaps for
`next`, jail/uid under fake-hw, and the launch.json contract.

## Architecture verdict

Two layers. The pure-ish front (`:35-401`: spec/definition parsing, env
construction, stage-channel packet parsing, parked serialization) is
testable and mostly disciplined — definition id, enums, spawn-name
order, and packet arity are all validated. The stateful module
(`:607-2218`) is the session's largest: one 8-phase machine and one
copyable `Active` struct (raw pids/fds, ownership by convention) shared
across three roles — active, parked, and chained/replace target — plus
stage-vs-direct spawn, cgroups, display leases, and PSI eviction.
That sharing is where the findings concentrate: transitions that trust
the stage to finish them, packet handlers that mutate `a_` under
callers that assume it unchanged, and cleanup that differs per exit
path (`stop` vs `failStart` vs `finishLaunch` vs `finishParked`).
The definition boundary is also thinner than it reads: the definition
vouches only for kind and browser (`lookUpDefinition:894-906` discards
the rest), while argv/env/cwd and every other string field come from
launch.json, the latter forwarded unvalidated through `Spec.extra` →
`GameInfo.extra` to consumers that comment as if they were
definition-derived. Recurring class, as in Session.cpp: **one-way
transitions with no deadline, failure path, or identity pinning** —
here the stage is the assumed-reliable party.

## Medium-high

### 1. Terminal transitions trust a possibly hung stage; no watchdog, Nano can stay down
Resume failure, unpark failure, and a non-kept park send `close` and
return, relying on stage exit to end the launch (`:1240`, `:1417`,
`:1935`); no close deadline is armed. An active game exit with a stage
likewise relies entirely on the stage exiting (`:1645-1651`) — game
crashes, stage wedged on GPU, phase stays `Running`, no timer running,
Nano never returns. `Between`/`StartingNext` have no session-side
spawn deadline (the spawn-wait timer fires only in `Starting`,
`:2194-2198`): a stage that accepts `next` and never sends `spawn`
strands the launch. Parked close outside replace/shutdown is the same
hole with no recovery at all: `closeParked` marks `closing`, sends the
verb, arms no timer (`:2028-2037`), and pressure eviction explicitly
skips closing entries (`:2141-2145`) — a hung stage leaves a permanent
closing parked launch holding memory, cgroup, and a frozen game.
Ordinary stage wedging triggers all of these; no malice needed. One
deadline per stage-dependent transition, escalating to
`endLaunch`/`killParked`, closes the class.

### 2. Sleep step blocks the session loop for up to 20 s between games
`onSleepStep` in `Between`/`StartingNext` busy-polls the channel for up
to 20,000 ms inside the event handler (`:1502-1522`), contradicting
the sub-second sleep-step bound noted at `:1467-1468`. Timers, other
modules, and power handling starve; suspend is delayed by a stage that
simply never spawns. It also calls `handlePacket` reentrantly, so a
`parked`/`spawn`/`unpark-failed` packet mutates `a_`/`phase_`
mid-sleep-step and the freeze/thaw logic then acts on the new state
(see also Medium 8).

## Medium

### 3. `chdir` runs as root before the drop to nano
`childSetup` chdirs at `:489`, drops at `:496`. `cwd` is any absolute
path from launch.json (`:139-140`, no allowlist/canonicalization).
`cwd:"/root"` (or any 0700 directory) is entered as root; after the
drop, relative opens bypass directory-search permission on the cwd
itself — group/world-readable files inside a private directory become
readable, and creation works where the directory mode permits nano.
Chdir after `dropToUser`, or validate cwd against an allowed root.

### 4. `Spec.extra` passthrough: package identity and `rotation_mode` are launch.json-asserted
Every string field lands in `extra` (`:98-99`) and `gameInfoOf`
forwards all but five keys (`:196-197`). Two in-file consumers trust
it against their own comments: `overlayEnvironment:237` enables the
plane-hook turn copy on `rotation_mode`, commented as a definition
property the definition never vouched for; and `packageOf` (`:184-187`)
takes parked identity from `extra["package"]` with zero validation
(contrast `validDefinitionId`). A launch can claim another app's
package, so `parkedOfPackage` matching (`:959`, `:1019`),
resume/replace targeting, and eviction identity can be spoofed.
Worse, `parkedKey` (`:367-374`) concatenates `n:package` with `,`
separators and no escaping — a package containing `,`/`:`/newline
forges extra parked entries in whatever parses that key (Nano/padd),
steering a resume at the wrong parked launch. `parkedJson` escapes
properly; the key does not. Other `GameInfo.extra` consumers inherit
the same spoofability.

### 5. `refuseNext` can wedge the phase; `then_` can be overwritten or sit armed forever
`refuseNext` (`:922-927`) discards `sendPacket`'s result (non-blocking
send, EAGAIN if the stage is not reading). The `StartingNext` path
sets `phase_` before sending `"next"` (`:970-976`); on send failure
`refuseNext` runs but the phase is never reset — if the close also
fails to queue, the module is wedged in `StartingNext`: `next`
requires `Between`, `launch` requires `Idle`, only the power ladder
recovers. Symmetrically, the `next`-to-parked branch (`:959-969`) arms
`then_` with no `kTimerThen` (unlike `next:park`, `:993`): if the
stage ignores close, `then_` sits armed indefinitely while a second
`next` is accepted and can overwrite it or go `StartingNext` against a
stage already told to close, after which `finishLaunch`/`startThen`
may fire the stale spec. `onNextAfterPark` (`:983-996`) likewise never
checks `then_.on`/`nextPending`. One well-behaved requester is
assumed; nothing enforces it.

### 6. `between`/`closed` trusted without state validation; stale `closedHow` corrupts Quick Resume
`Between` clears `gamePid`/`gameSpawned` with no check that the game
exited or the cgroup is empty (`:1386-1393`): a confused stage gets a
second game spawned while the first lives on untracked until cgroup
kill at launch end. `Closed` sets `a_.closedHow` at any time, and
neither next-spawn (`:1443-1444`) nor park/resume clears it — a
previous game's `closed graceful` carries to the next app in the same
launch and is consumed by `recordQuickResume` (`:1787-1796`), keeping
the prime armed for a game that did not save. Parked launches are
worse: their stage's `closed` is only logged (`:2022-2024`) and
`finishParked` never records Quick Resume (`:2067-2087`), so a parked
RetroArch closed at shutdown neither confirms its save nor disarms
the prime.

### 7. Failed next-spawn leaves inconsistent state; ack failure still answers ok
`handleSpawn` swaps `a_.spec` and game keys to the next app before
spawning (`:1442-1444`); on spawn failure it answers the next request
but leaves phase `StartingNext` with the new spec/keys installed
(`:1448-1454`) — recovery depends on the stage exiting, and if it
retries `spawn`, a game the client was told failed starts unrequested.
On success the spawn-wait timer is cancelled before the `spawned` ack
is sent, and ack failure (or `pidfdOpen` failure, sending no pidfd)
is only logged while `answerNext("ok")` still fires (`:1455-1464`); a
stage waiting for that ack then has no timeout (Medium-high 1).

### 8. Reentrancy: `stageExited` assumes `a_` unchanged after draining the channel
`stageExited` drains queued packets (`:1614`), then unconditionally
zeroes `a_.stagePid`, answers next, closes `a_.channel`, and
ends/checks the launch (`:1615-1623`). Drained packets can park the
launch and synchronously start a `then` launch (`park:1953-1960`), or
fail unpark → `endLaunch` → `finishLaunch` → `startThen`
(`:1414-1418`, `:1772-1775`). The tail then corrupts the new launch:
zeroes its stage pid, closes its channel, ends it. Same class in the
`waitSleepAnswer`/`drainChannel` loops continuing on a possibly-new
`a_.channel`. No generation/identity guard anywhere.

### 9. Reap logic can strand Nano forever; parked/active treat cgroup-events failure oppositely
`checkEnded` treats `tree_.events()` failure as "not empty" and polls
forever, re-killing only once at the 10 s warning (`:1728-1755`): an
unreadable events file, or a helper entering the cgroup after the
single re-kill, waits indefinitely with no give-up. `checkParked` does
the opposite — events failure is treated as empty and the parked
launch is finished/removed while helpers may still exist
(`:2051-2062`). They should at minimum agree; slow-reap should
re-kill each poll and eventually return Nano.

### 10. Kill paths have escape hatches
`killLaunchOf` returns after successful `cgroup.kill` without also
signalling process groups (`:1695-1700`): anything that moved out of
the launch cgroup, or was never in it, survives. The pre-5.14 fallback
enumerates only game/stage/launch `cgroup.procs`, not sub-cgroups the
stage/game may have created (`:1701-1706`). With no cgroup, only
process-group kills remain (`:1709-1710`), so `setsid` helpers escape
both kill and end-detection, and `finishLaunch` returns Nano while
they still hold display/input. Whether the game can move itself out
depends on cgroup delegation (`makeLaunch` is passed nano uid/gid,
`:1180`; stage and game both run as nano) — if the launch tree is
nano-owned, the game can also freeze/kill the stage's cgroup.

### 11. Park rechecks only the package, and never verifies the game is frozen
`park()` rechecks the package list/`neverKept` after a switch, but
not the other `decideKeep` conditions (stage/KMS/plane-hook/
Dual-Screen lease/leases-work/marker): compare `:1921-1929` with
`:1840-1855`. A kept launch switched to a Wayland or hook-less app
with a kept package still parks; resume hands it a lease its plane
hook cannot use — black screen or forced close. Separately, `park()`
revokes the lease and returns Nano on the stage's `parked` packet
without verifying the game cgroup is actually frozen (`:1938-1960`):
a buggy stage leaves the game running behind home (audio/input/CPU;
revoking the lease stops only display).

### 12. `stop()` orphans a resuming launch and leaks parked lease state; `failStart` cleanup is thinner still
`stop()` in `WaitingForNano` just clears `a_` (`:857-862`): if `a_` is
a resumed parked launch (moved out of `parked_` at `:1095-1096`,
frozen stage/game, channel, lease, cgroup), it is neither re-parked,
killed, unwatched, nor published — frozen processes and fds leak until
the next session's `cleanLeftovers`, and only if cgroups work. The
parked loop (`:835-853`) kills and closes channels but never releases
leases or resets `card_`; in-process restart inherits stale lease fds
and a card fd number that may be reused and later closed by
`dropCard`. Parked waits are sequential 200 ms each, so stop latency
scales with parked count. Default-phase stop answers only the next
request (`:871`), never the main one — in `Starting` the requester
hangs. `failStart` (`:1135-1150`) is thinner: kills only via cgroup
(no group kill when `hasCgroup` is false, so a started stage is
orphaned holding the card while Nano returns), `removeLaunch` with no
populated-wait, no `answerNext`, no `then_` clear, no timer cancel.

### 13. `replaceParked` does not verify same package, and closes the parked launch before the new one is secured
The comment says "the same package with another game" (`:1120`), but
`:1123-1132` never compares `packageOf(a_.spec)` to the parked
launch's package — any launch.json plus any parked `n` closes that
parked app. And `closeParked` plus the replace timer run before
`holdNano` (`:1130-1132`): if Nano refuses or won't exit, the new
launch aborts but the parked app is already closing — the user loses
the parked session for a launch that never started. Spec validation
before closing is good; the hold ordering is the issue. `startThen`'s
replace path does not have this problem (Nano already held).

### 14. `closeGame` does not cancel a launch waiting for Nano; it can start during shutdown
`closeGame` special-cases `WaitingForReplace` (`:1662-1670`) but not
`WaitingForNano`; the phase check (`:1680-1682`) just returns the
parked wait. If Nano then exits, `onLaunchReady` (`:1153-1173`) starts
the stage/game during power-off/reboot. (Launch-side instance of the
filed no-shutdown-gate class; the `WaitingForReplace` path also calls
`ctx.launchEnded()` reentrantly at `:1669`, restarting Nano into the
close sequence — already noted in Session MH1.)

## Medium-low / low

- Spec env `LD_PRELOAD` survives the session merge: session entries
  override spec env except `LD_PRELOAD`, which is prepended
  (`:251-266`), and `LD_LIBRARY_PATH`/`PATH`/`HOME`/`THIMSY_*_SOCK`
  pass through where the session does not set them (wayland early
  return, `:214`). Into the game itself that is mostly self-harm —
  argv is already caller-chosen — but it means the definition boundary
  does not cover code injection into a definition-gated kind. The
  stage env is built separately and does not take spec env (cleared).
- No cap on parked launches (`decideKeep:1830-1863`, `park:1947`):
  repeated launch/park accumulates frozen games, stages, overlays,
  channels, and cgroups until PSI/MemAvailable eviction. Game gets no
  `cs.limits` (`:1306-1324`) where the stage gets `stageLimits()`;
  cgroup memory limits exist (`io/Cgroup.h`), pids/cpu unclear.
- Channel watch failure is non-fatal (`:1289`): launch answers `ok`,
  then inevitably times out after 15 s because spawn packets are
  never read. Should fail start. Channel version mismatch only logs
  and continues interpreting verbs (`:1379-1385`).
- `answer("ok")` before game spawn (stage path, `:1204-1205`) and
  before thaw confirmation (resume, `:1246`): later failure produces
  no Nano notice except chained/switch-failed paths; the user just
  bounces home.
- Thaw send failure / missing channel has no cgroup fallback and does
  not set the hung-stage flag (`:1543-1565`): if the stage froze via
  SIGSTOP rather than cgroup freeze, the game stays stopped after wake.
- Replace timeout kills the parked launch and starts the new one
  without waiting for reap/populated-empty (`:2165-2175`): old
  (unkillable/D-state) and new games overlap on display/input/saves.
- OOM restore by raw pid, no start-time/pidfd check (`:1965-1984`): a
  parked helper killed by OOM whose pid is reused before resume gets
  its `oom_score_adj` overwritten by root.
- `publishParked` updates the store key before writing `parked.json`;
  write failure leaves key/file inconsistent with no retry
  (`:2089-2112`). Nano watching the key can read the stale file.
- Nano-exit timeout re-parks a resumed launch at the end of the queue
  (`:2155-2162`), unlike hold-failure's original-index reinsert;
  eviction/published order change, `answered=false` left on the entry.
- `parseSpec` silently defaults mistyped fields (`"hook":true` →
  kind-default hook, `"display":123` → kms; `:101`, `:128-141`) and
  has no size/count bounds on argv/env/extra (`:88-111`); whether
  `readFile` caps is the only possible bound.
- Channel `why` strings unsanitized into logs/`error:` answers (raw
  packet bytes, internal newlines survive; `:304`, `:341`, `:349`,
  `:352`); `restAfter` skips only spaces while `words()` splits any
  whitespace, so `"next-failed\tfoo bar"` yields why=`"bar"`.
  Definition/argv/cmdline likewise interpolated into logs/kmsg
  unsanitized (`:1333`, `:1746`) — log-line spoofing.
- Silent environment degradation: missing hook/SDL preload libs
  skipped with no log (`:228`, `:232`); spec `abi` trusted, so an
  armhf binary without `abi` gets the 64-bit preload, loader ignores
  it, hook silently absent. Wayland gets no hook/SDL/overlay env at
  all (`:214`), relying entirely on the stage.
- Packet reads capped at 16 per readiness (`:1359`, `:2004`) despite
  the parked comment claiming to read everything; edge-triggered
  watching strands packets, level-triggered lets a flooding stage keep
  the loop hot with per-packet logging.
- User-definition failure modes inconsistent: unreadable user
  definition silently falls through to shipped (kind/browser silently
  change, `:899`); malformed one hard-fails the launch (`:902`) —
  planting a broken user def DoSes a shipped app. (Shadowing itself is
  by design, Launch.h; filed already.)
- `setNanoCreds` does not set `asNano` (`:513-520` vs default false
  `:426`, drop conditional `:496`): a future caller forgetting
  `cs.asNano = true` runs the child as root with no `no_new_privs`.
  Both current sites set it (`:1276`, `:1321`). No `uid != 0`
  assertion if `nanoCreds` falls back to 0. Missing groups logged and
  dropped — a port launches without uinput rather than not launching.
- Child-setup comment "only makes system calls" (`:411-412`) is not
  true: error paths allocate `std::string`s, `applyJail`/`dropToUser`
  take vectors. Harmless single-threaded; malloc-lock deadlock if any
  other thread exists at fork. Original fds are not closed in the
  child (`:469-488`) and `io/Proc.cpp` has no `close_range`: inheritance
  relies entirely on every session fd being CLOEXEC (channel, received
  fds, card, PSI all are; module lease fds are the provider's promise).
  A non-CLOEXEC session fd reaches the game — the stage channel would
  let it impersonate the stage.
- `RLIMIT_RTPRIO` failure warning written before stdio dup (`:454-455`
  vs `:469`), so it lands on the session's stderr, not the child's log.

## Refactors, in leverage order

1. One deadline per stage-dependent transition (close, between/next
   spawn, game-exit-with-stage, parked close), escalating to
   `endLaunch`/`killParked`; generation guard on `a_` for packet
   handlers called reentrantly (`stageExited` drain, sleep waits).
2. Sleep steps never block: Between/StartingNext sleep becomes a
   deferred state completed by spawn/end events, not a 20 s poll.
3. Validate `extra` at the boundary: package id charset (and escape
   or drop `parkedKey` in favour of `parkedJson`), definition-vouched
   fields (`rotation_mode`, package) read from the definition, spec
   env denylist for `LD_*`/`PATH` unless the definition allows it;
   chdir after the drop.
4. One cleanup path for every exit (`stop`/`failStart`/`finish*`):
   kill with proof (cgroup + groups), populated-wait with give-up,
   lease/card/fd release, answer both requests, cancel timers,
   `card_` reset; `Active` move-only with fd-owning members.
5. Park/resume eligibility rechecked whole at park; session verifies
   (or enforces) cgroup freeze at park; `closedHow` cleared per game
   and recorded for parked closes; parked-count budget.
6. `closeGame` cancels `WaitingForNano` too; replace holds Nano
   before closing the parked launch and verifies same package.

## Checked and cleared

Definition id validation (no traversal), enum allowlists
(rotation/display/hook/sdl/abi), version pin, argv/env validation;
port→uinput and browser definition-gated, safe mode shipped-only +
no ports, kind mismatch rejected; uinput only for a port's game, not
the stage; stage argv discrete execve, no shell; stage env built
separately, no spec env; game launch-fd env set after spec merge, spec
cannot override it; channel parse arity/order/hello bounds,
`parkedArg` bounds; socketpair/recv/send CLOEXEC, `MSG_NOSIGNAL`,
truncation flagged not parsed; child setup jail-first fail-closed,
cgroup-join and required-rtprio failure abort, keep-fd moved ≥64
before stdio dups (keepAs is 4 / the kms lease number, no dup2-to-self
trap), channel fd 3 CLOEXEC handled; `answer`/`answerNext` idempotent;
resume/replace refuse closing parked launches; replace validates spec
before closing; `startThen` rom-match resume-vs-replace; `parkedJson`
JSON-escapes; leftover cleanup bounded with `nextN_` bumped on removal
failure; spawn gate phase + `gameSpawned`, names/fds count checked,
packet fds closed by callers; freeze/thaw session fallback, silent-at-
both kills launch; parked stage death kills its frozen game; parked
game exit notifies stage; `closeGame` cancels pending `then`, closes
parked in parallel; kill guards `pid > 1`; Quick Resume recorded
before `launchEnded`, non-graceful shutdown close disarms;
`decideKeep` gate set; lease failure cleanup, release revokes/closes/
drops master; `launchFds` are borrowed (provider keeps its copy until
`onLaunchEnded`, core/Module.h) — no session-side leak, duplicates
aside; pressure eviction oldest-non-closing, rate-limited, PSI with
MemAvailable fallback, unwatched when none parked; timers for
nano-exit, replace ladder, initial spawn wait.

## Gaps

No device/host run, no code executed, no crafted launch.json/stage
PoC; dedupe by report text. Cross-checks done by plain-text reading
of `Launch.h`, `core/Module.h`, `io/Proc.h/.cpp`, `io/Cgroup.h` at
base. Not verified: cgroup delegation/ownership and pids/cpu limits,
`nanoCreds` missing-account fallback, `readFile` size cap, json
duplicate-key behaviour, `watchFd` edge vs level trigger, PSI fd
read/re-arm requirement, stage behaviour for parked launches across
suspend/wake (sleep steps handle only the active launch), and who may
write launch.json / the user definitions dir (grades Medium 4 and the
env findings; the unauthenticated-verb critical already covers the
worst case).
