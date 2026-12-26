# Adversarial review: `linux/src/libthimsy-plane/src/shell/shade_pass.c`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,168 lines). Byte-identical at current
linux-next `54a8247f`; PR #164 (`remove/drastic-runner`, `af0ddc04`) does
not touch it.

Deduped against PR #160: file-by-file D12 (god file / one global `tp_g`)
and D17 (triplicated dumb-buffer and GL state save/restore, texture-param
blocks ×7), shell_test review #3/#2/#7 (S2 and grid untested, turn/shot/
sample geometry unasserted), interpose review H1–H3/M1–M5 (errno sign,
atomic tracking, fb identity, teardown scope, transient-failure demotion),
PixelGrid detector findings, and chain/runner findings C05–C07/C21/C22/
C30/D23. Cited, not re-raised; what follows is new or a material
extension. Trust context: the hook runs in the game's process as the same
uid, so game-controlled inputs are robustness/cross-game issues, not
privilege escalation; the less-trusted input is the user-selected custom
shader preset compiled in-process.

## Architecture verdict

The core/shell seam placement is sound — pure decisions in
`core/shadestate.c`, `core/turn.c`, `core/fbtable.c`, settings/geometry/
manifest and the GL runner/grid shared with Nano — but the shell side
concentrates at least seven subsystems in this one file: settings/bundle
compile lifecycle, framebuffer import, scanout-ring allocation,
plane-geometry policy, S1 + pixel-grid orchestration, the turned/BFI
copy, Follow Screen sampling, screenshot capture, S2 + GL state
save/restore, and teardown. Its ~20 entry points are declared in the
general `shell/hook.h` beside the whole hook state; shade/turn/ring/
grid/S2 fields interleave in `tp_g` while ~25 more pieces of state are
file statics, so there is no single per-device/per-context reset list —
several findings below are that list being incomplete. `sample.c` and
`shot.c` are thin wrappers whose implementation lives here under
`tp_shade_*` names; BFI's copy shares the turn ring, program, and
failure latch. Duplicated mechanisms are drifting: `free_ring`/
`turn_free_ring`, `ensure_ring`/`turn_ensure_ring`,
`shade_ring_texture`/`turn_ring_texture`, the ~35-line GL draw setup
triplicated in turn/sample/shot, and two GL state save/restore
implementations with different coverage (`shade_gl.h` still references a
shared `gl_state` module that does not exist). The recurring defect
class is latches and partial initialisation with no failure path:
demotion, `s_failed_dir`, `turn_failed`, and context creation all latch
one way and are not revisited on teardown, re-target, or transient
failure.

## High

### 1. `ensure_context` partial-initialisation latch defeats its own checks

`:157,177-201`. If context creation succeeds but an EGLImage entry point
is missing, or the first `make_current` fails, the function demotes S1
and returns 0 while leaving `tp_g.ctx`/`compile_ctx` non-null, `caps`
unqueried (zero), and `resources_live == 0`. Every later call returns 1
immediately at `:157`. Demotion only stops S1; the turned copy, BFI
copy, sample, and screenshot paths call `ensure_context` independently,
so a missing `eglCreateImageKHR`/`glEGLImageTargetTexture2DOES` becomes
a null-function-pointer call in `create_image`/`fb_texture`, and a
transient `make_current` failure leaves the compile thread free to
compile with zeroed caps (`:380-389`) and `tp_shade_should_free` never
freeing the contexts because `resources_live` was never set. The
explicit entry-point check at `:197` is nullified by the early return
on the next call.

### 2. `restore_current` restores a desktop-GL game context while the ES API is still bound

`:143-149`. `make_current` binds `EGL_OPENGL_ES_API` before making the
hook context current, but `restore_current` calls
`eglMakeCurrent(sv->dpy, …, sv->ctx)` *before* `eglBindAPI(sv->api)`.
For a game whose current context is desktop OpenGL, making it current
with the ES API bound fails (`EGL_BAD_MATCH`), the failure is unchecked,
and the game thread resumes with the hook's ES context (or none)
current. Trigger: S1/turn on the flip thread of a desktop-GL game. The
save/restore is the file's core promise ("no game GL state is touched",
`:10-11`); the API must be rebound before `eglMakeCurrent`, and the
result checked.

