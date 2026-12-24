# Adversarial review: `nano/NanoUsbGuard.h`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (489 lines). The header is
byte-identical at current linux-next tip `3f3bc53d` (blob
`62b7e5ccc` at base, tip and the review branch), so every finding
stands at tip. Deduped against PR #160: the
`NanoUsbGuard_test.cpp` review already filed the subject's
behavioural defects and test gaps in depth (partial `/proc` reads
double-counting in `MtpCount`, stall detail best-effort in
production, multi-file watch disarm, stall armed across a gap,
self-oracle constants/process names, identity single-instance,
clock-fake divergence including suspend and timestamp-0 sentinels,
`isStoragePath(nullptr)` UB, parser edges, `dockWakeInput`
bounds, concurrency/restart unmodelled, and that nothing pins
which behaviours are Android-only vs shared vs Linux-responder).
The `NanoMenuMtp.cpp` review filed the caller glue. Those are
cited, not re-raised; below is the header as a contract — what a
caller can and cannot rely on from these declarations alone.

Evidence: the file read in full at base; includers and call sites
checked (`NanoMenu.h` members, `NanoMenuMtp.cpp`,
`NanoMenu.cpp`, `NanoMenuInput.cpp`, `NanoDockWake.h`);
`sources.txt` classification checked (`[core]` line 138,
`[test-unit]` line 450). The header compiles standalone
(`g++ -std=c++17 -fsyntax-only`, includes only `<cstdint>`,
`<string>`, `<vector>`), and the inline state machines
(`DpAltFlag`, `DockWake`, `DockSettle`, `screenOffClock`,
`storagePending`, `responderInUse`) were probe-run from a base
extract. No device, Android or Linux-responder run; the `.cpp`
bodies were read only where the header's contract depends on
them.

## Architecture verdict

The shape is right as a decision layer: pure state machines and
parsers with the device-evidence reasoning written down at
unusual length, no I/O, no globals, inputs as values, and the
one genuinely shared piece (byte counting/activity/writing for
both Android's MTP host and Linux's umtprd) parameterised by a
thread predicate. Weaknesses are at the contract edges the
comments don't reach: it is an Android gadget/dock/adb/DP-alt
header living in `[core]` under `namespace android`, the time
and identity domains are bare integers with the clock choice
documented for exactly one class, several edge-consuming APIs
mark work done before the caller has done it, and the
bool-soup signatures let safety-relevant arguments transpose
silently.

## Medium-high

### 1. `DpAltFlag::look` consumes the publish before it happens

`look()` (`:464-476`) advances `state_` and returns the string
to publish; there is no acknowledgement, retry or read-back in
the contract. The caller does `property_set(kDpAltProp, ...)`
and ignores its result (`NanoMenuMtp.cpp:1587-1592`). If that
set fails — property service busy, SELinux denial after a
policy change, process killed between `look()` and the set —
the flag is never published again until the alternate-mode
state next changes, because every later look returns `""`.
That defeats the header's own stated purpose ("A Nano's first
look always publishes it, so a stale value from a Nano that
ended is replaced", `:449-450`): the one look that was meant to
replace a stale `2@…` can be lost silently, and system_server
keeps acting on the stale value indefinitely. The neighbouring
`adbUsbTick` shows the missing half exists elsewhere in the
same caller: it reads the property back and re-publishes if
another Nano cleared it. `DpAltFlag` has no equivalent, and its
API shape (consume-on-look) makes adding one the caller's
problem to invent. The same consume-before-done shape recurs
in `takeStopNotice`/`takeBusyNotice` (`:226-229`, log-only, so
harmless) and `DeviceRole::takeBackFromHost` (`:351`, where a
caller that takes it and then fails to re-apply has lost the
one-shot), but `DpAltFlag` is where the lost edge is
load-bearing.

### 2. A fresh `DpAltFlag` trusts the cached connector it exists to distrust

