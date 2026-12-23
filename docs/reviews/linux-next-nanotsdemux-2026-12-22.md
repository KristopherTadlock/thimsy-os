# Adversarial review: `nano/NanoTsDemux.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (922 lines). Byte-identical at current
linux-next `b7f38abd`; PR #164 (`af0ddc04`) does not touch it, so findings
stand at tip and survive #164. Evidence: static review against
`NanoTsDemux.h`, the caller (`NanoMenuVideo.cpp` recorded/live paths),
`NanoHls::readAt`, `NanoAudioPlayer::feedPcm`, `NanoCea608` cue cap, plus
a host probe: the real TU compiled standalone (ASan+UBSan, stub
sink/codec/HLS headers) and fed a crafted TS (finding 1). No test in the
tree links this TU — the only test-tree mention is a comment in
`hlsfetch_test.cpp:27`.
Deduped, cited not re-raised: NanoDvbSub's absolute-PTS timeline and its
"share one TS reader" refactor (this file is the stronger sibling it
should share); NanoVideo's count-not-byte fed queue, `flushFed`
generation, and nominal-`[core]` seam findings; NanoMenuVideo's own
path handling.

## Verdict

The single-read-pointer design is right and several hard parts are done
well: bounded head probe, feeder/decoder threads so picture back-pressure
never starves audio, generation-tagged video queue, EOS through the
queue, PCR-bisect seek with a flat-estimate fallback, audio-origin
re-derivation after seek. The weaknesses are at the trust boundary and
the joins: PSI parsing reads out of bounds on a crafted packet, every
reassembly/queue buffer is byte-unbounded against a file or live stream
the user did not author, the live audio switch resets decoder state from
the wrong thread, and the program/clock model is parsed once and never
reconciled with a stream that changes (PMT version, PID remap, PTS wrap
or discontinuity). It is listed as shared core (`nano/build/sources.txt`)
but is welded to `android/log.h`, the Android-shaped sinks, and
AMediaCodec-via-`NanoAacDec`, which is also why nothing tests it.

## High

### 1. PSI parse reads out of bounds: adaptation-field length and pointer_field are trusted
`parsePsi` computes `off = 4; if (afc == 3) off += 1 + p[4];` then
immediately reads `p[off]` for the pointer_field (`:125-128` PAT,
`:145-148` PMT) with no check that `off < kPkt`. A PAT packet with
`adaptation_field_length = 255` (max legal is 183) makes `off = 260`,
72 bytes past the packet. Probe-verified with the real TU under ASan: a
752,000-byte file of null packets whose last head packet is such a PAT
gives `heap-buffer-overflow READ of size 1 … parsePsi NanoTsDemux.cpp:128`,
72 bytes after the head allocation. In production the read usually lands
in the next packet, so a crafted `.ts` (or an IPTV/HLS stream — this
parser also runs on live bytes in `openFromHls`) controls which bytes are
interpreted as pointer_field/table_id and can steer the PMT PID choice;
at the head boundary it is a genuine heap over-read in Nano. The same
shape recurs in the descriptor walk: `lang.assign(&p[d+2], 3)` (`:165-166`)
checks `dl >= 3` but never that `d + 2 + dl <= dEnd`, so a truncated
ISO-639 descriptor at the section end reads into CRC/stuffing/next
packet, and the unsanitised 3 bytes go to the log (`%s`, `:110`) and the
track UI. No CRC is checked on either table, and `current_next`/version
are ignored (see medium-high 1).

### 2. Every reassembly and queue buffer is byte-unbounded
`handlePacket` appends to `mAudioPes.buf` / `mVideoPes.buf` until the
next PUSI with no cap (`:740-748`): one PUSI followed by an endless run
of same-PID packets (trivial in a crafted file; a live stream never
ends) grows Nano's heap until OOM. The ES accumulators have the same
shape one layer down — `mAc3Buf`/`mAacBuf` only shrink by the decoder's
`consumed`, so ES bytes that never sync (scrambled payload, wrong codec,
garbage private stream classified as AC-3) accumulate for the whole
title (`:605-621`), and the `(int)mAc3Buf.size()` cast (`:608`, `:614`)
is UB once that passes 2 GiB. The thread queues are count-capped only
(300 video AUs `:710`, 400 audio ES chunks `:591`), and each entry is one
whole PES of attacker-chosen size, so the caps bound nothing in bytes;
the recorded-path comment that the audio ring bounds the worker ~3 s
ahead (`:703-706`) does not hold when there is no audio sink/track, and
never holds for the live path. This is the sibling of the NanoDvbSub
allocation-cap high, in the demuxer that runs on every `.ts` and live
channel. A PES-length sanity cap (the PES header carries
`PES_packet_length`, currently unread) plus byte budgets on both queues
close all three.

