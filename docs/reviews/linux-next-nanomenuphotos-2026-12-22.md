# Adversarial review: `nano/NanoMenuPhotos.cpp` (3,037 lines)

Reviewed 2026-12-22 at queue base `373eaef6`. The file is byte-identical at
current linux-next `8fabee35` (zero diff). PR #164 (`remove/drastic-runner`,
`af0ddc04`) touches only 3 comment lines (`:1002,1039,1139`); no finding is in
removed code. Review only; no fixes. Deduped against PR #160: prior reports
never mention this file. Extensions of known classes (500 s `mEffectTime`
wrap, automatic untrusted-media decode, stale scan publish, 91-char property
truncation, index identity, chooser geometry) are flagged as extensions, not
recounted as new classes.

Method: full read in four slices plus `NanoMenu.h` photo state, callers in
PS3Menu/Input/Search/Video, the Linux `AImageDecoder` shim, and `NanoJson`.
No device/host run, no code executed, no crafted-image PoC; sizes computed
from the code.

## Architecture verdict

One god-object TU, 109 `NanoMenu::` methods: image decode/thumb cache +
music embedded art + video icons (`:102-477`, cross-domain because they share
file-static cache helpers), library config/scan/groups (`:478-999`),
banner/grid (`:999-1655`), viewer/decode worker/panel (`:1656-2530`),
wallpaper/playlists/multi-select (`:2415-3037`). `[core]` at
`nano/build/sources.txt:93`, matching `Android.bp:121`, but Android-shaped
throughout: direct `AImageDecoder`, `/data/system/nano_photo.json`,
`/data/system/nano_thumb_cache`, `sys.boot_completed`, default roots
`/storage/emulated/0/{DCIM,Pictures}`. Linux runs it via compat
decoder/property/path emulation, not a photo seam. Photo/music/video scan,
config, and cache logic are triplicated with divergent caps. Identity is
bare vector indices into mutable `mPhotos` with no library generation.
No direct unit or host-scenario test covers this TU; coverage is
compile-only. Metadata model cannot support advertised modes: `PhotoItem`
(`NanoMenu.h:6185-6193`) has no album and no EXIF date.

## High

1. **Centre-crop decode: extreme aspect ratio → multi-GB allocation/abort;
   ignored decoder errors persist uninitialized heap rows** (`:156-182`).
   `photoDecodeCropRGBACpu` scales so the short side is `S`, no cap on long
   side or intermediate pixels: `tw = S*sw/sh`. A crafted `65535×1` image at
   cover `S=160` requests ~6.7 GB; at wallpaper `S=2048` ~1 TB. Uncaught
   `bad_alloc` in the worker aborts the privileged UI. Group covers queue
   automatically when the Photo column is focused (`:1257`), so merely
   focusing Photo with such an image first in a group triggers it.
   Separately `AImageDecoder_setTargetSize`/`setCrop` returns are ignored
   (`:171-174`) while copy geometry assumes success: an animated GIF/WebP
   (cannot be scaled, shim `imagedecoder.cpp:2136-2148`) decodes fewer rows
   than the buffer, and uninitialized heap rows are displayed and written to
   the 0644 disk cache. Fix: crop in source coordinates or cap intermediate
   pixels/aspect; check every setter and verify output geometry.

2. **Automatic mass decode of untrusted images, no budget** (`:78-87,
   102-152,625-630,683-760`). Focusing Photo — or global search — scans
   `DCIM`/`Pictures`/imported folders/shares, probes every new image, then
   warm-decodes every cache-missing image at 256 px (4 ms throttle, no
   cancellation on leaving Photo/launching a game). No file-size,
   source-pixel, count, or time budget; on Linux the shim reads the whole
   file (1 GiB cap) even to probe dims, and PNG/GIF decode at native size
   internally (67 MP ≈ 256 MB RGBA) despite a 256 px target. Failures have
   no negative cache and retry every scan. Extends the stb-image/Video
   automatic-decode findings: here it is library-wide on focus.

