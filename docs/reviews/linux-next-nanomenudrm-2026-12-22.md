# Adversarial review: `nano/NanoMenuDrm.cpp` (2026-12-22)

Single-file review from the line-count queue, real issues only, deduped against
PR #160's earlier reports (no prior finding in this file; adjacent zombie-
holding-DRM-master and WAIT_VBLANK items in the NanoMenu.cpp/Render reports
are not repeated). Reviewed at queue base `373eaef6` (3,703 lines).
Current linux-next `8fabee35` changes only the canvas-turn arithmetic
(`:1604-1695`, delegating to `canvasturn::` helpers, 3,699 lines); no finding
below is affected. PR #164 (`remove/drastic-runner`, `af0ddc04`, unmerged)
renames the `sys.gammaos.drastic_nano.*` props and deletes
`sDrasticQrFastPath`; the file survives, no logic change. Review only, no fixes.

## Architecture verdict

This is the KMS display layer, classified `[drm]` in
`nano/build/sources.txt:168-172` — shared by the Android firmware and Linux,
each with its own buffer back end (`NanoMenuDrmBuffers.cpp` vs
`platform/linux/display/DrmBuffersGbm.cpp`), replaced on the host by
`DrmHost.cpp`. That shape is right, and the seams that exist are used well:
platform hooks for output/mode-pick/panel-turn (`:370-381`), the buffer
back-end contract, extracted `NanoCanvasTurn.h` arithmetic. But inside, it is
one 3,703-line TU of mutable globals (~40 externs in `NanoMenuDrm.h:145-283`)
with no session object: fd, displays, plane caches, client caps, cluster
claims, flip thread, defer-drain state and the rotation matrix are independent
globals with different reset rules, and several findings below are exactly
that — state whose lifetime is the process while the thing it describes lives
for one fd/session. `drmFlipRingSlot` alone is ~620 lines fusing three
present strategies (AFBC cluster / Smart atomic / legacy per-CRTC) with three
different pending/event/fence semantics; the predicate mismatches between
them are the other recurring class. Android-shaped details leak into the
shared TU (property names, `/dev/dri/card0`, AHardwareBuffer vocabulary that
Linux shims), and no test compiles or links the real file — coverage is the
host fake, the extracted canvas-turn arithmetic, and device runs.

## High

### Flip thread: commit result discarded, teardown races it, wait has no timeout
`:2178,2288,2294-2307,2388-2408,3428-3520,3646-3700`

Three faces of one defect. (1) Queueing a deferred AFBC commit increments
`sCrtcPending`/`sPendingFlipEvents` and returns 0 before the atomic ioctl
runs; the thread stores the real result in `sFlipResult`/`sFlipErrno`
(`:2288`), which nothing ever reads. A failing commit (EBUSY, EINVAL, master
loss) generates no flip events, the caller treats it as success and clears
its EBUSY streak (`:2794-2806`), and the next frame burns the drain's full
100 ms timeout — a persistent failure is frozen panels at ~10 fps with no
log and no self-heal; split commits can land secondary while primary fails,
leaving panels a frame apart plus a phantom pending event. (2) Neither
`drmStop` nor `drmResumeRecommit` waits for flip-thread idle. The job carries
plane/fb ids and a borrowed fence fd but not the DRM fd — the thread ioctls
the global `sDrmFd` (`:2254,2270,2284`). `drmStop` frees ring FBOs/textures/
EGL images, RMFBs, GEM-closes and releases AHBs (`:3459-3494`) before its
drain (`:3505`), then drops master and closes the fd; a job still in its
fence poll (up to ~2 s) or blocking commit can then commit freed fb ids onto
a closed-and-possibly-reused fd — into the next owner, or the reacquired
home session. `drmResumeRecommit` zeroes pending and SETCRTCs while a
pre-sleep job may submit afterwards and re-latch stale state; its late event
decrements the next frame's counts. (3) `drmFlipThreadWaitIdle` waits
forever; the thread's fence poll gives up after ~2 s and commits anyway, so
the kernel can wait on the in-fence indefinitely, and the render thread
blocks in the CV wait with no watchdog exit. The thread also reads/writes
vblank/guard state unsynchronized, and its guard phase loop
(`while (next <= now) next += period`, `:2210-2215`) is unbounded at
SCHED_FIFO 80 if the vblank timestamp is stale. Fix shape: generation-tagged
job carrying its fd, timed wait-idle before free/recommit, previous job's
result returned to the caller with pending rolled back on failure.

