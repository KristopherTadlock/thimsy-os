# Adversarial review: `nano/NanoMenuPS3Bg.cpp`

Reviewed at queue base `373eaef6` (1,438 lines). Byte-identical blob
(`2f6a6eda8845`, header `f53c5c8b8d11`) at current linux-next
`975da983` and on PR #164 (`af0ddc04`, doesn't touch it), so every
finding stands at tip. Review only — no fixes. Static review; no code
executed, no device run. No prior PR #160 report mentions ps3bg, so
nothing to dedupe against except where noted.

## Architecture verdict

`[core]` (`nano/build/sources.txt:50`) and shared in form (zero
`#if`), but the platform contract is "the filesystem and property
store look like Android": hardcoded `/data/system/nano_xmb` dev
override then `/system/etc/nano_xmb` (`:452-464`), an
`android::base::GetBoolProperty` setup gate (`:807`), `utils/Log.h`,
and direct GLES2/EGL — all carried on Linux by the compat layer
rather than a seam (no `nanoplat::assetPath`, same shape as the
PS3Icons review's asset-root note). One TU holds five jobs: shader
programs, asset loaders (geometry + 85-keyframe sequence + glitter
LUT), gradient cache/theme cross-fade, work/half-res FBO management,
and the composite — all file-static state with no context/generation
identity. The wave maths itself (GPU Catmull-Rom, LUT coupling,
gradient quantization, frame gate) is carefully done; the weaknesses
are failure handling around it: one-way latches, unchecked GL
allocation, and invalidation that covers only some inputs. Comments
have drifted from the code (top-of-file says the month-base/theme-HSV
branches are "intentionally not carried over" — both are implemented;
the header still promises "month textures" that don't exist).

## Medium-high

1. **`init()` retry/latch asymmetry: missing/corrupt assets are
   re-read every frame forever, while a shader failure is permanent
   and still loads the 21 MB wave.** `:800-877`, callers
   `NanoMenuEffects.cpp:290,324`, `NanoMenuRender.cpp:7381-7448`.
   `sTriedInit` latches shader compilation after one attempt, so a
   transient compile/link failure (driver reset, context not yet
   current at the boot warm-up) disables the wave for the process
   with no retry short of `shutdown()` — yet `loadWaveGeo()`/
   `loadWaveSeq()` still run and upload ~21 MB of keyframes that can
   never be drawn, the exact memory the setup-wizard deferral exists
   to save. The inverse path is worse: if an asset is missing,
   truncated, or layout-invalid, `sReady` stays false and every
   `render()`/`init()` call retries the load on the render thread —
   `readAsset` re-opens (resolve probes both paths, then opens a
   third time) and re-reads the whole file, so a corrupt
   `wave_seq2.bin` costs an ~8 MB read + malloc + `ALOGE` per frame
   indefinitely, contradicting the header's "cheap to call every
   frame until ready". A corrupt dev-override in `/data/system` also
   shadows the shipped asset permanently: `resolveAsset` falls back
   only on non-existence, never on parse failure. Relatedly,
   `sBlitAProg` is excluded from the `sReady` conjunction (`:873`),
   so `ready()` can be true with the half-res clock layer dead.
   Fix shape: one init state machine with bounded retry/backoff,
   asset-then-shader ordering (or shader-then-asset with early-out),
   and parse-failure fallback to the shipped copy.

2. **GL allocation failure is unchecked and then cached as success.**
   `ensureFbo` returns completeness (`:711-729`) but `render()`
   ignores both results and records `sFbW/sFbH/sWorkW/sWorkH` anyway
   (`:1175-1185`); an incomplete gradient/work FBO (OOM on the 1 GB
   unit, oversized frame) is drawn into and composited as
   black/garbage, and because the size is now cached it is never
   retried until a resize or wave-half toggle. The frozen-scrim path
   compounds it: `sScrimLastEpoch = sScrimEpoch` is stamped before
   the build (`:1237`), so a failed build is marked built and the
   broken work texture is reused indefinitely. Same class in the
   loaders: `glBufferData` for the keyframe VBO (`:648-652`) and the
   geometry buffers (`:510-533`) is never error-checked, so an OOM
   upload leaves `sSeqReady/sWaveGeoReady = true` with a zero-size
   buffer that the wave draw then reads attributes from (GL error
   at best, driver-dependent fault at worst), with no fallback to
   the procedural ribbon because `init()` reported ready.
   `beginHalfRes` (`:943-949`) shows the intended pattern — check,
   restore, report — the main path just doesn't follow it.

3. **Corrupt wave assets reach UB and unbounded allocation; the
   length validation is necessary but not sufficient.**
   `:466-482,538-660`. `readAsset` has no size cap and trusts
   `ftell`; `loadWaveSeq` validates payload length against the
   header, but `frameCount` itself is unbounded — a large-but-
   self-consistent dev file allocates `frameCount × 256 KiB` of CPU
   floats plus the GPU buffer, and `std::vector` growth throws
   `bad_alloc` uncaught on the render thread. Numeric fields are
   unvalidated: `zwRatio` NaN/Inf, and f16 NaN/Inf X/Y/W flow into
   the LUT builder, where a NaN `w` passes the `w <= 1e-4f` guard
   (NaN comparisons are false) and `(int)((xr - min) / span * NC)`
   casts NaN/Inf to `int` — UB before the bounds check at `:623`
   ever runs. `loadWaveGeo` likewise accepts NaN/Inf normals/UVs;
   the blur propagates NaN, `l <= 0.0f` is false for NaN length, and
   NaN attributes upload silently. Reachability is the dev-override
   path and a corrupt flash (the comment at `:556-560` already
   worries about interrupted flashes for truncation, but not for
   content), so this is robustness, not a remote-input hole — still,
   the boot path should not UB on a damaged asset it explicitly
   anticipates.

## Medium

4. **Frozen-scrim invalidation covers only some static inputs, and
   the documented escape hatches are dead API.** `:894-925,1226-1237`.
   Theme colour, day/night, gradient, resize, and wave-half bump
   `sScrimEpoch`; `setWaveEnabled`, `setMusicVisTarget`, and
   `setClockWaveSurge` do not, and `sThemeFadingNow` doesn't cover
   the music morph. Concrete case: Now-Playing Waves over an app
   composites live (`compositeToScreen=true` bypasses the freeze),
   but when the player closes the ~1 s leave morph never plays in
   the overlay — the freeze early-return fires first, `sMvRaw`
   never advances back, and the glass refraction source keeps the
   music gradient/lifted wave indefinitely. `invalidateScrimWave()`
   and `invalidateGradient()` have zero callers in the tree, so the
   header's "call on a fresh overlay show" contract is unimplemented
   by every caller; a fresh show reuses whatever the last home frame
   built, including a wallpaper-composited work texture. One
   invalidation list owned by the setters (or a dirty flag per
   input) closes the class.

5. **`shutdown()`/re-init leaves stale handles and state; park/unpark
   is a live cycle, not process exit.** `:977-1001` vs
   `NanoMenuOverlay.cpp:1916-2035`. `sBlitAProg` is deleted but
   never zeroed (every sibling program is), so after a park/unpark
   cycle in which the alpha-blit relink fails, `beginHalfRes`'s
   `!sBlitAProg` guard passes on a deleted handle and
   `upscaleHalfResAlpha` uses it with stale locations — combined
   with finding 1's exclusion of `sBlitAProg` from `sReady`, nothing
   reports it. The composite quad VBO is a function-static
   (`:1378-1391`) outside `shutdown()` entirely: never deleted, and
   its cached rect survives, so a context recreation with the same
   frame rect binds a handle from the dead context. Also not reset:
   `sThemeFadeInit` (re-init snaps are skipped, fade resumes from
   pre-park values), `sSeqElapsed`, music-morph state,
   `sWaveIndexCount`, and the one-shot MSAA/discard proc caches
   (`:684-705,741-755`), which are per-context facts cached
   per-process.

6. **GL state restoration is incomplete and contradicts its own
   contract.** `:756-775,1240-1435`. `drawFullQuad` enables its two
   attrib arrays and never disables them; the composite path
   disables only `sCompPos/sCompUV` plus wave attribs under the
   comment "leave no enabled client/VBO attrib arrays behind", but
   the gradient/blit quad attribs (`sBgPos/sBgUV`, `sBlitPos/
   sBlitUV`) stay enabled whenever their linker-assigned locations
   differ from the composite's — and on the `compositeToScreen=
   false` path only `sCompPos` is disabled, so the blit attribs
   leak every offscreen build. `GL_DEPTH_TEST` is disabled for the
   wave (`:1287`) and never restored; `upscaleHalfResAlpha` leaves
   its attribs enabled, blend on, and the viewport at full size.
   Today's menu pass evidently tolerates all of this, which is
   exactly how it becomes the next TU's mystery corruption.

7. **Frame gate vs mid-frame resize: second display can composite
   an undefined texture.** `:1091-1098,1175-1185,1240`. The work
   texture is built once per frame serial, but the FBO resize check
   runs on every `render()` call: if a same-frame call for another
   display arrives with different `gFrame*` (or a wave-half toggle
   lands between calls), `ensureFbo` reallocates the work texture
   (`glTexImage2D` contents undefined), sets `sGradDirty`, and —
   because `buildFrame` is false — composites the undefined texture
   that frame; the rebuild happens next frame. One garbage/black
   frame on the second panel per resize/toggle, and the gradient
   FBO has the same shape. Gate the realloc on `buildFrame` or
   force a rebuild when the size actually changed.

## Medium-low / low

8. `localtime_r` return unchecked in `render()` and `accentColor()`
   (`:926-932,1188-1192`): on failure `lt` is uninitialized stack;
   `monthBaseColor` mods the month safe, but hour/blend/month-change
   detection read garbage. `panelW/panelH` zero divides to Inf
   composite verts (`:1369-1372`); `(int)(gFrameW + 0.5f)` is UB
   for NaN/huge layout globals (`:1130-1131`). All caller-trusted
   today, none defended.
9. `animateWave` takes `dt` uncapped (`:1037-1057`) unlike the
   theme/music paths in the same function; a NaN `dt` poisons
   `sSeqElapsed` permanently (`fmod`/floor-cast UB) and
   `waveDisplacementAt` then indexes the LUT with stale indices.
   Callers clamp `mFrameDt`, so this is a missing local guard, not
   a live path.
10. Dead weight: `<png.h>` and `<arm_neon.h>` included, never used
    (`:38-41`) — a libpng dependency in a `[core]` TU for nothing;
    `monthBaseColorBot` is a pass-through whose July special case
    was removed; `rotActive` parameter ignored. `sThemeFadingNow`
    only updates when `render()` runs, so a fade interrupted by
    leaving the wave wallpaper can leave `themeFading()` stuck true
    and the menu at 60 Hz sampling (`NanoMenu.cpp:5102,5393`).

## Tests

No test references this TU or any of its functions (the sole
`ps3bg` hit under `nano/test/` is a comment in
`NanoOverlayRaise_test.cpp`). `[core]` puts it in the CMake Linux
program and headless smoke, where the GL stub compiles every shader
and completes every FBO — precisely the failure paths in findings
1, 2, and 5 cannot fail there. The pure logic is all file-local and
untestable as-is: HSV/month colour, `computeNightDayBlend`,
`f16tof32`, `blur1D`, `animateWave` index selection, LUT build +
`waveDisplacementAt`, gradient-cache quantization. A sign error in
the LUT displacement or an off-by-one in the loop-seam crossfade —
the exact bug class the comments describe fixing — has no
regression net; neither does the freeze/invalidation matrix
(finding 4), which is pure state logic begging for a host test.

## Checked and cleared

Sequence truncation/magic/layout validation and the frameCount==0
guard; LUT empty-bin fill both directions and temporal-mean
subtraction; Catmull-Rom keyframe index wrap and crossfade weight;
theme cross-fade dt cap and first-frame snap; gradient recache
quantization (blend, theme, music endpoints exact); MSAA sample
clamp and extension-absent fallback; `beginHalfRes` failure
restoring the caller's FBO; `freeWaveSeq` guards and lazy rebuild
only on a live frame; month index mod; wave attrib offsets/stride
against the interleaved layouts; composite UV orientation and
rotation uniform; setup-wizard deferral gate itself.

## Refactors, leverage order

1. One init/failure state machine: bounded asset retry with
   backoff, shipped-asset fallback on parse failure, shader failure
   retryable, `sBlitAProg` in the ready conjunction, and GL
   allocation results checked before state is cached (findings
   1–3). Asset numeric validation (finite checks, frameCount cap)
   belongs in the same loader pass.
2. Invalidation as data: every setter that changes a work-texture
   input bumps the epoch (or sets a dirty bit), music morph joins
   `themeFading`, and the epoch is stamped after a successful
   build, not before (findings 2, 4).
3. A GL state save/restore guard (attribs, depth, blend, program,
   viewport) used by `render`/`beginHalfRes`/`upscaleHalfResAlpha`,
   and `shutdown()` resetting every handle/state field including
   the composite quad and proc caches (findings 5, 6).
4. Extract the pure logic (colour, night blend, f16, blur, wave
   timing/LUT) behind a header with unit tests; asset-root seam
   (`nanoplat::assetPath`) instead of open-coded Android paths;
   drop the dead includes/comments.

## Gaps

Static only: no code executed, no device/host run, no corrupt-asset
or OOM PoC; GL-stub CI behaviour, caller dt clamping, and
park/unpark cycling read from source; dedupe by prior report text.
