# Adversarial review: `nano/platform/linux/display/DrmBuffersGbm.cpp`

Queue base `373eaef6` (392 lines, review #447). At `linux-next`
tip `ee99a5853` the target changed +94/−46 (CU-FIRST-BOOT-2): a
card that refuses ABGR8888 gets ARGB8888 buffers from then on
(`ScanoutFormat.h`, format remembered per card by `st_rdev`),
`AHardwareBuffer_lock` hands an ARGB buffer's rows out through an
RGBA copy, the AFBC-mode refusal is removed, and
`tests/drmbuffers_test.cpp` now runs the file over a stand-in
card/GBM/EGL. The delta touches finding 1's alloc-refusal arm
only; findings 1 (plane arm)–6 stand at tip as written, since
the FBO sequence, `deviceFor`, the modifier import and the lock
fence handling are unchanged there. Review only — no fixes, no
merges.

Deduped against prior PR #160 reviews: `NanoMenuDrm.cpp`
(double-close of the AHB lock fence fd on lock failure — this
file closes it before validation, the caller closes again;
setup-unwind fb-id leak; plane selection by enumeration order;
`drmReleaseEarly`/`drmStop` ordering), `Display.cpp`/`Display.h`
and `display_test.cpp` (splash/lease ownership above this back
end), `DrmHost.cpp` (host fake's divergent contract),
`DisplayOverlayPlane.cpp`/`OverlayPlaneEgl.cpp` (the duplicated
dma-buf import and its divergent modifier failure semantics,
already filed there as "one of those is wrong" — finding 5
pinpoints this file as the wrong side), `SecondScreenSeam.cpp`
(lease fd, `dropHandle` cleanup, GL-state save gaps there) and
the overlay/second-screen tests. Those are cited where they
bound a finding, not re-counted.

Evidence: full read of the target and `DrmBuffersGbm.h`, the
contract (`NanoMenuDrmBuffers.h`, B.8), the Android back end
(`NanoMenuDrmBuffers.cpp`), callers (`NanoMenuDrm.cpp`
`drmSetupZeroCopy`/`drmFlipRingSlot`/`drmStop`/
`drmReacquireForHome`, `SecondScreenSeam.cpp` create/freeSlot,
`NanoMenuRgbFollow.cpp` sampler), the stub header and the
text/cmake tests that name this file. Probe: the production TU
compiled on this VM against stub EGL/GLES/GBM/libdrm/AHB headers
with mock implementations (mock `ioctl` for ADDFB2), confirming
findings 2, 4, 5 and 6 and the fd-number device reuse of
finding 3 as written. No device, GBM, EGL or KMS run.

## Verdict

The seam shape is right: shared KMS/flip logic in
`NanoMenuDrm.cpp`, the Linux-only allocation behind the same
`drmAllocAhbTarget` contract, fail-closed rather than returning
a `drmFbId == 0` target Linux cannot blit, and `dropHandle`
closing the lease-handle leak the overlay review found. The
weaknesses are at the joins the contract does not state: what
"success" guarantees about the plane that must scan the buffer
and about `glFbo`, which open file a `gbm_device` belongs to,
and how far the four `AHardwareBuffer_*` functions really match
the NDK contract the shared code was written against. A card or
caller slightly outside today's two call sites gets a confident
success that cannot present, or a silent contract divergence,
instead of a failure it can fall back from.

## Medium-low

1. **Allocating ABGR8888 and passing ADDFB2 is treated as
   "scannable"; no plane ever agreed.** `allocBuffer` requests
   `GBM_FORMAT_ABGR8888` with `SCANOUT|RENDERING|LINEAR`
   (`:181-182`), the EGL import and ADDFB2 hardcode
   `DRM_FORMAT_ABGR8888` (`:244`, `:297`), and success is
   returned on ADDFB2 alone (`:304-334`). ADDFB2 validates the
   framebuffer, not any plane: a primary plane whose
   `IN_FORMATS` offers only ARGB8888/XRGB8888 (common on
   non-Rockchip KMS drivers) accepts the fb and then refuses
   every page flip/atomic commit with EINVAL. The caller has
   already set `sDrmZeroCopy = true` on the strength of this
   success (`NanoMenuDrm.cpp:1524`), so there is no fallback —
   the panel stays on the splash/black while the ring flips
   into the void, and the log says "DRM zero-copy ENABLED".
   Nothing in the file or its header takes the target plane or
   its format list, so the back end cannot know. Tip's
   CU-FIRST-BOOT-2 fallback narrows this only for cards that
   refuse ABGR8888 at `gbm_bo_create`/ADDFB2 (`Made::Refused`);
   a card that allocates ABGR8888 happily but cannot scan it
   on the chosen plane still succeeds here and fails at flip
   time, now with the format remembered as "took" for that
   card. The same applies to the modifier: a non-linear
   modifier is tagged into ADDFB2 (`:301-303`) without checking
   the plane's modifier list. Fix shape: pass the plane's
   `IN_FORMATS` (or a format/modifier shortlist) into
   `drmAllocAhbTargetOn`, or validate with a test-only atomic
   commit before reporting success, and treat plane refusal as
   a format refusal so the ARGB fallback engages.

2. **Success can carry `glFbo == 0`, and GL error state is
   neither drained nor fully checked.** The one `glGetError`
   (`:275`) runs after the texture image-target but before
   `glGenFramebuffers`/`glBindFramebuffer`/
   `glFramebufferTexture2D` (`:278-283`), whose errors are
   never read; completeness is then asked of whatever is bound.
   If framebuffer generation fails (`fbo == 0`), the attach
   targets the default framebuffer (GL_INVALID_OPERATION) and
   `glCheckFramebufferStatus` on the default framebuffer
   reports `GL_FRAMEBUFFER_COMPLETE`, so the function returns
   true with `target->glFbo = 0` — against the contract's
   "glFbo … complete" (`NanoMenuDrmBuffers.h:27-28`) — and
   leaves the attach error queued for the next caller's
   `glGetError` to misattribute. Callers bind that 0 as the
   render target (`SecondScreenSeam.cpp` bind, the ring's
   `drmBindNextFbo`), so the frame renders to the default
   framebuffer/pbuffer or nowhere while the scanout buffer
   flips stale. Probe-confirmed with a failing
   `glGenFramebuffers`: `ok=1 glFbo=0 fb=42`, leftover error
   0x502. The mirror image also holds: a stale GL error left
   by the caller before allocation is read at `:275` and fails
   an otherwise good allocation (probe-confirmed), which on
   the primary ring is all-or-nothing zero-copy loss for the
   session. The sibling import in `OverlayPlaneEgl.cpp` drains
   errors first and restores bindings; this file does neither,
   and also leaves the new texture bound on success (commented
   at `:323`, but the contract only promises the framebuffer
   binding) and leaves the framebuffer binding untouched on
   the early/texture failure paths, against the contract's
   "leaves GL_FRAMEBUFFER bound to 0". Fix shape: drain before,
   check `tex != 0 && fbo != 0`, read the error again after
   attach, and restore/zero both bindings on every exit.

3. **A `gbm_device` is keyed by fd number, and the fd's
   lifetime is nowhere in the contract.** `deviceFor` matches
   `d->fd == fd` (`:106-109`) and the device lives until its
   last buffer is released (`:123-134`). That is safe only if
   every buffer is released before the fd is closed — an
   invariant the header never states and the file cannot
   enforce. If a target outlives `close(drmFd)` and the number
   is reused (the reacquire path reopens `/dev/dri/card0`,
   `NanoMenuDrm.cpp:3562-3577`, and the lowest free number is
   the likely result), the next allocation silently reuses the
   old `gbm_device`: GBM ioctls go to whatever file now owns
   that number, and the bo's GEM handle — a name in the old
   file's namespace — is handed to ADDFB2 on the new fd
   (`:298`, `:304`), where the same number can name a
   different buffer (the splash dumb buffer, another ring
   slot), producing a framebuffer over the wrong memory
   rather than an error. Probe-confirmed the reuse: two
   allocations on one fd number with a buffer alive create one
   `gbm_device`. Today's callers happen to uphold the
   invariant (`drmStop` frees the rings and runs the
   second-screen stop hook before closing `sDrmFd`; the
   overlay lease fd is never closed), which is why this is
   latent rather than live — but `dropHandle` targets keep the
   device counted live with no bo (`:314-319`), widening the
   window, and tip keys its format memory by `st_rdev` while
   leaving the device keyed by number, so the two identities
   now disagree. Fix shape: `dup` the fd into `GbmDevice` and
   close the dup at destroy (making close/reuse of the
   caller's fd harmless), or key by `fstat` identity plus a
   generation the caller bumps on reacquire, and state the
   lifetime in `DrmBuffersGbm.h`.

## Low

4. **The `AHardwareBuffer_*` quartet diverges from the NDK
   contract the shared code assumes.** Three arms, all
   probe-confirmed. (a) `AHardwareBuffer_lock` closes the
   fence fd without waiting on it (`:362`): the shared flip
   path passes a per-slot GPU fence precisely so "AHB_lock
   will wait on it" (`NanoMenuDrm.cpp:2666-2671`), so a lock
   that returns immediately hands the CPU a buffer the GPU may
   still be writing. Unreachable today on Linux — GBM targets
   always have `drmFbId != 0`, so `primeActive` holds and the
   flip path never locks, and the one live locker
   (`NanoMenuRgbFollow.cpp:60-62`) passes fence −1 — but it is
   the contract B.8 advertises, and any future CPU-read caller
   (or a secondary ring that loses its fb) inherits torn
   reads. The double-close on lock failure is already filed
   in the `NanoMenuDrm.cpp` review and not re-counted here.
   (b) `rect` is ignored (`:361`): a sub-rectangle lock
   returns the buffer base instead of the rect origin, so a
   caller honouring the NDK semantics reads the wrong rows
   silently rather than getting an error. (c)
   `AHardwareBuffer_describe` reports usage without any
   CPU-read bit (`:200`, `:350`) although `_lock` supports
   CPU read and the Android back end allocates with
   `CPU_READ_OFTEN` (`NanoMenuDrmBuffers.cpp:85-88`); shared
   code that gates a readback on described usage will refuse
   a buffer that would have locked. Fix shape: poll the fence
   (or fail if it cannot be waited), reject a non-null rect
   that is not the whole buffer, and report the CPU-read usage
   the lock actually implements.

5. **A non-linear modifier is silently imported to EGL as
   linear when the modifiers extension is missing.** The
   modifier attributes are added only if
   `EGL_EXT_image_dma_buf_import_modifiers` is present
   (`:249-258`); without it the import proceeds with no
   modifier — EGL reads the buffer as linear — while ADDFB2
   tags the same buffer with its real tiled modifier
   (`:301-303`). GL then renders through a linear view of
   tiled memory and scanout decodes the tiling: a garbled
   panel with every step reporting success. Probe-confirmed:
   modifier `0x123456789`, no modifiers extension →
   `ok=1`, no modifier in the EGL attrs, `DRM_MODE_FB_MODIFIERS`
   set in ADDFB2. Reachable only if the driver returns a
   tiled bo despite `GBM_BO_USE_LINEAR`, which the code
   otherwise anticipates (it handles non-linear modifiers at
   all). `OverlayPlaneEgl.cpp`'s copy of this import fails
   closed in exactly this case; the divergence was filed in
   that review, and this is the side that is wrong. Fix shape:
   fail (or reallocate without the modifier) when the modifier
   is neither linear nor invalid and EGL cannot be told.

6. **Failure leaves `*target` untouched and success
   overwrites it; neither is stated.** The function writes
   `target` only on the success path (`:321-330`), so a failed
   allocation leaves whatever the slot previously held —
   probe-confirmed stale `glFbo`/`drmFbId`/`ahb` surviving a
   failure — while the Android back end's contract comment
   promises "leaves it zeroed and returns false"
   (`NanoMenuDrmBuffers.cpp:65-66`) and B.8 says only "owns
   nothing". A caller that frees the slot after a failed
   allocation (the `freeGpu` shape in `SecondScreenSeam.cpp`)
   would double-free the stale handles; today's callers zero
   their slots first (`s = Screen()`, ring statics), so this
   is a contract trap, not a live bug. Symmetrically, success
   overwrites a live target without freeing it, and `target`
   and `label` are dereferenced/`%s`-printed unchecked
   (`:223`, `:321`). Fix shape: zero the target (preserving
   `scanFbo`, per contract) at entry, or state the
   caller-zeroes precondition in `NanoMenuDrmBuffers.h` and
   `DrmBuffersGbm.h`.

7. **At base, nothing executes this file.** The host tests name
   it only as text: `test_nano_stubs.py` regex-checks the four
   `extern "C"` definitions, `test_nano_cmake.py` checks it is
   listed, and `rgb_follow_test.cpp` stands in its own fake
   buffers; the file itself is compiled only in the image
   build (its header comment still says "Written, not compiled
   here", `:44-45`). Every failure arm above — FBO generation,
   modifier import, fence handling, device reuse — is exactly
   what a fake-GBM/EGL harness would pin, and the direct
   global calls (`gbm_*`, `ioctl`, the `sEgl*` pointers) give
   it no seam to do so. Tip's `tests/drmbuffers_test.cpp`
   closes much of this; the findings above are the cases to
   check it covers. The duplicated import/`hasEglExtension`
   logic against `OverlayPlaneEgl.cpp`/`EglWraps.cpp` is
   already filed in the overlay review; a shared
   `display/` dma-buf-import helper behind a small function
   table remains the refactor that makes both copies testable
   and collapses finding 5's divergence.

## Checked / cleared

- Fail-closed shape: AFBC mode (base), missing fd/EGL
  functions, missing dma-buf-import extension, bo creation,
  `gbm_bo_get_fd`, EGL image, texture and ADDFB2 failures all
  return false with the partially built pieces destroyed in
  order (FBO, texture, image, buffer) and the device live
  count decremented; no `drmFbId == 0` success is possible.
- `dropHandle`: destroying the bo after ADDFB2 leaves the
  framebuffer, the dma-buf fd held in the `AHardwareBuffer`
  and the EGL image holding the memory, and `_lock` then fails
  cleanly on the null bo, as the header promises; the device
  stays counted until release, so it is not destroyed under
  the surviving target.
- `AHardwareBuffer_lock` fails closed on a mapping whose row
  stride differs from the buffer's (`:371-380`), so the colour
  sampler holds its colour instead of reading wrong bytes;
  write locks and double locks are refused; `describe`
  reports stride in pixels and `R8G8B8A8_UNORM`, matching
  ABGR8888 memory order; unlock is idempotent-safe via
  `mapData` clearing (a second unlock returns -EINVAL).
- `hasEglExtension` matches whole words, not substrings;
  the modifier lo/hi split and the `DRM_FORMAT_MOD_INVALID`/
  `LINEAR` omissions on the ADDFB2 side are consistent;
  `drmGemHandle` stays 0 so the caller never GEM_CLOSEs the
  bo's handle; the device list and live counts are mutated
  only under `gMu`, including bo creation/destruction.
- Extension-function pointers are checked before use, and the
  second-screen caller resolves them itself since the overlay
  never runs `drmSetupZeroCopy`.

## Refactors, in leverage order

1. Make format choice plane-aware (finding 1): thread the
   plane's `IN_FORMATS` or a validated shortlist through
   `drmAllocAhbTargetOn`, and feed plane refusal into the same
   fallback tip built for alloc refusal.
2. One shared dma-buf-import helper for this file and
   `OverlayPlaneEgl.cpp`, behind an injectable function table,
   with drained GL errors, checked gen/attach and fail-closed
   modifier handling (findings 2, 5, 7).
3. Own the fd: `dup` it into `GbmDevice`, key identity on the
   card, and state target/fd lifetimes in the headers
   (findings 3, 6).
4. Align the `AHardwareBuffer_*` quartet with the NDK contract
   (fence wait, rect, described usage) or narrow B.8 to what
   is implemented and assert it at the call sites (finding 4).

## Gaps

- No device/KMS/GBM/EGL run; Mesa semantics relied on but not
  re-verified here include `gbm_device_destroy` not closing
  the caller's fd, `gbm_bo_get_fd` returning a CLOEXEC fd, and
  `GBM_BO_USE_LINEAR` being honoured or refused rather than
  silently tiled (finding 5's reachability).
- Tip delta read by diff only, not built or run at tip;
  whether tip's removal of the AFBC refusal is gated elsewhere
  (AFBC mode reaching this back end on Linux) was not checked
  beyond this file, and `tests/drmbuffers_test.cpp` at tip was
  not read.
- The probe mocks GL/EGL/GBM/`ioctl` at the header level; it
  proves this file's control flow, not driver behaviour
  (default-framebuffer completeness and attach-error semantics
  are per GLES2 spec, not measured on Mali/Panfrost).
- Dedupe is by prior report text in `~/workspace/projects/`,
  not by re-reading PR #160's full comment history.
