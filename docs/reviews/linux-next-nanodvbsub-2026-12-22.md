# Adversarial review: `nano/NanoDvbSub.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,159 lines). Byte-identical at current
linux-next `5567085d`; PR #164 (`af0ddc04`) does not touch it, so findings
stand at tip and survive #164. Evidence: static review against the header,
the sole caller (`NanoMenuVideo.cpp` probe/select/render), `NanoTsDemux`
(the sibling TS demuxer), plus host probes: the TU compiled standalone
(ASan+UBSan and plain) against synthetic TS files built for this review
(PAT/PMT/subtitle PES with hand-encoded PCS/RCS/DDS/ODS segments).
Deduped, cited not re-raised: NanoMenuVideo's DVB single-texture cache
thrash and signed size-check overflow in the render loop; Android.bp
licence-metadata declaration; NanoMenu.h god-object state.

## Verdict

The shape is right — a `[core]`, platform-free decoder with a small API,
lazy decode off the render thread, streaming reads instead of whole-file
load. The weaknesses are that it re-implements a second, weaker TS
demuxer beside `NanoTsDemux` (no PTS origin, no continuity handling, no
PES length), trusts every length/count in an untrusted file with no caps
and no exception boundary, and models the timeline/canvas as single
scalars (one canvas for the whole file, end = next set) where the format
has per-set state (DDS, page timeout). There are no tests at all for a
file that advertises standalone compilation.

## High

### 1. Timeline uses absolute PTS; playback position is PTS-normalised, so broadcast captures show nothing
`parsePesHeader` returns raw PTS/90000 (`:910-941`) and `open` stores it
directly as `startSec` (`:1144`). The caller compares against
`NanoVideo::position()`, which `NanoTsDemux` normalises to the first
video PTS precisely because "broadcast captures start the PTS at an
arbitrary 90kHz value, e.g. ~19300s" (`NanoTsDemux.cpp:665-673`); the
extractor path is likewise 0-based. This decoder never learns the
video/audio origin (it does not even read the PCR PID), so on exactly
the broadcast `.ts` profile DVB subtitles come from, every region sits
hours past the end of the position clock. Host-verified: a synthetic
stream with subtitle PTS 19300s yields region `19300.0-19308.0`. It only
works on remuxes whose PTS starts near zero. The 33-bit PTS wrap
(~26.5 h) is likewise unhandled, and `regions()` is documented "sorted
by startSec" (header) but never sorted — out-of-order or wrapped PTS
also breaks the close-previous-set logic (`:1133-1155`), which can emit
`endSec < startSec`.

### 2. No allocation caps and no exception boundary: a crafted region aborts Nano
Region width/height are raw 16-bit fields; `pixbuf.assign(width*height)`
(`:361-366`) allocates up to ~4.3 GB for one region, `render` then
resizes RGBA to `w*h*4` (~17 GB, `:728`), with up to 256 region ids and
~10k region-defs per page segment, none checked against the display
size. Nothing catches `std::bad_alloc` — not here, not in the caller's
worker thread — so it is `std::terminate` in-process. Host-verified:
65535×65535 region under a 1 GB address-space cap aborts with uncaught
`bad_alloc`. The same unbounded pattern repeats at every level:
`PesAssembler` accumulates until the next PUSI with `pes_packet_length`
read and discarded (`:915-916`), so a subtitle PID with no further PUSI
buffers the rest of the file; `open` retains the entire `pesList`, all
decoded `sets`, and the final RGBA timeline simultaneously (`:1045,
1097-1155`), and every display set is kept as full-size RGBA for the
whole recording even if identical to its neighbours. A long HD recording
is a memory problem even when well-formed; the abort flag is only polled
in the read loop (`:1052`), not during decode/render/timeline building,
so deselect-join (`vidDvbFree`) also waits out the unbounded part.

## Medium-high