### Turned panel never resolved on supported present paths
`:220-224`; `NanoMenuRender.cpp:8072,8099-8100`

`drmResolveTurnedTargets()` — the scratch→scanout 180° copy — runs only
where a caller remembers to call it: the ring path and `drmFrameEnd()`. With
the XMB ring disabled (`persist.gammaos.nano.triple_buffer=0`, or no EGL
fence sync), `drmFlipAll()` flips slot 0 with no resolve. On a half-turned
dual-panel device every frame renders into the shared scratch FBO and is
never copied to the scanout AHB: the turned panel shows the initial/stale
buffer forever while the other panel works. (The QR no-fence caller with the
same hole is deleted by PR #164; the Render one is not.) Resolve belongs
inside the present seam (`drmFlipRingSlot`/`drmFlipAll`), not at call sites.

## Medium-high

### Capped ioctl arrays read out of bounds — kernel returns total count, loops use it
`:525-530,573-580,1870-1877,1894-1900,1910-1916,1968-1976,2018-2025,2093-2098`

Eight helpers pass a fixed-capacity stack array, then loop to the count the
kernel writes back — which for these DRM ioctls is the total available, not
the number copied. `drmProbePrimaryRefreshHz` (`conns[16]`), the atomic
fallback's `findProp` (`pids[64]`), `drmFindPropId`/`drmPlaneHasAfbc`
(`[128]`), `drmFindEnumValue` (`ens[32]`), `drmCrtcIndex` (`crtcs[16]`),
`drmEnsureClusterPlane` (`ids[32]`), `drmEnsurePlane` (`ids[16]`). The plane
cases are the plausible ones: a SoC with more than 16 planes makes
`drmEnsurePlane` read past its stack array and `GETPLANE` garbage IDs —
crash, or a wrong plane cached for the session. Other sites in the same file
correctly `min()` the returned count (`drmResources:657-658`); these don't.
Clamp every returned count to capacity, or size a vector from the first call.

### PRIME/AFBC setup is not all-or-nothing, but flip path and Y-flip assume it is
`:1424-1427,1488-1489,1524,1568-1601,2568-2569`

AFBC mode latches and `sDrmZeroCopy` is set without verifying every ring
slot imported as a DRM fb; the PRIME Y-flip is decided from slot 0 alone.
Partial import (slot 0 yes, another slot or the secondary no) alternates
upside-down frames between PRIME and blit paths, which Y-flip oppositely.
Total import failure falls into CPU-lock/blit of buffers allocated without
`CPU_READ_OFTEN` precisely so gralloc would choose AFBC — locking them can
fail every frame, frozen splash, with no reallocation as linear despite the
back end's "fall back" comment. AFBC also gates only on rk356x + low-latency
+ two displays, not equal panel dimensions, while the combined fb is
`primaryW × 2*primaryH` and each cluster plane crops `d.w × d.h`: a
wider/taller secondary makes every cluster commit invalid, and AFBC mode
deliberately has no legacy fallback. Require all slots imported (and equal
panels) before enabling PRIME/AFBC, else tear down and realloc linear.

### Process-static caches survive fd/display teardown
`:2011,2030-2033,2070,2082-2089`

`static bool capsSet` guards per-fd client caps
(`UNIVERSAL_PLANES`/`ATOMIC`): after `drmStop` closes the fd and a later
splash/reacquire opens a new one, caps are never set on it, plane enumeration
misses primary planes and atomic commits fail — low-latency atomic flip
silently dead after an in-process stop/start, with a failed atomic attempt
before legacy fallback every frame. `static uint32_t sClaimed[8]` cluster
claims are never cleared, so after teardown both cluster planes remain
"claimed" from the previous session and `drmEnsureClusterPlane` can never
choose one again in that process — in AFBC mode every frame dropped.
`sFlipSplitOff`, defer-drain state (whose "pinned for the session" means
pinned for the process), fence fds, EBUSY streaks and the CRTC track table
have the same lifetime mismatch in miniature. Reset on fd close/splash, or
key by session generation.

## Medium

- **Drain timeout "resync" leaves stale events that satisfy the next flip**
  (`:3157-3170,3187-3199,3208`). On timeout the counters zero but queued
  events are not discarded and are matched by type only — `user_data`, the
  per-commit seq that exists for pairing, is never validated. A late event
  from commit N satisfies commit N+1's drain, which returns before N+1 lands
  and admits a flip the kernel EBUSYs; stale primary events also overwrite
  `sDrmLastVblankUs` backwards, corrupting defer/guard phase math. The
  global-vs-per-CRTC gate can also wedge the drain into only ever exiting by
  timeout.
- **AFBC in-fence predicate weaker than the atomic-flip predicate: fd leak +
  unwaited scanout** (`:2592-2602` vs `:2721-2722,2680-2685,2771-2783`).
  `kernelFence` doesn't check `sDrmLowLatency` (read live per the header),
  `!skipNonPrimary`, or `sDrmFd >= 0`. Toggle low-latency off live, or skip
  secondary in AFBC mode, and the fence fd is dup'd, every userspace wait is
  suppressed, the legacy loop flips the AFBC combined buffer through Smart
  planes immediately (GPU race, wrong layout), and the fd is never closed —
  one leaked per frame until EMFILE. The cluster config commit likewise
  excludes `IN_FENCE_FD`, so the first frame after start/resume scans out
  with no fence wait at all.
- **Rescan retries unthrottled every main-loop iteration; late display
  lights with stale state** (`:1121-1164`, caller `NanoMenu.cpp:5834`). No
  throttle/backoff inside the 5 s deadline: each iteration re-enumerates,
  re-probes candidates (EDID reads), allocates+fills+frees two dumb buffers,
  attempts SETCRTC plus atomic fallback, logs, and `property_set`s — ~300
  modeset attempts against a half-initialised DSI link, jank on the panel
  that did light. When a display does arrive late, nothing recomputes
  `sDrmPrimaryIdx`, mount-turn, or the secondary ring: menu stays on the
  wrong panel, late panel mirrors, a half-turned late panel is never turned
  (turned flags were computed when one display existed).
- **Atomic modeset fallback: wrong plane possible, blob leaked, failures
  ignored** (`:551-628`). Uses `planeIds[0]` with no primary-type or
  `possible_crtcs` check — on a card where plane 0 is cursor/overlay/another
  CRTC's, the Qualcomm cont_splash case it exists for stays black, or lights
  through an overlay later legacy flips don't assume. The mode blob is never
  `DESTROYPROPBLOB`'d (per attempt, so hundreds under the rescan storm, one
  per wake recommit). Every intermediate ioctl result is ignored; missing
  props become prop-id 0, and stale `errno` is logged/published even on
  success (`:958`).