3. **Detached scan thread: unsynchronized snapshot, stale publish, no
   lifetime join** (`:675-688,741-774`; `NanoMenu.h:6331-6335`).
   `photoScanAsync` detaches capturing `this`; worker copies
   `mPhotoFolders`/`mPhotos` and reads `mPhotoCfgVersion` unsynchronized
   while render thread mutates them; flags are plain bools (header review).
   Destructor joins the viewer decode worker but never this thread
   (`NanoMenu.cpp:341-408`): handoff can destroy `NanoMenu` mid-scan —
   data race/UAF. Extensions: `mPhotoScanRunning=false` is set before the
   warm/GC phase (`:746-760`), so a second scan, config reload, and old
   warm/GC run concurrently (same-`.tmp` writes, GC unlinking active
   files); add/remove-folder or Refresh during a scan is dropped, not
   queued (`:633-636,675-680`, callers `:820-840`), stale results publish
   and persist — removed-folder photos resurrect.

4. **500 s `mEffectTime` wrap permanently stalls slideshow, sticks
   transitions** (extends Video wrap class; `mEffectTime=fmod(boottime,500)`).
   Slideshow deadline `mEffectTime*1000+ms` (`:1849,2288-2289,2870`) set
   across the boundary can never be reached — any slideshow freezes within
   ~8 minutes until pause/play. Slide/Fade `tp` (`:1931`) has no lower
   clamp: stepping in the last 0.65 s makes `tp` hugely negative forever,
   transition never clears, easing explodes. Same shape: drag-settle
   (`:1940`), panel close (`:2030`, `:2417-2419` — Back consumed forever by
   a no-op close, escape only via touch), transient message (`:2043-2044`,
   `:2553`), Display-Mode pill (`:2033,2296`), banner (`:999-1018` —
   invisible, dirty every frame, ~500 s), grid focus (`:1504-1510` —
   scale ~±8×10⁹, never clears), panel focus tween (`:2444-2448`).
   Fix once: monotonic deadlines / clamped elapsed.

## Medium-high

5. **`mtime` nanoseconds destroyed by JSON serialization** (`:515-526,
   553-563,717-724,751-757`). Stored as JSON double ≈1.76e18; `NanoJson`
   prints ≥1e15 with `%.6g`, rounding to ~1e13 ns granularity. After
   restart loaded `mtime` never equals the file's: every photo re-probed
   every boot, grid/cover lookups use a different thumb-cache key than the
   warm pass, duplicate blobs. Incremental scan defeated by its own
   persistence format. Store sec/nsec split or exact integers; bump
   `kPhotoMetaVersion`.

6. **Render-thread thumbnail decode; corrupt cache bypasses the budget**
   (`:1192-1210`, batch `:1601-1612`). Grid allows 8 "fast" + 2 "cold" per
   frame, but "fast" is only `access(F_OK)`: a corrupt cache file falls
   through to full source decode, so up to 10 cold decodes/frame, unbounded
   time (share/large image) against the render watchdog the cover path
   explicitly avoids (`:1264-1269`). Cache reader accepts 4096×4096
   (`:244-267`) though thumbs ≤256 px: planted blob → 33 MB read/upload on
   render thread. Viewer/wallpaper fallback calls `photoThumb()` outside
   any budget. Also synchronous 2048 px wallpaper decode on confirm
   (`:2682`), including share paths the loader worker was built to avoid.

7. **Decode worker: no negative cache, no stale pruning** (`:1656-1665,
   1704,1743-1760`). Corrupt/truncated/deleted photo (scanner admits files
   even when probe fails) re-decodes continuously at frame rate on the
   worker. Rapid stepping enqueues ~2N requests; stale neighbours decode
   FIFO at 1920 px and are evicted the frame they upload. `openPhotoViewer`
   bumps generation but doesn't clear queue/in-flight, suppressing
   re-requests from the prior session.

8. **Aborting the wallpaper picker leaves `mWpPickTarget` armed**
   (`:2690,2704` set; `closePhotoGrid():1343-1346` clears only
   `mWpVideoPick`). Next normal photo selection drops into the crop frame
   and confirming sets wallpaper on the stale target (possibly bottom
   panel), turns wave off, closes viewer+grid (`:2643-2646`).

