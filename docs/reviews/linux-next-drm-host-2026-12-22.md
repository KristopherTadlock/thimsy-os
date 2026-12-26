# Adversarial review: `nano/platform/host/DrmHost.cpp` (578 lines)

Queue base `373eaef6`. At linux-next tip `14b93135` the file is 560
lines: the DraStic removal deletes the frame-sync/AFBC/last-vblank
globals and `drmProbePrimaryRefreshHz`/`drmLastGpuDoneUs`/
`drmDeferDrainActive`/`drmSetPacerLocked`/`drmSlotFenceReady`, and the
canvas-turn refactor delegates the matrix arithmetic to
`NanoCanvasTurn.h` and widens `nanoSetCanvasTurn`. Everything else
below is unchanged at tip, including finding 1 (verified against the
tip header). Review only — no fixes, no merges.

Deduped against the NanoMenuDrm, NanoMenu, NanoMenuRender,
test_nano_headless and NanoCanvasTurn-adjacent reviews: the stale
canvas matrix after turn→0, the shared-global-matrix shape, and the
real file's blit margin contract are already filed there and are
cited, not re-raised. Findings here are where the host substitute
diverges from the API it replaces, or where its own state handling
breaks.

Evidence: the file was built from a base extract against stub
property/log/GL/EGL layers (controllable texture budget, FBO status
and readback) under ASan/UBSan and probed: blit stride/rotation,
splash→setup→failed re-setup, flip of a zeroed slot, capture over a
no-op `glReadPixels`, stop/reacquire. `drm_host_test.cpp` (6 tests)
covers only flip keys, the canvas matrix and boot completion;
nothing in tree tests setup, flip, capture, blit, stop or reacquire
in this file.

## Verdict

The shape is right and the intent is exactly the right one: one host
TU standing in for `NanoMenuDrm.cpp` so shared code runs its DRM
path headless — PRIME-shaped ring targets with non-zero `drmFbId`
and the Y-flip folded into `sDrmRotMat`, fence pointers installed so
the ring path runs instead of its no-fence fallback, presents counted
and barrier-paced through HostControl, captures read back top-row
first. The weaknesses are fidelity and failure semantics: the
substitute does not actually define the whole header API, one
function speaks a different contract from the real one, re-setup and
teardown leave state the next caller trusts, and a present/capture
succeeds whether or not there was a frame.

## Medium-high

1. **It does not define the whole `NanoMenuDrm.h` API, and nothing
   checks that it does.** Nine externs declared in the header are
   defined in `NanoMenuDrm.cpp` (`:370-381`) and nowhere in this
   file: `sDrmPlatformOutput`, `sDrmOutputConnector`,
   `sDrmOutputModePick`, `sDrmPanelModePick`, `sDrmPlatformFrameHook`,
   `sDrmPlatformStopHook`, `sDrmPanelMainPortHook`,
   `sDrmPanelMountTurnHook`, `sDrmDisplaysChangedHook` (still true
   at tip). The file header and `docs/linux/IMPLEMENTATION.md`
   (B.5/I26) claim the whole API under a symbol-set test; no such
   test exists in tree. It links today only because no host-linked
   core file references those globals yet, and stubgen cannot cover
   them (`NanoMenuDrm.cpp` is `[drm]`, not `[dropped-linux]`, so it
   is not a `--from` file). The first core reference to any platform
   hook breaks the nano-headless link — or, worse, the hook is
   silently never called on the host (`drmStop` here cannot call
   `sDrmPlatformStopHook`; presents cannot call the frame hook), so
   host scenarios pass over behaviour Linux depends on.

2. **`blitAhbToDrmBuffer` speaks a different contract from the real
   one.** The real caller passes `ahbStride` in bytes
   (`desc.stride * 4`, `NanoMenuDrm.cpp:2662,2885`) and
   `blitRotation` in degrees (0/90/180/270). The host version
   multiplies the stride by 4 again (treating it as pixels) and
   masks the rotation with `& 3` (quarter turns). Probe-verified:
   a 2×2 blit with the real byte stride reads 32 bytes into a
   16-byte source (out of bounds; first output row garbage), and
   rotation 90 becomes 2 (180°), 180 becomes 0. The 90/270 pixel
   mapping also differs from the real one (host
   `sy = srcH-1-dx`, real `sy = dx` for 90), and margins the real
   0° path clears to zero are left untouched. No host caller calls
   it today, which is the only reason this is latent: the first
   shared caller to reach it headless gets an OOB read and a wrong
   picture instead of the device behaviour the scenario exists to
   pin. (The real file's own margin/validation gaps are already
   filed; this is the divergence.)

