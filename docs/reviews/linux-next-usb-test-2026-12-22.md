# Adversarial review: `linux/src/thimsy-session/tests/usb_test.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (684 lines, 32 tests). At current
linux-next `b7f38abd` the test grew by 106 lines and `modules/Usb.cpp`
changed with it: the unsupported-retry timer is now bounded
(`kSupportedRetries` looks per event window), a look that finds
nothing new writes no key, and USB Debugging toggled while unsupported
no longer cancels the retry timer — each with a new test. Those three
base behaviours are fixed at tip and are not filed below. The rest of
the findings stand at tip; the fake's failure shapes did not change.

Deduped against the usb_gadget_test review (the pure rules in
`core/UsbGadget.{h,cpp}`: restart completion, bind Error, SlotSync
adopt/stale, serial golden vector, duplicate drive ids, gadgetFrom and
cable dialects, config/kept/udhcpd rendering) and the NanoUsbGuard and
NanoMenuMtp reviews. What follows is this suite's own false
confidence: `modules/Usb.cpp` wiring over `FakeUsbIo`, where the fake
can only succeed at several of the things the module must survive
failing.

Evidence: full read of the test, `modules/Usb.{h,cpp}`, `io/UsbIo.h`,
`tests/session_sys_fake.h`, the Makefile/CMake wildcard discovery, and
the base→tip diff. Static review only: an execution-risk notice on the
fetched tree limited this pass to plain-text reading, so the suite was
not built or run and mutation claims are by construction from the
assertions and the fake's shape. No device run.

## Verdict

The happy-path wiring is pinned exactly where it looks: supported
decision and late-UDC recovery (uevent and timer), nothing before
Nano's first frame, slot bind order before responder start, read-only
propagation and take-ownership rebind, drive come/go message order, a
full send queue retried at the next look, unplug/charger, responder
back-off, transfer:on, sleep/wake, session stop, eject
busy/error/success, kept slots, adoption (live, drive-gone, no
computer), cable:"udc" bind-first, and the debug link following a
configured gadget including a toggle while connected. It runs in CI,
sanitized, wildcard-discovered in both Makefile and CMake. The false
confidence is that `FakeUsbIo` is a success-only fake at exactly the
seams where `Usb.cpp` has failure arms: slot binds, sends, responder
start, prepare-after-supported, and the adopted-exit watch can never
fail, so those arms are deletable green; and several state shapes
(corrupt volumes.json, debug persisted at start, toggle-off while
connected) are never presented.

## Medium-high

### 1. `bindSlot` can never fail, so both bind-failure arms are unpinned

`FakeUsbIo::bindSlot` always returns true. Two subject arms therefore
have no presentation:

- `applyDrives` (Usb.cpp:216-224): a failed bind while connected logs
  and `continue`s, leaving `bound_[slot] == 0` while the table shows
  the drive filled. Nothing retries it: `applyDrives` only acts on
  table *changes*, so the drive stays unoffered until some other
  volumes change moves its slot, and `releaseDrive` for it returns ""
  (bound check) even though the table holds it. Whether that
  no-retry behaviour is intended is a decision no test records.
- `startResponder` (Usb.cpp:236-247): a failed bind leaves the slot
  `notmounted` in the rendered conf and `bound_ == 0`, with
  `sync_.started(bound_)` — the same stuck-until-table-change shape,
  at connection start.

Deleting either error arm (e.g. recording `bound_` on failure, which
would tell the computer `mount:` for a slot with nothing bound) stays
green.

### 2. Responder start can never fail; prepare-after-supported neither

`FakeUsbIo::startResponder` always spawns successfully (the rig never
sets `svc.failSpawn`), and `prepareOk` is only ever false before the
module becomes supported. Unpresented:

