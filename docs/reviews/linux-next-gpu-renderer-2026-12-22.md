# Adversarial review: `tools/gpu-lock-test/src/org/thimsy/gpulocktest/GpuRenderer.java`

Queue base `373eaef6` (744 lines). Byte-identical at current `linux-next`
`b7f38abd` and on PR #164 (`remove/drastic-runner`, `af0ddc04`), so every
finding stands at tip and survives #164. Review only; no fixes.

Evidence: full read of the file plus `Main.java`, the README and manifest,
`scripts/build_gpu_lock_test.sh`, and `tests/unit/test_gpu_lock_test.py`.
Compiled clean locally with JDK 17 against an API 36 `android.jar`
(`-source 11 -target 11`; the build script asks for API 34). No device run;
driver, fence, and context-loss semantics are from the GLES/EGL specs, the
Android `GLSurfaceView` contract, and the code's own comments.

Deduped against the `linux/tools/gpu-lock-test/src/gpu_lock_test.c` review:
the Linux shell is a port of this renderer, and several of its findings are
the same shapes here — stall never renews a lost context and keeps
"submitting" to a dead one (`stallForever`, `:383-413`, never returns to
`GLSurfaceView`, never calls `contextLost`), a failed program build is a
terminal latch because the `program == 0` branch returns before
`checkErrors` (`:211-218`), probe-target failure sets `probeDone`
permanently (`:450-454`), fence-creation failure is silent in hang and
falls back to an indistinguishable `glFinish` in probe (`:336-339`,
`:527-531`), a `GL_WAIT_FAILED` probe wait is timed before the
synchronising readback (`:466-478`), uniform locations are unchecked for
-1 (`:174-179`), and error draining stops at 16 (`:618-633`, `:653-657`).
Those are cited, not re-raised; what follows is what is new in, or specific
to, the Java renderer and its `GLSurfaceView`/`Main` seam.

Verdict: the measurement discipline is unusually careful — per-draw tags,
fence upper bounds stated as upper bounds, a complete-but-quick probe draw
not called a stop, robust-context fallback, intent modes confirmed on the
device in `Main`. The weaknesses are that the shader's loop bound is not
guaranteed to be the bound that runs, that abandoning a probe draw does not
stop it, and that mode/context state is reset by enumeration in several
places that each miss a different subset.

## Medium-high

1. **The loop bound is a `mediump int`, so `uIters` is not guaranteed to
   run `uIters` times.** The fragment shader declares only
   `precision highp float;` (`:79`); GLSL ES 3.00 predeclares
   `precision mediump int;` in the fragment language, and `mediump` signed
   integers need only cover [-2^15, 2^15-1]. `uniform int uIters` (`:80`)
   and the loop counter `i` (`:88`) are therefore mediump: on a driver
   that implements them at 16 bits, `glUniform1i(uIters, 0x7fffffff)`
   (`:601`) is clamped or truncated to that range and `i++` overflow is
   implementation-defined, so hang/stall draws can terminate after ~32k
   steps (or wrap and never terminate for the wrong reason), hog tuning
   above 32k steps measures a clamped bound, and probe can record "every
   draw ran to its end, up to N=2^31-1" (`:512-515`) for draws that never
   ran more than the mediump maximum. The renderer never queries
   `glGetShaderPrecisionFormat` or logs the integer range, so the log
   cannot distinguish "the driver stopped the job" from "the bound was
   never that large". The target Mali parts may well implement mediump
   int at 32 bits — but that is an unrecorded driver property the whole
   test's verdict rests on, and the same shader text is in the Linux
   shell. `precision highp int;` (already used in
   `linux/src/libthimsy-shade/src/gl/grid_gl.c`) plus logging the queried
   range closes it.

2. **Abandoning a probe draw does not stop it; the retry is queued behind
   it and timed as if it were alone.** `waitProbe` returns `ABANDONED`
   when `pausing` is set (`:539-541`), `probe()` deletes the fence
   (`:468-470`) and returns so the pause can proceed (`:471-477`) — but
   `glDeleteSync` does not cancel GPU work, and with
   `setPreserveEGLContextOnPause(true)` in `Main` the context and its
   command stream survive. The abandoned long draw keeps running (or
   stays queued) through the pause; on resume the same N is "tried again"
   (`:475`) by submitting a second copy behind the first in the same
   context. The retry's `ms` (`:462-467`) therefore includes whatever
   remained of the abandoned draw, its fence cannot signal before the
   abandoned job ends, and a lock log or a "stopped after X ms" verdict
   for the retry is really measuring two draws. Pausing also does not
   relieve the GPU lock the probe was holding, which is the opposite of
   what the pause path is for. Either the abandon needs a context
   teardown (so the job dies with it) or the retry must be marked
   contaminated and its timing discarded.

