# Adversarial review: `linux/src/thimsy-session/src/Session.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,401 lines). Current linux-next
`8fabee35` changes the file +19/−12 (boot-marks/padd-protocol key
extraction, `clearMediaState`→`clearNanoState` also clearing
`sys.gammaos.nano.screenoff`); no finding below is affected, and that
change fixes a stale-screenoff instance of the class in Medium 4. PR #164
(`af0ddc04`) does not touch the file.

Deduped against PR #160: the critical "any game/port/browser can set
root's SSH password, factory-reset, or apply an unsigned OS update via
unauthenticated `sys.thimsy.session.request`" (laptop pass) is **not**
re-raised; Medium-high 3 and parts of Medium 4/8 are scope extensions of
it. Also cited, not repeated: key-only SSH default password, unsanitized
`device.json` family → root-sourced shell path (see Medium-low 4 for the
sibling in this file), generic silent-success class, and the e2e-test
review's tick-before-epoll / stale-`padd.pid`-adoption / verb-coverage
gaps.

## Architecture verdict

The skeleton is the right shape and better than most of the tree:
single-threaded epoll + signalfd, pure cores (`core/Requests`,
`core/Supervisor`, `core/SleepPlan`, `core/PowerWatch`,
`core/DeferredWatch` — time injected, no syscalls), a module host that
isolates exceptions, fail-closed jail-then-drop spawn order, and
carefully reasoned deferred-done ordering. The weaknesses are in the
wiring TU itself: an anonymous ~50-method/~70-member god-object
(`:197-432`) holding volume/brightness/power/doze policy outside the
pure cores, so dispatch and its state interactions have only E2E
coverage (`Session.cpp` is in no unit-test target); every glob-registered
module gets the full `Services` surface (root `spawn`, `request()` for
any verb bypassing `RequestFilter`, forged `answer()`, store, `watchFd`)
with no per-module capability scoping; and the spawn seam is fail-open
root — a module that forgets `preExec` runs its helper as root in the
session namespace with the full inherited environment, bare argv[0]
resolved via inherited `PATH`. Recurring defect class: **one-way latches
and waits with no failure path, timeout, or identity pinning** —
shutdown, restart, fsck-kill, orphan-kill, and module children all
assume the first signal worked.

## Medium-high

### 1. Parked launches are never closed on power-off; parked+active game is never signalled
`power()` only calls `closeGame_` when `gamePgid() > 0` (`:1773-1782`),
but parking clears `sys.thimsy.game.pid` (`modules/Launch.cpp:1945,1391`),
so with only parked (frozen) launches behind Nano the session goes
straight to `finishShutdown()`: no stage ladder, no thaw/save/Quick-Resume
record, frozen processes get init's kill — contradicting Launch.h's "a
power-off closes them all." Same hole for an active launch in
Starting/Between. Worse, when parked launches *do* close,
`LaunchModule::closeGame` returns `parkedWait=7000` even if the active
game has no stage/dead channel (`Launch.cpp:1656-1691`); the Session
lambda treats any `wait>0` as "stage took the active close," sets
`closeWaitsForLaunch_`, and never runs `sup_.quitGame` (`:207-217`) —
tick waits the full 7 s and powers off with the active game never
SIGTERM'd. The `Ms` return conflates two different waits.
`WaitingForReplace` also calls `ctx.launchEnded()` reentrantly (clearing
`closeWaitsForLaunch_`), after which the lambda sets it back to `true`.

### 2. Failed `poweroff`/`reboot` is silent and wedges shutdown forever
`finishShutdown` ignores `spawnChild`'s result (`:1786-1797`) and
`Role::Tool` reap is a no-op (`:2196-2197`), so fork failure, exec 127,
or nonzero exit is never logged or retried. The request was already
answered `ok` (`:2017-2021`), `sup_.shuttingDown()` latches (`power()`
early-returns thereafter, `:1768`), Nano/game may already be closed, and
no deadline remains. Only rescue is a fresh 7 s hold → guard → 60 s
emergency power-off. Concrete new instance of the filed silent-success
class, on the most safety-critical verb.

