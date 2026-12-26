# Adversarial review: `nano/compat/src/ndk_media_ffmpeg.cpp`

Queue base `373eaef6` (1,890 lines). Byte-identical at current
`linux-next` `6a4f8450` (106 commits past base, file untouched) and on
PR #164 (`af0ddc04`, remove/drastic-runner, does not touch it); every
finding stands at tip. Review only; no fixes.

Dedupe: no prior PR #160 finding covers this TU's internals. The
`NanoMenuVideo.cpp` review filed the caller side (focusing Video
auto-probes/decodes untrusted files as root — the exposure this back
end runs under); the `imagedecoder.cpp` review filed FFmpeg-HEIF in
that TU. Neither is re-raised.

Method: static read of the file, stub headers, callers (NanoVideo,
NanoAudio, NanoMenuVideo, NanoAacDec, NanoIcyDemux, NanoAviDemux,
NanoHls), `MediaMime`/`MediaCsd`, build wiring and tests. No repo
code executed, no device run.

## Architecture verdict

The seam intent is right: shared Nano code calls the same NDK media
surface as Android, the inert stub and this FFmpeg back end are
mutually exclusive via `NANO_MEDIA_FFMPEG`, and the image turns it on
(`linux/package/thimsy-nano/deps.d/media.mk`), CI builds it
(`host-tests.yml`, `-DNANO_WITH_MEDIA=ON`) and two ASan host suites
compile the TU (`media_test`, `media_apps_ffmpeg_test`, both gated on
host FFmpeg 7 and silently omitted otherwise — wiring does not prove
CI executes them). The header comment "Written, not compiled yet
(OA-36)" (`:54`) is stale against that wiring. Placement contradicts
the layering it describes: the file lives in `compat/src/` but
includes `platform/linux/media/*` and is built into
`nano_platform_linux` (documented `:23-28`); it belongs with the
other Linux media files, leaving `compat/` a pure shim. The recurring
defect classes are one-way success reporting (configure/seek/open
succeed while dropping frames, landing elsewhere, or holding no
tracks) and unbounded trust in container-declared geometry and
caller-declared lengths.

## High

### 1. `stop()`/`delete()` free codec buffers another thread is using

`AMediaCodec_stop` is used cross-thread by design to unblock a wedged
worker (`NanoVideo.cpp:1294,1354`, stop before join). A worker blocked
in `waitFor`'s `cv.wait` wakes safely, but one that has dequeued an
input buffer and is between `getInputBuffer` (raw pointer, lock
released) and `queueInputBuffer` — the normal dequeue →
`readSampleData` into the pointer → queue pattern — has its `c->in`
vector freed by `releaseAll` under it (`:1609-1622,1734-1741`);
same for an output buffer being read. `AMediaCodec_delete`
(`:1658-1672`) notifies waiters, drops the lock, then frees
`swr`/`frame`/`packet` and `delete c` while a woken waiter still has
to reacquire `c->mu` and read `c->state` — UAF of the mutex itself.
No refcount/deferred-free makes the intended wake-on-delete safe.
Fix direction: don't free `in`/`out` storage in `stop` (invalidate
logically, free in `delete` after join) and refcount the codec for
in-flight calls, or document+enforce join-before-delete — but the
caller design relies on stop-from-another-thread, so the buffer
window needs closing here.

### 2. No dimension/allocation caps on untrusted media; exceptions escape the C ABI

Width/height/sample-rate/channel-count from the container (or a fed
format) are accepted unbounded (`:610-615,1222-1228`). `configure`
caps input buffers at 12 MB, but decoded output is uncapped:
`onVideoFrame` resizes `o.data` to `width*height + …` for whatever
the decoder produces (`:1370-1396`), `onAudioFrame` by
`swr_get_out_samples` (`:1441-1448`), and `avcodec_open2` allocates
frame pools from header dimensions. A crafted header (32768×32768)
forces multi-GB allocation attempts in the UI process, and
`std::bad_alloc` from `resize`/`new` (also `AMediaFormat_new`,
metadata, csd copies) propagates through `extern "C"` entry points
with no handler — terminate/OOM instead of `AMEDIA_ERROR_UNKNOWN`.
Album art is capped (16 MB, `:587`); extradata, metadata and frame
geometry are not. Needs a pixel/rate/channel ceiling (the device
decodes panel-class resolutions) and allocation-failure containment
at the ABI boundary. Exposure is the already-filed root auto-probe
path.