9. **Wallpaper paths ≥92 bytes silently don't persist; success reported**
   (`:2658` ignores `property_set` return; both Android and Linux shim
   refuse ≥92 bytes). Nested SD/share paths easily exceed 91 chars: live
   decode masks it, "The wallpaper has been set." shows, reboot restores
   old wallpaper — while wave-off did persist, so user loses both. Extends
   PS3Menu 91-char finding to a new sink. Same false-success on decode
   failure (`:2683`).

## Medium

10. **Index-keyed caches/viewer, no generation** (`:1192-1210,1251-1292`;
    drain `:763-773`; delete `NanoMenuPS3Menu.cpp:13593-13603`; reload
    `NanoMenu.cpp:6209-6213`). Scan drain frees covers, not thumbs.
    Delete erases from `mPhotos` shifting indices, frees neither cache:
    wrong photo's cover or cached failure shown. External reload replaces
    `mPhotos` freeing neither. `photoFreeCovers()` doesn't cancel queued
    art jobs; old-library results drain into new indices. Negative results
    cached indefinitely. Viewer/grid indices likewise unremapped;
    unchecked derefs at `:1622,2064,2096,2320-2321` (settled-root gate
    mostly protects active viewer; exit-fade retention `:1795-1802` is the
    window). Latent unchecked sites also `:2506,2597,2637,3002`.

11. **Thumb-cache integrity** (`:205-266,281-284,751-760`): predictable
    shared `<hash>.ntc.tmp`, `O_TRUNC`, no `O_EXCL`/`O_NOFOLLOW`/fsync —
    concurrent writers/power loss rename torn blobs; existence treated as
    validity by warm pass and `videoIconExists`, so torn blobs never
    repair. Key material truncated at 1200 bytes (`:214-220`): long paths
    lose `mtime|size`, collide, wrong/stale thumbnail served.

12. **World-readable metadata/thumbnails; `.nomedia` ignored; symlink
    escape** (`:205-242,577-591,641-662`). Cache dir 0755, blobs and
    `nano_photo.json` 0644: thumbnails, paths, playlists exposed to any
    local uid/game on Linux. Scanner ignores `.nomedia`. `stat` follows
    symlinks, no canonicalization/visited set: symlinked dir escapes scan
    root, branching cycles blow up to depth cap, alias duplicates
    re-decoded. Sibling of Video symlink finding, extended to thumbnail
    copying and `.nomedia`.

13. **Config load/save unbounded, unvalidated, lost-update races**
    (`:478-595`). Whole file read unbounded on render thread; unbounded
    arrays, no dedupe/validation; `sz`/`mtime`/`version` direct
    double→int casts (UB for huge/non-finite). Deleted/emptied file:
    load returns without clearing vectors and no load-error, next save
    resurrects deleted library. Unknown fields/future version silently
    dropped/downgraded. Stamp sampled after read (`:492-495`) and mirror
    race on save (`:589-594`): concurrent rename → reload never fires.
    Fixed shared `.tmp`, fsync/close errors ignored, no directory fsync,
    whole config rewritten+fsynced on render thread after every scan even
    unchanged. Playlist ops inherit this: `savePhotoConfig()` void,
    refuses on load-error, callers still toast "Added to the playlist"
    (`:2732-2770,2816,2822`); every op fsyncs whole library on input
    thread, create-then-add twice.

14. **Scanner no entry budget; hung share wedges state** (`:641-713,
    675-691`). No file/dir count cap; no timeout/cancellation — dead share
    blocks detached thread indefinitely with `mPhotoScanRunning=true`,
    blocking reload and making Refresh a no-op. Depth >8 silently
    truncated. Partial-mount publish is the Video sibling; here it also
    orphans playlist entries.