The `lost_`/`offSeen_` guard (`:480-482`) only works if this
instance observed the alternate mode being lost. A fresh
instance — Nano restarted, overlay/home takeover, second Nano
process taking the typec lock — starts with `lost_ = false`,
so its first look with `altMode && connected` publishes `2@…`
(probe-verified: `2@1000`). But `connected` is precisely the
cached DRM status the comment says "reads connected for
minutes" after a dock unplugged while the Cube slept
(`:461-464`). The sequence the guard was built for — dock with
monitor unplugged asleep, dock alone plugged back in, connector
still reading connected — publishes `1@…` only if the same
process saw the loss; across a Nano restart in between it
publishes `2@…` and system_server adds the gone monitor back,
the dockghost52 failure. Nothing in the header states the
instance must outlive the sleep, must be seeded from the
previously published property, or that a first-look `2` is
weaker than a later one; the comment instead presents the
first look as the trustworthy replacement. The state that
matters (was a monitor lost without a disconnected reading?)
is process memory, while the thing it guards is a property
that outlives the process.

### 3. Android platform facts in `[core]`, gating left to every caller

`sources.txt` puts `NanoUsbGuard.cpp` in `[core]` (line 138),
so this header compiles into the Linux build whole: Android
process names (`:55-56`), FunctionFS endpoint paths, adbd's
`sys.usb.adb.disabled` dance (`AdbUsbPause`, `:358-382`),
system_server's DP-alt property (`kDpAltProp`, `:449`),
SurfaceFlinger layer-stack reasoning (`DockSettle`), FUSE
storage paths (`/storage/emulated`, `/mnt/media_rw`), and
`namespace android` itself. The Linux responder support is one
predicate (`isResponderThread`, `:112`) and a comment. Which
classes may run on which platform is nowhere in the header:
`usbModeTick` gates on `nanoseam::usbtransfer::nanoSetsGadget()`,
but `dockTick` and `adbUsbTick` are called unconditionally from
the same core TU (`NanoMenuMtp.cpp:746-748`), so on Linux the
DP-alt property is published to the compat property store with
no consumer and the adb-pause state machine runs against a
gadget/adbd that do not exist there — harmless today only
because the properties are inert on Linux, which is a property
of the current consumers, not of this contract. This is the
shared-core/platform-seam pattern inverted: the platform
detail is in core, the seam (`nanoSetsGadget`) is in the
caller, and a future caller who trusts the header compiles
Android behaviour into Linux silently. (The test review filed
that the suite cannot detect this; the header offering no
platform split is the subject-side half.)

## Medium

