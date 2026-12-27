# Adversarial review: `nano/NanoRescueCore.cpp` (406 lines)

Review #429. Reviewed at queue base `373eaef6`; at linux-next tip
`128b5ee5c` the file and its header differ only by the
DraStic/native-session rename (`drastic-nano` log strings,
`focus.nativeSession`). Every finding below stands at tip.
Review only; no fixes.

Evidence: full read of the subject and `NanoRescueCore.h`, plus
`NanoGpuStall.h`, `NanoRescueMenu.h`, `NanoFocus.h`,
`NanoRescueShm.h`, `NanoCloseLabel.h`, `NanoRescueAsyncSurface.h`,
both callers (`nano/rescue/nano_rescue.cpp`,
`nano/platform/linux/rescue/{rescue_main.cpp,RescueLinux.cpp}`), and
the e2e/Linux rescue tests. Host probes compiled from the tip
sources (`g++ -std=c++17`, subject + `NanoCpuRaster.cpp` over fake
Clock/Surface/Env/Actions): the reopen-after-Close, false-dead,
power-Yes, and partial-kill sequences below were all driven, not
just read. The existing `NanoRescue_e2e_test.cpp` built and ran
36/36 against the same sources. A mutant guarding the detector
while recovery is watched was also driven (finding 1).
Deduped against the `nano_rescue.cpp` review (death-while-shown
leaves rescue state, direct-kill identity, void `Actions` failures
the core never learns — cited, not re-raised), the
`NanoRescue_e2e_test.cpp` review (recovery-by-pid/progress
untested, blind recovery undriven, result matrix half-driven), and
the Linux `rescue_test.cpp` review (core-over-Linux coverage is the
open/resume spine). No device run.

## Verdict

The shape is right — one shared core behind Clock/Surface/Env/
Actions seams, run unchanged by Android nano-rescue, Linux
thimsy-rescue, and the host e2e — and most of the state machine is
careful (suspend-timeout still resumes, refused close kills nothing
another way, heartbeat snapshot taken before the kill). But the
Close path defeats itself: it releases the detector into a
level-triggered verdict while leaving `show_overlay` up, so the
menu it just closed reopens on the next tick in exactly the
still-wedged state the recovery watch exists for. Two further
places treat a single unreliable signal (one `targetAlive` false,
one process killed) as irreversible proof and drop the obligation
to thaw what the core froze.

## Medium-high

1. **After Close, the menu reopens on the next tick while the
   overlay is still wedged — and the recovery timeout then fires
   under the reopened menu.** `doClose()` (`:326-338`) sets
   `mShown=false`, clears `rescue_active`, and calls
   `mDetector.release()`, but deliberately leaves `show_overlay`
   to the framework raising Nano's home (`:333`) and never calls
   `clearSummon`. The detector's tick verdicts are level-triggered,
   not edge-triggered: `NanoGpuStall.h` `Detector::tick` returns
   `Stall` whenever `showOverlay` is up and the heartbeat's GPU
   section is older than `kGpuOpMs`, `OverlayDead`/
   `GpuUnavailable` likewise while `showOverlay` is up. So in the
   precise state the recovery watch (`:332`, `kRecoverMs`) exists
   for — app killed, overlay still stuck in its GPU section,
   `show_overlay=1` for the home — the next `tick()` (`:162-163`)
   reopens the CPU menu ~50 ms after the user confirmed Close.
   Probe-verified: open (stall) → A/Right/A → `shown=0`,
   `watchingRecovery=1` → one +50 ms tick → `shown=1`,
   `rescue_active` set again, recovery still watching. The
   reopened menu re-suspends whatever focus then resolves to if it
   is alive (a next app, not just the dead one), and at the 5 s
   deadline the recovery arm (`:122-126`) runs *while shown*: it
   calls `setDropInput(false)` and `restartOverlay()` under the
   up menu — probe: `shown=1 restarts=1 drop=0 rescue=1` — so the
   pad is handed back while the CPU menu is on screen and the
   overlay restarts beneath it. Resuming the reopened menu does
   not escape either: `close()` releases the detector again with
   `show_overlay` still up for the home, so it reopens again until
   the heartbeat's GPU section clears. On Linux the same reopen
   re-sets `rescue-active 1`, re-holding the overlay respawn the
   stage was about to allow. The existing e2e test
   `AnOverlayThatStaysStuckAfterTheCloseIsRestarted` drives exactly
   this state but never asserts `shown()==false` during the watch,
   so 36/36 passes with the bug live. A mutant that only suppresses
   the detector while `mRecoverUntilMs != 0` merely delays it: at
   the deadline tick the menu reopened immediately after
   `restartOverlay()`, because `show_overlay` and the wedged
   section are still level-true. The fix needs a latch — do not
   release/re-arm the detector until the summon actually clears or
   the heartbeat recovers — not just a recovery-window guard.
