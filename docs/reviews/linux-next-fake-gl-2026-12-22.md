# Adversarial review: `linux/src/libthimsy-plane/tests/fake/fake_gl.c`

Date: 2026-12-24. Queue base: `373eaef6` (448 lines). Current
`origin/linux-next` tip when checked: `e3bf46149`; there the file is 461
lines — `glViewport` now records into a mutex-guarded `s_view`, `glDrawArrays`
copies it to `s_draw_view`, and `fk_gl_draw_view()` exposes the last draw's
viewport. Everything else below stands at tip, including `glGetIntegerv(
GL_VIEWPORT)` still answering 640x480 (finding 3). Review only; no fixes.

Evidence: read the file, `tests/fake/fake.h`, the `Makefile` check-shell
wiring, and the GL consumers (`shell/menu_quad.c`, `shell/shade_pass.c`,
`libthimsy-shade/src/gl/grid_gl.c`, `libthimsy-shade/src/gl/runner.c`,
`nano/shade/gl/ShadeGlRunner.c`). Census at base: the fake defines 93 `gl*`
entry points; the plane/shade/runner sources name 95, the two missing
(`glEGLImageTargetTexture2DOES`, `glEGLImageTargetRenderbufferStorageOES`)
being served by `fake_egl.c`'s `eglGetProcAddress`. Probe-verified by
compiling the base file against a stub `GLES3/gl3.h` (this VM has no GLES
headers) and a small driver under `~/workspace/projects/extract-fake-gl/`.

Dedupe: the `shell_test.c` review already filed that the GL/EGL/GBM fakes are
success-only, quad content and GL state restore are unobservable there,
`glDrawArrays` logs a bare `gl-draw`, the fake advertises no extensions so
grid detection is always off in those scenarios, and the viewport answer is
a constant. Those are cited, not re-raised. New material is this file's own
identity, reflection, getter-value, map/fence and readback shapes.

## Verdict

The centre is right for what it claims: every GL call the plane and shade
code make links and answers as a working driver would — nonzero names,
shaders compiled, programs linked, framebuffers complete, fences signalled,
no error — so the hook's real paths run on the host, and the two observable
seams (the `gl-draw`/`gl-read WxH` log lines and the readback fill) are
exactly what `shell_test.c` asserts on. `fk_reset` does clear the fill and
the read count through `fk_gl_read_fill(0)`, the fill byte order matches
`fake.h` (r, g, b, a), and name allocation is atomic. The weaknesses are
identity and dialect at the joins: one shared name counter with deletes as
no-ops, so object lifetime is unobservable; reflection answers that make
the runner's uniform walk dead code and every uniform location 0; getters
that answer constants, some of them values a real driver cannot return;
one aliased 1 MiB mapping and always-signalled fences; and a readback
that cannot represent black, float, or packed rows. No critical; several
medium-high.

## Medium-high

### 1. Object identity and lifetime are unobservable

`name()` (line 28) is one counter shared by programs, shaders, textures,
buffers, framebuffers, renderbuffers and syncs, and every `glDelete*`
(111-117) is a no-op. Probe: program 1, shader 2, textures 3 and 4;
deleting texture 3 and binding it again succeeds silently. Consequences
the shell tests cannot catch in the hook: use-after-delete, double delete,
binding a name of the wrong type (a buffer name bound as a texture — the
shared counter even guarantees no cross-type collision, the opposite of
real GL where texture 1 and buffer 1 coexist), attaching a deleted or
never-created shader, linking a program with no shaders, and leaking GL
objects per frame/menu open. That last one is asymmetric with the sibling
fakes: `fake.h` says the fake GBM and EGL record misuse (a buffer object
alive at device destroy, a context used after `eglTerminate`), while
"GLES calls succeed and do nothing" — so the one library loaded into
arbitrary games has leak/lifetime checking for GBM/EGL objects and none
for the GL objects it creates most. `glCreateShader` also ignores its type
(probe: `glCreateShader(0x9999)` returns a name and `GL_COMPILE_STATUS`
true), and `gen()` silently does nothing for `n < 0` or a NULL `out` with
`n > 0`, where a driver raises `GL_INVALID_VALUE` — a subject bug that
passes a negative count leaves the caller's array untouched and the test
green.

