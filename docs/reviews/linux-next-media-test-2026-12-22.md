# Adversarial review: `nano/platform/linux/tests/media_test.cpp`

Queue base `373eaef6` (714 lines, 14 cases). Byte-identical at current
`linux-next` tip `b7f38abd` (no delta); `mk.d/media.mk` and the CI
workflow are likewise unchanged at tip. Review only; no fixes.

Dedupe: the `ndk_media_ffmpeg.cpp` review already filed the back end's
own defects (unmapped-codec tracks, oversize samples, zero-track open
success, seek landing, custom-IO trust, state surviving stop), and the
`media_apps_ffmpeg_test.cpp` review proved the FFmpeg-7 gate excludes
that suite from CI and that its fixture failures all become invisible
skips. This suite shares the gate, the skip shape, and most of the
fixture harness; below cites those findings and adds what is specific
to this file — chiefly the cases that would stay green through the
very regressions they exist to catch.

Evidence: full read of the file, `mk.d/media.mk`, `platform.mk`,
`.github/workflows/host-tests.yml`, `compat_test_util.h`, `NanoAc3.h`,
the subject's `setDataSource`/`setDataSourceCustom`, and the prior
back-end and sibling-suite reports. A `make -n` of `platform.mk` at
base on this VM (FFmpeg 9.1 runtime, no development headers) printed
"media_test left out (no FFmpeg 7 development files…)" and planned no
`media_test` binary. The suite was not compiled or run here: matching
FFmpeg development headers are not installed on this VM.

Verdict: the right integration surface — real back end, real
`imagereader_linux.cpp`, real Linux `NanoAc3`, hardware decoding
pinned off, exact MIME/rate/channel assertions, an exact picture
count in both H.264 cases. But CI never builds it, every fixture
failure is an invisible skip, the decode oracle counts bytes and
pictures without looking at content, and three of its named checks
(seek landing, image-reader delivery, E-AC-3 group consumption) pass
under a no-op or dropping implementation. As written it is a
developer-machine smoke test, not a regression gate.

## Medium-high

1. **CI never builds this suite either, and nothing fails because of
   it.** `mk.d/media.mk:26-28` requires `libavcodec >= 61` (FFmpeg 7)
   via pkg-config and otherwise only prints an `$(info)` line and
   drops `media_test` from `PLAT_TESTS`. CI runs `ubuntu-24.04`
   (`host-tests.yml:35`) and installs that release's FFmpeg `-dev`
   packages (`host-tests.yml:50-52`), which are FFmpeg 6.1 /
   `libavcodec60` — so the gate rejects exactly what CI installed,
   the same omission the sibling review proved for
   `media_apps_ffmpeg_test`. `platform.mk`'s summary loop parses only
   "N tests, M failed" per program and sums whatever ran: no case
   floor, no skipped count, no notice that a whole program is
   missing. The header's "Written, not compiled yet (decision OA-36)"
   (`:25`) and the unchecked OA-36 box in `docs/linux/TEST-PLAN.md`
   are therefore still operationally true in CI. This is the only
   suite that exercises `imagereader_linux.cpp` and the Linux
   `NanoAc3` at all, so both ship with no automated run. Fix
   direction: FFmpeg ≥ 7 in CI (newer runner or pinned build),
   omission as a failure under `GITHUB_ACTIONS`, and a per-program
   case floor.