### 3. `queueInputBuffer` bounds check is overflowable

`(size_t)offset + size > capacity` (`:1789-1791`) wraps for `size`
near `SIZE_MAX`; `makePacket` then truncates via
`av_new_packet((int)q.size)` and `memcpy(..., q.size)` from the
small input buffer (`:1501-1509`) — heap overflow/OOB read. Current
callers pass sample sizes, so this needs a hostile/buggy caller or a
fed-path length bug, but it is the one place the file validates an
untrusted length and it validates it incorrectly. Correct form:
`size > capacity || (size_t)offset > capacity - size`.

## Medium-high

### 4. Extractor advertises audio tracks the codec layer cannot create; NanoAudio plays compressed bytes as PCM

`buildTracks` gives any unmapped audio codec `audio/x-ffmpeg-<name>`
(`:688-697`), but `codecForMime` resolves only a small allowlist
(`MediaMime.cpp:36-70,114-119,173-184`) — no WMA, DTS, ALAC, TrueHD,
AAC-LATM, ADPCM, Speex, and no Android MIME for WMA despite
`NanoAudio.cpp:112` expecting `audio/x-ms-wma`.
`AMediaCodec_createDecoderByType` returns null (`:1647-1648`) and
NanoAudio's fallback treats that as raw PCM (`NanoAudio.cpp:807-814`),
writing extractor samples to the ring as int16 (`:862-870`). Files
Android decodes become noise blasts on Linux instead of clean
failure or FFmpeg decoding. Video equivalents (WMV3/VC-1, Theora)
at least fail cleanly at create. Fix: either map these codecs
(FFmpeg decodes them; the exact-parameters path already exists) or
don't advertise tracks the codec layer refuses, and make the PCM
fallback check the MIME is actually raw.

### 5. Input capacity ignores `max-input-size`; oversize samples become EOS or silent truncation

The extractor advertises `max-input-size = w*h*3/2+64K` uncapped
(`:614-615`); `configure` never reads the key and allocates
`min(max(pixels*3/2+64K, 2MiB), 12MiB)` (`:1703-1707`, ~3.2 MiB at
1080p). A larger access unit makes `readSampleData` return -1
(`:976-980`), which NanoVideo treats as end-of-stream
(`NanoVideo.cpp:700-703`): playback "ends" mid-file. On the fed path
the caller truncates the AU to capacity and queues it as whole
(`NanoVideo.cpp:679-682`) — corrupt decode/recovery loops. Same
shape for audio (256 KiB / 1 MiB lossless caps vs large PCM/FLAC
chunks). Derive both numbers from one policy.

## Medium

### 6. Configure with an unregistered window succeeds and drops every frame

If `sinkForWindow` returns null, configure logs "frames are dropped"
and returns `AMEDIA_OK` (`:1691-1695,1722-1723`);
`releaseOutputBuffer(render=true)` frees the frame and returns OK
(`:1872-1885`). PTS progresses normally, so NanoVideo's stall
watchdog never fires: black picture with audio, no fallback. A
behaviour facade — success reported, nothing rendered.

### 7. Seek success does not mean the requested landing

