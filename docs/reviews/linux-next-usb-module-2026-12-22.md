# Adversarial review: `linux/src/thimsy-session/src/modules/Usb.cpp`

Queue base `373eaef6` (398 lines, review #443). At `linux-next`
tip `ee99a5853` the target changed (a bounded
supported-retry window, write-on-change in `ensureSupported`, and
a debug-toggle-while-unsupported arm; `Usb.h` +16/−, `usb_test.cpp`
+107). Two base findings below are fixed by that delta and are
marked as such; the rest stand at tip (verified by diff).
Review only — no fixes, no merges.

Deduped against prior PR #160 reviews: `core/UsbGadget.cpp`
(slot kept by id+path across remount, kept round-trip,
adopt-over-live, act acknowledgement/no deadline, no quiesce
outside UDC-cable mode, `state()` latches, `gadgetFrom` defaults,
`serialFor`), `core/UsbGadget.h` (supported constructor-only and
the `Connection` replacement it forces, copyable state types,
`renderConf` cannot express the composite identity),
`io/UsbIo.cpp` (bind source unchecked, binds stack/unbind
invisible, mount-point identity, prepare-only trust check,
`debugLink` records success first, root udhcpd unwatched,
leftover identity by substring, fire-and-forget stop, queue
ownership, prepare overstates), and `tests/usb_test.cpp`
(bind/start/prepare/adopted-exit failures unpinned in the fake,
corrupt volumes.json, debug shapes, eject edges). Those are
noted where verified, not re-filed; the findings below are the
module glue's own mechanisms.

Evidence: full read of the target, `modules/Usb.h`,
`core/UsbGadget.h`/`.cpp`, `io/UsbIo.h` (and the `debugLink`/
state-read arms of `UsbIo.cpp`), `core/Module.h`/`.cpp` host
semantics, `tests/usb_test.cpp`, and the eject caller in
`Session.cpp`. Built `usb_test` alone from a base extract (extract removed
after): **32/32 passed** sanitized (leak detection off, as it
fatal-errors under this VM's ptrace), plus 7 probe tests added
to the extract copy, all passing as written — i.e. confirming
the behaviour in findings 1 (both adopt arms), 2, 3
(`applyDrives` arm), 4, 8 (stale debug state) and 9 (base
retry-timer cancellation).

## Verdict

The glue is mostly faithful: acts run in order, binds detach
when no connection runs, the kept file tracks changes, an
adopted connection's stale slots are unmounted, a busy eject
gives the drive back. The weak seam is reconciliation: the
module decides "supported" and the gadget's shape once, then
assumes the world keeps matching — an adopted connection, a
failed re-prepare, a failed slot bind and a refused unmount
message each leave the gadget, the binds, the responder and the
published keys disagreeing with each other, with no retry or
re-check that would bring them back in step.

## Findings

### Medium

1. **An adopted connection never reconciles the gadget's shape
   with the current settings** (`ensureSupported` `:55-64`,
   `run` `:348-353`). When `liveConnection` finds a whole
   connection, `prepare` is skipped entirely ("left as it is"),
   so the gadget keeps whatever shape the previous session
   made. If USB Debugging was turned off while no session ran,
   the adopted gadget still has `ncm.usb0` linked, `usb0` up at
   `10.73.0.1/30` and the previous session's udhcpd serving the
   computer — and nothing turns them off: `debug_` is read as
   off, but `debugLinkUp_` starts false, so `run()` sees
   `wantLink == debugLinkUp_` and never calls
   `debugLink(false)`. The computer keeps a network link to the
   device (sshd itself is the Debug module's and does stop)
   for as long as the adopted connection lives, contrary to
   the setting Nano shows as "off". The mirror arm: debugging
   turned on while no session ran, adopted MTP-only gadget —
   `run()` calls `debugLink(true)` against an `usb0` that does
   not exist and `publish` reports `sys.thimsy.usb.debug=up`
   with no NCM function linked, so SSH is unreachable while
   Nano says debugging is up. Model/serial gadget strings are
   stale the same way. It self-heals only at the next fresh
   connection (`startResponder` re-prepares). Fix: on adopt,
   compare the wanted shape with the gadget as found (or
   always `debugLink(false)` once at start when debug is off,
   and restart the connection when the shape differs).

2. **`startResponder` proceeds after a failed `prepare`**
   (`:284-289`). The same failure that makes
   `ensureSupported` declare the gadget unsupported is, on
   every later connection, logged and ignored: slots are
   bound, umtprd is started and the UDC is bound on whatever
   gadget shape is actually there. The reachable case is the
   debug toggle's restart: prepare fails while removing (or
   adding) the NCM link, and the fresh connection comes up on
   the old shape while `publish` reports the new debug state
   — "off" with the composite gadget still enumerating, or
   "up" with no NCM linked and `debugLink(true)` run against
   a missing interface. Nothing retries prepare until the
   next connection, and the state key says "connected"
   throughout. Fix: treat a prepare failure here as
   `ensureSupported` does — fail the connection (back-off)
   instead of starting the responder on an unmade gadget.

3. **A failed slot bind is terminal, and `bound_`/`sync_`/
   conf diverge** (`applyDrives` `:269-278`, `startResponder`
   `:290-303`). In `applyDrives`, a `bindSlot` failure is
   logged and dropped: the table keeps the drive placed, so
   no later `volumes.json` produces a change for it, the 1 s
   poll never re-applies drives, and the drive is silently
   absent from MTP until it is replugged or a new connection
   starts. In `startResponder` the failure arm also leaves
   `bound_[s]` untouched — a stale generation from the
   previous connection survives, `sync_.started(bound_)`
   records the responder as in step, and the rendered conf
   says `notmounted` for a slot `bound_` claims is bound
   (`renderKept`'s generation check keeps the kept file
   honest, which is the only one of the three that is). The
   test review noted the fake can never fail a bind; this is
   the module behaviour that leaves unpinned. Fix: clear
   `bound_[s]` on failure and retry unbound placed slots on
   the poll timer (or on `transfer:on`).

4. **A refused `unmount:` is ignored and the slot is detached
   anyway** (`flush` `:322-338`, callers `:144-149`,
   `:262-268`). `flush()` returns void: when the message
   queue answers Again (full) or Error (gone), both the
   eject path and the drive-went path proceed straight to
   `releaseSlot`/`unbindSlot`. The computer is never told,
   the storage vanishes under it without the `unmount:` the
   plan's ordering (mtp_plan.md 4.4, quoted in the code)
   exists to send first, and the eject still reports
   success. The mount direction retries at the next look
   (tested); the unmount direction cannot, because the bind
   it described is already gone and `sync_.want` has moved
   on. An Error additionally logs "could not send …" on
   every 1 s poll until the responder's exit is processed.
   Fix: `flush` reports whether the unmount landed; detach
   waits for it (bounded), or the eject answers busy.

### Medium-low

5. **`releaseDrive` blocks the session's one thread for the
   whole release window** (`:149-153`). The busy retry is a
   `pause` loop of up to `kReleaseWindowMs` (2 s, plus the
   release calls), on the epoll thread every module shares.
   `core/Module.h`'s contract is that a waiting step "keeps
   it under a second"; this one holds timers, uevents, key
   watches, other modules and any queued sleep step for
   ~2 s, and the eject request's answer with them. A copy
   in flight is exactly when the user also pokes other
   things. Fix: make the release a small state machine
   driven by the tick timer, answering the eject when it
   settles (the request path already supports deferred
   answers), or cut the window under the contract.

6. **The cable latch treats an unreadable state as an unplug,
   and is never re-read** (`readCable` `:230-243`,
   `onTimer` `:206-212`). `extconState()`/`udcState()`
   return `""` for unreadable, and `""` reads as
   `Cable::None`: one transient sysfs failure (controller
   reset, extcon re-probe) ends a live connection and any
   copy on it, indistinguishable from the cable going.
   Conversely, in extcon mode the cable is read only on a
   uevent: `io/Netlink.cpp` acknowledges lost events
   (`ENOBUFS`, "rescans cover it") but this module has no
   rescan — a lost plug uevent means no connection until
   `usb:transfer:on` or another uevent, and a lost unplug
   leaves the responder, binds and debug link up with the
   state stuck at "connecting" (the active poll re-reads
   only the UDC state, and only in `cable: "udc"` mode does
   it re-read the cable). Fix: a tri-state cable read
   (unknown keeps the latch), and re-read extcon on the
   existing poll while active.

7. **`publish()` rewrites the store on every `run()`**
   (`:374-386`, timer `:358-365`). State, responder and
   debug keys are `set` unconditionally; a same-value set is
   still an atomic file rewrite that wakes every reader of
   the folder. While a connection is active the poll runs
   `run()` once a second — always, for `cable: "udc"` — so
   the module generates ~3 atomic writes and the wakeups
   that follow them every second for the life of a
   connection, against the design's "nothing per frame / no
   wake-up" rule. Tip's write-on-change covers
   `ensureSupported` only; `publish` stands. Fix: the same
   write-on-change guard in `publish` (or in the store).

8. **"Supported" is a one-way latch, and the unsupported path
   leaves the debug state stale** (`ensureSupported`
   `:41-80`). Once supported, the decision is never
   revisited: a UDC that disappears (role switch, controller
   gone) leaves `sys.thimsy.usb.supported=1`, Nano's File
   Transfer row up, and the connection cycling
   `failed:bind` back-off for as long as the cable latch
   says a computer is there. And the failure path writes
   supported/state/responder but never
   `sys.thimsy.usb.debug`: a session that starts unsupported
   after one that left the debug state "up" keeps publishing
   "up" with no gadget at all (`publish`'s unsupported arm
   does clear it, but the failure path never calls
   `publish`). Fix: publish through one path, and let a
   vanished UDC un-support (or at least re-check on the
   uevent that reports it).

### Fixed at tip (base findings, not standing)

9. **Debug toggle while unsupported cancelled the retry
   timer; the supported retry ran forever** (base
   `onKeyChanged` `:180-195`, `ensureSupported` `:70-76`).
   Toggling USB Debugging while unsupported called `run()`,
   whose timer arm cancelled `kTick` — the supported-retry
   timer — so a late-probing controller was never looked
   for again until a uevent/first-frame/wake/request. And
   while retryable, `clearLeftover` + `prepare` re-ran
   every `kSupportedRetryMs` (5 s) for the life of the
   session, store writes included, on a device whose gadget
   would never come. Tip `ee99a5853` fixes both (bounded
   retry window reopened by events; a debug arm that does
   not call `run()` while unsupported). What stands at tip:
   each reopening event still runs a full
   `clearLeftover`+`prepare` synchronously, and
   `usb:transfer:on` is such an event with no rate limit —
   repeated requests while unsupported are repeated
   configfs/mount work on the session thread.

### Low

10. **Small latches and reads.** `unitSerial()` is read twice
    in `startResponder` (prepare's gadget serial, then the
    conf's), so a unit-serial file appearing between the two
    makes the gadget and umtprd.conf disagree on identity.
    `noExtconLogged_` is never reset, so a second
    disappearance of the extcon after it once appeared is
    silent. `BumpSerial` resets a foreign/corrupt serial
    value to 1 and increments without an overflow check
    (the props folder is nano-writable; `INT64_MAX` there is
    signed-overflow UB on the next disconnect).
    `readDrives` uses plain `readFile` — follows links, a
    FIFO would block the session thread, no size bound —
    where the codebase's `readRegularFile(path, max)` exists
    for exactly this folder; the sticky `/run/thimsy` and
    publish-before-Nano order make it hard to reach on a
    device, but it is the wrong primitive. Alternating
    unsupported reasons (UDC missing ↔ prepare failing) log
    on every retry, since only an unchanged reason is
    suppressed.

## Cleared

- Declarations: verb prefix, extcon+udc uevents, the three
  watched keys, sleep ranks (off before the sync, cable read
  on wake) match the header's contract.
- Act execution order (unbind → stop responder → bump serial),
  `detachAll` whenever no connection runs and no responder
  is held, kept-file write only on change, and the timer as
  the min of the connection deadline and the 1 s poll.
- Adoption seeding: kept slots, stale-shown unmounts, a drive
  that arrived while no session ran bound and mounted, the
  pidfd exit closing and unwatched before the back-off, and
  an adopted connection with no computer ending cleanly.
- Eject: computer told first when configured, busy restore
  re-mounts, the table lets go only on success, a failed
  eject's drive returns with the next volumes.json.
- `transfer:on` semantics, first-frame latch (including a
  session restarting after it), debug restart while active,
  sleep/wake and session stop ending the connection with
  binds detached and the kept file cleared.
- Host semantics relied on correctly: late exit/fd callbacks
  are gated on the module still running, so the captured
  `Context*` in the responder exit callback cannot outlive
  the module in practice.

## Refactors, in leverage order

1. One shape-reconciliation gate shared by `ensureSupported`,
   adoption and `startResponder`: wanted shape vs gadget as
   found, prepare-or-fail, debug link forced to match —
   findings 1, 2 and half of 8 are the same missing gate.
2. `flush` returns what landed; detach/eject wait for the
   unmount acknowledgement — finding 4.
3. Slot reconciliation on the poll: placed-but-unbound slots
   retry their bind; `bound_` cleared on any bind failure —
   finding 3.
4. Async eject release (core state machine + deferred
   answer) — finding 5.
5. Tri-state cable read in the io seam plus extcon re-read
   on the poll — finding 6.
6. Write-on-change publishing (generalise tip's `put`) —
   finding 7.

## Gaps

- No device, configfs, FunctionFS, umtprd or computer run;
  gadget-shape claims are from the prepare/plan code and
  the fake, not from enumeration on hardware.
- Tip delta verified by diff, not by building the tip
  version of the suite.
- Whether a transient extcon/UDC state read failure occurs
  on the target PHYs, and whether netlink loss is reachable
  at this session's event rate, are hardware questions the
  code leaves open either way.
