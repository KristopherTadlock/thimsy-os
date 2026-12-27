# Adversarial review: `nano/platform/linux/SecondScreenSeam.cpp` (594 lines)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6`. The file is byte-identical at the
current linux-next tip `14b93135`, so every finding stands at tip
(`display/SecondScreen.cpp` at tip only factors the quarter-turn table
into `NanoCanvasTurn.h`). Deduped against the `display_test.cpp`
review: its medium-high "`homeScreen().overlay` can never be true"
finding is the reason this file's whole overlay half (`leaseFd`,
`overlayWant`/`panelWant` branches, the lease `create` path) is
currently unreachable in an overlay process — `poll()`/`create()`
branch on `home.overlay` (`:382`, `:434`), which is always false, so
the overlay takes the home path on `sDrmFd`. That is cited here, not
re-raised; it still stands at tip. The home half is live and is where
most findings below bite today; the overlay findings bite the moment
the Display registration is fixed.

Evidence: full read of the seam, `platform/seams/SecondScreen.h`,
`display/SecondScreen.{h,cpp}`, the callers in `NanoMenuOverlay.cpp`
(`secondScreenTick`, `releaseSecondarySurfaces`) and
`NanoMenuRender.cpp` (`setupSecondaryEglSurfaces`, panel/CC/main
passes), `drmStop` and the property-observer API. Static review only:
the file needs EGL/GLES/a card and is syntax-checked only (below), so
nothing was built or run and no device behaviour was observed.

## Verdict

The shape is right: the GPU-free decisions (want/plan/flips) live in
`display/SecondScreen.cpp` under a fake-card test, and this file is
the thin GL/KMS executor — property observers with atomic flags, a
1x1 pbuffer as Nano's surface, three scanout slots, a rotation copy
only when the turns differ, partial GL-state save/restore around the
copy, leftover-lease-framebuffer cleanup, and a `drmStop` hook that
frees buffers while the card is still open. The weaknesses are
failure semantics: nothing that goes wrong after `poll()` says "on"
ever feeds back into `poll()`, a failed canvas is cached as a good
one, and the copy's GL-state contract is half-kept.

## Medium-high

1. **Failure never feeds back: `poll()` says "can be lit" from a name
   alone, and a screen that cannot light stays arranged forever.**
   `State::on` is documented as "Dual Screen is arranged and the
   second screen can be lit" (`seams/SecondScreen.h:53`), but
   `homeWant`/`overlayWant`/`panelWant` check only the named
   connector, home shown/output kind, and that *some* lease fd is
   open — never that the connector is on the card, connected, has a
   free CRTC, or is inside the lease. If `create()` then fails
   permanently (connector gone, no CRTC, pbuffer refused), it retries
   once a second forever (`:440`, `:466-468`) while `secondScreenTick`
   has already turned Dual Screen on and `uiToPanel` routes the UI to
   a surface that does not exist; the id never changes, so Nano never
   falls back. The ghost-monitor check (`:410-418`) covers one stale
   shape (dock removed while asleep, facts known) and no other. The
   same latch exists after a successful create: `present()` returns
   `true` even when the modeset/flip is refused (`:577-584` — the
   caller therefore never `eglSwapBuffers`), `FlipChain` retries the
   same SETCRTC on every present, and an unplug/replug of the same
   connector name changes neither the id (name hash, plus splash
   count at the home) nor the plan, so a dead or moved screen is
   presented to indefinitely with a 1 Hz log line as the only signal.
   Fix direction: create/present failure should be able to turn the
   reported state off (or bump the id / force re-plan), and `present`
   should not claim success for a refused modeset.

2. **A failed canvas is cached as a good one, and `bind()` fails
   silently into the wrong target.** `makeCanvas` records
   `canvasW/H` before checking completeness (`:245-246`, `:259-263`)
   and its early return trusts `canvasTex && size matches`
   (`:235`), so one incomplete canvas (OOM, size over the GPU limit,
   RGBA texture not colour-renderable without `OES_rgb8_rgba8` on a
   GLES2 context) is returned as success on every later same-size
   call and never retried. Worse, when `layout()` does fail in
   `bind()` (`:513-517`), `bind` returns void with whatever FBO was
   previously bound still bound: Nano draws the panel pass into that
   (the main screen's buffer or the 1x1 pbuffer), and `present()`
   then copies the stale/zero canvas to the second screen and flips
   it. The old canvas is also deleted before the new one is known
   good (`:238-244`), so a transient failure at a rotation change
   loses the last working canvas. Fix direction: record size only on
   completeness, keep the old canvas until the new one checks out,
   and give `bind` a failure the caller can see (or make `present`
   refuse to flip a frame that was not bound).

## Medium

3. **The copy's GL-state contract is half-kept.** `present()` saves
   program, array-buffer binding, texture unit 0's binding, viewport,
   the `aPos` enable, and blend/scissor/depth/cull (`:532-545`), but:
   the `aPos` *pointer* is overwritten to the seam's quad VBO
   (`:565`) and never restored — if Nano had that attribute enabled
   with its own pointer, its next draw reads the seam's four vertices;
   the framebuffer binding is forced to 0 (`:575`) rather than
   restored to the canvas/slot `bind()` set; colour/depth masks and
   the stencil test/mask are neither saved nor reset, so a caller
   state like the alpha-only colour mask the CC/main passes use
   (`glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_TRUE)`, restored by
   those callers today, but only by convention) would mask the copy
   itself; and `aPos == -1` (attribute optimised out) is passed
   unguarded to `glEnableVertexAttribArray((GLuint)-1)` (`:564`),
   where the uniform locations beside it fail safe. `makeCopy`
   likewise never checks the three locations it fetched (`:214-216`).

4. **Identity is a connector name in a global, unbound to the state
   or the caller.** `create()` takes no state/id and lights whatever
   `sTarget` the last `poll()` left (`:419`, `:437`), so a
   `setupSecondaryEglSurfaces` call from a path that did not just
   poll (wallpaper/CC setup) creates for the last-polled arrangement,
   and nothing checks that the arrangement the caller wants (Dual
   Screen vs bottom panel) is the one `sTarget` names. The plan is
   then frozen: mode, CRTC, connector id and panel turn are read
   once at create, and the poll id contains none of them, so a
   replug at a different mode, a rotation-source change, or the same
   connector reappearing on another CRTC is invisible until a splash
   (home) or a name change. A monitor's turn is always 0 (`:456`
   skips `panelTurn` for monitors; a physically rotated monitor or a
   connector rotation property is ignored), and the bottom panel of
   a two-panel device is turned by the *main* panel's contract keys
   (`ro.thimsy.device.panel.rotation*`, fbcon) rather than anything
   of its own.