### 2. Reflection is dead code; every uniform is location 0

`glGetProgramiv` answers `GL_TRUE` for link/validate and 0 for everything
else, including `GL_ACTIVE_UNIFORMS`. `ShadeGlRunner.c`'s `sgr_reflect_`
sizes its slot table from that count and loops over it, so under the fake
the loop body — active-uniform name parsing, the `[0]` array strip, the
format-2 bind-table lookup, the uniform-block refusal via
`glGetActiveUniformsiv`, the unbound-uniform error — never executes in
check-shell; a manifest/bind regression there is invisible. Meanwhile
`glGetUniformLocation` returns 0 for every name on every program: probe
`uTex`, the typo `uTxe`, and program 0 all return 0, where a driver
returns -1 for the last two. So two uniforms alias one location (swapping
the values written to `uTex` and `uFlip` in `menu_quad.c` is green), a
renamed shader uniform keeps "working", and the subject's -1 handling is
never presented. The asymmetry is visible in-file: `glGetAttribLocation`
does model absence (-1 except `aPosition`/`Position` -> 0, `TexCoord` ->
1), so attribute typos are caught and uniform typos are not.
`glGetActiveUniform` itself answers an empty name, size 1, `GL_FLOAT` for
any index, and `glGetActiveUniformsiv` -1 (no block) for any index —
consistent only because the count above keeps both unreachable.

### 3. Getters answer constants, some impossible; setters are discarded

Beyond the filed "restore is unobservable": several answers are values a
real GLES driver cannot return, so subject code that trusts them is
exercised on inputs that never occur. Probe-verified: after
`glViewport(10,20,1920,1080)`, `GL_VIEWPORT` still reads `0 0 640 480`;
after `glEnable(GL_BLEND)`, `glIsEnabled(GL_BLEND)` is false; after
`glBlendFuncSeparate(GL_SRC_ALPHA, ...)`, `GL_BLEND_SRC_RGB` reads
`GL_ONE`; after `glColorMask(0,0,0,0)`, `GL_COLOR_WRITEMASK` reads all
true; after `glActiveTexture(GL_TEXTURE5)`, `GL_ACTIVE_TEXTURE` reads
`GL_TEXTURE0`; `GL_PACK_ALIGNMENT` reads **0** (a driver returns 1, 2, 4
or 8 — `shade_pass.c` saves it and restores it with `glPixelStorei`, which
would be `GL_INVALID_VALUE` for real); `GL_DEPTH_RANGE` reads `0 0`
(real: 0, 1); `GL_SCISSOR_BOX` reads all zero regardless of `glScissor`.
Bindings (`GL_CURRENT_PROGRAM`, `GL_ARRAY_BUFFER_BINDING`,
`GL_TEXTURE_BINDING_2D`, `GL_SAMPLER_BINDING`, framebuffer/VAO bindings)
all read 0, and `glGetVertexAttribiv` answers size 4 / `GL_FLOAT` /
enabled 0 / stride 0 / buffer 0 / pointer NULL for every index — so the
attribute-0 save in `menu_quad.c` and the per-attribute save in
`shade_pass.c` always capture the same synthetic state, and a restore
that writes the wrong index, size or type is green. At tip this splits
further: `glViewport` is recorded for `fk_gl_draw_view`, but the getter
still answers 640x480, so a subject that sets the viewport and reads it
back sees two different truths in the same fake. Multi-value queries the
fake does not special-case (`GL_COLOR_WRITEMASK` via `glGetIntegerv`,
`GL_BLEND_COLOR` via `glGetFloatv` is handled, most others are not) write
only `data[0]`, leaving the caller's remaining slots as whatever they
held — a subject reading slot 3 is reading its own uninitialised memory,
not the fake's answer.

