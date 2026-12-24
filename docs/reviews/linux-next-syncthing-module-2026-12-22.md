# Adversarial review: `linux/src/thimsy-session/src/modules/Syncthing.cpp`

Reviewed at queue base `373eaef6` (661 lines). At current linux-next
`fe5b0e7a` the file grew +105/−16: the daemon gets its own uid/gid
plus the library group, launch views of what it syncs, program folders
covered, and a restart when a new drive appears. Those close the
same-uid and stale-drive-view parts below; everything else stands at
tip. Review only — no fixes.

Deduped against prior reports: NanoMenuSyncthing (worker lifecycle,
pending-label traversal, web-GUI rebind — the daemon side here is a
different mechanism), the same-uid property/session surface (main
review), ShareIo/ShareMounts mount reconciliation, and the bare-pid
identity findings in NanoMenuSystem/rescue (the leftover instance
below is distinct: it SIGKILLs a process group). Evidence: static
review of the TU, `Syncthing.h`, `io/RunPaths.h`, `io/Privileges.h`,
`io/Proc.cpp` spawn/log, `syncthing_test.cpp` (18 tests), S00base's
ownership of `/run/thimsy/log` and `/storage/thimsy`, and the base→tip
diff. No build, device, daemon or mount-namespace run.

**Verdict:** the supervision state machine is careful — backoff,
planned-exit handling, restart key reset, leftover stop before start,
log trimming, descriptor-based home ownership, trusted run folder,
no-follow pid file. The weaknesses are identity and verification at
the edges: the pack that root mounts and execs is unauthenticated and
nano-writable, "running" is published on spawn rather than on the
daemon answering, permanent failures retry forever as "starting",
and the leftover-daemon check trusts a pid plus a substring.

## Medium-high

1. **The pack is unauthenticated, nano-writable, and root mounts it.**
   `packPresent` (`:315-318`) is "regular file, non-empty" and
   `loopMount` (`:120-174`) opens whatever is at
   `/storage/thimsy/packs/syncthing.erofs` and mounts it as root in
   the child before the privilege drop, then execs
   `/usr/bin/syncthing` from it. `/storage/thimsy` is given to nano
   (S00base), so any game/port running as nano can replace the pack.
   At base the payload runs as nano, which bounds the gain to
   persistence plus the daemon's identity: the replacement inherits
   the home (device keys, API key, folder config) and is re-run on
   every enable, presenting as this device to its sync peers. At tip
   it is worse: the daemon runs as its own uid with the library
   group, so a replaced pack is code execution as a user the game
   otherwise cannot reach, with idmapped access to the home. Root
   also parses the attacker-supplied EROFS image in-kernel on every
   start. There is no hash, signature, owner or mode check anywhere
   in the path, and a swap between `packPresent` and `loopMount`
   (TOCTOU) can substitute a FIFO — `open(O_RDONLY)` on a FIFO blocks
   forever, the child never execs or exits, and the module sits at
   "running" (finding 3) with no start deadline. The old-kernel
   fallback (`LOOP_SET_FD`/`LOOP_SET_STATUS64`, `:148-161`) also
   drops the explicit `LO_FLAGS_READ_ONLY` and relies on the backing
   fd being read-only; the mount is `MS_RDONLY` either way.

