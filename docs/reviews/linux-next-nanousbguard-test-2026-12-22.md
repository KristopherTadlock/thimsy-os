# Adversarial review: `nano/test/unit/NanoUsbGuard_test.cpp`

Reviewed at queue base `373eaef6` (1,103 lines, 42 tests) against its subjects
`nano/NanoUsbGuard.h` (489 lines) and `nano/NanoUsbGuard.cpp` (476), and the
principal caller `nano/NanoMenuMtp.cpp`. Current linux-next `5567085d` leaves the
test, both subjects, and the caller byte-identical, so every finding stands at
tip. PR #164 (`af0ddc04`) likewise leaves test and subjects byte-identical (its
only caller change drops a DraStic check in `dockNoticeHome()`). Review only; no
fixes.

Run evidence: standalone host build of the shipped test + subject with the repo
gtest stand-in, ASan+UBSan, **42/42 passed**. Eight targeted single mutations of
the subject were each rebuilt and run: **all eight stayed green** (named below).
Several behaviours were probe-verified with a small program including the
shipped header.

Deduped against prior PR #160 reviews, cited not re-raised: NanoMenuMtp (caller
glue — dual-process `usbModeTick` ownership, detached threads, apply success not
requiring endpoints, unauthenticated MTP; and its coverage note that only these
pure helpers execute), test_nano_units (Python wiring pins are patch-text,
dead-branch mutations pass them, weaker unsanitized flags on that path).

## Verdict

A strong scenario suite: device-evidence regressions (tests 43/44/47/48,
dockghost52) are modelled faithfully, most state machines are driven to exact
timing boundaries, and it genuinely runs in CI several ways — Python host build
(unsanitized, 31 of 42 tests name-pinned), host Makefile `check-unit-0`/
`check-unit` (ASan+UBSan), CMake/CTest (ASan+UBSan, system gtest), plus Soong
presubmit outside GitHub CI. False confidence concentrates where the fake is
more authoritative than production: **partial `/proc` reads, single-instance
identity, and self-oracle constants**. The state machines are proven given
clean, complete inputs; production feeds them best-effort reads whose failure
mode is "idle, nothing open", and that shape is never modelled.

## Medium-high

1. **Partial thread reads double-count in `MtpCount`; the fake is
   all-or-nothing.** `MtpCount::update` (`NanoUsbGuard.cpp:154-183`) drops a
   thread absent from one look from `last_`; when it reappears it is "new" and
   **all** its cumulative counts are added again (probe-verified: +1000
   counted, absent one look, returns +500 later → `moved=3500`, not 1500). The
   caller produces exactly that shape: `mtpThreads` (`NanoMenuMtp.cpp:291-326`)
   `continue`s past a counted thread whose `comm`/`io` read or `rchar:`/`wchar:`
   parse fails, yet still returns `true`. One transient read failure of the
   long-lived `MtpServer` thread re-adds its lifetime counts — a phantom jump
   into `Activity` (keeps the Cube awake), `Writing` (holds card scans), and
   `Stall` arming. The test models only total failure (`read=false`,
   test:680-684) and clean worker turnover (test:666-676); a look omitting a
   previously counted thread, then restoring it, is never fed. Same shape:
   duplicate tid entries in one look each add the delta, and on the Android
   path `refused` is `nullptr`, so an `EACCES` omission is indistinguishable
   from thread death.
