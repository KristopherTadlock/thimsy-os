# Adversarial review: `nano/NanoIcyDemux.cpp`

Date: 2026-12-22 · Review #485 · Review only, no fixes
Reviewed at queue base `373eaef6` (366 lines, blob `441ae5b`).
The file and its header are unchanged at the current
linux-next tip `0d1b6b608` (same blobs; `NanoAudio`,
`NanoHls` and `NanoMediaFetch.h` also unchanged base-to-tip).
Findings are the base file's and stand at tip. No existing
report or commit for this file on the review branch and no
Review #485 comment on PR #160 (absence-checked; review head
was `9847cfb71`, the Review #484 commit, worktree clean).

Evidence: full read of the file and `NanoIcyDemux.h`, the
caller in `NanoAudioPlayer::open`, `NanoHls`'s continuous
stream/reconnect and `readAt`, `NanoMediaFetch.h`'s probe
request and sniff, and the sibling codec loops
(`NanoAacDec`, `NanoAviDemux`, `NanoAudio`). Verified on an
exact-base extract under `~/workspace/projects/` (the file,
its header, `NanoMediaFetch.h` and the Http seam header
verbatim; stub `NanoHls`/`NanoAudioPlayer`/`AMediaCodec`
recording queued access units): a probe harness confirmed
the behaviours quoted below (chained second serial ignored,
continued first page taken as an identification packet,
input-buffer truncation, EOS not queued when no input
buffer is available, `openFed` failure not retried, FLAC
header count consuming audio packets, ADTS format change
ignored, codec leaked on the ADTS resync guard, a 404 body
containing `OggS` classified Ogg, ~26 MB accepted into one
unfinished Ogg packet, and no progress or failure while
input dequeue returns an error). The extract was cleaned
up afterwards.

Deduped against PR #160: the media-fetch review already
filed `sniffIcy`'s classification being final (an `OggS`
anywhere wins, no extractor fallback, a confirming sync
past the 8 KB probe missed) and `fetchText` discarding
transfer status; the NanoAudio review filed blocking opens
and the Icy seek path. None is re-filed here. The findings
below are this file's own stream-state, bounds, codec-loop
and lifecycle handling.

## Verdict

The shape is right: one worker thread owns fetch, demux and
decode, the probe and its sniff live in the shared
`NanoMediaFetch.h`, the fetch goes through the Http seam,
the real output format comes from the codec rather than the
container header, and a stream that never produces audio
surfaces `markOpenFailed` instead of hanging the UI. The
NDK-shaped codec surface is the documented seam decision
(CU-MEDIA-CORE-1), not a platform leak in itself.

The weaknesses are that the demuxer models a radio stream
as one logical stream that starts cleanly and never
changes, while its own fetcher reconnects and appends a
fresh stream behind the old bytes, and that the codec loop
checks almost no return value. A chained Ogg stream, a
reconnect with a new serial, or a format change therefore
ends in silence with the UI still showing playing, a
packet can grow without bound, and a dead codec loops
forever. The Ogg/ADTS parsing is also welded to `NanoHls`,
`AMediaCodec` and `<android/log.h>`, so none of it is
host-testable: the only tests near it cover the probe
request/sniff and the CSD shapes, not a single page or
frame this file parses. The codec feed/drain loop is a
fourth copy of the pattern in `NanoAacDec`/`NanoAviDemux`/
`NanoAudio`, already diverged in error handling.

## Medium

