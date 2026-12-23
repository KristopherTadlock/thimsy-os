# Adversarial review: `nano/NanoAudio.cpp` (1,225 lines)

Reviewed at queue base `373eaef6`. The file (and `NanoAudio.h`) is
byte-identical at current linux-next `975da983` and on PR #164
(`af0ddc04`), so every finding stands at tip. Review only, no fixes.

Dedupe: the NanoMenuMusic review (async seek/seek-worker behaviour at
the call site), the NanoVideo review (`codecShortName` overlap at
`:104-118`, header hygiene), the ndk_media_ffmpeg review (extractor
advertising tracks the codec layer cannot create, with this file's
raw-PCM fallback at `:807-814` playing compressed bytes as PCM — WMA
named there; E-AC-3/DTS take the same path), and the Android.bp
review (whole-binary `-ffast-math` folding NaN guards) are cited, not
re-raised. Subjects read alongside: `NanoAudio.h`, the
`nanoplat::Audio` seam (`NanoPlatform.h:197-227`), firmware
`Audio.cpp`, Linux `AudioPull.cpp`/`AudioAlsa.cpp`, and the callers in
NanoMenuMusic/Video, NanoTsDemux, NanoAviDemux, NanoIcyDemux,
NanoMenuPS3Boot.

## Architecture verdict

`[core]` in `nano/build/sources.txt`, and the output half earns it:
streams go through the `nanoplat::Audio` pull seam, the header keeps
NDK types out, and the ring/clock/FFT model is platform-free. The
decode half is Android-shaped: the TU includes
`<media/NdkMediaExtractor.h>`/`<media/NdkMediaCodec.h>` directly
(`:26-28`) plus NanoHls/NanoIcyDemux/NanoTsDescramble/NanoAc3, so on
Linux it only builds because the compat layer impersonates
AMediaExtractor/AMediaCodec. Two unrelated players share the TU
(`NanoAudioPlayer` `:194-949`, `NanoSfxPlayer` `:951-1223`) and
re-implement stream recovery, the codec pump loop (`:873-942` vs
`:1046-1086`), and float→int16 conversion three times (`:903-912`,
`:991-994`, `:1075-1078`) with three different NaN behaviours. The
recurring defect class is lifecycle: detached threads and async
platform callbacks hold bare `this`, bounded waits substitute for
quiescence, and several state resets assume the audio callback has
stopped when nothing has stopped it.

## High

1. **`open()`/`openFed()` reset the ring under a live callback.**
   Neither pauses or closes an existing stream before resetting
   `mHead`/`mTail` (`:330`, `:355`, `:404`) or reallocating the ring
   (`:373`, `:388`, `:416`). When the previous track is still playing
   at the same format, `ensureStream` returns the started stream
   unchanged (`:235`), so the callback races the reset: it can load
   the old head with the new tail (or vice versa), compute a huge
   `avail` by size_t underflow (`:610`), and store a tail that
   overwrites the reset; `mRing.assign` can free the buffer the
   callback is reading (`:631`). Track-skip and auto-advance both
   reach this through the music worker's OpenPlay, which never
   pauses first. `seekFed`/`seekSync` at least call `pause()` first
   (`:439`, `:500`) — but see 2.
2. **The core assumes `pause()` halts the callback; the firmware
   seam does not.** `seekFed`'s comment says "halt the callback
   before clearing the ring" (`:439`), and `seekSync` resets
   head/tail on the same assumption (`:500-502`). Linux
   `AudioPull::pause` waits for no Fill running; firmware
   `Audio.cpp` is a bare `AAudioStream_requestPause`, which only
   asks — callbacks may still run. The seam contract
   (`NanoPlatform.h:206-227`) states no quiescence guarantee either
   way, so on firmware every seek/stop/seekFed races the callback
   against the index reset, with the same underflow/stale-tail
   outcomes as 1. The Linux implementation's own comment
   acknowledges it is "stricter, never looser" — the core was
   written against the strict version.
3. **Detached threads outlive the object; bounded waits are not
   quiescence.** The seek worker (`:532-545`), route-change
   recovery (`:260`), and both SFX threads (`:1163`, `:1195-1200`)
   capture bare `this` with no refcount or generation. `release()`
   waits at most ~2 s for the seek worker then blocks on `mSeekMx`
   anyway (`:584-590` — so the wait buys nothing when a seekSync is
   genuinely in flight, and the render-watchdog exposure the
   comment claims to bound is still there), and at most ~1 s for
   recovery (`:592`) before tearing down regardless. A recovery or
   seek thread still queued on a mutex after `release()` returns
   touches freed members if the player is destroyed, and if the
   player is instead reopened, `open()` clears `mShutdown`
   (`:315`) under it: a stale recovery can delete the new track's
   stream and reopen at the old rate/channels, and a seek queued
   during shutdown (`seek()` never checks `mShutdown`, `:516-531`)
   executes its stale target on the new track. `NanoSfxPlayer` has
   no destructor at all (header `:240-279`), so destroying one with
   a live stream leaves the callback capturing a dead `this`; in
   practice they are file-scope globals, which is the only reason
   this is latent.
