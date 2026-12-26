# Adversarial review: `linux/src/thimsy-session/src/io/ShareIo.cpp` (693 lines)

Reviewed at queue base `373eaef6`. The file and `ShareIo.h` are
byte-identical at linux-next tip `b7f38abd`, so every finding stands at
tip. Review only, no fixes.

Dedupe: the ShareMounts.cpp review (unmount outcome never reaching the
planner, adopted-mount identity by mount-point string, stacked mounts),
the share_mounts_test review (duplicate names, real ShareIo executing
nowhere, client lifecycle after "probed" untested end-to-end), and the
sharefs_test review are cited where they interact, not re-raised.
Consumers read: `modules/Shares.cpp`, `core/ShareMounts.cpp` (mount
calls, `clientProbed`, spool plan), `io/Proc.cpp` (spawn semantics).

Evidence: full read of the file, header, and consumers above. No build
or device run; the session Makefile's memory guard and the absence of a
device make the privileged branches read-only evidence, which is itself
the already-filed test gap. Behaviour claims below are by construction
from the code paths named.

## Verdict

The shape is right and the careful parts are real: the kernel attempt
runs in a child so the session thread never waits on a dead server, the
FUSE client is dropped to nano with no groups and no-new-privs before
exec, the spool folder is made no-follow and handed over by descriptor,
the password travels by pipe and is redacted on the fake path, and a
cancelled probing client is never mounted for. The weaknesses are in
failure reconciliation: several paths record the *intended* state
(detached, mounted, root-ready) before, or instead of, the outcome, and
two session-thread reads trust the client to stop talking.

## Medium-high

1. **`unmount` detaches the client before the unmount succeeds, and
   `startClient` ignores a failed leftover unmount.** `unmount`
   (`:383-405`) flips every Mounted client at the mount point to
   Detached, then calls `umount2`. If that fails (anything but
   EINVAL/ENOENT), it returns false — but the phase stays Detached, so
   when the client later dies, `clientExited` (`:673-675`) reports
   nothing: no `lost`, no remount, and the planner (which already
   forgets unmounts, per the ShareMounts review) believes the share is
   up over a dead FUSE mount until the next config/network/sleep
   transition. The mirror image is in `startClient` (`:501-507`): a
   leftover mount is taken down with the result discarded into an
   unread `err`, and probing proceeds regardless; if the detach
   failed, `mountClient` stacks the new mount over the old one, the old
   client keeps serving the underlying mount in Detached, and a later
   single unmount resurfaces it. Lazy detach rarely fails, but this is
   exactly the failure the phase machine exists to report, and both
   paths convert it into silence.

2. **`fdReady` drains the status pipe without a bound on the session
   thread.** The read loop (`:419-437`) runs until EAGAIN/EOF; the
   stored text is capped at 4 KiB, but the loop is not. A client that
   keeps writing — a bug, or the nano-uid client compromised through
   the server data it exists to parse — keeps the session's loop in
   `fdReady` indefinitely: no timers, no keys, no watchdog progress
   from this thread, for as long as the writer sustains the pipe.
   The non-blocking flag that the loop's termination depends on is set
   with an unchecked `fcntl` (`:540`); if that call fails, the first
   `read` blocks the session thread outright. A per-call byte/iteration
   budget (the first line is all that matters) and checking the fcntl
   are the missing halves of an otherwise careful cap.

## Medium

3. **`prepareRoot` accepts any mount at `/mnt/shares`, and reports
   success when making it shared fails.** The already-there check is
   `mountInfoHas` alone (`:316`): a bind mount, a private tmpfs from a
   previous session, or anything else at that path is accepted as the
   shares root, with no check of fs type, mode, size, or propagation.
   On the fresh path, an `MS_SHARED` failure is only logged (`:327-331`)
   and `prepareRoot` still returns true, so the module marks the root
   ready and mounts proceed — into a namespace Nano's slave jail may
   never see, which presents as shares that mount successfully and
   show as empty folders. (Adopted-share identity by path is the
   ShareMounts finding; this is the root mount itself, and the
   propagation half is new.)

4. **`mountClient` failure leaves the client running and the slot
   retryable over it.** On mount error (`:629-637`) the phase becomes
   Done, the go pipe closes, and `done(false)` is reported — but the
   client is never killed. It is expected to end on go-EOF; if it
   hangs instead (it has just been talking to a network server), it
   stays in `clients_` with its status pipe watched, the planner's
   backoff retry starts a second client for the same slot, and both
   share the slot's spool folder and the same `watchFd` id
   (`kStatusFdIdBase + slot`). The same unchecked-success shape is on
   the success path: the `go` write's result is discarded (`:638-640`)
   and `done(true)` reported even if the client died between "probed"
   and the mount — recoverable via `lost` on reap, but the mount is
   briefly published dead and the attempt counted a success.

