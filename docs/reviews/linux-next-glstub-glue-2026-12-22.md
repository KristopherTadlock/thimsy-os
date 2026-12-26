# Adversarial review: `nano/test/host/glstub/glue.c`

Queue base `373eaef6` (547 lines). Byte-identical at
current `linux-next` tip `3f3bc53d`, so every finding
stands at tip. Review only; no fixes.

Evidence: full read of the file, `glstub.h`, the
glstub README, `gen.py` (for which symbols fall to the
generic stubs) and `tests/glstub_test.cpp`; caller
checks in `NanoMenu.cpp`, `NanoMenuRender.cpp`,
`NanoMenuDrm.cpp`, `DrmHost.cpp`, `ShadeGlRunner.c` and
`DrasticGpu3d.cpp` at base. Behaviour claims were
probe-verified by compiling the base extract with a
small driver under ASan/UBSan (surface wrap, context
state carry-over, read-framebuffer and per-unit texture
bindings, location invention, `glReadPixels` integer
and half-float sizes, config-id choice, map realloc,
same-context-two-threads). Deduped against PR #160:
the DrmHost review (fence/AHB fakes, presents without a
frame), the test_nano_headless review (`gen.py`'s
saved-nm path) and the nano-sources review (the host
Makefile awk) — cited where they interact, not
re-raised. The README's stated known limit (a generic
`glGet*` leaving its output unset) is taken as given;
finding 1 is the specific read-back call Nano depends
on that the glue was written to cover and does not.

Verdict: the split is right — a small hand-written
core for the calls whose results Nano reads back, the
rest generated from the link, no GL/EGL headers so it
builds anywhere, per-thread current context, exact
`glReadPixels` rectangle for the common RGBA8 case,
draw counting for DrmHost's present events. The
weaknesses are identity and state modelling: several
objects are identified by less than the real API
identifies them by (config, surface, context, program
location), so headless runs can pass through states
no driver would produce, and a few read-back shapes
Nano actually uses are modelled at the wrong size or
not at all.

## Medium-high

