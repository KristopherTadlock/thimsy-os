# Adversarial review: `nano/NanoMenuMusicCanyon.cpp`

Queue base `373eaef6` (742 lines). Current `linux-next` tip
`b7f38abd` and PR #164 (`af0ddc04`, DraStic-wrapper removal) are
byte-identical for this file and its header; every finding stands at
tip and survives #164. Review only; no fixes. Deduped against the
`NanoMenuMusic.cpp` review (caller lifecycle, bands, dt clamp noted
there in general), the `NanoMenuPS3Bg.cpp` review (file-static GL
state with no context generation — same class, concrete instance
here), and the asset-provenance record (`ASSETS.md:101` already
flags the normalmap ASK/regenerate; not re-reported as new).

Evidence: full read of the TU and header, caller sites in
`NanoMenuMusic.cpp`, `NanoMenuAudioBands.h`, build lists
(`nano/build/sources.txt:91`, `nano/Android.bp:119`, include census
`[core]`), asset list, and numeric probes over the 57×41 preset
table. No build or device run; no test in tree links this TU.

## Architecture verdict

The seam shape is right: a lazy, self-contained visualizer module
behind `init/shutdown/reset/render`, bands passed by value, no audio
dependency. The CPU heightfield substitution for vertex texture
fetch is the correct GLES2 adaptation, and the CPU/shader UV math
genuinely matches (below).

What is not right is identity and failure handling. Everything is
file-static with no GL-context generation, no FBO-completeness or
GL-error checking, and a one-shot init latch; `ready()` therefore
means "init returned true once", not "the objects named in the
statics are valid in the current context at the current size". The
preset table is 2,337 hand-transcribed floats with no validation
and six columns nothing consumes, and the clamps that keep the math
finite silently rewrite ten presets' terrain width. The asset path
is Android-shaped in `[core]` code (`/data/system/...` override
ahead of `/system/etc/...`, `<utils/Log.h>` shim, direct GLES2 +
libpng), consistent with sibling modules but still no asset seam.

## Findings (new / materially extended only)

### Medium-high

1. **Negative terrain width is clamped to a sliver, not mirrored**
   (`:625`, preset column `tWidth`). Ten of 57 presets (indices 18,
   29, 41–47, 56) carry `tWidth = -1.1499` (one `-0.4399`); the
   guard `P[C_tWidth] > 0.1f ? ... : 0.1f` turns a mirrored
   276-unit-wide lattice into a 24-unit-wide one for both the CPU
   heightfield and the shader uniform, and every cross-fade into or
   out of those presets plateaus at the clamp instead of sweeping
   through zero. Whatever the web does with a negative width
   (mirror), this is not the claimed 1:1 port for ~18% of the
   cycle. Sibling: preset 15 has `tTexScale = 0`, clamped to 0.1
   at `:627`, changing its texture tiling by construction. The
   clamps exist to avoid division by zero, but they are applied to
   signed quantities where the sign is the data.

2. **Init failure is a permanent latch, and partial init leaks**
   (`:250,502-503,541,572`; caller `NanoMenuMusic.cpp:935,1118`).
   `sTriedInit` is set before any work and only cleared by
   `shutdown()`. The minimize/occlusion path frees GL only when
   `ready()`, so a failed first init — normalmap not yet mounted,
   transient shader/link failure, asset briefly absent — is never
   retried on resume or on re-cycling to Canyon; only fully
   closing the player (unconditional `shutdown()` at `:910`)
   re-arms it. On the failure paths themselves, already-linked
   programs (and, if `buildMesh` ran, buffers) are left allocated
   with no owner until that same shutdown. `init()` is documented
   "cheap to call repeatedly until ready" (`NanoMenuMusicCanyon.h:36`)
   — after one failure it is cheap because it does nothing, forever.

