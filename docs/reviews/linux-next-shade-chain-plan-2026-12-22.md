# Adversarial review: `nano/shade/ShadeChainPlan.h`

Queue base `373eaef6` (567 lines). Byte-identical at current
`linux-next` tip `3f3bc53d`, so all findings stand at tip. Review
only; no fixes.

Evidence: full read of the file at base, the `ShadeBundle.h` /
`GlobalShaderModel.h` types it plans over, spec sections 4.5.3, 4.7,
5.4, 5.6, 7.2 and 7.6 of `docs/linux/slang-global-shaders.md`, both
callers (`nano/shade/gl/ShadeGlRunner.c`,
`linux/src/libthimsy-plane/src/shell/shade_pass.c`), the caps
conversion in `linux/src/libthimsy-shade/src/gl/runner.c`, and the
planner's tests (`test_chain_plan` in
`linux/src/libthimsy-shade/tests/core_test.c`). Behaviour claims
probe-verified from a base extract under ASan/UBSan; the header also
syntax-checks as C++17.

Deduped against PR #160: the ShadeGlRunner review's budget finding
(`scp_chain_bytes` excludes LUT textures and mipmap chains, counts a
direct-final last pass), its `srgb_targets`-asserted-on-ES3 and
hand-built-manifest findings, the shade_pass review's plane-rectangle
truncation/overflow and fractional-SRC findings, and the ShadeBundle
review's aggregate-LUT-budget and private-API findings are cited
where this file feeds them, not re-raised. What follows is the
planner's own rules.

Verdict: the shape is right — one pure, header-only planner (no GL,
no I/O, no heap, no globals) deciding variant, format fallbacks,
filter/wrap, sizes, budget, history, timing and plane geometry for
both builds, so the runners only make GL calls. The weaknesses are
identity conflations inside those rules: a pass's target format
deciding how it samples its inputs, one caps bit standing for three
formats with different extension rules, and several inputs the
planner coerces or truncates silently instead of refusing or noting.

## Medium-high

1. **`filter_linear` is forced off by the pass's own target format,
   but the flag describes sampling its inputs.** `scp_plan_load`
   (`:246-247`) resolves `filter_linear` from the manifest, then
   clears it when the pass's *target* is an integer format. Per
   4.5.3, `filter_linearN` "sets how pass N samples its inputs"; an
   integer-output pass sampling Original or a previous float pass
   should still sample linearly, and the integer-input case is
   already handled per input by `scp_input_linear` (`:178-180`).
   Probe-verified: a linear pass with an `r8ui` target plans
   `filter_linear=0` and `scp_input_linear(..., SB_FMT_RGBA8)`
   returns nearest. The runner applies the planned flag to every
   input (`sgr_sample_`), so such passes render nearest where
   RetroArch renders linear. `core_test.c` codifies the conflation
   ("integer targets are never linear"), so fixing the planner
   turns that check red. Delete the target-based clearing; the
   per-input rule already covers integer inputs, feedback and
   history reads.

2. **The half-float family overclaims `R16F`/`RG16F`.**
   `scp_caps.half_float_targets` is documented (`:47`) as "RGBA16F,
   R16F and RG16F render: EXT_color_buffer_half_float or _float",
   and `scp_format_renderable` (`:158`) accepts all three on that
   one bit. `EXT_color_buffer_half_float` makes only `RGBA16F`
   colour-renderable; `R16F`/`RG16F` need `EXT_color_buffer_float`.
   The Linux caps header states the narrower truth
   (`shade_gl.h:80`: "RGBA16F is renderable"), but the runner sets
   the bit from either extension (`ShadeGlRunner.c:53-54`), so on a
   half-float-only GPU the planner promises `r16f`/`rg16f` targets
   the driver then refuses. The runner's alloc fallback recovers to
   RGBA8 with a late note, but everything planned from the format
   is then wrong: `scp_chain_bytes` counts `r16f` at 2 bytes/pixel
   against the 4 actually allocated (budget undercount), and
   filter/mipmap decisions were made for a format that never
   existed. Spec 4.5.3's table repeats the error ("R16F, RG16F: as
   RGBA16F"). Split the caps bit (or the family): `RGBA16F` on
   half-or-float, `R16F`/`RG16F` on float only.

## Medium

