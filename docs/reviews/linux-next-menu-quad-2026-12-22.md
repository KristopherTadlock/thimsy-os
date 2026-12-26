# Adversarial review: `linux/src/libthimsy-plane/src/shell/menu_quad.c`

Date: 2026-12-22 (review #432) · Review only, no fixes
Reviewed at queue base `373eaef6` (405 lines). Byte-identical at linux-next
tip last seen `128b5ee5c`; `hook.h`/`interpose.c` changed there but the
callers below (`shade_for` → `tp_menu_quad_ring_locked(out_fb)`, swap gated
by `tp_menu_quad_leaves_to_flip()`, `turn_ring` separate from `ring`) are
unchanged in substance, so all findings stand at tip.

Deduped against prior PR #160 reviews: shade_pass #2 (desktop-GL
`restore_current` API order), #3 (S2 context-handle reuse), #5 (modifier
extension), #6 (unknown fb never demotes), D17 (duplicated GL save/restore),
fake_gl (quad content/state restore unobservable in fakes), menu_kms #12
(`take_nano_buffers` validation), menu_test/osk_test. Cited where this file
repeats a class; the rest is new. Trust context: hook runs in the game's
process, same uid — game-controlled GL/EGL state is robustness, not
privilege escalation.

## Architecture verdict

Placement is right — pure quad-index/held logic in `core/menu.c`, GL/EGL
work in the shell — but this file re-implements two seams `shade_pass.c`
already has (GL state save/restore, EGL make-current/restore) with different
coverage, and the drift is already load-bearing: shade's S2 neutralises
sample-coverage and restores read-FB/pixel-store, this file restores blend
func/equation and attrib divisor/integer that shade's lacks; neither is a
superset. Likewise the "which scanout buffer is final" knowledge lives in
`interpose.c:shade_for` (shade ring, then turn ring, then BFI copy) while
this file hard-codes "final = shade ring" — finding 1 is that seam missing.
A shared `gl_state` module (already referenced as planned in shade_pass
review) and a scanout-owner lookup returning {fbo,w,h,orientation} would
delete most findings below.

## High

### 1. Under S1 + turn (or BFI copy) the final buffer is not in the shade ring, so the menu is never drawn — and events stop draining