2. **One `targetAlive == false` tick is treated as irreversible
   death, and the thaw obligation is dropped with it.** While
   shown, `tick()` (`:140-149`) checks the focus every tick; a
   single false clears the focus, cancels any confirm, reopens the
   menu model without a Close row, and sets `mSuspended=false`.
   Nothing rechecks: if the app is in fact alive — Android's
   `targetAlive` is a `/proc` scan by cached uid (shared-uid
   cmdline name, secondary-user and isolated uids never match, per
   the `nano_rescue.cpp` review), cached for 500 ms, so one torn
   scan is one false — the menu permanently loses Close for a live
   app, and Resume (`close(true)`, `:343`) sends no resume because
   `mSuspended` was cleared: an app the core froze stays frozen
   with no row that thaws it. Probe-verified: open (suspends=1,
   4 rows) → one `!alive` tick → 3 rows, focus gone → alive again
   → Resume → `resumes=0`. The seam is the problem: `Env::
   targetAlive` returns a bare bool that conflates "dead" with
   "could not tell" (Android already special-cases an unknown
   package as alive in the caller, but a known package with an
   empty scan is indistinguishable from death), and the core
   spends it irreversibly. The same single false at `open()`
   (`:169-176`) is milder (no suspend, no Close row for a live
   stuck app — the menu then cannot close the thing it opened
   for) but has the same shape.

## Medium

- **A partial direct kill counts as closed, leaving the rest
  frozen.** `doClose()` only bails back to the menu when
  `killDirect` returns false *and* the target still lives
  (`:317`). The header contract for `killDirect` is "whether a
  process was killed" (`NanoRescueCore.h`), and Android's
  implementation returns `killed > 0` over the package's pids: a
  multi-process app where one pid dies and another survives (gone
  race, EPERM, a process the scan missed) returns true, the core
  never rechecks `targetAlive`, sets `mSuspended=false` (`:326`)
  with no resume, hides the menu, and starts the recovery watch —
  the surviving process stays suspended/frozen and may still hold
  the GPU context whose freeing the recovery watch is waiting on.
  Probe-verified: terminate TimedOut, `killDirect=true`, target
  still alive → `shown=0`, watching recovery, `resumes=0`.
  Checking `targetAlive` after any non-Ok terminate (not only
  after a false `killDirect`) is the missing arm; the
  `terminate == Ok` path likewise trusts the caller's word that
  the app is gone (Android maps `kNotRunning` to Ok).
- **The recovery predicate accepts signs of life that are not
  recovery.** `back` (`:117-118`) is true on any pid change, or
  progressSeq movement with no GPU section — without checking
  `overlayRunning`, heartbeat state, or version. A new overlay
  that starts and immediately dies again, or one looping in
  `GpuUnavailable`/`Hidden` with progress advancing, cancels the
  watch and the 5 s restart never happens; the home stays black
  until the next summon happens to re-trigger the detector. The
  e2e review noted these arms are untested; the predicate itself
  is the finding here. (Intent is documented as "draw, or at least
  run its loop, or be a new process" — but a dead new process is
  none of those, and the core has `Env::overlayRunning` available
  and already uses it in `upAsHome`.)
- **Restart/Power Off Yes never repaints, so a power action that
  does not take effect leaves a ghost dialog over a live menu.**
  `key()` (`:284-293`) logs, calls the void `power()`, and returns
  with no paint; the confirm model has already closed. If the
  action fails or is delayed (Android: `sys.powerctl` write
  failure is only logged, per the `nano_rescue.cpp` review; Linux:
  `sessionRequest` result discarded in `LinuxActions::power`),
  the screen still shows the "Restart?" dialog with Yes selected
  while the model is back on the rows: the next Down paints only
  the two dirty rows (`paint(false, prev)`, `:228-232`) over the
  dialog pixels, and A reopens a confirm the user thinks is still
  up. Probe-verified: posts unchanged across the Yes keypress,
  `confirmOpen=0`, `shown=1`. The refused-Close path (`:311`)
  already does the full repaint this path lacks.

## Medium-low / low

- **A failed first paint is never retried as a full frame.**
  `paint()` (`:234-247`) starts the blind timer even when `lock`
  fails, by design, but nothing records that no full frame ever
  landed: if the surface later becomes usable without a
  display-change/layer-move signal, ticks do not repaint and the
  next key paints only dirty rows over whatever the buffer held.
  Probe (zero-geometry surface at open, then usable): 1.5 s of
  ticks, 0 posts, `blind=1`; Down posts one dirty-row frame.
  Real backends usually signal geometry changes through
  `followDisplays`, which bounds this, but `paintDialog()`'s lock
  failure (`:262`) has no retry at all — the dialog model opens
  undrawn and A/Right/A still closes blind. Zero geometry also
  lays out a negative-width panel (`panel -16x151` in the probe;
  ASan/UBSan clean, clipped by the rasterizer).