Invalid modes fall through to PREVIOUS_SYNC and return OK
(`:1022-1038`); a failed mode-specific seek retries BACKWARD, then
`avformat_seek_file(..., INT64_MIN, target, INT64_MAX, 0)`
(`:1038-1039`), which can land at start/end, still `AMEDIA_OK`.
NanoVideo ignores the return and only re-seeks if landed >
target+10s (`NanoVideo.cpp:646-654`), so fallback-to-start desyncs
picture from audio while position claims the target. NEXT_SYNC is
implemented (`:1035-1036`) but undeclared in the stub header;
CLOSEST for audio lands on the containing sample, not the nearer
sync sample (`:1050-1054`); queue/EOF state is cleared before the
seek is attempted (`:1002-1005`), so a failed seek leaves position
unknown. Audio PREVIOUS landing itself is well-built (Cleared).

### 8. Configure does not validate codec identity; format mutations silently ignored

`parametersFor` trusts the format's MIME/exact extractor parameters
over the created codec (`:1198-1205`) and `configure` flips
`c->video` to whatever the format says (`:1683-1691`). A `video/avc`
or by-name software-forced codec configured with an HEVC/audio
format decodes that instead; a subtitle format configures
"successfully" as an audio-like codec that never emits frames
(`:1201` assumes non-video = audio); surface for audio is ignored.
Conversely, caller edits to csd/width/height/rate on an extractor
format are ignored whenever MIME still matches (`:1199-1202`). No
current caller hits this, but it breaks the create+configure-bind
contract.

### 9. Open reports success with no usable streams; failed open bricks retry

`avformat_find_stream_info` failure is only logged; open returns
`AMEDIA_OK` even with zero tracks (`:746-753`), so callers fail
later with "no track" instead of a source error. After a failed
probe `ex->io`/`ex->fmt` remain set and any second `setDataSource*`
is rejected (`:909,943`) — delete-and-recreate, unlike Android.
If `av_packet_alloc` fails after a successful open, `getFileFormat`
returns an empty format and track count 0. Custom-source `close`
runs on delete even when open failed (`:902-903,944-947`), tolerated
only because current close callbacks are no-ops.

### 10. No cancellation or work bounds in probing/fill; dequeue timeouts not honoured

`avformat_open_input` + `find_stream_info` run with default probe
limits and no interrupt callback (`:726-754`); `fill()` reads
indefinitely discarding unselected tracks (selected track never
appears = read to EOF per call, `:854-881`); `readCustom` retries
empty reads 400×5 ms per AVIO read (`:491-503`), so a stalled
custom source makes probing take minutes. The extractor has no
locking, so delete-from-another-thread during a blocked fill is
itself a race. On the codec side, `waitFor` pumps under the lock
before checking the deadline (`:1624-1641`) and `queueInputBuffer`
pumps inline (`:1813`): up to 64 decode rounds, hardware recovery
replaying 240 packets. Callers' 2–4 ms dequeue timeouts can block
for a full software decode or reopen, and another thread's
stop/flush waits on the same mutex — documented synchronous
(`:43-45`) but violating the timeout contract watchdog/cancel paths
rely on. `getSampleTime`/`readSampleData` likewise trigger `fill()`
(incl. discarding up to 20,000 landing samples), so a "cheap query"
can block in `readAt`.

### 11. Custom-IO callbacks trust return values; seek arithmetic overflows

`readCustom` returns `(int)r` without checking `r <= size`
(`:495-498`): an over-reporting `readAt` makes FFmpeg read past its
AVIO buffer. `seekFd`/`seekCustom` compute `pos + offset` /
`fdLength + offset` / `s + offset` in signed 64-bit unchecked
(`:451-527`) — a demuxer seeking near `INT64_MAX` from container
data is signed-overflow UB; `readFd`'s `fdOffset + pos` same shape.
`setDataSourceFd` with explicit `length > 0` never validates
`offset + length` against file size, so the "slice" can read beyond
the intended subrange. Current `readAt` implementations respect
`size`; the seek overflow is reachable from container data alone.

### 12. Container-controlled integer overflows in format construction

