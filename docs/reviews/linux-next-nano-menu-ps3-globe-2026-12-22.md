# Adversarial review: `nano/NanoMenuPS3Globe.cpp` (424 lines, 2026-12-22)

Single-file review #412 from the line-count queue, real issues only, deduped
against PR #160's earlier reports — in particular `NanoMenuMusicGlobe.cpp`
(NPOT map, libpng `setjmp`/vectors, FBO/state/context classes),
`NanoMenuPS3Bg.cpp` (init latch, unchecked GL allocation, state restoration),
`NanoMenuPS3Particles.cpp` (unreachable shutdown, stale GL identity),
`NanoMenuShaders.cpp` (private `compileShader` copies, reversed-edge
`smoothstep`), and the PS3 menu/boot/radio reviews; those classes are cited
below only where this file has a concrete, materially different instance.
Reviewed at queue base `373eaef6` with its header, callers
(`NanoMenuPS3Menu.cpp` open/close/nav/render, `NanoMenuSetupWizard.cpp`),
and build lists (`nano/build/sources.txt:73` `[core]`, `nano/Android.bp:98`).
Tip `6ec58779c` is byte-identical for this file and its header; every finding
stands at the tip. Review only, no fixes.

## Verdict

The shader port itself is careful — clamped `asin`, longitude wrap via
`GL_REPEAT`, correct composite orientation, null-rotation identity fallback.
The failure boundaries are not: a one-time shader failure turns the whole
Time Zone screen (and the setup-wizard timezone step) permanently black, the
documented asset-retry can never retry, and an incomplete FBO leaks its
binding into the caller's frame. All three are reachable through the
module's own documented warm-up flow, not exotic inputs.

## Medium

### 1. One shader failure = permanently black timezone screen; the latch can never clear
`:275-309,311-323`; `NanoMenuPS3Menu.cpp:19719,19913-19928`

`sTriedInit` latches program compilation after a single attempt, so a
transient failure — driver reset, context not yet current at warm-up, or a
GLES2 stack without fragment `highp` (`FS_GLOBE` opens
`precision highp float;`, optional in fragment shaders) — leaves
`sReady == false` forever. The caller then never leaves warm-up:
`ps3globe::ready() && ++mTzGlobeWarmFrames >= 2` short-circuits, `ap` stays
0, and `renderTimezoneGlobe` paints an opaque black fill plus chrome at
alpha 0 — a black screen the user must cancel out of blind, in both the XMB
picker and the first-run wizard step. Worse, the one reset path is gated on
success: `closeTimezoneGlobe` calls `shutdown()` only
`if (ps3globe::ready())`, so closing and reopening never clears
`sTriedInit` either; only process restart recovers. The maps are still
loaded and uploaded on the failing path, for a globe that can never draw.
Fix shape: bounded shader retry (or retry on each open), a warm-up timeout
that fades the chrome in without the globe, and unconditional `shutdown()`
on close.

### 2. The fallback texture defeats the documented asset retry
`:195-200,302-308`; header `:44-47`

`init()`'s comment promises to "(Re)try the map loads until they succeed
(assets may mount slightly after first render on a cold boot)", and the
header says it is "cheap to call every frame until ready (retries the asset
loads)". The code makes retry impossible: a failed load is immediately
replaced by `makeFallbackTex()` in `sTexDay`/`sTexNight`/`sTexClouds`, so
the `if (!sTexDay)` guards never fire again. A map missing or unreadable at
first open is a flat deep-blue globe for the rest of the session — and in
the wizard flow, which never calls `shutdown()` at all (below), for the
process lifetime. `ready()` returns true throughout, so nothing
distinguishes the degraded state. `resolveAsset` compounds it: the
`/data/system/nano_xmb/globe/` override shadows the shipped
`/system/etc/` copy on existence only, so a corrupt override never falls
back to the good shipped map — it falls back to blue. Probe: with assets
absent, first `init()` does 6 `fopen`s and reports ready; second `init()`
does 0. Track "loaded real map" separately from "has a texture", and fall
through to the shipped path on parse failure.

### 3. Incomplete FBO: binding leaked to caller, then composite feedback; failed resize poisons the size cache
`:255-269,352-364,393-396`; `NanoMenuPS3Menu.cpp:19928-19930`

