# Adversarial review: `nano/platform/linux/display/OverlayPlaneEgl.cpp` (588 lines)

Queue base `373eaef6`; byte-identical at linux-next tip `14b93135`
(diff checked locally and tip/head verified via relay), so all
findings stand at tip. Review only — no fixes, no merges.

Deduped against the `DisplayOverlayPlane.cpp` review (dimension /
pitch / offset validation on `buffers`/`alloc`/`frozen` reaching the
EGLint casts here, import/alloc failure with no error to the hook,
generation crossing on queued jobs, detach state), the
`overlay_plane_test.cpp` review (this file excluded from the host
test, compile+link gated only, never executed in CI; FakeGpu cannot
fail), and the `SecondScreenSeam.cpp` review (mediump uv there,
GL-state save gaps there). Below is new or materially extended for
this file.

Evidence: static review of the file, its header contract
(`DisplayOverlayPlane.h:252-286`), the caller
(`DisplayOverlayPlane.cpp` pump/present/detach, `OverlayLayer.cpp`,
`NanoMenu.cpp` create/teardown), `EglWraps.cpp`, and the hook's
frozen sender (`menu_kms.c:931-961`). A `-fsyntax-only -Wall
-Wextra` compile of a base extract against host EGL/GLES2/GBM/libdrm
headers passes — the header comment's "written, not compiled"
(OA-36) is at least syntax-true on x86_64 host headers. Nothing was
executed; no device, EGL, GBM or hook run (check Z1 still owed).

## Verdict

The seam shape is right: EGL/GLES/GBM isolated behind the `Gpu`
interface, the plane logic host-testable with a fake, one canvas,
three-plus-three menu buffers, one finish quad handling the flip
and all three alpha forms, fences flushed on the render thread and
waited on the link thread. The state save/restore in `finish()` is
the most complete of the three copies in the tree. Weaknesses are
identity and failure semantics at the joins: which context, which
render node, what "success" means for the frozen frame and for a
display that cannot import at all, and a copy that is not
texel-exact.

## Medium-high

1. **Teardown runs every GL call with no current context, and the
   context identity is never bound.** `createEglGpu` checks only
   `eglDisplay != nullptr` (`:582-585`); `ctx_` is stored and
   explicitly unused (`:206`), never compared with
   `eglGetCurrentContext()`. `begin`/`importTex`/`finish` therefore
   operate on whatever context happens to be current, and `end()`
   (`:398-414`) plus the destructor issue `glDeleteFramebuffers` /
   `glDeleteTextures` / `glDeleteProgram` unconditionally. The one
   production teardown destroys the context first:
   `NanoMenu.cpp:6414-6421` makes nothing current, destroys the
   context and surface, and only then calls
   `overlaylayer::destroy()` → `detach()` → `gpu_->end()`, against
   the header contract that every call but `waitFence` is made with
   Nano's context current (`DisplayOverlayPlane.h:252-253`). GL
   calls with no current context are undefined (Mesa dispatch may
   no-op or crash depending on build); the EGL-image and GBM/fd
   cleanup still runs, so the failure mode is a possible crash on
   overlay exit, or silent object leakage into a destroyed context
   that happens to be benign. Fix shape: destroy the layer before
   the context in `NanoMenu`, and/or have `end()` check
   `eglGetCurrentContext() == ctx_` and skip GL deletes (logging)
   when it is not, since the objects die with the context anyway.

2. **A display that cannot import dma-bufs still attaches as a
   working layer.** The constructor logs when
   `EGL_EXT_image_dma_buf_import` / `eglCreateImageKHR` /
   `glEGLImageTargetTexture2DOES` is missing (`:199-202`) but still
   returns a `Gpu`; `begin()` then succeeds on the canvas alone
   (`:211-238`), `PlaneLayer::attach` succeeds, and every
   `importTarget` fails forever (`:458`). Nano has already taken
   the no-window overlay path (`NanoMenu.cpp:1064-1080`), so there
   is no SurfaceFlinger fallback left: the menu layer exists, the
   hook's buffers are dropped in `pump()`, and no frame ever
   presents. Failing `createEglGpu`/`begin` when import is
   impossible would let `create()` refuse and Nano fall back.
   Related capability gaps in the same check: `EGL_KHR_image_base`
   and `GL_OES_EGL_image` are never verified (proc-address
   non-null is taken as support), and `destroyImage_` is not in
   the `importTex` guard (`:458`), so a missing destroy proc leaks
   every EGL image instead of refusing.

## Medium

3. **The frozen frame's success is not checked where it matters:
   single-plane only, completeness never verified.** `importTex`
   builds plane-0 attributes only (`:459-466`) and, with
   `fbo=false`, skips the framebuffer-completeness check that
   targets get (`:488-493`). The hook explicitly sends same-handle
   multi-plane framebuffers as frozen (`menu_kms.c:941`:
   `handles[1] == handles[0]` passes, e.g. NV12 from a video
   game), with only plane 0's pitch/offset in the line. Importing
   that as a one-plane NV12 EGL image fails on Mesa (plane 1
   attributes required) — or, for a format that imports but is not
   texture-complete/sampleable (integer, depth, some 10-bit/YUV
   forms), succeeds and samples as opaque black, the GLES
   incomplete-texture result. Either way `importFrozen` can return
   true and path (d) composites the menu over black instead of the
   paused frame, with no log distinguishing it from "no frozen
   frame". No `eglQueryDmaBufFormatsEXT`/modifier query is used
   anywhere, so format support is discovered only by failing.