1. **Canvas is one scalar for the file, and DDS is reset on every PTS
   change.** `decode` calls `defaultDdsInit()` whenever PTS changes
   (`:175`), so an HD display definition sent once (or on change, as
   encoders do) applies to one display set and the canvas reverts to
   720×576; `open` then publishes only the final decoder canvas
   (`:1119-1120`) for all regions. Host-verified: DDS 1920×1080 in the
   first set, none in the second → `displayWidth/Height` 720×576 and
   both sets scaled by it. Windowed DDS offsets are added (`:696-700`)
   but `maxX/maxY` clipping is ignored, region x/y/w/h are never clipped
   to the canvas, and a truncated DDS reads zero padding into a 1×1
   canvas (`:458-480`, no `segLen` check).
2. **Page timeout ignored; end time is "next set or +8 s".**
   `mPage.timeout` is parsed and never read. A subtitle whose clearing
   set is late/absent stays up until the next set however far away;
   host-verified timeout=2 with next set at +90 s → region `10.0-100.0`,
   and the last region always gets exactly 8 s regardless of its
   timeout. Conversely a non-clearing set that renders empty (regions
   referenced but not yet defined, character-coded objects) is treated
   as a clearing set and ends the previous subtitle (`:1140`).
3. **Probe claims any private-data stream is DVB subtitles.**
   `parsePmt` falls back to the first `stream_type == 0x06` PID when no
   subtitling descriptor (0x59) is present (`:840-867`) — teletext
   (0x56), AC-3, SCTE-35 and other private streams all qualify.
   Host-verified: PMT with only a teletext descriptor probes true.
   Only the first PAT program and first subtitle stream are considered;
   the descriptor's language, subtitle type and composition/ancillary
   page ids are discarded, and `decodeSegment` ignores `page_id`
   (`:274`), so multiple languages/pages in one stream merge into one
   timeline. PAT/PMT parsing checks neither table_id, current_next,
   version nor CRC (`:816-869`), and a truncated descriptor whose tag
   byte is 0x59 is accepted.
4. **Segment lengths are trusted against a zero-padding bit reader.**
   No handler validates `segLen` against the bytes remaining in the PES;
   `BitReader::read` past the end yields zeros (`:35-48`), so truncated
   PCS/RCS/CLUT/DDS segments mutate decoder state from invented zero
   fields instead of being rejected, and negative `segLen-2`/`segLen-1`
   skip arithmetic (`:305,332,404,461,490`) wraps the bit position.
   `decodeObject` forms `botField = topField + topLen` before its
   bounds check (`:511-519`). Render is gated on PCS version change
   only (`:304-312,188-193`): region/CLUT/object-only updates under an
   unchanged PCS version never render, an object segment arriving
   before its region composition is dropped as "not needed"
   (`:496-505`), and character-coded objects (coding method 1) render
   as blank regions that still clear the previous subtitle.

## Medium

- **TS layer is a second, weaker demuxer.** `probe` and `open` each
  carry a copy of the packet loop (`:963-1018` vs `:1020-1095`) that
  has already diverged (budget vs abort), beside `NanoTsDemux` which
  already parses PAT/PMT/PES with PTS-origin handling. Continuity
  counter is computed and ignored (`:877-886`, empty branch): duplicate
  packets are appended twice, missing packets silently corrupt the
  PES, transport_error/scrambling bits are unchecked, and sync loss is
  never recovered (`pkt[0] != 0x47` skips at fixed stride forever).
  192-byte M2TS / 204-byte RS packets are unsupported and
  `findTsAlignment`'s fallback (first 0x47 anywhere, `:765-778`) then
  misaligns the whole parse; files under 4 packets are rejected.
  `SectionAssembler` discards the pointer-field tail and any second
  section in a payload (`:780-813`) — masked by PSI repetition, but a
  PMT that only appears once can be missed, and `open`'s auto-detect
  likewise misses subtitle PES that precede the first PMT despite the
  comment claiming nothing is missed (`:1024-1028`; the caller passes
  the probed PID, so this bites API users, not the current caller).
- **PES header validation is thin.** `stream_id` is not checked for
  private_stream_1, PTS marker bits are not validated, and
  `headerDataLen < 5` with the PTS flag set reads PTS bytes out of the
  payload and starts the payload inside them (`:910-941`). No-PTS PES
  inherit the previous PTS (`:1106-1113`), so stuffing can re-emit a
  display set at a stale time.