2. **Stall detail is authoritative in the fake, best-effort in production.**
   The `look()` helper (test:182-193) always supplies the true open-file list
   and true `pendingIo`. Production cannot distinguish "no file open" from
   "could not read": `mtpHostWriteFiles` (`NanoMenuMtp.cpp:423-459`) returns an
   empty vector if `/proc/<pid>/fd` won't open and silently skips fds whose
   fdinfo/stat fail, while the caller still sets `look.detail = true`
   (`NanoMenuMtp.cpp:1298-1302`). Unmodelled consequences: a watch in progress
   plus one unreadable look reads as the watched file closing → `disarm()`
   (`NanoUsbGuard.cpp:288-291`), abandoning a real stall with no reset; at
   watch start, unreadable files with `pendingIo=false` disarm as "copy ended"
   (cpp:269-276). `pendingIo=false` is also the failure value — meminfo
   unreadable → `kb=-1` → not pending (`NanoMenuMtp.cpp:331-336`), thread
   `stat` unreadable → not waiting — and test:450 pins
   `storagePending(false,-1,false)==false` without the integration consequence
   (told-as-stopped / reset while the card is busy). Mutation-verified
   companion: dropping `|| !look.detail` from `Stall::update` (cpp:266) passes
   42/42, because the helper always sets detail exactly when
   `needsDetail` asks — the direct contract is unexercised.
3. **Multi-file watch: one sibling closing disarms everything.** The watch set
   is every file written in the last `kStallFreshMs` in a process that also
   does Downloads/FUSE work, but the suite only ever watches one fresh file
   (plus an ancient bystander). Probe-verified: watch files 7+8, then 7 closes
   while 8 stays same-size → `armed=0, watching=0` (cpp:288-291) — an
   unrelated fresh file closing kills a genuine stuck-transfer watch. Also
   untested: one watched file growing while another is stuck (progress for
   both), duplicate entries for one file via two fds (production emits one
   `OpenFile` per fd; the lookup takes the *last* duplicate, cpp:285-287),
   key reuse after close+reopen at the same size (false continuity → reset),
   and file-order permutation (production is `readdir` order). The caller's
   key `(dev<<40) ^ ino` (`NanoMenuMtp.cpp:449`) collision space is outside
   the fake's small unique keys.
4. **`Stall` stays armed across a gap and a host-count reset.**
   `moved < 0 && !gap` disarms, but the gap branch only `unwatch()`es
   (cpp:250-258). Probe-verified: arm with a copy, then a look after
   `kActiveMaxGapMs+1` with the count reset (new host) → still `armed`; the
   next quiet look with a fresh file starts `watching` with **no movement
   since the gap/new host** — a stale arm can watch, and eventually reset, a
   file other work wrote. The existing gap test (test:516-518) asserts only
   `!watching()`; mutation-verified: changing the gap branch to `disarm()`
   passes 42/42, so the semantics are unpinned either way.
5. **Self-oracle constants and process names.** Most durations are asserted
   relative to the constants under test — `kPlugMs/kUnplugMs/kUnplugMaxMs/
   kGapMs` (test:35-88), `kActiveHoldMs`, `kStallMs/kStallNoticeMs/
   kStallBusyNoticeMs`, `kHostFindMs/kHostScanMs`, `kLinkGraceMs`,
   `kWriteHoldMs`, `kDeviceSteadyMs`, `kAdbPauseMs`, `kPendingKb` — so
   retuning e.g. `kStallMs` 25 s → 40 s or `kUnplugMs` 2 s → 5 s passes
   everywhere (only the relative `kActiveHoldMs < kStallMs` static_assert
   survives). These are device-evidence values, not arbitrary. Worse, host
   candidates are built from `usbguard::kMtpAppProcess`/`kMediaModuleProcess`
   themselves (test:828-845) and the caller compares `/proc` names against the
   same constants, so a typo in either literal (`.h:55-56`) breaks
   host-finding on device with every test green — exactly the build-43 failure
   class. Thread names, endpoint paths, storage paths, `kDpAltProp`, and
   `"powersave"` are pinned as literals by contrast. `kActiveBytesPerSec` is
   only bracketed to (200, 300] KiB/s, `kStallQuietBytes` to (49, 100] KiB,
   `kStallFreshMs` barely at all (900 ms vs 600 s ages).

## Medium

