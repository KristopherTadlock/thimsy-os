# Adversarial review: `nano/NanoVideo.cpp`

Reviewed at queue base `373eaef6` (1,387 lines; header 287). Byte-identical
at current linux-next `975da983` and on PR #164 (`af0ddc04`, doesn't touch
it), so every finding stands at tip. Review only — no fixes. Static review;
no code executed, no device run. Deduped against the `ndk_media_ffmpeg`
review (stop/delete freeing codec buffers cross-thread, extractor
EOS/truncation, seek-landing desync, dimension caps), the `NanoMenuVideo`
review (`mEffectTime` wrap, auto-probe root decode, chapter-precache modal)
and the decoder-cap reviews; extensions marked.

## Architecture verdict

`[core]` (`nano/build/sources.txt:94`, zero platform `#ifdef`) by deliberate
design CU-MEDIA-CORE-1: Linux re-implements the Android NDK/libgui surface
(`AMedia*`, `GLConsumer`, `Surface`, `AImageReader`) behind identical
signatures so this file needs no edit. The decode/pacing/watchdog machinery
is battle-hardened against real vendor-codec pathologies (Allwinner
cold-start wedge, Rockchip pool leak, Matroska seek bug) and the async
open/teardown split is carefully ordered. The weaknesses are the seam
itself — the Android surface leaks through the header to every includer,
firmware device policy is baked into shared logic where its premises invert
on Linux — and a recovery state machine whose budgets and terminal states
don't mean what their comments say. One TU does five jobs (probe, three
open paths, fed queue, decode/pacing/watchdog, GL draw/YUV upload, async
teardown); no compiled test links it.

## High