3. **On GLES 2 the planned wrap and mipmap silently diverge from
   what runs, with no note.** A format-2 pass with an ES 1.00
   variant, `wrap=repeat` (or mirror) and `mipmap=1` plans
   `wrap=SB_WRAP_REPEAT`, `mipmap=0`, `notes=""` (probe-verified).
   The runner then forces `GL_CLAMP_TO_EDGE` for every wrap on ES 2
   (`sgr_gl_wrap_`, NPOT reasoning) — including power-of-two
   targets where repeat is legal — and the mipmap request is
   dropped by the planner's ES-3 gate (`:254`) although
   `glGenerateMipmap` exists on ES 2 for the RGBA8 targets that
   survive the fallbacks. 4.5.3's contract is that each capability
   fallback "adds a note to the status reason, the same text on
   both builds"; border→edge is noted, repeat/mirror→edge and
   mipmap→none are not, so the status claims a plan the picture
   does not follow. Either plan the ES 2 wrap/mipmap the runner
   will really use (with notes), or make the runner honour the
   plan where the context allows it.

4. **Fallback notes silently stop after the first few passes.**
   `notes` is 256 bytes (`:122`) and `scp_note_` (`:189-193`) drops
   a note whole when it no longer fits, keeping the first ones with
   no ellipsis or count. Probe-verified: 64 passes each falling
   back on format and border produce 220 characters covering
   passes 0–2; passes 3–63's fallbacks are unmentioned. The status
   reason therefore reads as a complete list while naming a tenth
   of the degradations, and the runner's later alloc-fallback notes
   append into the same full buffer and vanish the same way.
   Dedupe repeated notes ("passes 0–63: …"), summarise by kind with
   a count, or at minimum mark truncation.

5. **Variant and format are never cross-checked: an ES 1.00 variant
   with an integer target plans OK on ES 3.** Probe-verified:
   `variants=es100`, `format=r8ui`, ES 3.0 caps →
   `scp_plan_load` returns 1 with `version=100` and the integer
   format kept. An ES 1.00 fragment shader has no integer output,
   so the draw into the integer attachment is undefined; shaderc's
   reflection rules such a pass out of ES 1.00 (4.5.1), but the
   planner is the capability gate for whatever bundle it is handed
   and it checks variant-fit and format-renderable independently,
   never together. `core_test.c`'s integer manifest is exactly
   this shape and asserts the ES 3 plan succeeds. The same gap
   lets an ES 1.00 variant keep `mipmap` and border wrap decisions
   made for an ES 3 context (harmless texture state, but the plan
   no longer describes one coherent context). Refuse
   `version == 100` with an integer format as `compile_fail`, the
   status the ES 2 case already gets.

6. **Unvalidated identity inputs are coerced instead of refused.**
   The parser stands in front of most of these today; the planner
   is nevertheless the shared gate both builds and the Android
   adapter call, and it is inconsistent about defending itself
   (`scp_history_init` clamps, `scp_axis_size_` clamps, the rest
   trust). Probe-verified: a manifest with `format=3` is planned as
   format 2 instead of `unsupported` (the status 4.11 reserves for
   "an unknown bundle format"); format 1 with `needs=999` on ES 3.2
   plans OK at version 300; `pass_count=0` or negative plans OK
   (the runner then reads `passes[-1]`, filed there); a pass whose
   variants are only `sksl`/`spirv`, or none, is refused with
   reason "needs GLES 3.1", which sends the user to the wrong
   remedy; `scp_geometry_plan(GS_TARGET_PRESET, ...)` silently
   plans surface instead of refusing an unresolved target.
   Unprobed but by construction: `pass_count > SB_MAX_PASSES`
   writes past `scp_load.passes` and past the caller's `sizes`
   array in `scp_pass_sizes`; `scp_chain_bytes` indexes
   `sb_format_rows()[f]` with an unchecked format (its sibling
   `scp_format_family` range-checks) and reads `load->passes[i]`
   for `i` up to the manifest's count with no check that the load
   was planned from this manifest — a load from a shorter chain
   silently contributes RGBA8 for the remaining passes. Validate
   format/needs/pass_count/variant-bits at `scp_plan_load`, refuse
   `GS_TARGET_PRESET` in the geometry plan, and range-check the
   format in `scp_chain_bytes`.