2. **Every fixture failure is a skip, and the skips that matter are
   the likely ones.** `writeTone`/`writeVideo` return one bool for
   encoder absent, muxer refused, allocation failure,
   `avcodec_open2` failure, and header/write/trailer failure
   (`:86-220`), and every case turns any of them into `GTEST_SKIP()`
   (`:363,381,402,409,429,443,449,459,486,531,564,618,688`). The
   encoder set is not what a distro FFmpeg 7 guarantees:
   `HeAacInAdts` needs `libfdk_aac` (the comment at `:401` concedes
   builds "rarely have" it, so the ADTS SBR-implicit config — a
   CU-MEDIA-CORE-12 decision — is effectively untested),
   `Mp3` needs `libmp3lame`, both H.264 cases need `libx264` or
   `libopenh264`, `OpusInOgg` prefers `libopus`. A host missing those
   silently skips the MP3 metadata, H.264, image-reader and HE-AAC
   cases — most of the suite's claimed coverage — and the summary
   still reads "14 tests, 0 failed" because the stand-in counts
   skipped cases in the total and `platform.mk` never parses a
   skipped count. Fix direction: distinguish "encoder/muxer absent"
   (skip) from fixture construction failure (fail), report skipped
   counts, and require the full encoder set in the CI profile.

## Medium

3. **The seek check passes if seek does nothing.**
   `H264SamplesAreAnnexB` reads the first sample (position: sample 0,
   time 0), then seeks to 300 ms with `SEEK_PREVIOUS_SYNC` and asserts
   only `0 <= landed <= 300000` (`:553-557`). The fixture's GOP is 5
   frames at 25 fps (`:195-197`), so key frames sit at 0 and 200 ms
   and a correct landing is 200 ms; a `seekTo` that returns
   `AMEDIA_OK` without moving — or that always rewinds to 0 — passes.
   The back-end review's finding 7 (seek success does not mean the
   requested landing) is exactly the regression this case should pin
   and does not. Assert `landed == 200000` (and the sample after it),
   as the sibling suite's audio-seek bounds do.

4. **The image-reader case never checks that images arrive.**
   `H264IntoAnImageReader` counts pictures from codec output buffers
   (`runCodec`, `:580-584`), renders into a reader with
   `maxImages = 8` (`:573`), and acquires only after the whole clip
   has run. A reader/window path that drops every frame but the last
   — queue-full behaviour with 10 frames and no consumer during the
   run is precisely where that happens — passes: the one acquired
   image is checked for dimensions and plane geometry only
   (`:585-601`), never for content, so black or garbage planes pass
   too; `ps` (pixel stride) is fetched and never asserted (`:598`);
   and the plane-length bound `len >= rs * (h-1)` (`:600`) allows the
   last row to be a single byte. NanoVideo's YUV path consumes plane
   bytes and strides, so content (the fixture is a known gradient
   with neutral chroma) and per-frame acquisition are the assertions
   that matter. The fed path has the same content blindness:
   `FedH264FromCsdKeys` asserts picture count and `color-format == 19`
   (`:643-652`) but never reads an output byte.

5. **The decode oracle counts, it does not verify.** `runCodec`
   (`:267-310`) ignores `info.offset`, PTS, order and buffer
   contents; audio samples are `info.size / 2 / channels` (`:301`)
   with the 16-bit assumption taken from the format only in
   `checkTone`, after the counting; queue/dequeue results are dropped
   throughout (`:274-308`), a null input buffer becomes EOS
   (`:277-280`), and `decodeAudio` collapses create/configure/start
   failure into a default `Decoded` (`:330-331`), so distinct
   breakages present identically. Tolerances are wide: 0.9–1.2× of a
   second of samples (`:355-356`), duration ±10% (`:375`). The
   fixture tone is the same 440 Hz in every channel (`:166-179`), so
   the 5.1→stereo downmix case (`:452-454`) cannot distinguish a
   real downmix from one channel duplicated or silence in one ear,
   and no case could tell the right segment from the wrong one.
   Per-channel distinct tones and a content/PTS check would make the
   oracle mean something; this is the sibling review's finding 3 in
   this file's own copy of the harness.