`:385-387`. `tp_menu_quad_ring_locked(out_fb)` searches only
`tp_g.ring[]` (the shader's scanout ring) and returns silently if not
found. But the callers pass `shade_for`'s *final* buffer
(`interpose.c:1477,1963` at base): with the turn active that is a
`tp_g.turn_ring[]` fb (`shade_pass.c:1330-1331`, separate array,
`hook.h:290-291` vs `:321-322`), and the BFI-copy path likewise returns a
turn-ring fb (`tp_bfi_copy_frame_locked` → `turn_copy_locked`). So
path (c) + S1 + turned game: swap defers to the flip
(`leaves_to_flip`), flip hands over a turn fb, lookup misses, early return
— no draw, no `tp_menu_quad_drawn`, and unlike every other exit, no
`tp_menu_drain_locked()`, so queued `shown`/`release`/`hidden` events also
stop flowing. The menu is simply absent for the whole session in that
combination, with no log. Even if the lookup were widened, `:395` draws
with `ring_w/ring_h` and `flip=0` — the turn ring has its own
`turn_w/turn_h` and the menu would need the turn's orientation, so the
fix is an owner lookup, not a second loop. Probe: simulated lookup of a
turn fb against shade-ring fbs → miss → early return (see Evidence).

### 2. `tp_menu_quad_leaves_to_flip` predicts S1 from weaker conditions than `shade_for` actually applies

`:343-345` vs `interpose.c:1438-1455`. The predicate is
`shade_on_fast && path==S1 && !owned_by_sdl && chain!=NULL`. `shade_for`
additionally requires `tp_shade_refresh_locked()` and
`tp_shade_flip_action(...)==TP_DO_SHADE`, returns 0 for a stacked game,
and `tp_shade_s1_locked` itself can return 0 (unknown fb — shade_pass #6 —
ring allocation, import failure). In every such frame the swap skips the
quad expecting the flip, the flip produces `out_fb==0` (or a BFI/turn
buffer, finding 1) and `ring_locked` is never called or misses: menu
missing that frame, and persistently missing when the S1 failure is
persistent, while core state still holds the buffer as `TP_BUF_HELD` /
shown. The decision "will S1 shade this frame" needs one owner shared by
swap and flip, or the flip needs a fallback draw when `out_fb==0`.

## Medium

### 3. `draw()` reports success without checking anything the GPU/EGL said; a failed image-target poisons the texture generation

`:282-298,302-339`. `ok=1` is set unconditionally after
`glDrawArrays`; no `glGetError` is ever read (comment `:307` is about the
game's errors, but the quad's own are indistinguishable and are left for
the game to trip over). Consequences: `p_image_target_tex` failure
(unsupported format/modifier for texturing) leaves an incomplete texture
— sampled as opaque black in GLES — blended `ONE, ONE_MINUS_SRC_ALPHA`
over the whole frame, `tex_gen` already stamped `:295` so it never
retries for that buffer generation, and `tp_menu_quad_drawn` acks
`shown`. Same stamp-before-success if `glGenTextures` fails (`tex` stays
0, target applied to texture 0, return 0; next frame generation matches,
so a later successful gen is never targeted — probe-verified). A
zero-size surface (`w`/`h` from `:360` unchecked) and an ES3 default
framebuffer whose draw buffer the game set to `GL_NONE` also "draw"
nothing yet ack shown. Conversely `image_of` failure (`:72-101`) retries
`drmPrimeHandleToFD` + `eglCreateImageKHR` every swap with no log, no
demotion, no shown — silent permanent absence. `entry_points` (`:47-53`)
never checks `EGL_KHR_image` / `EGL_EXT_image_dma_buf_import` /
`..._modifiers` on the display (shade_pass checks all three); modifier
attributes are passed whenever the buffer is non-linear (`:91-96`), which
is exactly Nano's AFBC set on the S922X-class path (c) exists for.

### 4. Two-entry context cache: a third context recompiles and leaks every frame; `forget` leaks into live contexts; key has no display

`:28,237-280,65-70`. `QUAD_CTX=2` is "game + hook", but a game alternating
two GLES contexts at swap (render + loading/video-reinit overlap) plus the
hook's ring context is three: every draw then evicts the round-robin
entry, `memset`s it (program/VBO/textures leaked in the still-live evicted
context — comment `:247` admits the names stay), recompiles both shaders,
relinks, re-targets textures. Probe: ABCABCABC → 9 creates, 7 leaked
sets. `tp_menu_quad_forget_locked` likewise `memset`s the cache without
deleting GL objects; it is called from menu teardown (GBM destroy) where
the game's context may still be alive, so each teardown/reattach cycle
leaks a set into it. The cache key is the bare `EGLContext` handle: no
display, and no `eglDestroyContext` interposer exists, so a destroyed
context whose handle value is recycled (video reinit) inherits the dead
context's program/VBO/texture names and `es3` flag — the menu_quad
instance of shade_pass #3, here also able to `glVertexAttribPointer` from
a VBO name the game now owns. `image_of` has the same shape: `b->image`
is cached with no display recorded (`:76`), created on the swap's `dpy`
but destroyed on `tp_g.dpy` (`:61`) and sampled in the hook context on
`tp_g.dpy`; a second display makes create/destroy/sample disagree.
`tp_menu_quad_drop_locked` also clears `b->image` without destroying when
`p_destroy_image`/`tp_g.dpy` is unavailable (`:61-62`) — leak by design
on that path.

### 5. GL state coverage gaps vs the file's own promise, and the ring path repeats shade_pass #2

`:10,105-202,388-402`. "Every piece of GL state the draw touches is read
before and put back" — but state the draw *doesn't* touch yet is affected
by is not neutralised: `GL_SAMPLE_ALPHA_TO_COVERAGE` /
`GL_SAMPLE_COVERAGE` (shade's S2 explicitly disables both,
`shade_pass.c:1831-1832`) will mask the quad on a multisampled surface
by menu alpha; `GL_DITHER` stays as the game left it. Draw-buffer state
is neither saved nor set (finding 3). In `ring_locked`, the saved
context is restored with `eglMakeCurrent` *before* `eglBindAPI(sv_api)`
and the result is unchecked — verbatim shade_pass #2 in this file: a
desktop-GL context current on the flip thread fails to restore
(`EGL_BAD_MATCH`) and the thread resumes with the hook's ES context
current. Early returns compound it: swap API-mismatch (`:357-366`) and
ring lookup-miss (`:387`) return without `tp_menu_drain_locked()`, and
`s_warned_api` (`:41,361`) is never reset by `forget`, so a second
display/context in the same process gets no warning either.

## Low

### 6. Partial-initialisation in `ctx_entry` is not checked

`:259-279`. `glCreateProgram()==0` flows into attach/link/getiv on
program 0 (errors left in the game's error queue, finding 3) before the
link check catches it; `glGenBuffers` failure leaves `vbo==0`, binds
buffer 0, `glBufferData` errors, and the entry is still cached — the
draw then sets attrib 0 from a null client pointer. Uniform locations
are not validated (currently safe: both uniforms are live in the
shaders). These need the same OOM realism as finding 3's texture path,
not separate machinery.

## Evidence

- Source: base `373eaef6` extract; subject byte-identical at
  `128b5ee5c` (`git diff` empty for the file); tip `interpose.c` still
  routes `shade_for`'s final fb to `ring_locked` and gates swap on
  `leaves_to_flip`; `turn_ring` still separate in tip `hook.h`.
- Probe (`menu-quad-extract/probe.py`, logic simulation of `:243-251`,
  `:385-387`, `:287-295`): 3-context alternation over 9 draws → 9
  program creates, 7 evicted/leaked sets; turn fb not in shade ring →
  miss/early-return; failed `glGenTextures` stamps `tex_gen` so retarget
  never re-runs.
- Tests read: `shell_test.c` demotion/x_name scenarios assert only
  `gl-draw` count > 0; no S1+turn/BFI quad scenario, no state-restore,
  eviction, or image-failure assertion (fake_gl review's unobservability
  point applies).
- Not run: host compile of the file (no libdrm/EGL/GLES headers on this
  VM, `pkg-config` check) and no device run; GL/EGL failure semantics
  (incomplete-texture sampling, `EGL_BAD_MATCH` on API mismatch) are from
  spec/source reading, as in prior reviews.

## Gaps

No device verification of path (c) under S1+turn/BFI, AFBC import
texturing, or multisampled surfaces; whether Nano's AFBC buffers texture
successfully on the target drivers (finding 3's trigger rate) is
unmeasured. Fence/implicit-sync ordering between Nano's writes, the quad
sample, and buffer release was not assessed — no explicit sync exists in
this file, and whether dma-buf implicit fencing covers the CPU-written
dumb-buffer case needs the menu_kms/overlay side.