5. **Mount-point identity is `mkdir` + EEXIST everywhere.** The kernel
   attempt (`:207`), `mountClient` (`:615`), and `unmount`'s `rmdir`
   all accept whatever already sits at `/mnt/shares/<name>` without an
   `lstat`. `mount(2)` and `umount2` follow a symlink mount point, so
   a link planted at the slot's folder redirects the mount (or the
   unmount) outside the shares root, and the failure-path `rmdir`
   silently leaves the link for the next attempt. Planting one needs
   write access to the root-owned 0755 tmpfs, which nano does not
   have — but finding 3's accepted-foreign-root is precisely a root
   whose writability was never checked, and the spool path in this
   same file shows the no-follow discipline the mount point lacks.

6. **`stopClients` is SIGTERM-only, and the destructor does not stop
   clients at all.** `stopClients` (`:439-447`) terms each group and
   marks Done; a client that ignores or outlives SIGTERM keeps its
   mount serving past session stop, with no SIGKILL escalation and no
   wait. `~SystemShareIo` only closes descriptors: the spawn exit
   callback captures `this` (`:586`), so destroying the ShareIo while
   a client is still unreaped leaves the Context holding a callback
   into freed memory if it reaps afterwards. The module's stop path
   calls `stopClients`, which narrows this to teardown ordering, but
   nothing in the type enforces it.

7. **`resolveHost` commits to one address.** It takes the first IPv4
   answer (or first answer) and discards the rest (`:150-173`); the
   mount calls then vary only protocol version, never address, so a
   name whose first A record is dead while a second works retries the
   dead one through every backoff rung. `AI_ADDRCONFIG` also filters
   families by configured addresses, and an IPv6 zone id is dropped by
   the `inet_ntop` round-trip, so a link-local server addressed by
   zone resolves to an unscoped address that cannot route. No
   per-address attempt exists to fall back to.

8. **`readFile` returns a prefix as success.** A read error after some
   bytes breaks the loop and returns true (`:57-70`), and the read is
   unbounded. Its one caller is the attempt child's already-mounted
   check: a truncated mountinfo reads as "not mounted" and the attempt
   stacks a second mount over the first — the outcome the check's
   comment says it exists to prevent. Kernel-generated mountinfo
   makes this hard to trigger, but the helper's contract is the
   opposite of its caller's need.

## Low

- `appendLog` (`:242-249`) opens the shares log with plain
  `O_CREAT|O_APPEND` — following links, blocking on a FIFO — where
  `Proc.cpp`'s `openLog` carefully uses `O_NOFOLLOW|O_NONBLOCK` and a
  regular-file check for the same directory tree. `/run/thimsy/log`
  is root-owned 0755, so planting needs more than nano; the
  inconsistency is the finding.
- The password pipe write (`:531-539`) is synchronous before spawn
  and its short-write break is silent. It is safe only because the
  stored form caps the password at 45 bytes (91-char prop, hex);
  nothing in this file enforces or checks that bound, and a partial
  write would surface as a misleading sign-in failure.
- `fuseClientAvailable` (`:407-410`) is `access(X_OK)` as root plus
  `/dev/fuse` readability as root: any execute bit on any file type
  passes, and neither the spool root's writability nor the client's
  ability to run as nano is established until an attempt fails.
- The client inherits the session's environment and working directory
  (spawn merges `environ`; `becomeNano` drops uid/gid/groups and sets
  no-new-privs, but sets no rlimits and clears no variables). Same-uid
  as Nano, so the exposure is bounded, but a root session's
  environment is not a considered hand-off.
- Intermediate spool directories keep whatever mode/owner they already
  had (`openDirsNoFollow` only fixes the final folder); only the leaf
  is 0700 nano. The spool root is under `/storage/.cache`, which the
  data-partition editing the comment worries about can also reach.
- `network()` builds `/sys/class/net/<iface>/operstate` from
  route-file text without validating the interface name; a crafted
  name reads a different file's first line, compared only against
  up/down, so the impact is a wrong network verdict, not disclosure.
- `cancel` signals `-pid` trusting the spawn's setsid; correct for
  both attempt kinds today (default `newSession`), but the kernel
  attempt never sets it explicitly, so the group-kill contract rests
  on a default in another file.

## Cleared

- Cancelled-probing never mounts, even if "probed" is read before the
  exit is reaped (`cancelled` flag, CU-WEBDAV-14).
- Spool creation: no-follow per component, `..` refused, owner/mode
  set on the descriptor, done as root before the uid drop.
- `becomeNano` verifies uid/gid after the drop and sets
  `PR_SET_NO_NEW_PRIVS`; `placeFds` copies to high numbers first so
  target/source overlap cannot clobber.
- Password never in argv or log; fake-hardware mount data redacted;
  log lines carry host/source only, and config validation rejects
  newlines in the fields that reach them.
- Attempt child logs with `write(2)` before `_exit`; exit codes map
  through `exitCodeFor`/`resultFromExitCode` rather than raw errno.
- Status text storage is capped and `clientProbed` requires a whole
  `probed` line, so a partial or embedded token does not mount.

## Gaps

No device run, no build: the privileged branches (tmpfs root,
`MS_SHARED`, kernel `mount`/`umount2`, FUSE mount on a real
`/dev/fuse`, spool chown, uid drop) were read, not executed — the
already-filed coverage gap. Whether Nano can write anywhere that
makes findings 3/5 reachable on a shipped image, and the session
teardown order behind finding 6, were not verified on hardware.