### 3. Extension of the unauthenticated-request critical: scope and side channels
Gating the three cited verbs would not close this. Built-ins are equally
unauthenticated (`core/Requests.cpp:15-27`): `poweroff`, `reboot`,
`sleep`, `quit-game`, `eject:<id>`, `take-ownership:<id>` (chown a
drive's top folder to `nano` + remount writable), `keep-read-only:<id>`,
`restart-nano`, `scrape`, `brightness:`, `volume:`; module verbs add
`launch`/`next`, `wifi:`/`bt:`, `set-time:`, `perf:`, `usb…`,
`dual-main:`, `leds:`, `reboot:safe`, pad-shell, shader-compile. Two
side channels bypass the request key entirely: `sys.powerctl`
(`:105`, `Requests.cpp:182-195`) and `sys.gammaos.nano.scrape_run`
(`:106`, any non-empty value spawns the scraper). A third trigger,
`sys.thimsy.nano.first_frame=1`, runs deferred services (rcD: SSH,
drives, first-boot) with no check Nano is running
(`core/Supervisor.cpp:188-195`), defeating the ordering
`kKeyDeferredDone` exists to provide. `RequestFilter` is dedup, not
replay protection (unnumbered always accepted; numbered replay by
incrementing seq), and there is no rate limiting anywhere in dispatch.

### 4. Killed fsck is forgotten immediately; second fsck/mount can run concurrently
`KillFsck` (`:1350-1362`) SIGTERMs the group, then erases
`fsckPids_`/`fsckPidFiles_` and unlinks the pidfile with no wait and no
SIGKILL escalation. The volume core can emit a fresh `Fsck`/`Mount` for
the same dev in the same action list, and `runVol` executes sequentially
— so the new check/mount starts while the old repairing
`e2fsck -p`/`fsck.exfat` may still be writing. Two concurrent repairing
fscks, or fsck under a mount, is a filesystem-corruption risk; a fsck
ignoring SIGTERM is never escalated.

### 5. `restartNano` has no kill escalation and can restart over a running game
Restart is a single SIGTERM to Nano's group (`core/Supervisor.cpp:218-235`,
executed `:1276-1281`): no SIGCONT, deadline, or SIGKILL (unlike
`quitGame`). A Nano ignoring SIGTERM, SIGSTOPped by a same-uid game, or
wedged — the usual reason to restart it — never restarts;
`jailRestartPending_` (`:930-943`) also stays set, so `checkNanoJail`
never retries and a late-eMMC node stays unmasked in the wedged Nano.
Separately, `nanoExited` gives `restartRequested_` precedence over both
`gamePid > 0` and a pending launch: Nano respawns while its game holds
the card, or a pending session launch is dropped (Launch module rescued
only by its 5 s timer answering a misleading "Nano did not exit" after
Nano already restarted). Only `launchActive_` is guarded.

## Medium

### 6. No shutdown/quit gate on requests, module ticking, or the epoll batch
`handleRequest` (`:2009-2092`) never checks `sup_.shuttingDown()` or
`quit_`: during the up-to-7 s game-close wait (and after
`finishShutdown`, until init kills the session) `sleep` can suspend
mid-shutdown and module verbs still start work — `update:` apply,
`factory-reset` (flag written, its reboot swallowed by the latch,
answered `ok`), `debug:set-password`, `pad-shell`, `wifi:/bt:`,
`shaderc`. `tick()` runs `modules_.tick()` after the shutdown poll
(`:2250-2276`), so a due timer can start work in the tick that finished
shutdown. `loop()` processes the whole epoll batch after `onSignal`
sets `quit_` (`:2298-2372`), and `modules_.stop()` runs *before*
`sup_.shutdown()` (`:2375-2376`), so stop-callback reentrancy acts on a
not-yet-shutting-down supervisor. `Context::spawn/request` have no
stopped guard (`core/Module.cpp:133-145`), unlike
`setTimer/watchFd/holdNanoForLaunch`.

### 7. Stale/forged `shutdown_started` disables orderly and forced power-hold
`shutdownUnderway()` trusts two props (`:1811-1815`) never cleared at
session start. A respawned session after a failed power attempt
(Medium-high 2) inherits `sys.thimsy.shutdown_started=1` with `sup_` not
shutting down: a 7 s hold yields only Guard, the 12 s Forced step never
fires, and the user waits ~67 s for emergency power-off with no game
save. Any game can pre-set either flag to the same effect without a verb.