### 3. S2 chain/grid/copy survive game-context destruction via handle reuse

`:1948-1958,2144-2168`. S2 objects are keyed only by the `EGLContext`
handle value in `tp_g.s2_ctx`. There is no `eglDestroyContext`
interposer in the tree; teardown happens only on `eglTerminate`/GBM
destroy. A game that destroys its context and creates a new one (video
reinit) can get the same handle value back, and `tp_shade_s2_locked`
then uses the dead context's program/texture/FBO names in the new
context — `s2_alloc_copy` will `glTexImage2D` over whatever game
texture now owns `s2_copy_tex`'s name. The alternating-context variant
is also wrong: each switch `ts_chain_forget`s the other context's
chain, leaking its GL objects while that context is still alive, and
recompiles per swap. The switch also does not bump `tp_g.grid_gen`, so
detector locks from the previous picture can apply to the new one.

### 4. S2 `TS_RUN_NOTHING` leaves framebuffer 0 cleared black, every frame

`:2020-2040`. On S1, `NOTHING` discards the scanout buffer and shows
the game's frame (`:1120-1121`). On S2 the chain has already cleared
framebuffer 0 to black before returning `NOTHING` (crop misses the
display, reachable when the grid is unavailable/plan fails and the crop
chain runs), and `tp_shade_s2_locked` neither restores from the copy
texture it holds nor demotes nor sets status — the game swaps a black
frame indefinitely. A mid-chain `GL_ERROR` similarly swaps a partially
drawn framebuffer 0 (one garbled frame, then demotion). The copy exists
precisely to make restore possible.

## Medium-high

### 5. Non-linear modifiers are silently dropped instead of failing

`:160-164,478-483,684-688`. `ensure_context` requires dma-buf import
but not `EGL_EXT_image_dma_buf_import_modifiers`. Without it,
`create_image` omits modifier attributes for a tiled game framebuffer
(imported as linear: garbled or GPU-faulting) and for the scanout
buffer (kernel told tiled via `drmModeAddFB2WithModifiers`, GPU renders
linear into a tiled BO). Symmetrically, if
`drmModeAddFB2WithModifiers` is missing, `make_scanout` falls back to
plain `drmModeAddFB2` for a tiled BO. The dumb-buffer path explicitly
fails for tiled (`:671`); the GBM/EGL paths should too. Related: when
the game fb has no modifier info, `make_scanout` doesn't request
`GBM_BO_USE_LINEAR` (`:657-659`), so a driver-chosen tiled/AFBC BO is
described to kernel and EGL as linear with the GBM pitch.

### 6. Unknown framebuffer never demotes S1 to S2

`:1045-1050`. If the fb isn't recorded and `lookup_fb` fails — e.g.
`GETFB2` returns no handles because the game isn't DRM master on a
leased fd, the exact uncertainty flagged at `:521-522` — S1 returns 0
every frame with no demotion, so the swap-time S2 path that could shade
the game never runs. Every other S1 failure demotes; this one latches
the shader off for the launch while reporting only a reason string that
`report_locked` isn't even called to publish from S1.

### 7. Compile thread publishes stale results and leaks buried chains on the S2 path

`:223-233,370-445,1055`. `tp_shade_compile_on_thread` checks only
`ctx_gen`, not whether `dir` is still wanted. A bundle switched away
from during compilation still overwrites `shade.status`/`reason`, sets
`s_failed_dir`, or installs a pending chain; if the current bundle is
already `chain_dir`, the stale failure status is never corrected.
Pending chains are adopted only in S1 (`adopt_pending_locked` at
`:1055`); after demotion to S2, each preset change still wakes the
compile thread, which buries the previous pending chain — after four,
`bury_chain` falls back to `ts_chain_forget`, leaking GL programs in
the shared context, unboundedly as the user flips presets. The "never
expected" comment at `:232` is reachable by design on this path. There
is also no compile timeout or failure backoff: a pathological preset
can wedge the watch thread (which also does re-shade/free/menu duties),
and any settings-generation change clears `s_failed_dir`, so alternating
settings force repeated recompiles.