- **Connector classification fails open toward "panel"** (`:632-643,663-678,
  887`). `drmConnectorExternal` returns false (= panel) on ioctl failure, so
  a transient failure lets an HDMI/DP connector into the panel candidate
  list and it can be modeset as a panel, stealing Android's monitor.
  `drmTryAddDisplay` ignores `GETCRTC` failure — zeroed struct reads as
  "unlit", so a lit CRTC gets a panel modeset attempted onto it. In a clone
  (panel + HDMI on one CRTC) enumeration order decides whether the monitor
  is protected; two CRTCs can both be added with the same connector.
- **Output/panel switching is not transactional** (`:1006-1036,1080-1108,
  1269`). When the named output fails, `drmExternalCrtcsOff` turns the
  monitor CRTC off before the panels are attempted; if panels then fail or
  are late, no picture at all — the opposite of `drmSplashOnOutput`'s stated
  guarantee, which holds only in the output direction. A refused CRTC-off in
  the docked direction is logged and left lit, so "panel off when docked"
  silently doesn't hold.
- **Turn attach failure silent and inconsistent across slots**
  (`:141-172,1588-1591`). `drmTurnAttach` returns void; program/FBO failure
  (e.g. RGBA8 not colour-renderable on an ES2 driver) leaves the slot
  rendering direct while turned flags stay true and resolve no-ops —
  upside-down panel, no fallback. Retried per slot, so transient failure on
  slot 0 and success on slot 1 flickers orientation by slot. Scratch size is
  never asserted against the target.
- **Cluster configuration fail-open and latched** (`:2053-2068,2335-2384,
  2433-2435`). Missing Smart `CRTC_ID` prop → Cluster binds without detaching
  Smart (double-composite or every config commit fails, retried blocking
  every frame, frames dropped). Missing blend "None" → previous owner's
  blend remains, the translucent-flicker state the config exists to avoid;
  rotation/zpos never reset. Once `clConfigured` latches it is never
  invalidated on commit failure, so a persistent EINVAL after suspend/master
  loss retries FB_ID-only flips forever; the `afbc_region_swap`/`both_top`
  diagnostics are read every flip but only applied at config time.
