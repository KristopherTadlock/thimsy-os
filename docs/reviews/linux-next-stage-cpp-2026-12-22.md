# Adversarial review: `linux/src/thimsy-stage/src/Stage.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (897 lines). This is the shell around
`core/StageCore`: the epoll loop, fd ownership, process signalling, the
launch channel, stage.sock, RetroArch pipes, cgroup/uevent watches, and
carrying out the core's `Act`s. Current linux-next tip (`b7f38abd`; the
`b9d9665c` delta reviewed against here) changes this file +59/−lines:
peer classification (launch-uid peers may send only `lease`, capped at 4
connections) and signal routing (EPERM from `kill()` asks the session,
else cgroup-kills). Those fix parts of findings 1 and 3 at tip, noted
per finding; the rest stand. PR #164 (`remove/drastic-runner`,
`af0ddc04`) carries the byte-identical blob (`58bdee58`), so findings
survive it.

Deduped against the `stage_core_test.cpp` review (core composition,
`nextDeadline()` pinning, park/heartbeat compositions — cited, not
re-raised), the main/laptop-pass same-uid property critical (this file's
peer model is the socket-shaped sibling, finding 1), and the
DisplayOverlayPlane review's hook-flood note (finding 2 is the stage's
own drain loops). Evidence: full read of the file plus `Stage.h`,
`main.cpp`, `core/Types.h`, `core/Protocol.h`, `io/Seqpacket.*`,
`io/Proc.*`, `io/Cgroup.h`, `core/Output.*`, the park/lease/unpark arms
of `StageCore.cpp`, and the 27-case shell E2E's test names. The TU
syntax-compiles clean at base (`-Wall -Wextra -Werror -fsyntax-only`);
the Makefile's 6 GB memory guard refused a build on this VM and was not
bypassed, so no E2E/device run.

## Verdict

The core/shell split is the right shape and much of the shell is
careful: signalfd instead of handlers, close-on-exec almost everywhere,
the socket-file inode guard, `O_NOFOLLOW` + regular-file check on
game.log, extra channel fds closed, `checkCgroup()` after spawned and
exited. The weaknesses are identity and bounds: peers, pids and fds are
all identified by a bare number checked once (or not at all), and every
drain loop is unbounded on the single thread that also owns the close
ladder and the watchdog.

## Medium-high