1. **Rebuild-budget reset defeats the hi-res one-rebuild leak cap;
   intermittent faults rebuild forever.** `:861-865` resets
   `mExtractorRecreate`/`mFedRecreate` to 0 on any output buffer arriving
   <1 s after `lastProgressNs` — but that timestamp is also reset at rebuild
   time (`:902`, `:939`) and on FORMAT_CHANGED (`:878`), so the *first*
   frame from a fresh codec, not a sustained healthy run as the comment
   claims, almost always restores the full budget. This nullifies the
   explicit hi-res guard (`:580-582`: "ONE rebuild… 370 MB leaked in 12
   minutes", ~90 MB pool per rebuild): a 1080p clip that stalls, rebuilds,
   emits one frame, stalls again leaks a pool per cycle, unbounded — and a
   looping wallpaper/preview makes it unattended. Config/size-0/EOS buffers
   count too (`:858-866` runs for any `outIdx>=0`), so a codec emitting
   only config buffers resets budget and stall timer without showing a
   picture. Same shape fed-side: the force-SW progression (`:549`) never
   advances if each rebuild yields one frame, and fed has no hi-res cap at
   all. Repeated FORMAT_CHANGED likewise defers stall detection forever
   (`:871-879` resets progress with no frame produced).

2. **Terminal states are inconsistent: some unrecoverable paths never set
   `mFatal`, and fatal parks wake into retrying a dead codec.**
   Never-primed park (`:736-740`) sets `mEnded` but not `mFatal`; the
   wallpaper owner checks `fatal()` then loops on `ended()`
   (`NanoMenuVideo.cpp:3296,3325`), so an unrecoverable clip is
   seek(0)+play()'d forever — the pool churn the fatal contract
   (`NanoVideo.h:141-143`) exists to prevent. Fed stall exhaustion
   (`:943-952`) sets neither: only the extractor branch parks fatal, fed
   resets the stall timer and drains a dead codec forever (infinite
   buffering, no ended/fatal). Conversely the fatal parks (`:907-910`,
   `:947-950`) wake on seek/flush and retry the same null/dead codec —
   `mFatal` is never cleared anywhere — clearing `mEnded` (`:637`, `:662`)
   before re-parking ~1 s later; the player owner never checks `fatal()`
   and repeat mode seek(0)+play()s on `ended()`, so a fatal clip loops
   seek→fail→ended indefinitely instead of stopping.

3. **clkdbg reads/invokes `mClockFn` and `mClockBasePts` without
   `mClockMx` — data race / potential UAF on the captured audio player.**
   Pacing holds the lock (`:765-774`) and `setClockFn` assigns under it
   (`:494-497`), but the debug block (`:850-855`) does
   `mClockFn ? mClockFn() : -1` and reads `mClockBasePts` unlocked every
   ~2 s. Owners call `setClockFn(nullptr)` precisely to drop the capture
   before freeing audio (`NanoMenuVideo.cpp:2547,2804`,
   `NanoTsDemux.cpp:472`); the unlocked check-then-call can race that
   assignment and destroy the `std::function`/capture mid-invocation. The
   function-local `static sClkDbgNs` (`:850`) is also shared
   unsynchronized across concurrent instances (dying decoder +
   preview/wallpaper overlap during async teardown). A diagnosis log line
   should not be the file's sharpest race.

4. **No compiled test links this TU; every "video" test re-implements its
   call patterns instead.** Absent from `[test-unit]` in `sources.txt` and
   from `nano/build/unit-closure.txt`. The tests that name it exclude it:
   `media_test` (`nano/platform/linux/tests/mk.d/media.mk:30-32`) hand-rolls
   extractor→codec→ImageReader sequences mimicking the fed/YUV paths but
   never executes `openAsyncRun*`/`decodeLoop`/`updateFrame`;
   `mediamime_test` checks only that the backend recognises the MIME/`c2`
   strings this file emits; `stubs_test` constructs a stub
   `GLConsumer`/`Surface` directly; `media_apps_ffmpeg_test` links
   `NanoHls` + backend, not `NanoVideo`. CI compile-and-links it
   (`host-tests.yml:84-88`, `NANO_WITH_MEDIA=ON`, never run) and the
   headless scenarios link the inert stubs with `Cap::MediaPlayback` off,
   so even a scenario opening a video exercises only the failure path.
   Pacing/clock slew (~340 lines), fed queue, recreate/stall watchdog, YUV
   upload, draw fit math and async teardown have zero executable coverage
   on either platform, while test names ("NanoVideo's fed path") read as
   if they cover it.

5. **`[core]` is nominal: the seam is the Android surface itself, leaked
   through the header.** `NanoVideo.h:21-29` includes `<gui/GLConsumer.h>`,
   `<gui/Surface.h>`, five `<media/Ndk*.h>` and `<utils/StrongPointer.h>`,
   and exposes `AMediaFormat*` in the public API (`openFed`/
   `openAsyncRunFed`) plus `sp<GLConsumer>`/`sp<Surface>`/`AImageReader*`
   members. Six TUs include it; `NanoMenu.h:106` forward-declares
   specifically "to keep gui/ headers out", yet `NanoMenuMedia.cpp:43`
   includes it and never references `NanoVideo` again — pure leakage.
   `NanoAudio.h` proves the alternative in-tree: no media headers,
   forward declarations, codec hidden in the .cpp, output through the real
   `nanoplat::get().audio` seam. Video has no `nanoplat` seam; an opaque
   header is also the precondition for ever unit-testing this class against
   a fake codec (finding 4).

## Medium-high

6. **Android device policy baked into shared logic, premises inverting on
   Linux.** SoC string matching on `ro.board.platform`
   (`ums`/`sc98`/`sc99`/`sharkl`, `:49-62`) selects the YUV path;
   hard-coded `c2.android.*.decoder` names (`:534-537`, duplicated
   `:595-598`); Allwinner wedge, Rockchip pool leak, A53 SW limits,
   MatroskaExtractor seek bug, OMX stop blocking; `persist.gammaos.nano.vid.*`
   properties. On Linux `createCodecByName("c2.android…")` is *defined*
   software-only while `createDecoderByType` already does hw→sw fallback
   internally (`ndk_media_ffmpeg.cpp:50-51,1647-1656`), so the recreate
   ladder re-litigates backend policy and the hi-res one-rebuild cap
   rations recovery for a codec2 leak that cannot occur under FFmpeg.
   Worse, the YUV gate: on Linux OES is the good path (dma-buf/`YuvCopy`),
   yet a Linux device whose synthesized `ro.board.platform` matched `ums*`
   would silently route into the CPU-copy YUV path, bypassing
   `GlConsumerLinux` — `imagereader_linux.cpp:19-20` documents the
   assumption "on Linux only with `persist…vid.yuv=1`", which this file
   does not enforce. `Cap::MediaPlayback` exists but is never consulted
   here.

7. **Watchdogs don't account for pause or seek — spurious rebuilds.**
   `lastProgressNs` is not refreshed while paused (`:628-632`) or on
   resume (`play()` `:1266-1270`); the stall check (`:925-926`) requires
   only `mPlaying` *now*, so pausing >7 s (extractor) / >4 s (fed) then
   resuming rebuilds a healthy codec on the first loop iteration without
   immediate output — fed clears the AU queue (`:932`), extractor re-seeks
   (`:607`), A/V desync. Seek/flush reset `queuedAny`/`lastProgressNs`
   (`:638`, `:663`) but not `firstFeedNs`/`inFail`, so the never-primed
   3 s grace (`:722-723`) is already expired on any post-open seek: ~51
   failed input dequeues after a flush rebuilds and drops the seek-target
   AUs. The watchdog also can't distinguish input starvation (live/network
   buffering) or slow EOS drain from codec wedge — it rebuilds and
   re-seeks to `mPosSec`, replaying the tail.