1. **One serial for life: chained streams, reconnects and
   multiplexed streams are silently dropped.** The first
   page's serial is locked (`:128-129`) and every later
   page with another serial is skipped forever. The
   `bos`/`eos` out-parameters are computed (`:109-110`)
   and then ignored by the only caller, the continued flag
   (`hdr[5] & 0x01`), page sequence and CRC are never
   checked, and the version byte is never read. Probed: a
   complete Vorbis stream (serial 1, EOS) followed by a
   second complete stream (serial 2) queues only the first
   stream's audio; the second is consumed and discarded
   with no failure signal, because `mFedOpen` is already
   true. This is the normal shape of the input, not an
   edge: `NanoHls::streamContinuous` reconnects after a
   drop and appends the new connection's bytes directly
   behind the old ones, and a reconnected Icecast client
   is sent fresh header pages, possibly under a new
   serial. Same serial is no better: resent identification/
   comment/setup packets are fed to the running codec as
   audio. A multiplexed stream whose first serial is not
   the audio (Skeleton, video) fails identification and
   returns, even though the audio serial follows. And
   joining mid-packet: probed, a first page with the
   continued flag set has its fragment taken as the
   identification packet, fails recognition, and the
   station is declared unopenable instead of waiting for
   the next packet boundary. Honour BOS/EOS/continued/
   sequence (and CRC before trusting a page), re-lock and
   re-identify on a new logical stream, and drop a leading
   continued fragment.

2. **Packet accumulation is unbounded.** `mOggAccum` grows
   across pages with no cap (`:134`); the 1 MB guard covers
   only resync garbage, not lacing. Probed: 400 pages of
   255×255 lacing were accepted into one unfinished packet
   (~26 MB) and only EOS ended it — a broken or hostile
   station can keep that going at stream rate until the
   allocation throws inside the worker thread, which
   terminates the process, there being no `try` anywhere
   in the file. The header packets are the same shape in
   miniature: a Vorbis comment header with embedded cover
   art is reassembled whole and then discarded (`:242`),
   and a FLAC header count is trusted (finding 5). Cap a
   packet (and a header packet) at a size a real audio
   packet can reach, and fail the open past it.

3. **The codec loop truncates, drops and spins instead of
   failing.** An access unit larger than the input buffer
   is silently cut to capacity and the remainder discarded
   (`:289-294`, same at `:351-355`); probed with a 16-byte
   cap, a 100-byte packet and a 20-byte packet both queued
   as 16 bytes. That is a corrupt AU for any FLAC frame or
   Vorbis setup packet bigger than the device's input
   buffer, with no log. Return values are unchecked
   throughout: `queueInputBuffer`, `getInputBuffer`
   returning null (queues an empty buffer and drops the
   packet), `releaseOutputBuffer`, `stop`. A dequeue
   error is indistinguishable from try-again: probed with
   input dequeue returning an error, the worker made no
   progress and reported no failure for as long as it was
   left running — only teardown ended it; a codec that
   dies mid-stream is permanent silence, not
   `markOpenFailed`. EOS is best-effort in the same way:
   if no input buffer is free on the iteration where the
   stream ends, `runOgg` breaks without ever queueing EOS
   (`:284-301`; probed, nothing queued), and `runAac`
   never queues EOS at all, so the tail in the codec is
   whatever one 5 ms drain happens to return. Check the
   returns, refuse (or re-request) an AU that does not
   fit, and treat a dequeue/queue error as a failed open
   or a dead stream, not as retry-forever.

4. **A failed or changed output format is silent forever.**
   In `drainCodec` (`:212-218`) `mOutRate`/`mOutChans` are
   updated before `openFed` is tried; if `openFed` fails
   (AAudio refuses the format), `mFedOpen` stays false and
   the retry condition needs another format-changed event
   with different values or `!mFedOpen` — but no further
   event need ever come, and every PCM buffer is dropped
   in `pcmToSink` (`:164`). Probed: five packets, exactly
   one `openFed` attempt, nothing fed; on a live stream
   the worker never exits, so `markOpenFailed` never
   fires and the UI shows a playing station producing no
   sound. The mirror case: a genuine mid-stream format
   change re-runs `openFed` and calls `mSink->play()`
   unconditionally, un-pausing a station the user paused.
   Retry `openFed` on later output buffers (or fail the
   open), and preserve the paused state across a format
   change.