3. **`ready()` does not imply renderable: no FBO completeness, no
   GL error checks, size latch on failure** (`:401-440,656`).
   `makeRT` never calls `glCheckFramebufferStatus`, `ensureRTs`
   returns `true` unconditionally, and `rt.w/rt.h` are recorded
   even if texture/renderbuffer storage failed — after which the
   early return at `:424` latches that size as good. An incomplete
   scene FBO (depth16 + RGBA8 unsupported combination, storage
   OOM at a larger panel) renders black/feedback garbage with
   `ready() == true` and no log. Same shape in `init`: attribute
   locations are never checked for -1 before
   `glEnableVertexAttribArray` in `render`, and `glGen*` results
   are trusted. The half-res targets are NPOT-safe (CLAMP/LINEAR),
   so this is about failure visibility, not the common path.

4. **Normalmap decode trusts the override file completely**
   (`:309-360`). `/data/system/nano_xmb/canyon/` is probed before
   the shipped path, and whatever PNG is there is decoded with no
   dimension cap: `w`/`h` come straight from IHDR into
   `sNormalPix.assign(w*h*4)` and a `rows` vector of height `h`,
   so a corrupt or hostile override is an unbounded allocation
   (uncaught `bad_alloc` in the UI process) or a libpng parse of
   attacker-chosen data in a privileged menu. The transform chain
   also never verifies the result is 4 bytes/pixel
   (`png_get_rowbytes` unchecked) before the sampler and
   `glTexImage2D(GL_RGBA)` assume RGBA stride. And
   `sNormalPow2` is computed for the CPU sampler but ignored for
   the GL texture: a non-power-of-two override gets
   `GL_REPEAT` wrap, which is texture-incomplete in strict GLES2 —
   the fragment sheen samples black while the CPU heightfield
   keeps working, a silent half-broken visualizer. The shipped
   128×128 asset avoids all of this; the override path is the
   exposure, and the planned asset regeneration
   (`ASSETS.md:101`) must preserve power-of-two or this bites.

5. **GL state is borrowed, not restored; handles have no context
   identity** (`:591-742,551-574`). `render` saves/restores only
   the FBO binding and viewport. It leaves blend enabled with its
   own blend func, depth test disabled, clear colour set to the
   fog colour, its program bound, texture units 0/1 bound to its
   textures, and it disables attribute arrays by location —
   locations are per-program, so `drawQuad`'s disable can switch
   off an array the caller had enabled under the same index.
   Callers currently re-set enough state that this is latent, but
   the module's contract (header: "render to the currently-bound
   framebuffer") promises composition it does not fully honour.
   The statics also carry no EGL-context generation (same class
   as the PS3Bg finding): after a context recreation, `ready()`
   stays true over dead handles, and `shutdown()` deletes names
   in whatever context is current — names that may by then belong
   to someone else.

### Medium

6. **`reset()` restarts the camera but not the image**
   (`:578,696-710`). The feedback ping-pong buffers are only
   cleared in `ensureRTs` on a size change. Cycling away from
   Canyon and back inside Now-Playing calls `init(); reset();`
   (`NanoMenuMusic.cpp:1236`) with the module still ready, so the
   first frames composite the previous session's warped feedback
   ghost over the restarted flythrough. Preset/camera also keep
   advancing on every frame where alpha is merely fading out
   (`render` runs while `alpha > 0.001`), so "restart" state
   depends on fade timing.

7. **Six preset columns are dead; the table is unvalidated**
   (`:51-55`). `timeAhead`, `focalDepth`, `focalVar`, `skyBlur`,
   `lod`, `fadeColour` are transcribed for all 57 presets and read
   nowhere; `vWorldY` is likewise a written-but-unused varying.
   Either the web features behind those columns (focal blur, LOD,
   fade colour) were dropped without the "1:1" claim being
   qualified, or the columns are ballast that invites transcription
   drift. There is no test, checksum, or range validation over the
   2,337 floats — the negative-`tWidth` and zero-`tTexScale`
   cases above are exactly what a column-range check would have
   surfaced. No compiled test links this TU at all.