## Medium

### 8. S2 parameter updates are dropped or computed against the wrong manifest

`:302-308,1988-1992`. `update_params_locked` returns early when
`tp_g.chain == NULL` and otherwise uses the S1 chain's manifest. In a
pure-S2 launch (demoted before any S1 chain compiled, or after the 10 s
free) `.shader_params`/store changes never reach the running S2 chain
after its initial build; if the S1 chain is a different bundle, values
are laid out in the wrong manifest's order. `apply_own_target_locked`
(`:254-261`) already handles the S2 chain — this function doesn't.

### 9. `fb_texture` truncates multi-plane imports and leaks dup'd fds

`:557-566`. If `drmPrimeHandleToFD` fails for plane 1+, the loop breaks
but, `fds[0]` being valid, `create_image` is called with the remaining
planes as `-1` — a multi-planar format is imported truncated instead
of failing. When three planes share one handle, the inner dup loop
overwrites `fds[p]` for each earlier match without closing the
previous dup, leaking an fd per such import; games that recreate
framebuffers leak until `EMFILE`.

### 10. Retired-ring overflow frees the buffer still on screen

`:625-638,1056,1190-1201,1309`. Retirement defers freeing only while
`s_retired_count < TP_RING`; when slots are full, `free_ring(1)`/
`turn_free_ring` immediately `free_scanout`s the ring, including the
framebuffer the plane is showing (`drmModeRmFB` on a displayed fb
disables the plane). Reachable without an intervening game flip — the
only thing advancing `last_flip_ns` past `s_retired_at` — via two
size-changing re-shades of a paused game, or two refused commits with
size changes. The separate turn slots (`:76-79`) fixed the cross-ring
version; the within-ring version remains.

### 11. Plane rectangle/rotation recorded speculatively, with truncating casts

`:738-747,830-844`. `tp_shade_note_rect_locked` overwrites the
known-good rectangle from a request that may then be refused; a game
that sets its rectangle once and afterwards commits FB_ID only is
shaded/cropped/rewritten using the refused values until it resends the
rectangle. `plane_rotation` has the same pre-commit recording. The
casts at `:834-837` truncate 64-bit property values into `int` (a
`CRTC_W` of 2^32+640 reads as 640), and `dst.x + dst.w` at `:844` can
signed-overflow — UB in the off-screen check meant to reject such
values. Short of overflow, an oversized CRTC rectangle drives
`ensure_ring` to attempt three huge scanout allocations and, on
failure, permanently demotes the launch to S2 (`:1068-1075`), even
though the kernel would have rejected that commit itself. Validate at
note time; geometry allocation failure should shade whole-buffer that
frame, not demote.

### 12. S2 copy errors unchecked; stale/empty copy is shaded and shown

`:1917-1932,2006-2029`. Neither `s2_alloc_copy`'s `glTexImage2D`/FBO
completeness (when the wanted format *is* RGBA8) nor the blit/
`glCopyTexSubImage2D` result is checked, and no `glGetError` is read
after the copy (the next swap drains it as "the game's own"). A
multisampled framebuffer 0 whose sized format isn't texture-renderable
falls back to RGBA8 (`:1926-1927`), making the resolve blit invalid —
the chain draws the stale/empty copy over the game every frame with
`TS_RUN_OK` and no demotion. Oversized surfaces take the same path.

### 13. S2 state save/restore incomplete for wide chains

`:1732,1779-1787,1861-1865`. Only 16 texture units are saved/restored,
but the shared runner assigns sampler units per pass with no cap; a
preset pass with >16 samplers (Original/Source/many PassOutputs/LUTs)
clobbers the game's bindings on units 16+ in its own context. The
constant vertex attribute for `COLOR` is likewise overwritten with
white and never restored. Contradicts the header's "every piece of GL
state touched is put back" (`:14-15`).

### 14. Teardown/free leave latches that block recovery

