# Adversarial review: `nano/shade/gl/ShadeGlRunner.c`

Reviewed at queue base `373eaef6` (1,215 lines). Byte-identical at current
linux-next `975da983` and on PR #164 (`af0ddc04`), so every finding stands at
tip and survives #164. Review only; no fixes.

## Architecture verdict

The shared-core split is genuinely right: one dual-licensed runner compiled by
Linux's libthimsy-shade (via the 282-line adapter in
`linux/src/libthimsy-shade/src/gl/runner.c`, which `#include`s this file) and,
at SA1, Android's bundle runner; every non-GL rule delegated to the planner
(`ShadeChainPlan.h`), the caller owning picture import and hand-back. Format 1
(name-classified uniforms) and format 2 (bind table) share target management,
sampling and the copy program. The weaknesses are not structural: they are
state/error hygiene at the GL boundary, frame-state that advances before the
frame is known to have run, and inputs (manifest indices, frame geometry,
active-uniform shapes) trusted past what the parsers actually guarantee. The
one test suite that exercises this file on a real driver
(`linux/src/libthimsy-shade/tests/runner_test.c`, llvmpipe) is explicitly
"written, not yet compiled (OA-36)" and `check-gl` is kept out of CI
(CU-REVIEW-25) — already raised in the ShadeBundle review, cited not re-raised;
it means none of the behaviour below has ever executed anywhere.

## Medium-high

### 1. Frame state advances before the frame succeeds; a refused or failed frame is not retryable as the same frame

`sgr_chain_run` mutates chain state at four points, none rolled back:
timing (`:1108`, before the budget check at `:1118`, so a budget-refused frame
still consumes its present time and the next frame's `FrameTimeDelta`/
`OriginalFPS` are computed from a frame that never ran), the history push
(`:1154-1161`, before the passes), each feedback target's `cur` flip
(`:1199`, inside the pass loop), and target (re)allocation. Any later failure
— a target that will not allocate (`:1197`), a non-invertible
`final_to_logical` (`:1188`, checked only after the original copy and history
push have already run) — returns `SGR_RUN_GL_ERROR` with history already
pushed and earlier passes already flipped and drawn. A caller that retries the
same picture with `advance=1` pushes the same Original into history twice and
flips feedback again, so `PassFeedback` then reads the buffer the failed
attempt just wrote; a caller that retries with `advance=0` gets correct
feedback but a history ring with a duplicate frame. There is no ordering in
which "this frame failed, run it again" is sound, and the header does not say
so. The invertibility check in particular is pure arithmetic on caller input
and could be done before any state moves.

### 2. One trailing `glGetError()` is the whole error model — stale errors convict, real errors leak