`render()` saves the caller's framebuffer, then `if (!ensureFbo(fw, fh))
return;` — without restoring it. `ensureFbo` has already bound `sFbo`, so
on incompleteness (OOM allocating the frame-sized RGBA texture is the
realistic route) the caller draws its chrome into the incomplete globe FBO
and the frame presents without it. The leak then compounds: next frame
`prevFbo` is captured as `sFbo` itself, so if `ensureFbo` now succeeds,
pass 2 "restores" to the globe FBO and composites `sFboTex` into itself —
sampling the bound render target, undefined contents — and the real
framebuffer gets only the black fill. The resize path has the mirror bug:
`sFbW/sFbH` update only on success, but `glTexImage2D` has already
re-specified the texture at the new size, so returning to the old size hits
the `w == sFbW && h == sFbH` fast path and renders/composites a
wrong-sized (or undefined) texture with no completeness re-check. Probe
(mock GL): incomplete render leaves `curFbo=19` vs caller's 777; after a
failed 200x50 resize, returning to 100x100 issues 0 `glTexImage2D` and 0
completeness checks while storage is still 200x50. Restore `prevFbo`/
viewport on the early return and invalidate the cached size on any
re-specification.

### 4. No thread contract; shutdown/reclaim only half-wired
`:311-323,325-355`; `NanoMenuPS3Menu.cpp:19669-19682,19714-19719,19905`;
`NanoMenuSetupWizard.cpp:714,1393`

The header states no threading rules, but the callers split the API across
threads: `beginTzGlobeFade`'s own comment says it runs "on the input thread"
(GL has no context there) and calls `snapTo()`; `tzGlobeNav`'s `setTarget()`
comes from input handlers; `tick()`/`init()`/`render()` run on the render
thread. The eased-rotation floats are plain shared state — a data race in
C++ terms, and `snapTo`'s two-step `sLon`/`sTgtLon` write can interleave
with `tick()` to ease toward the stale target. The sharper edge is
`closeTimezoneGlobe` → `shutdown()`: if the close handlers share that input
thread, its `glDeleteProgram/Textures/Framebuffers` run with no current
context — the names are zeroed, the GPU objects are not freed, and each
open/close cycle leaks the ~3 MB of maps plus FBO the close comment says it
reclaims. (Dispatch threading was not fully traced; see Gaps.) Separately,
the wizard flow never shuts the globe down when leaving the timezone step
— no `closeTimezoneGlobe`/`shutdown` call in `NanoMenuSetupWizard.cpp` — so
after first-run setup the programs, maps and frame-sized FBO stay resident
until an XMB open/close cycle happens to free them, and a context recreation
in between leaves `sReady` true over stale names (the particles-review
class, live here because the wizard path has no park hook at all).

## Medium-low / low

- **`tick()` hangs or poisons on non-finite/huge targets** (`:337-347`).
  The wrap loop subtracts `2π` per iteration: `sTgtLon = ±inf` never
  terminates, and at `|dLon| ≳ 1e9` float ulp exceeds `2π` so the
  subtraction rounds back to the same value — an infinite loop on the
  render thread (probe: `1e9f - 2π == 1e9f`). A NaN target or NaN `dt`
  (both clamps are NaN-transparent) poisons `sLon` permanently; only
  `snapTo` recovers. Today's callers pass table degrees converted to
  radians, so this is latent API surface, not a live input — but
  normalising with `fmodf`/remainder and a finite check costs nothing.
  Relatedly `sLon` is never re-normalised, so repeated antimeridian
  navigation drifts it unboundedly (precision loss after thousands of
  wraps; cosmetic). Same NaN-transparency in `render()`: NaN `alpha`
  passes both clamps into the uniform, `panelW/panelH == 0` divides to
  Inf NDC, and `(int)(gFrameW + 0.5f)` is UB for NaN/huge layout globals
  (the PS3Bg-review instance, repeated here).
- **Shader-helper zero handles and unchecked locations** (`:141-171,
  283-300`). If `glCreateShader`/`glCreateProgram` returns 0 (context loss,
  OOM), the subsequent `glGetShaderiv`/`glGetInfoLog` calls are invalid and
  `log[1024]` is printed uninitialised — an unterminated-stack read into
  the log. Attrib/uniform locations are never checked for -1; a drifted
  name would pass -1 to `glVertexAttribPointer` (error, degenerate quad,
  black globe) with `ready()` still true. Reversed-edge
  `smoothstep(1.30, 1.0, …)` in `FS_GLOBE` is the GLSL-ES-undefined class
  already filed in the NanoMenuShaders review; here it is the atmosphere
  halo only.
- **PNG loader: deduped classes, concrete instances** (`:175-247`).
  NPOT override map + `GL_REPEAT` + mipmaps = texture-incomplete, samples
  black (shipped maps are 1024x512 POT per `ASSETS.md:108`); dimensions
  over `GL_MAX_TEXTURE_SIZE` fail `glTexImage2D` unchecked, same black
  result with success reported; IHDR dimensions are unbounded, so
  `std::vector` allocation throws uncaught on the render thread, and a
  decode error `longjmp`s over the live `pixels`/`rows` vectors, leaking
  the buffer (MusicGlobe/Canyon findings, same loader shape). The
  `/data/system` + `/system/etc` paths and `<utils/Log.h>` in a `[core]`
  file are the Android-shaped-shared-code class already filed. One
  sub-case is new: if `makeFallbackTex()` itself fails (`glGenTextures`
  returns 0), `sTex*` stays 0 and every `init()` call — every warm-up
  frame — re-opens and re-decodes the PNGs on the render thread.
- **GL state left behind** (`:366-423`). `render()` restores only FBO
  binding and viewport (and not even that on the finding-3 path). It leaves
  blend enabled with its blend func, the composite program bound, texture
  units 1/2 bound to the earth maps and unit 0 to the FBO texture,
  `GL_ARRAY_BUFFER` unbound, attrib arrays disabled by bare location
  (possibly the caller's), and the clear colour changed. Depth test,
  scissor and cull are neither set nor restored, so pass 1 inherits
  whatever the preceding menu pass left — a scissored or depth-tested
  caller clips/occludes the globe FBO render silently. Deduped class
  (particles/PS3Bg/MusicGlobe); the caller happens to draw chrome after
  the globe and re-assert its own state today.

## Checked and cleared

Shader math: `asin` input clamped, `atan` longitude mapped to `tuv.x`
0..1 with repeat wrap at the antimeridian, poles clamped on T, fresnel and
terminator terms bounded; outside-disc halo direction normalised.
Composite UVs and the rotation-matrix application match the sibling
renderers, with identity fallback for null `rotMat2`. Finite `dt`/`alpha`
clamping is correct. PNG transform chain verified by probe (below): RGB,
RGB+tRNS, RGBA, gray, gray+tRNS, gray+alpha, palette+tRNS and 16-bit gray
all yield `rowbytes == w*4` RGBA8, so the upload format assumption holds
for every colour type. The FBO texture is NPOT-safe (CLAMP + LINEAR, no
mipmaps). `shutdown()` itself zeroes every handle and both latches — the
problems are who calls it, on which thread, and the `ready()` gate, not
its body. Caller lon/lat values are bounded table degrees.

## Probes

Stub-header compile of the TU on this machine (`g++ -std=c++17 -Wall
-Wextra`, mock GLES2, real libpng): compiles with one
`-Wmisleading-indentation` warning at `:342`. Mock-GL runtime probe
(`--wrap,fopen` counting): missing-asset `init()` ready with 6 fopens,
second `init()` 0 fopens (finding 2); incomplete-FBO `render()` leaves the
globe FBO bound instead of the caller's (finding 3); failed resize then
return to cached size re-issues no `glTexImage2D`/completeness check
(finding 3); successful render leaves blend on and the composite program
bound. libpng probe over 9 generated PNGs (colour types above plus NPOT):
all `rowbytes == w*4`. Float probe: `1e9f - 2π` is a no-op (finding:
tick hang threshold).

## Gaps

No device or real-GL run; the GLSL was not compiled by a driver or
validator (none installed), so the `highp`/reversed-`smoothstep` behaviour
is from the GLES2/GLSL-ES specs, and whether shipped stacks expose fragment
`highp` was not checked. Input-vs-render dispatch threading for the close
handlers was not fully traced — finding 4's context-less `shutdown()` is
conditional on the caller's own "input thread" comment applying to them.
Asset mount timing on cold boot not observed. Dedupe by report text.
