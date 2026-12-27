# Adversarial review: `nano/NanoMenuPS3Clock.cpp` (3,007 lines)

Reviewed 2026-12-22 at queue base `373eaef6`. The file is byte-identical at
current linux-next `8fabee35` and on PR #164 (`remove/drastic-runner`,
`af0ddc04`); zero diff on both, so findings apply verbatim. Review only; no
fixes. Deduped against PR #160: no prior report mentions this file. Prior
PSP-clock findings in other TUs (half-modal input, nav-hook gate, auto-repeat
leak, `pspclock_summon` stranding) are cited as extensions where relevant,
not recounted. The bounded capture worker was previously on record as the
good pattern; finding M5 below is the part of that claim that does not hold.

Method: full read in slices plus `NanoMenu.h` clock state, callers in
PS3Menu/Input/Overlay/Render, `nano/build/sources.txt`, and the Linux
compat/stub headers. No device/host run, no code executed.

Note the filename misleads: this is not the PS3 clock (`drawPs3Clock` lives
in `NanoMenuPS3Menu.cpp`). It is the **PSP Go XMB slide clock**: full-screen
procedural analog clock over a blurred live-app backdrop, gated by
`persist.gammaos.nano.pspclock`, summoned by the swivel (F12) or standalone
over a running app.

## Architecture verdict

At least six subsystems fused into `NanoMenu` methods: file-static capture
channel + mirror globals + input/touch/tilt polling (`:33-466`); live-app
capture in **two complete implementations** — detached `captureDisplay`
worker (`:519-623`) and SurfaceFlinger virtual-display mirror (`:625-937`) —
plus lifecycle/upload (`:939-1060`); `drawPspClock` orchestrator with reveal
state machine, overlay summon/teardown IPC, freeze-app policy (`:1065-1394`);
secondary/bottom-panel clock (`:1412-1590`); backdrop scrim + glass lens
(`:1595-1915`); glow sampling, glyph baking, chrome glow (`:1916-2471`);
face/date/entrance/ambient rendering (`:2473-3007`). Roughly 1,028 lines
(34%) are Android capture plumbing, ~330 orchestration/policy, the rest
genuinely portable GLES2. Callers are narrow and sane; the problem is inside
the boundary. No tests cover this file.

## High

1. **`[core]` classification is a facade** (`nano/build/sources.txt:71`).
   Listed as "shared files compiled on every platform", yet `:17-57`
   unconditionally include `<cutils/properties.h>`,
   `<android/gui/BnScreenCaptureListener.h>`, `<gui/SurfaceComposerClient.h>`,
   `<gui/BufferItemConsumer.h>`, `<ui/GraphicBuffer.h>`, and the whole file
   sits in `namespace android` (`:59-3007`). Linux compiles only against ~13
   inert stub headers whose own comment admits the PSP clock's mirror is
   dead on Linux. Silent divergences, none capability-gated: tilt parallax
   dead (ASensor stub returns null, `mPspTiltX/Y` stay 0 forever, despite
   `NanoPlatform.h:718` already modelling `Accelerometer`); live-app
   backdrop dead (mirror bails on null display token at `:633`), and if the
   documented `appsrc` debug prop is set, the fallback worker launches and
   loops forever calling stub `captureDisplay` → `NO_INIT` every `capms`,
   a permanently spinning detached thread producing nothing; summon IPC
   `property_set("sys.gammaos.nano.pspclock_summon","0")` (`:1139-1150`)
   writes into a process-local shim no framework reads. The `[core]` label
   actively misleads the G10 move decision `sources.txt` anticipates.

2. **No platform seam where the codebase has one everywhere else.**
   `nano/platform/seams/` has ~40 seam headers; this file uses one
   indirectly (freeze-app correctly via `overlayGameHold`). Everything else
   reaches past the seam layer: SF transactions and `eLayerSkipScreenshot`
   flagging (`:672-677,767-772`), virtual-display creation (`:698`), binder
   capture with exclude handles (`:545-576`), ASensor (`:350-367`),
   `eglSwapInterval` policy (`:1090-1096`), overlay raise/lower via raw
   props (`:1139-1150`). A Linux live backdrop (DRM/KMS game-plane capture)
   or Linux tilt cannot be added without editing this shared file — the
   exact outcome the seams rule exists to prevent. The mirror also mutates
   global SF state from inside a clock renderer; skip `pspClockMirrorStop`
   on any teardown path and the overlay stays screenshot-excluded
   process-wide (see M4 for a path that does exactly that).

## Medium-high

