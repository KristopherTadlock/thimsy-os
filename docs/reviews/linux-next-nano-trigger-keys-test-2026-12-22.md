# Adversarial review: `nano/test/unit/NanoTriggerKeys_test.cpp` (420 lines, 21 tests)

Reviewed at queue base `373eaef6`. At current linux-next tip `6ec58779c`
this file changes only in its header comment (DraStic-wrapper removal);
the subject `nano/NanoTriggerKeys.h` there extracts the press/release
points and hysteresis rule into a shared `NanoTriggerGate.h` with the
same formulas, and none of the findings below touch the changed lines,
so they all stand at tip. Review only; no fixes.

Subject: the header-only L2/R2 synthesis gate — `configFor` (which axis
is a trigger, per-side key-bit suppression), `Gate` (hysteresis edges,
queued key events, `observe` drain state, `resyncSide`, analog pull),
`readCaps`/`probeOnce` (evdev capability probing), the per-fd gate
table (`gateOf`/`forget`), `readEvent`/`observe`/`resync` fd wrappers,
and `isPolicyKey`. Production callers: `NanoMenu.cpp`
(`readEvent`/`observe`/`gateOf(fd).analog`), `NanoMenuInput.cpp`
(`forget` on device open, `isPolicyKey`, `resync` after SYN_DROPPED),
`NanoControlCenter.cpp` (`observe`). Wiring: `nano/build/unit-closure.txt`
(`NanoTriggerKeys_test - -`), `tests/unit/test_nano_units.py`
(`triggerkeys`), `nano/build/sources.d/sync54.txt`.

Dedupe: the `NanoTriggerPins.cpp` / `NanoTriggerPins_test.cpp` reviews
cover the separate trigger-pin provisioning subject, `NanoHotkeys.cpp`
the provisioning run, and `test_gamepad_trigger_targets.py` the
Java/settings trigger-target rules; none covers this gate's probing or
fd table. `nano/NanoTriggerKeys.h` itself is still in the queue (303
lines); subject defects below are framed as what this suite fails to
pin, and the header review may revisit them from the other side.

Run evidence (VM, base extracts, sha256-verified against the laptop):
no system gtest here, so the suite was built with ASan+UBSan against a
minimal local gtest shim (TEST/EXPECT/ASSERT only) — 21/21 pass. Fourteen
subject mutations were then run through the same build; every one
survived (listed per finding), plus a `pop` mutation that hangs the
suite (L3) and two controls that were killed (synth ignoring the key
bit: 3 failures; press point +1: caught by the header's own
static_assert). A probe harness verified the queue-overflow, fd-alias,
broken-range and partial-read behaviours quoted below. No device,
uinput, or Android run; the real gtest/CI harness was not executed.

## Verdict

The pure gate logic is pinned unusually well: exact press/release
boundaries on three axis scales, hysteresis wobble, per-side key-bit
suppression, bipolar-stick rejection, ordering before SYN_REPORT,
drain-observe and resync hysteresis. The blind spot is everything that
touches a real fd: the capability probe that decides what a pad is has
no success-path coverage at all, the Z/RZ trigger path is only ever
exercised by constructing a `Gate` directly (never through the
`readEvent`/`observe` entry points production uses), and the per-fd
table's aliasing and negative-fd guard are untested even though
production calls `forget(fd)` before checking `fd >= 0`.

## Medium

### M1. `readCaps` and the `resync(fd)` success path have zero coverage; swapping keys, axes or sides survives
The only fd-backed tests use pipes, where every ioctl fails:
`ADeviceIsProbedOnlyOnItsFirstTriggerLikeAxis` and
`ResyncOnADeviceThatCannotBeReadLetsGo` pin the failure path only.
Nothing exercises a successful `EVIOCGBIT(EV_KEY/EV_ABS)` bit test,
`EVIOCGABS` range read, or `resync`'s per-side `EVIOCGABS(s.axis)`.
Mutation-verified survivors, each 21/21 green: `readCaps` swapping the
BTN_TL2/BTN_TR2 key bits; `readCaps` swapping the brake/gas ranges;
`resync(fd)` reading the *other* side's axis. Any of these in
production means a pad that sends its own L2 key gets a second
synthetic press (or loses the right one), L2/R2 thresholds are read
from the wrong axis, or a SYN_DROPPED resync resurrects the wrong
trigger — and this suite, the gate's only host test, would not notice.
The pipe fake cannot answer ioctls; a fake needs either uinput or
splitting the bit/range decoding out of `readCaps` so it can be fed
canned bitmaps.

### M2. The ABS_Z/ABS_RZ trigger path is never driven through `readEvent`/`observe`; dropping Z/RZ from `isTriggerAxisCode` survives
Every Z/RZ test (`AUnipolarZIsATrigger...`, `BrakeAndGasWinOverZ`, the
analog RZ case) constructs a `Gate` via `gateFor(caps)` and calls
`feed` directly. Production never does that: pads are reached through
`readEvent(fd, &ev)` / `observe(fd, ev)`, which first gate on
`isTriggerAxisCode` and `probeOnce`. Mutation-verified: removing
`ABS_Z`/`ABS_RZ` from `isTriggerAxisCode` leaves 21/21 green, yet on an
xpad Xbox 360 pad or gammapad's 0x02fd identity (the exact devices the
Z/RZ branch exists for) no axis event would ever probe or feed the
gate, so L2/R2 would simply never press in the menus. Same shape:
removing `probeOnce` from `observe(fd, ...)` also survives — the drain
tests pre-configure the gate by hand, so a drain that reaches a device
before any `readEvent` (state then never tracked, a held trigger
pressing on its next move instead of being held-without-press) is
unpinned.