`(int32_t)(av_q2d(avg_frame_rate) + 0.5)` UB past `INT32_MAX`
(`:613`); `(int64_t)width * height * 3 / 2` overflows near
`INT32_MAX` dimensions, corrupting `max-input-size` (`:614`);
Opus `initial_padding * 1000000000LL` (`:645`) and mirror
`delayNs * 48000` from crafted csd-1 (`:1240`) overflow then
truncate; `us + durUs` (`:794`) and `seekPosUs + startUs`
(`:1017`) overflow at extreme timestamps.

### 13. BSF error path silently drops packets and can wedge the extractor

`av_bsf_send_packet` returning `AVERROR(EAGAIN)` (internal queue
full, e.g. after a receive-side allocation failure at `:837` leaves
output queued) unrefs and drops the packet (`:830-843`); every
subsequent packet meets the same full BSF and drops, so `fill()`
consumes the whole file discarding samples, presenting as EOF.
Other receive errors are swallowed with the sample lost and no log.
EAGAIN needs drain-then-retry; errors should log once like the
small-buffer case.

### 14. Hardware→software replay can start mid-GOP

Replay keeps at most 240 packets, evicting from the front
(`:1493-1499`): a longer GOP replays from a non-key packet. The
extractor's `Sample` discards `AV_PKT_FLAG_KEY`, so `keepForReplay`
re-derives keyness via `isKeyPacket`, which returns "unknown" for
codecs it doesn't parse (e.g. AV1) — arbitrary window. Software
decoder fed a broken reference chain; `dropUntilUs` may discard
the recovery frames, and with NOPTS it clears and duplicates a
frame (`:1359-1362`). Carrying packet flags through
`Sample`→`queueInputBuffer` fixes the detection half. `flush` also
leaves `firstFrameSeen` set, so post-flush silent software fallback
inside `get_format` goes undetected (`:1347-1356,1747-1748`).

### 15. Codec state survives stop/re-configure and codec-config reopen incompletely

`releaseAll`/`flush` never free/reset `swr`/`swrIn` (`:1609-1622`,
freed only in `delete`): a codec reconfigured with identical
rate/format/layout reuses the resampler with the previous stream's
delay/history (audible bleed/drift; `NanoAacDec::reset` flushes and
reuses). At EOS the resampler is never flushed with null input, so
delayed tail samples drop. `errorsLogged`/`firstFrameSeen` persist
likewise. Audio `CODEC_CONFIG` reopens the decoder mid-stream
without resetting output queue/EOS/drain/swr, and returns
`AMEDIA_OK` even if allocation/reopen fails, leaving `kError`
behind the caller's back (`:1795-1815`); video config buffers are
fed as ordinary data. Data queued after EOS returns OK and is
discarded; `dequeueInputBuffer` after EOS returns TRY_AGAIN
forever, deadlocking an indefinite-timeout caller (`:1777`). EOS
with no decoded frame arrives with no preceding FORMAT_CHANGED,
contradicting `:45-46`, and audio EOS `presentationTimeUs` is
always 0 (`onAudioFrame` never updates `lastQueuedUs`).

## Medium-low / low

- Sample-time/advance divergence: `advance()` before any read does
  not skip the first sample (`:991-998`); no-PTS packets inherit
  the previous sample's time instead of unknown (`:822-828`); no
  sample-flags/track-index API, output never sets
  `BUFFER_FLAG_KEY_FRAME`, multi-track selection interleaves
  indistinguishably (current callers select one track — API-surface
  risk, not a live bug).
- NDK surface is a subset: no muxer/encoder/async/
  `releaseOutputBufferAtTime`/`getInputFormat`/`setInt64`/
  `unselectTrack` anywhere at base; encode/DRM configure correctly
  errors. Intentional within the stub contract; absent, not
  stubbed, against full Android parity. File-format MIME partial
  (10 containers; audio-only MP4 reports `video/mp4`); no caller
  reads it.
- Global FFmpeg log hijack (`:210-216`): process-global level/
  callback set once, overriding other FFmpeg users (image decoder).
  Rate limiting fine; format-string use safe.
