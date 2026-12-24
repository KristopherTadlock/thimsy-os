# Adversarial review: `nano/test/host/compat/imagedecoder_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (476 lines, 16 tests). The test,
`nano/compat/src/imagedecoder.cpp`, and `compat.mk` are byte-identical at
current linux-next tip `3f3bc53d`, so the findings stand at tip.

Deduped against the `imagedecoder.cpp` review (GIF slurp and frame-rect
bounds, `createFromFd` reserve/non-regular fds, resample cross term,
ISO-BMFF caps and header/decoder differentials, animation/alpha
misreporting, exception escape, JPEG/WebP fixture absence, and its
test-false-confidence notes) and the `imagedecoder_isobmff_test.cpp`
review (decode tests compiling/skipping away, no count/skip floor,
one-dialect ISO fixtures, corrupt sweep limits). Cited, not re-raised;
what follows is this file's own false confidence.

Run evidence: standalone ASan+UBSan build of the base extract (libpng
present; no libjpeg/libwebp/giflib/libavif headers on this VM):
**14 passed, 2 skipped** (GIF decode, JPEG/WebP). A combined run of
thirteen disjoint subject mutations also passed 14/2. The ScratchDir
shape was probe-verified with a bad `TMPDIR` (files created at `/`,
removed afterwards).

## Verdict

The centre is exact where it runs: sniffing for every format, PNG/JPEG/
GIF/WebP header geometry and alpha, premultiplied resampling in both
directions, all eight orientations pixel-for-pixel, PNG decode straight
and premultiplied with stride padding untouched, crop, scale, sampled
size, and GIF compositing with frame durations and rect. The weakness
is identity and dialect at the joins: several assertions are satisfied
by two independent causes at once, the hand-built header fixtures
speak one spelling of each format, whole API functions are never
called, and the two decode paths Nano's theme art actually uses most
after PNG — JPEG and WebP — are an unconditional skip even where CI
installs their libraries.

## Medium-high

### 1. JPEG and WebP decode skip unconditionally, including in CI

`ImageDecoderJpegWebp.NoFixturesYet` (`:472-476`) is a bare
`GTEST_SKIP()` with a TODO saying there is no encoder on "this
machine". CI (`.github/workflows/host-tests.yml`) installs
`libjpeg-turbo8-dev` and `libwebp-dev`, and `compat.mk` links whatever
headers exist, so on the only CI there is, `decodeJpegStored`, the
EXIF-orientation-through-the-API path, still WebP, and animated WebP
(including repeat count, frame rect/dispose/blend, and the
libwebpdemux-absent shape) execute nowhere while the suite is green.
The imagedecoder review filed the missing fixtures; the mechanism is
worse than a library skip — nothing about the environment can make
this test run, and `compat.mk` counts skips without failing on them,
so the TODO can outlive every other signal. The same shape, weaker,
covers PNG and GIF: both skip on a missing library with no floor, so
a build machine that loses libpng/giflib headers silently loses the
only real-decode coverage this file has. Fix: commit small JPEG/WebP
fixtures (they do not need a local encoder, only bytes), and make the
skip conditional on the library actually being absent, with a
required-libraries mode in CI.

### 2. ScratchDir failure aims the fd tests at the filesystem root

`EmptyFdIsIncomplete` (`:346-354`) and `FromFd` (`:415-432`) never
check `dir.path()`. `compat_test::ScratchDir` leaves `path_` empty
when `mkdtemp` fails, and `operator/` then yields `/empty.png` and
`/a.png`. Probe-verified: with `TMPDIR` pointing at a nonexistent
directory, both tests pass and create those files at `/` (this VM runs
as root; on a developer machine they would fail with a misleading
`ASSERT_GE(fd, 0)`, and anywhere the root is writable they truncate
whatever `/a.png` already is). `StoreTest` in the same helper header
asserts the path is non-empty; these two tests are the ones that
don't. A full `/tmp` — the exact condition this loop keeps hitting —
is enough to trigger it.