`:341,2045-2142`. `s_failed_dir`, `turn_failed`, `s_target_used`,
`s_grid_y_up`, and `s_last_report` are cleared by neither
`tp_shade_free_locked` nor `tp_shade_teardown_locked`. After a
GBM-device destroy/recreate or Keep-Running lease re-target with
unchanged settings, `tp_shade_refresh_locked` sees
`want == s_failed_dir`, never re-requests compilation, `chain` is NULL,
and S1 shows unshaded frames for the rest of the launch; a turn that
failed on the old lease never retries on the new one. Teardown also
doesn't bump `tp_g.grid_gen` or reset grid picture state: in an S2-only
launch (S1 context never created, so `free_locked` early-returns
without the gen bump at `:2091`), detector locks from the old picture
apply to the new context's first frames. One `turn_failed` latch also
serves both the turned copy and BFI's copy, so a failure in either
disables both.

### 15. Stale GL errors falsely latch the turn copy / demote S1

`:572,1379,1548,1724`. The hook context's error flag is never drained
before operations that check `glGetError` afterwards. The chain runner
and grid each consume exactly one error at the end of a run; a second
queued error is attributed to the next `fb_texture` import (permanent
S1 demotion) or to a successful turned/BFI copy (`turn_failed` latch).
S2 explicitly drains the game's errors (`:1945`); the hook's own
context gets no equivalent.

### 16. S2 bundle-build failure is launch-fatal and destroys the working chain first

`:1966-1985`. A transient load failure (bundle directory being
replaced, preset not yet written) demotes to `TP_PATH_NONE` with no
retry when the bundle appears, unlike S1 where a compile failure
latches only that directory and the old chain keeps drawing. The old
S2 chain is destroyed before the new one is created, so changing to a
broken bundle kills a working shader. S2 also compiles blocking on the
game's swap thread (acknowledged in the comment) and passes `NULL` for
the debug dir, so shader debug dump silently doesn't exist on S2.

## Medium-low / low

- **Status latches never cleared by success** (`:278-290,1114-1118,
  2033-2036`): `GS_STATUS_PASSES` and `no_float_buffers` persist after
  the chain later runs fine; S2 success never sets status back to OK
  and S2 budget leaves a stale `reason`. Published status can claim
  failure while shading correctly.
- **FBO generation failure reads as framebuffer-complete**
  (`:699-706,1476-1487,1922-1928`): if `glGenFramebuffers` returns 0,
  binding 0 and attaching errors, but `glCheckFramebufferStatus` on the
  default framebuffer returns complete, so `make_scanout`/
  `sample_target_wh`/`s2_alloc_copy` report success with `fbo == 0` —
  uninitialised scanout shown, or black sample/shot as success. Ring
  texture helpers (`:1233-1238,1455-1460`) return unchecked textures.
- **Borrowed environment pointer cached forever; truncated bundle dir
  silently disables shading** (`:99,237-250`): `s_cache_root` stores
  the `getenv` pointer; a later `setenv`/`unsetenv` by the game can
  leave a dangling pointer read on every custom-preset frame, and a
  changed `THIMSY_SHADER_CACHE` is never picked up. `builtin_root()`
  re-reads `THIMSY_SHADERS_DIR` unvalidated (relative resolves against
  game cwd; a launch definition's `env` can point "built-in" shaders
  at an arbitrary bundle). `wanted_dir` ignores `ts_bundle_dir`'s
  failure: over-long cache root yields `want == ""`, treated as
  "nothing wanted" — shader on, never compiled, no status.
- **Mode cache keyed only on plane + CRTC rectangle** (`:765-799`): a
  mode change keeping the same dst rectangle, not passing through the
  interposed modeset paths (`drmModeSetPlane` not interposed), leaves
  stale `mode_w/h` indefinitely; composition geometry and screenshot
  size computed against the wrong mode. Fractional SRC rectangles
  truncated to whole pixels (`:830-833`).
- **Grid native-path failure is silent fail-open** (`:1004-1024`): Pass
  B/output failure every frame returns 0 and the caller runs the preset
  on the whole frame with status still OK — surface-target semantics
  silently not applied.