8. **Pacing wait is open-loop: pause/grace-expiry/clock recovery never
   re-evaluated, interrupted wait still renders the stale frame.** The hold
   loop (`:841-845`) checks only quit/seek/flush. A frame held during the
   6 s post-seek grace with a wrong-domain audio clock (`wildAhead`
   suppressed by grace, `:820-837`) is held for the *full* computed
   `waitNs` — potentially minutes (the seek distance) — contradicting the
   comment that grace expiry unfreezes it; holding the output buffer
   starves the decoder pool → fed queue fills → demuxer blocks → audio
   starves. Pause during the hold likewise doesn't stop the frame
   rendering. When the wait *is* interrupted by seek/flush/quit, execution
   falls through to `mPosSec = pts` (`:846`) and
   `releaseOutputBuffer(render=true)` (`:858`): a pre-seek frame renders
   after the seek request and position regresses to the stale PTS (fed
   flush never sets `mPosSec` to the flush base, so position stays wrong
   until the next frame — indefinitely if paused after seek).

9. **`flushFed` has no generation: stale AU can land post-seek, second
   flush can drop valid AUs.** `feedVideo` (`:482-486`) waits on
   space/quit/flush then rechecks `mFedFlush` — but the worker may already
   have exchanged it false (`:634`) and flushed/cleared (`:635-636`)
   before the feeder wakes; the feeder then enqueues its pre-seek AU into
   the post-seek stream. `NanoTsDemux`'s generation check
   (`NanoTsDemux.cpp:752`) happens *before* the blocking `feedVideo`, so
   it doesn't cover the window; seek calls `flushFed` twice, widening it.
   Symmetrically `flushFed` clears the queue (`:501`) and the worker
   re-clears on exchange (`:636`), so rapid double-seek can clear AUs
   already fed for the second target with no repositioning — gap until
   next keyframe. Stale `feedVideoEos` (`:492`) after a flush likewise
   EOSes the new position. Same shape in `seek()`: target/pending are
   separate atomics, a racing second seek is processed twice (double
   flush/rebuffer).

## Medium

10. **Seek/flush while paused gets one feed+dequeue attempt, then
    re-parks.** Top-of-loop (`:628`) lets a pending seek/flush through
    while paused, but after one cycle the next iteration re-enters the
    pause sleep; post-flush one AU rarely produces output (reorder/DPB
    priming), so the target frame never shows until play. Reachable via
    frame-step, stop (pause+seek(0)) and scrub-while-paused; chapter
    precache already works around it by forcing play
    (`NanoMenuVideo.cpp:5206-5207`).

11. **Fed hard-error rebuild doesn't reset stall state; recreate drops
    csd.** Extractor rebuild resets `queuedAny`/`lastProgressNs` (`:902`);
    fed rebuild (`:892-897`) resets neither, so the stall watchdog fires
    on the next iteration and rebuilds again before the fresh codec is fed
    — attempts burn toward forced-SW/fatal in seconds. And
    `recreateFedCodec` (`:550-555`) reconfigures with bare mime+size: the
    `srcFmt` (csd/colour) `openAsyncRunFed` needed for reliable cold-start
    (`:451-454`) is not retained, so recreated AVI mp4v (VOL csd only in
    fmt) / MPEG-2 codecs may never resync.