### 3. Thirteen subject mutations pass; several are whole behaviours

Each applied together in one rebuilt run, all green at 14 passed /
2 skipped: JPEG/GIF/BMP/HEIF/AVIF mime types all wrong (only WebP at
`:145` and PNG through the API at `:366` are pinned); EXIF
little-endian (`II`) parsing broken (the fixture builder emits only
big-endian `MM`, `:88-90`); header side-swap narrowed to orientation
6 only (5, 7, 8 never presented to `readHeader`, though
`applyOrientation` is pinned for all eight); GIF transparent-index
alpha detection deleted (the one fixture has both a transparent index
*and* a partial second frame, `:184-192`, so either cause alone
satisfies `hasAlpha`); VP8X alpha/animation flag masks swapped (the
fixture sets both, `0x12` at `:211`); VP8 scale bits no longer masked
off the 14-bit size (fixture has none); PNG colour type 0 (grey)
reported as having alpha (types presented: 2, 4, 6 — never 0 or 3);
`resultToString(SUCCESS)` wrong (only `FINISHED` and an unknown code
are pinned, `:308-309`); sampled-size rounding changed from floor to
ceil (2 sampled by 2 is 1 either way, `:405-408`). Individually minor,
together they show the header suite pins one spelling of each format
and several assertions with two independent causes.

### 4. Whole API functions are never called

Nothing in the file calls `AImageDecoder_setDataSpace`,
`AImageDecoderHeaderInfo_getAndroidBitmapFormat`,
`AImageDecoderHeaderInfo_getDataSpace`,
`AImageDecoderFrameInfo_getDisposeOp`,
`AImageDecoderFrameInfo_getBlendOp`, or
`AImageDecoder_setInternallyHandleDisposePrevious`. Their null-input
behaviour, the sRGB/unknown dataspace acceptance rule in the public
header, and the dispose/blend values a GIF frame reports are
therefore unpinned in both directions — a regression to returning
success for any dataspace, or dispose op 0, is invisible. The
argument-check test (`:296-314`) likewise covers a subset of the null
surface: no null header-info getters, no null `pixels` with a live
decoder, no null frame-info getters, no `computeSampledSize` null
outputs, no `getFrameInfo`/`rewind`/`getRepeatCount`/`isAnimated`/
`getMinimumStride` on null, and `FrameInfo_create`'s default rect,
alpha, dispose and blend are unchecked (only duration 0).

### 5. Create/decode failure mapping is asserted for unsupported only