- **Responder failure modes other than refusal fall through to "idle".**
  test:723-741 covers refused counts → in use, as a pure composition. In
  `mtpResponderLook` (`NanoMenuMtp.cpp:1345-1365`), `/proc/<pid>/task`
  unreadable gives `read=false, refused=false` → idle while connected;
  `io_thread`'s `comm` unreadable gives `read=true, moved=0` → idle; partial
  refusal discards everything via `read && !refused`. The header rationale
  (`.h:276-282`: unknown must not read as idle) is honoured only for the
  `EACCES/EPERM` slice, and hand-composing `MtpCount+Activity+responderInUse`
  in the test cannot see the caller's other branches.
- **Caller composition and platform gating are re-implemented, not tested.**
  `look()` mirrors the caller's detail gating; `internalBusy` (test:463-466)
  re-implements `writebuf::storageBusy`'s empty-devs-means-any semantics
  instead of calling it; the responder test hand-composes the caller. The
  gating order (files → `copyDevs` → pending), the else-if notice-taking chain
  (reset suppresses notice-taking that look; stop suppresses busy), and the
  `nanoSetsGadget()` platform branch can all change without this suite
  noticing. Nothing pins which behaviours are Android-only (Cable/Watchdog/
  DeviceRole/Stall/HostSearch) vs shared (Activity/Writing/MtpCount) vs
  Linux-responder; the subject mixes Android gadget/dock/adb/DP-alt logic and
  the Linux responder in one `android::usbguard` TU, compiled here as one host
  TU, so a platform leak (Android props published on Linux) is undetectable.
- **Identity is single-instance throughout.** Never two threads with the same
  comm, though the header says MtpServer's event threads keep its name and
  AsyncIO is per-file — a mutation keying deltas by comm instead of tid
  passes. Tid reuse with one count lower and the other higher (full re-add
  double-counts the higher) is untested; only wchar-lower is. Host candidates
  never tie: two endpoint holders, duplicate named processes, app-endpoints
  vs module-endpoints ranking (6 vs 5) — tie-break is first-wins
  (`rank > bestRank`, cpp:123), i.e. `readdir` order, and the caller's full
  scan breaks at the first unnamed endpoint holder, so ordering decides
  identity in production and is unmodelled. Mutation-verified: `c.pid <= 0`
  → `c.pid == 0` in `pickMtpHost` passes (negative pid untested). Pid is
  identity for Activity/Writing/MtpCount; same-pid host restart is guarded
  only by caller code the composition omits.
- **Ordering/interleaving escapes, mutation-verified.** Deleting
  `unlinked_ = 0` in the Watchdog's host-missing branch (cpp:87) passes
  42/42 — the two miss kinds are never interleaved, and alternating faults
  never reach `Apply` (probe-verified: six alternating checks, `Wait` every
  time), though the header says "checks in a row that see MTP gone".
  `Cable`'s `hostLink` is constant within each scenario: down-with-link past
  `kUnplugMs`, then the link drops, unplugs immediately (probe-verified;
  held time counts from flag-down, not link loss) — unpinned either way, as
  is `reset()` while pending. Stall told/busy flags across a *second* watch
  are never asserted, so removing their clears in `unwatch()` escapes.
  `Writing`'s receiving refresh of `wroteMs_` is unpinned — the receiving
  loop never stops receiving, so expiry immediately on stop-receiving instead
  of after `kWriteHoldMs` passes. `DeviceRole::plugged()` while `wasHost_`,
  `udc && host` both true, and recovery after gadget-gone-without-host are
  untested. `HostSearch::reset()` is dead in production and barely pinned.
