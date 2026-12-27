# Adversarial review: `linux/src/thimsy-session/src/io/UsbIo.cpp`

Queue base `373eaef6` (524 lines). At linux-next tip `3f3bc53d` the file
differs by three lines only (an `MS_RDONLY` cast for newer glibc, and
`unbindSlot` no longer logging ENOENT); every finding below stands at tip.
Review only — no fixes. Deduped against the `UsbGadget.cpp`,
`usb_gadget_test.cpp` and `usb_test.cpp` reviews: slot identity across
remounts, kept-file rendering, adopt-over-live, act acknowledgement and the
fake's never-failing arms are cited where they interact, not re-raised.

## Verdict

The shape is right: one system-side TU behind the `UsbIo` seam, decisions in
`core/UsbGadget.cpp`, the run folder and slot root only used once
`trustedDir` says they are the session's alone, the published serial read
only as the session's own regular file, the responder jailed and dropped to
nano, the queue never `O_CREAT`ed by root, slot binds remounted
nosuid/nodev/noexec. The weaknesses are identity and success honesty at the
joins: a bind is made onto whatever is there from whatever is there, a
mount point's existence is taken for the mount the code meant to make,
several entry points skip the trust check `prepare` performs, and
`debugLink` records success before doing the work.

## Medium-high

### 1. `bindSlot` never checks the source is the drive

`bindSlot` bind-mounts `fill.path` onto the slot folder without checking
that the path is a mount point, a directory, or the filesystem
`volumes.json` named — although `isMountPoint` exists in this same file
and is used for FunctionFS and the slot root. The fill comes from a table
snapshot: `startResponder` binds every filled slot from the table as last
read, and `applyDrives` binds on a volumes change. A drive unmounted
between the snapshot and the bind (eject racing a cable plug, a volumes
update the module has not seen) leaves the empty mount-point directory
under `/storage`, and the bind succeeds read-write onto it. The computer
then sees an empty drive and can write files into the underlying
directory, where they are hidden when the real drive next mounts over it —
and the responder's config names the slot as that drive throughout. A
path replaced by a different filesystem at the same mount point binds
just as silently; nothing compares `st_dev` or any identity the volume
layer published.

### 2. Binds stack, and `unbindSlot` failure is invisible

`bindSlot` also never checks whether the slot folder is already a mount
point. `unbindSlot` is `void` and only logs a failed `MNT_DETACH`, so the
module clears its `bound_` record and the next `bindSlot` for a changed
drive stacks the new bind over the old one. Every later single detach —
`unbindSlot`, and `releaseSlot`'s plain umount on eject — removes only
the top layer: the previous drive resurfaces in the slot folder, still
shared into the responder's namespace, after the module believes the
slot is empty or ejected. The same stacking happens if a previous
session's binds survived (adopt seeds `bound_` from the kept file, but a
kept file that under-reports the binds — the rendering gaps already
filed — leaves layers nobody detaches before the next bind). Nothing in
the TU detaches until the folder is not a mount point, or refuses to bind
over an existing mount.

### 3. A mount point is taken for the mount that was meant

`makeSlotRoot` returns success the moment `isMountPoint(root)` is true,
without checking that the sixteen slot folders exist, that the tmpfs is
read-only, or that its propagation is shared. Its own construction is
four steps (mount, mkdirs, remount read-only, `MS_SHARED`), so a session
killed between any two leaves exactly the state the next `prepare`
accepts: no slot folders (every `bindSlot` then fails), a writable slot
root, or a private tmpfs whose binds never reach the responder's slave
namespace — the computer sees empty slots while the module reports a
connection. `mountFfs` has the same shape: any mount at `kFfsDir` is
accepted, including one made with different `uid=`/`gid=` options (a
`kRunAsNano` change across an update and session restart), so ep0 stays
root's, the nano responder cannot open it, and every connection fails at
bind with `prepare` reporting success each retry. `mountConfigfs`
likewise accepts the mere existence of `usb_gadget` under the configfs
path. In each case the check that exists (`isMountPoint`, `stat`) proves
something is there, not that it is what this code would have made.

### 4. The trust check is `prepare`'s alone