## Medium-low

5. **Header and CSD fields are trusted as parsed.** Vorbis
   comment/setup packets are taken on position, never
   checked for their `0x03`/`0x05` types, and rate/channels
   are passed on unvalidated (channels up to 255, a rate
   that overflows `int` becoming the 48 kHz default in
   `openCodec`). Opus version and channel count are
   unchecked, and its delay/preroll CSD is written in host
   byte order by pointer cast (`:253-254`) — correct on
   the little-endian targets, but an unstated platform
   assumption in shared code. FLAC: the header-packet
   count is trusted up to 65535; probed, a count of 100
   consumed all 50 following audio packets as "headers"
   and opened the codec with nothing to play, and a
   truncated first packet (zeroed STREAMINFO) opened at
   48 kHz × 1 channel rather than being refused. ADTS:
   channel configuration 0 (PCE) and 7 (7.1) are passed
   to the format as 2 and 7, the raw-data-block count is
   ignored so a multi-block frame is queued as one AU,
   and — the live-stream case — a later frame with a
   different profile/rate/channels is queued into the
   codec configured from the first frame; probed, a
   44.1 kHz stereo stream followed by 48 kHz mono frames
   kept the first configuration. Validate the header
   packets and fields, bound the FLAC count by the
   metadata last-block flag, and re-open the codec when
   ADTS parameters change.

6. **Early returns leak the codec, and the lifecycle is
   single-shot by accident.** In `runAac`, the resync
   guard and a failed resync read `return` directly
   (`:322-323`), skipping the stop/delete at `:359-363`;
   probed with 1.1 MB of garbage after one good frame:
   codec created, never stopped or deleted — a hardware
   codec instance held for the life of the process, once
   per such station. `start()` is not idempotent: a second
   call leaks the first `NanoHls` and assigns over a
   joinable thread, which terminates; `requestStop()`
   before `start()` leaves `mStop` set so the worker
   exits immediately and reports a failed open; a null
   sink is accepted by the constructor and dereferenced
   in `drainCodec`/`pcmToSink`. The header advertises
   more than exists: `kFlac` is never produced by `probe`
   nor handled by the worker (native FLAC is not in fact
   handled, contrary to the header comment), `codecFeed`
   is declared and never defined, and `mStarted` is set
   and never read. Route every `runAac` exit through the
   cleanup, make `start()` refuse a second call, and
   delete or implement the dead surface.

7. **Backpressure parks the worker and the fetch runs
   on.** `pcmToSink` blocks until the whole buffer is in
   the ring (`:181-185`), and the loops read the next
   packet/frame before draining the codec (`:280-300`,
   `:316-357`), so decoded PCM already in the codec is
   not delivered while the worker waits on the network
   for the next packet — underrun headroom is spent
   exactly when the stream is slowest. While the user has
   the station paused, the ring never drains, the worker
   parks in `pcmToSink`, and `NanoHls` keeps appending
   the live stream to its temp file with hole-punching
   stuck behind the stopped read frontier: disk grows at
   stream rate for the length of the pause (the radio cap
   is 64 GB / 6 h). Drain before reading more input, and
   give the paused case a policy (drop to live edge on
   resume, or stop the fetch) instead of buffering a
   paused station to disk.

## Low

8. **`probe` discards the transfer status.** The `Response`
   from `http::get` is ignored (`:48`), so an error page
   is sniffed as a stream; probed, a 404 body containing
   `OggS` classifies as `kOgg` and commits the caller to
   this demuxer. (The sniff's own finality is already
   filed; this is the status half, in this file.) Accept
   only `Ok`/`CapReached` bodies.

