# Adversarial review: `linux/src/libthimsy-shade/src/gl/grid_gl.c`

Reviewed at queue base `373eaef6` (892 lines). Byte-identical at current
linux-next tip `b7f38abd` and on PR #164 (`af0ddc04`), so every finding
stands at tip and survives #164. Review only; no fixes.

Evidence: full read of the file, `shade_grid.h`, the shared detector's
`pg_compute_profiles` / `pg_native_taps` / `pg_axis_taps` / `pg_pack_taps`
in `nano/shade/PixelGrid.c`, the sole production caller
(`shade_pass.c` `grid_draw_locked` plus its S2 `gl_save`/`gl_neutral`/
`gl_restore`), and `grid_gl_test.c`'s coverage shape. Host compile of the
base file against a generated GLES3 stub header is clean under
`-std=c11 -Wall -Wextra -Wconversion`. No GLES/EGL/llvmpipe on this VM, so
no pass was executed; `make check-gl` (the llvmpipe suite that would run
them) is excluded from `tests/run.sh`/CI — already raised in the
ShadeBundle/ShadeGlRunner reviews, cited not re-raised.

Deduped against: PixelGrid.c (hot/HDR readback shifting thresholds, F16
precision, exact-fit vs tap-table choice), pixel_grid_parity (production
Pass A input path untested, tap tables compared run-by-run on CPU),
ShadeGlRunner (one trailing `glGetError` error model, texture-parameter
rewrites, enabled attrib arrays, check-gl out of CI), shade_pass
(caller-side error conviction). Sibling instances in this file are named
as such, not re-argued.

## Architecture verdict

The split is right: detection, planning and tap computation are shared
core (`PixelGrid.c`, `grid.c`); this file is only the Linux GPU
realisation — Pass A profiles + fence/PBO readback, Pass B reconstruction
(two-tap shader or tap tables), Pass C resample/place, GLES 2 reduced to
Pass C alone. Lazy build of the detection passes (CU-GRID-8), three
readbacks in flight, tap tables remade only on axis change, and tuning
injected into Pass A's shader from `pg_tuning_default` are all as
designed. The weaknesses are at the GL boundary: allocation/upload
failure is recorded as success and cached, success is reported for draws
that may not have happened, and the state contract in the header comment
("every pass sets the state it needs") is only half kept by this file —
the other half silently lives in the S2 caller.

## Medium-high

### 1. Allocation and upload failures are recorded as success, then cached

`make_target` (`:588-610`) never checks `glGetError`. If
`glTexImage2D` fails (OOM at a size change — recon/output targets track
the picture, so this is the resize-under-memory-pressure case), GL leaves
the texture's previous image in place; the framebuffer is still complete
at the *old* size, so `*cur_w/*cur_h` are updated to the requested size
and every later same-size call early-returns at `:592` without retrying.
The grid then draws with a viewport larger than the texture (clipped
native image / preset output), samples it with size uniforms for the
requested size, and reports success — permanently, until the size
changes again. First allocation with no previous image is caught by the
completeness check; it is specifically the resize path that lies.

`tap_table_of` (`:745-772`) has the same shape with a longer shadow: the
`glTexImage2D` upload (`:763`) is unchecked, then `t->axis`, `t->count`
and `t->valid = 1` are recorded unconditionally. A failed upload leaves
either an incomplete texture (Pass B samples black) or the previous
axis's table paired with the new axis's count — and because the cache
key now matches, it is never remade until the lock changes. A transient
OOM at a lock change becomes a wrong/black reconstruction for the whole
lock, with `ts_grid_reconstruct` returning the texture and detection
staying on; the caller's texel-baseline fallback (CU-GRID-3) never
triggers because nothing reports failure. `ts_grid_reconstruct` and
`ts_grid_output` (`:774-827`) check no GL error at all, so a failed
Pass B draw (incomplete source, invalid texture name) also returns the
recon texture — same size as last frame, so `make_target` kept its
contents — and Pass C samples the previous frame's native image and
returns success.

### 2. Pass A's shader defines are formatted with the process locale

`ensure_built` (`:470-472`) builds `#define TS_DZ2 %.9f` with
`snprintf`. Under a comma-decimal `LC_NUMERIC` — reachable on path S2,
where this runs in the game's process and a game/engine
`setlocale(LC_ALL, "")` is enough — the define becomes
`TS_DZ2 0,009803922`, the Pass A fragment shader no longer compiles
(`max(x - 0, 009803922, 0.0)`), and because build failure is latched
(`built = -1`, `detect = 0`), detection is off for the life of the
context with a shader-log reason that points at the driver. Same class
as the GlobalShaderModel locale writer, in the file that injects floats
into GLSL; there is no comma-locale test (the core_test locale case
never executes in CI either — cited from that review). Formatting the
two constants as fixed strings, or via a locale-proof float writer,
removes the whole class; the values are tuning constants, not data.

### 3. "Every pass sets the state it needs" is not true of this file