15. **Grouping facades and ambiguous identity** (`:718-733,881-949`).
    "By Album" always one group "Unknown" with every photo (`:892`) —
    group delete on that row targets the whole library. "Film Date" is
    file mtime, not EXIF; copying changes grouping; EXIF panel "Date
    taken" likewise mtime. Folder view groups by full path, labels only
    basename: `/a/2024` vs `/b/2024` indistinguishable, including before
    destructive actions. Invalid months clamped to Jan/Dec. Folder counts
    raw-prefix (`/photos` counts `/photos2`), O(folders×photos) per
    rebuild (extends Video prefix count).

16. **Cover cache/queue unbounded; thumb eviction wrong metric**
    (`:1213-1230,1251-1287`). Cover cache no cap/eviction (~100 KB GPU per
    group, thousands of folders). Cover jobs FIFO into shared art worker,
    no cap/priority/cancellation; pending key is raw path in music
    namespace, collisions suppress queueing. Thumb eviction (cap 64) by
    photo-index distance, not grid position: visible thumbs evicted,
    re-decoded every frame. Multi-select eviction centred on frozen grid
    cursor, not multi cursor (`:3000-3009`): same re-decode loop.
    Viewer fallback inserts thumbs with no eviction at all (`:1868`;
    eviction only on grid path `:1612`), accumulating per photo.

17. **Crop/trim selector is a facade** (`:2581-2648`). Fixed 16:9 frame,
    no input moves/zooms it (`mPvWpZoom` only reset to 1.0), confirm
    ignores frame and cover-fills whole file at panel aspect — different
    from preview. Trimming confirm writes nothing, shows "The image has
    been trimmed."

18. **Control-panel facades** (`:2267-2296`): Display Mode toggles a name
    never consulted ("Zoom" = identical fit; pill % against fixed
    1920×1080, not panel); Slideshow Style never read; Repeat never read
    (`pvStep` always wraps, slideshow never ends). Dead state:
    `mPvHintUntil`, `pvPanelUi()`/`mPvPanelTouch`, `mPvPanning`,
    `kPvTexCap`. Print silently closes panel (`:2318`).

19. **Add-to-playlist chooser unbounded geometry** (`:2834-2835`): no
    clamp/truncate/scroll; ~15 playlists exceed screen height, selection
    wraps to invisible rows; long name (256-byte OSK) makes panel wider
    than screen. Photo instance of Video chooser class; three copies
    (music/video/photo).

## Medium-low / low

- Animated/BMP indexed but cannot thumbnail/view; AVIF excluded
  (`:78-87,125-152,314-389`): scaled decode rejected for animated, ignored
  setter failure fails large GIFs, retried every scan; BMP unsupported by
  Linux shim; AVIF supported but not listed.
- ID3 APIC parser (`:393-473`): single `read()` (short read on share
  fails), extended-header/unsync flags ignored, v2.2 parsed as v2.3,
  first-APIC-only (icon/linked shadows front cover), dead duplicate
  `musicEmbeddedArt` with divergent 30 MB cap. Bounds checked.
- Native-size decode + unchecked GL upload (`:188-198,244-266,304-310`,
  caller `:2128-2131`): `maxDim<=0` native ×2 copies; viewer icons decode
  override PNG at full size on render thread; no `GL_MAX_TEXTURE_SIZE`/
  `glGetError` check, incomplete texture cached as success (permanent
  black).
- Modal gating gaps: L1/R1/Triangle act on `mPvActive` alone
  (`NanoMenuInput.cpp:4297,4349,4397`), stepping under wallpaper/trim/
  chooser; slideshow auto-advance ignores panel/submenu/info.
- Sort wrong for ordinary names (`:935-949`): length-first, `Zoo` before
  `Apple`; group order encounter-order after photo sort; sort-apply
  doesn't reset scroll (`:962-968` vs `:1517-1522`), cursor off-screen.
- Banner marquee byte-based/quadratic, splits UTF-8 (`:1140-1158`); grid
  title unbounded/untruncated, passed through `trDyn()` (`:1495`);
  thumbnails stretched 16:9, `mPhotoThumbAR` written never read.
