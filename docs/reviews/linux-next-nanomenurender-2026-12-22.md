# Single-file adversarial review: nano/NanoMenuRender.cpp (2026-12-22)

Base: `origin/linux-next` `373eaef6`, 8,522 lines, read in full in four ranges;
headers, callers, build wiring, and tests checked. Deduped against PR #160's
existing findings (unbounded PNG decode, `.shader_param_meta`, wallpaper retry,
synopsis rewrap, session-request verbs, default root password are not re-reported
except as noted extensions). PR #164 (remove/drastic-runner, open, unmerged)
does not touch this file's logic except the `DrasticRunner.h` include noted below.
Review only; no fixes.

## Usage / architecture verdict

Rendering primitives + main frame composer: PNG/icon textures, FreeType glyph
atlas and text, DSi/Minima/XMB/ES-DE rendering, frosted glass, secondary-display
EGL, touch-viz, HUD/banner, and `render()` (~1,665 lines) orchestrating DRM
zero-copy and SurfaceFlinger/EGL present paths.

Build: `nano/Android.bp` (firmware) and `[core]` in `nano/build/sources.txt`
(shared, every platform), so Linux `thimsy-nano` and host `nano-headless`
compile it too. Platform divergence is mostly seams
(`platform/seams/OverlayLayer.h`, `SecondScreen.h`, `Hud.h`, `TouchViz.h`,
`Panels.h`) plus runtime branches — the right shape. But the shared TU still
directly includes SurfaceFlinger capture headers, Android properties,
`system("screencap …")`, and `DrasticRunner.h` (unused in this file), forcing
SF stubs on Linux/host for code that is dead there (see M2). The render TU also
owns navigation/launch mutation (`ndsNavSelect`), which is the cost behind H1.
`render()`'s pass state is manual member mutation/restore with no RAII, and the
two secondary passes (DRM and SF/EGL) re-implement theme dispatch with slightly
divergent gates — a standing drift hazard. Tests: compile-only plus Python
source-pinning; no unit closure for this file, nothing exercises watchdog,
screenshot hook, font-scale parse, or present/ring logic.

## High

### H1. DSi "buttons never launch" undo is ineffective; A / swipe-up launches
`NanoMenuRender.cpp:1180-1208` (`ndsNavSelect`). The `allowLaunch=false` path
runs `ps3XmbSelect()` on the leaf, then undoes only if
`mLaunchFadeStart != savedFade`. Normal launch paths don't stamp the fade
synchronously: `launchXmbGame()` / `launchInstalledApp()`
(`NanoMenuXmb.cpp:4563+`, `4035+`) set launch props via `commitLaunch`, prime
QR, `drop_input`, reorder recents, and arm wait-for-release; the fade is
stamped later on key release (`NanoMenuInput.cpp:4018+`). Overlay launch starts
the app directly. So the undo condition is false, nothing rolls back, and
releasing A launches — violating the stated user rule (`NanoMenu.h:2830`,
comment at 1192-1195). Reachable via A press and carousel swipe-up. Even when
the fade does change, undo restores only fade/wait/exit/`launched_pkg`; launch
tuple, QR priming, recents, `drop_input` stand. Non-launch leaf actions also
execute under `allowLaunch=false`. Fix: gate before dispatch (as `discGate`
does), don't execute-then-undo.

## Medium

### M1. Glyph bitmap format/pitch assumed; bitmap-strike face reads OOB
`5074-5125`. Anything not BGRA is read as 1 byte/px at `buffer[y*pitch+x]`.
A bitmap-strike face (MONO/GRAY2/GRAY4/LCD — reachable via ES-DE theme
`fontPath` pixel fonts, `persist.gammaos.nano.font`, `/data` dev fonts; no
`FT_LOAD_NO_BITMAP`) has `pitch≈ceil(w/8)`, so the loop reads past each row
and past the allocation on last rows: heap OOB read into the atlas, possible
crash in the privileged UI process. `NanoRescueText.cpp:140` checks
`FT_PIXEL_MODE_GRAY`; this doesn't. Related: preferFace/DSi faces never set
`isColorFace` (`5001-5014`), so a color theme/DSi face gets no
`FT_LOAD_COLOR`/fixed-size selection.

### M2. Dead overlay capture: unbounded wait, no fence wait, `system("screencap")` to predictable path
`356-426` (`overlayCaptureInProcess`/`overlayCaptureBackground`). No caller at
this rev — compiled into `[core]`, one call away from: unbounded
`waitForResults()` (SF wedge blocks render thread forever; contrast the bounded
`pspClockCaptureWorker`); fence never waited before `lock()`/read;
`w/h/stride` unchecked (assumes RGBA8888, `stride>=w`; repack can over-read);
fallback `unlink` + `system("screencap -p /data/local/tmp/nano_overlay_bg.png")`
(symlink race, screenshot never unlinked after load, `capW/capH` forced to panel
size regardless of PNG). Delete it or put it behind the OverlayLayer seam with
the clock worker's bounds.

