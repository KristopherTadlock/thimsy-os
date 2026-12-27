# Adversarial review: `nano/NanoMenuPS3Particles.cpp`

Date: 2026-12-24. Queue base: `373eaef6` (448 lines). Current
`origin/linux-next` tip when checked: `e3bf46149`; the file and its header
are byte-identical there, so every finding stands at tip. Review only; no
fixes.

Evidence: read the file, `NanoMenuPS3Particles.h`,
`NanoMenuPS3ParticleCloud.h` (800-point cloud), the sole caller
(`NanoMenuPS3Bg.cpp` update/render/shutdown and its
`waveDisplacementAt`), the overlay park path in `NanoMenuOverlay.cpp`, the
frame-dt clamping in `NanoMenu.cpp`, and the `[core]` classification in
`nano/build/sources.txt`. Probe-verified by compiling the base file against
stub GLES2/property/log headers and a recording fake GL under
`~/workspace/projects/extract-ps3particles/` (compile-failure latch,
shutdown-then-render, VBO-generation failure, GL state left behind). No
test in the tree names `ps3part` (only the include census).

Dedupe: the `NanoMenuPS3Bg.cpp` and `NanoMenuOverlay.cpp` reviews did not
file particle findings; the park/shutdown join below is new. The
firmware-extracted cloud's provenance is already filed in `ASSET-REVIEW.md`
(generate procedurally), cited not re-raised.

## Verdict

The centre is right: a fixed 1400-particle pool (plus a doubled music
pool), eye-space homes from the extracted cloud with edge reflections,
friction/spring stepping at a fixed substep, CPU projection with the
firmware constants, spinning-normal specular, depth-of-field darkening,
wave coupling through the real silk displacement with the rotation
transpose applied correctly, and one additive point-sprite draw of an
8-float interleaved buffer. Setup-wizard deferral correctly returns
before latching `sTried`, so the field loads lazily once setup clears.
The weaknesses are lifecycle and identity at the joins: shutdown is
never called by the background that owns it, a failed first init latches
forever, GL state is left mutated, the 30 Hz rebuild cache is keyed by
call parity rather than by frame/target/parameters, and the music pool's
fade is applied twice. No critical; several medium-high.

## Medium-high

### 1. Shutdown is unreachable from its owner; stale GL identity survives park and context loss

