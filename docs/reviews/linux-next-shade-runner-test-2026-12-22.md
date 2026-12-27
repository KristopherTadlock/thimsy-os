# Adversarial review: `linux/src/libthimsy-shade/tests/runner_test.c`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,162 lines). Byte-identical at current
linux-next `5567085d` and untouched by PR #164 (`af0ddc04`), so findings
stand at tip and survive #164. Evidence: static review against
`shade_gl.h`/`ShadeGlRunner.c`/`ShadeChainPlan.h`, plus a syntax-only
compile of the extracted TU (`cc -std=c11 -Wall -Wextra -Wshadow
-Wstrict-prototypes -fsyntax-only`, clean). No llvmpipe run: the Makefile
guard wants 6 GB MemAvailable and this VM had ~0.96 GB; the guard was not
bypassed. Deduped: the ShadeBundle and ShadeGlRunner reviews already
raised that this suite has never compiled (its own header, `:37`, "Written,
not yet compiled (OA-36)") and that `check-gl` is out of CI
(`tests/run.sh` runs libthimsy-shade `check`, explicitly not `check-gl`) —
cited here, not re-raised. Everything below is conditional on it running.
Planner math already unit-tested in `core_test.c` is not counted as a gap;
the gaps are GL/runner integration `core_test` cannot see.

## Verdict

The checks that run are mostly well-aimed — exact error strings, tight
pixel bands, real built-in bundles through `bundle_io`, replay semantics
for history/feedback. False confidence concentrates in three places: the
rotation oracle is circular, the S2 lifecycle/state contract has zero
coverage, and whole subtests can silently skip or vanish green.

## High

### 1. Rotation oracle is circular; an identity runner passes every rotation
`marker_source` places the white texel using `ts_logical_to_panel`
(`:249`) and the expectation is computed with the same function
(`:287`, format 2 `:748`); source size equals target size (`frame_for`,
`:187-202`). The built-ins are panel-space effects, so a runner that
ignores rotation entirely (identity affines in `src/gl/runner.c`) renders
the marker where it already is, at 0/90/180/270, format 1 and 2 alike.
The only hard anchor (`:303`, top-right at 90) tests
`ts_logical_to_panel` itself, not the runner. A transpose also passes:
marker and far corner sit on the diagonal and only two corners are read
(`:297-301`); format 2 has no hard anchor at all, and neither format
anchors 180/270. The header claim (`:10-13`) is tautological as written.
Fix: hardcode the panel layout per rotation from the spec, interior
asymmetric pattern, source ≠ target size. (Suite-wide mitigation:
`core_test.c` pins `ts_logical_to_panel` against
`tests/fixtures/rotation_cases.txt` — but that proves the function, not
that the runner applies it.)

### 2. No hostile GL state, no context/lifecycle contract — the S2 surface is untested
`shade_gl.h:15-18,102-103,118-121` promises create-in-shared-context,
run/destroy in the running context, `ts_chain_forget` for a dead
context, and bundle-may-be-freed-after-create; `ShadeGlRunner.c`
resets blend/depth/stencil/scissor/cull/dither/colormask/VAO/VBO
because path S2 runs inside the game's context. The test never enables
any of that state, never frees a bundle before running its chain, never
calls `ts_chain_forget`, `ts_bundle_manifest`, or
`ts_bundle_loaded_dir`, and always passes `debug_dir = NULL`. Deleting
the state reset, or making the chain dangle into the bundle's manifest,
is green.

### 3. Silent skips and no check-count floor
Positive float-target and border-clamp paths run only
`if (caps->float_targets)` / `if (caps->border_clamp)` (`:932`, `:961`)
with no skip report: a `ts_gl_caps_query` regression under-reporting
either cap disables the real path while the forced-fallback half still
passes — the harness adapts to the bug. No caps value is asserted
anywhere, though on llvmpipe both should hold. Same pattern:
history/feedback (`:862`, `:889`) and overlay/SRC/canvas (`:1085`,
`:1094`, `:1108`) gate on `fbo_make(...)` with no `CHECK`, unlike other
sites; allocation failure returns/breaks after only load/chain checks
(`:354`, `:397-401`, `:445-449`, `:486-490`). `main` prints `s_tests`
but exit depends only on `s_failed` (`:1160-1161`) — deleting a
`test_*` call is indistinguishable from full coverage.

## Medium-high

### 4. "GLSL ES 1.00" is compile-only, in an ES 3 context, with doctored caps
The context is client-version 3 (`:97-101`); the ES 1.00 leg copies the
ES 3 caps, flips only `gles_major` (`:213-220`), and only calls
`ts_chain_create` — never runs. `#version 100` compiling under ES 3
proves neither an ES 2 driver's limits nor the ES 2 runtime path
(NPOT, precision, VAO-less attribs), yet the built-ins declare
`needs es100` precisely to run in a GLES 2 game context. Header
(`:7-9`) overclaims. CRT Simple's shipped default also never executes:
both CRT runtime tests force `shader.fast=1` (`:279`, `:336`), so the
curvature/vignette/edge/blur branch and its bindings are compile-only;
`half_res=1` (crt-simple/lcd3x/lcd) is never run.

### 5. Bind table: 7 of 26 kinds; format-1 uniforms unprobed; sizes conflated
Exercised format-2 kinds: `mvp`, `source`, `param`, `frame-count`,
`output-size`, `history`, `pass-feedback` (+ COLOR attrib). Never
bound: `final-viewport-size`, `frame-direction`, `rotation`,
`original-aspect(-rotated)`, `original-fps`, `frame-time-delta`,
`subframes`, `original`, `original-size`, `source-size`,
`history-size`, `pass-output`, `pass-output-size`,
`pass-feedback-size`, `lut`, `lut-size`, `zero`, `unset`
(`ShadeBundle.h:192-217`). Green mutations include swapping the size
kinds, zeroing size `.zw` reciprocals (only `.xy` read, `:643-645`),
vec2-size handling, int/bool scalar types (only `uint` FrameCount),
array-uniform `[0]` stripping, uniform-block refusal,
bind-naming-nothing, inactive-bind skipping. No chain binds >2
samplers, so texture-unit collisions are invisible; LUT
upload/sampling and alias/`PassOutput<n>` non-sequential reads never
run. Format 1 has no synthetic probe shader: its `u*`/RetroArch
classification is exercised only by whatever the built-ins declare,
and with source = target = panel size, swapping
`uLogicalSize`/`uTargetSize`/`uPanelSize` is undetectable.
`present_ns` is never set, so FPS/delta timing and its `advance`
gating are dead code to this test.

### 6. Sampling and formats: nearest/edge/mipmap=0, rgba8(+16f) only
Every format-2 pass line is `filter=nearest … mipmap=0`; wrap is only
`edge`/`border`. `linear`/`unspec` filtering, `repeat`/`mirror` wrap,
mipmap generation, and float-linear downgrade can break green. Of 29
target formats only `rgba8`/`rgba16f` render — the format table
(R/RG swaps, signed/unsigned, rgb10a2, srgb, integer clear) and the
driver-refused-format fallback note are untested.

### 7. Direct-final decision and error results never produced
`final-logical` and `fragcoord-last` never appear; neither does a
`viewport:<param>` last pass or a format-2 absolute-scaled last pass.
`TS_RUN_NOTHING` (crop-miss clear-to-black, invalid SRC) and
`TS_RUN_GL_ERROR` are never produced — returning `TS_RUN_OK` with a
stale target is green. Compile/link failure status+log, missing
source for the chosen variant, and format-1 `needs es300/es310`
unsupported are untested; only format-2 es310-on-es30 is.

## Medium

- **History/feedback depth-1, self-only.** Only `OriginalHistory1`
  (`history 1`) and `PassFeedback0` on one pass (`:859`, `:884`):
  History≥2/ring wrap in GL, first-frame History1 fallback (frame 1's
  output never read), history reset (the `:848` comment claims reset
  restarts "them"; only feedback reset is checked, `:902-906`),
  feedback of a non-last pass, and size/rotation change mid-history
  are all green. Replay coverage itself is genuinely good.
- **Budget far-over only.** `budget_px = 1000` against 320×240 buffers
  (`:540`): the ×4 conversion, `>` vs `>=`, partial-pass counting,
  float/feedback/history/original-copy accounting, and refusing under
  `test_overlay` are green; no just-under/just-over pair, no
  run-after-refusal. The `passes:4` check (`:542`) formats the status
  itself — it does not prove the hook reports `TS_RUN_BUDGET` that
  way, nor that the target was left untouched. The source texture is
  really 4×4 while the frame claims 640×480 (`:537-539`).
- **SRC/canvas/overlay oracles are swap-invariant.** Canvas dst
  (16,12,32,24) checked at (2,2) and centre (32,24) (`:1108-1122`):
  swapping x/y and w/h still contains the centre and excludes (2,2).
  SRC test has `src_y=0` and a uniform blue half (`:1093-1106`):
  ignoring `src_y`, vertical flip, offset-within-blue are green.
  Overlay is rotation-0, source=target, uniform; its side-effects on
  history/feedback/budget are unproven. Alpha is never asserted
  anywhere (`max3`/`same_rgb`, `:160-170`), so alpha-mul/clear-alpha
  mutations are invisible suite-wide.
- **Crop/Blur oracles one-dimensional.** 4:3 checks black rows,
  centre, soft-edge ≤2 in x∈[180,240) (`:421-433`) — shifting the
  picture ~40px horizontally (edge leaves the window, soft=0) passes;
  no left/right column checks. 8:7 checks only top/bottom centre rows
  on uniform grey (`:455-466`): ignoring the crop entirely passes.
  `TS_CROP_SIZE_OUTPUT` and crop+rotation never run. Blur Fill:
  solid-average fill, wrong hue (`max3 > 40` against ~128 expected),
  pillarbox, and feather/edge params are green; scanlines at 270
  (angle also 90) missing, so a `rotation == 90`-only mutation passes.
- **EGL/driver identity assumed.** Surfaceless Mesa falls back to
  `eglGetDisplay(EGL_DEFAULT_DISPLAY)` (`:102-103`); config asks ES2
  renderable, context v3; nothing asserts/prints
  `GL_RENDERER`/`GL_VERSION`, no `glGetError` in the harness. A
  non-Mesa vendor ignores the Makefile's llvmpipe env — a green log
  cannot distinguish llvmpipe from another driver despite the header.
- **Leak checking disabled** for the only GL exercise
  (`Makefile:78` `detect_leaks=0`, Mesa rationale at `:207`): a
  per-create/destroy leak in the long-lived hook's shader-switch path
  is invisible; no suppression-file alternative. The test also never
  destroys its EGL surface/context (`:1158-1159`).
- **S2 narrow:** rotation 0, 1 texel wide, x=0 only (`:564-610`) —
  horizontal flip green; `source_y_up`/`target_y_up` only ever set
  together, never independently.

## Medium-low / low

- Built-in list hardcoded with a separate `BUILTIN_COUNT 6`
  (`:205-206`) and "first 4" for rotations (`:263`); packaging globs
  `builtin/*/`, so a seventh bundle ships automatically while this
  list does not follow. Mitigated at base: the six dirs are exactly
  the list, and `linux/tests/test_global_shaders.py` asserts the dir
  listing against its model — but updating that does not force
  updating `kBuiltins`. Crop bundles run only at rotation 0.
- Makefile staleness: `ShadeGlRunner_cxx.o` omits
  `GlobalShaderModel.h` and compiles without `-MMD`
  (`Makefile:149-152`), so incremental `check-gl` can reuse a stale
  C++-compile object; `grid-dumps/.../plan.json` is a plain file
  target (`Makefile:228-230`) — a dump run that writes it then fails
  leaves a newer-than-binary file treated as up to date.
- Format-2 folder loading: multi-pass/multi-variant/LUT folders,
  parse-fail status, unknown formats other than 3, F2 es100 variant,
  and variant preference when several fit (GL side) untested
  (`:1017-1044`).

## Cleared

CHECK macro sound (evaluates once, counts, drives exit); EGL failure
exits 1, GLES <3 is `CHECK(0)` not a skip, missing built-in is a
counted failure; CRT scanline direction 0 vs 90 catches
angle-0-at-90; unbound-uniform refusal with status+message; param
default vs live value; FrameCount mod; OutputSize xy (also proves
pass1 `Source` reads pass0); COLOR=white; History1 previous-frame,
replay-doesn't-advance, advance-after-replay; feedback
cleared-first-frame, replay-doesn't-compound, reset-clears-feedback;
rgba16f→rgba8 planner fallback note + clamp arithmetic; border→edge
fallback note + edge texel; es310-only-on-es30 and bundle-format-3
unsupported with exact reasons; folder load loads only listed
variants; test overlay = picture × 128/255 at rotation 0; far-over
budget refusal; S2 vertical orientation for
viewport/source/absolute last passes; 4:3 black bar rows at exact
boundaries; built-ins create at `#version 100` and `300 es` in an ES3
context; tolerances mostly tight/exact; cleanup mostly disciplined.

## Refactors, leverage order

1. Independent hardcoded rotation oracle: interior asymmetric
   pattern, source ≠ target, hard anchors at all four rotations,
   both formats.
2. Hostile-state + lifecycle cases: dirty GL state before run,
   bundle freed before run, `ts_chain_forget`, shared-context create.
3. Assert caps on llvmpipe, drop conditional skips, add a
   check-count floor; make `fbo_make`/alloc failures counted.
4. One probe shader per bind-kind group (sizes incl. `.zw`/vec2,
   LUT, alias, pass-output, timing with `present_ns`), format-1
   `u*` probe with distinct source/target/panel sizes.
5. Run the ES 1.00 leg in a real ES 2 context (or rename the claim);
   run CRT at shipped defaults and `half_res=1`.

## Gaps

Static review + syntax-only compile; no llvmpipe/device run (memory
guard, above), no mutation run — escapes are by reading; dedupe by
prior report text. The never-compiled/check-gl-out-of-CI findings
from the ShadeBundle/ShadeGlRunner reviews remain the gating issue:
until this suite runs somewhere, every claim above is conditional.