### M3. Stacked layout: bottom band background erases the top screen
`renderNds` draws top band then carousel band (`2357-2358`), but backgrounds
are full-panel, not band-clipped. Custom wallpaper: carousel
`drawWallpaperFill` (`2488`) cover-fills the whole panel, repainting over the
top screen drawn at `3961+` — stacked + wallpaper = top screen permanently
blank on home carousel (settings paths return early, top reappears there).
Background Effect is saved by heartbeat dedupe (`3618`) except when top skips
backdrop (info page, `3936`) or FBO incomplete (`3655` defeats dedupe): carousel
blits full-panel over top chrome. Fix: clip fills/blits to band rect, or draw
backdrop once before both bands.

### M4. `captureGlass` re-created texture has no sampling params → black frost after park
`4365-4392`. `freeGlassScratch` deletes `mGlassTex`; re-gen never sets
MIN/MAG filter or wrap (only initial creation in `NanoMenuShaders.cpp:706-711`
does). After overlay park/unpark the texture is incomplete (default
`NEAREST_MIPMAP_LINEAR`, no mipmaps, NPOT) and samples black; every
`captureGlass` consumer (OSK, dialogs, ES-DE) gets black frost until restart.
The "self-heal" comment at 4385 misses this.

### M5. Screenshot hook truncates an arbitrary path
`6671-6710`. Any `sys.gammaos.nano.shot`/`shot2` value other than `"1"` is
used verbatim as `fopen(path,"wb")`: no confinement, follows symlinks,
truncates before validation, production build, no opt-in gate. Trigger is
privileged (adb shell; Linux prop store `2770 root:nano`), so not
unauthenticated — but any nano-group/shell-adjacent compromise becomes
arbitrary file truncation as nano's uid, and a stale prop fires on first frame
after restart. `fwrite`/`fclose` unchecked; allocation sized from raw viewport.

### M6. Watchdog thread outlives the object
`6737, 6795`. Detached, captures `this`, never stopped/joined, not enrolled in
`mWorkerExit`. After `~NanoMenu` frees the object the thread keeps dereferencing
members every 2s until process exit — UAF window on every hand-off exit, abort
risk if an instance is recreated in-process (host/headless). Sticky exemption
props (`app_launched`/`setup_active`, 6770-6771) can disable stall recovery
permanently with no cross-check.

## Medium-low / low

- **Unchecked `eglMakeCurrent`** across CC (`6522, 6610, 8492`), top ring
  (`5901`), touch-viz (`6158`), banner (`6255`), HUD (`6418`), bottom ring
  (`6439`): on failure drawing lands on whatever surface is current, present
  proceeds anyway. `hideControlCenterLayer` clears `mCcPanelLit` even when
  make-current failed, so a lit stale panel is never re-blacked.
- **`createIconTexture` mipmaps NPOT unconditionally** (`228-250`): GLES2
  without `OES_texture_npot` → incomplete texture, nonzero ID returned, callers
  count it loaded, no fallback. `uploadRGBA` (`NanoMenuPS3Icons.cpp:249-269`)
  POT-guards exactly this. Same for `> GL_MAX_TEXTURE_SIZE`.
- **One-shot NDS asset loads cache failure permanently** (`937-974`):
  `mNdsTexLoaded=true` even if all loads returned 0; status-bar retry is dead
  code; `gDsiDialogTex` static escapes `overlayGpuPark`.
- **Secondary setup** (`5682+`): partial success is final (failed display never
  retried); total failure retries every frame with binder queries + log, no
  backoff; negative cache keyed only on display count.
- **Touch-viz** (`6019-6045, 6066, 6114`): first readdir-order MT device
  (external USB touchscreen qualifies) can write its ranges into shared touch
  mapping, permanently skewing main touch; evdev drains unbounded until EAGAIN.
- **HUD expiry redraw skips Draw gates** (`6380-6383`): banner redraws/shows
  while screens off or a session runs.
- **`WAIT_VBLANK` result ignored** (`8158`): persistent immediate error leaves
  SCHED_FIFO render thread busy-looping with no pacing fallback.
- **NaN passes clamps** (`6847-6850, 7312-7314`): `fontscale=nan` publishes NaN
  to all text layout; `overlay.dim=nan` gives NaN clear alpha. Font-scale seed
  latches before success, persists unvalidated `settings get` output.