1. **stage.sock authorisation is uid-only, with no per-verb or
   per-peer identity.** `onListen` admits root or the stage's own uid
   (`:699`) and every admitted peer may send every verb (`:732-742`):
   `close now`, `park`, `ra <COMMAND>`, `overlay-reset`, and `lease`,
   which hands the game's display-lease fd to whoever asks, repeatedly
   — it is not consumed (`:737-738`). Any process running as nano
   (another launch's helper, a port/browser sharing the uid — the
   laptop-pass critical's population) controls this launch. The
   connection cap is a flat 16 with no idle timeout (`:45`,
   `:704-712`), so one admitted peer holding 16 silent connections
   refuses the overlay and padd for the whole launch; refused peers
   each cost a log line (`:700`), so a connect flood is also a log
   flood. Tip fixes the launch-uid half (lease-only, cap 4); a
   same-uid peer still gets every verb and can still take all 16
   places.

2. **Parking does not stop serving.** `serveSock(false)` closes only
   the listening socket (`:495-505`); connections already accepted
   stay in `fds_` and their verbs keep being executed against the
   parked launch. And when the session passed `--sock-fd`,
   `ownSocketFile_` is false and `serveSock` returns immediately
   (`:496`) — the parked stage keeps accepting new connections on the
   shared path, so the next launch's overlay/padd verbs can land on
   the parked stage (which answers from its frozen state) instead of
   the running one. The park design ("stage.sock is left to the next
   launch's stage", `:504`) holds only for the self-bound socket with
   no live connections.

3. **Every drain loop is unbounded on the ladder's thread.**
   `onGameErr` (`:860-872`), `onRaOut` (`:828-857`), `onConn`
   (`:723-745`), `onListen` (`:693-714`) and `onChannel` (`:621-690`)
   all loop until `EAGAIN`; the epoll loop is single-threaded
   (`:353-368`) and `onTick` runs only at the top (`:335-337`). A game
   spewing stderr — the ordinary failure mode of a crashing emulator —
   starves SIGTERM, the close ladder, the heartbeat watchdog and the
   cgroup watch indefinitely, because the pipe never empties. The
   writes it drains into are no safer: game.log is opened append,
   never truncated or rotated across launches (`:286-296`), and
   `gameLog` is a blocking write with the result ignored
   (`:799-803`), so a game can fill the `/run` tmpfs and every later
   write silently drops. Same shape, smaller: `log()` is a blocking
   stderr write with partial writes ignored (`:151-155`).

4. **Signal targets are bare pids, never revalidated, and failures
   are silent.** `gamePid_` is whatever the session's `spawned` said
   (`:640-653`), is not cleared when the game exits (only
   `resetGamePipes` clears it, at the next spawn, `:520-527`), and
   `signalGroup` does `kill(-pid)` with an ESRCH fallback to
   `kill(pid)`, ignoring every other error (`:612-619`). After the
   game and its group are gone, a ladder step or cgroup-kill fallback
   signals whatever process group reused the number. In the other
   direction, when the game runs under a different uid than the stage,
   `kill()` returns EPERM and SIGTERM/SIGCONT are silently never
   delivered — the graceful ladder is a no-op until cgroup.kill. Tip
   routes EPERM through the session/cgroup; the stale-pid half stands
   at tip. Overlay/rescue pids are safer (children, cleared on
   `waitpid`, `:757-768`) but share the group-number assumption.

5. **fd registration failure is swallowed, and fd identity is the
   number alone.** `addFd` logs an `epoll_ctl` failure and returns
   (`:157-168`); every caller proceeds as if registered. A failed add
   for the signalfd leaves SIGTERM blocked and never read; for the
   channel, `hello` is sent and the stage waits forever for
   `spawned`; for stage.sock, clients connect into the backlog and
   hang; for the game pipes, the pipe fills and the game blocks on
   stderr. Identity is no stronger: a second `spawned` overwrites
   `pidfd_` without closing or deregistering the first (`:640-652`),
   so the stale pidfd stays in `fds_` and when it fires, `onPidfd`
   closes the *new* pidfd and reports the new game exited
   (`:778-783`). Within one epoll batch, dispatch is by fd number
   (`:353-367`): a handler that closes an fd and a later handler that
   opens one reusing the number make the batch's remaining stale
   events dispatch to the new owner's handler.

6. **A switch to an external output never gets the unplug watch.**
   The uevent socket is created once, only if the *first* launch's
   output is external (`:299-315`), and `setup.watchOutput` is frozen
   from that. The core re-arms its watch on `next`
   (`StageCore.cpp:342`, `unplug_.reset(isExternalConnector(...))`),
   but the shell has no socket to feed it and `onNext` only reports
   the initial state `if (ueventFd_ >= 0)` (`:555-556`) — so
   panel→HDMI switches run with no unplug ladder and a cable already
   out at switch time is never noticed. `onNext` also mutates
   `launch_`, `opts_.output/rotation` and `statusPath_` before the
   core has accepted the switch (`:548-554`), so a refused `next`
   leaves the shell describing a game that is not running.

## Medium

- **Act failures are log-only while core state advances.** Store open
  failure (`:231-234`) makes every `SetKey` a logged drop
  (`:453-459`) — including clearing `sys.thimsy.game.drawn/start_ms`,
  so the next launch's guard reads this launch's stale values.
  `ChannelSend` (`:460-467`), the deferred park `Reply` (`:480-485`)
  and the initial `hello` (`:269`) likewise: `parked`/`between`/
  `closed` lost to a full seqpacket buffer is a session waiting on a
  timeout, with the core believing it told it. `sendPacket` is
  `MSG_DONTWAIT`, so EAGAIN is a real, unretried outcome.
- **`writeRa` drops partial commands.** The pipe is non-blocking
  (`:590-591`); a short write or EAGAIN logs and discards the rest
  (`:601-610`), leaving a partial line that the next command glues
  onto, while the core's run-state believes the toggle happened. No
  queue, no retry, no resync via `GET_STATUS` on failure.
- **Contentless matching is a bare prefix.** `takeContentless`
  consumes any buffer starting `GET_STATUS CONTENTLESS` (`:818-826`),
  including `GET_STATUS CONTENTLESSXYZ\n` (a different answer, or a
  game printing lookalike text on stdout), and `handleRaLine` treats
  any `GET_STATUS ` prefix as the status answer (`:805-812`) —
  RetroArch's stdout is game-influenced, and a forged `PLAYING`/
  `PAUSED` line drives the pause toggle.
- **Rebinding stage.sock steals a live path.** `serveSock(true)`
  (`:507-517`) goes through `listenSeqpacket`, which unlinks any
  socket file at the path before binding; unparking while another
  launch's stage legitimately serves the path unlinks its socket and
  takes the path over, leaving that stage listening on an unnamed
  socket. The inode guards on unlink (`:147-148`, `:503`) are
  check-then-unlink with a swap window, and `sockIno_` stays 0 when
  the post-bind `lstat` fails (`:255-256`, `:514-515`), leaking the
  stale file forever.
- **Session messages are not tied to the current game.** `Exited`
  ignores `m.pid` (`:660-665`) and `SpawnFailed` is taken at face
  value (`:657-659`); a stale or duplicated report after a switch
  ends the new game's supervision. The channel is trusted, so this
  is a robustness hole rather than a peer attack — but the pid is
  already parsed and unused.
- **Set-up validates unevenly.** `--sock-fd` is never checked to be a
  listening socket (`:243-246`; a bad fd's `F_GETFL` result is ORed
  and set back, failures ignored), the channel fd is checked open
  but could alias an fd the stage itself just opened (signalfd/epoll
  take the lowest free numbers first, `:183-189`, before the channel
  check at `:262-268`), a launch.json parse failure falls back to
  `--def` alone even when `--def` is empty (`:197-207`), and
  `makeDirs`/game.log open failures are silent (`:283-297`) — a
  launch with no game.log and no line saying why.
- **Persistent fd errors spin.** The epoll is level-triggered; a
  listen/uevent/signal fd in a permanent error state makes its
  handler return without deregistering (`:693-696`, `:748-776`,
  `:875-887`), so `epoll_wait` returns immediately forever at full
  CPU. Only channel/conn/pipe handlers close on error.
- **Log forging.** Invalid channel/verb text is logged verbatim
  (`:685`, `:734`), as are `--def`/display strings (`:193-204`);
  packets may contain newlines, so a peer can write arbitrary
  `thimsy-stage:`-shaped lines into the stage's log. Same class as
  the ShellGate refusal-log finding, this file's own instance.
- **Policy leaking into the shell.** The freeze answer is produced by
  string-matching the core's channel text (`:462-465`), `onNext`
  sends `next-failed launch.json` itself, bypassing the core
  (`:541`), peer authorisation lives here rather than with the
  protocol, and the overlay/rescue spawn blocks (`:415-452`) and the
  five drain loops are near-copies. The core/shell seam is right;
  these are the places it is already fraying. `Miss` is log-only
  (`:472-475`, STAGE-2's known gap, cited not re-raised).

## Cleared

Signal handling via signalfd with the mask inherited correctly and
reset in children; close-on-exec on the channel, lease, pipes, listen
and accepted sockets; extra SCM_RIGHTS fds closed on every channel
path (`:688`); `checkCgroup()` after `spawned` and `exited` so a game
that died before the answer is still seen (`:654`, `:664`);
`freezeErr_` scoped to the latest write (`:404-414`); game.log
`O_NOFOLLOW` + regular-file + non-blocking-open guard against a
planted FIFO/link (`:284-297`); socket unlink inode guard in the
destructor; cgroup.kill failure falling back to a group SIGKILL
(`:396-402`); channel close degrading to pidfd/cgroup supervision
instead of exiting (`:627-635`); the 60 s epoll timeout cap with
deadline recomputation (`:339-345`); overlay/rescue log paths and
`THIMSY_STAGE_SOCK` env on spawn; exit status passthrough.

## Refactors, leverage order

1. Per-peer authorisation in the protocol layer: classify the peer
   (overlay / rescue / padd / hook / other) and gate verbs by class —
   tip's launch-uid split is the first step; same-uid peers need the
   same treatment, plus per-class connection caps and an idle reap.
2. Budget every drain loop (bytes or packets per epoll round,
   level-triggered re-arm does the rest) and cap/rotate game.log;
   the ladder thread must never be capturable by the game it
   supervises.
3. Make park actually stop serving: close or mute existing
   connections, and define `--sock-fd` park semantics (hand the
   socket back, or refuse the combination).
4. Own pids and fds as identities: clear `gamePid_` on exit, signal
   through pidfd where possible, propagate `addFd` failure to set-up,
   close/deregister replaced pidfds, and tag epoll registrations
   with a generation.
5. Create/teardown the uevent watch in `onNext` to match the core's
   reset, and only commit `launch_/opts_` once the core accepts.
6. Give `ChannelSend`/`Reply`/`SetKey` a failure path back into the
   core (or a bounded retry queue), and queue RA writes until the
   pipe drains.

## Gaps

Static review plus syntax compile at base; no E2E or device run (the
Makefile memory guard refused on this VM and was not bypassed), so
starvation, fd-reuse and park-serving claims are by code inspection,
not reproduction. Tip delta read as a diff, not re-reviewed whole.
Whether the game shares the stage's uid in production decides finding
1's reach at base; at tip the launch-uid class bounds it either way.