4. **Codec format change mid-playback stops playback silently.**
   On `OUTPUT_FORMAT_CHANGED` with a different rate/channels the
   decode thread closes and reopens the stream (`:930-936`) but
   never restarts it if it was playing — `closeStream` clears
   `mStarted`, `ensureStream` leaves the new stream paused, the
   decoder fills the ring and blocks in `writeRing`, `mEos` never
   sets, and the UI still believes it is playing. This is the
   deferred-stream path `open()` deliberately creates for
   containers that misreport rate/channels (`:376-391`), so the
   first format event is exactly when it fires. If `ensureStream`
   fails there, the failure is ignored and the same wedge results
   with no stream at all. Relatedly, a rate change retroactively
   rescales `position()`: frames consumed at the old rate are
   divided by the new `mStreamRate` (`:558-559`), so an SBR-style
   24k→48k doubling halves the reported position and the seek base.
5. **`play()` reports success unconditionally.** `start()`'s result
   is discarded and `mStarted` set true regardless (`:451-455`);
   recovery (`:285`) and the SFX trigger (`:1198`) both check.
   A refused start (disconnected stream, audioserver hiccup) leaves
   `isPlaying()` true, the clock frozen, `ended()` false forever,
   and auto-advance never firing — a silent stuck track with no
   error surface. The mirror case: recovery failure leaves
   `mStream == nullptr` with `isPaused()` true, and `play()` then
   no-ops forever (`:451`) because nothing reopens the stream
   outside `open()`/`ensureStream`.

## Medium-high

6. **No sanity bounds on format values from the container.**
   `open()`/`openFed()` accept any positive rate/channels
   (`:370`, `:413`) and size the ring as `rate * channels * 3`
   samples (`:372`, `:415`): a crafted container or AVI header
   advertising e.g. 384 kHz × 8 ch allocates ~18 MB, and extreme
   values make `mRing.assign` throw `bad_alloc` uncaught in the
   music worker. `probe()` checks `> 0` only (`:230`). The SFX WAV
   loader is worse: `dataLen` up to 4 GiB is allocated up front
   (`:979`), channel count is never capped (contrast `loadMedia`'s
   `ch > 2` rejection, `:1092`), and a >2-channel WAV is kept
   interleaved while `fillCb` assumes stereo pairs (`:1135-1136`),
   rotating channels every frame.
7. **Decoder loop has no error exit.** Negative dequeue results
   other than `TRY_AGAIN_LATER`/`OUTPUT_FORMAT_CHANGED` fall
   through and loop (`:893-941`); a dead codec returning errors
   immediately busy-spins at the 2 ms dequeue timeouts, never sets
   `mEos`, and only `mDecodeStop` ends it. Every
   `AMediaCodec_queueInputBuffer` result is ignored (`:881`,
   `:886`): a failed queue leaks the input buffer, and once they
   are exhausted playback stalls with no EOS and no error.
   `info.offset`/`info.size` are trusted against the output buffer
   without checking `osz` (`:899-914`, same in `loadMedia`
   `:1073-1081`). A sample larger than the codec input buffer is
   truncated by `readSampleData(..., cap)` and the remainder
   discarded by `advance` (`:879-888`; AC-3/raw paths `:854`,
   `:867` with fixed 8/16 KiB buffers) — large FLAC frames corrupt
   or desync instead of being split or rejected. Zero-length
   samples read as EOS in the AC-3/raw loops (`got <= 0`, `:855`,
   `:868`).
8. **SFX `load()` races the callback and the stream format.**
   Unlike `loadMedia`, which swaps under `mStreamM` (`:1109-1114`),
   `load()` resizes `mPcm` unlocked (`:1004-1009`) and only silences
   voices afterwards (`:1011`): reloading a different ES-DE sound
   while the previous one can still trigger is a use-after-free in
   `fillCb` (`:1128`). Neither loader reconciles `mRate` with an
   already-open stream — `openStreamLocked` returns true if a
   stream exists (`:1149`), so a clip loaded at a new rate plays at
   the old stream's pitch until release. Voice activation sets
   `mVoiceOn` before `mVoicePos = 0` (`:1192`), so the callback can
   see the voice on with a stale end position and switch it off
   before the reset lands — a lost trigger; and the idle-stop race
   is symmetric: a trigger that observes `mRunning` true just
   before the callback returns `kFillStop` (`:1144`) never spawns
   the restart thread, so that press is silent until the next one.