- **Boundary gaps.** Exact boundaries are usually pinned; missing: gap
  exactly `kGapMs` for Cable/DeviceRole (mutation-verified: `>` → `>=`
  escapes), `dt == kActiveMaxGapMs`, rate exactly `kActiveBytesPerSec`
  (mutation-verified: `>=` → `>` escapes; probe: exactly 256 KiB/s is
  active), `dt==0`/negative dt, bytes decreasing same-pid in
  Activity/Writing, `needsDetail` at delta exactly `kStallQuietBytes`/0/
  decreasing/`-1`, file age exactly `kStallFreshMs`, the stall-retry boundary
  (the retry test decides ~29 s after its wait loop, so `kStallRetryMs` could
  grow ~25 s green), `copyDevs` dedup/multi-dev/dev=0, and the
  `storagePending` truth table with `devsKnown=true` plus waiting/busy.
  Host bytes moving 12–63 KiB/look during a watch do not reset the stall
  timer (progress is only pending/growth) — a slow-but-moving receive can be
  reset; the suite jumps from +12 bytes to 100 KiB/s.
- **The clock fake diverges from production.** Tests drive `nowMs` backwards
  and across suspend-sized gaps; production `mtpNowMs()` is `steady_clock`,
  which never goes back and *pauses during suspend*, so the gap logic does
  not fire on resume — timers freeze across suspend rather than restart, and
  a stall watch can survive suspend with steady-time intact while the 60 s
  wakelock lapses in real time. The suite validates handling production
  clocks can't produce and doesn't model the actual suspend behaviour.
  `AdbUsbPause` has no gap guard at all (probe: two samples 99 s apart →
  paused), unlike Cable/DeviceRole. Timestamp-0 sentinels
  (`lastMs_/findMs_/scanMs_/resetMs_`) are relied on by tests starting at
  t=0; a first look at exactly 0 defeats the gap/rate-limit checks
  (probe-verified for Cable and HostSearch).
- **No per-program count floor; `GTEST_FILTER` unscrubbed.** The Python path
  name-pins 31 of 42 tests; the other 11 can be deleted or filtered out
  unnoticed there. The Makefile and CMake paths have no floor at all — a
  0-test green run passes — and no runner scrubs `GTEST_FILTER`, which the
  stand-in honours (filtered-to-zero exits 0). Only the aggregate `>0` in
  the host wrapper would catch filtering everything.
- **Concurrency/restart unmodelled.** All subject classes are unsynchronised;
  correctness rests on caller thread ownership, and two Nano processes each
  run per-process Cable/Watchdog/DeviceRole against shared props. The suite
  is single-instance/single-thread, so ownership regressions and lock-takeover
  state loss (Stall retry suppression, Activity hold, Watchdog counts) are
  invisible; only DpAlt/Adb/DockSettle first-look behaviour is pinned.

## Medium-low / low

- `storageLookPath` passes `..` in the tail through verbatim (probe-verified:
  `/storage/emulated/0/../../etc/passwd` → `/data/media/0/../../etc/passwd`),
  so the below-FUSE guarantee rests on fd links being canonical; even the
  existing volume-name `.`/`..` guard is untested (mutation-verified escape).
  False paths never assert `lower` was cleared from a dirty value.
  `/mnt/media_rw/` with no file below returns true.
- `isStoragePath(nullptr)` is UB (cpp:375-379, no null guard unlike its
  siblings; UBSan probe-verified) — only direct callers exposed, since
  `storageLookPath` guards first. Inconsistent parser contract, untested.
- Parser edges: `meminfoPendingKb` reversed order, Writeback-only, duplicate
  keys (first wins), non-numeric value counting as found, negative sum
  aliasing unknown, caller's 4 KiB truncation; `statState` lowercase/tab;
  `cgroupV2Path("0::/")`, CRLF retention; `isMtpEndpoint` `ep10`/`ep01`/
  huge-number saturation; thread-name near-misses (`MtpServer2`,
  trailing space) — a prefix-match mutation escapes; `countsRefused` other
  errnos.