7. **Pass sizes are clamped per axis to `max_dim` with no signal,
   distorting aspect.** `scp_pass_sizes` (`:317-320`) clamps width
   and height independently; probe-verified an 8000×100 absolute
   pass at `max_dim=4096` becomes 4096×100, and the next
   source-scaled pass inherits the squashed size, so the chain
   renders a differently-shaped picture while `OutputSize`
   reports the clamped size as if asked for. The budget is
   computed on the clamped sizes, so an over-large chain passes
   the budget by being silently reshaped rather than refused
   (`passes:<n>`, 7.6). The same function turns a NaN factor into
   1 and an infinite factor into 10,000,000 (probe-verified), and
   with `max_dim=0` ("no clamp") that 10M axis reaches the
   allocator; live `@param` values are read from
   `param_values[k]` with no length to check against. Refuse (or
   at least note) a size over `max_dim` instead of clamping one
   axis, and treat non-finite factors as a refusal, not a size.

8. **Timing state goes stale on duplicate/backwards presents and
   collapses after a pause.** `scp_timing_present` (`:445-460`)
   only updates `delta_us` when `now > last`, so a duplicate
   timestamp or a backwards step leaves the previous delta in
   place — probe-verified three presents (t, t, t−0.5 s) all report
   the first 16666 µs, and the present after the backwards step
   measures from the rewound `last_ns`. A long pause is folded
   into the open FPS window: 54 frames at 60 fps, a 10 s pause and
   one frame report `fps≈5.0` for the following second
   (probe-verified), so a preset scaling motion by `OriginalFPS`
   runs at a twelfth speed after every menu/pause until the next
   window closes. `FrameTimeDelta` at least reports the pause
   honestly; the FPS window should restart when the gap dwarfs the
   frame interval, and a non-advancing present should report
   delta 0 (or be ignored whole, including `last_ns`).

9. **The geometry plan accepts rectangles it cannot commit.**
   `scp_geometry_plan` validates `src` against the buffer but
   never `dst` against the mode: probe-verified a negative
   `dst` (−100,−50) plans surface with that `commit_dst`, and a
   `dst` wholly beyond the mode plans composition with
   `canvas_dst` outside the canvas; the hook's own off-screen
   check after the call is what saves the Linux path today (its
   overflow half is filed in the shade_pass review). A mode given
   on one axis only (`1920×0`) is discarded whole and replaced by
   the dst extent (560×360 in the probe), against the comment's
   "a mode of 0 is dst's extent" read per axis. `s.x + s.w` and
   `d.x + d.w` are signed additions on game-supplied values.
   Validate dst within the mode (or document that partial
   off-screen is a supported plan and who clips it), resolve the
   mode per axis, and compare with subtraction.

## Medium-low / low

- **History ring counts pushes, not frames.** `scp_history_push`
  (`:431-435`) accepts any non-negative slot: probe-verified
  pushing the same slot twice makes `filled=2` and
  `OriginalHistory1` return the current frame's slot, and pushing
  slot 99 leaves `head=99` for the modulo arithmetic to paper
  over. The runner pushes only `scp_history_next`'s slot, but a
  frame whose history copy fails is simply not pushed, so the
  next frame's `History1` is two frames back labelled as one —
  the planner has no missed-frame advance. Validate the slot
  against `depth`/`next`, and give the ring a way to record a
  skipped frame.
- **Unknown RAM gets the larger budget.** `scp_budget_bytes(0)`
  returns 128 MB (`:362-364`): if `/proc/meminfo` cannot be read
  on a ≤1.5 GiB device, the chain is allowed four times the
  intended budget and fails by allocation instead of by refusal.
  The comment states the choice; fail-closed (32 MB) is the
  safer default for a guess. Relatedly, `scp_chain_bytes` counts
  `m->history + 1` unclamped while `scp_history_init` clamps to
  `SB_MAX_HISTORY`, so the two halves of the planner disagree
  about the ring they are budgeting (parser-capped today).
- **Affine inversion accepts infinities and refuses small valid
  scales.** The absolute `1e-12` determinant threshold
  (`:89`) rejects a uniform 1e-7 scale (probe-verified) while an
  infinite scale returns success with a NaN matrix the runner
  then draws with, since it checks only the return value.
  Relative threshold plus finiteness checks on entry and result.
