# Adversarial review: `linux/src/thimsy-padd/src/io/EvdevSource.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (442 lines). At linux-next tip
`e3bf46149` (OA-85, `ede1f1c15`) the mirror FF pass-through
(`ffUpload`/`ffErase`/`ffPlay`/`ffWrite`/`ffEraseAll`) is removed,
`companionOf`/`bootsBefore`/`usbInterfaceOf` and uniq/vendor/product
sysfs reads are added, and rumble gains a second buzz effect; the
discovery, open/hide, query, read, release and watch code is otherwise
unchanged, so findings stand at tip except where they name the removed
FF map.

Deduped against PR #160: the padd-main review filed the unbounded
per-fd drain, event-number reuse between `listNodes` and `open`
(grabbing/hiding the wrong device), `ffEraseAll` not called on the
normal shutdown path, and the press-between-`releaseHeld`-and-grab
window; the io-test review filed the unpresented device-facing half,
partial-record truncation in `readEvents`, malformed-sysfs parses
(`-1:-2` dev, `13:66junk`, unparseable bustype as bus 0, `atoi`
overflow in the sort) and `NodeWatch`'s `eventual` name. Those are
cited, not re-raised. What follows is what this file itself does with
identity and failure.

Evidence: the file and header, `PadClass`/`PadSpec`/`Rumble` contracts
and the `main.cpp` call sites read at base; tip diffed. A probe driver
compiled from a base extract (ASan+UBSan) against a socketpair and a
fake sysfs tree verified the shapes marked probe-verified below.

## Verdict

The centre is right: discovery through sysfs so a node an earlier padd
unlinked can still be found and privately recreated, classification
inputs read without opening nodes padd will not take, grab plus hide
so games see only the mirror, capability parse from the fd itself,
held keys released into the node before a keyboard grab, and a watch
that treats queue overflow as a rescan. Weaknesses are identity and
failure honesty at the joins: a node entry is assembled from
independent reads with fail-open defaults, `queryNode` reports success
with silently partial capabilities, several failure returns are
indistinguishable from "nothing to do", and "hidden" is a latch about
the past rather than a statement about the node now.

## Medium-high

### 1. `queryNode` succeeds with partial capabilities, and stale ones

Only `EVIOCGID` and the `EVIOCGBIT(0)` type bitmap can fail the call.
The `EV_KEY`, `EV_ABS`, `EV_FF` and `EVIOCGPROP` bitmap ioctls, each
per-axis `EVIOCGABS`, and `EVIOCGEFFECTS` all fail silently into empty
or missing entries, and the function still returns true — so a pad
whose key bitmap ioctl failed is taken with no keys, an axis whose
absinfo failed vanishes from the mirror, and a mirror can be offered
with `ffEffectsMax` never read. `caps->ffEffectsMax` is also never
reset: it is the one field not cleared, so re-querying into a reused
`SourceCaps` (the API is public and takes the struct by pointer)
keeps a previous node's effect count when the new node has no FF or
the ioctl fails. Probe-verified at the boundary: `queryNode` on a
socketpair returns false and leaves a pre-filled `ffEffectsMax = 99`
and key set untouched, so failure and partial success both leave the
caller's struct describing some other node. The identity strings have
the same shape: `ioctlString` returns `""` for failure, empty and
absent alike, ignores the returned length, and truncates at 255 bytes,
so name/phys/uniq identity (matching, mirror phys, companion checks
at tip) can silently be the empty or truncated form. `driverOf`
compounds it: the driver is read from sysfs by major:minor, not from
the fd, so a device unplugged and replaced under the same minor
between open and query attributes the new device's driver to the old
fd — and the driver decides the pad's code family (`padCodesOf`).
Its fixed `device/device/driver` topology also returns whatever
platform/serio/i2c parent driver sits two levels up for built-in
nodes, indistinguishable from the HID/USB-interface drivers the
comment promises.

### 2. A `NodeEntry` is assembled non-atomically, with fail-open defaults