- `dockWakeInput` bounds: digi range 0x14b–0x14f and hat codes 0x12–0x18
  untested — shrinking `kBtnDigiLast` to 0x14a or hat max to 0x11 passes
  (pen tools wake / hats 1–3 don't). Negative/zero EV_KEY codes wake.
- DpAltFlag first look alt+monitor → `2@` never taken (mutation-verified:
  `lost_` initial value escapes); DockWake disconnect/reconnect after
  `sleep(true)`; DockSettle simultaneous multi-input transitions.
- `MtpCount` negative rchar/wchar filter untested; signed-64 overflow in
  `moved * 1000` and totals needs unrealistic inputs, noted for completeness.
- Weak assertions: slow-traffic stall section never re-asserts `armed()`, so
  disarm-on-slow escapes; `feed()` returns only the last state (acceptable —
  edges are monotonic, early-edge mutations still surface).

## Checked / cleared

Cable plug/unplug/host-link-max debounce at exact boundaries, blips, settling,
gap/clock-back restart; Watchdog two-check rule for both miss kinds, reset,
moving-transfer exemption, recount after Apply; Activity rate/hold/link-loss/
new-host/unreadable/gap; Writing hold/receiving/unplug/new-host; screen-off
clock passthrough; Stall core — reset-once, slow-create re-arm, slow card,
throttled copy with no spurious notices over many watches, stop/busy notice
timing and once-per-watch, backlog-then-idle, busy-forever, small-write-buffer
pending, other-storage-busy via `copyDevs` ageing past the fresh window,
finished/read copies, link/host loss, coarse retry suppression,
awake-through-stall composition with Activity; MtpCount worker turnover, tid
reuse (wchar-lower), new host, unreadable; thread-name filtering incl.
FUSE/Downloads exclusion end-to-end into Activity/Writing/Stall; responder
io_thread-only counting and the refused-counts rule as a pure function;
parsers — stat bracket-in-comm, meminfo Dirty+Writeback excluding
WritebackTmp, storage prefixes incl. FUSE exclusions, below-FUSE mapping incl.
multi-user/volume/self/obb rejections, cgroup v2 extraction; endpoint
recognition incl. ep0/adb/ptp/deleted rejections; host ranking main cases both
orders; HostSearch cadence/scan cadence/by-endpoints-kept; DeviceRole steady
wait, plug restart, dock swap, back-from-host once, gap restart,
ready-survives-gap; AdbUsbPause delay/stay/undock/short-swap/start-docked;
dock truth tables, DockWake once-per-connection, DockSettle per-input changes,
DpAltFlag publish-on-change incl. cached-connector sequences and standby
2→1→2, dockWakeInput press/release/repeat/touch/stick/undocked. CI wiring
traced: four execution paths, sanitizers on three, 31/42 name-pinned on the
Python path.

## Refactors, leverage order

1. Model partial reads: a `read`/`detail` result that distinguishes
   complete from best-effort (per-thread omission in `MtpCount`, unreadable
   fd list / pending inputs in `Stall`, responder task/comm failures), with
   tests feeding omission-then-restore, unreadable-look-mid-watch, and
   multi-file watches (sibling close/grow, duplicates, key reuse).
2. Pin absolutes: literal values for the device-evidence constants and the
   two process-name literals (as thread names and `kDpAltProp` already are);
   exact rate/gap/fresh/quiet boundaries; stall-retry boundary.
3. Drive the interleavings: Watchdog alternating faults, Cable hostLink
   transitions, second-watch notice flags, Writing stop-receiving hold,
   DeviceRole plugged-while-host, Stall gap-arm semantics — whichever way
   each is decided, pin it.
4. Test caller composition instead of re-implementing it (detail gating,
   notice chain, responder look, platform branch), or extract that composition
   into the pure layer where this suite can reach it.
5. Per-program test-count floor with `GTEST_FILTER` scrubbed in the Makefile
   and CMake registrations; name-pin the remaining 11 tests on the Python
   path or drop the partial list for a count.

## Gaps

Static review + standalone sanitized run (repo gtest stand-in, not real
GoogleTest) + eight mutations + probes at base; no device/Android `/proc`
behaviour, no Soong/AOSP run, caller lines read at base; dedupe by prior
report text. Tip and PR #164 deltas are byte-identity checks, findings not
re-verified beyond them.