12. **`uploadYuvImage` trusts crop/stride geometry, ignores plane length,
    unbounded allocation** *(extension of filed dimension caps)*.
    `pack()` (`:1208-1258`) retrieves plane `len` and never uses it;
    checks only `rs > 0`. Negative crop origin passes (`right > left`
    only, `:1211`) and points `src` before the plane; crop extent vs image
    size/plane length and `rs` vs row width are unvalidated; extreme crop
    values signed-overflow `cw`/`cW` (`:1212`, `:1220`).
    `dst.resize(w*h)` has no pixel cap or `bad_alloc` handling — a
    resolution-change stream forces a huge render-thread allocation
    (retained as capacity), plus full-frame CPU copy and `glTexImage2D`
    re-upload per frame; the 8-deep `AImageReader` is likewise created at
    the unvalidated size (`:236`). Malformed SPS cropping / vendor crop
    wider than stride → OOB read into GL textures or OOM/terminate.

13. **Fed queue count-bounded, not byte-bounded.** `feedVideo` blocks only
    at 24 AUs (`:479-490`); each AU is copied (`au.es.assign`) with no
    per-AU/total cap and no `bad_alloc` handling. Callers pass
    container-controlled sizes (AVI sample `uint32` checked only against
    file size; TS PES reassembled uncapped). Paused/wedged decoder + 24
    multi-MB keyframes = hundreds of MB resident on a 1 GB device; one huge
    chunk/PES = multi-hundred-MB copy atop the demuxer's buffer, uncaught
    `bad_alloc` kills the process.

14. **Two YUV→RGB pipelines, the shared one the worse copy.**
    `ensureYuvProgram`/`uploadYuvImage`/draw YUV branch (`:1019-1068`,
    `:1126-1163`, `:1208-1259`) do plane repacking + BT.601/709 conversion
    in core; Linux separately implements the same conversion in
    `platform/linux/media/YuvCopy.cpp`+`YuvLayout.cpp` (NV12/P010/I420/
    10-bit, tested) for OES. The core copy handles only 8-bit 4:2:0 via
    three `GL_LUMINANCE` uploads, is reachable on Linux only via the
    property/SoC gate (finding 6), and has no test. Either it is the
    shared fallback (Linux copy is duplication) or a Unisoc-Android
    workaround (belongs behind the seam); currently both, hence drift.

15. **Internal duplication, already drifted.** `probe`/`probeUrl`
    (`:83-162`) line-for-line copies; `openAsyncRun`/`openAsyncRunUrl`
    repeat the ~40-line track-scan/configure/start/spawn block; the
    `c2.android.*` table exists twice. Teardown implemented twice
    (`release()` vs `releaseAsync()`+`finishRelease()`) and diverged:
    neither deletes `mProg` (only `mYuvProg`, `:1307`/`:1374`; created
    `:992`, never `glDeleteProgram`d — one GL program leaked per
    wallpaper/preview/thumb/player instance, stale after context loss since
    `ensureProgram` trusts non-zero), `release()` resets
    `mAsyncDone`/`mOpen`, `finishRelease()` doesn't. `compileShader`
    (`:957-964`) is a private copy despite shared `NanoMenuShaders.h`, and
    shader-compile failure retries (with log) every draw — no latch.
    `codecShortName` (`:64-81`) overlaps `NanoAudio.cpp:104-118`
    `codecBadge`, disagreeing on coverage, neither calling the other.

16. **Dead/facade public API; `probeUrl` cannot work as documented.**
    `probeUrl`, `open`, `openUrl`, `openFed` have no callers (real callers
    use `openBegin`+`openAsyncRun*`); header concedes two are "kept only
    for" hypothetical callers. `probeUrl` calls
    `AMediaExtractor_setDataSource(url)` claiming HLS support, but the file
    itself notes (`:360`) native extractor cannot fetch http(s) — hence
    `NanoHls` — and the Linux backend rejects `://` locations. It fails
    for every URL it advertises, on both platforms, and invites a future
    caller. `texId()` returns 0 in YUV mode while a frame is displayable —
    an accessor trap. Header `draw` fitMode documented 0/1/2, implements
    0–4.

17. **Plain-field data races post-adoption.** FORMAT_CHANGED writes
    `mWidth`/`mHeight` on the worker (`:874-876`); `draw()` and the
    accessors read the pair on the render thread — torn aspect for a frame,
    no happens-before vs consumer resize. (`mOpen`/`mFed`/`mDurationSec`
    are likewise plain but currently adopted via release/acquire open-done
    flags.)

