# Adversarial review: `nano/test/unit/NanoWriteBuffer_test.cpp` (711 lines)

Reviewed at queue base `373eaef6` (19 cases). Current `linux-next` tip
`b7f38abd` is byte-identical for this test, `NanoWriteBuffer.cpp`,
`NanoWriteBuffer.h` and `NanoWriteBufferCap.h` (empty diff
`373eaef6..origin/linux-next` over all four), so every finding stands
at tip. Review only, no fixes.

Dedupe: the `NanoMenuMtp.cpp` and `NanoUsbGuard_test.cpp` reviews
already cover the write-buffer loop's wiring and the stall watch's
consumer side; this report does not re-raise those. It measures the
suite itself and the controller shapes the suite never presents.

Evidence: full read of the test, `NanoWriteBuffer.h/.cpp`,
`NanoWriteBufferCap.h`, the caller (`writeBufferLoop` /
`wbufFindDisks` in `NanoMenuMtp.cpp`) and the harness
(`tests/unit/test_nano_units.py::test_writebuffer`, which pins all 19
case names by name — deleting a case goes red). Built standalone at
base with ASan/UBSan: **19/19 pass**. 20 subject mutations compiled
and run: **11 stayed green, 9 went red**. The unpresented shapes
below were probed directly against the base code.

Verdict: a strong behavioural suite for the controller's happy
physics — reads-vs-writes steering, slowest-device arbitration,
removal, suspend gaps and write-only-on-change are all pinned and
several mutations die at once. Its blind spots are the failure
shapes around the measurements (a stat or parent-stat read that
fails, a device whose identity changes under the same number) and a
set of timing/threshold constants the tests read back from the
header instead of pinning, so changing them changes the expectation
with them.

## Medium-high

1. **A parent-stat read that fails on alternate looks freezes the
   measurement and the cap jumps to 32 MiB mid-copy — never
   presented.** Once `parentWanted` latches, the caller reads the
   disk's stat only when wanted (`NanoMenuMtp.cpp` writeBufferLoop);
   a failed read leaves `parent.ioTicksMs == -1`, so `fromParent`
   flips false for that look. `Device::look` treats any
   `fromParent` change as `fresh`: rate/util are not updated and the
   `writing`/`writesInFlight` hold is skipped. Alternating
   success/failure therefore makes *every* look fresh. Probe-verified
   at base: a partition writing 30 MiB/s with parent reads failing
   every other look keeps a frozen rate/util, `written()` expires
   after `kWrittenHoldMs`, and the applied cap goes to the 32 MiB
   idle size while the copy is still running — the exact
   save-waits-behind-the-buffer failure the controller exists to
   prevent — and it never recovers while the toggling continues.
   The suite's partition case (`APartitionWhoseIoTicksStayStillUsesItsDisk`)
   presents only a parent that reads cleanly forever. The sibling
   shape is also unpresented: a device whose own stat read fails is
   omitted from `looks` by the caller, and `Controller::look`
   forgets omitted devices outright, so one transient read failure
   during a copy resets a card to its 4 MiB start (or, as the only
   device, sends the cap to 32 MiB first). No case presents an
   unreadable stat (`sectorsWritten == -1`) to either `Device` or
   `Controller`.

## Medium

2. **Timing and threshold constants are read back, not pinned.**
   Expectations are computed from `kWrittenHoldMs`, `kIdleBackMs`,
   `kBusyHoldMs` and friends, so mutating the constant moves the
   expectation with it. Mutation-verified green: `kShrinkUtilPct`
   90→99, `kWrittenRate` 4→8 MiB/s, `kWrittenHoldMs` 1500→500,
   `kIdleBackMs` 3000→1000, `kBusyUtilPct` 50→90,
   `kBusyInFlightMs` 500→2000. The averaged rate/util are likewise
   unpinned: replacing the 0.7/0.3 rate average with the instant
   rate, and `utilAvg_` with `util_`, both stay green, so the
   smoothing the shrink rule depends on can be deleted silently.
   (For contrast, `kGrowUtilPct`, `kShrinkMs`, `kKeepRate`,
   `kWakeDirtyBytes`, `kMaxGapMs`, the grow dirty threshold, the
   parent-silent count, the writes-in-flight hold, the ended flag
   and the busy-hold expiry all go red when mutated.)