`prepare`, `liveConnection` and `clearLeftover` go through
`runDirIsOurs`/`trustedDir` before touching `/run/thimsy/usb` and
`/run/thimsy/mtp`. The other entry points that write or mount there do
not: `startResponder` `makeDirs(kRunDir)` and writes the config, log and
pid file by path; `writeKept` and `debugLink`'s udhcpd.conf do the same;
`bindSlot` mounts onto `slotPath(slot)` without re-checking the slot
root. That would be only defence-in-depth if `prepare` gated them, but
the module logs a `prepare` failure and proceeds to bind slots and start
the responder anyway (`UsbModule::startResponder`). So the exact state
`trustedDir` exists to refuse — nano planted `/run/thimsy/usb` or
`/run/thimsy/mtp` as a link or its own folder first — is the state in
which root then writes `umtprd.conf` into a nano-writable folder (where
nano can swap the config between the write and the exec, including the
storages' read-only flags), writes the pid file there, and bind-mounts
drives onto paths under a nano-chosen target. The header's contract
("only a folder that is root's alone is used") is enforced at one entry
point and assumed at the rest.

### 5. `debugLink` records success before doing the work

`debugLinkUp_` is set from the argument before any `ip` call, config
write or spawn, and the early return makes the function idempotent on
that flag. Every failure after it — `ip link set up` failing, the
udhcpd.conf write failing, `udhcpd` failing to start — is logged and
then never retried while the gadget stays configured, because the next
call sees `up == debugLinkUp_` and returns. The module publishes the
debug state from `configured` alone, so USB Debugging reads "up" with no
address, no DHCP server, or no link, until an unplug/replug cycle. The
down direction has the mirror shape: the flag clears before the kill and
`ip link set down`, whose result is not even checked, so a failed down
leaves the address and server running with the state reading off. The
`ip addr add` result is likewise ignored beyond the EEXIST comment: a
real failure (the name now belonging to another interface, no such
device) is indistinguishable from the benign case.

### 6. udhcpd runs as root, unwatched, and is killed by group id from memory

The responder is jailed and dropped to nano; the DHCP server beside it
is spawned with a bare `SpawnSpec` — root, no jail, no `no_new_privs` —
parsing DHCP packets from the connected computer, the one network-facing
daemon in the TU with the most privilege. It is also the only child
spawned with no exit callback: nothing notices it dying (the link then
has an address but serves no lease, under finding 5's flag), and
`udhcpdPid_` is kept for the life of the link. The down path sends
`kill(-udhcpdPid_, SIGTERM)` with no `alive`/`cmdline` check of the kind
`liveConnection` and `clearLeftover` apply to umtprd, so a udhcpd that
exited and whose pid was recycled as another process group's id gets
that group SIGTERMed when debugging is toggled off or the cable leaves.
The log file path is also never made (`/run/thimsy/log` is created by
`startResponder`, not here), so a debug link brought up before any
responder start logs to /dev/null.

## Medium

### 7. A leftover responder is identified by a substring

`liveConnection` and `clearLeftover` accept a pid file's pid as umtprd
when `cmdline(pid)` merely contains `"umtprd"` anywhere. There is no
uid check (although `processUid` exists in `io/Proc.h` and the responder
runs as a known uid), no executable-path check, and no start-time check
against the pid file. After a session crash the pid can be recycled by
any process whose argv contains the substring — including one nano's
user started from a file named `umtprd` — and the session then either
adopts it as the connection (seeding slots, watching its exit, sending
it mount messages) or SIGTERMs its whole process group in
`clearLeftover`. `kill(-pid, …)` additionally assumes the pid is a group
leader, which is true of the session's own `setsid` spawn and of nothing
else the pid file might name after recycling; `stopResponder` makes the
same assumption for a pid whose exit the module may not have processed
yet.

### 8. `stopResponder` is fire-and-forget, `startResponder` assumes the old one is gone

`stopResponder` sends SIGTERM and returns; nothing waits for the exit.
`startResponder` then unlinks the message queue, overwrites the pid
file, and spawns a second umtprd against the same FunctionFS mount
while the first may still hold ep0 and the endpoints. The restart path
reaches this in one loop pass (unbind, stop, start) except in
UDC-cable mode, where the core inserts a delay for exactly this reason;
`clearLeftover` likewise kills a leftover and `prepare` plus a fresh
responder follow immediately. The visible symptom is a bind that stays
EBUSY past the 2 s window and a `failed:bind` back-off for a connection
that was only being restarted, and two responders briefly owning one
queue name: the old one's queue is unlinked under it, the new one
creates its own, and `send` cannot tell which generation it reached.

### 9. The message queue is whoever created `/umtprd` first

`send` opens the queue by name with no owner or attribute check, and
`startResponder`'s `mq_unlink` only clears the name at start. Since the
responder now runs as nano, a queue nano's user creates in the window
between the unlink and umtprd's own creation is indistinguishable by
ownership from the responder's: the session's `mount:`/`unmount:`
messages go to nano's queue, the responder either fails to create its
queue or shares the planted one, and slot changes silently never reach
the computer. A planted queue with a small message size makes every
`mq_send` fail EMSGSIZE, which `send` reports as `Error` and the module
logs and retries on every flush, indefinitely. The header's reasoning
for the unlink covers a root-made queue refusing the responder; the
nano-made queue is the same shape one uid over, and nothing here checks
`mq_getattr` or the queue's owner in `/dev/mqueue`.

### 10. `prepare` success overstates the gadget it made

Several writes are best-effort inside a function whose boolean the
module treats as "the gadget is as planned": the serialnumber write's
result is discarded entirely (no log, unlike `max_speed`), and when the
serial is empty the previous prepare's serialnumber is left in place, so
the host can be shown a stale unit identity; the NCM link's `unlink`
when debugging is off is unchecked, so a failed removal leaves NCM
linked under the MTP-only product id and class triple the same prepare
just wrote; and both function links are accepted on `lstat` existence
alone, never read back, so a link left pointing at a different function
instance (an earlier gadget layout surviving a session restart) is
kept. `max_speed` failure is at least logged, but a value the kernel
rejects and a missing attribute are the same log line, and the gadget
then runs at a speed device.json did not ask for with `prepare` true.

## Medium-low

- `writeText` is a single `write` with no EINTR/partial loop: a signal
  during a configfs or fake-file write fails the whole `prepare` (or
  truncates the pid/udhcpd files), where every other writer in the
  session retries. It also opens with `O_CREAT|O_TRUNC` on configfs
  attributes, which is harmless there and creates plain files on the
  fake tree, so the fake gadget's attributes exist whether or not
  configfs would have provided them.
- `makeDirs` treats `EEXIST` as success whatever the existing name is —
  a regular file or a link at a path component passes, and the failure
  surfaces later as a confusing write/mount error — and it follows
  links at every component, which is why the callers that care need
  `trustedDir` around it (finding 4).
- `releaseSlot` returns `Error` for ENOENT (no slot folder) where
  `unbindSlot` at tip treats it as nothing to detach; an eject against a
  gadget that could not be made is reported "stuck" and the drive is
  put back. `EINVAL` is read as "nothing mounted", which is also what a
  stacked bind's lower layer looks like from the module's side
  (finding 2).
- `udcExists` is a bare `stat` of the concatenated name: any file type,
  and a name containing `/` walks out of `/sys/class/udc` (the name is
  validated as a plain name in `gadgetFrom`, so this is the seam
  trusting its caller). `udcState`/`extconState` return "" for both
  "absent" and "unreadable", which the core reads as not-attached.
- The fake diverges where it matters for the findings above: fake
  `bindSlot` mounts nothing, so stacking and source identity cannot
  occur; fake `debugLink` spawns nothing and cannot fail; fake `bind`
  truncates a plain file, so EBUSY and partial-write shapes are
  unpresentable. The `usb_test` review filed the fake's never-failing
  arms; these are the specific behaviours that leaves unpinned.

## Cleared

- `prepare`/`liveConnection`/`clearLeftover` do gate on `trustedDir`,
  and `publishedSerial` refuses a link, FIFO or nano-owned serial file
  without opening it; the device-tree serial's trailing NUL is handled
  in `serialFor`.
- `ncmIfname` validates the kernel-reported name (length, printable, no
  `/`) before it reaches `ip` argv or the udhcpd config, and the
  instance-name-vs-device-name confusion is documented and handled.
- Slot remount flags (nosuid/nodev/noexec, read-only per drive) are
  applied on the bind remount, and a failed remount detaches the bind
  rather than leaving it with the source's flags.
- The responder spawn applies the jail before dropping privileges, with
  the log already open, and `send` never creates the queue as root.
- `bind` distinguishes EBUSY (descriptors not yet written) from other
  errors; `pause` recomputes the remaining time across EINTR.

## Refactors, in leverage order

1. One identity check per mount the TU makes or accepts: source is a
   mount point with the expected device before `bindSlot`, target is
   not already a mount point (or detach until it is not), and
   `makeSlotRoot`/`mountFfs` verify folders, read-only, shared
   propagation and mount options instead of existence — re-asserting
   them when they are wrong rather than returning success.
2. Move the `trustedDir` gate into the entry points that write or mount
   under `/run/thimsy` (`startResponder`, `writeKept`, `debugLink`,
   `bindSlot`), so a failed `prepare` cannot be proceeded past.
3. Make `debugLink` report or retry: set the flag only on success (or
   clear it on failure so the next poll retries), spawn udhcpd dropped
   to nano with an exit callback that clears the pid and the flag.
4. Identify a leftover responder by uid and executable (and group
   leadership) before adopting or signalling it; wait for a stopped
   responder's exit (pidfd) before unlinking its queue and starting
   the next.

## Gaps

Static review only: the file, its header, `core/UsbGadget.h`,
`modules/Usb.cpp` call sites and the `RunPaths`/`Proc` contracts were
read at base, the tip delta diffed; nothing was built or run, and no
device, configfs, FunctionFS, UDC or computer was exercised. Kernel
behaviour (configfs attribute writes while unbound, bind stacking and
detach order, FunctionFS mount-option ownership, POSIX queue ownership
in `/dev/mqueue`) is from the documented contracts and the tree's own
comments, not observed on hardware. Whether a drive can actually be
unmounted between the table snapshot and `bindSlot` in the shipped
volume flow, and whether the session reaps udhcpd generically (which
bounds finding 6's pid-reuse window), were assessed from call sites,
not traced through `VolumePolicy` or the session's child reaping.