## Medium-low / low

- **Oversized samples/AUs silently truncated and queued as complete**
  (`:676-683`, `:694-709`): AU larger than input `cap` queues only the
  first `cap` bytes with its PTS, remainder discarded — a malformed AU
  that can fault/stall the decoder and feed the recreate cycle, instead of
  drop-and-resync. Null buffer queues a 0-byte non-EOS buffer, sets
  `queuedAny`, loses the AU.
- **PTS/duration unsanitized**: extractor queues `getSampleTime()`
  unchecked into the `uint64_t` PTS (`:705-706`; fed clamps negative to 0,
  extractor doesn't — `-1` becomes ~2⁶⁴ µs). Pacing cast
  `(int64_t)((pts - base) * 1e9)` (`:806`) runs *before* the PTS-jump
  guard, so a crafted ≳9.2e9 s jump overflows (UB). Crafted duration
  ~9.2e12 s flows into seek casts (`:607`, `:646`); `seek(NaN)` passes
  both clamps into the same cast.
- **`probe` reports last video track, `open*` plays first** (`:107-128`
  vs `:271-290`): width/height overwritten per track (can splice two
  tracks), duration is max over all tracks incl. subtitle/data. The
  wallpaper gate refuses >720p on probe dims then opens the first track —
  4K first + 720p last passes the gate and allocates the 4K pool behind a
  game.
- **No `fstat`/regular-file/length validation** (`:83-100`, `:252-267`):
  `::open(O_RDONLY)` without `O_NONBLOCK`/`O_CLOEXEC`, `lseek` result
  unchecked into `setDataSourceFd`/`tsMakeDataSource`. FIFO open blocks
  indefinitely (probe has no cancel; several callers run it on the render
  thread); device/procfs length 0/-1 handed to the extractor. Library
  scan filters regular files, so this needs a config/ES-DE path, swapped
  symlink, or hung mount — but the class shouldn't rely on callers.
- **Unbounded track enumeration**: probe copies every track format even
  after video+audio found; open scans to first video track with no cap
  and no `mCancel` check in the loop — attacker-controlled work per file
  on the auto-probe path.
- **First video track unconditional**: unsupported/encrypted/scrambled
  first track fails the whole open even if a later track is playable;
  crypto info never checked, encrypted samples fed as clear.
- **Full stream URL logged** (`:365`, `:370`, `:384`, `:412`): IPTV/HLS
  URLs routinely embed username/password/token — credentials land in
  logcat. Log scheme+host or redact.
- **Reuse state not reset; latent terminate**: `mFatal`, `mClockFn`
  (stale capture), `mSeekPending`, `mFedFlush` survive
  release/finish/reset/open — a reused object inherits fatal, a dead audio
  clock, or a stale seek. `openAsyncRunFed` (`:427`) resets only if
  `mCodec||mEx` (siblings also check `mFed`); a fed object whose codec was
  deleted by a failed recreate, reused via `openAsyncRunFed`, assigns
  `mWorker` over a joinable thread (`:474`) → `std::terminate`. Current
  callers use fresh objects, so latent. `openBegin` reuse likewise leaks
  the previous textures/consumer and joins on the render thread,
  contradicting its own comment.
- **YUV ImageReader sized once, never recreated** (`:230-242`):
  FORMAT_CHANGED updates dims/consumer but not the reader; fed recreate
  reconfigures onto the old-size window. Mid-stream resolution change or
  wrong fed hint → scaled/cropped or failed configure, YUV path only.
  `outputWindow` getWindow failure leaves a non-null reader with null
  window, retried forever.
- **Clock velocity not reset on pause/resume or clock-fn swap**: after a
  >1 s pause the first resumed frame computes velocity across the pause
  (≈0), sets `aclkStalled` ~1 s, video free-runs ahead of the restarting
  audio ring then slew-snaps. `mClockFn` invoked under `mClockMx`, so
  `setClockFn`/`firstFramePts` block behind it (current fn is atomic reads
  only).
- **Draw guards/GL state**: `screenW/H` zero divides, NaN alpha/dar
  (`setDisplayAspect(inf)` stored) produce NaN verts; draws before first
  frame show the uninitialized OES texture; GL state not restored
  (program 0, texture units, `GL_UNPACK_ALIGNMENT=1` left from YUV upload,
  array buffer 0).
- **Five jobs, testable logic inseparable**: fit/DAR math, pacing
  decisions, codec-name mapping are pure and host-testable but private and
  entangled with `AMediaCodec`/`GLConsumer` members — presumably why
  coverage is zero. The pacing contract with the audio side is only a
  `std::function<double()>` with invariants in comments.

## Checked / cleared

- HLS publish/cancel: `mHls` release-store after construction, acquire-load
  in `requestOpenCancel`; cancel-before-publish frees locally,
  cancel-after `requestStop`s. No torn pointer.
- `releaseAsync` ordering (modulo deduped stop-before-join): worker moved
  out, bg joins before deleting codec/extractor/data-source/HLS;
  `finishRelease` joins bg before GL/consumer/ImageReader teardown;
  double-`releaseAsync` guarded; `abandonRelease` leak contract honored by
  caller. Callers join the open worker before `vidAsyncFree` in all paths
  checked, so release-vs-open-worker resurrection is not reachable as
  called.
- Fed EOS queued only once the AU queue drains; first-frame origin
  published correctly (`mFirstFramePts` before release-store, read under
  mutex); EOS park wakes on seek/flush/quit; hard-error backoff/parking, no
  hot loop; never-primed gate avoids dequeue-output-before-input wedge.
- Extractor recreate reuses track format (csd retained) and re-seeks to the
  adopted position; seek handler adopts target into `mPosSec` before any
  rebuild can read it.
- Probe/open failure cleanup order correct; fed failures delete+null codec
  and clear `mFed`; cancel after final checkpoint returns success but
  callers recheck and abort.
- Classification/sharing genuine: `[core]`, same TU in `Android.bp`, Linux
  backend substitution complete for every symbol used, no
  `#ifdef __ANDROID__` fork. TS descramble correctly factored into shared
  `NanoTsDescramble` — the model the rest should follow. `NanoMenuMusic`
  does not duplicate video logic.
- Subtitle surface: none here (never selects subtitle/audio tracks);
  fed mime from fixed caller enums; input memcpy capped at `cap`;
  extractor negative `sz` treated as EOS, not cast; hi-res dimension
  multiplication cast to `int64_t` first; fd dup lifetime correct.

## Refactors, leverage order

1. **Recovery state machine with honest budgets/terminals**: lifetime- or
   window-based recreate budget per title (not reset by frames), hi-res
   cap on fed too, format-change not progress; one terminal transition
   (`fatal`+`ended`) reached by every exhaustion path, fatal parks not
   wakeable into retry. Kills findings 1–2.
2. **Generation-tagged transport**: seek/flush generation checked by
   feeder, worker and EOS; pacing wait re-evaluates pause/grace/clock in
   steps and drops (not renders) interrupted frames; watchdogs
   pause/seek-aware. Kills 7–10.
3. **Opaque header + fake-codec seam** (pimpl/forward-declared handles,
   `AMediaFormat*` out of public API, drop unused include; `NanoAudio.h`
   is the template), then extract pure logic (fit/DAR, pacing decisions,
   shared codec-badge) into host-tested units. Kills 4–5 and most of the
   low tail's untestability.
4. **Policy seam for device tuning**: YUV selection, SW-fallback ladder,
   rebuild budget, stall windows behind a platform/capability query;
   decide which YUV pipeline is canonical. Kills 6, 14.
5. **One extractor-open helper** for probe/open track-scan+configure, one
   mime→sw-name table, delete or call the dead API, single teardown path
   (`release` = `releaseAsync`+join+`finishRelease`, deleting `mProg`),
   shared `compileShader`. Kills 15–16.
6. **Bounds at the boundary**: byte-budgeted fed queue, whole-AU
   drop-or-chunk, PTS/duration/seek sanitization, YUV plane validation
   against `len`, `fstat` regular-file gate, track cap, URL redaction.

## Gaps

Static only: no code executed, no device/host run, no crafted-container or
resolution-change PoC. Vendor decoder behaviours (pool leak size, crop/
stride reporting, dequeue blocking) taken from in-tree comments and prior
reviews, not measured. Whether `probeUrl`'s extractor URL path works on
any firmware build is unverified — it is dead code either way. Dedupe by
prior report text.