- **ES3 context creation handicapped without
  `EGL_KHR_no_config_context`** (`:165-183`): fallback config requests
  only `EGL_OPENGL_ES2_BIT`, so version-3 creation against it fails and
  the hook runs GLES 2 on ES3-capable drivers; frame/compile contexts
  can also end up version-mismatched in a share group.
- **Predictable debug-dump path follows symlinks** (`:390-392`):
  `mkdir("/tmp/thimsy-shader-debug", 0700)` ignoring failure, runner
  `fopen`s `pass<N>.frag.glsl` following symlinks. Same uid, opt-in
  debug, but a pre-planted symlink from an earlier game redirects
  writes and a pre-existing world-readable dir exposes sources.
- **Geometry-driven allocations bounded only by kernel/driver**
  (`:642-734,1638`): no hook-side cap on ring dimensions or resize
  churn (alternating sizes force three reallocations per change);
  screenshot capped per-dimension at 16384 but not by area, so a
  near-cap mode implies ~1 GiB memfd + target + readback under
  `tp_g.lock`, stalling flips.

## Refactors in leverage order

1. One explicit reset/init contract: `ensure_context` all-or-nothing
   (destroy contexts and clear caps on any failure), and a single
   per-device/per-context state list cleared by free/teardown/re-target
   (`s_failed_dir`, `turn_failed`, grid picture state + gen bump,
   target/report latches).
2. Split the file along its existing seams (fb import, scanout ring,
   bundle/settings, grid orchestration, turn-copy draw, S2) with a
   `shade_pass.h`; extract the shared `gl_state` module `shade_gl.h`
   already references, plus one ring type and one copy-draw helper, so
   fixes stop landing in one copy.
3. S2 parity with S1 failure semantics: keep old chain until new one
   builds, restore framebuffer 0 from the copy on `NOTHING`/error,
   check copy/blit errors, apply params to "the running chain" through
   one function.
4. Validate inputs at the boundary: plane rectangle at note time
   (range + commit acceptance), modifier support as a hard requirement
   for tiled buffers, owned copies of env-derived paths with truncation
   surfaced as status.
5. Compile-thread discipline: publish only if still wanted, adopt or
   discard pending chains on S2 too, failure backoff keyed by bundle.

## Checked and cleared

- Lock contract: all `_locked` entry points called with `tp_g.lock`
  held; compile thread is the deliberate exception with `ctx_gen`
  guard; `settings_lock` ordering has no inverse. Static state touched
  only under the lock.
- Deferred frees: dead-texture queue cannot overflow in practice;
  `drop_image` idempotent via slot clearing; no double-free found in
  ring/retired/turn/sample/chain paths; bundle objects freed on every
  compile path.
- Fd handling apart from finding 9: prime/GBM fds CLOEXEC and closed
  after image creation and on failure; GEM close de-duplicates shared
  handles, only for hook-opened handles.
- Bundle key/path traversal: `<target>:<32 hex>` strictly parsed;
  manifest names reject absolute/`..`, reads size-capped. Settings
  store keeps only shader/BFI keys; `.shader_params` capped at 64 KiB
  and staged under `settings_lock`. Overlay sample/shot cannot name an
  arbitrary framebuffer (`n` ≤ 256 in the proto parser).
- Integer bounds: `create_image` attribute array (max 47 of 64), shot
  stride (16384 cap before use), turn degrees normalised by callers,
  `grid_gen`/`frame_count` wrap benign. Geometry plan itself validates
  src-in-buffer and positive dst; finding 11 is what shade_pass feeds
  it and when it records it.
- Intentional latches not counted: path demotion only moves down,
  `turn_failed` for the launch, grid-unavailable per context, re-shade
  keeping committed geometry, ring reuse relying on implicit dma-buf
  fences, S2 draining the game's GL errors.

## Gaps

No device/host run, no code executed, no crafted preset/commit PoC;
driver behaviour (modifier import, context handle reuse, ES3 config
creation) taken from EGL/GL specifications and code reading. Dedupe by
report text.