`draw_state` (`:554-567`) disables blend/depth/stencil/scissor/cull/
dither and sets viewport, colour mask, VAO 0 and the program. It does
not disable `GL_RASTERIZER_DISCARD` or the sample-coverage switches,
does not unbind sampler objects on units 0-2 (a bound sampler overrides
`bind_texture`'s filter/wrap, and a mipmapped sampler min filter makes
the source incomplete for `texelFetch` and black for `texture()`), and
`draw_triangle` (`:569-575`) enables only attrib 0, leaving any other
enabled arrays in the default VAO live during the draw. On path S2 the
caller happens to neutralise discard/coverage/unpack/pack and unbind
samplers (`shade_pass.c` `gl_neutral`), and saves only attribs 0-1; on
S1 the frame context is shared with the runner and menu code. None of
that is stated in `shade_grid.h`'s contract, so the next caller — or a
runner change that binds a sampler — gets silently black or stale
frames with success returns (finding 1's error model hides it). The
runner review raised the attrib/texture-parameter half for
ShadeGlRunner.c; this is the sibling instance, plus sampler objects,
which the runner does not use.

### 4. Readback failure handling is permanent where it should be transient, silent where it should latch

`ts_grid_profile` (`:677-684`) treats *any* GL error from the draw/
readback sequence as "the driver refused Pass A's readback" and turns
detection off for the context. That includes transient causes the file
itself provokes: `glBufferData` OOM (`:668`), an incomplete source
texture, or an error the 16-deep `drain_errors` cap (`:618-623`) left
pending from the caller. One bad frame ends detection until the context
is recreated, and the log reason misattributes it. The mirror case is
silent: `glFenceSync` failure (`:685-686`) returns 0 with detection
still on and no reason recorded, so a driver that always fails fences
makes every frame pay Pass A's draw + readback and queue nothing,
forever, with `ts_grid_detects` still 1 and nothing logged. And a fence
that never signals (GPU hang, context loss short of recreation) fills
all three slots and profiles stop with locks frozen at their last state
— no timeout, no error, no detection-off transition for the caller to
log. `ts_grid_collect` (`:695-735`) compounds the queue behaviour: only
the oldest slot is examined, and a dropped readback (wait failed, map
failed, unpack refused) returns 0, which ends the caller's
`while (ts_grid_collect(...))` drain for that frame; production profiles
always carry line storage so unpack refusal is not reachable today, but
map/wait failures each cost a frame of backlog behind them.

## Medium

- **Pass C can sample an incomplete source and call it success.**
  `bind_texture` forces `GL_LINEAR` (`:578-586`); a float source
  (RGBA16F without half-float-linear, RGBA32F without
  `OES_texture_float_linear` — `caps->float_linear` exists in
  `shade_gl.h` but `ts_grid_create` does not store it), an integer
  texture, or a texture with a non-zero base level / compare mode set is
  incomplete under that filter and samples black with no GL error, so
  `ts_grid_resample`/`ts_grid_place` return 1. The API takes a bare
  texture name with no format, so the grid cannot check; the contract
  does not state the requirement either. S2's copy is always a
  filterable format; S1's imported game buffer is the exposed path.
- **Error draining is capped and one-deep where it matters.**
  `drain_errors` stops after 16; `ts_grid_resample`/`ts_grid_place`
  check exactly one `glGetError` at the end (`:863`, `:891`), so a draw
  generating two errors leaves one pending to convict the caller's next
  check (the runner's finding 2, sibling instance — this file at least
  drains on entry to profile/resample/place, but not in
  reconstruct/output/collect/create, and `link_program_with` leaves
  errors pending when `glCreateProgram` returns 0, which it never
  checks, `:378-404`).
- **Texture parameters and bindings are rewritten and left.**
  `bind_texture` sets filter/wrap on the caller's source texture every
  pass and nothing restores them (sibling of the runner finding; S2's
  copy and S1's EGLImage import make it mostly harmless today, but the
  EGLImage comment at `:576-577` is the only place the requirement is
  recorded). Bindings left behind differ per entry point: profile
  leaves its program and the source on unit 0, reconstruct leaves its
  program and tap tables on units 1-2, resample/place unbind the
  program but leave the target FBO bound. The S2 save/restore covers
  bindings; the S1 contract is implicit.
- **Shader/CPU logic is duplicated with partially hardcoded constants.**
  Pass B's `taps()` re-implements `pg_native_taps` in float (the 0.02
  and 1e-4 thresholds at `:172-183` vs double in `PixelGrid.c:2896`;
  at coordinates near 4096 the float ulp exceeds the 1e-4 epsilon, so
  edge decisions can differ from the CPU/Android reference the parity
  suite holds), the tap-table shader hardcodes 6 taps and 2 rows
  (`:199-237`) against `PG_MAX_TAPS`/`PG_TAP_ROWS`, Pass A hardcodes
  the 4 profile rows against `PG_PASS_A_ROWS`'s formula, and
  `kResample`/`kResample100` are two hand-kept copies of one shader
  (`:241-315`). Tuning is injected; these are not, so a header change
  silently desynchronises the GPU passes. `grid_gl_test` would catch
  some of it, but it does not run in CI (cited above).