### 8. Session stop orphans module/scraper children; respawn can double-run an update
Loop exit SIGTERMs only Nano/Scrape/Fsck groups, waits ≤2 s for Nano
only, no SIGKILL escalation, no wait for the rest (`:2374-2392`). Update
has no `stop()` (apply child orphaned; respawned session can start a
second `thimsy-update apply` concurrently — no lock found), Radios
`stop()` answers the queue but doesn't kill the running script, Debug
`stop()` leaves password/D50ssh action children. Scraper TERM-without-wait
lets a respawn start a second scraper. Launch/PadShell/ShaderCompile do
kill theirs — the inconsistency is the finding. An orphan scraper from a
previous session is likewise never adopted/killed at init while
`init.svc…scrape` is set `stopped` (`:1034`).

### 9. Lost-event overflow has no resync, yet deferred-done asserts completeness
Inotify `IN_Q_OVERFLOW` is silently dropped (`:2305-2320`): a lost
request/first-frame/module key change is never re-read. Netlink
`ENOBUFS` is swallowed in `io/Netlink.cpp:29`, but `drainUevents()`
returns void (`:2134-2139`) and both deferred paths then set
`sys.thimsy.boot.deferred_done=1` (`:2188-2194`, `:2231-2240`) — exactly
the key whose contract is "the list already holds what rcD announced."
A lost D60firstboot games-drive announcement seeds Nano empty with no
coldplug rescan on this path.

### 10. Evdev re-registration keyed by fd number; replugged keys can go permanently unread
`registerEvdev` (`:955-971`) diffs old/new fd *numbers*. `io/Evdev.cpp`
`scan()` closes a vanished node and opens the new one, normally reusing
the lowest fd: closing removed the epoll registration, but the number is
in both sets, so it is neither deleted nor re-added — power/volume/lid
dead until an unrelated set change. Same-name replacement coalesced
before the loop drains is worse: `scan()` keeps the stale fd, HUP/ENODEV
closes it, and no following uevent triggers a rescan. Fd watching
generally encodes no generation/owner (`:158-159,583-596`); a stale
watch surviving close+reuse misroutes events and makes re-add fail
`EEXIST` (mitigated today by ModuleHost ownership tracking).

### 11. Orphan cleanup proceeds without verifying death
`killOrphanNano` (`:892-905`) SIGKILLs only `-pid` (not `pid`, unlike
fsck), never waits again, and init spawns a second Nano; a non-group-leader
pidfile or D-state orphan means two Nanos contend for display/input.
`killOrphanFsck` (`:907-928`) proceeds to coldplug/mount after SIGKILL +
1 s even if the check is still alive — the concurrent-check/mount hazard
its comment claims to prevent. Identity is substring `cmdline` match with
a check-then-kill PID-reuse window; a missing `nano.pid` is plantable by
the nano uid in group-writable `/run/thimsy`.

### 12. Jail is a snapshot rechecked only for a running Nano
`checkNanoJail` returns unless `sup_.nanoRunning()` (`:930-943`). An
eMMC node appearing while Nano has exited for its game, or during a
session launch (`launchJail:600-605` snapshot), propagates into that
game's namespace unmasked for its whole life. The scraper gets no jail
at all, so a jailed same-uid game may reach the unjailed namespace via
`/proc/<scraper>/root/dev/…` subject to Yama/DAC. DAC on block nodes is
the backstop — defense-in-depth failure, but the jail exists precisely
to not rely on that.

### 13. Init ordering: modules start before shared `/`, mounter, node policy, orphan cleanup
`startModules()` (`:1048`) precedes `mount(MS_SHARED)`, `mounter_`
creation, `applyNodePolicy()`, and `killOrphanNano/Fsck`. A module
holding Nano in `start()` (Charge) synchronously spawns before any of
those exist: `launchJail` computes with `rootShared_=false`, the charge
program spawns as root with no jail/drop, and an orphan Nano is still
alive while it starts. `holdNanoForLaunch` has no "session ready"
precondition.

### 14. Unbounded request value + unbounded unrotated logs → tmpfs fill
`parseRequest` (`core/Requests.cpp:157-179`) imposes no length cap; the
store's 91-byte limit is API-only and the key file is `0660 root:nano`,
so a nano process writing the file directly makes the root session
read/cache the whole value and log it in full on parse failure.
`Session::log` (`:456-469`) appends forever, no rotation/cap/rate limit,
to tmpfs `/run/thimsy/log/session.log`; padd/scrape/fsck/deferred/tools
logs likewise. Spam fills `/run` (breaking props/mounts) or OOMs the
session, which respawns and re-reads the planted value. `log`/`kmsg`
pass embedded newlines/ESC unsanitized — forged log lines and terminal
escapes. `loadGpuEnv` logs every gpu.json env value into world-readable
`session.log`.