9. **Stop/seek semantics leak across modes.** `stop()` on a radio
   (Icy) stream seeks a nonexistent extractor and rebases the
   clock while the demuxer keeps feeding (`:485-489`, `:511-512`);
   `seekSync` in fed mode clears the ring and rebases position
   without telling the producer (that is `seekFed`'s job, but
   nothing steers callers). A pending async seek claimed after
   `stop()` runs `seekSync`, which clears `mStopped` (`:509`), so
   the player silently un-stops. `open()` does not clear a pending
   seek target either (see 3). Extractor seek results are ignored
   (`:819`, `:853`), and `PREVIOUS_SYNC` preroll plus codec priming
   frames are counted from the seek base, so position after a seek
   is ahead of the requested time by the preroll — the audio-master
   video clock inherits the error.
10. **Blocking opens on untrusted paths.** `probe()`,
    `setupExtractor()`, `load()` and `loadMedia()` open card paths
    without `O_NONBLOCK` (`:205`, `:753`, `:954`, `:1018`): a FIFO
    named like a track hangs the library scanner or music worker
    in `open()` before the `st_size` check can reject it.
    `stopDecoder()` joins a decode thread that may be blocked in
    `readSampleData` on a network source; only `release()` asks
    NanoHls to stop first (`:594`), so track-change and seek joins
    can hang the worker indefinitely. Full URLs, credentials
    included, are logged on open failure (`:348`, `:736`, `:742`).

## Medium

- **NaN/Inf reach integer casts.** `seek(NaN)` passes the `sec < 0`
  clamp and casts NaN to `int64_t` (`:498`, `:504`, `:508`);
  `setVolume(NaN)` stores NaN (`:568-569`) and `fillAudio` casts
  `sample * NaN` to int (`:632`); float PCM NaN does the same in
  the codec conversion (`:908-910`) and WAV float load
  (`:994`, cast before clamp). All UB, independent of the
  fast-math finding deduped above.
- **Ring is not frame-aligned.** `feedPcm`/`writeRing` accept any
  sample count (`:421-434`, `:827-842`); a partial-frame write or
  a reused ring whose capacity is not a multiple of the new
  channel count rotates channel phase at every wrap, and
  `toRead / ch` truncates the clock/FFT accounting (`:655`,
  `:660`). `fillAudio` divides by `mRingCap` with no zero check
  (`:630`) — reachable if a started stream's callback runs after
  `release()` zeroed the ring but before the platform stops
  calling, which finding 2 shows is not excluded on firmware.
- **Negotiated format is logged, not honoured.** `openStreamLocked`
  logs requested vs device rate/channels (`:270-271`) and then
  uses the requested values for ring sizing, callback frame maths
  and `position()`. If a platform ever negotiates different
  channels, `fillAudio` writes `numFrames * requestedCh` into a
  `deviceCh`-sized buffer (`:606-607`). Linux reports the request
  and AAudio is expected to honour it, so this is an unenforced
  seam assumption rather than a demonstrated overflow — but the
  seam exposes `sampleRate()`/`channelCount()` precisely to check,
  and nothing does.
- **AC-3 rate ignored.** `ac3.decode` reports the frame rate into
  `rate` (`:857-858`) and it is never compared with the stream
  opened at the container rate or the 48 kHz fallback (`:384-390`):
  32/44.1 kHz AC-3 plays pitch- and clock-shifted. Channel layout
  beyond stereo is likewise dropped rather than downmixed for
  non-AC-3 multichannel (a 5.1 AAC track opens a 6-channel stream
  or wedges per finding 4; there is no downmix path).
- **WAV parser edges.** A `fmt ` chunk shorter than 16 bytes leaves
  `fm[14..15]` uninitialised and `bits` reads them (`:962-967`);
  odd-sized `fmt ` chunks skip no pad byte (`:968`), misaligning
  every following chunk; `data` before `fmt ` is rejected;
  WAVE_FORMAT_EXTENSIBLE subformat is ignored, so float-extensible
  decodes as int. `loadMedia` dereferences a possibly-null output
  format (`:1065-1069`, the decode thread checks at `:920`), and a
  mid-stream channel-count change reinterprets already-decoded PCM
  (`:1067`, `:1070`). Failed loads leave the previous clip loaded
  and `loaded()` true, so callers cannot tell the new sound failed.
- **Metadata trust.** Tag strings are copied unbounded from the
  container (`:168-182`); duration comes only from the track
  format, so containers carrying it at file level report 0 and
  break the seek bar; a requested-but-non-audio track silently
  falls back to the first audio track (`:130-147`), so the video
  player's track switch can report success while playing the old
  track. `getTrackFormat` results are dereferenced without a null
  check (`:131-133`, `:141-143`, `:1026-1028`).