- `startResponder` returning -1: `pid_ = -1`, `conn_.started(-1)`,
  publish, kept-file (`pid_ > 0` false, so kept is cleared),
  `detachAll` gating, and the back-off deadline are module-level
  wiring no test drives. (The core's `started(-1)` arm is the
  gadget review's finding; the module's handling around it is this
  suite's.)
- `prepare` failing inside `startResponder` (Usb.cpp:229-232) — the
  debug-toggle re-prepare, or configfs going away between connections:
  the module logs and *continues* to bind slots, render conf, start
  the responder and bind the UDC on a gadget whose shape may not
  match `debug_`. The fake even records `prepared` on failure, so a
  test written naively against it would assert the wrong thing.

### 3. The adopted-exit watch can never fail

`FakeUsbIo::watchExit` always returns a pipe, and `FakeServices::
watchFd` always succeeds. The adopt arm where `watchExit` returns -1
or `watchFd` refuses (Usb.cpp:99-105) — log line, `exitFd_ = -1`, and
an adopted connection whose responder death is then never noticed by
pidfd, leaving state/pid published until some other event — is never
presented. The pipe itself is also never used as a pipe: the test
calls `host->fdReady(fd)` directly, `exitWrite` is overwritten (and
the previous write end leaked) if `watchExit` is called twice, and
only the last is closed in the destructor. A second adoption in one
module lifetime is unpresented.

## Medium

### 4. `send` can never return Error

The fake returns only `Ok`/`Again`. `flush`'s Error arm
(Usb.cpp:267-271: log, return, message stays pending for the next
look) is unpinned — including that an Error is retried every poll
with a fresh log line each time, and that one slot's Error blocks
later slots' messages in the same flush. Making Error drop the
message (`sync_.sent`) stays green.

### 5. A corrupt or missing volumes.json silently keeps the old drives

`readDrives` returns without touching `drives_` when the file is
unreadable or unparseable (Usb.cpp:203-208). The suite only ever
writes well-formed volumes.json through `vol()`. So: a drive removed
while volumes.json is torn/corrupt stays bound and offered to the
computer indefinitely, with no log; and at start, a corrupt file
means no drives with the same silence. Whether keep-last-known is
the intended failure mode is unrecorded. Related unpresented shapes:
a volumes serial bump with identical content (the rig always
changes content), and `readDrives` at adoption with a missing file.

### 6. USB Debugging shapes: persisted-on at start, toggle-off while connected

The debug key is only ever set after start, and only toggled
off→on while connected (and on→off while unplugged). Unpresented:

- `persist.thimsy.usb.debug=1` already set when the module starts:
  `ensureSupported` reads it and the first `prepare` should carry
  debug, state `waiting`. Deleting that read (Usb.cpp:45) stays
  green — the row would show off until toggled.
- Toggling on→off while connected: the restart path in the other
  direction, debug link down, re-prepare without NCM. Only the
  on-direction is pinned.
- Toggle while connecting/backoff (active but not configured):
  `conn_.restart` fires on `active()`; unpresented.
- Values other than `"1"`/`"0"` (anything non-"1" is off): unpinned.

### 7. `count()` is a boolean, so duplicates are invisible

`FakeUsbIo::count` returns whether a call happened at least once.
Most assertions use it, so a doubled `unbind`, `stop <pid>`,
`send mount:…`, `debuglink up`, `leftover`, or `bindslot` stays
green except in the few exact-sequence tests (drive come/go, unplug,
eject success/busy front-and-back). `writeKept` is likewise only
checked by final content: rewriting the kept file on every `run()`
(deleting the `kept != kept_` guard) stays green, as does calling
`clearLeftover`+`prepare` on every unsupported look — which at base
the module in fact does on each retry/uevent while unsupported
(Usb.cpp:50-58), a behaviour no test counts either way. Publish
order (responder pid before state, Usb.cpp:308-312, which Nano's
transfer watch relies on) is unobservable through the fake store and
deletable green.

### 8. Sleep/stop/transfer shapes are one each

- Sleep only while connected; sleep while connecting or in back-off,
  wake without a preceding sleep, and the declared ranks
  (`kSleepRank` after backlight before sync, `kWakeRank`) and step
  ids are never asserted — the rig runs whatever steps match the
  phase, so a wrong rank/id stays green.
- Session stop only while connected; stop while unsupported or in
  back-off, and stop idempotence, unpresented.
- `usb:transfer:on` while unplugged/connecting/asleep unpresented
  (only up, failed, and unsupported); unknown-verb coverage is the
  single `transfer:off`.

## Medium-low

### 9. Eject edges

- Eject while bound but not yet configured: `flush` is skipped, the
  slot is released, and the pending `unmount:` is left for the sync
  queue — what the computer is told when configuration completes is
  unpresented.
- Eject with the send queue full (`Again` during release's flush):
  release proceeds anyway; ordering of the queued unmount vs a later
  mount is unpinned.
- After a refused eject (Error), kept/table state and a second eject
  attempt are unasserted (only the mount: and the message).
- Eject of the boot/read-only drive, and duplicate-id eject
  (identity shapes are the gadget review's; the module-level
  `slotOf` first-match is this suite's to pin).

### 10. Fixture dialects are one shape each

- One device.json gadget shape (plus cable:"udc" and `{}`): model
  missing/empty, system name with quote/newline through `confString`
  into `product`, build-version key never set (conf version fallback
  is the gadget review's; that the module passes the key at all is
  unpinned), unit serial empty.
- extcon text only the happy dialects; missing extcon (empty string,
  the log-once arm Usb.cpp:190-196) never presented, so deleting the
  log or the `Cable::None` fallback stays green. Uevent action/
  subsystem are not varied (host filters by declared subsystem; the
  module ignores the event body entirely).
- Responder exit only code 1 while connected; exit 0, exit while
  binding at module level, and a stale exit from a previous
  connection after a restart are unpresented (the unplug-then-reap
  case is pinned).
- No test-count floor: deleting a whole TEST stays green in CI
  (noted, as in sibling suites, not re-filed as its own finding).

## Cleared

- Runs in CI (`tests/run.sh cxx`), sanitized, wildcard discovery in
  both Makefile and CMake.
- Exact sequences where asserted: bindslot-before-start-before-bind,
  unmount-before-unbindslot, eject unmount-then-release, unplug
  unbind/stop/unbindslot; busy-eject pause total equals the window;
  kept-file bytes exact; adoption adds a drive that arrived while no
  session ran without re-binding the kept one.
- At tip, the bounded retry window, no-write-on-no-change, and
  debug-while-unsupported behaviours are pinned by new tests.

## Refactors, in leverage order

1. Give `FakeUsbIo` failure knobs: `bindSlotOk` (per slot),
   `sendResult` including Error, `startOk`/failSpawn, `prepareOk`
   toggled after supported, `watchExitOk`. Pin each arm above,
   including whether a failed slot bind is retried and when.
2. Present corrupt/missing volumes.json before and during a
   connection; decide and pin keep-last-known vs clear, and log it.
3. Debug persisted-on at start; toggle-off while connected; toggle
   while connecting/backoff.
4. Make `count()` return a count and assert exact multiplicities for
   unbind/stop/send/debuglink/leftover; count `writeKept` calls;
   observe publish order via a store hook or drop the claim.
5. Sleep/stop/transfer in the other phases; assert sleep/wake ranks
   and step ids from the declarations.
6. Eject while unconfigured and with a full send queue; state after
   a refused eject.
7. Fixture dialects: missing extcon, empty model/serial, quoted
   system name, build-version passthrough, responder exit 0 and
   while binding.

## Gaps

Static review only (execution-risk notice on the fetched tree): the
suite was not built or run, and no mutations were executed; claims
are by construction from the fake's shape and the subject's arms.
`io/UsbIo.cpp` (the real system side) was read only through its
header; the fake-hardware E2E that drives the real IO was not
reviewed here. Tip assessed by diff of the test and `modules/Usb.*`.