### 4. One aliased mapping; fences always signalled, even deleted or null

`glMapBufferRange` returns the same static 1 MiB `s_mapped` for every
target, buffer and offset, ignoring `access`: probe, mapping
`GL_PIXEL_PACK_BUFFER` at offset 0 and `GL_ARRAY_BUFFER` at offset 512
returns the identical pointer, a byte written through one is visible
through the other, and the contents persist across maps, buffers and
scenarios (nothing clears `s_mapped`; `fk_reset` does not touch it).
Length over 1 MiB returns NULL where a driver would map the buffer the
subject allocated — `grid_gl.c`'s collect maps
`row_bytes * rows` bytes, so a large enough source turns a working
readback into the NULL path for a reason that exists only in the fake —
and length 0 or negative also returns NULL, indistinguishable from the
cap. `glUnmapBuffer` returns `GL_TRUE` for a target never mapped (probe:
`glUnmapBuffer(0x9999)`), so map/unmap pairing, double-map and
use-after-unmap are all green. `glFenceSync` ignores condition and flags
(probe: both `0x9999` still yield a sync, as a small integer cast to
pointer) and `glClientWaitSync` returns `GL_ALREADY_SIGNALED` for a
deleted sync and for NULL alike. In `grid_gl.c`'s collect that makes the
`GL_TIMEOUT_EXPIRED` and `GL_WAIT_FAILED` arms dead in check-shell: the
readback is always immediately collectable, so the not-ready-yet pacing
the fence exists for is never presented.

### 5. Readback cannot represent black, float, or packed rows

`glReadPixels` fills only when the fill word is nonzero, the format is
`GL_RGBA`, the type is `GL_UNSIGNED_BYTE`, and both dimensions are
positive; otherwise it leaves the destination untouched but still counts
the read and logs `gl-read WxH`. Probe: `fk_gl_read_fill(0)` (opaque
black) leaves the destination at its previous contents — black is the one
colour the seam cannot present, and `fake.h` documents 0 as "leaves the
destination alone", so a scenario cannot distinguish "read black" from
"never wrote". A `GL_FLOAT` read likewise leaves the destination alone:
that is `grid_gl.c`'s actual readback type (`GL_FLOAT`/`GL_HALF_FLOAT`
into a pixel-pack buffer with `pixels == NULL`), so the mapped profiles
are always the zeroed `s_mapped`, whatever the game drew — the detector's
nonzero-input path is unpresented in check-shell (the filed
no-extensions point compounds this: `GL_IMPLEMENTATION_COLOR_READ_FORMAT/
TYPE` answer RGBA/UNSIGNED_BYTE, so `read_type` is `GL_FLOAT` here).
Pack state is ignored entirely: `GL_PACK_ROW_LENGTH`, `SKIP_ROWS`,
`SKIP_PIXELS` and `PACK_ALIGNMENT` setters are no-ops and the fill writes
`width * height * 4` contiguous bytes, so a subject that sets a row
length and sizes its buffer for strided rows is overwritten contiguously
— and a subject that forgets to reset pack state the game set is green
because the fake never had the game's state. `x`/`y` are ignored, so
reading the wrong rect fills identically; negative dimensions count as a
read (probe) and log `gl-read -2x-2`.

### 6. One capability shape; failure branches never taken

