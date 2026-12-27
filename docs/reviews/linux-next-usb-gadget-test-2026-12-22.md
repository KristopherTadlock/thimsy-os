# Adversarial review: `linux/src/thimsy-session/tests/usb_gadget_test.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (724 lines, 34 tests). At current
linux-next `b7f38abd` the test and `UsbGadget.cpp` are byte-identical to
base; `UsbGadget.h` differs only by an added `kSupportedRetries`
constant and comment. No finding below is touched at tip.

Deduped against the NanoMenuMtp review (Android gadget apply, host
pinning, unauthenticated MTP, session `umtprd` pid adoption) and the
NanoUsbGuard test review (a different subject: Nano's transfer watch).
What follows is this suite's own false confidence: the pure rules in
`core/UsbGadget.{h,cpp}` that modules/Usb.cpp and io/UsbIo.cpp act on.

Evidence: full read of the test, `UsbGadget.h`/`.cpp`, the Makefile /
CMake wildcard discovery and `tests/run.sh cxx` CI wiring. Standalone
ASan+UBSan build of the base closure (test + `UsbGadget.cpp` +
libthimsy `json.cpp`, gtest stand-in): **34/34 passed**. Sixteen
subject mutations: the retry-delay control and the extcon CDP/SDP
priority went red, **the other fourteen stayed green**. Probes for
unpresented shapes are marked as such. No device run; the full
session `make check` was not run.

## Verdict

Where it looks, it is exact: extcon priority, slot assignment and
keeping, read-only-for-Nano propagation (OA-29), mount/unmount message
sequencing, the bind window, back-off, unplug/charger/sleep/stop,
adopted and UDC-cable-source connections, kept-slot render/parse. It
runs in CI, sanitized, wildcard-discovered. The false confidence is at
the edges it never presents: the debug-toggle restart is not asserted
to restart, whole failure arms are deletable, the serial is a
property-only self-oracle, identity is trusted where duplicates and
dot-names pass, and several parsers accept shapes the suite never
shows them.

## Medium-high

### 1. The USB-Debugging toggle test never asserts the restart

`TogglingRestartsAConnectionThatIsUp` (test `:712-724`) checks only
that `restart()` emits `Unbind` and `StopResponder`. It never ticks
past `kUdcRestartMs`, never expects the next `StartResponder`, and
never checks `nextDeadline()`. Deleting the `evaluate(now)` call from
`Connection::restart` (`UsbGadget.cpp:550-557`) — the toggle kills
file transfer and nothing ever comes back — stayed green. Probe of
the real code: restart at t=1000 leaves deadline 2000, and tick(2000)
emits the fresh start; none of that is pinned. The extcon-mode
restart, and restart from Down/Backoff, are likewise unpresented.

### 2. Failure arms are deletable: bind Error, exit while Binding, charger during Backoff

- `BindResult::Error` is never presented (only `Ok`/`Busy`).
  Rewriting the Error arm (`UsbGadget.cpp:504`) to retry like Busy —
  a hard bind error loops at 100 ms instead of `failed:bind` with
  back-off — stayed green. Probe: real code gives `failed:bind` plus
  `StopResponder`.
- A responder that exits while Binding (started, not yet bound) is
  never presented; `exited()` is only called from Up. Making
  `exited()` fail only from Up (`UsbGadget.cpp:478`) — a responder
  dying during bind strands the connection in Binding with no
  deadline — stayed green. Probe: real code gives
  `failed:responder`, deadline +1 s.
- A charger/unplug during Backoff resetting `failures_` is
  unpresented; deleting the reset (`UsbGadget.cpp:432-437`) stayed
  green, so a replug after a charger could inherit a 30 s back-off.
- Same shape, smaller: `started(-1)` (the documented could-not-start
  value; the test uses 0), `started`/`bindDone` in wrong phases,
  sleep/stop during Backoff, `adopt(0)`, adopt over a live responder.

### 3. SlotSync's adopted/stale path is entirely untested

The suite drives `SlotSync` only through `started()`/`want()`.
`adopt(have, want)` and `kStale` — the session-restart path where the
responder still shows a drive no longer bound and must get an
`unmount:` first (header `:243-246`) — are never called. Mutating
`adopt` to set `have_ = want_` (the stale drive is never unmounted;
the computer keeps showing a removed drive's files) stayed green.
`inStep()` false, multi-slot pending order, and `want()` changing
while a message is unsent are also unpresented.

### 4. The serial is a property-only self-oracle

`TheSerialIsAHash` asserts length, hex alphabet, determinism,
NUL/newline trimming and difference — never a known answer. Changing
the hash prefix `"thimsy-usb:"` (`UsbGadget.cpp:383`), the FNV
constants, or the byte order stayed green, yet a stable per-unit
identity across releases is the serial's whole purpose (header
`:292-295`): any such edit silently re-identifies every unit to
every computer, and this suite passes. One golden vector pins it.

## Medium

### 5. Duplicate drive ids are offered twice, in two slots

`mountedDrives` does no id-uniqueness check and `SlotTable::update`
places by position. Probe: two mounted volumes with id `A` at
different paths both pass, and take `usb1` and `usb2` — the same
drive identity shown twice to the computer, and `slotOf("A")` naming
only the first. The fixture helper always uses distinct ids, so the
shape is never presented. Related unpresented identity shapes: two
boot-disk drives (second finds Game full and is silently unplaced
when `unplaced` is null, the default), a drive whose kind changes
sd→usb under the same id, a path change under the same id (only the
read-only change is pinned), and placement order following
volumes.json order rather than any stable key — a reordered
volumes.json after restart reassigns slots among same-kind drives.

### 6. `gadgetFrom` accepts dot-names and type-confused fields

Probe: `udc: ".."` and `udc: "."` pass `plainName` (dots are allowed
characters, `UsbGadget.cpp:46-54`), and the value is concatenated
into `/sys/class/udc/<udc>/state` and the bind path by io/UsbIo.cpp —
the one traversal shape the test does present is `"../../x"`, which
fails on the slash. `cable: 3` and `role: 3` also pass: `asString`
falls back to the defaults, so a malformed device.json silently
becomes extcon/peripheral instead of unsupported-with-a-reason.
Unpresented valid values cut the other way: rejecting
`cable: "udc"` and rejecting `max_speed: "super-speed"`/
`"full-speed"` both stayed green — the suite never presents them,
though the UDC-cable connection tests depend on that mode existing.

### 7. Cable parsers accept unshown dialects fail-open

- `udcCable`: anything that is not empty or `"not attached"` is a
  computer (`UsbGadget.cpp:89-93`). Probe: `"error"`, `"suspended"`
  and `"attached"` all read as `Cable::Sdp`. The test presents only
  `powered`/`configured`/`not attached`/empty; whitelisting just
  those two states stayed green, so neither direction is pinned —
  an unreadable/garbled UDC state starting a responder is a decision
  no test records.
- `pickExtcon`: the first extcon showing any cable wins, including a
  charger. Probe: `[{DCP=1}, {USB=1,SDP=1}]` picks the charger text
  and hides the computer. The test presents host-port vs device-port
  only; a charger-first ordering is never shown.
- extcon values other than `"1"`/`"0"` (e.g. `"2"`, `"true"`),
  duplicate lines (last wins), and CRLF are unpresented.

### 8. Config rendering is substring-checked; whole lines are deletable

`TheResponderConfig` searches for substrings. Deleting the
`usb_epin_path` line stayed green; `usb_epout_path`, `usb_class`,
`usb_subclass`, `usb_protocol`, `usb_max_packet_size`,
`mtp_extensions` and `interface` are likewise unasserted, and a
duplicated `product`/`serial` line would pass every check. The
empty-version fallback, an all-stripped product name falling back to
`"Thimsy"`, serial sanitisation through `confString`, and a
read-only Game slot are unpresented. `confString` itself: keeping
DEL (0x7f) stayed green; backslash, invalid UTF-8, and 3-/4-byte
characters at the 126-byte cut are unshown (only é is).
`ffsMountData` is only ever called with uid == gid == 1000, so
swapping uid/gid stayed green. Slot names/dirs between the endpoints
are unasserted: renaming `"SD card 2"` stayed green, and a duplicated
dir/name among sd2–sd4/usb2–usb10 would pass the count checks.

### 9. Kept-slot and udhcpd parsers accept unshown shapes

- `parseKept`: the read-only field is not validated (`"2"` parses as
  false; making any non-`"0"` true stayed green), duplicate lines
  for one slot are both kept (probe: two entries for slot 5, the
  consumer's last-wins/first-wins is unpinned), bound id `"-"`,
  path `"/storage/"` (empty tail), and unbound-but-`same` are
  unpresented. `renderKept`'s bound-but-shown-stale and
  unbound-but-shown arms beyond the one fixture shape, and the stale
  entry's empty id/path, are unasserted.
- `renderUdhcpdConf`: the interface name is interpolated raw.
  Probe: `renderUdhcpdConf("usb1\nmax_leases 99")` emits a second
  config directive. The name comes from the kernel's `ifname` file,
  so reachability is narrow, but the suite presents only `"usb1"`
  and `""` and pins no validation.

### 10. `mountedDrives` path dialect is one shape

Only `/etc` is presented as a bad path. Probe: `path: "/storage/"`
(empty tail) is offered as a drive; a legitimate `"/storage/a..b"`
is rejected by the substring `..` check; `"/storage"` exactly is
rejected. `version` is ignored (the bad-path fixture omits it and is
accepted for parsing), non-array `volumes`, non-bool
`boot_disk`/`read_only`, and unknown `kind`/`ownership` strings
(falling to USB/writable) are unpresented — an unknown ownership
value silently means writable-for-the-computer, the OA-29 direction
the suite elsewhere guards.

## Cleared

- Runs in CI (`tests/run.sh cxx`), sanitized, wildcard discovery in
  both Makefile and CMake — a new test file cannot be silently
  unlisted.
- Exactness where it looks: extcon priority (CDP over SDP mutation
  went red), slot keeping/lowest-free/unplaced promotion, OA-29
  read-only propagation and re-binding on take-ownership,
  mount/unmount two-round sequencing, bind-window expiry and retry,
  back-off table and steady-state reset, one-responder-per-connection,
  adopted and UDC-source lifecycles, kept-slot exact render.
- The retry-delay control mutation went red.

## Refactors, in leverage order

1. Assert the restart completes: tick past `kUdcRestartMs`, expect
   `StartResponder`, pin `nextDeadline()`; add extcon-mode and
   Down/Backoff restarts.
2. Present the failure arms: `BindResult::Error`, exit while
   Binding/Starting, charger/unplug during Backoff, `started(-1)`,
   wrong-phase callbacks, sleep/stop in Backoff.
3. Drive `SlotSync::adopt` with a `kStale` slot and pin the
   unmount-first sequence; multi-slot order and `want()`-while-pending.
4. Pin `serialFor` with a golden vector.
5. Identity shapes: duplicate ids, two boot drives, kind/path change
   under one id, shuffled volumes.json order; decide and pin
   duplicate handling in `mountedDrives`/`SlotTable`.
6. `gadgetFrom` dialect table: `"."`, `".."`, leading dash, 65 chars,
   non-string fields, and the valid `udc`/`full-speed`/`super-speed`
   values.
7. Cable dialect pins: unknown/suspended UDC states, charger-first
   `pickExtcon`, extcon duplicate/CRLF/non-`1` values.
8. Byte-exact `renderConf` golden (or assert every line), distinct
   uid/gid for `ffsMountData`, all sixteen slot names/dirs,
   `confString` DEL/backslash/invalid-UTF-8 cuts.
9. `parseKept` field validation and duplicate-slot rule;
   `renderUdhcpdConf` interface-name validation.
10. `mountedDrives` path/field dialect table, including unknown
    ownership meaning writable.

## Gaps

Standalone closure build, not the full session `make check` (all
core/io objects plus the fake-hardware E2E in `tests/e2e/test_e2e.py`,
which does drive the gadget paths) and not a device run; producer
(modules/Usb.cpp) and consumer (io/UsbIo.cpp) behaviour was read, not
executed, and the sibling `usb_test.cpp` suite was not reviewed here.
Mutations were subject-only and one-at-a-time. Tip assessed by diff.