- **FFT tap races and double-stepping.** `init()`/`fftInit()` use
  unsynchronised flags and globals (`:56-72`, `:197-202`) while
  multiple players (music, ambiance, video) can init concurrently;
  the 2-deep publish buffer can be rewritten while `getBands`
  copies it (`:668-685`), tearing the window; crossfading
  visualizers call `getBands` twice per frame, advancing the 0.82
  smoothing twice (`NanoMenuMusic.cpp:1283,1292`). Visual-only, but
  the header claims a clean double-buffer handoff.
- **SFX recovery has no guard.** Every disconnect spawns a recovery
  thread (`:1160-1164`; the player at least has `mRecovering`),
  and a recovery queued before `release()` reopens the stream
  after the park that exists to let the mixer reach standby
  (`:1173-1185` vs `:1207-1216`) — the same applies to a trigger's
  start thread that outwaits `release()`'s 200 ms bound
  (`:1194-1201`, `:1211`), which then starts playback after the
  park. `shutdown()` is one-way with no re-arm, and `release()`
  after `shutdown()` leaves `trigger()` permanently dead.

## Medium-low / low

- `ended()` requires exact head==tail (`:553`); a decoder that
  errors without EOS (finding 7) or a ring left with a partial
  frame never ends, so auto-advance depends on every failure path
  setting `mEos` — several do not.
- Position freezes during underrun by design (`:648-655`); for
  music this makes `position()` drift behind wall time on a
  stuttering source, and the seek bar with it. Documented for
  video pacing; the music consequence is not.
- `closeStream()` leaves `mStreamRate`/`mStreamChans` stale
  (`:294-301`), so `position()`/`seekFed` keep using a dead
  stream's rate; `mForcedAudioTrack`'s header comment claims the
  decode thread reads it — nothing does.
- SFX: final frame of every clip is dropped (`(p + 1) < len`,
  `:1135`); clips under 2 samples never sound; `master` NaN casts
  UB (`:1001`, `:1099`); `loadMedia` with negative `maxMs` computes
  a huge `want` and relies on the spin cap (`:1044-1046`).
- No compiled test links this TU: ring, FFT, WAV parsing, voice
  mixing and the seek coalescer are all pure enough to test, but
  the AMedia/nanoplat coupling in one TU keeps them out of every
  host suite (only a Makefile comment mentions the file).

## Checked / cleared

Ring SPSC memory ordering (acquire/release pairing on head/tail,
`:423-432`, `:608-638`, `:830-840`); `feedPcm` bounds and wrap
maths; FFT index/twiddle construction and band splits (`:58-97`,
`:698-707`); seek coalescing design itself (single worker, latest
target wins, `:516-546`); extractor caching across seek restarts
and `freeExtractor` teardown order (`:786-794`); AC-3 forced-stereo
output; `loadMedia` channel cap, fade-out and spin bound;
SFX saturation in the mixer; `probe()` rate/channel positivity;
HLS stop before join in `release()`; preroll-mute drain/hold
distinction and clock-arm gating (`:617-656`).

## Refactors, leverage order

1. One lifecycle owner: generation counter + refcounted callback
   context for seek/recovery/trigger threads; `release()` waits for
   actual quiescence (joinable workers, not detached + bounded
   polls); `seek()`/`play()` rejected while shut down; pending seek
   cleared by `open()`/`stop()`.
2. Put callback quiescence in the seam contract: `pause()` (or a new
   `quiesce()`) guarantees no Fill running on return, firmware
   waits for the paused state; `open()`/`openFed()` pause before
   touching ring indices, and ring resize only happens quiesced.
3. Stream-state honesty: honour `start()` failure, reopen on
   `play()` when the stream is down, restart after format-change
   reopen if it was playing, and rebase the clock when the rate
   changes instead of rescaling history.
4. Split the TU: pure ring/FFT/WAV/voice-mixer module with host
   tests; one shared codec-pump used by the player and `loadMedia`
   with error exits, queue-result checks and sample-size handling;
   SFX stream management shared with the player's recovery.
5. Validate at the boundary: rate/channel caps before ring sizing,
   `O_NONBLOCK` + regular-file check on card paths, NaN-proof
   clamps (`std::clamp` after an `isfinite` check), frame-aligned
   ring capacity, URL redaction in logs.

## Gaps

Static review only: no build, device, or host run of this TU (it has
no host test target to run); AAudio pause/callback behaviour taken
from the seam implementations in-tree, not measured on device;
dedupe by prior report text. Race findings are by interleaving
analysis, not reproduction.