3. **Re-setup failure and teardown leave trusted state behind.**
   `drmSetupZeroCopy` never clears `sDrmZeroCopy` before allocating:
   probe-verified, a second setup whose primary allocation fails
   part-way frees the rings and returns with `sDrmZeroCopy` still
   true and slot 0 zeroed, so `drmBindNextFbo` binds FBO 0 and
   `drmFlipRingSlot(0)` presents a 0×0 frame (see finding 4).
   `drmReacquireForHome` returns that same stale `sDrmZeroCopy`, so
   a failed reacquire can report success. Success paths leak
   instead: `drmAllocAhbTarget` overwrites `*target` without
   deleting the previous texture/FBO (only `scanFbo` is carried
   over, itself never deleted here), so setup-after-setup and
   reacquire-after-reacquire leak a ring each time; a secondary
   failure rolls back only slots `< i`, leaving stale slots from a
   previous ring in `i..4` beside fresh ones. Context identity is
   never checked: `sRingEglDpy` is stored but not compared,
   `freeRings` deletes GL ids in whatever context is current, and
   `drmStop` skips freeing entirely when no context is current
   while still clearing displays — the ring then holds ids from a
   dead context that a later setup overwrites (leak) or a later
   `freeRings` deletes in a new context where the ids may have
   been reused. `sDrmPrimaryIdx` is dereferenced unchecked in
   setup (`sDrmDisplays[sDrmPrimaryIdx]`); splash sets it to 0, but
   nothing here enforces the invariant the fake display defensively
   re-checks.

4. **Presents and captures succeed without a frame.**
   `drmFlipRingSlot` checks only `sDrmActive` and the index: a
   zeroed/unallocated slot presents as a counted, barrier-consuming
   0×0 frame (probe-verified), and `drmPushFrame` presents whatever
   FBO happens to be bound at whatever size it is handed, including
   0. `captureFramebuffer` ignores GL errors entirely — probe: with
   `glReadPixels` producing nothing, the capture still writes a
   black PPM and returns true, so a scenario's pixel check compares
   against black instead of failing as a capture error; the header
   `fprintf` is unchecked, a partial write leaves a truncated PPM
   at the requested path, and `GL_PACK_ALIGNMENT` is set to 1 and
   never restored. The secondary ring is never presented at all:
   `skipNonPrimary` is ignored, `drmFlipAll` is slot 0 only, and
   captures are primary-only, so a dual-display scenario cannot
   observe the second panel's content, its half-rate flipping, or
   a secondary allocation failure's mirror fallback. At base,
   `sDrmLastVblankUs` is stamped after `present` returns — after
   pacing *and* any barrier wait — at millisecond truncation, so
   pacing logic reading it sees the grant time, not a vblank (tip
   deletes the global with the DraStic path).

## Medium

5. **`sys.boot_completed` is published at splash, not at the first
   frame, and never unpublished.** The comment says "at Nano's
   first frame, as Linux's control keys publish it", but
   `drmEarlySplash` sets it before EGL setup or any present; the
   one host test codifies splash-time publication. If EGL setup
   then fails and `drmReleaseEarly` runs, or after `drmStop`, the
   property still reads 1 (probe-verified), so the ROM scan and
   launch paths the property gates proceed in exactly the states
   where on Linux they would still be waiting, and no scenario can
   present the not-yet-booted state. `property_set` failures are
   ignored throughout (splash, release, stop), so a refused write
   leaves `drm_active` disagreeing with `sDrmActive` silently.

6. **The splash's display identity is one shape, and several real
   choices are unpresentable.** Every configured display gets the
   same size/rotation, synthetic CRTC/connector ids (100+i/200+i),
   zeroed dumb buffers, and a mode with `htotal`/`vtotal`/`flags`/
   `type` all zero and an approximate clock — any shared code
   deriving refresh from mode timings gets 0 or a division hazard
   the device never presents. `persist.gammaos.nano.primary_display`
   is ignored (`sDrmPrimaryIdx` is always 0; the real splash and
   the panel-main-port hook choose it), the home turn
   (`sDrmHomeTurnDeg`) has no config input, mount rotation/turned
   panel/AFBC are always off (`drmPanelMountRotationDeg` returns 0,
   `drmResolveTurnedTargets` is a no-op) even for a two-display
   rotated config, a platform output/monitor is always refused
   (`drmOnPlatformOutput` false), `drmRescanDisplays` is a no-op
   with `sDrmRescanDeadlineNs` never armed, and `count` up to the
   config's 4 creates displays the real splash (max 2 CRTCs) never
   would, of which only two ever get rings. Some of this is
   deliberate host scope; the primary-display and rescan gaps mean
   whole shared-code branches are dead in every scenario.
   `drmProbePrimaryRefreshHz` also answers the config value before
   any splash and with no displays, where the real probe returns 0.