3. **God-object state: ~95 `mPsp*` members in three homes, written from
   seven other files.** State lives in `NanoMenu.h:3606-3737` (summon/
   capture/GL), `NanoMenu.h:2676-2703` (bottom clock, 900 lines away),
   file statics (`:70-241`), and function statics (`sUpload` `:1038`, tilt
   calibration, glyph arrays). External writers in Input, Overlay, PS3Menu,
   Render, ButtonMap; `mPspClockStandalone`/`mPspClockRaisedOverlay` are
   set/cleared in at least six places across four files, and teardown
   (`:1128-1152`) is only correct if all agree. Sharpest symptom:
   `renderPspClockSecondary` **mutates the primary summon's state**
   (`mPspClockReveal = r; mPspClockOn = true;` `:1458-1459`) and
   save/restores nine fields by hand (`:1434-1443,1514-1520`); anything
   else the shared passes touch leaks between panels — `pspClockSampleGlow`
   overwrites `mPspGlow`, ambient-glyph statics (`:2969`) advance in both
   passes so glyphs drift at 2× with bottom clock plus summon.
   `pspClockFace` likewise mutates `mWidth`/`mHeight`/lens geometry for
   supersampling (`:2691-2692`) with manual restore (`:2749`); any early
   return added between corrupts every subsequent draw that frame. Header
   leakage: `NanoMenu.h:103` includes `<android/sensor.h>` and `:6710`
   exposes `sp<GraphicBuffer>` for this one feature, so every includer of
   the 7,576-line header inherits Android types.

4. **Capture/mirror/sensor keep running after the overlay is hidden; clock
   state resurrects on next raise.** Capture/mirror/sensor stop only from
   inside `drawPspClock` (`:1105-1110,1124-1129`) and tilt disable
   (`:341-349`). `overlayHide()` never stops worker, mirror, or sensor and
   never clears `mPspClockOn`/`mPspClockReveal`/`mPspAppFrozen`. Trigger is
   easy and already partly on record (half-modal clock): `handleBack()` has
   no clock gate, so Back while the clock is up can dismiss the overlay;
   any other hide (power-hold, quit, launch) does the same. Result: the
   resident overlay keeps `captureDisplay`-ing the foreground app every
   ~33 ms, or SF keeps compositing the mirror virtual display at 60 Hz
   into an undrained BufferQueue, the overlay layer stays
   `eLayerSkipScreenshot`, and the accelerometer stays enabled at 60 Hz —
   indefinitely, back in the app. Privacy (continuous in-process screen
   capture nobody asked for; secure layers blanked, so not a credential
   leak), battery/CPU. On next raise the clock is still On with reveal > 0
   over the Quick Menu; if `freezeapp` had fired, `mPspAppFrozen` is still
   set, capture holds the stale still, and that summon shows a frozen frame
   of the *previous* session without pausing the game.

## Medium

5. **"Live Backdrop OFF" still shows the live app in the surround.**
   `pspClockLiveBackdropOn()` (`:497-503`) promises OFF = opaque dark
   frosted backdrop, game hidden. Its only consumer is the lens dim factor
   (`:1843`). `pspClockBackdropBlur` (`:1612-1632`) never checks it:
   whenever `pspClockUseAppSource()` it draws the captured app full-screen
   at `appdim` (default 25%) under a 70% scrim ≈ 7.5% brightness, moving
   and readable for high-contrast content. A user who turned it off for
   privacy/night mode still gets the game visible everywhere except dimmer
   in the disc; capture also keeps running when painting black would do.

6. **Stale captured frame from a previous app displayed on next summon.**
   `mPspClockAppTexValid` is never cleared on close, hide, app switch, or
   teardown (explicitly kept, `:1017-1019`); the frame-seq guard
   (`:1267-1268`) protects only the freeze, not the display.
   `pspClockUseAppSource()` (`:507-512`) is true immediately on reopen, so
   backdrop and lens paint the previous app's last frame opaquely over the
   new app until a fresh frame arrives. Cross-app disclosure to whoever
   holds the device or takes a screenshot; glow sampler also reads it.

7. **Mirror start failure is permanent and leaks `eLayerSkipScreenshot`.**
   `pspClockMirrorTick:884` sets `gMirFailed` on any start failure; the
   gate (`:961`) then never retries — the success clear (`:885`) is
   unreachable. One transient failure (token null during rotation, width
   < 8 mid-resize, SF not ready) permanently demotes the process to the
   ~25 Hz CPU worker. Worse, start applies the skip-screenshot flag
   synchronously at `:674-677` *before* failure returns at `:689` (no
   physId), `:695` (`mirrorDisplay` failed), `:701-704` (`createDisplay`
   failed); none clear it (only the blit-program path at `:737` does), and
   `pspClockMirrorStop` runs only when `gMirActive`. After one failed start
   the nano overlay is permanently excluded from screenshots/recording for
   the life of the layer. Related: physId fallback `ids.front()`
   (`:685-688`) mirrors the *wrong* display on token mismatch instead of
   failing. Two full capture implementations in parallel compound this:
   orientation is encoded three ways (worker row-reverse `:592-598`,
   `mirrorflip` prop `:868`, lens shader flip `:1701-1705`), so backdrop
   changes must be verified against both producers × both flips.