8. **NaN inputs latch permanently; camera precision is unbounded**
   (`:591-613`). The guards are comparison-based, so NaN `dt`,
   `alpha`, `bass`, or `mid` passes every check: NaN `dt` makes
   `sPresetT` NaN (the `while` never fires, interpolation yields
   NaN uniforms), NaN `bass` poisons `sCamZ` until `reset()`.
   Bands are clamped to [0,1] by the producer today, so this is
   contract fragility, not a live path. Separately, `sCamZ` is a
   `double` narrowed to `float` per frame with no wrap: after
   hours of continuous Canyon the float spacing at `camZ` (~0.06
   at 1e6, reached in roughly a day at typical speeds, sooner at
   speed 49) quantizes `wz` and the UVs into visible stepping.
   `panelW/panelH <= 0` similarly divides into inf/NaN vertices
   with no guard.

9. **Per-frame upload reallocates** (`:656-658`). The 61,502-vertex
   strip height buffer (~246 KB) is re-uploaded with
   `glBufferData` every frame, orphaning/reallocating driver
   storage each time instead of `glBufferSubData` into the
   existing allocation; on a Mali-class part at 60 fps that is
   ~15 MB/s of avoidable allocation churn on top of the
   30,720-cell CPU heightfield (61k bilinear samples) that is the
   module's real cost. The full three passes also run at any
   alpha above the caller's 0.001 threshold, including the
   invisible tail of the leave fade.

## Cleared

- CPU heightfield UVs match the shader's exactly (`:625-652` vs
  TERRAIN_VS): same `wx`, same `(wz + camZ*tSlide)` scroll, same
  denominators; the strip index map (`:443-464`) correctly
  evaluates `sampleHeight` once per grid cell, and the degenerate
  row wrap is well-formed.
- `sampleNormal` wrap is correct for both power-of-two (bitmask,
  including negative coordinates in two's complement) and NPOT
  (modulo) cases, and its row orientation matches the uploaded
  texture's v=0-first-row convention.
- Feedback swap order is right: pass 2 writes `sFeedB` from
  `sFeedA`, then swaps so pass 3 presents the new buffer; first
  frame reads the cleared buffer from `ensureRTs`.
- Preset ranges are otherwise sane: fog max > min for all 57,
  feedback within [0, 0.9], zoom 39–160°, speed positive; no
  cross-fade passes through a vertical eye→target axis.
- PNG error handling uses `setjmp` with cleanup on the paths
  taken; `shutdown()` frees programs, textures, buffers, RTs and
  CPU vectors and resets the latches (context caveat in finding 5
  aside). Null `rotMat2` is handled; alpha is clamped above.

## Refactors, in leverage order

1. A small GL module base shared by Canyon/Globe/Bg: context
   generation token, state save/restore guard, FBO completeness
   checked at creation, init that can retry after transient
   failure and unwinds partial allocations.
2. Asset seam for `nano_xmb` (one resolver, platform roots behind
   it) plus a validating PNG loader: dimension/byte caps,
   rowbytes assertion, NPOT-safe wrap choice — shared by the
   sibling modules that copy `resolveAsset` today.
3. Preset table as named-field structs generated from the source
   JSON with a range/column-use check in tests; decide the six
   dead columns (implement or drop and qualify the 1:1 claim);
   treat signed width/scale as data, guarding only true zero
   denominators.
4. `reset()` clears feedback; `glBufferSubData` for the height
   strip; wrap `sCamZ` modulo the texture tile period to keep
   float precision bounded.

## Gaps

No build, no device run, no comparison against `canyon_port.js`
itself (not in tree) — the negative-width and dead-column findings
are against the in-tree 1:1 claim and the table's own data, not a
diff with the web original. GL failure modes are from the ES2
spec, not observed on hardware.