- **API contracts are implicit where a null/wrong argument crashes or
  silently blacks.** `ts_grid_create` dereferences `caps` unchecked;
  `ts_grid_reconstruct`/`resample`/`place` read `plan` before the
  `g == NULL` check (`:775-780`, `:831-834`, `:867-871`);
  `ts_grid_collect` writes `*tag` unchecked; `ts_grid_output` writes
  `*tex` unchecked; texture name 0 is accepted everywhere and profiles/
  reconstructs/resamples black as success. Thread affinity (frame
  thread only, never the worker) and context affinity are in comments
  and caller behaviour, not the header. Production callers satisfy all
  of this today; the header is the only contract the next caller gets.
- **Per-frame driver churn on the hot path.** Every pass re-issues four
  `glTexParameteri` per bound texture, six `glDisable`s, and up to two
  `drain_errors` sweeps (profile + resample) of `glGetError` — a call
  that synchronises on some Mali drivers — per frame, in the game's
  swap path on S2. The expensive things are correctly cached (programs,
  targets, tap tables, PBO orphaning); the state setting is not
  diffed against anything.
- **GLES 2 mediump coordinates.** `kResample100` falls back to
  `mediump` where fragment highp is absent (`:278-285`); display/texel
  coordinates up to the buffer size then quantise (fp16 integer
  precision ends at 2048), so dst/span edge decisions and the sharp
  coordinate step visibly on larger buffers. `caps->highp_fragment`
  exists but is not consulted; nothing records that the plain crop is
  approximate on such a GPU.

## Cleared

- Pass A shader semantics match `pg_compute_profiles`: same sample-line
  placement, dead zones, spread/max rows, raw-line rows only when
  `want_lines`, viewport limited to the rows read; profile target is
  allocated once at full height so toggling lines never reallocates.
- Pass B mode handling: mode 0 size equals `hi - lo` by construction
  (`pg_recon_axis_of`), so the shader's unclamped `lo + k` matches the
  CPU table's clamp; `same_axis` compares every `pg_recon_axis` field;
  `pg_axis_taps` returns `r->size`, so the tap texture width matches
  the shader's indexing; packed `first` decode (`64 * hi + lo`) is
  exact in half precision for the reachable range; weights past the
  count are packed as 0, so the shader's six-weight sum is the stored
  sum.
- Readback sizing/alignment: row bytes are a multiple of the pack
  alignment in both half and float modes; pack state is set explicitly;
  the implementation read format/type is queried with the profile FBO
  bound; slots carry their own rows/tag/seq and collect is oldest-first
  with a zero-timeout wait (never blocks the swap path).
- Lazy build and failure shape: Pass C alone at create, detection
  passes together at first use, none kept on failure, detection off
  with a recorded reason, crops still draw (CU-GRID-3/8 as designed);
  GLES 2 builds only the ES 1.00 resample and detects nothing.
- Lifetime: destroy deletes every GL object the struct owns (programs,
  targets, tap textures, PBOs, fences) and forget frees the CPU
  allocations; the two are not interchangeable and the header says so.
- Bounds: profile length capped by `PG_MAX_LEN` and
  `max_texture_size`; reconstruct/output sizes capped by
  `max_texture_size`; shader loops are compile-time bounded
  (`TS_LINES`, 6x6 taps); no unbounded allocation from game-controlled
  sizes beyond the plan's own caps.

## Refactors, in leverage order

1. Make allocation/upload failure a reported, retryable failure:
   check `glGetError` (or query the texture's actual size) in
   `make_target` and `tap_table_of` before recording `cur_w/cur_h` /
   `valid`; on failure leave the cache key unmatched so the next frame
   retries, and have reconstruct/output return 0 so the caller's
   existing fallbacks engage. One helper for "upload and verify"
   covers all three sites.
2. Format Pass A's defines locale-proofly (fixed literals or the
   shared float-text writer), and add the comma-locale case to
   `grid_gl_test` so it cannot regress silently.
3. State the GL-state contract in `shade_grid.h` and keep it in this
   file: disable discard/coverage and unbind samplers in `draw_state`
   (cheap, idempotent), or document that the caller must neutralise
   them and assert nothing. Either is fine; the current split is the
   bug.
4. Give readback failure a policy: transient errors (OOM, incomplete
   source) skip the frame without latching detection off; fence
   creation failure and a fence older than N frames latch it off with
   a reason. Collect should skip a dropped slot and continue to the
   next completed one in the same call.
5. Inject the remaining shared constants (`PG_MAX_TAPS`,
   `PG_TAP_ROWS`, profile row count) into the shaders the way tuning
   already is, and generate the ES 1.00 resample from the ES 3.00 body
   with a prelude instead of maintaining two copies.

## Gaps

No GL execution: no EGL/GLES/llvmpipe on this VM and `check-gl` is out
of CI, so shader compile/link, readback types, and driver behaviours
(incomplete-texture sampling, TexImage-failure image retention,
glGetError cost) are from the GLES 3.0 spec and code reading, not a
device run. Android SkSL originals were compared through the shared
CPU reference, not the patch text. Colour-space behaviour (sRGB source
linearised into RGBA8 recon) was not assessed against Android's.