3. **The simulation proves the controller against its own physics.**
   `Sim` writers refill the buffer instantly to the cap every
   100 ms step, `dirty` is exactly the queued share (no
   writeback/background split, no kernel expiry), device speed and
   utilisation are step functions whose thresholds (10 MiB,
   20 MiB) sit where the controller's grow rule wants them, and
   looks arrive at exactly the requested cadence — never late,
   jittered or coalesced, although the real loop sleeps
   `nextMs - elapsed` after file reads that can block on a busy
   card. Nothing asserts the quantity the feature exists for —
   save/fsync latency behind the buffer — only throughput and cap
   ranges, and the settle assertions are wide (8–24 MiB, ≥80% of
   fast rate). A controller that oscillated inside those bands, or
   behaved badly under late looks, stays green.

4. **Device identity is the bare `st_dev`, and changes under it are
   never presented.** `Controller::find` matches on `dev` only:
   probe-verified, re-listing the same number as `Kind::Internal`
   after `Removable` keeps the removable kind and its 4 MiB cap
   (the caller's `wbufFindDisks` has the same first-wins shape).
   A counter reset under the same number (card swapped without an
   intervening unlisted look) is treated as `fresh` for measurement
   but keeps the old cap, `started_` and written-hold:
   probe-verified, a card grown to 24 MiB stays at 24 MiB with
   `started() == true` after its counters restart from near zero,
   so the next copy inherits the previous card's buffer instead of
   the 4 MiB start. `ARemovedCardIsForgotten` covers only removal
   followed by re-listing.

## Low-medium

5. **The parsers accept shapes the suite never presents.**
   `parseDiskStat` accepts negative fields (probe: all-negative
   input returns true with `sectorsWritten == -7`), a garbage tail
   after field 10, exactly 10 fields despite the comment that every
   kernel since 2.6 has 11+, and an overflowing field silently
   clamped by `strtoll` to `INT64_MAX` — which then poisons the
   next look's delta arithmetic. `parseInflight` accepts negative
   reads and trailing extra fields. The kernel files are trusted
   input, so this is robustness rather than exposure, but the
   suite's three parse shapes (15 fields, 11 fields, truncated)
   pin none of it; mutating the field floor `n < 10` to `n < 11`
   also stays green.

6. **Boundary and failure arms sampled once or never.** Unpresented:
   util exactly at `kGrowUtilPct`/`kShrinkUtilPct`, dirty exactly
   at half the cap (the grow condition is strict `>`), the
   slowest-device tie broken by rate (reversing the tie comparison
   stays green), `dirtyBytes == -1` (meminfo unread: probe shows a
   starved card then never grows, cap pinned at 4 MiB while
   written), an empty device list mid-session (probe: cap jumps to
   32 MiB at once while still `fast()`, `ended` deferred to the
   idle-back timeout), `writeFailed()` during a fast session (only
   the idle retry is pinned), a gap of exactly `kMaxGapMs`, and a
   backwards clock. Each is a one-case addition; together they are
   the arms a refactor of `Controller::look` would most plausibly
   break.

## Cleared

- Reads never steer: read-hard-while-writing-little and
  read-only-after-copy are pinned at two utilisation levels each,
  and deleting the writes-in-flight hold goes red.
- Slowest-device arbitration, restart-from-start-cap after idle,
  and removal/reinsertion are pinned end-to-end through `Sim`.
- Cap bounds 4–64 MiB, write-only-on-change, first-look 32 MiB and
  light-look cadence are pinned; the harness pins all 19 case
  names, so case deletion is visible.
- A suspend-length gap measures nothing and ends the session
  cleanly (probe: `ended` once, back to 32 MiB, device restarted).
- Shared-core shape is right: the controller is platform-free, the
  cap rules live in the dual-licensed header both builds compile,
  and only the sysctl writer differs behind the seam.

## Gaps / evidence limits

- Host-only: no device run, no real sysfs stat/inflight files, no
  kernel writeback behaviour; `Sim` physics are the test author's
  model of the owner's Cube measurements, taken as given.
- Mutations were single-point edits to the subject, compiled and
  run standalone; the repo harness itself was read, not run.
- The caller was read for reachability of the failure shapes
  (parent-stat and stat read failure, first-wins device identity);
  `NanoMenuMtp.cpp` itself was reviewed earlier in the queue and
  is not re-reviewed here.
