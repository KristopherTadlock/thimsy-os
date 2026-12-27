# Adversarial review: `nano/NanoAviDemux.cpp`

Queue base `373eaef6` (540 lines). The file and its
header are byte-identical at current `linux-next`
tip `3f3bc53d`, so every finding stands at tip.
Review only; no fixes.

Evidence: full read of the TU and `NanoAviDemux.h`,
the caller in `NanoMenuVideo.cpp` (library-scan
metadata probe and fed-mode playback), and its
`[core]` placement in `nano/build/sources.txt` /
`nano/Android.bp`. Built the `NANOAVI_TEST` host
main from a base extract under ASan/UBSan and ran
it against crafted AVIs (own generator): baseline
idx1, zero-size frame, duplicate idx1 entries,
idx1-less scan, two-video/two-audio streams,
`strf` before `strh`, OpenDML second segment,
WAVE_FORMAT_EXTENSIBLE audio, negative height /
zero fps, and 1 GiB claimed `strf`/`idx1` sizes in
sub-kilobyte files. No test in the tree links this
TU: `NANOAVI_TEST` is defined nowhere in the build,
so the host main is the only test surface and it is
not wired into any suite. Deduped against the
`NanoMenuVideo`, `NanoTsDemux`-adjacent media, and
compat-stub reviews: the MJPEG-no-codec and
div3/H.264-in-AVI fallbacks are deliberate and
documented, not re-filed.

Verdict: the common case is handled carefully —
word-aligned chunk walking, relative-vs-absolute
idx1 offset detection, suffix fallback when stream
kinds are unknown, VOL extraction from the first
frame when `strf` carries no extradata, a mime
gate so unsupported codecs fall back cleanly, and
a worker whose blocking feeds all honour stop/seek.
The weaknesses are identity and bounds: stream
identity is recorded and then ignored, container
sizes are trusted before they are checked against
the file, OpenDML files are silently truncated to
their first segment, and the index is trusted
entry-by-entry after a one-entry probe.

## Medium-high

1. **Claimed chunk sizes allocate before any bounds
   check.** `parseStrl` does
   `std::vector<uint8_t> f(csize)` and `parseIdx1`
   does `std::vector<uint8_t> buf(size)` plus
   `mSamples.reserve(size/16)`, all straight from
   the file's own size fields, never clamped to
   the parent chunk, the RIFF size, or
   `mFileSize`. Probe-verified: a 586-byte file
   claiming a 1 GiB `strf` and a 646-byte file
   claiming a 1 GiB `idx1` each peaked at ~1 GiB
   RSS and ~3 s before the read failed and parsing
   continued. A 4 GiB claim, or several large
   claims in one file, is a `bad_alloc` with no
   catcher anywhere up the stack — and this parser
   runs unprompted during the library scan
   (`NanoMenuVideo.cpp` probes every `.avi` for
   metadata), so merely having the file in a
   scanned folder is enough. The same trust
   extends to `readSample`'s resize, bounded only
   because idx1/scan already checked the sample
   against the file size.

2. **Stream identity is recorded, then ignored:
   every video/audio stream is fed to the one
   sink.** `parseStrl` overwrites `mVideo`/`mAudio`
   per stream, so with two video or two audio
   streams the *last* one's codec parameters win
   (probe-verified: `VIDEO stream#3`,
   `AUDIO stream#2`), while `mStreamKind` still
   marks all of them and the worker routes purely
   on `s.kind`, never comparing `s.streamIndex`
   with `mVideo.streamIndex`/`mAudio.streamIndex`.
   A dual-audio AVI (common for DivX rips:
   commentary/second language) interleaves both
   tracks sample-by-sample into one decoder/ring;
   a second video stream is fed into a codec
   configured for the last stream's
   fourcc/dimensions/CSD. Sample PTS are likewise
   computed on one shared video counter and one
   shared audio byte counter across streams, so
   even the timing is the merged fiction.

3. **OpenDML AVIs are silently truncated to the
   first RIFF segment.** The top-level walk skips
   a second `RIFF`/`AVIX` segment as one opaque
   chunk, and `indx`/`ix00` superindexes and the
   `dmlh` total are never read. Probe-verified: a
   two-segment file reports only the first
   segment's samples and duration. That is the
   normal shape of any AVI over ~1–2 GiB — exactly
   the DivX/Xvid feature-length files this demuxer
   exists for — so such titles play to the segment
   boundary, report a short duration (resume/seek
   math included), and then EOS. Nothing warns;
   `open()` succeeds.

4. **idx1 is trusted after a one-entry probe, and
   a partial index suppresses the scan fallback.**
   Only the first entry's ckid is checked against
   the file to pick the offset base; individual
   entries are never verified to point at a chunk
   header of the claimed id/size, duplicates and
   out-of-order entries are accepted as-is
   (probe-verified: the same frame indexed twice
   plays twice with advancing PTS), and any
   non-empty result sets `mHadIdx1` and skips
   `scanMovi()` even if most entries were dropped
   as out-of-bounds — completeness against
   `dwLength` is never checked. Conversely a
   first entry that is `rec `/palette/bad rejects
   a usable index wholesale. Zero-size entries
   (dropped frames, a standard AVI encoding) are
   discarded in both idx1 and scan paths, so every
   later video PTS shifts one frame early per
   dropped frame against the audio clock
   (probe-verified: frame 3 stamped 0.040 s at
   25 fps instead of 0.080 s). `seekSampleForTime`
   additionally assumes keyframe PTS are monotonic
   in index order and stops at the first one past
   the target.

## Medium