## Medium-low

15. **Suspend failure treated as wake, no retry/backoff.** Failed
`/sys/power/state` write is logged and `runSleep` runs full wake steps,
publishes `awake` (`:1900-1905,1985-2007`); transient `-EBUSY` leaves
the device awake in a pocket after the user was answered `ok`, and
repeated requests repeat Wi-Fi stop/start + hooks + sync.
16. **Unbounded root spawn/queue from repeatable inputs.** Every volume
step spawns a root `amixer`, no coalescing/cap/timeout (`:1663-1671`);
`followVolumeOutput` does an fsynced persist write + amixer per audio
key flap, defeating flushPersist coalescing. Radios' pending queue is
unbounded, each entry up to 30 s serial script time. PadShell/
ShaderCompile/Update show the intended caps.
17. **Single thread + blocking steps starve the power watch.** Sleep/wake
hooks run via `runWait` (10 s/5 s); `io/Proc.cpp` SIGKILLs on timeout
then blocking-`waitpid`s, so a D-state child hangs the loop indefinitely
despite the timeout. During any block `runPowerWatch` cannot run; 7/12 s
hold points slip. Module-step <1 s contract is unenforced.
18. **Deferred marker written before rcD spawns.** Marker first, spawn
second, marker-write failure ignored (`:1263-1274`): crash in between
skips rcD for the boot (SSH/network/swap/firstboot silently absent,
deferred_done set after give-up); failed marker write re-runs rcD on
respawn. Stale `first_frame=1` also runs deferred services while Nano is
held for the charge screen, contradicting Supervisor.h's contract.
19. **`addFd` ignores `epoll_ctl` failure.** Signalfd/inotify/uevent/
padd/game pidfd registrations can silently fail (`:945-951`);
`WatchGame` falls back to polling only when `pidfdOpen` fails, not
registration — Nano held forever for a game whose exit never arrives;
adopted padd death never noticed. Module `watchFd` does check.
20. **Persist-file watch armed once, never retried; store writes ignored.**
If `/storage/.config/thimsy` doesn't exist yet (first boot) or is
remounted, the inotify watch is on a dead/absent inode forever
(`:643-649`); mount success doesn't re-arm it. `store_->set` results are
discarded at state transitions throughout (first_frame, deferred_done,
scrape svc, volumes serial, app/media clearing) — tmpfs-full leaves Nano
waiting on stale keys with no log line.
21. **`quitGame` single kill slot overwrites and can be postponed forever**
(`core/Supervisor.cpp:206-216,256-260`): a second quit for a different
pgid discards the first group's pending SIGKILL; repeated quit for the
same pgid resets the deadline, so <3 s spam postpones SIGKILL
indefinitely. Delayed SIGKILL targets a bare pgid, no identity check.
22. **Unsanitized family/boot-disk from nano-writable-dir files** via
blocking unbounded `readFile` (`:663-670,721-730`): sibling of the filed
device.json-family finding. Needs S00base/S01props files absent plus
respawn, or malformed `install.json` family — then planted FIFO hangs
session start, huge file OOMs, traversal family points the root Perf
hook at a nano-written script, spoofed `BOOT_DISK` misclassifies drives.
Contrast the keep-read-only list: capped/regular-only/no-follow.
23. **Nano rlimits inherited by Nano-launched games.** RTPRIO 80,
nice −20, unlimited memlock (`kNanoLimits`) pass to games while root
session/padd run `SCHED_OTHER` — a buggy/malicious port can FIFO-starve
power/quit handling. Launch-module games get no such limits; inconsistent
seam. Ambient capabilities are never cleared in `becomeUser`/`dropToUser`
(only the root-retaining branch does); group resolution trusts
`/etc/group` names while uid/gid 1000 is hardcoded elsewhere — a
users.table change desynchronizes silently.

## Low

- Stale identity: `paddPid_` never cleared on padd reap/pidfd exit (pid
  reuse makes `gamePidAllowed` reject the real game); `guardPid_` never
  reset; doze wake SIGCONTs a pgid captured at doze time with no
  revalidation; `gamePgid`/delayed quit signal bare pgids, `WatchGame`
  pidfd-opens a bare pid — exit+reuse window signals/watches an unrelated
  group. Epoll batch can dispatch a stale fd event after close+reuse in
  the same batch.