`listNodes` reads `dev`, `name`, `phys`, `bustype`, three capability
bitmaps, `properties` and `realpath` as nine independent operations
on a path that hotplug can replace between any two of them; nothing
ties the reads to one device instance (no sysfs inode or input-device
identity is carried), so an unplug/replug during a scan can produce
an entry with one pad's name and phys, another's capabilities and a
third's major:minor — the classification, the cheap name match and
the private-mknod recreation then each act on a different device.
Absence defaults fail open in the safety-relevant direction:
probe-verified, a dangling `event3` symlink is still listed, with
empty name, major/minor 0, bus 0 and `isVirtual = false` — a uinput
node whose `realpath` fails (the one read that distinguishes padd's
own devices and ports' gptokeyb from real hardware) is classified as
real hardware, and only the empty capability sets save it from being
taken as a pad; `isKeyboardNode` (finding 5) has no such backstop
beyond the key bitmap. A missing `capabilities/key` file and a node
with no keys are the same entry. At tip the added uniq/vendor/product
reads inherit the same shape, and `companionOf`/`bootsBefore` decide
player placement from them.

### 3. "Hidden" is a latch, and the private-node path trusts its directory

`hidden_` is set true when the node was opened through the private
mknod (`viaPrivate`) or adopted, and `hide()` then returns true
forever without touching `path_`. But what was proved is only that
`/dev/input/eventN` was absent at open time: if udev/devtmpfs
recreates the public node afterwards (the same restart/hotplug churn
the private path exists for), the real pad becomes visible to games
alongside its mirror and `hide()` still reports success — the exact
double-input the hide exists to prevent. Probe-verified for the
adopted shape: `hide()` on an adopted source returns true having
unlinked nothing, whatever its path names. The recreation itself
trusts its surroundings: `makeDirs(privateDir, 0700)` accepts an
existing directory or symlink-to-directory at any mode (the mode is
only applied on creation), the temporary node name is the predictable
event name, and an existing file at that path is unlinked
unconditionally before `mknod` — in a shared or pre-created private
dir that deletes another padd instance's node or an unrelated file,
and the major:minor it recreates are taken from the entry without
verifying the opened fd is the device the entry described (the
number-reuse half is filed in the padd-main review; the unverified
rdev is this file's). The read-only fallback has the same
invisible-mode shape: `open` succeeds read-only on
EACCES/EPERM/EROFS with no flag recording it, so `releaseHeld`,
`rumble` and FF writes fail later, per call, while the source is
counted as taken; and a read-write open failing for any other reason
never tries read-only. Error honesty is loose throughout: the
`makeDirs` failure message reads `errno` after `makeDirs`'s own
`stat`, and a `queryNode` failure reports "not an evdev node" with no
errno at all.

### 4. Failure returns that read as "nothing to do"

Probe-verified: `releaseHeld()` on a non-evdev fd returns 0 — the
`EVIOCGKEY` failure return is the same value as "no keys held", so
the keyboard-grab caller logs nothing and grabs with keys possibly
still held for the game (the header promises -1 only for the write
half). Even on success it releases only keys in `caps_.keys` — a held
key the capability parse dropped (finding 1) stays held — and only
`EV_KEY`: a held `EV_SW` switch or deflected axis is outside its
contract but inside the same stuck-input symptom. A partial write
under `EAGAIN` (the fd is non-blocking) releases some keys, returns
-1, and the caller cannot tell which. `currentState` mirrors it:
probe-verified, with empty caps it returns true on a socketpair
without issuing any ioctl, so "the node's state now" can be an empty
state asserted of a dead or keyless-by-parse-failure node; and when a
per-axis `EVIOCGABS` fails mid-map it returns false with the outputs
already cleared and partially refilled, leaving the caller a
half-state it must remember not to use. `grab()` has no state: a
second grab, or a grab on an adopted/blocking fd, is whatever the
kernel says, and there is no ungrab short of destruction.

### 5. `isKeyboardNode` decides on one bitmap and a prefix

The test is: not virtual, not `BUS_VIRTUAL`, phys not starting with
padd's prefix, `EV_KEY` present, and every key `KEY_ESC..KEY_S`
present. Probe-verified, bus 0 — the value an unparseable or missing
bustype produces (io-test review) — passes as a real keyboard, and
`isVirtual` false is the `realpath`-failure default (finding 2), so
the two exclusions that keep padd's own and ports' virtual keyboards
out both fail open together; only the phys prefix remains, and phys
is a string any uinput creator can omit or choose. In the other
direction, one missing key in the range (a compact keyboard without
the full number row, a key bitmap file that failed to read) makes a
real keyboard not a keyboard, and its keys reach the game while the
menu is up — the leak the grab exists to stop, with no log, because
the node is simply never a candidate. A pad or arcade stick in
keyboard mode reporting the full range is grabbed as a keyboard
whenever it is not already open as a pad, by the same single-bitmap
evidence.

### 6. FF state leaks on failure, and long rumble becomes infinite

Base only for the map half (removed at tip): `ffErase` erases the
mirror-id mapping even when `EVIOCRMFF` fails, so the effect stays
uploaded on the node with no handle left to erase it, counting
against the node's effect budget for the source's life; `ffUpload`
for a mirror id already mapped overwrites the mapping and leaks the
previous node effect the same way. Standing at tip: `rumble` maps
`durationMs > 0xffff` to replay length 0, which in ff-memless is
"until stopped", not a clamp — a command meant to run unattended for
over 65 seconds (the duration exists so the motor stops by itself if
padd dies, per `Rumble.h`) instead runs until the next command, and
if padd dies it runs until the node closes. The play/stop writes are
single `write` calls with no `EINTR`/`EAGAIN` retry on a non-blocking
fd: an interrupted play returns false with the effect uploaded and
`ffId_` retained, an interrupted stop in the destructor is followed
by erase anyway, and an upload failure leaves the previous effect —
possibly still playing — as the one a later stop will stop, while the
caller believes the new command simply failed.

## Medium

- `NodeWatch::create` failure is permanent: the caller creates it
  once and logs "hotplug is off", with no retry if `/dev/input` was
  merely not there yet, and the watch is on the directory inode, so
  a replaced `/dev/input` is silently unwatched. `drain()` returns
  false for read errors exactly as for an empty queue, watches no
  `IN_DELETE`/`IN_MOVED_FROM` (a removal with no recreation is
  noticed only when a source read reports Gone), and drains without
  bound under continuous creation (the per-fd drain shape filed for
  `readEvents` in the padd-main review).
- `readEvents` appends to `out` without clearing (an implicit
  contract no caller is told), loses the errno on `Read::Error`
  (the caller logs `strerror(errno)` after vector appends may have
  clobbered it), and trusts the fd to be non-blocking: `adopt`
  neither checks nor sets `O_NONBLOCK`, validates the fd, or records
  that its path was never hidden (finding 3), so an adopted blocking
  fd stalls the daemon loop in a function whose contract is "reads
  what is queued".
- `trimmed` strips trailing space/CR/LF but not tab (probe-verified:
  a name ending `Pad\t\n` keeps the tab), so sysfs name/phys identity
  comparisons are one whitespace dialect deep; the leading-space half
  is filed in the io-test review.
- `queryNode` reads only KEY/ABS/FF/PROP capabilities: `EV_REL`,
  `EV_SW`, `EV_MSC`, `EV_LED` and `EV_SND` presence is discarded, so
  nothing downstream can tell a pad with a relative mouse companion
  or switches from one without — at tip `companionOf` works around
  this from sysfs rather than from the fd's own caps.
- The destructor stops only the rumble effect it uploaded; mirror
  effects are `ffEraseAll`'s job (shutdown half filed in the
  padd-main review), and all destructor ioctl/write results are
  ignored, so a wedged node keeps rumbling with no record.

## Cleared

Sysfs-first discovery with numeric ordering; uhid (Bluetooth LE)
nodes distinguished from uinput by real path; classification inputs
read without opening untaken nodes; private recreation of an
unlinked node with the temporary node removed immediately after open
and its errno preserved; grab released by close; held-key releases
written as one batch with SYN_REPORT and a count claimed only when
every byte was written; `SYN_DROPPED` left to the consumers that
resync (Merger/Mirror/TouchTap); watch overflow treated as a rescan;
FF id translation in both directions with unmapped ids refused
(`-EINVAL`, probe-verified); rumble-off with no effect is a no-op
success; keyboard exclusions for virtual/own-phys/power/volume nodes
as far as their inputs are read correctly.

## Gaps

No device run: grab/hide against a real `/dev/input`, udev recreating
a hidden node, ff-memless length-0 behaviour, and driver topology
for the built-in nodes are assessed from code and kernel contracts,
not observed on a Cube. The probe used a socketpair and fake sysfs,
so ioctl-failure shapes are presented at the boundary, not by a
misbehaving evdev driver; whether any shipped pad actually fails a
capability ioctl is unknown. Tip assessed by diff, not rebuilt.
