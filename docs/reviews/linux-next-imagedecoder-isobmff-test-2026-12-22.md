# Adversarial review: `nano/test/host/compat/imagedecoder_isobmff_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,046 lines, 20 tests). Test and subject
(`nano/compat/src/imagedecoder.cpp`) byte-identical at current linux-next
`b9d9665c`; PR #164 (`remove/drastic-runner`, `af0ddc04`) does not touch
either.

Deduped against the `imagedecoder.cpp` review (repeated-`ipma`/`iinf`
caps, duplicate/empty transformative properties, transform order,
header/decoder differentials, HEIF grid tile work, animation/alpha
misreporting, the HEIF truncated-accepts-success check, JPEG/WebP
fixture absence) and the main adversarial review. Cited, not re-raised;
what follows is the test file's own false confidence.

Run evidence: standalone ASan+UBSan build of the base closure
(test + `imagedecoder.cpp`, libpng only — this VM has no libavif or
FFmpeg headers, and compat.mk's 6 GB memory guard was not bypassed):
**11/11 passed**. The 9 decode tests are compile-time absent here, which
is itself finding 1. Twelve subject mutations were rebuilt and run;
all twelve stayed green (finding 3).

## Verdict

The always-on half is genuinely good: box-by-box fixtures, the full
orientation table against hard-coded EXIF values, clap arithmetic with
fractional/outside/zero-denominator refusals, alpha URN discrimination,
the avis still-vs-track matrix, and an every-byte-flipped /
every-length sweep under sanitizers. False confidence concentrates in
three places: the decode half's presence in CI, the fixture builder's
single dialect of ISO-BMFF (every version field, width and flag is the
smallest one), and assertions that accept any outcome.

## High

### 1. The HEIF decode tests do not exist in CI; the AVIF ones can skip to nothing

The 9 decode tests are behind `#if TEST_HAVE_AVIF_API` /
`TEST_HAVE_HEVC_API` (`:44-60`), so absent headers delete them from the
binary rather than skipping them, and each surviving test then
`GTEST_SKIP`s on no library or no encoder (`:684-686` and siblings).
CI (`.github/workflows/host-tests.yml`, ubuntu-24.04) installs
`libavif-dev` and FFmpeg dev packages, but Ubuntu 24.04's FFmpeg is
6.1 (libavformat 60), below compat.mk's `libavformat >= 61.7.100`
(FFmpeg 7.1) gate for `NANOCOMPAT_WITH_HEIF_FFMPEG` — so
`HeifDecode.*` (single item, grid stitch/cut/turn, clean aperture via
fd, truncated) is never compiled in CI, and `decodeHeif`'s tile-grid,
packet and blit paths have no CI execution at all. The AVIF tests run
only as long as Ubuntu's libavif keeps an AV1 encoder; if it loses
one, all five skip and nothing fails: compat.mk's `check-compat`
counts skips but never fails on them, there is no per-program
test-count floor, and `linux/tests/test_img.py` only string-matches
that the test is registered. Deleting any test from this file, or
filtering the binary via inherited `GTEST_FILTER` (compat.mk does not
scrub it), is likewise green. This is the imagedecoder review's
"real decode tests skip silently" with the mechanism pinned: for HEIF
it is not a skip, it is an absence, on the only CI there is.

### 2. The fixture builder speaks one dialect; real phone HEICs speak another

`metaBox`/`build` (`:142-245`) emit exactly one shape: `pitm`/`iinf`/
`iref`/`ipma`/`iloc` version 0, `infe` version 2, 16-bit item ids,
1-byte property indexes with the essential bit never set, one extent
per item in `mdat`, `hdlr` always `pict`, grid payload version 0 with
16-bit output size. The parser branches for the other dialect —
version-1 `pitm`/`iref` (32-bit ids), `infe` version 3 (32-bit id) and
versions 0/1 (no type), `ipma` version ≥1 and flags&1 (15-bit indexes),
the essential-bit mask, `iloc` variants the HEIF decoder must walk,
version-1 grid payloads — are never presented. The essential bit is
not exotic: real HEIF writers mark `ispe`/`hvcC` essential, so the
mask at subject `:497` is on the path of every phone photo, and
removing it passes 11/11 (mutation-verified). The builder cannot even
express the other dialect: `put16` silently truncates item ids, counts
and reference targets, `put8` truncates property indexes past 255, and
`box()` truncates sizes past 4 GiB, so a future fixture that tries
fails as a corrupt file rather than a builder error. TODO.md already
asks for a real phone HEIC fixture; until it lands, this suite proves
the parser reads files written the way the test writes them.

### 3. Twelve subject mutations pass; several are whole behaviours

Each rebuilt and run against the 11 always-on tests, all green:
essential-bit mask removed; `iovl` (overlay) coded-format removed;
`infe`/`pitm`/`iref` wide-id branches broken to 16-bit; `ipma`
wide-index branch removed; `tkhd` version-1 skip broken; nested
grid-of-grid allowed (depth check loosened); clap denominator cap
removed; alpha URN exact-match loosened to prefix; `heis` dropped from
the HEIF brand list; `avis` dropped from compatible-brand sniffing.
Individually some are minor; together they show the header suite pins
the happy dialect and the documented matrices, not the parser's
version/width/brand surface. Overlay primaries, version-1 boxes and
several brands could regress or be deleted with no signal.

## Medium-high

### 4. The corrupt sweep never decodes, and its truncation half asserts almost nothing

`CorruptAndTruncatedFilesAreSafe` (`:511-543`) flips every byte of one
fixture three ways and, on header success, asserts only width/height
> 0; `AImageDecoder_createFromBuffer` success is met with delete, never
`decodeImage` — so a flip that makes decode read out of bounds, loop,
or allocate the subject review's repeated-box totals is invisible
(where no library is present, create returns unsupported before
parsing at all, and the sweep's create half tests nothing). The
truncation loop asserts `r != Unsupported || n < 12`: Ok, Incomplete
and Invalid are all accepted at every length, so a parser that calls a
12-byte prefix a whole image, or a complete file incomplete, passes.
No mutated case is checked for the specific result, dimensions,
orientation, alpha or animated flag, and there is no allocation/time
bound per case beyond the suite timeout. One fixture shape (AVIF,
alpha, clap, moov) is the entire mutation base: no grid, no HEVC
primary, no sequence track, no largesize/size-0 box.

### 5. Self-encoded fixtures, generous tolerances, no real file

AVIF fixtures are made by the same libavif that decodes them
(`encodeAvif`, `:654-680`), HEVC tiles by the same FFmpeg
(`encodeHevc`, `:857-913`) with a hand-written `hvcC` whose profile
fields are placeholders the decoder ignores (`:916-937`) — so `hvcC`
parsing, colour description (`colr`/`nclx`), 4:2:0/4:2:2/mono, 10/12-bit
and HDR signalling, Exif/thumbnail items, and every other encoder's
box layout are unexercised, exactly the TODO fixture gap. Colour
assertions allow ±24 (AVIF, quality 90, 4:4:4) and ±40 (HEIF flat
colours) per channel: a BT.601/BT.709 matrix swap or limited/full-range
error on these saturated primaries is within or near tolerance, and
only centre/half pixels are sampled, so chroma siting, tile seams
beyond the four quadrant centres, and edge rows are unchecked. The
grid fixture gives each tile its own `hvcC`; the shared-config grid a
phone writes is a different `decodeHeif` path.

### 6. Identity and duplicate shapes are never presented

No duplicate `ispe`/`irot`/`imir`/`clap`/`pitm`/`meta` (the subject's
last-wins behaviour from the imagedecoder review is unpinned either
way), no empty `irot`/`imir`, no property index 0 or out of range, no
association for a nonexistent item, no `iinf` count disagreeing with
its entries, no grid whose `dimg` is missing/self/cyclic or whose
tile count disagrees with its payload, no alpha reference pointing at
a non-primary item or reversed, no hidden primary, no second track or
disabled/fractional/rotated `tkhd`. `Refusals` (`:473-509`) covers six
shapes; the parser's other refusal arms (bad largesize, size-0 box
swallowing `meta`, trailing bad vs truncated box, caps) have no case.
`CleanAperture`'s bad-clap loop (`:386-391`) reuses `h` without reset
and asserts only width/height/cropWidth, so stale cropX/cropY from the
previous case would pass; a full-frame clap (crop == stored, subject
records no crop) and clap-after-irot ordering are untested.

## Medium

- **`UnsupportedWithoutTheLibrary` asserts nothing for AVIF when the
  library is present** (`:545-572`): the AVIF half is a bare `if`, the
  HEIF half has the else. On CI the AVIF unsupported path and the
  AVIF header-through-API path are both unasserted here (the decode
  tests cover the latter only when an encoder exists).
- **Sequence assertions accept any repeat count** (`:752-753`:
  infinite or ≥ 0), never read frame info after advancing, never
  assert frame rect/dispose/alpha, and never decode after `FINISHED`.
  One-frame sequences, alpha sequences and still+track size
  disagreement are absent; `AvifSequences`' header matrix never goes
  through `AImageDecoder` (animated flag, adjusted header).
- **Scaling is one downscale per format** (32×16→16×8 AVIF, 64→16
  HEIF): no upscale, odd target, crop-then-scale, stride padding,
  unpremultiplied output, or target-size refusal on stills. Alpha is
  one lossless case; premultiply is checked at one clear pixel.
- **`IrotAndImirFromTheFile` uses `heifOrientation` as its own
  oracle** (`:354`): the mapping is pinned by `OrientationTable`'s
  hard-coded values, but the file-level test would pass a wrong
  table entry as long as width/height swap consistently; mirror-first
  from the file is one case (imir,irot) of the twelve.
- **Builder fidelity traps**: `metaBox` is built twice in `build`
  (once to measure, once to emit) with `iloc` offsets derived from the
  first — correct today, but any future data-dependent size change
  silently desynchronises offsets; `afterMeta` moov placement is the
  only top-level variation (no `free`/`uuid`/largesize boxes, no meta
  after mdat, no second meta).
- **HEIF fd test is the only `createFromFd` case** and it is in the
  CI-absent half; offset/non-regular/sparse fd shapes belong to the
  imagedecoder review, but nothing here pins even the regular-file
  AVIF fd path.

## Checked and cleared

Orientation table values against EXIF semantics (all 12 irot/imir
combinations plus mirror-first), clap centre/offset/fractional/
outside/zero-denominator arithmetic, alpha URN acceptance and depth
rejection, HEIF-alpha-opaque, avis major-vs-compatible still/track
choice, item-type-over-brand format decision, grid ispe as image size,
refusal results for jpeg primary / missing primary / missing ispe /
zero size / cut meta / bad box size, sanitizer-clean byte-flip sweep
as far as it goes, AVIF still/irot/alpha/sequence pixel paths and
HEIF single/grid/clap paths where they run, compat.mk registration and
ASan+UBSan wiring for the always-on half.

## Refactors, in leverage order

1. Make absence fail: a CI configuration with FFmpeg ≥ 7.1 (or an
   explicit required-libraries mode) plus a per-program count/skip
   floor in compat.mk, so decode tests cannot compile or skip away.
2. Teach the builder the other dialect (version-1 boxes, wide ids,
   essential indexes, iloc variants, version-1 grid) and add the
   mutation-killing cases; land the TODO real-file fixtures.
3. Decode in the corrupt sweep (bounded), assert specific results per
   truncation band, and add grid/HEVC/sequence mutation bases.
4. Tighten colour tolerances with known-matrix fixtures, sample tile
   seams/edges, and pin sequence frame-info/repeat exactly.

## Gaps

Static review plus local sanitized run and mutations of the always-on
half only; no libavif/FFmpeg on this VM, so decode tests were read,
not run, and CI library versions are from the workflow's ubuntu-24.04
image, not a live run. Dedupe by prior report text.