The API-level error taxonomy is pinned for junk, BMP, HEIF-without-
library, and missing-library formats (`:316-344`), plus empty-fd
incomplete. Never presented through the API: a truncated PNG
(`INCOMPLETE` vs the header reader's `Incomplete`), an invalid header
for a supported format (`INVALID_INPUT`), a header-valid but
corrupt-IDAT PNG (decode-time error, and whether the decoder stays
usable), an over-`kMaxPixels` header, or a GIF whose header counts
frames the decoder then rejects. `dec` being reset to null is checked
for the first argument failure and the missing-library loop, but not
for incomplete/invalid/unsupported creates after a sentinel. A swap of
the `Incomplete`/`Invalid` mapping in `createFromBuffer` — the
distinction callers use to decide "wait for more bytes" vs "give up" —
passes this suite.

## Medium

- **Header fixtures one dialect each.** PNG: tRNS only immediately
  after IHDR with a 6-byte payload, no ancillary chunk before it, no
  tRNS after IDAT (must not count), no palette/grey types, no invalid
  colour type or bit depth, chunk-length overflow/truncation shapes
  absent; the builder writes zero CRCs, so the reader's CRC blindness
  is load-bearing but unnamed. JPEG: one EXIF entry, orientation
  values 1/3/6 only, no APP0/XMP APP1 before EXIF, no fill bytes or
  restart markers, no progressive SOF2, invalid orientation 0/9 and
  non-SHORT type unpresented. GIF: GIF89a only (87a sniff/header
  unpresented), no single-frame still, no local colour table, no
  finite/zero repeat count at header level. WebP: VP8X flags only
  both-set, VP8L alpha only set, no truncated/invalid-start-code
  cases per subformat, RIFF/chunk size fields written as zero/payload
  size and never varied, so the reader ignoring them is unpinned.
- **Sniffing is one spelling per format.** No truncated prefixes just
  below each threshold (7-byte PNG signature, 2-byte JPEG, 11-byte
  WebP), no RIFF-but-not-WEBP, no `ftyp` brands beyond `heic` and
  `mif1`+`avif` (the isobmff review's brand mutations cover part of
  this), and `mimeType` pinned for two of eight formats (finding 3).
- **PNG decode composition is one path.** One 2×2 RGBA8
  non-interlaced fixture: no palette/grey/16-bit/interlaced/tRNS
  decode, no opaque-alpha header flags, crop and target size never
  combined (crop coordinates are documented as target-output space;
  only crop-at-native then scale-after-clearing is presented), no
  upscale, no non-square target, no `setTargetSize` refusing to
  strand an existing crop, sampled size only at an exact divisor,
  stride not a multiple of 4 unpresented, minimum stride after
  scaling unchecked, decode-twice and setter-after-decode unpresented.
- **GIF decode assertions are partial where they run.** Frame rect
  top/bottom unchecked (left/right only, `:461-463`), dispose/blend
  never read (finding 4), premultiplied GIF output never checked
  (unpremultiplied is set before the first decode), no disposal
  background/previous, local palette, interlace, finite repeat, zero
  delay, advance-without-decode, decode-after-finished frame info, or
  crop on an animated decoder. On this VM the whole test skipped, so
  these are by construction from the assertions, not observed.
- **Resample/orientation edges.** No identity resample, one-axis-only
  shrink/grow, non-integer ratio, padded source/destination strides
  in the direct `resample` calls, `hasAlpha=false` with non-255 alpha
  bytes, fully transparent colour handling beyond the one
  premultiplied case, or rounding ties; orientation checks only the
  red channel, and invalid orientations 0/9 (identity by default
  branch) are unpresented. `premultiply` is exercised only through
  PNG decode, never directly with a padded stride.
- **No count or name floor.** Deleting any test, or filtering the
  binary through inherited `GTEST_FILTER`, is green; `compat.mk`
  totals whatever ran. (Same mechanism as the isobmff review's
  finding 1, cited there for the decode half; here it also covers the
  always-on header half.)

## Checked and cleared

Sniff results for all eight format values on well-formed prefixes;
PNG RGB/RGBA/grey+alpha/tRNS alpha and zero-width refusal; JPEG
orientation 3 (no swap) and 6 (swap) header geometry; GIF animated/
alpha header on the two-frame fixture; VP8/VP8L/VP8X dimensions;
area-average shrink, premultiplied alpha filtering both output modes,
bilinear grow corners; all eight orientation mappings; null-decoder
argument checks that are present; unsupported junk/BMP/missing-library
mapping; empty-fd incomplete; PNG premultiplied and straight pixels
exact, stride padding untouched, too-small stride/size refusal, crop
to one pixel and out-of-bounds crop refusal, 1×1 scale alpha,
invalid scale/sample refusals, still-image advance refusal; PNG
from-fd after close; GIF frame compositing, durations, infinite
repeat, animated scale refusal, finished/rewind cycle — the last
group by reading, since giflib is absent here.

## Gaps

Base extract only, built standalone with libpng; no libjpeg/libwebp/
giflib/libavif headers on this VM, so GIF decode was skipped here and
JPEG/WebP assessed from the unconditional skip and CI package list,
not observed. Mutation evidence is one combined run of thirteen, not
each isolated. No Android device comparison for the API semantics
(dataspace, dispose/blend defaults, error taxonomy) — taken from the
public header's own contract. Tip assessed by diff (byte-identical),
suite not re-run at tip. Extract cleaned up.