### 3. Live audio switch/seek resets decoder state from the worker while the decoder thread owns it
In live mode `decodeAudioES` runs on `audDecoderFunc` and owns
`mAc3Buf`, `mAacBuf`, `mAc3`, `mAac`, `mStreamRate`, `mAudioFedOpen`.
But the pending-switch handler on the demux worker does
`mAc3Buf.clear(); mAc3.reset(); mAacBuf.clear(); mAac.reset();`
(`:770-772`), and the seek handler does the same (`:794-795`) — a plain
data race against the decoder thread's concurrent `insert`/`erase`/
decode, up to use-after-free inside the AAC codec on a track switch
during live playback. The queue is also not drained or generation-tagged
on switch (contrast the video queue's `mVidFeedGen`), so ES chunks from
the old track queued before the switch are decoded after it — and
`decodeAudioES` picks the codec from the *current* `mSelPid` (`:600-602`),
not the PID the bytes came from, so old-track AC-3 can be fed to the AAC
codec and vice versa. `flushAudioPes()` in the switch handler emits the
old track's pending PES into that same queue after the switch was
requested. Recorded playback is safe only because decode is inline
there; the two modes have opposite ownership for the same members.

## Medium-high

1. **Program model is first-PAT/first-PMT, parsed once, never
   reconciled.** Only the first non-zero program in the first PAT packet
   is taken (`:137-140`); a full-mux capture whose first program is a
   radio/SD service is demuxed as that program. A PMT that does not fit
   one packet is rejected outright (`secEnd > kPkt` → `continue`,
   `:152-153`), so a many-stream program fails open and falls back.
   PAT entries past the first packet are clamped away (`:132-133`).
   Nothing re-parses PSI during playback, so a live PID remap, PMT
   version bump, or added audio track leaves the worker routing dead
   PIDs — black picture/silence until the user reopens the channel.
   Duplicate PIDs are not rejected: the same PID listed as video and
   audio routes to audio only (`handlePacket` if/else, `:741-748`), and
   duplicate audio entries make `selectAudio` indistinguishable while
   `decodeAudioES` always finds the first entry's stream type.
2. **Stream classification mislabels real broadcast types.** E-AC-3
   (descriptor `0x7a`, `:167`) is folded into `isAc3` and routed to
   liba52, which cannot decode it — a DVB E-AC-3 track is offered in the
   UI and plays silence/garbage. Any stream type carrying a `0x6a`/`0x7a`
   descriptor (including private data) becomes "AC-3". Conversely the
   common DVB audio types MP2 (`0x03`/`0x04`) and AAC-LATM (`0x11`) are
   not recognised at all, so `audioTracks()` is empty and the caller
   rejects the whole TS path (`NanoMenuVideo.cpp:2413`) for a file this
   demuxer could otherwise play. HEVC (`0x24`) gets a mime
   (`videoMime`, `:368`) but no CSD extraction (`:268`), and
   `videoCsd()` returns true with SPS only and no PPS (`:315-318`),
   despite the header promising both.
3. **Continuity, error and scrambling bits are ignored.** `handlePacket`
   checks sync and AFC only (`:732-739`): transport-error-indicator
   packets, duplicated packets (continuity counter repeats), and dropped
   packets are spliced into the PES indistinguishably, so a lossy
   capture/HLS segment boundary corrupts AUs instead of dropping to the
   next PUSI. The header's "ignores scrambling because the payload is
   clear" (`NanoTsDemux.h:16-18`) means a genuinely scrambled service is
   fed to the HW codec and liba52 as if clear, with finding 2's
   accumulation as the failure mode. `pesPayload` likewise validates
   neither `stream_id` nor `PES_packet_length` nor that `hdrLen >= 5`
   when the PTS flag is set (`:547-562`) — the thin-PES-validation point
   already cited for NanoDvbSub, with the same fix.
4. **Clock model has no wrap or discontinuity handling, and the base is
   captured wherever playback happens to start.** PTS/PCR are 33-bit
   (~26.5 h); `pts - mPtsBaseUs` clamps negative to 0 (`:668-670`), so a
   capture crossing the wrap pins position/captions at 0 for the rest of
   the title, and a PCR/PTS discontinuity (ad splice — the discontinuity
   indicator is never read) jumps or clamps the same way. `mPtsBaseUs`
   is set from the first video PES seen (`:667`), so a seek issued
   before the first frame (or any future non-zero `startSec`) re-bases
   position to 0 at the seek target instead of the target; the seek
   handler deliberately keeps the base (`:789`) but nothing establishes
   it at open. `audioOriginSec` clamps a negative origin to 0
   (`:521-522`), silently reintroducing the lip-sync offset it exists
   to fix when audio legitimately precedes the video base, and
   `selectAudio` never re-derives `mAudioFirstPtsUs`, so a switched
   track inherits the previous track's origin. Both origin fields are
   plain `int64_t` written by the worker and read by the UI
   (`:518-525`); the comment's arm64-atomicity argument is formally UB
   and breaks on any 32-bit build.
5. **Live AC-3 fed ring opens at an assumed 48 kHz.** `decodeAudioES`
   presets `rate = mStreamRate` (48000) before decoding and calls
   `ensureAudioFed(rate, chans)` whenever `rate > 0` (`:613-620`), so
   the first ES chunk — even one containing no complete frame — opens
   the ring at 48 kHz; a 44.1/32 kHz AC-3 service then plays at the
   wrong pitch/speed and is never corrected (`mAudioFedOpen` latches).
   The AAC path does this correctly (rate 0 until format). Relatedly,
   if `openFed` fails, `ensureAudioFed` retries on every ES chunk with
   no backoff or error surface, and if the ring exists but has zero
   capacity `feedPcm` returns 0 forever and the worker wedges in the
   `w == 0` sleep loop (`:622-628`) — video starves with no failure
   reported to the host.
6. **Open paths can hang or fail on ordinary inputs.** `openFromHls`
   busy-waits up to ~8 s for 256 KB (`:338`) with no cancel check, so
   backing out of a slow/dead channel waits the full timeout before the
   fallback path even starts (the caller's cancel check is after the
   call). `open()` does a single `pread64` for the head (`:72`) — a
   short read (signal, slow removable media) parses a truncated head and
   can miss the PMT; there is no fill loop. `::open` has no
   `O_NONBLOCK`/regular-file check (`:65`), so a FIFO/device symlink in
   a media folder blocks the open indefinitely. A PMT repeated less
   often than the 752 KB head (low-bitrate services) is never found.
7. **CEA-608 presence/ordering claims overreach.** `hasCea608` ignores
   its channel argument (`:537`) and `mCcSeen` is set by any `GA94`
   user_data, including `cc_count == 0` or channels other than the one
   asked about (`:868-875`) — the UI can offer a CC track that yields
   nothing. The presence probe stops after 300 pictures (`:680-683`),
   so captions that start later (program boundary) are never detected.
   Only the first `GA94` block per picture is examined (`return`,
   `:893`). The reorder tail is never flushed: `ccReorderFlush` runs
   only when a new unit arrives (`:885`), so the last ~16 pictures'
   captions are dropped at EOF and captions stall indefinitely on a
   near-static picture.
8. **SPS parser has UB and an unbounded loop on crafted H.264.**
   `BitRdr::ue()` allows `z == 32` leading zeros and then computes
   `(1u << z)` (`:238`) — a 32-bit shift by 32, UB. The POC-type-1 branch
   loops `num = r.ue()` times calling `r.se()` (`:264-265`) with `num`
   up to 2^32−1; past end-of-buffer `se()` returns 0 immediately but the
   loop still runs billions of iterations inside `open()`/
   `openFromHls()`. `wMbs`/`hMap` are `int` conversions of unchecked
   `ue()` results multiplied before the range check (`:272-279`).
   Reachable from any H.264 `.ts` file or live channel head.

## Medium

- **Keyframe gate scans the whole PES, not its head** (`:693-722`): an
  AU whose leading slices are non-IDR but which contains an SPS/sequence
  header later (multi-AU PES, post-seek) passes the gate and the
  undecodable leading pictures are fed untrimmed to a cold HW decoder —
  the exact fault the gate exists to prevent. One PES is assumed to be
  one AU with one PTS; multi-AU H.264 PES and AU-split-across-PES
  encoders get one sample timestamp for several pictures. Absent PTS
  is passed through as `-1` (`:724`).
- **Duration/bitrate from one head PCR pair** (`:93-105`): a PCR
  discontinuity inside the head, or VBR content, makes `mDurationSec`
  (seek bar, resume) arbitrarily wrong; sparse/no PCR in the head
  leaves `mBytesPerSec == 0`, after which every seek falls back to
  `mAlign` — seek-to-start forever (`:374-376`, `:392-394`).
  `pcrSeekByte` anchors the PCR target to the *PTS* base (`:399`), but
  PCR and PTS differ by the mux buffer delay, so seeks land
  systematically off by that delay; a PCR gap wider than the 56 KB scan
  window biases the bisection early (`:419`).
- **EOF, read error and live frontier are one state.** `got <= 0` parks
  the worker (`:811-825`): a read error on recorded media never surfaces,
  audio gets no EOS (only the video feeder does), and each
  `selectAudio` at EOF enqueues another EOS marker. On live, falling
  behind the HLS hole-punch margin reads punched zeros with no
  discontinuity signal — sync is lost and regained only at a chunk
  boundary (`:832-834`), with the gap presented as ordinary playback.
- **Packet-size variants rejected; resync is chunk-granular.** Only
  188-byte packets are recognised (`findAlign`, `:40-46`): 192-byte M2TS
  and 204-byte RS captures fail open. A byte insertion mid-file loses up
  to a 12 KB chunk, and if the chunk happens to start on a payload
  `0x47` the misalignment persists another chunk (`:832`).
- **Lifecycle edges.** `std::thread` construction in `start()` can throw
  across the caller (`:464-466`). `close()` does not reset
  `mPendSeek`/`mPendSelPid`/`mSelPid` or the PTS origin (open does), so
  state leaks across a close-without-open. `seek()`/`selectAudio()` read
  `mVideoSink`/`mAudio` with no synchronisation against a concurrent
  `stop()`/`close()` — safe only under caller serialisation that the
  header does not state. Full file path and language bytes are logged
  verbatim (`:107-111`).
- **Architecture/testability** (dedupe NanoVideo's nominal-`[core]`
  finding): the PSI/PES/clock logic is portable but inseparable from
  `android/log.h`, `NanoVideo`/`NanoAudioPlayer` concrete sinks, and
  the AMediaCodec AAC wrapper, so the TU cannot compile in the host
  harness without stubs — which is why a parser of untrusted broadcast
  bytes has zero tests and no fuzz corpus.

## Checked / cleared

Bounded head read and triple-sync alignment; PMT ES-loop bounds
(`dEnd > crcStart` break, `:161`); PES header offset check (`:558`);
count-capped queues with stop-aware wait predicates, so `stop()` cannot
deadlock on a full queue (`:590`, `:709`); feeder generation drops
pre-seek AUs and EOS is FIFO through the queue (`:726-731`, `:813-822`);
seek flushes both sinks and re-derives the audio origin (`:789-798`);
partial-packet carry across short reads (`:836-839`); PCR bisection is
iteration-bounded with a never-worse fallback (`:406-429`); lazy
allocation and join-before-clear in `stop()` (`:470-497`); CEA-608 cue
snapshot is capped in the decoder (256) so `copyCea608Cues` is bounded;
per-title state reset on re-open (`:50-64`).

## Refactors, in leverage order

1. One bounds-checked TS reader (packet/PSI/PES) shared with
   NanoDvbSub — adaptation/pointer/descriptor lengths validated against
   the packet, CRC + version/current_next honoured, continuity/TEI/
   scrambling surfaced, PES length enforced. Kills finding 1 and
   medium-high 1/3, and is the deduped NanoDvbSub refactor from the
   other side.
2. Byte budgets everywhere the stream controls size: PES reassembly cap
   from `PES_packet_length`, ES accumulator cap with resync-drop, byte-
   capped AU/ES queues. Kills finding 2.
3. Typed queue entries `{pid, streamType, pts, generation, bytes}` and
   single-thread ownership of codec state: switch/seek become queue
   markers the decoder thread applies, never worker-side resets. Kills
   finding 3 and the stale-origin half of medium-high 4.
4. A clock model with wrap/discontinuity handling and an origin
   established at open (first PCR/PTS pair), shared by position,
   captions, audio origin and seek. Kills medium-high 4.
5. Program model that re-parses on PMT version change, rejects
   duplicate PIDs, and classifies E-AC-3/MP2/LATM honestly (decode or
   don't offer). Kills medium-high 1/2.
6. Extract the parser as a platform-free core behind source/sink seams
   (file vs HLS source with cancel/timeout; codec/sink interfaces), then
   host tests + a small fuzz corpus of crafted PAT/PMT/SPS/PES — the
   probe for finding 1 becomes a regression test.

## Gaps

Static review plus the one ASan probe; no device run, no live HLS
channel, no HW codec. The live-switch race (finding 3) is from thread
ownership analysis, not a TSan run. Caller serialisation of
seek/select/close is assumed from `NanoMenuVideo.cpp` call sites, not
proven for every path. Linux build behaviour of the compat stubs for
this TU was not compiled.