4. **`finish()` is not a texel-exact copy.** Three compounding
   choices: the fragment shader interpolates `vCanvas`/`vTarget`
   at `mediump` (`:101`), canvas and frozen textures are `LINEAR`
   (`:222-225`, `:483-486`), and dithering is inherited — Nano
   never disables `GL_DITHER` anywhere in its tree, GLES initial
   state is enabled, and `finish` neither saves nor disables it
   (`:337-380`). At 1080p and above, mediump varying quantization
   (fp16-class on Mali/Panfrost) shifts sample positions by
   around a texel near the right/bottom edges; LINEAR then blends
   neighbours and dither perturbs the quantized result. For the
   straight-alpha form that is arguably smoothing; for the
   premultiplied form and especially opaque-over-frozen it means
   the menu text is blurred and the frozen game frame is not
   reproduced byte-for-byte, which is the one form whose whole
   point is "the game's frame, unchanged, with the menu over it".
   The sibling copies made the opposite choice (`NanoMenuDrm`
   scratch and `DrmBuffersGbm` targets are `NEAREST`;
   `SecondScreenSeam` is `NEAREST` with its own mediump finding).
   Exactness needs highp coordinates (or `gl_FragCoord`-derived
   texel centres) plus NEAREST when canvas and target sizes match,
   and dither off for the copy.

5. **Render-node identity falls back to a guess.**
   `openGbm()` (`:522-549`) asks EGL for the device's render node,
   but the extension names (`EGL_EXT_device_query`,
   `EGL_EXT_device_drm_render_node`) are never checked — proc
   addresses are taken on faith — and any failure silently falls
   back to `/dev/dri/renderD128` (`:73`). On a multi-GPU or
   reordered-`card`/`renderD` system that is a different device
   than the one EGL draws with: GBM allocation can succeed there
   and every AFBC import into Nano's context then fail (or the
   hook's plane commit reject the buffer), with the log naming
   only the node that was opened. The result is cached for the
   life of the `Gpu`, so there is no retry with the right node.
   The comment's invariant — "the render node EGL draws with,
   never the card" — is exactly what the fallback cannot promise.

6. **Canvas-binding invariant breaks on the failure paths.**
   `importTarget` drops the old target first, and on import
   failure returns without `bindCanvas()` (`:258-264`);
   `importTex` restores the framebuffer binding it found, which
   after the drop is 0, so Nano's next draw goes to the 16x16
   pbuffer until something rebinds. `allocTargets` and
   `importFrozen` both rebind on failure (`:318`, `:331`) — the
   asymmetry is the tell. Same shape: `dropTarget`/`dropFrozen`
   deleting a currently-bound FBO/texture leaves binding 0 / the
   unit unbound with no canvas rebind, and `end()` leaves FBO 0
   rather than the pbuffer. `OverlayLayer::ready()` rebinding
   before each frame masks most of this in production; the `Gpu`
   contract ("the canvas is bound again afterwards",
   `DisplayOverlayPlane.h:272-274`) is not kept by the
   implementation itself.

## Medium-low

7. **No lifecycle state machine.** `begin(w,h)` returns true
   immediately if a canvas exists, whatever size was asked for
   (`:212`), so a resize is silently ignored and `finish` stretches
   the old canvas into new-size targets. After `end()`,
   `importTarget`/`allocTargets`/`importFrozen` resurrect targets
   with no canvas (`finish` then always fails), and `fence()`
   still creates syncs. `allocTargets` with `n <= 0` succeeds with
   a zeroed layout and no fds (`:278-324`; `first + n` can also
   overflow before the bound check), and `fds`/`out` are
   dereferenced unchecked. The current caller guards all of these
   (protocol parse caps `n`, attach is once), so this is contract
   fragility, not a live path — but the interface header states
   none of the preconditions.

8. **Fence fallback defeats the stuck-frame watchdog.**
   Without `EGL_KHR_fence_sync`, or when sync creation fails,
   `fence()` calls `glFinish()` on the render thread (`:382-391`).
   The link thread keeps heartbeating while the render thread is
   stuck in `glFinish`, so the heartbeat-withholding that detects
   a wedged GPU on the fence path (`kStuckMs`) never engages on
   the fallback path — a hung GPU hangs the overlay with the gate
   held and heartbeats flowing. Smaller: `waitFence` with a
   negative `timeoutMs` wraps to a near-infinite EGL timeout
   (`:387-388`; caller passes a constant 50), and
   `waitFence`/`dropFence` leak the sync if `fences_` were ever
   false for a live fence (`:385`, `:395`).

