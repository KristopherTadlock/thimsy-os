# Adversarial review: `nano/NanoMenuPS3Icons.cpp`

Reviewed at queue base `373eaef6` (1,455 lines). Byte-identical blob
(`6a8c7d990899`) at current linux-next `975da983` and on PR #164
(`af0ddc04`, doesn't touch it), so every finding stands at tip. Review
only — no fixes. Static review; no code executed, no device run.
Deduped against prior PR #160 reports; extensions marked.

## Architecture verdict

`[core]` (`nano/build/sources.txt:52`) and honestly shared in form —
zero `#if`, platform contract is "the filesystem looks like Android"
(`/data/system/...` override then `/system/etc/...`, emulated on Linux
by symlink). But it is five unrelated subsystems in one TU — glass
shader/draw, icon-ref resolution, the album/photo/wallpaper art
worker, DSi sprites, procedural icons — sharing only
`uploadRGBA`/`artDownscaleRGBA`, which is also why the stb_image
implementation lives here. Recurring classes: identity-free async
results, one-way failure latches beside retry-every-frame loaders,
and unbounded caches that the low-memory park doesn't know about. No
compiled test links the TU (see Tests).

## Medium-high

1. **`decodeRGBA` has no dimension/decoded-byte cap, decodes
   synchronously on the render thread, and retains the result at
   full resolution** *(extension of PS3Menu M10 — new reachability)*.
   `NanoMenuPS3Icons.cpp:199-247` (alloc `:234`), callers
   `:891-948,467-535,1170-1229`. M10 covered the PS3Menu loaders;
   this TU adds: (a) `file:` refs reach it from user-imported icons
   copied verbatim from card/share with only a magic-byte check
   (`NanoMenuPS3IconGrid.cpp:211-264`); (b) decode is synchronous in
   menu-build/draw paths, so a highly-compressed 20000×20000 PNG is
   a multi-GB `out->resize` → uncaught `bad_alloc` through the
   `setjmp` frame, or a render-thread stall past the watchdog, on
   the 1 GB unit; (c) even a merely large icon (4096²) uploads
   full-res with mipmaps (`:1223`, ~64 MB GPU) and is kept forever
   in `mPs3IconRefCache` — `bevelFromRGBA`'s panel cap (`:958`)
   bounds only the bevel, after full decode + upload.
   `ndsFrameTexAccented` additionally retains decoded base pixels
   for process life (`mNdsFrameBasePx`, never freed) and sorts a
   per-texel hue vector (`:417-424`). Fix seam is the already-filed
   shared capped decode; cap before allocation, downscale before
   upload, contain `bad_alloc`.

## Medium

2. **Art-worker results carry no identity/generation; stale results
   clobber current wallpaper, album, and track art.**
   `:721-728,798-838,852-855`. `MpArtResult` has only the pending
   key/`ti`/`photoIdx`/`wpSlot`; no invalidation point cancels
   queued/in-flight jobs. Wallpaper (worst): share wallpaper A
   decoding, user picks local B (installed synchronously,
   `mWpPathTop=B`); A's late drain deletes B's texture, installs A,
   leaves path B — the reload check `np == curPath && tex != 0`
   never repairs it, wrong wallpaper for the session; if A fails,
   drain clears B's path. Album: `mpClearAlbumArt()` on rescan
   (whose purpose is letting a share-blip `0` retry) doesn't cancel
   pending jobs, so the pre-rescan result — including failure `0` —
   drains back into the cleared cache as resolved. Track: identity
   is bare index `ti`; rescan/delete shifting a different track
   onto the index installs the old cover indefinitely
   (`ti == mMpArtTi` latch), and duplicate-file tracks queue
   nothing (pending key is the path) then drop the result, leaving
   placeholder forever. Photo-cover instance already filed (Photos
   #10); wallpaper/album/track are new.

3. **`mpDrainAlbumArt()` runs only on the XMB path; share
   wallpapers never install in DSi/Minima/ES-DE.** `:789`, sole
   caller `NanoMenuPS3Menu.cpp:8219`.
   `loadWallpaperTextures()` queues `/mnt/shares/` wallpapers on
   every theme, but DSi/Minima/ES-DE homes skip `renderPs3Xmb()`, so
   the decode sits in `mMpArtDone` uninstalled (pending key blocks
   re-queue) until an XMB-routed screen is visited. Undrained
   results accumulate pixel buffers (2048² wallpaper = 16 MiB each,
   one per change), then the first XMB frame uploads the backlog at
   once (finding 8). `vidReapDying()` is explicitly driven on both
   themes for exactly this reason; the art drain wasn't.

4. **Two format facades: JPEG icon imports and `.webp` album covers
   can never display; album resolution tries exactly one
   candidate.** `:648-704,1210-1218`. Import accepts PNG *or JPEG*
   and copies verbatim to `<id>.png`
   (`NanoMenuPS3IconGrid.cpp:215-232`), but `resolveSystemIcon`
   decodes `file:` with libpng only — every imported JPEG silently
   becomes the generic cartridge, failure-cached, despite the UI
   promising "PNG/JPG" (the stb decoder in this TU could read it).
   `isArtExt` accepts `.webp` (`:680`) but stb is JPEG/PNG/BMP
   only, so `folder.webp` wins ranking, fails, and a valid
   `cover.jpg` beside it is never tried; same for a corrupt
   top-ranked cover shadowing a good lower-ranked one — only the
   single best candidate is attempted before ID3 fallback.

5. **One-shot latches and permanent negative caches make transient
   failures session-permanent.** `initGlassIcons` `:274-276,327-332`:
   `mIconGlassTried` latches before compile, so a transient
   shader/link failure disables glass for the process; missing
   `icon_amb.png`/`texenv.png` still sets `mIconGlassReady=true`
   with texture 0 bound forever (`:1346-1347`), no retry if `/data`
   mounts late. Same pattern: `nmapForIcon` caches 0 (`:916`),
   `mpIcon`/`vidIcon` cache 0 (`:479,508`), `resolveSystemIcon`
   caches the fallback pair (`:1215-1221`). First XMB build before
   storage is ready, or pushing a dev-override asset after first
   draw (an explicitly supported workflow in every loader), leaves
   icons blank/fallback until restart; nmap-only items vanish
   entirely when glass latched off (callers' flat fallback needs
   `iconTex`).

6. **Unbounded caches escape the low-memory GPU park.**
   `:837,843-855,1223-1225`; `NanoMenuOverlay.cpp:1886-1988`.
   `mMpAlbumArt` retains one ~256 KiB texture per album ever
   browsed (eviction only on rescan; a few hundred albums ≈ 100 MB
   GPU), `mPs3IconRefCache` retains full-res user icons per ref
   with no eviction. `overlayGpuPark()` drops nmaps/bevels/ref
   cache/app icons but not `mMpAlbumArt`, `mPhotoCoverCache`,
   `mMpIconCache`, `mVidIconCache`, `mMpJacketTex`, heart/wifi,
   glass amb/env, or `mNdsFrameTexAccent` + retained base pixels —
   on the 1 GB device park exists for, browsing Music/Photos first
   defeats much of the working-set drop. `overlayGpuUnpark()`
   calling `initGlassIcons()` is a no-op given finding 5's latch,
   reading as rebuild coverage that isn't there.

## Medium-low

7. **`artDownscaleRGBA` signed-overflow → OOB read on
   extreme-aspect icons.** `:538-556,958-965`. Box coordinates in
   `int` (`sx0 = x * sw / dw`); bevel caps destination (~256) not
   source. A 10,000,000×4 strip PNG (160 MB decoded, survives on
   3–8 GB units) hits `255 × 10⁷ > INT_MAX` — UB, negative `sx0`,
   reads before `src`. Album caller is safe (4 MP cap). `int64_t`
   coordinates, ideally with finding 1's cap.

8. **Drain uploads the entire backlog in one frame; single worker
   head-of-line blocks and joins unboundedly.** `:706-767,789-840`.
   `mpDrainAlbumArt` swaps all of `mMpArtDone` and uploads every
   result plus a `photoWriteCoverCache` write per photo cover in
   one render frame — after any undrained period (finding 3, video,
   parked overlay) that's the watchdog stall the worker exists to
   prevent. Album/photo/wallpaper share one thread doing unbounded
   blocking share I/O with no timeout/cancellation; one dead share
   stalls all art, and `mpStopArtWorker` `join()`s it from
   `~NanoMenu` — shutdown hangs as long as the network call does.
   (Queue unboundedness itself deduped: stb F8 / Photos #16.)

9. **Opposite failure mode: two loaders retry file I/O every
   frame.** `mpJacket` `:523-534` never negative-caches (caller is
   the Now-Playing draw) and `ndsFrameTexAccented` `:402-410`
   re-attempts both path decodes per call while base pixels are
   empty (caller is the DSi frame draw). Missing/corrupt asset =
   two opens + decode attempts per frame indefinitely, contradicting
   the negative-cache discipline sibling loaders document.
   Inconsistent failure policy within one file is the smell; pick
   negative-cache with a generation/park reset (finding 5).

## Low

10. **`uploadRGBA` never checks GL success** (`:249-269`): a
    20000×4 icon exceeds `GL_MAX_TEXTURE_SIZE`, `glTexImage2D`
    fails, nonzero incomplete texture cached as success forever
    (black flat icon; capped bevel still works, glass and flat
    disagree). POT mipmap guard itself is correct.
11. **Lost-wakeup race in `mpStopArtWorker`** (`:712-717,761-767`):
    quit stored + notified without holding `mMpArtLock`; notify
    between predicate check and blocking loses the wakeup,
    `join()` hangs in `~NanoMenu`. Also `mMpArtQuit` never reset —
    any future stop/start spawns a worker that exits immediately,
    wedging all requests in the pending set.
12. **Glass uniform cache assumes `renderPs3Xmb` ran this pass**
    (`:1355-1369`): re-armed only by XMB/icon-grid, but gamepad
    test/calib draw glass icons in every theme; orientation change
    since last XMB draw renders gamepad buttons with stale
    `uRotation` while other programs are correct.
13. **Icon-ref grammar unvalidated at the decode seam**
    (`:1165-1241`): `retroarch:`/`core:` names interpolated
    unsanitised (`../` traverses), `file:` arbitrary absolute path
    read as root, `builtin:` `atoi` overflow UB, `path[512]`
    truncation into a different path. Contained today by
    producer-side checks, but device `nano_systems.json` iconRef is
    loaded unvalidated, so any other writer gets arbitrary-PNG
    read + finding 1. `core:` has no in-tree writer — dead grammar
    or external contract, worth deciding. `resolveSystemIcon` also
    rejects `builtin:18..20` though table/bevel support 21.
14. **Half-res glass scratch unclamped, grow-only** (`:1262-1288`):
    size from caller `w/h`, no panel clamp, `(int)(w*0.5f)` UB on
    NaN; bogus huge rect attempts huge FBO and retains it. Path is
    currently dead (`mIconsHalfActive` forced false).
15. **Partial-failure leaks in procedural icons**
    (`:1035-1100`): heart/wifi guards check one texture of each
    set; partial GL failure re-uploads overwriting survivors
    without delete (per-call leak in exactly the OOM case), or
    never retries the nmap.

## Tests

No direct test references this TU or any of its functions — zero
hits under `nano/test/`, `tests/`, `.github/`. CI is compile-and-
smoke only: `[core]` puts it in the CMake Linux program and
`nano-headless`, but headless runs on the GL stub where shaders
always compile, programs always link, FBOs always complete, and
`glReadPixels` returns zeros — glass shader, scratch FBO, and every
upload-failure path are structurally incapable of failing in CI. No
scenario exercises icons/music/photo/wallpaper. The pure logic
(`angleLight`, HSV helpers `:368-388`, `artDownscaleRGBA`, bevel
`:950-1028`, cover-stem ranking, `uiIconName`) is file-local and
untestable as-is; a hue-rotation or bevel-sign regression — the
exact bug class the comments at `:411-416` describe fixing — has no
regression net.

## Deduped (not re-raised)

Album-art 4 MP cap TOCTOU + ancillary-chunk stall (stb F5); art
queue unbounded/no priority/pending-key collisions across job types
(stb F8, Photos #16); photo-cover stale drain (Photos #10);
icon-ref cache erase-without-delete leak on re-import (NanoMenu.h
review); stb implementation living in this TU (stb architecture
verdict); `uploadRGBA` POT guard already credited (Render review).

## Checked and cleared

PNG transform set (palette/gray/tRNS/16-bit/interlace → RGBA8),
in-memory reader bounds, signature checks and cleanup on the
longjmp path; bevel blur/normal maths and destination cap;
procedural heart/wifi/gamepad geometry and aspect clamps; negative
caching in `mpIcon`/`vidIcon`/`nmapForIcon`/`bevelForIconIdx`;
worker does no GL, jobs copy strings, pending erased before upload,
basic stale-track guard present; album single-listing resolution
and stem ranking; `drawGlassIcon` UV clamps, `nz` guard, attrib/
blend/active-texture restoration, shader/link failure cleanup;
HSV helpers and median-hue accent re-tint; card-supplied iconRefs
restricted producer-side; `uiIconTexForIcon` uncached internally
but caller caches including 0.

## Refactors, leverage order

1. One shared capped image-decode seam (`NanoImageDecode`) for stb
   + `decodeRGBA` with side/pixel caps, downscale-to-cap,
   `bad_alloc` containment — closes finding 1 and the M10 class in
   one place; route `file:` JPEGs through it (finding 4).
2. Generation-stamp art jobs/results (path + generation bumped by
   clear/rescan/wallpaper-change); drain on every theme with a
   per-frame budget (findings 2, 3, 8).
3. Cache registry: one list of GL caches with park/evict policy and
   negative-cache generation reset, replacing the hand-maintained
   park list (findings 5, 6, 9).
4. Split the TU by subsystem (glass, icon refs, art worker, DSi
   sprites, procedural); asset-root seam (`nanoplat::assetPath`)
   instead of ~10 open-coded `/data`-then-`/system` pairs; dedupe
   `mpIcon`/`vidIcon` twins and HSV/downscale copies.
5. Extract pure logic (bevel, HSV, downscale, stem ranking) behind
   a header with unit tests.

## Gaps

Static only: no code executed, no device/host run, no crafted-icon
or share PoC; GL-stub CI behaviour and park/cache contents read
from source; dedupe by prior report text.