- `waitFor` edges (`:1624-1641`): `timeoutUs` near `INT64_MAX`
  overflows the deadline; negative timeout waits forever with no
  producer if the decoder wedges. Current callers pass 0–5 ms.
- `AMediaFormat_getBuffer` hands out a mutable `void*` into format
  storage (`:325-331`); `getString` pointers dangle after same-key
  set; copied track formats share `AVCodecParameters` via
  `shared_ptr` — safe today (`parametersFor` copies), aliasing trap
  for future mutators. `getOutputBuffer` on an EOS/reused slot
  reports the stale previous frame's size as capacity
  (`resetBuffers` never clears `o.data`).

## Refactors, in leverage order

1. One dimension/allocation policy: cap geometry/rate/channels at
   extractor and configure, derive `max-input-size` and input
   capacity from it, contain allocation failure at the C ABI.
2. Buffer-ownership lifetime: logical invalidation in `stop`,
   refcounted codec for in-flight calls, join-before-delete
   contract enforced.
3. Honest success: fail configure on unregistered window, fail open
   on zero tracks / make failed open retryable, seek returns the
   landing it achieved (or an error), validate codec identity at
   configure.
4. Track/codec agreement: advertise only decodable tracks or map
   the missing codecs; PCM fallback only for raw MIME.
5. Bounded work: interrupt callback + probe limits, fill budget,
   pump respecting dequeue deadlines.
6. Carry packet flags (key frame) extractor→codec; reset
   swr/firstFrameSeen/errors on flush/stop; flush resampler at EOS.
7. Move the TU under `platform/linux/media/`; drop the stale
   "not compiled yet" note; make the FFmpeg-7 test gate loud in CI.

## Checked and cleared

- `readSampleData` capacity check, no-truncation semantics
  (`:972-984`); track/index bounds in select/getTrackFormat/
  getInput/OutputBuffer/release; `client`-flag ownership checks
  reject double-queue/double-release.
- Extradata allocations include zeroed
  `AV_INPUT_BUFFER_PADDING_SIZE` (`:672,1232,1797`);
  `copyParameters` failure paths free correctly; custom-IO
  close/free matches FFmpeg's contract; BSF/queue/`landHeld`/replay
  packets freed in delete/reset; `av_packet_move_ref`/
  `av_frame_move_ref` ownership consistent, ADTS strip stays in
  buffer, landing/held-sample handling sound.
- Annex B conversion, ADTS stripping + synthesized
  AudioSpecificConfig incl. HE-AAC SBR/PS (`:661-679,716-718`), csd
  construction AVC/HEVC/AAC/Vorbis/Opus/FLAC (`:623-658`) and
  fed-path reassembly (`:1181-1194`) consistent.
- Audio seek landing (PREVIOUS/NEXT, single track): held-sample
  logic, cap, EOF flush land on the containing/first-after sample;
  video seek keeps the keyframe; timestamps container-start-relative
  µs, B-frame PTS preserved extractor→codec.
- First frame preceded by FORMAT_CHANGED, mid-stream changes
  re-announced in order, >2ch downmixed to stereo with announcement,
  PCM encodings mapped both ways, by-name decoders forced software,
  unknown MIME/name/encode/DRM rejected, null arguments safe,
  symbol parity with inert stubs exact plus `AMediaFormat_getBuffer`.
- Custom data source offset reads, size-unknown streaming, 0-return
  retry, close-on-delete match NanoHls/NanoTsDescramble use; cover
  art excluded from tracks, exposed as `albumart`, size-capped;
  `pread` fd reads don't move caller's offset, fd dup'd CLOEXEC;
  sink frame handoff outside the lock with `shared_ptr` copy.

## Gaps

Static review only: no code executed, no compile, no device run, no
crafted-media PoC; CI execution of the two media suites not verified
(FFmpeg-7 gate may silently omit them); dedupe by prior report text.