5. **Seek lands on non-keyframes whenever idx1 is
   absent, and never seeks when keyframe flags are
   absent.** `scanMovi` marks every video sample
   `keyframe = true` ("unknown without idx1; assume
   keyframe"), so a seek or resume in a scanned
   file starts feeding the HW decoder at an
   arbitrary P-frame with no reference — corrupt
   picture until the next real keyframe, and the
   audio starts at the matching sample so the
   offset is baked in. The mirror case: an idx1
   whose flags carry no `AVIIF_KEYFRAME` makes
   `seekSampleForTime` return 0 for every target,
   so resume silently restarts from the beginning.
   Neither case is surfaced to the caller.

6. **Timing model ignores the stream headers it
   already parsed.** `dwStart` (initial delay) is
   never read for either stream, so audio/video
   start offsets encoded in the file are lost.
   Audio PTS are bytes/`avgBytesPerSec` even
   though `dwScale`/`dwRate` (samples-per-second
   in block units) were parsed and discarded —
   wrong for VBR MP3 where `avgBytesPerSec` is a
   muxer estimate, and zero/garbage
   `avgBytesPerSec` (including values that cast
   negative through `(int)rd32`) collapses all
   audio PTS to 0. Video fps has no fallback to
   `avih`'s `dwMicroSecPerFrame`: `dwScale`/`dwRate`
   of 0 gives fps 0, every PTS 0, and duration
   from the audio side (probe-verified). Duration
   is sample-count/fps, never reconciled with
   `dwLength`, so a truncated index shortens the
   title invisibly (see 4).

7. **`strf`/`strh` interpretation is one dialect
   each.** `strf` before `strh` is silently
   ignored because `kind` is still `STREAM_NONE`
   (probe-verified: video stream vanishes, title
   opens audio-only and the caller falls back).
   WAVE_FORMAT_EXTENSIBLE (`0xFFFE`) is not
   unwrapped to its SubFormat GUID, so extensible
   PCM/AC-3 — the form Windows muxers commonly
   write — is "not decodable" and plays silent
   (probe-verified). PCM `bitsPerSample` is parsed
   and ignored: 8-bit, 24-bit, and float PCM are
   fed to the ring as int16. Channels, sample
   rate, width, and height are unvalidated
   (negative height passes through as -240;
   zero/huge dimensions go to codec configure;
   `audioFedRate` invents 48 kHz for a zero rate
   while the samples are at whatever the file
   says). Video CSD is "everything after byte 40
   of `strf`", which for `BI_BITFIELDS` is colour
   masks, handed to the decoder as VOL; AAC
   (`0x00FF`/`0x1601`) extradata is collected but
   `audioDecodable` excludes it, so those titles
   are video-only despite the CSD plumbing.

8. **Chunk walking is not parent-bounded.** The
   top-level walk ignores the RIFF size and walks
   into appended data; `parseHdrl`/`parseStrl`
   compute `end = pos + size` unclamped to the
   file or the parent, and child sizes are never
   checked against `end`, so a child can read
   across its parent's boundary into following
   chunks and have those bytes interpreted as
   stream format. `scanMovi` descends into any
   `LIST` (not just `rec `) with no size bound,
   interpreting sub-chunks of e.g. an `INFO` list
   inside `movi` as samples if their ids happen
   to match. `readAt` treats `EINTR` as EOF.

9. **Worker/decoder lifecycle edges.** `start()`
   requires a non-null video sink despite the
   header's "either sink may be null", so
   audio-only AVI cannot play through it.
   `audioOpenDecoder()` overwrites `mMp3Codec`/
   `mAc3` without closing: a worker that ended at
   EOS leaves the decoder open, and a second
   `start()` without an intervening `stop()` leaks
   it (and `stop()` is also the only place the
   decoder is closed, so EOS alone holds it).
   MP3 feeding ignores `AMediaCodec_queueInputBuffer`
   failure and advances `inOff` even when the
   input buffer pointer was null, silently
   dropping audio; output `info.offset`/`info.size`
   are not checked against the buffer size; no EOS
   is ever queued to the MP3 decoder, so the tail
   is lost on finish and on seek-flush. A failed
   `readSample` in the worker silently skips the
   frame. Audio EOS is never signalled to the
   sink. `stop()` resets `mStop = false` after
   joining, so a `seekWorker`/`start` racing a
   concurrent `stop()` has no defined ordering —
   the class has no lock and its thread-safety
   contract is unstated, while the caller drives
   it from open/cancel/teardown paths.

## Cleared

Word alignment padding, relative-vs-absolute idx1
base detection on well-formed indexes, suffix
fallback mapping, `rec ` descent in the scan,
fourcc lowercasing with handler fallback, VOL
extraction before the first VOP, the mime gate
with clean caller fallback for MJPEG/div3, AC-3
accumulation across chunk boundaries, mono up-mix
and >2ch first-pair selection, back-pressure
loops honouring stop/seek, and `close()` joining
the worker before closing the fd all check out on
the presented shapes. The parser is genuinely
Android-free under `NANOAVI_TEST`; in production
it is a `[core]` TU that includes `NanoVideo.h`/
`NanoAudio.h`/NDK codec headers directly, with
the Linux side papered over by the compat
AMediaCodec shim — consistent with the established
media-core pattern, but it means the "thin worker
wiring" the header describes is inside the shared
file, not behind a seam.

## Gaps

Static review plus host probes of the parser only:
the worker, MP3/AC-3 decode, and fed sinks were
read, not run (no Android/NDK or Linux media
backend run, no device). Crafted AVIs are minimal
synthetic shapes, not a corpus of real muxer
output; OpenDML, extensible-audio, and dual-audio
prevalence in the wild is assessed from format
knowledge, not measured. Allocation probes used
1 GiB claims; behaviour at the 4 GiB claim and on
the handheld's memory limits was not observed.