3. **Mode and context state is reset by enumeration, and each list misses
   a different subset — stale verdicts survive into the next run.**
   - `onSurfaceCreated` clears `hangFences` and zeroes `pendingDraws`
     (`:169-170`) but not `oldestPendingNanos`, `lastGpuDoneMs`, or
     `hangFinished`: after a context recreation mid-hang, the status line
     can show "pending: 0 (oldest 123.4 s)" and "a draw seen finished
     within X ms" from the dead context while the new context's first
     draw is still pending. `enter(HANG)` resets the latter two
     (`:251-253`) but context recreation does not re-enter the mode.
   - `enter` never clears `hangFences`/`pendingDraws`/
     `oldestPendingNanos` at all: hang → hog → hang keeps the previous
     run's fences, so the new run's pending count and oldest age include
     draws from before the switch, and the reset `hangStuckLogged`
     (`:253`) immediately logs one of them as stuck. The fences are also
     held, undeleted, for as long as another mode runs.
   - `probeDone`/`probeResult` survive context recreation
     (`:171-172` resets only the FBO/texture ids): a probe that stopped
     because the context reset, or failed to make its target on a dying
     context, stays "done" on the healthy new context and never retries.
   - Pressing the current mode's button again does nothing:
     `onDrawFrame` only calls `enter` when `want != mode` (`:207-210`),
     so a finished probe cannot be re-run, and hog cannot be re-tuned,
     without switching to another mode and back (or restarting the app).
     The buttons stay enabled for hog/hang/probe, so the UI offers a
     restart the renderer silently ignores.

4. **Hog tuning is one sample, never verified, and can be poisoned by a
   dead context or a geometry change.** Tuning doubles N until one
   `glFinish`-timed draw reaches 150 ms, then takes a single proportional
   step and stops (`:281-291`); the tuned N is never re-measured. A
   transient stall on the deciding draw (clock ramp, compositor hiccup,
   thermal state) scales N far below the 300 ms target, after which the
   queue may never fill and `lastDrawMs` — the frame interval (`:296-299`)
   — reports vsync pacing as "per-draw" time. Worse, if the context is
   lost during tuning, draws on the dead context return immediately:
   `ms` stays near zero, N doubles every frame to `MAX_ITERATIONS`, and
   tuning "completes" at the clamp (`:286-288`); `onSurfaceCreated` sets
   `warmup` (`:191`) but does not reset `iterations`/`tuning`, so the new
   context's first hog draws run up to 2^30 steps. A surface resize or
   rotation likewise changes the full-screen area with no re-tune
   (`onSurfaceChanged`, `:195-200`, only sets the viewport).

5. **The hang watch is head-of-line blocked by one failed wait.**
   `watchHangDraw` polls only the oldest fence and breaks on any result
   that is not signalled (`:340-345`), including `GL_WAIT_FAILED` — the
   return for an invalid fence or a lost context. One such fence freezes
   `hangFinished`/`lastGpuDoneMs` and pins `pendingDraws` at the 64 cap
   (each new draw trims the oldest unwatched, `:351-353`) even if every
   later draw finishes promptly; the status line then reports a stuck
   GPU that may be completing every job. `GL_WAIT_FAILED` needs its own
   arm: drop the fence, log it, and keep polling the rest.

6. **Nothing in CI compiles this file.** The quick test suite checks the
   Java sources as text — mode strings, `GL_TIMEOUT_IGNORED`, `0x7fffffff`
   present (`tests/unit/test_gpu_lock_test.py:56-77`) — and the only
   compile is the `@slow` APK build, which skips unless the full tool
   chain and an API 34 `android.jar` are present (`:128-140`). A type
   error, a wrong GLES constant, or a broken `ContextFactory` signature
   is first seen by whoever builds the test app by hand, on the day they
   need it to wedge a device. (It compiles clean today; verified above.)

## Medium

7. **Context-loss classification races the resume counter.**
   `onSurfaceCreated` calls a new context "after a pause" if `resumes`
   changed since last seen (`:155-164`), and `onDrawFrame` refreshes
   `resumesSeen` every frame (`:206`). A context that is lost while
   paused and recreated on resume is therefore classified as a pause, not
   a loss, and `contextLosses` under-counts; a loss in the window between
   `Main.onResume` incrementing `resumes` and the first frame does the
   same. The counter is a proxy for "the pause caused this", and the
   cases it misses are exactly the sleep/wake losses the robust context
   exists to catch.