- **Pixel-data map tables desync the field.** Data types 0x20/0x21/0x22
  (2-to-4, 2-to-8, 4-to-8 bit maps) are `break`n without consuming
  their 2/4/16 map bytes (`:561-566`, comment says "skip" but nothing
  is skipped), so map bytes are reinterpreted as pixel codes/end-of-line
  and corrupt the rest of the field. Unknown/reserved codes desync the
  same way. Region fill is also overridden on resize
  (`fill = !pixbuf.empty()`, `:364`) even when the fill flag is clear,
  invalid depth values fall through to 8bpp (`:706-716`), and stale
  pixels persist outside replaced object lists when size is unchanged.
- **Colour conversion is full-range BT.601 on limited-range values.**
  `ycbcrToRgba` (`:681-690`) applies no 16/235 expansion, so broadcast
  black (Y=16) renders dark grey and white (Y=235) never reaches 255;
  the default 8-bit CLUT is all-0xFF (`:243-246`), i.e. transparent
  magenta, so any region rendered before its CLUT arrives is invisible
  rather than default-coloured. (The c2b Cb/Cr swap at `:205-206` is
  inert: default 2-bit entries are grey, U=V=0.)
- **I/O errors are indistinguishable from EOF.** `read`/`pread`
  failures (including EINTR) and short reads all break the loop and
  return whatever partial timeline was gathered as success
  (`:966-968,1053-1054,1092`); `probe` has no abort and neither entry
  point uses `O_NONBLOCK`, so a FIFO path blocks in `open`/`read`
  beyond the reach of the abort flag. `close()` shrinks but a failed
  `open` leaves `mDisplayWidth/Height` at the last decoder values with
  `isOpen()==false`.
- **Licence/attribution gap.** Header and file state this is a
  "faithful translation of VLC's modules/codec/dvbsub.c" (LGPL-2.1+),
  but neither file carries a licence notice and `nano/NOTICE` does not
  mention VLC/DvbSub (it does list liba52, NanoSVG, rcheevos, SKK).
  Beyond the deduped Android.bp metadata finding, the translation
  itself is unattributed in-tree.

## Tests

None. No unit, e2e or fuzz target references `NanoDvbSub` anywhere in
the tree at base, despite the header advertising standalone g++
compilation — the easiest TU in Nano to host-test is untested, and it
parses an untrusted broadcast file in-process. The synthetic-stream
probes above (PTS offset, timeout, DDS reset, teletext fallback, huge
region) are all cases a small fixture suite would pin.

## Checked / cleared

- Streaming read in packet-aligned chunks; whole file never loaded.
- Object field bounds check exists (`segLen` vs top+bot, buffer end)
  and pixel emit is width-checked (`:539-577,579-585`); field rows
  cannot write outside the region pixbuf for in-range x/y.
- CLUT/region/page version-unchanged skip arithmetic is correct;
  default-CLUT reset on new CLUT version matches VLC.
- `probe` scan is budget-capped (8 MiB) and does not decode.
- Caller join/abort discipline around the worker (deduped to
  NanoMenuVideo review).

## Refactors, in leverage order

1. Share `NanoTsDemux`'s PAT/PMT/PES layer (or extract one TS reader)
   so PTS origin, continuity and PES-length handling exist once; pass
   the video PTS base into the timeline (or emit origin-relative times).
2. Cap everything the file controls — region/display dimensions vs
   canvas, PES size, region/page counts, total timeline bytes — and
   put an exception boundary in `open`; decode incrementally instead
   of retaining pesList + sets + timeline.
3. Per-display-set canvas and timeout: carry DDS dimensions and page
   timeout on each set/region; sort/unwrap PTS.
4. Validate segment lengths against remaining PES bytes before
   mutating state; consume map-table bytes; render on any
   page/region/CLUT/object change, not PCS version alone.
5. Descriptor-strict probe (0x59 required, language/page surfaced),
   then a fixture + fuzz target for the standalone TU.

## Gaps

Static review plus synthetic-stream host probes; no real DVB capture,
no device run, VLC behaviour taken from the file's own comments rather
than diffed against upstream dvbsub.c, dedupe by prior report text.