8. **"Bounded" capture isn't: fence-wait results ignored, then a
   potentially unbounded gralloc lock.** Worker ignores `f->wait(kCapFenceMs)`
   at `:576`, then `buf->lock(USAGE_SW_READ_OFTEN)` at `:582` — where lock
   waits on the fence, a wedged GPU parks the worker forever, defeating the
   bounded-listener design; teardown drain expires and `stopProcess()` runs
   with the worker still in binder/gralloc. If lock doesn't wait, it reads
   a torn frame. Same shape on the render thread: mirror fence wait ignored
   (`:928`), held buffer released next tick with `Fence::NO_FENCE`
   (`:896-899`) assuming the async GPU blit finished — SF can overwrite a
   buffer still being sampled. And `sk.apply(synchronous=true)` (`:677`)
   plus `mirrorDisplay`/`createDisplay` binder calls run on the render
   thread in mirror start; wedged SF hangs the SCHED_FIFO thread into the
   watchdog, unlike the worker's bounded waits.

9. **Worker holds `gPspCapMutex` across the full-frame memcpy.**
   `:587-613`: resize + row flip memcpy (33 MB at 4K, ~8 MB at 1080p) all
   under the mutex, while the render thread locks it every frame to refresh
   excludes (`:1009-1013`) and swap staging (`:1031-1040`). The comment
   claims microsecond holds (`:936-938`); in reality the render thread
   blocks for the whole copy plus resize page faults once per capture
   frame — jank on exactly the low-end devices the mirror exists to help.

10. **34 raw property accesses conflating settings, IPC, and dev knobs,
    read inside render passes.** Feature gates, user settings, framework
    IPC, device calibration, and ~15 tuning knobs are read inline, several
    per-frame inside draw passes (`:1608,1624,1778,2320,2338`). No config
    struct; defaults scattered and one contradictory by design: `liveapp`
    defaults false at `:487` (effective) and true at `:500` (intent),
    documented in `tools/nano-tree/prefs.json` because the code alone
    doesn't explain it. Two gates hand-roll serial-cached reads
    (`:216-230`); the rest re-read every frame. No consistent policy.

11. **Dead/facade code.** `mPspAppBackdropDark` computed every sample
    (`:2108-2111`), never read — "dynamic surround darkening" is a facade;
    only disc dim is real. `mPspGlyphGlowTex[4]` baked with a full CPU
    box-blur (`:2155-2211`), never sampled — wasted startup CPU + 4
    textures. `mPspSwipeFling` write-only. `PSP_W/PSP_H/CXf/CYf/R_DISC`
    (`:244-245`) unused, literals open-coded. `pspClockFace` ignores two of
    three parameters (`:2473`). `pspClockBackdropBlur` does no blur (its
    comment admits removal); name and header decl misdescribe it. GL
    teardown partial and split: only app-tex + luminance FBO freed
    (`NanoMenu.cpp:6405-6412`); lens program, glyph/glow/face/chrome
    FBOs+textures, bottom cache, `gMirProg`, sensor queue have no release
    path, so EGL-context recreation would leave stale IDs with
    `mPspGlyphBaked` still true.

## Medium-low

12. **Mirror never revalidates geometry/token; no no-frame watchdog.**
    Projection/dest baked at start (`:634-645,714`); tick never rechecks
    size/token (the worker refreshes per frame precisely for this).
    Rotating mid-summon — the core swivel case — leaves a wrong-aspect
    backdrop until close. Transaction results ignored, `gMirActive = true`
    regardless (`:747`); if SF rejects setup or stops delivering,
    `if (!have) return` (`:904`) keeps last/no texture forever with no
    worker fallback — standalone surround can sit black for the summon.

13. **Disabling the feature while standalone/frozen strands overlay and
    paused game.** `drawPspClock:1098-1111`: turning
    `persist.gammaos.nano.pspclock` off while standalone is up parks
    reveal/On and stops capture but does not resume a frozen app, clear
    standalone/raised flags, or lower `show_overlay`. Invisible clock,
    XMB overlay up over the game, game still held until manual dismiss.