- **One bare `int64_t` for two clocks, documented for one
  class.** Every `nowMs` parameter is the same type, but
  `DpAltFlag` requires boot time ("which runs while the SoC
  sleeps; the steady clock does not", `:447-448`) while the
  other classes' gap/hold logic is written for the caller's
  steady clock (`mtpNowMs()`), which pauses in suspend. The
  header never states the domain for `Cable`, `Activity`,
  `Stall`, `Writing`, `DeviceRole`, `AdbUsbPause` or
  `HostSearch`, so passing boot time to them (suspend gaps
  then fire every gap restart and expire every hold at once)
  or steady time to `DpAltFlag` (system_server's debounce
  compares against boot time) both compile and look correct.
  `readMtpThreads` (`:290-292`) additionally encodes "never"
  as `lastUpMs == 0`, so a first look at time 0 is
  indistinguishable from never-up. (Suspend behaviour of the
  production clock is already filed in the test review; the
  unstated per-class domain is the header's.)
- **Bool-soup signatures transpose silently, including the
  safety gate.** `DeviceRole::update(bool udc, bool host, …)`
  (`:345`) is the "never set the gadget while docked" gate;
  `update(host, udc, now)` compiles and inverts it.
  `Watchdog::check(hostAlive, linked, active)`,
  `Cable::update(raw, hostLink, …)`,
  `Writing::update(up, pid, bytes, receiving, …)`,
  `docked(dpConnected, dpAltMode, hostPartner)`,
  `holdDockAwake(isDocked, asleep, powered)` and
  `storagePending(threadWaiting, pendingKb, storageBusy,
  devsKnown)` are the same shape. `StallLook` (`:186-193`)
  shows the named-field alternative was available in this
  very header. Two defaults make omission the unsafe choice:
  `storagePending(..., devsKnown = false)` (`:259`) re-enables
  the system-wide backlog the comment spends a paragraph
  warning against (probe: backlog alone returns true by
  default, false when the caller remembers the argument),
  and `DpAltFlag::look(..., connected = false)` silently
  downgrades every monitor to a dock-alone `1@…` if a caller
  forgets it.
- **Identity is a bare pid, and `pickMtpHost` throws away what
  it learned.** `HostCandidate` carries pid + name + endpoints,
  but `pickMtpHost` returns only the pid (`:74`); whether it
  was found by endpoints — which `HostSearch::due` needs
  (`:85`) and which decides how much the identity can be
  trusted — must be re-derived by the caller from its own
  scan, racing process exit/reuse between the two. Downstream,
  `Activity`/`Writing`/`MtpCount` key everything on that pid
  with no start-time or generation in the interface, so the
  header cannot express "same pid, new process"; the guard
  lives entirely in caller code the contract never mentions
  (the test review filed the untested same-pid restart; the
  interface having no place to put the disambiguator is this
  file). `OpenFile` is the same shape: `key` is "device and
  inode" squeezed into a `uint64_t` by a caller-side packing
  the header doesn't specify, while `dev` is carried
  separately (`:178-183`) and can disagree with whatever the
  key encodes; negative `size`/`ageMs` are accepted values.
- **`MtpCount`'s predicate is an untyped, nullable function
  pointer.** `explicit MtpCount(bool (*counts)(const char*) =
  isMtpThread)` (`:129`) accepts `nullptr` (probe: constructs
  fine; `update` then calls through it, `NanoUsbGuard.cpp:157`)
  and accepts the two predicates interchangeably — the two
  members sit adjacent in `NanoMenu.h:5211-5212`
  (`mMtpCount`, `mResponderCount{isResponderThread}`), and
  swapping them compiles, counting `io_thread` on Android
  (nothing) and MTP threads on Linux (nothing) with every
  downstream state machine reading a permanently quiet host.
  A named enum or two tag types would make the platform
  choice explicit; a raw pointer also cannot capture context,
  which is why thread-name knowledge is frozen into two free
  functions.
- **Nullability and lifetime are per-function folklore.**
  `isMtpEndpoint`/`isMtpThread`/`isResponderThread` accept
  `nullptr` (checked in the `.cpp`); `isStoragePath` does not
  (already filed); `statState`/`meminfoPendingKb`/
  `cgroupV2Path`/`storageLookPath` state nothing.
  `screenOffClock(true, nullptr)` returns `nullptr` while
  `screenOffClock(false, nullptr)` returns `"powersave"`
  (probe-verified), and the returned pointer's lifetime
  (borrowed `userMode` vs literal) is unstated — the current
  caller passes a stack buffer and consumes it immediately,
  which the header nowhere requires. `kMtpAppProcess` et al.
  are `constexpr const char*`, fine, but `dpAltValue` accepts
  a negative or regressing `sinceBootMs` and formats it
  verbatim (`2@-5`, probe-verified) into a property whose
  consumer debounces by comparing timestamps.
- **Reset/initialisation surface is inconsistent, so reuse
  semantics are caller knowledge.** `Cable` and `AdbUsbPause`
  have `reset(first-look)`; `Watchdog` and `HostSearch` have
  `reset()`; `DeviceRole` has `plugged()` (partial: clears
  `ready_`/`counting_`, keeps `wasHost_`/`seen_`);
  `DockWake` has `sleep()`; `Activity`, `Writing`, `Stall`,
  `MtpCount`, `DockSettle` and `DpAltFlag` have nothing.
  Default-constructed state is therefore load-bearing and
  different per class: `DockWake` without `sleep()` wakes on
  the first docked look (probe-verified), `DockSettle`'s
  first look is never a change even if the display is
  mid-move (probe-verified), `DpAltFlag`'s first look always
  publishes (finding 2). A caller reusing these across a
  mode switch, lock takeover or process restart has no
  uniform way to re-baseline, and the header doesn't say
  which classes are single-lifetime.
- **No threading or reentrancy contract.** Nothing states
  these objects are single-threaded, yet they are members
  driven from the USB-C thread while other state
  (`mUsbRoleOk`, atomics in `NanoMenu.h`) is read by the
  apply worker; `take*` methods mutate in what looks like a
  getter. The test review filed concurrency as unmodelled;
  the header not stating the ownership rule is what lets a
  future caller share one across threads in good faith.
- **Inline helpers overstate their inputs.**
  `responderInUse(false, false, true)` is true (probe): an
  `active` left over from before disconnect keeps the
  responder "in use" with `up == false`, so the composition
  is only correct if `Activity` is guaranteed to lapse first
  — unstated. `docked()` counts any DP-connected connector
  or any host partner (a hub, an OTG adapter) as "docked"
  for wake purposes, and `DockWake`/`DockSettle` take raw
  booleans with no debounce, unlike `Cable` in the same
  header: one glitched look wakes the Cube or marks the
  display changing for `kDockSettleMs`. That may be the
  right trade at a 1 s look cadence, but the header presents
  `Cable`'s debounce as necessary for the cable flag and is
  silent on why dock inputs need none.

## Medium-low

- `Stall::copyDevs` and `cgroupV2Path` return containers/
  strings by value and `StallLook` carries a vector, so the
  once-a-second tick allocates; no `noexcept` anywhere, so
  allocation failure propagates into tick code with no stated
  boundary. Minor at this cadence, but the header is
  otherwise careful about per-look cost (`kLinkGraceMs`
  comment counts files per second).
- Constants are a flat public list with no grouping by
  platform or subsystem, and several are only meaningful
  together (`kActiveHoldMs < kStallMs` is load-bearing per
  the `mtpInUse` comment but asserted nowhere in the header;
  the test file's static_assert is the only guard).
- `Watch`/`check` naming: `Watch::Apply` means "set MTP up
  again", `settling()`/`watching()`/`armed()` are three
  different "something is happening" predicates with no
  summary of which the caller should gate on; the caller
  indeed gates on `settling()` in one place and `watching()`
  in another, correctly, but by caller knowledge.

## Checked and cleared

The header is self-contained and compiles standalone; includes
are minimal and used; no globals, no I/O, no platform headers;
the decision-layer split itself (pure state machines, caller
does `/proc` and property writes) is the right seam and the
comments record device evidence (test 43/44/47/48,
dockghost52) next to the constants it justifies. `StallLook`
as a named-field struct, `OpenFile`/`ThreadIo`/`HostCandidate`
as value types, and the `needsDetail`/`copyDevs` two-phase
look (don't read detail until needed) are good contract
shapes. `dpAltValue`'s encoding, `readMtpThreads`' grace
window arithmetic (including the `nowMs >= lastUpMs` guard),
and `storagePending`'s devs-known logic are correct as
written; the findings above are about defaults, domains and
consumption, not those bodies. Behavioural defects in the
`.cpp` and coverage gaps are already filed in the test
review and not repeated here.

## Gaps

Static review plus probe of the inline functions from a base
extract; the `.cpp` bodies were read only for contract
questions (null checks, predicate call), not re-reviewed.
No device, Android, system_server or Linux-responder run, so
whether `property_set` for `kDpAltProp` can actually fail in
the shipped SELinux policy, how often Nano restarts across a
dock sleep (finding 2's reach), and whether Linux's inert
dpalt/adb properties have any consumer outside this tree are
assessed from call sites, not observed. Tip is byte-identical,
so no tip delta to assess.