- **`scp_format_filterable` ignores the context version.** On
  ES 2 caps it returns linear for `rgba16f`, `srgb8`, `rgb10a2`
  and `r8` (probe-verified), formats that are not filterable —
  or not textures at all — without ES 3/extensions. Unreachable
  through today's runner (those targets fall back to RGBA8
  first), but the function is the shared rule and states it
  wrongly for the ES 2 contexts 4.7 still supports.
- **Caps naming trap across the seam, and a leaked private.**
  `ts_gl_caps.float_targets` means half-float renderable while
  `scp_caps.float_targets` means 32-bit-float renderable; the
  conversion (`runner.c:71-81`) maps by hand, and any future
  field-by-field copy by name silently swaps the two. The runner
  also calls the planner's private `scp_note_` to append its
  alloc-fallback note, so the underscore-private is load-bearing
  API. Rename one side's fields to match, and promote or replace
  `scp_note_`.
- **Planner test coverage is one manifest deep.**
  `test_chain_plan` presents one format-2 manifest at three caps
  shapes; format-1 planning, ES 3.1 variant choice, the
  "needs GLES 3.1" reason, srgb/rgb10/r8/int renderability,
  repeat/mirror wrap, note truncation, viewport/absolute/param
  sizes, the `max_dim` clamp, history wrap-around, timing
  pause/duplicate, a turned-target MVP and off-mode geometry are
  all unpresented — which is how findings 1, 3, 4 and 5 above
  stay green. The affine helpers are tested only through their
  `ts_affine` twins in `geometry.c`.

## Checked / cleared

- Variant choice is highest-that-fits (3.10 on ES 3.1+, else 3.00,
  else 1.00) and format 1's needs gates refuse ES 3.0/3.1 bundles
  on lesser contexts with the documented reasons.
- The capability fallbacks themselves match 4.5.3: non-renderable
  float/sRGB/RGB10/R8/RG8 targets fall back to RGBA8 with a note,
  integer targets on ES 2 are `compile_fail`, border without
  clamp falls back to edge with a note, unspec filter resolves to
  linear, and 32-bit-float inputs go nearest and mipmap-less
  without `OES_texture_float_linear` via the per-input rules.
- Pass sizes round to nearest with a floor of 1, chain source
  sizes pass to pass, resolve `@param` factors from live values or
  defaults, and the original scale type uses the Original size,
  not the source.
- `scp_chain_bytes` counts real bytes per pixel after fallbacks,
  twice for a read feedback, the history ring at `history + 1`
  entries and the logical Original copy when asked; budget
  thresholds are exact at 1.5 GiB. (LUT/mipmap exclusion is the
  ShadeGlRunner review's finding, cited above.)
- `frame_count_mod`, the history ring's slot arithmetic for
  in-order pushes (including replay seeing the same History1),
  the timing window's frame counting at a steady rate, the plain
  target's MVP, and the geometry plan's whole/surface/composition
  shapes for on-mode rectangles all match their comments and
  tests. Affine multiply and mat3 layout are correct.

## Refactors, in leverage order

1. Make the planner the single capability authority it claims to
   be: split the half-float caps bit, plan ES 2 wrap/mipmap as
   the runner will run them (with notes), cross-check variant
   against integer format, and validate format/needs/pass_count/
   target at entry. Each is a few lines here and removes a class
   of runner-side recovery.
2. Summarise fallback notes by kind with counts so 64 passes fit
   the 256-byte status, and promote `scp_note_` to a named API
   the runner may append through.
3. Refuse over-`max_dim` and non-finite pass sizes instead of
   clamping/reshaping, so the budget verdict describes the chain
   the preset asked for.
4. Harden the per-frame state helpers (timing gap/duplicate,
   history slot validation and missed-frame advance) and add the
   unpresented shapes to `test_chain_plan` — format 1, ES 3.1,
   ES 2 wrap/mipmap, note truncation, clamp, pause — so the
   rules above are pinned where they live.

## Gaps

Static review plus probe; no GL context, device or Android
RenderEngine run, so extension semantics (finding 2) are from the
extension definitions and the tree's own narrower caps comment,
not observed on a half-float-only GPU, and the integer-output
behaviour in finding 5 is from the ES 1.00 language rules, not a
driver. `core_test.c` was read, not run; the probe exercised the
planner directly. Whether any shipped preset actually combines an
integer target with linear filtering, or `r16f`/`rg16f` targets
on a half-float-only device, was not checked against the corpus.
Extract under `~/workspace/projects/shadechainplan-review/` cleaned
up after posting.