14. **Standalone flag conflates two authorities.** `pspClockPollInput:272`
    closes a standalone clock whenever `pspclock_summon` is 0 and snaps
    reveal (`:279-280`). But the DSi/Minima home slide path sets
    `mPspClockStandalone` from evdev with no summon prop; on any build
    where the framework doesn't also set the prop for a home slide (Linux),
    the clock is killed on its first frame, and swipe-dismiss snaps shut
    instead of easing. Either that path is dead or it relies on
    undocumented framework behaviour; the flag needs splitting.

15. **Parked home clock calls `property_set(show_overlay,"0")` every
    frame** (`:1142-1151`): property-service IPC at up to 60 Hz forever
    while parked, plus a standing race with the framework raising
    `show_overlay` for a legitimate summon. Should be edge-triggered.

16. **Double-worker race on rapid stop/start.** `gPspCapAlive` is set by
    the worker itself (`:520`) after detach (`:1003`). Toggle want off→on
    within thread-start latency and a second worker launches; both capture
    concurrently, and the first to exit clears `alive` while the second is
    still in a binder call, so the teardown drain can return early.

17. **Capture buffer format/stride/size not validated; ceiling 256 MB.**
    `:580-598` assumes RGBA8888 with `stride >= w`, 4 Bpp; pixel format and
    stride never checked, so a buffer not honouring `args.pixelFormat` (or
    short stride) makes the row memcpy read out of bounds. Only guard is
    `w,h <= 8192` (`:585`) — up to 256 MB staging, with `sUpload` retaining
    a second same-capacity buffer after the swap, both for process life.
    Worker path has no `mirrorres`-equivalent downscaling.

18. **Shader/program failure is a facade; "valid" flags set without
    checking the work.** `linkProgram` returns the program object even on
    link failure, so `== 0` checks (`:724-742` mirror, `:1735-1736` lens)
    never fire: attribs -1, draws no-op, never retried — and mirror import
    still sets `mPspClockAppTexValid` and bumps the freeze seq
    (`:875-876`), so the backdrop paints an uninitialized texture and the
    freeze gate counts it as fresh. Same shape: glow snapshot failures
    ignored by caller marking cache valid (`:2403-2410`);
    `mPspGlyphBaked = true` (`:2227`) even if every glyph/texture failed;
    bottom cache valid without checking the copy (`:1565-1583`); mirror
    FBO-incomplete return (`:843-846`) leaves valid true over a
    just-reallocated undefined texture. Driver failure converts recoverable
    errors into permanent wrong rendering.

19. **Glow/app-dim samplers read uninitialized stack on GL failure.**
    `pspClockSampleGlow:1997-1998`, `pspClockSampleAppDim:2088-2089`: FBO
    completeness unchecked, `mTextProgram == 0` unchecked; failed draw/read
    averages uninitialized `px[]` into `mPspGlow`/`mPspAppDim`. Both force
    `glEnable(GL_BLEND)` on exit instead of restoring prior state.

## Low

20. **Time handling.** `pspNow:251-255` samples `time()`/`localtime_r` and
    `clock_gettime` separately; crossing a second boundary jumps the
    second hand/trail back ~1 s for a frame. `localtime_r` return unchecked
    at `:252` and `pspClockDateText:2802-2805`, where `DAYS[lt.tm_wday]`
    indexes an uninitialized `tm` if it ever fails (corrupt/far-future
    RTC) — OOB read. Date and hands sample independently, can disagree at
    midnight. Leap second `tm_sec == 60` safe.

21. **Tilt prop parsing.** `sscanf("%f,%f")` at `:331` accepts
    `nan`/`inf`/huge unclamped (unlike every other prop here):
    `pspclock.tilt=nan,0` poisons `mPspTiltX` permanently — low-pass can
    never wash NaN out, lens UVs NaN until restart. Override branch returns
    before the `!active`/`noaccel` sensor disable (`:328-349`), leaving the
    accelerometer running after close. Sensor enable/rate results ignored,
    `mPspSensorEnabled = true` regardless, failed enable never retried.
    (Persist props are privileged; robustness, not app-reachable — unless
    the previously reported unauthenticated session-request prop path can
    set persist props.)

22. **Secondary clock interactions.** Shares `mPspFaceTex`/chrome-glow/lens
    textures and glow cache with primary: different panel sizes →
    per-frame reallocation churn. Ambient statics double-advance (see 3).
    Half-Resolution Clock on: face skips date text (`:2767`) expecting
    `drawPspClock` to draw it full-res; secondary never does, bottom clock
    loses its date. Supersample target 2× viewport (`:2653-2654`): 132 MB
    texture attempt at 4K without MSAA, dims recorded so incomplete FBO is
    re-checked every frame.