1. **Config identity does not round-trip, and the
   call that would fix it is not in the glue.**
   `eglChooseConfig` reads exactly one attribute:
   `EGL_ALPHA_SIZE > 0` picks the alpha config,
   everything else — `EGL_CONFIG_ID`, depth/stencil
   sizes, `EGL_RENDERABLE_TYPE`, `EGL_SURFACE_TYPE`,
   sample buffers, native visual — is ignored
   (probe: asking for depth 24 / stencil 8 / ES3 /
   window returns the opaque config, whose
   `EGL_DEPTH_SIZE` then queries back as 0).
   `NanoMenuRender.cpp`'s `nanoContextConfig()` exists
   to recover the context's own config for the second
   panel surface ("an EGL surface must match its
   context's") by `eglQueryContext(EGL_CONFIG_ID)`
   followed by `eglChooseConfig(EGL_CONFIG_ID, id)`.
   `eglQueryContext` is not defined in the glue, so
   it falls to a generic stub that returns `EGL_TRUE`
   and writes nothing: `id` stays at its initialised
   0, and `eglChooseConfig` ignores `EGL_CONFIG_ID`
   anyway (probe: choosing `EGL_CONFIG_ID 2`, the
   alpha config's own id, returns the opaque config).
   The dual-panel headless path therefore always
   builds its second surface on the opaque config,
   whatever the context was created with — the exact
   mismatch the production code is written to avoid,
   invisible headless. `eglQuerySurface(EGL_CONFIG_ID)`
   likewise returns 0 with success, and
   `eglGetConfigAttrib` returns success with 0 for
   any unknown attribute and plausible values for a
   garbage config pointer, so no caller check on any
   of these can ever fire.

2. **GL state is per-thread, not per-context, and
   the binding model is one slot per kind.**
   `tFramebuffer`, `tTexture`, `tProgram`, the buffer
   bindings, viewport and pack alignment are
   `__thread` globals; making a second context
   current on the same thread inherits the first
   context's bindings and viewport wholesale (probe:
   context B reports context A's framebuffer 77 and
   640x480 viewport). Nano creates several contexts
   (menu, overlay, pbuffer probe, secondary panel)
   and its save/restore code (`prevFbo`, `prevTex`,
   viewport capture in `NanoMenuDrm.cpp` and
   `NanoControlCenter.cpp`) is exercised against a
   model where state survives the switch it would not
   survive on a driver. Inside one context the model
   is still coarser than the API: `glBindFramebuffer`
   ignores its target, so binding
   `GL_READ_FRAMEBUFFER` overwrites the draw binding
   and `GL_READ_FRAMEBUFFER_BINDING` itself queries
   as unknown/0 (probe); `glBindTexture` records only
   `GL_TEXTURE_2D` into one slot shared by every
   texture unit, so binding unit 1 changes what unit
   0 queries back (probe), and 2D-array/cube-map
   bindings are dropped; `glBindBuffer` records only
   the array and element targets. A fresh thread
   also starts with a 0x0 viewport where a real
   context starts at the surface size.

3. **Program locations are invented per call.**
   `glGetUniformLocation` ignores program and name
   and returns a fresh counter value every time
   (probe: the same name twice on the same program
   returns 1 then 2; a nonexistent name returns 3,
   never -1). `glGetAttribLocation` returns the same
   counter mod 16, so the 17th distinct attribute
   name collides with the 1st (probe: 20 names, 4
   collisions), and two attributes a shader actually
   uses can share a location if enough lookups
   intervene. Nano's optional-uniform idiom
   (`if (loc >= 0) glUniform...`, used throughout
   `DrasticGpu3d.cpp`) therefore always takes the
   present branch headless, a typo'd or optimised-out
   uniform name is indistinguishable from a real one,
   and code that re-queries instead of caching gets a
   different location than the one it set. Combined
   with compile/link status always succeeding and
   empty info logs whatever the source was
   (`glShaderSource` is generic; nothing is stored),
   no shader defect of any kind — syntax, missing
   varying, wrong attribute name — can fail a
   headless run. That may be the right trade for boot
   scenarios, but it means the stub certifies nothing
   about the shader set Nano ships.

4. **Surface handles alias after 256 creations, and
   window surfaces are 0x0.**
   Surfaces are a 256-entry ring (`makeSurface`
   cycles `sNextSurface % 256`) with no
   `eglDestroySurface` in the glue (the generic stub
   returns `EGL_TRUE` and frees nothing), so the
   257th surface reuses the 1st surface's handle and
   overwrites its recorded size (probe: after 256
   further creations the first handle queries back
   with the last surface's width). A long scenario
   that recreates surfaces — overlay show/hide,
   panel rebuilds, resolution changes — silently
   merges two live surfaces into one identity, and
   `eglQuerySurface` also succeeds for in-range
   handles that were never created (0x5000 queries
   fine before any surface exists). Separately,
   `eglCreateWindowSurface` records 0x0 whatever the
   native window is, so the SurfaceFlinger path in
   `NanoMenu.cpp`, which reads `EGL_WIDTH`/
   `EGL_HEIGHT` straight into `mWidth`/`mHeight`,
   runs headless at 0x0 where the pbuffer path gets
   its requested size; any layout or division guarded
   only by the real size is unexercised or takes a
   path no device takes. The ring's `w`/`h` are also
   plain ints written and read without synchronisation
   while the counter beside them is atomic, so
   concurrent create/query on a wrapping slot is a
   data race the atomics elsewhere suggest was
   considered.

5. **`glReadPixels` sizes only the common formats.**
   `componentsOf`/`bytesOf` cover RGBA/RGB/RG and
   1/2/4-byte scalar types plus three packed types,
   but the integer formats default to one component
   and `GL_HALF_FLOAT` (0x140B, as opposed to the OES
   enum) to one byte (probe: an 8x1 `GL_RGBA_INTEGER`
   / `GL_UNSIGNED_INT` read — the shape
   `DrasticGpu3d.cpp` uses — zeroes 32 of the 128
   bytes the caller sized for; RGBA half-float zeroes
   half). The rest of the caller's buffer keeps
   whatever it held, so a headless readback can
   present stale bytes as image data where the
   documented contract is "fills exactly the
   requested rectangle with zeros". The same table
   misses the other packed types
   (`GL_UNSIGNED_INT_2_10_10_10_REV`,
   `GL_UNSIGNED_INT_10F_11F_11F_REV`,
   depth/stencil types) and `glPixelStorei` records
   only the two alignments — `GL_PACK_ROW_LENGTH`,
   skip pixels/rows are generic and dropped, so a
   strided readback is written packed — while the
   alignment itself is accepted at any value (3, 0,
   negative, 100) and queried back as set, where the
   API allows only 1/2/4/8.

## Medium

6. **The reported ES version contradicts the
   configs and contexts.** The configs advertise
   `EGL_OPENGL_ES2_BIT | EGL_OPENGL_ES3_BIT`,
   `eglCreateContext` ignores
   `EGL_CONTEXT_CLIENT_VERSION` (Nano asks for 3 in
   `DrasticGpu3d.cpp`, 2 in `NanoMenu.cpp`), and
   `glGetString` always reports "OpenGL ES 2.0",
   GLSL ES 1.00, `GL_MAJOR_VERSION` 2 and no
   extensions — while the glue implements ES3/OES
   entry points (vertex arrays, instanced draws,
   fence syncs, map-range). `ShadeGlRunner.c`'s caps
   query parses the version string, so the shade
   planner only ever plans its ES2 variant headless;
   extension-gated paths see an empty extension list
   from a stub that would happily execute the
   extension calls. Whichever version a context was
   created as, the observable identity is the same.

7. **`eglMakeCurrent` cannot fail and contexts have
   no ownership.** Any display/surface/context
   values succeed, including garbage pointers
   (probe), a context made current on a second
   thread while still current on the first (real EGL:
   `EGL_BAD_ACCESS`), and surfaceless current under
   an EGL 1.4 / no-extensions identity that does not
   offer it. `eglGetCurrentSurface` returns the draw
   surface for any `which` that is not `EGL_READ`
   instead of failing. Fallback paths Nano takes when
   make-current fails — the retry and SF-fallback
   logic around the pbuffer probe in `NanoMenu.cpp`
   is built on exactly these failures — are
   unreachable headless, and a context-sharing bug
   between the menu and overlay threads cannot
   manifest. Error state is similarly thin:
   `eglGetError` is set only by `eglQuerySurface` and
   `eglQueryString`; other failing glue calls (null
   `value` to `eglGetConfigAttrib`) return false
   with the error still `EGL_SUCCESS`, and
   `glGetError` is generic, so always 0.

8. **One global scratch mapping for every buffer.**
   `glMapBufferRange` returns the same allocation for
   every target and offset (offset is ignored, so a
   map at offset N aliases a map at 0), grows it with
   `realloc` — freeing the pointer a still-open
   earlier mapping handed out (probe: a 16-byte map
   followed by a 1 MiB map moves the allocation) —
   and the variables are process globals despite the
   `t` prefix, with the comment asserting only the
   render thread maps. Two simultaneous mappings, or
   a second thread mapping, corrupt or race each
   other; contents persist across unmap/remap where
   the API leaves them undefined, so code that
   wrongly relies on persistence passes. `glUnmapBuffer`
   returns true whether or not anything was mapped,
   and `glMapBufferOES` is generic (returns null), so
   the two spellings of the same operation disagree.

9. **Query coverage writes plausible zeros where
   Nano reads real values, and partial answers for
   multi-value names.** Unknown `pname`s write only
   `params[0]` (probe: `GL_SCISSOR_BOX` returns
   0,7,7,7 over a caller array), so the tail of any
   multi-value query the table does not know is
   whatever the caller left there. Names Nano does
   query but the table lacks — `GL_BLEND_SRC_RGB` and
   friends in the panel-text diagnostic,
   `GL_MAX_SAMPLES`/`GL_MAX_SAMPLES_EXT` in the
   background/clock MSAA sizing — read as 0, which
   for blend factors is `GL_ZERO`, a value no state
   Nano sets would produce. The one-value getters
   (`glGetTexParameteriv`, buffer/renderbuffer/
   attachment/vertex-attrib/uniform/query) all write
   0: texture and renderbuffer sizes, buffer size,
   attachment object name and
   `GL_QUERY_RESULT_AVAILABLE` are therefore always
   0, and `glGetShaderPrecisionFormat` reports
   range 127 / precision 23 for every shader and
   precision type, lowp fragment included. Each is
   individually defensible for a stub; together they
   mean several sizing and state-restore decisions
   are made headless on values no driver returns.

10. **Object identity is "any nonzero".**
    `glIsTexture`/`glIsBuffer`/`glIsFramebuffer`/
    `glIsRenderbuffer`/`glIsShader`/`glIsProgram`
    return true for every nonzero value — never
    created, deleted (the delete calls are generic),
    or a name of another kind (probe: 424242 is both
    a texture and a program) — and
    `glCheckFramebufferStatus` returns complete for
    any target, attachments or not. Cleanup and
    double-delete checks, and every incomplete-
    framebuffer fallback, are dead code headless.
    Name generation shares one counter across kinds
    (fine) but starts at 2 because `next()` pre-
    increments a counter initialised to 1, accepts
    negative counts silently, and truncates to
    `GLuint` at 2^32; shader/program names share
    their counter with fence syncs, whose handles
    (`0x9000 + n*16`) march toward the surface and
    context handle ranges as the counters grow.
    `glClientWaitSync` reports already-signalled for
    any handle including null, while `glIsSync` and
    `glGetSynciv` are generic (false / unset) for the
    fences the glue itself created.

## Medium-low

11. **Draw counting counts calls, not draws.** The
    four counted forms increment for count 0, zero
    instances or an invalid mode, and the counter is
    process-global with no per-context or per-frame
    identity, so DrmHost's per-present delta includes
    draws from any thread or context that ran between
    presents. The forms Nano uses today
    (`glDrawArrays`, `glDrawElements`) are covered;
    range/multi/indirect forms would be generic and
    uncounted if adopted. `glstub_note_generic` reads
    the environment and prints on first use from
    whichever thread arrives first, with no
    synchronisation of the output itself.

12. **Attribute-list parsing is first-wins and
    unbounded.** `attrib()` returns the first
    occurrence of a name where EGL attribute lists
    are last-wins in practice, and walks until
    `EGL_NONE` with no bound, so a malformed list
    reads out of bounds in the stub rather than
    failing. `eglChooseConfig` with a negative
    `config_size` succeeds with `num` 0;
    `eglInitialize` and `eglGetDisplay` accept any
    display value including null, and termination is
    generic, so current-context and surface state
    survive a terminate/re-initialise cycle that
    Nano's config-retry loop performs.

## Gaps

Static review plus the probe driver above; the
headless suite and scenarios were not run, and no
Mesa/llvmpipe comparison was made, so which of these
divergences a current scenario actually trips over —
beyond the config round-trip and window-surface size,
which are on Nano's own paths at base — is by
construction from the call sites, not observed.
Whether scenarios recreate surfaces often enough to
wrap the 256 ring, and whether any headless path
maps two buffers at once, was not measured. EGL/GL
semantics (bad-access on shared current context,
attribute-list handling, default viewport) are from
the specifications, not a driver run.