### M3. Per-fd table aliasing and the `forget(-1)` guard are unpinned; production relies on the guard
`gateOf` is `sGates[(unsigned)fd % 1024]` (header:249-252).
Probe-verified: `gateOf(41) == gateOf(1065)` and
`gateOf(-1) == gateOf(1023)`. Two simultaneously open input devices
whose fds are congruent mod 1024 share one gate — probing, held state
and queued keys cross between pads, and `forget` on one clears the
other; no test uses an fd ≥ 1024 (the suite's fake fds are 7, 41, 42,
43 and pipes). The negative side is load-bearing today:
`NanoMenuInput.cpp` calls `nanotrig::forget(fd)` immediately after
`open(...)` and *before* its `fd >= 0` check at all three open sites
(lines 97, 185, 262), so a failed open relies on `forget`'s own guard
to avoid clearing gate 1023's device. Mutation-verified: deleting that
guard survives 21/21 (`forget(-1)` is never called; `readEvent(-1)`,
`observe(-1)` and `resync(-1)` are tested, `forget(-1)` is not).

### M4. `configFor` asymmetries and broken-range fallback are unpinned
Mutation-verified survivors: the left Z branch checking `c.ry` instead
of `c.rx` (every left-Z test sets both or neither, so a pad with only
ABS_RY would wrongly gain/lose its left trigger), and the right side
preferring a unipolar RZ over GAS (`BrakeAndGasWinOverZ` checks only
the left; its RZ stays bipolar, so right-side precedence is
unexercised). Probe-verified current behaviour the suite also does not
state: a *present but broken* brake range (0..0) blocks the Z fallback
entirely — `configFor` takes the brake branch, `sideFrom` returns
axis -1, and a valid unipolar Z with RX is ignored (same for broken
gas vs RZ). `AnEmptyOrBrokenRangeMakesNothing` sets the broken ranges
with no valid fallback present, so whether "brake wins" should extend
to a broken brake is neither pinned nor documented.

## Low

### L1. Non-zero axis minimum is unpinned for press points and analog pull
Every range in the suite starts at 0 (bipolar Z/RZ are rejected before
their minimum matters). Mutation-verified survivors: `pressPoint`
ignoring `min`, and `analog` ignoring `s.min`. The subject is correct
today (probe: range 100..355 gives press 228, release 196, pull 0 at
min and 0x7fff at max), but a pad reporting a non-zero-minimum trigger
axis would regress silently. One `range(100, 355)` case pins both.

### L2. Gate queue/configure/feed contracts are unpinned; overflow drops an edge while reporting success
Mutation-verified survivors: `kQueue` 2→1 (no test ever holds two
queued keys — `drive` pops after every feed); `configure` no longer
clearing held state or the queue (every `configure` in the suite is on
a fresh gate); `feed` returning true when it queued nothing (no test
asserts a false return); and `step` dropping its `EV_ABS` type check
(the key/syn events in `ObserveTouchesOnlyTriggerAxes...` reach
`Gate::observe` only after the fd wrapper's filter, and their codes
are not trigger axes anyway). Probe-verified overflow: feeding
press/release/press without popping returns true three times, flips
`down` to held, and silently loses the third edge — a consumer that
ever feeds twice before popping (the header comment assumes it never
does) ends with a stuck or missing key and no signal. The suite
should state the contract it relies on, whichever side is intended.

### L3. Harness loops are unbounded; a queue bug hangs CI instead of failing
`drive` pops `while (g.pop(&k))`, and both pipe tests loop
`while (readEvent(...))` with no iteration bound. Mutation-verified:
removing `mCount--` from `pop` hangs the suite (killed by timeout)
rather than failing a test. The `fcntl(..., O_NONBLOCK)` results are
also unchecked — if that call ever failed, the empty-pipe reads would
block forever instead of failing. A bounded loop (or an ASSERT on
`fcntl`) turns both into ordinary failures.

### L4. Partial reads, EOF and EINTR on `readEvent` are untested
Probe-verified: writing 10 bytes of an `input_event` to the pipe makes
`readEvent` return false *and consume the bytes*; the remaining 14
bytes are likewise consumed and discarded, so the stream is desynced
with no recovery. evdev normally returns whole events for a
`sizeof(input_event)` read, so this is mostly theoretical, but EOF
(device unplug, read returns 0) and EINTR take the same false path as
EAGAIN and no test states that callers may treat them alike.

## What is pinned well

Exact boundaries (16383/16384, 12288/12287; 127/128, 96/95; 511/512,
384/383) and the 0.5/0.375 constants against the padd and gammapad
scales; one press/one release across the full plan sequence with
hysteresis wobble; side independence; no second press when the pad
sends the key, per side; bipolar Z/RZ never a trigger, with and
without brake/gas; unipolar Z without RX treated as the right stick;
analog pull endpoints, mid-scale and both clamps, including for a
key-sending pad; synthetic key timestamp and its position after the
axis event and before SYN_REPORT; probe-on-first-trigger-axis (brake)
with stick events passing through unprobed; policy-key codes pinned to
gammapad's 0x290/0x291 with the type check; drain-observe semantics
(release thrown away is not held, pull thrown away is not a later
press, waiting keys kept); resync hysteresis at both points,
unreadable-side release, queued-key drop, and non-synth side left
alone.

## Gaps

No real gtest/CI run (minimal shim on the VM); no uinput or device
run, so M1's success path is shown untested rather than exercised; no
Android build of the header; tip behaviour inferred from the
`NanoTriggerGate.h` extraction diff, not re-run at tip.