- Doze has no lease timeout (hung scraper/update holds screen-off/game
  stopped indefinitely; power wake still works). Debug password/D50ssh
  children have no timeout — hang wedges the deferred answer forever.
  FactoryReset skips its tmpfs guard if `/proc/mounts` is unreadable.
- Fail-open setup: `linkHeartbeatDir` logs `ownDir` failure but still
  creates `/dev/nano` pointing at the unowned/possibly-planted directory;
  `ownRunDirs` failures only log. `adoptMounts` accepts mountpoint id
  `..`/`.` from mountinfo into `media_rw/<id>` paths (needs pre-existing
  root mount).
- `Session.cpp:50` includes `modules/Launch.h` solely for
  `kNanoUid/kNanoGid` re-exports of `core/Accounts.h` — core wiring
  coupled to a removable module's header. Nano identity sources
  inconsistent: gid from `/etc/group` in `ownRunDirs`, hardcoded 1000 in
  `nanoLogOwner`/`nanoCredsLogged`. `~Session` closes `epfd_`/`logFd_`
  before `modules_` is destroyed, contrary to its comment; `evdevFds_`
  never closed. Adopted padd gets crash backoff if it dies within 30 s
  of a session respawn, however long it had run.

## Refactors, in leverage order

1. **Authenticate the request surface as one boundary** — per-boot token
   or socket peer identity covering request key, `sys.powerctl`,
   `scrape_run`, and `first_frame`; rate-limit dispatch. (Fix order for
   the critical itself is already filed; this is its full scope.)
2. **Shutdown as a transaction with a failure path**: check
   poweroff/reboot spawn+exit, retry/escalate, gate requests/tick/batch
   on shutting-down/quit, clear `shutdown_started` at start, and split
   `closeGame`'s return into active-close-taken vs parked-wait.
3. **Kill-with-proof helper** used by fsck/restart/orphan/stop: TERM →
   deadline → KILL → wait, identity pinned by pidfd; module `stop()`
   contract requires killing spawned children, session enforces with a
   tracked-children sweep.
4. **Overflow resync**: inotify overflow → re-read watched keys;
   netlink ENOBUFS → coldplug rescan before deferred_done may assert.
5. **Spawn seam defaults**: drop/jail/env-scrub unless a module opts out
   explicitly; per-module `Services` capability scoping; log rotation/
   caps and request-value length cap at the store read.
6. Extract volume/brightness/power/doze policy from the god-object into
   pure cores like Supervisor, so dispatch gets unit tests.

## Checked / cleared

Verb parsing (built-ins win, shadowing refused, longest-prefix, digit/
length checks making `std::stoi` safe, volume-id charset, seq cap,
printable-ASCII module bodies, `doneValue` truncation); `gamePidAllowed`
+ `gamePgid` group checks (root/session/padd/Nano not signalable via
planted game pid); Supervisor backoff/launch-loop/deferred-once/deadline
consistency; env construction (`Env` dedup/validation, ALSA_CARD not
smugglable via gpu.json, proxy printable-checked and applied last);
`main.cpp` arg handling (fake-hw requires root, operator-only flags);
run-dir modes/sticky-bit reasoning, nano log no-follow helpers
(`O_NOFOLLOW|O_NONBLOCK`, no root-created log in nano's folder);
`holdNanoForLaunch` refusals; SpawnNano jail-as-root-then-drop order,
fail-closed 126, id verification, `no_new_privs`, fixed supplementary
groups; `applyJail` slave propagation/RO masks/CAP_MKNOD drop; node
policy (char-only, setuid modes rejected, `..` rejected, unknown
user/group refuses); volume fsck tool selection constrained, serial ids
hex/UUID-shaped before paths, mount nodev/nosuid/noexec; children/
module-exit callbacks registered before reap, erased before invocation;
fsck job ids monotonic; guard setsid + signal unblocked; signalfd mask +
child unmask; PowerWatch release/resume; DeferredWatch give-up clamp,
BOOTTIME/MONOTONIC split; sleep-step rank clamping; keepDark brightness
preservation; flushPersist coalescing; tick deadline (60 s cap);
module exception isolation; WriteBuffer validation; FactoryReset durable
flag ordering; deferred breadcrumb dir root-owned 0755.

## Gaps

No device/host run, no code executed, no crafted-prop PoC; dedupe by
report text against prior PR #160 docs. Module internals reviewed only
where Session.cpp's contracts reach into them.