Success is `glGetError() == GL_NO_ERROR` once at the end (`:1177`, `:1214`).
Three consequences. (a) An error the *caller* left pending before the run (the
hook runs inside a game's context) is reported as this chain's
`SGR_RUN_GL_ERROR`, with the frame actually drawn — the caller-side version of
this was raised for shade_pass (finding 15 there); the runner neither drains
on entry nor distinguishes. (b) Only one error is consumed: a run that
generated two leaves one pending to convict the next run or the game's own
next check. (c) Errors generated on paths the runner treats as success are
never drained where they happen, so they surface as (a)/(b) later: the
format-fallback in `sgr_alloc_tex_` (`:689-716`) — `glTexImage2D` failing with
`GL_OUT_OF_MEMORY` and an incomplete framebuffer is the *expected* trigger for
the RGBA8 fallback, and that error stays pending, so the first frame that
successfully falls back still returns `SGR_RUN_GL_ERROR`; LUT upload in create
(`:651-664`) checks nothing at all (`glTexImage2D` with a zero/huge LUT size,
`glGenerateMipmap` on an incomplete texture), then `glFinish()` and
`GS_STATUS_OK`, leaving the error to convict the first run. Early returns
(`:1118` budget is clean; `:1139`, `:1188`, `:1197` are not) also leave
whatever program/FBO/texture state was bound, while the success path at least
unbinds the program.

### 3. Sampler/value arrays are reflected as scalars; elements past the first silently read defaults

`sgr_reflect_` strips a trailing `[0]` from the active-uniform name
(`:470`) and records one slot with no array size (`size` from
`glGetActiveUniform` is read and discarded). For a sampler array
(`uniform sampler2D PassOutput[4]`-shaped, or a slang array of LUT/history
samplers) only element 0 gets a texture unit (`:531-534`); elements 1.. keep
the default unit 0, so they sample whatever is bound there — in practice the
first sampler's texture — with no error anywhere. For value arrays the single
`glUniform*` call sets element 0 only. Format 2's bind table has one line per
name, so a shaderc-emitted array either collapses like this or, if the bind
name carries the `[0]`, never matches the stripped name and the chain is
refused as "unbound uniform" — the two failure modes are silent-wrong and
spurious-refusal, and which one a preset hits depends on shaderc's naming.
Nothing in create rejects `size > 1`.

### 4. Format 1 allows a pass to sample its own (or a later pass's) output — a GL feedback loop, undefined by spec

`sgr_classify_f1_` accepts `PassOutput<k>`/alias for any `k < pass_count`
(`:408`, `:418`), including `k == p` and `k > p`. `sgr_input_tex_` then binds
`targets[k].tex[cur]` (`:776-784`): for `k == p` that is the very texture
attached to the framebuffer being drawn into — a feedback loop, undefined
results (black on some drivers, stale texels on others, validation errors on
desktop-class stacks); for `k > p` it is last frame's buffer at last frame's
size, or texture 0 before the first frame. Format 2 is protected by its
parser's causality (the comment at `:778` says so); format 1 is the built-ins
plus any `.glsl` bundle, and the runner — the shared layer both builds trust —
does no causality check of its own. `PassFeedback<k>` for `k > p` has the same
stale/zero read, though at least not a loop. The size uniforms compound it:
`PassOutputSize<k>` reports this frame's planned size (`:974`) for a texture
that may still be last frame's allocation.

## Medium

- **The runner rewrites the caller's texture parameters and never restores
  them.** `sgr_sample_` sets min/mag filter and both wraps on every bound
  input (`:836-839`), including the game's own texture when Original is
  direct (`ours=0` only suppresses mipmaps), and `sgr_copy_` does the same to
  the source (`:1062-1065`). A game texture that was `GL_REPEAT`/
  mipmap-filtered comes back `GL_CLAMP_TO_EDGE`/linear after one shaded
  frame; the header's contract ("the caller saves and restores what its
  context needs") covers context state, but texture-object parameters are not
  context state a caller would think to save per-texture, and shade_pass's
  S2 save/restore was already found incomplete for wide chains. Same class:
  enabled vertex-attrib arrays the caller left on stay on during the runner's
  draws (only its own two are disabled, `:986-987`, `:1037-1038`); with
  `GL_ARRAY_BUFFER` forced to 0 (`:1128`) an enabled array whose pointer was
  a buffer offset becomes a client-memory read at that offset, and an enabled
  `COLOR` array silently overrides the constant white (`:984`, `:1035` —
  `glVertexAttrib4f` is ignored while the array is enabled), breaking the
  `.glslp` COLOR rule the header promises.
- **Budget accounting (`c->last_bytes`, `:1117`) excludes LUT textures and
  mipmaps.** `scp_chain_bytes` counts pass targets, history and the original
  copy; the up-to-64 LUTs uploaded at create and the +⅓ mipmap chains
  `sgr_sample_` generates on every mipmap-input target are outside the
  measure the budget refuses on, so a chain can pass a 32 MB budget while
  holding far more (the unbounded aggregate LUT size itself was raised in the
  ShadeBundle review; this is the runner's measure not counting what it
  allocated). It also counts the last pass's target even when
  `direct_final` means it is never allocated — refusing some chains that
  would fit.
- **History reads before the ring fills bind texture 0 and report size 0.**
  A history slot not yet written has `tex[0] == 0`, `w == h == 0`
  (`:792-798`): the sampler reads an incomplete texture — `(0,0,0,1)`, not
  the transparent black the cleared-target rule (4.5.2, `:727`) promises —
  and format 2's `OriginalHistorySize` reports `0×0` (`:1010-1013`) while
  format 1 reports the Original size for the same slot (`:975`). First
  frames of any history preset are exactly when this is visible.
- **The final copy cannot sample an integer-format last pass.** `kCopySource`
  declares `uniform sampler2D` (`:213`); if the last pass renders an integer
  format and is not `direct_final` (fragcoord-last, feedback-read, or a
  non-viewport scale), `sgr_copy_` binds that texture to a float sampler —
  incomplete texture, black output, no error the runner checks. The planner
  happily produces integer last passes; nothing in create or run refuses the
  combination. (sRGB last passes have the milder version: the copy's sample
  linearises, and whether the final target re-encodes is the caller's
  framebuffer, unexamined here.)
- **Allocation failure is retried from scratch every frame.** When
  `sgr_target_make_` fails it frees the target (`:734-737`), so the next
  frame re-attempts the same multi-megabyte `glTexImage2D` (and, for a
  two-buffer target whose second buffer fails, frees and re-makes the first
  too) at frame rate, forever, each time also re-running the original copy
  and history push first (finding 1). No latch, no size step-down; the only
  escape is the caller demoting the whole chain on `SGR_RUN_GL_ERROR` —
  which finding 2 shows also fires spuriously.
- **`sgr_target_make_` reuse ignores format** (`:724`): same `w/h/two` reuses
  whatever format the texture actually got. Today a pass's planned format is
  fixed for the chain's life, so this only enshrines the RGBA8 fallback —
  but it also means the fallback note is appended once and the chain never
  retries the real format after a transient OOM, and any future caller that
  varies format per frame (the original/history targets are always RGBA8)
  silently renders into the wrong format while `t->format` claims otherwise
  to `scp_input_linear`.
- **Mipmaps are regenerated on every bind, every frame** (`:831-834`): a
  target consumed by three mipmap-input passes is `glGenerateMipmap`'d three
  times per frame, and history textures — unchanged between frames — are
  regenerated each frame they are read. On the target hardware this is a
  full extra downsample chain per consumer per frame for zero benefit after
  the first.
- **Frame geometry is trusted past the checks present.** Only positivity is
  checked (`:1107`). `canvas_dst` NaN/inf/huge values cast to `int`
  (`:1143-1144`) — UB for out-of-range float→int — and a negative `x0/y0`
  goes straight to `glScissor`. Original/viewport sizes above
  `caps.max_texture_size` are not refused up front (pass sizes are capped by
  the planner; the original copy and history targets are not), so they fail
  as per-frame allocation retries (above) instead of a clean refusal.
  `pass_count == 0` in a hand-built manifest makes `last == -1` and reads
  `m->passes[-1]` (`:1095`, `:1183`); only the parser stands in the way.
- **Bind-table indices are half-validated, inconsistently.** LUT/param
  indices are checked (`:501-504`); pass-output/feedback/history indices are
  not. At run time an out-of-range pass index binds Original
  (`:778`, `:786`) but its size uniform reports pass 0's size (`:1015-1018`)
  — texture and size describing different pictures — and an out-of-range
  history index binds Original with size `0×0`. Duplicate bind lines for one
  uniform resolve first-wins silently (`:485-490`).

## Medium-low / low

- `sgr_caps_query` parses the version with `sscanf("OpenGL ES %d.%d")`
  (`:49`): a desktop-GL context (the hook in a desktop game) reports e.g.
  "4.6 ..." and is classified ES 2.0, so ES 3.00 variants are refused and
  border clamp/wrap degrade — fail-safe, but the caps struct then misstates
  the context to every planner rule. `srgb_targets` is asserted for any
  ES 3 (`:55`) without the renderability check the alloc fallback then has
  to cover.
- Debug stage dump (`:257-266`) `fopen(path, "w")` on a predictable
  `pass<N>.frag.glsl` under a caller-supplied dir follows symlinks — same
  class as shade_pass finding (predictable debug-dump path), cited as an
  extension, not re-raised. Dump failure is silent, and the dump happens
  before compile, so a refused stage still leaves files that look current.
- `sgr_reflect_` name buffer is `SB_NAME_MAX + 8` and truncation is not
  detected (`len` ignored, `:469-472`): a driver-reported name longer than
  that is looked up truncated (`glGetUniformLocation` → -1, sets become
  no-ops) in format 1, or refused as unbound in format 2.
- `sgr_set_scalar_` casts double→`GLint`/`GLuint` unchecked (`:856-857`):
  a param value of 1e30 bound to an int uniform is UB; negative to uint is
  clamped, the only guarded direction. `FrameCount` as float (`:955`) loses
  integer precision past 2^24 frames (~3.2 days at 60 fps) — inherent to the
  format-1 uniform, worth a note in the header.
- `sgr_chain_load(NULL)` dereferences (`:574`) while its sibling accessors
  null-check; `sgr_chain_reset` frees targets but does not clear
  `last_bytes`, so `sgr_chain_bytes` after a reset reports the pre-reset
  sizing.
- `sgr_clear_` decides signed-vs-unsigned integer clear by
  `strstr(sb_format_name(f), "ui")` (`:677`) — correct for today's table,
  one format rename away from clearing an unsigned target with the signed
  call (undefined values, no error).
- Create compiles every pass and `glFinish()`es (`:666`) on the caller's
  context with no binary cache; on the compile thread that is the design,
  but a chain created on the frame thread (Nano home) stalls for the full
  driver compile of up to 64 passes. `sgr_chain_destroy` on a chain whose
  context died is the caller's problem (`forget` exists); nothing records
  which context created the programs, so destroy-in-wrong-context deletes
  another context's objects by name reuse — the shade_pass handle-reuse
  finding's runner-side half.

## Refactors, in leverage order

1. Make run transactional about state: validate everything pure (geometry,
   invertibility, budget) before timing/history/flips move; flip feedback
   and push history only once the frame's draws are known-good, or record
   enough to roll back. State the retry contract in the header.
2. Drain `glGetError` on entry to create/run, check it after LUT upload and
   after the alloc fallback, and consume all pending errors before
   returning a result — so the result describes this call.
3. Reject array uniforms (`size > 1`) at reflect time with a named error
   until the bind table can express them; check format-1 pass causality
   (`k < p` for PassOutput/alias, `k <= p` for feedback) in classify or
   reflect.
4. Save/restore texture parameters on the caller's texture (or copy-to-own
   whenever sampling parameters would differ), and disable all attrib
   arrays the runner does not use, or document that the caller must.