- **Zero-copy rollback leaks PRIME fbs/GEM handles; no re-entry guard**
  (`:1505-1520,1554-1569`). Rollback deletes FBO/texture/EGL image/AHB but
  not `drmFbId`/`drmGemHandle`; repeated failed setups leak fb IDs/handles
  until fd close (`drmStop` does it correctly). Calling setup while rings
  are populated overwrites live targets and leaks the previous objects; the
  header states no contract. `drmEarlySplash` has the same shape
  (`:1230-1352`): no re-entry guard, `SET_MASTER` failure ignored, only the
  first two CRTCs ever tried, and `drm_active=1` published before primary
  index/rotation/flip props are determined.
- **Canvas/overlay rotation share one global matrix with stale state**
  (`:1639-1667`). `nanoSetCanvasTurn(90°)` then `(0°)` with no flips returns
  early without clearing the installed matrix or `sDrmGlRotation` — 90°
  matrix active while `nanoTargetTurnDeg()` reports 0 (the host test's reset
  helper manually restores identity, confirming the function doesn't).
  `nanoSetOverlayRenderRotation` overwrites the same matrix with no
  composition or ownership; whichever installs first loses.
- **Dumb-buffer `activeBuffer` advances on flips that never happened;
  `drmPushFrame` SETCRTC storm** (`:2955-2957,3029-3033,3390-3410`).
  Pending-skip and flip+SETCRTC double-failure both advance `activeBuffer`,
  so the next frame blits into the buffer on screen — the tearing
  double-buffering exists to prevent. `drmPushFrame` falls back from any flip
  error (incl. EBUSY) to blocking SETCRTC, unchecked, every frame, with no
  pending tracking and the frame hook called while a flip may be in flight;
  its caller's pacing drain is a no-op here, so the loop runs unpaced into
  modeset-per-frame. EBUSY self-heal is meanwhile nearly unreachable in the
  evented path (pending gate skips before the ioctl, streak never
  increments; recovery via 100 ms timeouts stretches "~1.5 s" to ~10 s) and
  absent in the atomic path.
- **Double-close of the AHB lock fence fd** (`:2672-2675`).
  `AHardwareBuffer_lock` takes ownership unconditionally — the in-tree Linux
  backend closes it before validation and comments "Android takes
  ownership". Closing again on lock failure can close an fd number reused
  by another thread in between.
- **`drmReleaseEarly` incomplete and removes the scanout fb**
  (`:1174-1203`). RMFBs buffers that may be scanning out, then drops master
  — on drivers where removing the in-use fb disables the CRTC, the same
  teardown the atomic-fallback comment warns tears down the DSI backlight
  permanently on SDE, on the path meant to hand a live panel to
  SurfaceFlinger. Resets only active/zero-copy/deadline; primary index,
  rotation, turned flags/scratch, pending, fence and AFBC state survive
  into a later re-splash. `drmStop` conversely publishes `drm_active=0`
  before dropping master/closing (`:3436` vs `:3516-3520`), inviting SF/HWC
  to composite against a master still held; release-early does it in the
  safe order. The two teardowns should share one reset.

## Medium-low / low

- Mode trust: platform output pick returning -1 (no mode fits its size cap /
  all interlaced) falls back to the connector's preferred mode uncapped
  (`:831-841`) — the huge/interlaced EDID mode the platform rejected; two
  dumb buffers plus a 5-slot ring at 8K is OOM/black instead of "use
  panels". Panel refresh-lock same-size contract assumed, never enforced
  (`:849-870,947-969`, header `:264-268`); a refused different-size lock
  falls back with buffers at the locked size. Dumb fill ignores pitch
  (`:459-467`, black band on first scanout); kernel counts size vectors
  uncapped (`:718,802,821,854,1012,1134`) — buggy/hostile driver or EDID
  mode explosion is uncaught `bad_alloc` instead of "no display".
- Plane selection trusts enumeration order/current binding, not type or
  format (`:2024-2036,2098-2105`): first plane on the CRTC (overlay/cursor
  included) becomes the atomic "primary", cached forever; cluster choice
  checks any ARM-vendor modifier in `IN_FORMATS`, not the actual fb
  format/modifier, and discovery failure retries full enumeration +
  `IN_FORMATS` blob reads at frame rate.
- Live diagnostic props in hot paths (`:2546-2563,2607-2616,2733-2748,
  3210-3215`, defer props `:273,296,303,317`): whoever can set
  `sys.gammaos.drastic_nano.*` controls presentation (`sec_delay` up to 4 =
  scanout of a live render target; unclamped `defer_drain_fast_frames`
  overflows signed `fastBase * 2` at `:267`, UB; negative values oscillate
  the mode). Toggling `flip_pair_log` re-arms log caps, defeating
  rate-limiting; `gpu_done_log` spawns a detached thread per frame whose
  construction failure throws through the render thread. `phase_probe`
  blocks setup in up to 16 vblank waits on a pipe that may never vblank.
  Prop-setter ACLs are not in this repo, so severity is conditional; PR #164
  renames the props, same surface.
- `drmFenceDoneUs` inspects only the first 4 fences (`:501-513`) — a
  multi-fence GPU fence can report early "done" and corrupt the defer
  decision; timestamp-0 (signalled at creation) reads as unavailable
  forever. `drmPaceWithoutVsync` hard-codes 60 Hz, `usleep` not EINTR-looped,
  static deadline shared across callers/sessions (`:417-437`).
- Turn blit GL state leak (`:174-218`): attrib pointers left at the static
  quad arrays while caller's `ARRAY_BUFFER` is restored, stencil test and
  colour mask not saved/restored, attrib location -1 unchecked.
- `blitAhbToDrmBuffer` contract (`:1744-1822`): no pointer/stride/pitch
  validation; rotated paths leave out-of-source margins untouched (stale
  two-frames-old image when sizes differ, e.g. mirrored secondary at another
  resolution); 32-bit row-offset arithmetic. `drmPushFrame` scratch size
  computed in 32-bit before widening (`:3340-3349`) — overflow wraps the
  allocation while `glReadPixels` writes full size; internal dimensions
  today, robustness not attack surface.
- Session leftovers: `sFrameSyncHoldSlot` function static survives
  stop/resume (first secondary flip presents a stale slot, `:2515`);
  `sParkSaved` never cleared (`:3529-3545`); `drmSuspendCycleDetected`
  consumes the cycle even if the caller then declines to recommit (`:3636`).
  Only the first two CRTCs are ever tried at splash/rescan (`:1271,1151`).

## Refactors, in leverage order

1. **Present-state object**: fd + session generation + pending-by-commit-seq
   + fence ownership + plane/caps/claims caches, created at splash, destroyed
   at stop. Makes the flip-thread race, stale-event matching, cache lifetime
   and predicate mismatches unrepresentable; resolve-turned moves inside it.
2. **One count-clamp helper** for DRM two-call ioctls (or vector sizing),
   used by all eight sites; same for kernel-count-sized vectors.
3. **All-or-nothing setup**: PRIME/AFBC/turned/cluster either fully verified
   or fully rolled back to linear/unturned, with re-entry guards on
   splash/setup and one shared teardown/reset for stop/release-early.
4. **Typed platform seam**: replace magic `stage` strings and comment-only
   hook contracts with enforced ones (same-size picks, fd ownership,
   hook purity); fail closed on connector classification.
5. Split `drmFlipRingSlot`'s three strategies behind the present object;
   diagnostics out of the hot path (sampled prop reads, no per-frame thread).

## Checked and cleared

Hook pick indices bounds-checked; mode-list growth between `GETCONNECTOR`
calls handled in output/panel paths; `drmResources`/encoder/plane lists
`min()` correctly; `possible_crtcs` indexing capped at 32. Dumb-buffer
failure paths free in the right order; modeset failure frees both buffers.
Turn UV math is a true 180°; NEON blit channel swap/vector loop/tail correct,
rotated mappings consistent with the 0° Y-flip convention. Install-matrix
math matches `initShaders`/`NanoCanvasTurn.h` including the 0°-install-only
PRIME Y-flip rule — the stale-state issue is who writes the global matrix,
not the math. Sync-file ioctl layout matches kernel UAPI. Event-record walk
length-checked, no OOB/infinite loop. Ring index bounds, `secDelay`
arithmetic, frame-sync hold index checked. Fence-fd rotation bounded (≤2)
and correctly ordered in steady state. Atomic EBUSY drop keeps panels in
sync; non-AFBC atomic failure falls through to legacy. `drmReacquireForHome`
master-retry time-bounded; suspend-count read throttled and fail-closed.
`w*h` in dumb fill cannot overflow (`__u16` mode dims).

## Gaps

No device/host run, no code executed. drastic-nano (sets `sDrmAfbcClient`/
`sDrmLowLatency`, drives deferred drain, stops/starts DRM in-process) is
external to this tree, so flip-thread/AFBC trigger frequency is from the
header contract and in-tree predicates. Android property ACLs/SELinux
contexts for the diagnostic props are not in the repo. Dedupe by report text.