9. **GL state contract is strong but not complete, and error
   state is destroyed.** `Saved`/`restore` (`:137-185`) cover
   viewport, program, units 0/1, array buffer, attrib 0 in full,
   colour mask and the five enables `finish` touches. Not covered:
   dither (finding 4), sample coverage/alpha-to-coverage, other
   enabled attribs and attrib divisors / a bound VAO (extensions;
   Nano itself uses none today), and the original framebuffer
   (canvas is bound instead — by design, but only correct if the
   caller had the canvas bound). `finish` and `importTex` drain
   `glGetError()` before starting (`:340-341`, `:481-482`),
   silently discarding Nano's pending GL errors, and `finish`
   checks exactly one error after the draw (`:367`), so a restore
   failure is reported as success. `begin` likewise changes
   viewport and clear colour without restoring, and clears under
   whatever scissor/colour-mask Nano left, so the canvas's first
   contents can be partially uninitialised.

10. **Duplicated EGL-import and state-save logic, divergent
    failure semantics.** `importTex` re-implements
    `DrmBuffersGbm.cpp`'s dma-buf import (same attribute list,
    same modifier omission for linear/invalid), except there a
    missing modifiers extension silently imports a tiled buffer
    as linear while here it errors (`:467-478`) — one of those is
    wrong for the same hardware. `hasExtension` is copied from
    `EglWraps.cpp:72-80`; canvas creation duplicates
    `NanoMenuDrm`'s scratch FBO; `Saved`/`restore` is the third
    GL-state save in the tree (`NanoMenuDrm::drmTurnBlit`,
    `SecondScreenSeam`), each covering a different subset. And
    because every EGL/GL/GBM call is a direct global, none of
    this file's failure cleanup (alloc rollback, import failure,
    fence shapes) can be unit-tested without a device — the fake
    in `overlay_plane_test` tests the caller, never this file.
    A shared `display/` dma-buf-import + state-save helper behind
    a small function table would collapse the divergence and make
    the cleanup paths host-testable.

## Checked / cleared

- Orientation: canvas flip and frozen unflipped are correct given
  EGL-image v=0 is memory row 0 (scanout top); the three alpha
  forms match the header, straight division clamps and handles
  a=0, opaque falls back to black without a frozen frame.
- `finish` save/restore core (finding 9's list) is exact,
  including attrib-0 pointer/buffer/enabled and active texture;
  the quad, program binding of attrib 0 before link, and uniform
  setup are correct; shader compile/link failures are handled.
- Alloc rollback: fds closed, own BOs and targets dropped,
  canvas rebound on failure; common-layout check (modifier +
  pitch, one plane, offset 0) matches what the protocol can
  express; `gbm_bo_get_fd` ownership (caller closes, BO retained
  in `own_`) is right; `end()` is idempotent and drops targets
  before destroying the GBM device and closing the render fd.
- Non-linear modifier without the modifiers extension is an
  explicit error, not a silent linear import; linear/invalid
  omission matches `DrmBuffersGbm`'s established pattern.
- Fence create-then-`glFlush`, slice wait returning
  1/0/-1, drop-after-wait: matches the caller's handshake;
  extension word matching in `hasExtension` is exact.
- Canvas and target FBO completeness are checked; index bounds
  on targets; texture parameters (clamp, no mipmap) make NPOT
  canvas/targets complete in GLES2.
- Syntax-only compile of a base extract passes with
  `-Wall -Wextra` on host headers (evidence note above).

## Refactors, leverage order

1. **Bind context identity and fix teardown order** (finding 1):
   layer destroyed before context, `end()` tolerant of a dead
   context, `createEglGpu` refusing a null/wrong context.
2. **Fail attach when dma-buf import is impossible** (finding 2),
   so Nano falls back instead of running a dead layer; check
   `EGL_KHR_image_base` / `GL_OES_EGL_image` / destroy proc too.
3. **Frozen-frame honesty** (finding 3): reject or properly
   import multi-plane formats, verify sampleability, log
   black-fallback as its own case.
4. **Texel-exact finish** (findings 4, 9): highp texel-centre
   coordinates, NEAREST at equal sizes, dither/sample-coverage
   saved and disabled, stop draining Nano's GL errors.
5. **Render-node identity** (finding 5): extension-checked device
   query, no silent `renderD128` fallback (or log it as a guess
   and verify backend against EGL), retry on import failure.
6. **Shared display helpers + function table** (finding 10): one
   dma-buf import, one GL-state save, host-testable cleanup.
7. **Contract hardening** (findings 6-8): canvas rebind on every
   path, lifecycle state, `begin` size check, alloc argument
   validation, fence-fallback watchdog parity.

## Gaps

Static review plus a syntax-only compile; nothing executed, no
device/EGL/GBM/hook run — dma-buf import of KMS dumb buffers on
the render node, AFBC render-target import, modifier behaviour
and mediump precision on the target GPUs remain check Z1's to
prove. Mesa/EGL semantics (incomplete-texture sampling, modifier
omission, no-context GL calls, multi-plane import requirements)
taken from the specifications and the tree's own usage, not
measured. Dedupe by prior report text.