5. Count LUTs and mipmap chains in `last_bytes`; skip the last target when
   direct-final. Latch allocation failure per target size instead of
   retrying per frame. Generate mipmaps once per texture per frame (a
   generation stamp on `sgr_target_`).

## Checked and cleared

Extension-name matching is word-boundary correct (`:31-40`); version parse
fails safe to ES 2. Caps→format table (`sgr_glfmt`) matches the planner's
families, integer formats never get linear filtering or mipmaps
(`scp_input_linear`/`scp_input_mipmap` consulted, not re-derived). Slot
allocation is bounded by the driver's active-uniform count; sampler units
are assigned sequentially within what linked, so unit overflow needs the
array case of finding 3, not a wide chain. Feedback flip-before-draw with
`advance` gating, replay (`advance=0`) not flipping or pushing history, and
history-before-passes ordering are correct as designed. The copy program's
uniform/attrib locations are read back, not assumed. `sgr_chain_forget`
frees exactly the host memory. Target clear-on-alloc gives defined
first-frame feedback. Preamble/`#line` handling and the bare format-2
preamble match the documented bundle formats. Deduped against shade_pass
(ensure_context latch, S2 handle reuse, stale-error latch caller-side,
save/restore incompleteness, debug-dump symlink), ShadeBundle (aggregate LUT
budget, check-gl never compiled/run) and the main adversarial review — cited
where they touch, not re-raised.

## Gaps

Static review only: no build, no llvmpipe/device run (the suite that would do
it has itself never compiled, above), no crafted bundle/preset PoC for the
array-uniform, feedback-loop or integer-copy cases — those are by code
reading against the GLES spec. Caller behaviour (shade_pass S1/S2, Nano home)
traced only where the header contract is the question. Dedupe by prior report
text.