6. **The E-AC-3 group case checks consumption, not decoding.**
   `NanoAc3KeepsEac3GroupsWhole` builds a dependent frame that is a
   valid header over 122 zero bytes (`:499-509`) and asserts the
   whole group is consumed (`:521-522`) but never checks `pcm` or
   `rate` after the group decode — a decoder that silently rejects
   the dependent substream, or the whole group, while reporting the
   bytes used passes. The cuts presented are 3 and 64 bytes into the
   dependent frame (`:515-520`); not presented: a cut exactly at the
   dependent header's end, two dependent substreams, a dependent
   frame first, an independent frame immediately after a group in
   one buffer, or garbage between groups. `NanoAc3DecodesWholeFrames`
   likewise feeds a 100-byte partial and then restarts from byte 0
   (`:467-470`) rather than presenting the remainder as the next
   call, which is the caller contract (`NanoAc3.h`: "a trailing
   partial frame is left for the next call"); decode-after-`free()`,
   double `init()`, and resync after a garbage prefix (the TS/AVI
   callers' shape) are absent.

7. **Negative coverage is one case, and the filed failure shapes are
   unpinned.** `UnknownTypesAndNames` (`:706-714`) is the only
   negative case: unknown MIME, unknown codec name, and an
   `http://` location (rejected before any network use — cleared
   below). Nothing presents a corrupt, truncated, or empty file; a
   zero-track open; an unmapped-codec track; a sample larger than
   the codec's input capacity; a seek past EOF or with an invalid
   mode; configure with a mismatched MIME; or reuse after
   stop/re-configure — each a filed back-end finding (4, 5, 7, 9,
   15) with a reachable Nano caller, and each would stay green here
   through both the defect and a regression of its fix. The custom
   data source case is happy-path only (`:685-704`): `memReadAt`
   returns -1 at EOF (`:669`), and no short read, backward seek,
   read error, unknown size, or failed `setDataSourceCustom` close
   count is presented, though the back end's custom-IO trust is
   finding 11. A handful of small negative cases belongs in this
   suite, since it is the platform-level one.

8. **One dialect per behaviour, generated by the library under
   test.** Every fixture is written by the host FFmpeg's own muxers
   (`:86-220`), so container shape is canonical by construction —
   never a file from Android, a tagger, or a broadcaster. Metadata
   is pinned for FLAC Vorbis comments (title/artist/mime, `:418-425`)
   and MP3 title only (`:434-438`, with the file format not even
   null-checked at `:433`); MP4 tags, album/track/duration keys, and
   attached pictures are absent. `AacInAdts` checks only that the
   first sample has no ADTS sync word (`:390-394`); the csd-0 bytes
   the decision (CU-MEDIA-CORE-12) actually specifies are never
   asserted here. Multi-track selection (audio+video, the IPTV
   shape), sample flags/keyframe marking, `getSampleSize`, and
   E-AC-3 through the extractor/codec path (as opposed to
   `NanoAc3`) are all unpresented.

## Low

- The fixture harness is a second copy of the sibling suite's:
  `encodeAndWrite`, `Muxer`, `writeTone`, `writeVideo`, `runCodec`
  and friends (~280 lines) exist in both
  `media_apps_ffmpeg_test.cpp` and here, already diverged (cover
  art and seek modes there, image reader and `NanoAc3` here). Every
  oracle fix has to be made twice; a shared test header is the
  obvious extraction.
- Fixture-writer results are partly ignored: `av_frame_alloc` is
  dereferenced unchecked (`:156-157`, `:200-201`),
  `av_channel_layout_copy` (`:160`) and `av_dict_set` (`:109-110`)
  returns are dropped, `sampleFormatFor` hard-codes each encoder's
  sample format by name (`:135-140`) so an encoder whose accepted
  format changes becomes a skip rather than a failure, and the tone
  loop writes whole frames past the requested second (`:163-183`),
  which the 0.9–1.2× tolerance then absorbs.
- `openExtractor` ignores `fstat` failure and does not null-check
  `AMediaExtractor_new()` before `setDataSourceFd` (`:229-241`);
  `findTrack` dereferences the track format without a null check
  (`:247-251`). Harmless on these fixtures, brittle as the helper
  other cases copy. `decodeAudio` calls `AMediaCodec_stop` even
  when configure/start never succeeded (`:332-335`) and every
  `stop` result in the file is ignored, so the subject's
  stop-from-any-state behaviour is exercised but never pinned.
- Fatal assertions leak: an `ASSERT_*` after `openExtractor` or
  codec creation returns without deleting extractor/codec/reader
  (e.g. `:573-579`, `:586`), so under leak detection the original
  failure is reported through a leak instead of cleanly. RAII
  wrappers would remove the class.
- `SetUp` sets `persist.thimsy.video.hwdec=off` in the fresh store
  and restores nothing (`:338-341`); fine while this binary holds
  only these cases, a trap for the next suite linked into the
  program. The 20000-iteration guard in `runCodec` (`:271`) with
  2 ms dequeue timeouts lets a wedged codec burn ~80 s per case
  before failing, with no deadline assertion to name it.

## Checked and cleared

- The integration is real where it runs: production
  `ndk_media_ffmpeg.cpp`, `imagereader_linux.cpp`, `NanoAc3Ffmpeg.cpp`
  and the media helpers are compiled in (`mk.d/media.mk:30-32`)
  under the platform harness's ASan/UBSan wiring, hardware decoding
  is pinned off per case (`:340`), fixtures live in a per-case
  scratch directory, and the extractor-fd close mirrors NanoVideo
  (`:236`).
- Exact where it asserts: MIME strings, rate, channels and PCM
  encoding per format (`:345-356`), FLAC title/artist/mime, the
  ADTS sync-word absence, HE-AAC output rate (which would catch the
  88.2 kHz core-rate mistake if the case ever ran, `:398-405`),
  Annex B start code and zero first-sample time (`:549-552`),
  exact 10-picture counts in both H.264 cases, `color-format == 19`
  on the fed path, and the custom source's single close (`:702`).
- The `http://example.invalid/stream` case does not touch the
  network: the subject rejects any `://` location other than
  `file://` before opening (`ndk_media_ffmpeg.cpp:926-932`), so the
  case is deterministic.
- Architecture: this is a Linux-platform test of a Linux back end
  behind the shared NDK/NanoAc3 seams; nothing here forks shared
  logic, and `NanoAc3` is exercised through the same header Android
  uses. The duplication is test-harness-level (above), not a seam
  break.

## Refactors, in leverage order

1. Make CI actually run it: FFmpeg ≥ 7 in the workflow, omission and
   skips as failures there, skipped count parsed in `platform.mk`,
   a case floor for the program.
2. Split fixture failure from encoder absence; require
   `libx264`/`libmp3lame`/`libopus` (and decide `libfdk_aac`'s
   HE-AAC case: provide it or move the assertion to a fixture that
   does not need it) in the CI profile.
3. Pin the three named checks: exact seek landing (200 ms), image
   content/strides with per-frame acquisition, and E-AC-3 group PCM
   output; present the remainder-after-partial `NanoAc3` contract.
4. Strengthen the oracle: per-channel distinct tones, content and
   PTS/order assertions, checked queue/dequeue results.
5. Add the negative cases for the filed back-end findings
   (corrupt/truncated/empty, zero-track, unmapped codec, oversize
   sample, seek past EOF, stop/re-configure reuse, custom-source
   short reads and errors).
6. Extract the shared fixture harness so this suite and
   `media_apps_ffmpeg_test.cpp` stop diverging.

## Gaps

- Not compiled or run here: this VM has the FFmpeg 9.1 runtime but
  no development headers/pkg-config entries, so `media.mk`'s gate
  drops the suite (demonstrated with `make -n` at base); whether it
  compiles against FFmpeg 7/8/9 headers, and whether all 14 cases
  pass where it does build, is unverified. The header and
  TEST-PLAN both still say "not compiled yet (OA-36)".
- No device run: hardware decoding, the real image-reader/GL path,
  and V4L2 are out of scope here by design (`hwdecode_test` covers
  policy only).
- Mutation claims (no-op seek, frame-dropping reader, silent
  dependent-substream rejection) are by construction from the
  assertions as written, not from running mutated subjects, since
  the suite does not build on this VM.