23. **Unbounded float accumulators.** `mPspFloatT += dtMs` (`:1180`) never
    reset/wrapped; idle-bob phase quantizes after ~a day held open.
    Ambient glyph `phase` (`:2988`) same shape. The `mEffectTime` 500 s
    wrap instance here (`:2490-2492`) is only a glow-pulse phase jump —
    cosmetic, not the stuck-modal class from prior reviews.
    `mPspGlyphBurst` decay per-frame, not dt-scaled.

24. **Glow cache invalidation misses rotation.** Validity keys on size +
    disc R/Cx (`:2351-2355`), not `sDrmRotMat` or Cy; rotating with dims
    unchanged composites the halo baked in the old orientation. Caller
    overwrites cache W/H with pre-downsample dims (`:2406`) while snapshot
    sized to `mGlassBlurW/H`, defeating its own size tracking.

25. **Duplication, no tests.** Secondary re-implements primary
    geometry/descent/entrance math (`:1446-1510` vs `:1178-1365`); trail
    advance duplicated; glow/app-dim samplers near-identical
    (`:1953-2112`). Zero tests; pure math (fades, blow-away, trail decay,
    tilt calibration) untestable fused to members/props/GL.

## Checked and cleared

- Worker isolation genuinely good: detached thread touches only file-static
  state, never `NanoMenu*` (`:61-69,519-613`); listener wait bounded with
  predicate (`:73-95`); buffers drop each iteration; teardown drains
  before `stopProcess`. This is the one part shaped like a seam — M8/M9 are
  where the bound doesn't hold, not the design.
- No shell-outs, filesystem paths, network, or theme/config parsing; only
  inputs are properties and the captured frame. Most numeric props clamped
  (`capms`, `mirrorres`, `scrim`, `appdim`, `lensres`, `glowres`,
  `glowmargin`, tilt-cal gain); fixed `PROPERTY_VALUE_MAX` buffers.
- Secure/protected content: `captureSecureLayers=false`,
  `allowProtected=false` (`:560-562`); mirror display `secure=false`
  (`:700`); worker excludes all nano layer handles, refreshed per frame.
- Freeze-app properly seamed through `overlayGameHold`/GamePause.
- Rendering core (lens, face, entrance, glow) is real shared GLES2 and runs
  on Linux over the wave; property shim carries user settings over.
- Mirror import cache bounded at 8 with eviction; held-buffer release and
  GL-state save/restore in blit careful (`:837-878`);
  `frostBufferSharedWithClock` (`:1412`) correctly forces frost re-capture.
- Staging swap size-check prevents GL OOB read on upload (`:1044`);
  `size_t` byte counts; frame-seq wrap-safe; glyph bake input compile-time
  trusted, bounded; entrance/ambient/trail loops fixed-count; dt clamped
  by caller (1-100 ms); GL resources bounded lazily-allocated set, no
  per-summon leak; Linux stubs fail capture/mirror cleanly rather than
  faking success.

## Refactors, in leverage order

1. **Extract a `LiveBackdrop` seam** (~`:33-1060`): "give me a texture of
   what's behind, or nothing"; firmware impl = mirror+worker, Linux impl =
   null today / DRM capture later. Removes 34% of the file from `[core]`,
   kills the stub-header dependency, makes Linux divergence an explicit
   capability. Same treatment, smaller, for tilt behind the existing
   `Accelerometer` capability. Lifecycle (start/stop on hide, M4) belongs
   to the seam owner, not `drawPspClock`.
2. **`PspClock` state struct** (the ~95 `mPsp*` + bottom-clock fields) as
   one `NanoMenu` member; primary/secondary become two instances or
   parameterised passes, deleting the save/restore hack and double-advance
   bugs.
3. **Config struct** read once per summon (or uniformly serial-cached):
   collapses 34 prop sites, resolves the `liveapp` dual-default, separates
   IPC props from settings/knobs.
4. **Delete dead code** (finding 11, ~100 lines incl. glyph-glow bake);
   wire `mPspAppBackdropDark` into the surround or remove it; clear
   `mPspClockAppTexValid` on close/hide (M6) and honour Live Backdrop OFF
   in the surround (M5) as part of the same pass.
5. **Unify primary/secondary sequencing and the two samplers**; move pure
   math to a testable header with unit tests.

## Gaps

No device/host run, no code executed, no SF/gralloc behaviour verified
(lock/fence semantics in M8 are implementation-dependent); prop ACLs not
in repo; dedupe by report text.