- Folder add/remove persistence failure silent (`:820-840`); whole-library
  serialize+fsync synchronous from input path.
- Picker grids stale snapshots, never refresh while open (`:2689-2711`);
  first-ever open during scan shows empty grid.
- Playlist nits: duplicate/whitespace names, count includes missing
  files grid then skips, deleted photos never scrubbed (recreated path
  rejoins), O(playlist×library) build.
- Dead `photoMultiOpen(mode)` copy mode — render/activate always delete,
  latent destructive trap (`:2877-2886`).
- Failed probe (`w=h=0`) cached on mtime match alone, size not in reuse
  check (`:721-734`); `ensureThumbCacheDir` latches ready even if mkdir
  fails (`:207-213`); image opens follow symlinks, no
  `O_NONBLOCK`/`O_CLOEXEC` — FIFO swap blocks open indefinitely
  (`:107,127,157,395,438`); cache single-`read()` short-read failures;
  GC deletes any regular file oldest-first including active `.tmp`
  (video-icon deletion already reported, not recounted).
- Per-frame draw cost: panel ~209 `drawIconTex`/frame + fresh options
  vector (`:2507-2508`); multi names untruncated under side buttons.

## Refactors in leverage order

1. Bounded decode boundary: cap intermediate pixels/aspect, check decoder
   setters, per-file byte/pixel caps, header-only probe, negative caching,
   scan/warm budgets + cancellation — ideally sandboxed media helper
   (shared with Video).
2. Photo-library generation + identity by path: caches, art jobs, grid,
   viewer, multi all keyed/invalidated in one place; snapshot scan inputs
   under lock, queue follow-up scan on mutation, join scan thread.
3. Monotonic time for all animation/deadline state (one fix, many sites).
4. Split TU: decode/cache (move music-art/video-icon helpers out),
   `PhotoLibrary` config/scan/groups, grid, viewer/panel,
   wallpaper/playlists/multi. Explicit viewer-mode enum + picker session
   token instead of bool soup. One shared media chooser/panel/multi-select
   for music/video/photo.
5. Persistence: exact mtime, validated/capped config, unique tmp + dir
   fsync, save-on-change, `bool` save with toast/rollback, 0700/0600,
   honor `.nomedia`, canonicalize scan roots. Wallpaper as service:
   length-safe persistence, async decode, stored crop rect.
6. Implement or remove facades (album, EXIF date, crop/trim, display
   mode, slideshow style, repeat). Pure-logic unit tests: playlist ops,
   chooser layout, wallpaper persistence, eviction, grouping/sort.

## Checked / cleared

- ID3 frame/APIC bounds checked, tag caps present, no OOB.
- Cache read validates magic/dims and full payload; write validates dims,
  unlinks tmp on failure. Config corrupt path blocks clobbering saves;
  write loop/rename correct in isolation.
- Decode fd/decoder cleanup all paths; stride geometry correct when
  setters succeed; `maxDim>0` bounds output.
- Scanner depth cap, hidden skip, regular-file/nonzero checks, exact-path
  dedupe, total-empty anti-wipe guard. `sys.boot_completed` faked on
  Linux, not a dead-end.
- Viewer decode worker threading: queue/mutex/atomics + copied path only,
  GL upload on render thread, joined in destructor. `pvStep` temporary
  lifetime correct. Rotation/pan/pinch/panel navigation bounds check out.
- Delete identity pins paths before confirm, default Cancel, indices
  checked collecting. Touch layering correctly ordered, lambdas recheck
  state. Format strings safe (`format_arg`, placeholder-checked i18n).
- Sort comparator is a valid strict weak ordering (no UB); month index
  clamped; group/sort setters validate range; metadata never a printf
  format.
- No EXIF parser in this TU, hence no EXIF memory-safety issue; stb JPEG
  CVEs do not apply to this `AImageDecoder` path. EXIF overlay is honest
  placeholdering except "Date taken" label.

## Gaps

No device/host run, no code executed, no crafted-image PoC (allocation sizes
computed), prop/SELinux ACLs not in repo, dedupe by report text.
