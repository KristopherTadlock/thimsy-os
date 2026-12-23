# Adversarial review: `linux/tools/gpu-lock-test/src/gpu_lock_test.c`

Queue base `373eaef6` (924 lines). Byte-identical at current `linux-next`
`b9d9665c` and on PR #164 (`remove/drastic-runner`), so every finding stands
at tip and survives #164. Review only; no fixes.

Evidence: full read of the file plus `glt_core.h`/`glt_core.c`, the
README/Makefile, `linux/package/thimsy-devtools/Config.in`, and
`linux/tests/test_devtools.py`. No SDL2/EGL/GLES headers on this host, so
the shell was not compiled here — which is itself finding 1. No device
run. No prior single-file review covers gpu-lock-test (the `ovz_game.c`
review's verdict-integrity theme is the sibling, cited not re-raised);
the main review's same-uid props critical does not reach this dev-only
tool.

Verdict: the architecture is the right shape — pure rules in `glt_core`
(modes, tuning, probe verdicts, hang watch, tags), this file as the
Linux-only SDL/EGL shell, Android's numbers restated not copied, dev-tier
packaging pinned by test. The weaknesses are verdict integrity in the
shell: several paths record a result for a draw that never ran, a context
that is already dead, or a program that never built, and the shell itself
has no compile gate anywhere.

## Medium-high

1. **The shell is never compiled by any gate.** The README says so
   itself: "Written, uncompiled (TOOLS-OVZ, 2026-12-08, OA-36)".
   `make check` builds only `glt_core` + `tests/core_test.c` (Makefile
   `check` target); `tests/run.sh` runs that same `check`;
   `test_devtools.py` pins constants and packaging and states "nothing
   here compiles C". The first compile of these 924 lines — all the
   EGL robust-context, fence, and SDL logic — is a dev-image Buildroot
   build, and the first run is check Z12 on hardware. A type error, a
   wrong EGL attribute, or a fence-API misuse surfaces at the most
   expensive possible moment, in the tool whose whole job is to be
   trusted when the GPU wedges.

2. **Stall never renews a lost context; it logs draws that are not
   submitted.** `do_stall` (`:605-641`) never returns, so `check_errors`
   (`:921`) — the only caller of `renew_context` — is unreachable from
   stall. When the driver resets and the context is lost, the wait
   returns, the log prints the reset status, and the loop clears, draws
   and fences on the dead context for ever (throttled to ~1/s by the
   `ms < 100` sleep). Every GL call is a no-op: the GPU is no longer
   wedged, nothing is submitted, but the log keeps saying "submitting
   another hang draw". The recorded Z12 behaviour after a reset is then
   "the game survived and kept hanging the GPU" when in fact it became
   a 1 Hz sleep loop — ui-freeze with misleading logs. Hang mode renews
   correctly; stall, the mode most likely to provoke the reset, cannot.

3. **A failed program build is a terminal latch with no renewal path.**
   If `build_program` fails in `make_context` (`:352-358`) — including
   because the context was already lost — `prog` stays 0 and the main
   loop's `!prog` branch (`:885-892`) clears, swaps and `continue`s
   *before* `check_errors`, so context loss is never detected and never
   renewed. The tool sits at "no program (see the shader log above)"
   for ever in every GPU mode, even though one renewal would fix the
   lost-context case. Same shape in probe: `make_probe_target` failure
   (`:710-717`) sets `probe.done = 1` permanently; if the FBO was
   incomplete because the context died, `check_errors` renews the
   context but the probe verdict stays "no offscreen target" and never
   retries on the healthy context.

4. **Fence-creation failure is silent and falsifies the watch.**
   `glFenceSync` can return NULL (out of memory, lost context). In hang
   mode (`:545-548`) a NULL fence means the draw is simply not pushed:
   pending counts, oldest age and the stuck log all under-report, with
   no log line — a run can show "pending: 0, no draw seen finished"
   while hang draws are being submitted unwatched. In probe mode
   (`:665-670`) a NULL fence falls back to `glFinish` and returns
   `GL_CONDITION_SATISFIED`, indistinguishable in the verdict from a
   fence that signalled; and a `GL_WAIT_FAILED` return is passed
   through to a verdict computed from `ms` measured *before* the
   synchronising `glReadPixels` (`:726-733`), so a failed wait plus a
   complete readback records "ran to its end" in a time that excludes
   the actual draw completion, poisoning `ms_per_step` for every later
   prediction.

## Medium

5. **Key repeat re-enters modes.** `handle_events` (`:797-812`) does not
   check `ev.key.repeat`. Holding `5` re-enters probe at autorepeat
   rate, resetting it each time so it never progresses; holding `1`
   restarts hog tuning; holding Right spins the picker. The controller
   path has no repeat, so keyboard and pad disagree.

6. **Drawable size is latched at context creation.** `W`/`H` are read
   once in `make_context` (`:343-345`); no `SDL_WINDOWEVENT` resize or
   rotation is handled. A rotation/display change after start leaves
   viewports, picker columns and stall's centre-pixel readback aimed at
   the old geometry. (The picker also computes `cw - 2*m` scissor
   widths with no floor, negative below ~20 px width — unreachable on a
   real panel, but the same unguarded-geometry shape.)

7. **Unchecked one-shot setup results.** `SDL_GL_SetSwapInterval(1)`
   (`:321`) — if it fails, idle/picker/probe-done busy-spin and tuned
   hog floods submissions with no vsync pacing, changing what "hog"
   measures. `pthread_create` failure (`:874`) is silent: no status
   thread, and nothing in the log says the per-second status line the
   check relies on is absent. Uniform locations (`:354-357`) are not
   checked for -1; a driver that optimised one out would make every
   draw instant and probe would record "every draw ran to its end, up
   to N=2^31-1" — the shader as written uses all four, so this is a
   missing assertion, not a live bug. `glGetString` results are printed
   with `%s` unchecked (`:366-367`); on an already-lost context they
   can be NULL.

8. **Error draining is capped where it matters.** `check_errors`
   (`:412`) and `drain_errors` (`:260`) stop after 16 errors. A frame
   that generates more leaves the queue non-empty, under-counts
   `gl_errors`, and can leave `GL_CONTEXT_LOST` queued behind 16 lesser
   errors, delaying renewal by frames. Minor next to finding 2, but
   the cap is silent.

9. **Fence leaks on mode re-entry.** `enter` (`:781`) and `make_context`
   (`:361`) call `glt_hang_init`, discarding up to 64 live `GLsync`
   handles without `glDeleteSync`. After a context loss they are dead
   anyway; re-entering hang by digit key on a healthy context leaks
   them for real, every time. `SDL_GameControllerOpen` handles are
   likewise never closed or deduplicated on re-add (`:794-796`).

## Cleared

- Dev-only reachability: packaged only via `thimsy-devtools` in the
  `dev` tier fragment, pinned by `test_devtools.py` both ways
  (dev tiers carry it, release tiers do not). No setuid, no shell, no
  file or network input; argv is a five-value mode enum, unknown values
  rejected. The intentional GPU wedge is the documented purpose.
- The tag scheme is sound: per-draw blue tag 1–250, probe target cleared
  to alpha 0, stale readback from a previous draw cannot match the
  current tag, stall's magenta clear (blue 255) cannot alias a tag.
- Robust-context construction: extension checked as a whole word,
  SDL's config recovered by `EGL_CONFIG_ID`, fallback to SDL's context
  re-made current via EGL (working around SDL's bookkeeping), renewal
  destroys only the robust context and preserves the surface owner.
- Status sharing: `st` fields written under `st_lock`, status thread
  reads under the same lock; `logf_` holds `flockfile` across the line
  and the status thread's single `printf` cannot interleave inside it.
- Shader loop bound: `uSteps = 2^31-1` with `int k` cannot overflow
  (`k` reaches `uSteps` and exits); the data-dependent exit reads a
  uniform, so the loop is not unrollable/droppable as claimed.
- Hang poll order (push, poll oldest, trim) matches the core's contract;
  dropped fences from push/trim are deleted.

## Refactors, in leverage order

1. Compile the shell in CI: a `check` sibling that at least
   syntax/type-checks `gpu_lock_test.c` against SDL2/EGL/GLES headers
   (or stub headers), so Z12 is not the first compile.
2. Give stall the same renewal path as hang: check reset status in the
   stall loop and renew (or exit loudly) instead of submitting to a
   dead context; log fence-creation failure in all three modes and
   treat it as a failed draw, not an unwatched one.
3. Make `!prog` and probe-target failure retryable: run `check_errors`
   in the `!prog` branch, and clear `probe.done` when the context is
   renewed.
4. Small guards: ignore `ev.key.repeat`, re-read drawable size on
   window events, check swap-interval/thread/uniform results and log
   failures, delete queued fences before `glt_hang_init`.

## Gaps

Static review only: no compile (no SDL/EGL headers here, finding 1), no
device run, driver reset/fence semantics from the GLES/EGL specs and
the code's own comments. Whether a GPU reset also loses SDL's
non-shared context (and thus the surface) on the target driver is
unverified; if it does, renewal recreating only the robust context
leaves `SDL_GL_SwapWindow` swapping a dead surface.