The fake is exactly one driver: `GL_VERSION` "OpenGL ES 3.0 fake",
`GL_EXTENSIONS` "", `GL_MAX_TEXTURE_SIZE` 4096,
`GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS` 16, 8-bit channels,
`glGetShaderPrecisionFormat` range 127/127 precision 23 for every shader
and precision type. `ShadeGlRunner.c`'s `sgr_caps_query` therefore always
derives ES 3.0, no half-float/float targets, no float-linear, no
border-clamp; `runner.c`'s `highp_fragment` is always true. The ES 2
shape, the ES 3.2 shape, an extension-present shape, a no-highp shape
and a smaller max-texture shape are unpresentable — there is no knob —
so caps-dependent plan choices are exercised in one dialect only in
check-shell. `glGetString` returns `"fake"` for any unknown name
(probe: `0x9999`, and `GL_VENDOR`), where a driver returns NULL and sets
an error; and answering `GL_EXTENSIONS` with "" masks that in ES 3.0
that query is itself invalid (`glGetStringi` is the ES3 form) — the
subject's use of it is never flagged. Compile, link, validate and
framebuffer-complete always succeed and `glGetError` always answers
`GL_NO_ERROR`, so the error arms in `shade_pass.c` (the `glGetError`
checks after the EGLImage target, the turn and the readback) and
`grid_gl.c`'s refused-readback arm are dead here; a subject change that
breaks shader source, attachment completeness or error draining is
green. (The success-only centre is filed from `shell_test.c`; the caps
dialect and the dead reflection/error arms are the new part.)

## Medium

- **No context or thread identity.** Nothing records which EGL context is
  current on which thread; GL calls succeed with no context current, on
  the wrong thread, and interleaved across the game's and the hook's
  contexts, sharing one name space and one `s_mapped`. The fake EGL
  tracks displays/contexts for misuse, but the GL side never consults
  it, so a hook path that draws without making its context current — the
  classic interposer bug — is green. `s_read_fill`/`s_reads` are atomic
  and tip's viewport is mutex-guarded, but the state they describe is
  process-global, not per-context.
- **Draw/clear/blit/teximage arguments are unrecorded.** `glDrawArrays`
  logs bare `gl-draw` (filed) and ignores mode/first/count, including
  negative count and drawing with no program or VAO bound;
  `glBlitFramebuffer`, `glCopyTexSubImage2D`, `glTexImage2D`,
  `glBufferData` and the `glUniform*` family ignore every argument, so
  wrong rects, formats, levels, borders, sizes, NULL data and uniform
  values are all green. Only the readback seam logs its dimensions.
- **Coverage is a hand list with no census.** The header claims "every GL
  call libthimsy-plane and libthimsy-shade make"; at base that is true
  (93 defined here, 2 EGLImage entry points in `fake_egl.c`), but nothing
  ties the list to the sources — a new GL call in the hook is an
  undefined symbol in a shared library linked without `-z defs`
  (check-shell's hook), surfacing at load time in the test process rather
  than as a named missing fake, and a call added only on a path
  check-shell does not load may not surface at all. The runner's
  format-2 block at the end of the file is exactly this accretion
  pattern, maintained by hand.

## Cleared

- `fk_reset` does reset the readback seam (`fk_gl_read_fill(0)` clears
  fill and count), so fill state does not leak across scenarios; the
  fill byte order matches `fake.h`.
- Names are never 0 and never repeat within a process; allocation is
  atomic, so concurrent gen/create from hook threads cannot collide.
- `glGetAttribLocation` models absence (-1) for unknown names;
  `glGetActiveUniformsiv` answers -1 (no uniform block), matching the
  runner's plain-uniforms expectation; info logs answer empty with
  length 0, consistent with the always-success compile/link.
- `glReadPixels` logs dimensions in call order among the flips, which is
  what the screenshot/turn scenarios assert on; the read count is exact.
- The two EGLImage entry points the file lacks are genuinely provided by
  `fake_egl.c`'s `eglGetProcAddress`, and unknown proc names there
  return NULL.

## Gaps

Probe-compiled against a stub `GLES3/gl3.h` with synthetic constant
values (no GLES headers on this VM), so behaviours are the file's own
logic, not a driver's; `make check-shell` was not run here (pkg-config
finds no libdrm/gbm/egl/glesv2 on this VM, so it would skip). Whether
the llvmpipe tests elsewhere cover the caps/reflection/error shapes this
fake cannot present was assessed from the file header's claim, not by
running them. Tip assessed by diff; probes not re-run at tip. Extract
cleaned up.