- **`format1` picks `%1$s` over an earlier `%s`, and mangles
  `%%s`.** `format1` (`:30-39`) searches for `%1$s` first
  regardless of position, so `"%s and %1$s"` substitutes the
  second placeholder and leaves the first literal; `"100%%s %s"`
  becomes `"100%<arg> %s"`. Only the Close body format goes
  through it today, so this is a translation-string footgun, not a
  live bug — but the header promises "the first %s (or %1$s)".
- **Android-shaped seam, carried into Linux.** The core lives in
  `namespace android`, and `NanoRescueCore.h` documents the seams
  in Android terms (SurfaceFlinger layer, system_server binder
  calls, `ctl.restart`, `sys.powerctl`, property names in
  `Inputs`). Linux fakes the Android home-return inputs
  (`overlayHome` never set, `fgPublished=true`, `raiseHome()` a
  no-op, `killDirect` actually the session's `quit-game`,
  `setDropInput` a padd intercept lease rather than a property
  the overlay reconciles) — the shared code is genuinely shared,
  but the *contract* is Android's, which is how finding 1's
  "leave `show_overlay` to the framework" assumption and the
  drop-input lifetime silently change meaning per platform. A
  platform-policy split for home-return/summon-clearing, or at
  least contract comments stating the level-triggered invariants
  each side must maintain, would make the seam honest.
- **Allocation on every path, no exception boundary.** `open()`
  sets `rescue_active`/`drop_input` and may suspend the app before
  `layoutAndTexts()`/`paint()` allocate (header wrap, text
  renders, dirty vectors per key in `paint()`); a `bad_alloc`
  there — under exactly the memory pressure a wedged game creates,
  in an `mlockall`'d process — terminates with the system left in
  rescue state and the app frozen (the death-while-shown state
  the `nano_rescue.cpp` review raised, reachable from inside this
  file). Pre-rendering/preallocating at construction, or a
  noexcept paint path, is the usual rescue-process discipline.

## Checked / cleared

- Suspend TimedOut counted as suspended so Resume is still sent
  (`:190-196`); resume failure falls back to `thawDirect`
  (`:344-347`); refused terminate kills nothing another way and
  repaints (`:308-312`); heartbeat snapshot taken before the kill
  so a fast recovery still counts (`:306`).
- Blind mode: first-frame presented check reads `presentedFrames`
  before the post (`:236-246`), so a frame presented as fast as it
  is posted counts; input keeps working with the fixed layout.
- `followDisplays` consumes surface/layer counters every tick and
  repaints the dialog too when a move lands under it (`:98-102`);
  display-change marks are windowed, not level-latched, in the
  detector.
- `close()` home-return logic (raise vs clearSummon vs drop-input
  retention, `mLastShow` seeding) is internally consistent for
  the Resume path — the asymmetry is specifically `doClose()`
  not clearing/latching the summon (finding 1).
- Header wrap two-pass layout: scale only shrinks as header lines
  grow, so the second pass cannot overflow the final layout.
- ASan/UBSan clean on the zero-geometry probe; no UB found in
  `paint`/`paintDialog` rect arithmetic at degenerate sizes.

## Refactors, leverage order

1. Latch the detector after Close until the summon clears or the
   heartbeat recovers (finding 1); assert `!shown()` throughout
   the recovery watch in the e2e test that already drives it.
2. Make `targetAlive` tri-state (alive / dead / unknown) or
   require consecutive false ticks before dropping focus, and
   never drop `mSuspended` without a resume/thaw attempt
   (finding 2).
3. Recheck `targetAlive` after any non-Ok terminate, whatever
   `killDirect` returned; tighten its contract to "the target is
   gone" (partial-kill finding).
4. Gate the recovery predicate on `overlayRunning` and a drawable
   state; repaint fully after a power Yes (or return a result
   from `power()`).
5. Record "full frame landed" in `paint()` and retry it on tick;
   same for the dialog. Fix `format1` to substitute the earliest
   placeholder. Split/document the Android home-return policy in
   the seam contract.

## Gaps

No device run (Android or Linux handheld); the reopen sequence is
proven against fakes implementing the documented caller contracts
(`show_overlay` left up for the home, heartbeat GPU section still
open), not observed on hardware. Whether the stage tears
thimsy-rescue down fast enough on Linux to mask finding 1 there
was not verified. `NanoCpuRaster`/`NanoFocus` internals were read
only as contracts. Heartbeat writer behaviour under a real GPU
wedge (does `gpuOpStartNs` stay set after the app dies?) is taken
from `NanoRescueShm.h`/`NanoGpuStall.h` comments and the e2e fake,
which model it as staying set.