5. **The lease fd is trusted as-found, and the cleanup on it is
   destructive.** `leaseFd()` accepts any open descriptor the
   environment names (`parseLeaseFd` allows 0–1023, stdio included),
   caches it for the process lifetime, and immediately
   `removeFileFbs` — RMFB on *every* framebuffer that open file
   holds (`:141-147`). That is right for the stage's lease file, but
   nothing verifies the fd is a DRM lease, is the second screen's,
   or is not the main screen's lease / the whole card; a stale or
   reused fd number at exec would have its framebuffers removed
   before the first plan fails. There is also no re-check if the
   first call found the fd closed: `-1` is cached forever. (All of
   this is currently dead code via the deduped `home.overlay`
   finding; it becomes live with that fix.)

6. **Teardown assumes the caller's half happened, and checks
   nothing.** `release()` discards the pbuffer pointer on the
   comment's assumption that Nano destroyed it (`:588-592`);
   `create()`'s own pre-`release()` (`:433`) runs on the same
   assumption, so any path where Nano lost track of the surface
   leaks the EGL surface and frees the buffers under it.
   `releaseSecondarySurfaces` early-returns when its surface list is
   empty, so a created-but-untracked screen is never released at
   all. In `freeGpu`/`freeSlot`, `chain->off()` and the RMFB ioctl
   results are ignored (`:282-285`, `:272`): if the CRTC-off fails,
   the buffers are freed and RMFB'd under a still-scanning CRTC, and
   `off()` itself turns off a bare CRTC id with no check that the
   connector attached is still this screen's. The stop hook is a
   single global slot overwritten on each home create and never
   cleared or chained (`:494`); after `drmStop` frees the GPU side,
   `bind()` is a no-op and `present()` returns `true` (`:514`,
   `:526`), so frames drawn between the stop and the next splash's
   re-create go into whatever FBO is bound and are reported shown.

7. **The seam itself is untested.** By its own header comment it is
   "not built by the platform tests (G10 checks its syntax)"
   (`:48-49`); `secondscreen_test.cpp` drives only the GPU-free
   helpers. Everything in this file — poll's observer/id behaviour,
   create's partial-failure cleanup and 1 Hz throttle, the canvas
   cache, the copy's state save/restore, `leaseFd` caching and
   leftover removal, `stopHook` — has no test at any level, which is
   how findings 1–3 survive: each is a one-line mutation (cache the
   size early, drop the attrib-pointer restore, return true on flip
   failure) that no suite can see.

## Low-medium

8. **Contract and precision edges.** `poll()` writes `*out` even
   when it returns false (`:421`), against the seam header's "false,
   and *out untouched" — today's caller ignores it, the next may
   not. The copy's fragment shader interpolates `vUv` at `mediump`
   (`:191`) with `NEAREST` sampling: on a 2560-wide screen the uv
   step (~0.00039) is below fp16 spacing near 1.0 (~0.00049), so
   columns can duplicate/skip on drivers where mediump is fp16. The
   create throttle is global, so a failure for one connector also
   blocks a different, healthy target for a second (`:440`), and
   early returns for an empty target/dead fd do not set it, so those
   retry every frame. `poll()` re-reads `kMainNowKey` and the dock
   facts by property every frame (`:384`, `:410`) while the two
   connector keys beside them are observer-driven. `readFbcon` does
   one unchecked `read` (no EINTR retry) and `nowMs` ignores
   `clock_gettime` failure — both benign today, both silent if not.

## Cleared

Observer flags are atomic and only set from the callback; names are
trimmed; the dual-vs-panel choice and ghost rule compose as
documented; create's partial allocations are freed on every failure
path and the previous FBO binding is restored; slot freeing follows
the FBO/texture/image/fb/buffer order; the EBUSY waiting frame is
redrawn rather than dropped; the lease fd gets `FD_CLOEXEC`; the
direct-draw fast path requires both identity blit and exact size;
error logging is throttled to 1 Hz. The plan/flip/want logic itself
is `display/SecondScreen.cpp`'s, already covered by its fake-card
suite, and is not re-reviewed here.

## Gaps

Static review only — no build (EGL/GLES/card required, syntax-check
only in tree), no device run, GL driver behaviour (mediump precision,
implicit-fence flip pacing, RGBA renderability) from the GLES2/EGL
contracts, not observed. Caller behaviour read at base; the overlay
half's reachability rests on the deduped Display finding, verified
still present at tip. Whether the session always clears
`sys.thimsy.display.second` promptly on unplug (which would narrow
finding 1) is the session module's contract, not checked here.