8. **Readback results are trusted without an error check.**
   `centreNote` (`:425-433`) and `countWritten` (`:583-593`) never check
   `glGetError` after `glReadPixels`; a failed read leaves the
   zero-initialised buffer, which reads as "never wrote there" in stall
   and "0 of 4096 written — stopped" in probe. In probe the error is
   sampled after `countWritten` (`:478-483`) and counted, but the verdict
   at `:500` still uses the possibly-empty readback. A readback failure
   and a stopped job are different findings and currently produce the
   same log line.

9. **The tag aliases after 250 draws if the clear does not execute.**
   Tags cycle 1–250 (`:604`) and each mode clears first (magenta in
   stall, alpha 0 in probe), so a stale pixel normally cannot match. But
   if the clear itself is dropped — dead context, stopped job — a pixel
   written 250 draws earlier carries the current tag again and is counted
   as this draw's. Stall reaches 250 iterations in about four minutes of
   1 Hz dead-context looping; probe needs 250 pause-abandon retries.
   Narrow, but it is the one path where the tag scheme's "never counted
   as this draw's" claim (`:93`, `:421-423`) does not hold.

10. **Smaller unchecked results.** The robust-extension test is a
    substring match, not a whole-word one (`:720`), so a future
    `EGL_EXT_create_context_robustness2` would take the robust path,
    fail creation, and fall back with a misleading log. `buildProgram`
    leaks the surviving shader when its pair fails (`:660-664`) and does
    not check `glCreateShader`/`glCreateProgram` returning 0
    (`:665`, `:682`). `makeProbeTarget` leaks the texture and FBO on the
    incomplete path and leaves `probeTex` set (`:569-575`).
    `String.format` without a locale makes log numbers locale-dependent
    (decimal commas), which matters if the log is ever parsed.

## Cleared

- The intentional GPU wedge is the documented purpose; the app is not in
  the image, and `Main` requires on-device confirmation for intent-named
  modes. No file, network, or shell input reaches the renderer;
  `requestedMode` is only ever set to the five mode constants.
- The tag scheme as designed: blue tag 1–250, magenta clear (blue 255)
  and alpha-0 probe clear cannot alias a tag, and the full-screen
  triangle from `gl_VertexID` covers the viewport. The data-dependent
  exit (`a < uExit`, `uExit = -1`, `a` in [0, 1)) cannot be taken, so the
  loop runs its bound — subject to finding 1's precision caveat.
- Fence timing is honestly labelled an upper bound (`:330-333`), a
  complete-but-quick probe draw is noted rather than called a stop
  (`:494-499`), and the probe rate is only taken from draws of 20 ms or
  more (`:509-511`).
- Robust-context construction falls back to a plain ES 3 context with a
  log line, `destroyContext` failure is logged rather than thrown, and
  reset status is only queried when the context is robust and ES 3.2+
  (`:183-184`, `:595-597`).
- Cross-thread sharing is `volatile` throughout, the GL thread is the
  only writer of GL state, and `pausing` is set before
  `GLSurfaceView.onPause` can block on the GL thread.

## Refactors, in leverage order

1. Add `precision highp int;` to the fragment shader (and the Linux
   shell's copy), and log the queried fragment int precision range at
   context creation so the log proves the bound that ran.
2. One `resetModeState(mode, contextGeneration)` used by both `enter`
   and `onSurfaceCreated`, clearing fences (deleting them when the
   context is alive), pending/oldest/last-done, and probe done/result;
   make re-selecting the current mode an explicit restart (a generation
   counter in `requestedMode`, or a `restartRequested` flag).
3. Probe abandon: either tear the context down on pause so the job dies,
   or record the abandon and discard the retry's timing/verdict; do not
   delete the fence and present the retry as a clean measurement.
4. Hog: verify the tuned N with a second timed draw, re-tune on surface
   size change and on context recreation, and treat near-zero tuning
   times with a reset/error status as a dead context, not as speed.
5. Hang watch: handle `GL_WAIT_FAILED` by dropping and logging that
   fence and continuing the poll; check `glGetError` after readbacks and
   give readback failure its own verdict.
6. Compile the Java in CI against a stub or pinned `android.jar` so the
   slow-build skip is not the only gate.

## Gaps

Static review plus a host compile; no device run, so whether the target
driver implements mediump int at 32 bits, whether a paused probe draw
actually survives on the target, and how `GLSurfaceView` sequences
context recreation after a reset on this Android version are unverified.
`Main.java` was read for the seam (mode selection, pause/resume, context
loss forcing) but is not itself under review here.