7. **State reset is partial in every direction.** `drmStop` returns
   early when `!sDrmActive`, leaving allocated rings, sync pointers
   and canvas state in place; when it does run it leaves the fence
   function pointers installed (probe-verified), flips, rotation,
   home turn, secondary rotation, vsync/frame-sync flags and the
   canvas turn untouched, so the SF/overlay path after a stop runs
   with DRM-path leftovers. `drmReleaseEarly` clears less (no ring,
   matrix, flip, CRTC-pending or boot-completed reset).
   `drmEarlySplash` resets neither `sDrmZeroCopy` nor the rings, so
   splash-after-setup presents the previous session's targets at
   the new size. `drmCrtcSlot` reuses slots whose `sCrtcPending`
   was never cleared (splash resets only the count). The park state
   is never invalidated: `drmReacquireForHome` succeeds repeatedly
   with no new `drmRememberInstallMatrix` (probe-verified), ignores
   its timeout, and reapplies a matrix remembered under a previous
   display config/flips over the new splash's rotation — and
   restores the matrix *before* splash+setup, so setup's Y-flip
   fold keys off the parked `sParkYFlip`, not the matrix actually
   restored if the two ever disagree.

8. **The fence and AHB fakes are more permissive than the contract
   shared code is written against.** The sync functions ignore
   display, type and attributes; destroy is a no-op; client-wait
   always `glFinish`es and reports satisfied (so a caller probing
   with a zero timeout still blocks for the whole GPU queue, and
   `drmSlotFenceReady` at base is unconditionally true); dup-fence
   always returns -1, so any shared path that hands the fd onward
   takes a branch the device path would not. The EGL-image
   pointers stay null while `drmFbId` claims the PRIME path, so
   code keying off `sEglCreateImageKHR` takes its fallback in the
   same run where code keying off `drmFbId` takes PRIME. The dummy
   `AHardwareBuffer*` values are byte offsets into an 18-byte
   array — unaligned, and aliasing after 18 allocations, so a
   re-setup's fresh slot can compare equal to a still-live old one;
   the "never dereferenced" claim rests on no shared caller
   reaching `AHardwareBuffer_*`, which nothing here enforces.

## Medium-low

- `getEglConfig` adds `EGL_PBUFFER_BIT` to the real criteria and
  ignores `eglChooseConfig`'s return (the real file shares the
  second half): on a Mesa/llvmpipe host a config the device path
  would accept can be refused here, and size criteria are minimums,
  so a >8-bit config can be returned to code that captures RGBA8.
- `drmAllocAhbTarget` leaks GL state: the new texture stays bound,
  the FBO binding is forced to 0 rather than restored, and a
  `glTexImage2D` failure is detected only indirectly via FBO
  completeness. Sizes are unchecked casts (`(GLsizei)w`); the
  splash's are bounded by HostConfig validation (1–16384, count
  1–4, quarter-turn rotation), but a 16384×16384 two-display config
  still asks for ten 1 GiB ring textures plus a 1 GiB capture
  buffer, and `captureFramebuffer`'s allocation can throw through
  the present path.
- `drmPaceWithoutVsync` is a no-op on the assumption presents pace;
  with `pace:false` in the config nothing paces at all, where the
  real function caps at 60 Hz — the vsync-off path is unpresentable
  at its device rate. `drmCrtcSlot(0)` happily allocates a slot for
  the null CRTC id.
- The orientation functions at base are verbatim copies of
  `NanoMenuDrm.cpp`'s (tip delegates the matrix arithmetic to
  `NanoCanvasTurn.h`, which is the right direction); the stale
  canvas-matrix behaviour they share is already filed against the
  real file and is not re-raised, but the copy is how the two
  drifted on findings 1–2 in the first place.
- Test coverage: `drm_host_test.cpp`'s 6 tests pin flip keys, the
  canvas matrix and splash-time boot completion; setup, flip,
  capture, blit, stop, release and reacquire have no test, and the
  fixture's manual reset (matrix, `sDrmGlRotation`) hides the
  stale-state shapes in finding 7.

## Gaps

Built/run from a base extract with stub GL/EGL/property layers, not
through the host Makefile/CMake or a real nano-headless scenario;
no Mesa/llvmpipe run, so config-choice and readback behaviour on a
real GL are from the EGL/GLES contracts, not observed. Whether any
scenario config in tree uses count>1, rotation, or `pace:false` was
not audited; the unpresentable-branch claims are from the code, not
from scenario coverage. Tip assessed by diff of this file and the
header, not by re-running the probe at tip.