`ps3part::shutdown()` has no caller anywhere in the tree.
`ps3bg::shutdown()` deletes the wave/gradient/composite programs, textures,
FBOs and buffers and clears its ready flags, but never calls it — and
`ps3bg::shutdown()` is exactly what `overlayGpuPark()` invokes to drop
the XMB GPU working set behind a game ("parked, XMB GPU working set
dropped"). So the particle program, VBO, 1400-particle pool and 45 KB
upload buffer (double during music) are retained through every park,
against the park's stated purpose. Worse, `sReady` stays true: if the GL
context is destroyed and recreated across the park (or any surface
recreate), `render()` draws with program/VBO names minted in the dead
context — names that in the new context are either invalid or, worse,
collide with unrelated objects the menu created meanwhile. Nothing in
the file records which context its objects belong to. And `shutdown()`
itself is incomplete: it does not reset the function-static
`sPartFrame`/`sLastUseExtra`/`sDrawCount` inside `render()`, the
attribute/uniform locations, or the RNG, and `clear()` keeps vector
capacity. Probe: render once, `shutdown()`, render again — the second
render re-inits but, on odd frame parity with `useExtra == sLastUseExtra`,
skips the rebuild and draws the stale `sDrawCount` (1400) from the fresh,
never-uploaded VBO (`glBufferData` calls: 0).

### 2. First init failure latches forever; GL object failure is "ready"

The header promises "Cheap to call repeatedly until ready. Returns true
once usable", but `sTried` is set before compiling and never cleared on
failure: one shader-compile or link failure — including a transient one,
such as init racing a not-yet-current context — disables the glitter for
the life of the process. Probe: compile fails, then succeeds; second
`init()` still returns false. Inside the success path, nothing is
checked: `glCreateProgram()` returning 0 is attached/linked/queried as
program 0; `glGenBuffers` failure leaves `sVBO == 0` and `init()` still
returns true (probe-verified), after which `render()` binds buffer 0 and
hands `glVertexAttribPointer` small integer offsets as client-array
pointers. Attribute locations are likewise trusted: only `sLocSpark`
is guarded `>= 0` in render, so a -1 for pos/size/bright/color (driver
optimising an attribute out, or a future shader edit) is passed to
`glEnableVertexAttribArray`/`glVertexAttribPointer` as a huge GLuint.
Uniform locations at -1 are harmless in GLES; attribute locations are
not, and the file already knows the distinction for spark.

### 3. Render leaves GL state mutated

`render()` enables `GL_BLEND`, sets `glBlendFunc(GL_ONE, GL_ONE)`,
disables `GL_DEPTH_TEST`, binds its program and VBO and enables five
attribute arrays. On exit it disables the attribute arrays, unbinds the
buffer, and sets the blend function to
`GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA` — an assumed "standard", not the
caller's previous function. It leaves depth testing disabled, blending
enabled, and its program bound (probe-verified all three). The immediate
caller happens to re-assert blend state after the call, and nothing in
`NanoMenuRender.cpp`/`NanoMenuPS3Bg.cpp`/`NanoMenuEffects.cpp` ever
enables depth testing, so today the leak is mostly latent — but the
contract is invisible in the header, and any future depth-tested pass
drawn after the background (or a caller that had depth on) silently
inherits the particle pass's state. The comment in the caller, "ps3part
restores the standard blend when done", overstates what is restored.

### 4. The 30 Hz rebuild cache is keyed by call parity, not frame, target, or parameters

Rebuild alternates on `sPartFrame++ & 1` per `render()` call. But
`ps3bg::render()` is called once per draw target (dual-screen: secondary
wallpaper pass, then primary), with a frame gate so time advances once —
the particle render sits in the composite section and runs per target.
So on a dual-screen device the parity flips between panels: whichever
panel draws second reuses a buffer projected with the first panel's
rotation (the wave-coupling displacement `D` is baked per particle using
`rotMat`), frame height (point size) and night blend (brightness), and
the alternation means each panel gets a fresh projection only every
other frame, phase-shifted against the other. The same cache ignores
parameter identity generally: a rotation/resize/theme change, or the
music blend moving, is baked at most every other call — mostly a
one-frame cosmetic lag on single-screen, but combined with the
shutdown case in finding 1 the cache has no invalidation input at all
beyond the extra-pool toggle. `sDrawCount`/`sLastUseExtra` being
function statics also puts them outside `shutdown()`'s reach.

### 5. Update is not frame-rate safe below 30 fps; NaN dt poisons it permanently

`update()` runs at most two 1/60 substeps per call and discards any
remainder over one substep. The header calls this "frame-rate safe", but
below 30 fps simulated time runs slow in proportion: the menu's own
animating cap is 20 fps (`frameTimeUs = 50000; // 20fps for particles`
in `NanoMenu.cpp`), where dt is clamped to 50 ms and two substeps cover
33 ms — the field animates at two-thirds speed exactly in the mode paced
for it, and at the 10 fps idle cap at one-third. Input hygiene is also
absent: a NaN `dt` makes `sAccumMs` NaN, after which every comparison
is false and the field never steps again (no recovery path; `shutdown`
is unreachable per finding 1). The current caller clamps dt to
1–100 ms, so NaN is a contract hole rather than a live path, but the
slow-motion at the shipped frame caps is live. Negative dt similarly
banks negative time that later frames must repay.

### 6. Music pool fade is applied twice, and "kept warm" is freed

The extra pool's morph fade multiplies both the projected count
(`nExtra = 1400 * sMvBlend`) and each particle's brightness
(`brightScale = sMvBlend`), so total extra light goes as blend², not
the linear fade the header describes ("blend 0..1 fades the extra
pool's brightness") — the comment claiming "the look is the same fade,
just cheaper" is not true of the composition. The count cut also always
drops the same highest-index extras first, so the fade is a fixed subset
shrinking rather than a uniform dimming. Lifecycle contradicts the
header too: `setMusicVisBlend` is documented as a second pool "spawned
lazily and kept warm", and `step()`'s comment says the pool "stays
warm", but `render()` frees the pool and reallocates `sBuf` the first
frame the blend settles to 0 — so every track change re-spawns 1400
particles and reallocates the upload buffer, the churn the warm pool
was meant to avoid. While the blend is merely tiny (> 0.0001), `step()`
still advances all 1400 extras although `nExtra` rounds to ~0 drawn.

## Medium

- **Culling and wave sampling ignore the shader transform.** Particles
  are culled at |ndc| > 1.15 before `uScaleX`/`uScaleY`/frame-rect
  remapping, and `waveDisplacementAt(visualX)` is sampled at the
  unscaled, un-remapped column. On a 4:3 panel `scaleX = 1/0.75 ≈ 1.33`,
  so the visible band is |ndcX| < 0.75 while culling keeps 1.15 (wasted
  projection, edge reflections pushed off-panel), and the sampled wave
  column is off by the same factor — the glitter rides a neighbouring
  column's undulation, not its own. An inset `frameNdc` (letterboxed
  frame) is likewise invisible to both. Point size has the mirror
  problem: `sizePx` scales with `frameH/720` but the 12/22 px caps do
  not, so on a 1440p panel glints are relatively half size, and
  `GL_ALIASED_POINT_SIZE_RANGE` is never queried.
- **Unvalidated render inputs.** `frameNdc` is dereferenced without the
  null guard `rotMat` gets; NaN `nightBlend` passes both clamps and
  uploads NaN brightness; NaN `sMvBlend` (via `setMusicVisBlend(NaN)`,
  whose clamp comparisons are both false) silently reads as menu-only.
  Finite out-of-range values are clamped correctly; non-finite ones are
  not considered anywhere.
- **Deterministic field, stale header, platform facts in `[core]`.**
  The RNG seed is a compile-time constant and never reseeded, so every
  boot spawns the identical field and respawn sequence (visual only).
  The header's top comment still says the glitter is "drawn into the
  ps3bg work FBO over the wave", while the render comment and caller
  draw it to the panel after the composite — the two contracts disagree
  about tonemap/rotation. The file is `[core]` in `sources.txt` yet
  includes `<android-base/properties.h>`, `<utils/Log.h>` and GLES2
  directly and keys behaviour off the Android property
  `sys.gammaos.nano.setup_active`; that works only because the compat
  layer shims those headers, so the platform seam is the shim, not the
  code — the same shape filed for other `[core]` files. `sincosf` is a
  GNU extension, fine on bionic/glibc, unportable beyond them. There
  are no tests for any of this file.

## Cleared

- Wave-coupling rotation math is correct: `visualX` uses the rotated x,
  and the displacement is injected through the transpose
  (`R[1]*D, R[3]*D`), so 180° panels flip sign and phase as intended.
- Spawn indexing into the 800-point cloud is clamped; age fade-in/out,
  respawn at age 0, and the spring/friction step are stable for the
  shipped constants (spin phases stay bounded over a particle life).
- Setup-wizard deferral does not latch: `init()` returns false before
  setting `sTried`, so the field loads once setup clears.
- Finite blend/night values are clamped; extra-pool count is clamped to
  the pool size; premultiplied additive blending matches the fragment
  shader's output; culled particles write brightness 0 rather than
  stale positions being drawn bright (their other fields are stale in
  the buffer, but size/position with zero brightness contribute
  nothing under additive blending — except a stale large `aSize` still
  rasterises a full point sprite of zeros).

## Gaps

Probe-compiled against stub headers and a recording fake GL, not a real
GLES driver or device: context-loss name collision, point-size range
clamping, and the dual-panel parity phase are assessed from the call
pattern and GL contract, not observed on hardware. Whether the overlay
park actually destroys the GL context on shipped devices was read from
the park code, not run. The web original (`index.html`) was not
available to check the "1:1 port" constants against. Tip assessed by
diff (empty). Extract cleaned up.