2. **Sandbox keeps are bound by following links, unconfined.**
   `coverKeeping` (`:192-234`) opens each keep path with `O_PATH`
   following symlinks and recursively binds the target into the
   covered folder. Two keeps live in nano-writable territory:
   `/storage/.config/thimsy/localtime` is a link Nano itself rewrites,
   so a game can point it at any file (the settings store, another
   app's config, a key file) and that file is bound into the
   daemon's namespace at the localtime path, writable if the
   underlying mount and mode allow — the `/run/thimsy` cover runs
   afterwards and does not revoke an already-bound file. `kHome` is
   descriptor-checked in `prepare`, but its parent is nano-writable,
   so between `prepare` and the child's cover the home directory can
   be renamed away and replaced with a link to a wider tree, which
   is then bound in whole. `MS_BIND|MS_REC` also brings every
   submount under a keep along. The resolv.conf keep has the same
   shape (target confined only to "under /run/thimsy" by string
   prefix on the realpath, `:264-269`). Nothing re-checks that a
   keep's target is the kind of thing the cover meant to show.

3. **"Running" is published on spawn, and permanent failures never
   become "failed".** `startDaemon` (`:545-573`) publishes `running`
   as soon as fork succeeds — before the sandbox, the pack mount or
   exec, and with no readiness check that the daemon bound its GUI
   port or opened its database. A child wedged in `loopMount`
   (finding 1), a daemon stuck in DB migration, or one that lost
   the port to another process all read as running to Nano, whose
   REST calls then fail against a state that says otherwise.
   Conversely the failure paths that cannot heal — exit 127 (pack
   without the program), exit 126 (sandbox/mount refusal, e.g. a
   planted link in the home path), a `prepare` refusal — retry
   forever on the 60 s rung publishing `starting` with the problem
   text; only the missing-pack case publishes `failed`, and that
   one is never re-checked: if the pack appears while the switch
   stays on (card inserted, installer run), nothing re-evaluates
   until the switch moves. At tip the drive watcher restarts a
   running daemon on a new drive but still does not start a
   failed-for-no-pack one (`pid_ > 0` gate).

4. **Leftover identity is a pid plus a substring, and it kills a
   process group.** `leftover()` (`:391-398`) accepts any live pid
   whose `/proc/<pid>/cmdline` contains "syncthing" anywhere — an
   editor with a syncthing config open, a `grep`, a game whose ROM
   path contains the word. `signal()` (`:383-385`) then sends
   SIGTERM, and after 10 s SIGKILL, to `kill(-pid)`: the whole
   process group whose pgid equals that pid, which for a reused pid
   that is not a group leader is either nothing or an unrelated
   group. The pid file is root-written in a trusted folder, which
   narrows this to pid reuse after a session ends without the
   daemon dying — exactly the case the file exists for, over an
   unbounded time window. No start-time, uid, exe or pgid check
   (`io/Proc.h` even offers `processUid` and `pidfdOpen`, unused
   here). The mirror case: a leftover still alive after SIGKILL is
   logged and the module starts a second daemon anyway (`:507`),
   which then crash-loops on the locked database under finding 3's
   "starting" state.

## Medium

- **Stop is leader-exit, not group-empty.** `daemonEnded` fires when
  the session's child exits; `stopping_` clears and a restart starts
  a new daemon even if members of the old process group survive
  (helpers the daemon spawned, a wedged thread's process). The
  SIGKILL escalation is a single timer shot at the group; nothing
  verifies the group is gone before the next start, so the
  database-locked second-daemon loop is reachable without the
  leftover path. `stop()` (session ending) cancels the kill timer
  and only SIGTERMs, leaving escalation to the next session's
  leftover handling.
- **Slave propagation re-opens covered folders.** The namespace is
  made `MS_SLAVE` (`:279-282`), so mounts the session later makes
  under `/storage/.config`, `/run/thimsy` or `/dev` propagate into
  the daemon's namespace, past the covers. That is deliberate for
  drives under `/storage`, but it applies to the covered trees too:
  a share or gadget mount appearing under a covered path is visible
  to the daemon despite the cover's "only the home/pack" contract.
  At tip the launch views narrow `/storage`, but the covered-tree
  propagation is unchanged.
- **`readOnlyBind` accepts absence and follows links.** A missing
  path returns success (`:245`), so if `/sys` or a `/proc` control
  path is absent at sandbox time and appears later (propagation,
  above), it is unprotected. `stat` and `mount` both follow links,
  so `/storage/thimsy` as a link binds and read-only-remounts its
  target, whatever that is. The bind is non-recursive by design,
  which hides submounts — but also means a submount that propagates
  in later sits on top of the read-only bind, writable.
- **Environment and limits are inherited, not set.** `daemonEnv`
  adds HOME and STNODEFAULTFOLDER, but `io/Proc.cpp` spawn merges
  them over the session's whole `environ` — anything the session
  was started with (loader variables, tokens, debug flags) reaches
  a network-facing daemon. Scheduling is nice/oom/ioprio only: no
  CPU, memory, fd or disk quota, so a sync storm or a hostile peer
  folder can fill the data partition or starve a game of CPU
  despite nice 10; the log is only looked at every 10 minutes and
  then truncated to zero, so `/run` tmpfs growth between checks is
  unbounded and the diagnostic history is destroyed rather than
  rotated.
- **Restart/backoff arithmetic has soft spots.** A run of ≥60 s
  resets the failure count before incrementing (`:619`), so a
  daemon that crashes every 61 s restarts every 2 s forever with no
  escalation; planned exits (0/3) reset failures and restart in 1 s
  even when the user shut the daemon down from its GUI intending it
  to stay down (documented as Android parity, but the state never
  shows it). `evaluate` trusts `ctx.timerSet(kStartTimer)` as "a
  start is coming"; the restart key while a leftover is stopping is
  consumed and dropped (harmless only because evaluate runs after).
- **`makeDirs` accepts any existing name.** `EEXIST` is success
  whether the name is a folder, a file or a link (`:98-105`), and
  modes are not repaired on existing folders. For the home's parent
  and the log/mount folders this is mostly backstopped by S00base
  creating them root-owned, but `prepare`'s own contract ("the home
  0700, the run folder trusted") is only as strong as `ownDir`/
  `trustedDir` on the final component; `clearPid` unlinks by path
  with no `runDirIsOurs` check at all (`:411`), unlike `recordPid`.
- **Message shaping can mangle.** `fitProblem` cuts at a byte
  offset, splitting a multi-byte UTF-8 character in a localised
  `strerror` into invalid bytes for the store; `folderProblem`
  takes the text after the *last* `": "`, so a reason containing
  that sequence loses its head. Low impact, but these are the only
  diagnostics Nano shows.

## Checked / cleared

Backoff table and planned-exit codes match the header; restart key
is reset before acting so the next 1 is a change; switch-off during
backoff cancels the start timer; switch-on during stopping restarts
after the stop; home ownership/mode is set on a no-follow descriptor
and a link there is refused; run folder must be trusted before the
pid file is written or read; pid file open is `O_NOFOLLOW`; pack
mount is read-only/nosuid/nodev in a private namespace and the loop
device is autoclear; `/dev` shows only the five Go nodes; log open
in Proc is no-follow/non-blocking with a regular-file check. The 18
tests pin the supervision state machine well through the fake io —
but the entire system side (sandbox, loop mount, covers, leftover
identity, pid/log files) has no test at all, which is where every
finding above lives.

## Refactors, leverage order

1. Authenticate the pack before root mounts it: hash/signature
   pinned by the image (or owner/mode the daemon's uid cannot
   write), opened `O_NOFOLLOW|O_NONBLOCK` and fstat-checked as the
   same regular file `packPresent` saw; a start deadline so a
   wedged child is killed and reported.
2. Confine keeps: resolve each keep's target and require it under
   the intended root (zoneinfo for localtime, the home itself
   re-opened by descriptor from prepare), bind non-recursively
   unless submounts are meant to come.
3. Publish `running` on readiness (GUI port answering or the
   daemon's own ready signal), `failed` for unhealable exits after
   a bounded number of retries, and re-evaluate the no-pack state
   when drives change.
4. Leftover identity by pidfd + start time + exe/uid, signal the
   pid not the group unless pgid is verified, and do not start a
   second daemon while a leftover lives.
5. Stop means group-empty (poll `kill(-pgid, 0)` / pidfd), clean
   environment allowlist for the daemon, and resource limits
   (memory/CPU/log rotation instead of truncate-to-zero).

## Gaps

Static review only: no build, device, daemon or namespace run;
propagation and bind-remount semantics are as documented for
mount namespaces, not observed on the image; whether games can in
fact write `/storage/thimsy/packs` on a shipped card is from
S00base's ownership lists, not a device check; Syncthing's own
behaviour (DB lock exit code, helper processes, GUI readiness) is
taken from the header comments; dedupe by prior report text.