- **Process-lifetime statics vs context/display lifetime**: `sLastRot` (6993)
  upload-on-change keyed only on matrix (new programs default rotation 0,
  unchanged matrix skips upload, text collapses to origin); `sXmbRingEnabled`
  (8040) checked once; `sCcCacheOn`, `sOvDim/Wave`, `sVsyncEnabled`,
  saturation/gradient never reset between sessions.
- **Glyph/text caches**: color-glyph key ignores face/DSi/frac and 64px case
  burns atlas per frame (`4989-4992, 5166-5172`); width-cache key omits
  fractional/ES-DE mode (`5226-5243`); width/ES-DE-face/bidi caches unbounded
  by bytes; generic fallback scans theme fonts, polluting XMB/DSi rendering
  (`5010-5016`); UTF-8 decoder doesn't validate continuation/overlong/
  surrogates (cosmetic, measure/draw consistent); draw caps 256 glyphs while
  measure measures whole string (centred long strings misalign/truncate).
- **`blurGlassChain`** (`4438, 4488`): `downLevels`/`gaussIters` unbounded
  (latent OOB past `[4]` arrays), scissor state not saved, `ensureFbo` records
  size before completeness so failed size never retried.
- **Startup prefetch** (`603-622`): cache `.list` files read unbounded, no
  regular-file/`O_NOFOLLOW` check (mitigated by `/data/system` trust).
- **DSi scanline loops** (`1445+, 1687+, 1811+`): no `scale>0` guard;
  degenerate rect ⇒ infinite `yy+=0` loop.
- **Top X/Y legend live during language picker** (`4226-4227`): `mPs3LangActive`
  missing from modal set; touch zones inject BTN_NORTH/WEST into picker.
- **`drawTextGlow` doesn't flush solid batch** (`5492ff` vs `drawText:5320`):
  pending solids can flush over glow.
- **Bottom ring viewport** (`6440`) uses primary size, not secondary; clipped/
  scaled on unequal panels.
- **Perf**: ~300 unbatched `drawQuad`/frame in carousel chrome (`3096-3145`,
  `3243`); per-frame `property_get` in hot path despite serial-cache idiom
  elsewhere in file.

## Extensions of prior PR #160 findings

- Unbounded PNG decode (`163-199, 269-273, 324-327`): `width*height*4` is
  signed-int arithmetic before `resize` (UB on overflow); `bad_alloc` throws
  through the `setjmp` frame ⇒ terminate, not `return false`; `png_error`
  longjmp skips `rows` destructor (leak per failed decode).
- Shader-param meta sinks here: `snprintf("%.*f", mPs3DlgSldScale, v)` unbounded
  scale (`1923, 1932`); `(int)lroundf(range/stepV)` UB on tiny step;
  `ndsSliderTouchSet` passes NaN through clamps into live shader params
  (`1052-1062`).
- Synopsis rewrap: dialog body copied/wrapped/measured every frame
  (`2125-2151`); single huge word measured/drawn whole.

## Refactors, leverage order

1. Gate launch before dispatch in `ndsNavSelect`; render TU shouldn't mutate
   launch state.
2. Delete or seam `overlayCapture*` + `DrasticRunner.h` include; shared TU
   shouldn't carry SF capture.
3. Band-clip background fills, or single backdrop pass in `renderNds`.
4. One checked `makeCurrentOrBail` helper for all secondary/CC/HUD paths.
5. RAII pass-state for `render()`; unify secondary theme dispatch.
6. Shared capped icon/texture creation (POT/mipmap/params) used by all loaders.
7. Cache keys include every input (face/frac/mode); byte caps on text caches.
8. Watchdog enrolled in worker-exit; screenshot path confined to fixed dir.

## Checked and cleared

Icon index bounds; fixed icon paths; PNG transform set; memory-PNG bounds;
box downscale; solid-batch capacity; touch step/tap/scroll revalidation;
scrollbar clamps; picker/submenu selection clamps; capture-arg defaults
(RGBA8888, secure/protected off); per-thread `setpriority`; font adoption
ownership; dialog touch-zone blocking and >3-option routing; carousel item
lifetimes; fanart async race; effect FBO save/restore and rotation UVs;
atlas pack/recycle generation; text batch bounds; bidi caps; HUD level clamping;
scissor transform; blur ping-pong; CC indexing guards; page-slide clamp;
text-menu bounds; ring lag/fence ordering; screenshot serial cache; watchdog
exemption intent; alpha-masked clears consistent across paths.

## Gaps

No device run; Linux conclusions from code/test contracts. Dedupe against the
file-by-file ledger was by report text, not re-derived. SF/gammapad/`sys.*` ACLs
outside tree.