9. **PCM output is trusted past its bounds and format.**
   `info.offset`/`info.size` are used without checking
   them against the output buffer's size (`:198-199`), so
   a backend returning a bad pair reads out of bounds.
   Any PCM encoding other than float is treated as
   int16 (`:167-178`): 8-bit, 24-bit or 32-bit output is
   reinterpreted as garbage at the wrong sample count.
   The float path converts NaN through `(int16_t)v`,
   which is undefined behaviour, and both paths
   reinterpret-cast `out + info.offset` with no alignment
   guarantee. Bound the pair, handle or refuse the other
   encodings, and sanitise NaN.

10. **Resync is byte-at-a-time and its guard resets.**
    Ogg and ADTS resync each do one `readAt` per byte
    (`:104-108`, `:320-324`), so the 1 MB garbage budget
    is up to a million pread syscalls. The guard is per
    call, so a stream of plausible-but-invalid pages
    (other serial, finding 1) or invalid ADTS headers
    (`:332`, `continue` after consuming the header, then
    rescanning the payload for a false sync) loops forever
    consuming input with no progress and no failure.
    Resync over a buffered window, and bound total
    no-progress consumption, not just one resync run.

11. **Shared-core shape.** Beyond the verdict's testability
    point: the file defines its own `DLOGI`/`DLOGW` macros
    over `<android/log.h>` where siblings use the shared
    logging names, the codec is passed around as `void*`,
    and `openCodec`'s three-CSD signature plus the
    feed/drain loop duplicate `NanoAacDec`'s with
    different error handling (finding 3 is where they have
    diverged). Extract the packetizers as pure,
    host-testable units (bytes in, packets/AUs out, with
    the caps in finding 2), and one codec-pump helper the
    demuxers share.

## Checked / cleared

- `probe` gates on `urlAllowed` before fetching, and the
  fetch itself is range- and time-bounded by the shared
  request; the sniff's classification rules are the
  media-fetch review's, not re-filed.
- ADTS CRC handling, the Opus pre-skip delay/preroll CSD
  values, and the AAC AudioSpecificConfig construction
  (profile + 1, sampling index, channel) are correct as
  far as they go; sampling indices above 11 are refused.
- `openCodec` cleans up on configure/start failure, and
  the destructor's stop-then-join order unblocks a worker
  parked in `readBytes` or in `pcmToSink`'s pacing loop.
- A stream that ends or fails before the first format
  event does surface `markOpenFailed`; the silent cases
  above are specifically after `mFedOpen`, or while the
  worker never exits.

## Refactors, in leverage order

1. Logical-stream state machine for Ogg (BOS/EOS/
   continued/sequence/CRC, re-identify on a new serial or
   resent headers) and ADTS parameter-change re-open, so
   reconnects and chained streams play instead of going
   silent (findings 1, 5).
2. Caps on packet/header accumulation and on
   no-progress consumption, with a failed open past them
   (findings 2, 10).
3. One shared codec pump with checked returns, AU-size
   refusal, EOS queueing and error-as-failure, used by
   this file and `NanoAacDec` (findings 3, 11); `openFed`
   retry/failure and paused-state preservation in the
   same pass (finding 4).
4. Header/CSD validation and the FLAC count bound
   (finding 5); single-exit cleanup in `runAac` and a
   guarded `start()` (finding 6).
5. Drain-before-read ordering and a paused-station fetch
   policy (finding 7); probe status check (finding 8);
   PCM bounds/encoding/NaN handling (finding 9).

## Gaps

The probe harness stubbed `NanoHls`, the sink and
`AMediaCodec`, so codec behaviour is the contract this
file assumes, not a device codec's: real input-buffer
capacities (finding 3's truncation threshold), which PCM
encodings a device or the FFmpeg back end actually
returns (finding 9), and whether a vendor codec reports
errors as negative dequeues or stalls were not run on
hardware. Whether a given Icecast server resends headers
or changes serial on reconnect (finding 1) is stated from
`streamContinuous`'s append-behind design plus the Ogg
chaining rules, not from a live station. No Android or
Linux build of the file was run; the extract compiled the
exact-base file against stubs with `-Wall -Wextra` clean.
