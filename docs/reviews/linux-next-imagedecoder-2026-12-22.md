# Adversarial review: `nano/compat/src/imagedecoder.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,312 lines). Byte-identical at current
linux-next `54a8247f`; PR #164 (`remove/drastic-runner`, `af0ddc04`) does
not touch it.

Deduped against PR #160: NanoMenuPhotos H1/H2 (centre-crop extreme-aspect
allocation, ignored `setTargetSize`/`setCrop` on animated images,
library-wide automatic decode, whole-file probe, native-size PNG/GIF
decode), NanoMenu.h M5 (ES-DE animated cache byte budget), stb_image /
nanosvg untrusted-art decode. Cited, not re-raised; what follows is new
or a material extension at the shim level.

## Architecture verdict

The seam is the right shape and mostly well built: shared Nano code speaks
Android's `AImageDecoder`, Linux/host implement it on
libpng/libjpeg/libwebp/giflib/libavif/FFmpeg-HEIF behind
`__has_include` probing, one thread, no globals, header parsing
library-independent and shared with tests via `imagedecoder_internal.h`.
The weaknesses are budget accounting and failure semantics, not structure:
the only size gate is a pixel-*product* cap (`kMaxPixels = 1<<26`,
256 MiB RGBA, `:107`) that bounds neither aspect-ratio intermediates,
animation totals, repeated-box parser state, nor aggregate concurrent
decodes; and no allocation failure is converted to an error return, so
OOM anywhere in the shim terminates the privileged UI instead of
skipping one image. Secondary theme: the hand-rolled header parsers and
the real decoders disagree on malformed files (duplicate boxes,
transform order, animation flags), so header geometry/alpha/animation
can be attacker-chosen independently of the pixels. Tests cover PNG,
GIF happy path, and ISO-BMFF headers well; JPEG and WebP decode have no
fixtures at all.

## High

### 1. GIF slurp is unbounded in frame size and count; canvas cap does not apply

`GifAnimation::open` (`:1050-1085`) `DGifSlurp`s every frame's raster and
retains it for the decoder's lifetime. The upstream cap checks only the
logical-screen canvas (`header.width*height <= kMaxPixels` at create,
`:2056`); a frame descriptor's `Width/Height` (up to 65535×65535) is
never checked against the canvas before slurping, and `draw()`
(`:1158-1164`) iterates the full unclipped rect. Solid-colour LZW
compresses extremely well, so a tiny file with a 1×1 logical screen and
one 65535×65535 frame — or ~100 frames of 4096×4096 on a capped canvas —
forces multi-GB allocation and billions of loop iterations. This runs
at `AImageDecoder_createFrom*` for animated GIFs (`:2062-2073`), i.e. at
dimension-probe time during photo scan / theme load, before any caller
frame cap (the theme 240-frame cap is after the slurp). Material
extension of Photos H2 / NanoMenu.h M5: those bound callers; nothing
bounds the shim. Fix: cap total slurped raster bytes and frame count in
`open`, reject/clip frame rects against the canvas before decode, or
stream frames instead of slurping.

### 2. `createFromFd` reserve is unbounded and non-regular fds are read to EOF

`:2085-2113`. `bytes.reserve(st_size - here)` (`:2093`) runs before the
1 GiB cap (`:2103`): a sparse multi-GB `.jpg` in a scanned photo/theme
directory throws `bad_alloc`/`length_error` uncaught across the
`extern "C"` boundary (see Medium 1) and kills the UI instead of being
skipped. Non-regular fds are not rejected: a symlink to `/dev/zero` or a
FIFO is read to EOF or the 1 GiB cap, allocating ~1 GiB and blocking a
worker. Extension of Photos H2's whole-file-probe finding: the probe
cost is known; the sparse-file abort and device/FIFO read are new.
Fix: clamp reserve to the cap, `fstat` and refuse non-regular files (or
bound by `st_size` when regular), return `INTERNAL_ERROR` on allocation
failure.

## Medium-high

### 3. Resample intermediate is bounded by neither source nor target cap

`contributions()` (`:741-771`) allocates `dstN` `Contribution` objects
plus a heap weights vector per destination sample; `resample`'s float
temp is `sh*dw*4` floats (`:898-904`) — the cross term. Source and
target are each product-capped at 2^26 px, but `sh*dw` is not:
8192×8192 → 16384×4096 needs 2 GiB of temp; a legal 67,108,864×1
target allocates ~2.1 GB of `Contribution`s plus 67M small allocations;
shrinking 67M→1 allocates 256 MB of weights. Reachable in-repo, not
just API abuse: the photo cover crop (S=160) on a 262144×256 panorama
sets a 163840×160 target (accepted, 26 Mpx) and temp alone is 671 MiB
on top of the 256 MiB source. Shim-level root cause under Photos H1's
caller-side aspect finding; the header promises "any positive size for
a still image" (`imagedecoder.h:86-88`). Fix: bound `sh*dw` (choose
pass order by the smaller cross term, tile rows), cap per-axis target
dimensions, and make allocation failure an error return.

### 4. ISO-BMFF parser caps are per-box, not global — repeated `ipma`/`iinf` bypass them

Caps at `:316-317`; `parseIpma` (`:485-502`) caps `count <= 65536` per
box, but `parseIprp`/`parseMeta` (`:504-557`) accept unlimited repeated
`ipma`/`iprp` boxes appending to the same `assoc` map. With
version ≥1 and `association_count = 0`, each entry is 5 input bytes and
creates a distinct map node (~80 B) — ~16× amplification plus
O(n log n) insertion. A ~10 MB crafted HEIF/AVIF yields ~2M entries
(~160 MB, seconds of CPU) during create/probe alone. Same shape for
associations (255 indices/entry, no global total) and `parseIinf` items
across repeated `iinf` boxes (`item()` is then a linear scan,
`:407-412`). Contrast `parseIref` and `ipco`, which enforce global
caps. The `:315` comment ("a hostile file cannot make the parser
allocate much") is false for `ipma`/`iinf`. Fix: global entry/association
budgets in `IsoMeta`, reject duplicate singleton boxes.

### 5. Native-size still decode with parallel workers has no aggregate budget

`decodeStill` (`:1881-1968`) decodes PNG/GIF/AVIF/HEIF at full size
(up to 256 MiB RGBA) regardless of target; only JPEG and WebP scale
during decode. Theme art runs up to 4 decodes concurrently, and photo
scan/viewer and PDF workers can coincide; no semaphore or aggregate
budget in the shim. Several 8000×8000 assets drawn small can OOM a
1–3 GB handheld. Extension of Photos H2 (single-image native decode)
to the concurrent aggregate. Fix: decode-side downscale where libraries
allow (libpng rows, giflib clip), a global decode-memory semaphore, or
a much lower per-image cap for this device class.

## Medium

### 6. Exceptions escape the C API

No `try`/`catch` in the file. `new AImageDecoder` (`:2058`),
`new AImageDecoderFrameInfo` (`:2274` — a caller checks it for null,
which can never happen; it throws instead), and every
`vector::resize` can throw on OOM instead of returning
`ANDROID_IMAGE_DECODER_INTERNAL_ERROR`/nullptr. On target hardware this
is the difference between a skipped image and a dead UI, and it turns
every allocation finding above into a crash. Fix: wrap the extern "C"
entry points, or use nothrow allocation with checks.

### 7. HEIF grid work is proportional to tile entries, not canvas or unique tiles

`decodeHeif` (`:1720-1728`) decodes every tile entry with no count cap
and no dedupe/cache; a grid repeating one small tile a million times
forces a million HEVC decodes for a small canvas, including tiles
blitted entirely outside it. `HeifPackets::read` (`:1550-1572`) walks
packets until the wanted ones arrive, bounded only by file size, and
treats a corrupt packet on an *unwanted* stream as fatal. CPU DoS on a
worker from a small crafted `.heic`. Fix: cap `nb_tiles` against canvas
area, cache decoded tiles by stream, skip off-canvas tiles before
decode.

### 8. Header parser vs decoder differentials (duplicate boxes, transform order, empty properties)

Repeated `pitm`/`ispe`/`irot`/`imir`/`clap` are last-wins here
(`:526-557,681-698`); libavif/FFmpeg need not agree, so a crafted file
passes the pixel gate on small parser dimensions while the coded image
differs — decoder-side caps prevent unbounded allocation, but header
geometry/orientation/crop are attacker-controlled independently of
pixels, and `decodeAvif` never checks decoded dims against the header:
`cropAndOrient` (`:1261-1276`) silently skips the crop on size mismatch
and the caller stretches the result to target as success. Empty
`irot`/`imir` boxes are not `c.ok`-checked (unlike `ispe`): a
zero-length `imir` flips the image. `clap` is always applied before
`irot`/`imir` regardless of `ipma` association order (`:681-715`),
where transformative properties apply in association order — wrong crop
region, matching dimensions, nothing downstream catches it. A
fractional `clap` rejected by `clapRect` silently shows the whole
image where libavif may round. Fix: reject duplicates/empty properties,
apply transforms in association order, error on decoded/header size
mismatch.

### 9. Animation/alpha misreporting: APNG, HEIF sequences, WebP flags, GIF truncation

`readPng` never looks for `acTL`: APNG reports still, first frame only
(Android animates it). HEIF image sequences (`msf1`/`heis`) likewise:
`animated` is set only in the AVIF branch (`:730`). WebP
animated/alpha come purely from VP8X flag bits (`:297-298`) without
verifying `ANIM`/`ANMF`/`ALPH`: flag-set-but-no-frames fails create as
`UNSUPPORTED_FORMAT`; flag-clear-but-animated reports still. A GIF
whose second frame is truncated still counts it (`:268-271`), reports
animated, then fails open as `INVALID_INPUT` instead of `INCOMPLETE`;
zero-frame/garbage-after-LSD GIFs return header `Ok`. Conversely
`DGifSlurp` error handling (`:1064-1070`) assumes the last image is the
broken one: a complete final frame followed by a missing trailer is
discarded, and a single-frame GIF missing only its trailer is rejected
outright. HEIF alpha is dropped and reported opaque (`:716-718`,
consistent in decode) but undisclosed in the public header; AVIF alpha
detection (`:719-727`) only recognises `auxl`→primary with alpha
`auxC`, so a missed alpha plane is straight-alpha labelled opaque,
corrupting premultiply/resample decisions.

### 10. One-frame animations leak the animation representation

`:2072-2073` sets `header.animated=false` for 1-frame WebP-ANIM/AVIF
sequences, but `anim` stays set: `setTargetSize` still rejects scaling
(`:2140`), `advanceFrame` returns `FINISHED` and poisons the decoder
(subsequent `decodeImage` → `FINISHED`), `rewind` succeeds — none of
which a still image does. Animated WebP without libwebpdemux returns
`UNSUPPORTED_FORMAT` (`:2064-2070`) despite the comment promising
first-frame decode, and theme/photo paths have no other WebP fallback.
Corrupt middle frame is terminal: `advanceFrame` pre-renders the
current frame (`:2258`), so frames after a bad frame *k* are
unreachable except via rewind.

## Medium-low / low

- **JPEG `error_exit` armed before `setjmp`** (`:1792-1799`):
  `jpeg_create_decompress` can invoke `jpegErrorExit` (OOM/version)
  before the jump buffer exists — `longjmp` into uninitialised
  `jmp_buf`, UB on exactly the failure path the setjmp exists for.
- **`decodeImage` size check overflows** (`:2213`):
  `stride * (outH-1) + minStride` wraps for a huge multiple-of-4
  stride, defeating the bound on `copyOut`. In-tree callers use
  `getMinimumStride`; API hardening.
- **BMP seam mismatch**: photo scanner accepts `.bmp` ("AImageDecoder
  handles all of these") but the shim returns `UNSUPPORTED_FORMAT` and
  Photos has no fallback, so BMP photos are invisible on Linux;
  `.avif` is supported by the shim but absent from the scanner list.
  Theme art routes BMP to stb and is fine.
- **JPEG header parser permissiveness** (`:163-226`): junk between
  segments skipped by `0xFF` scan, last APP1-EXIF wins, orientation
  component count ignored, SOF `plen == 5`/12-bit/arithmetic types
  accepted — create succeeds where libjpeg will fail, instead of
  `UNSUPPORTED_FORMAT`. EXIF bounds checks overflow `size_t` only on a
  hypothetical 32-bit build.
- **`heifPrimary` fallbacks** (`:1507-1536`): no default marking →
  first tile grid / first non-dependent video stream, no codec check;
  can decode an alpha/thumbnail item or non-HEVC codec where the
  header was built from the meta-box primary. `memSeek` signed
  overflow on offsets near `INT64_MAX` (UB, range check catches the
  wrap in practice); beyond-EOF seek returns `EINVAL` where AVIO
  allows it, turning `INCOMPLETE` into `INVALID_INPUT`.
- **Frame-info rects** can be inverted (GIF clamps right/bottom but
  not left/top, `:1121-1124`) or exceed canvas (WebP unclamped,
  `:1237-1240`); negative width/height for consumers.
- **Sniff coverage**: HEIF brands `mif2`/`hevm`/`hevs`/`MiHB`/`MiHA`
  unrecognised; largesize `ftyp` makes `boxEnd` 1 so compatible brands
  are never scanned (mitigated by meta-box re-decision, except
  major-brand `mif2` never gets there). AVIF-sequence track size is
  the first plausible `tkhd` (`:560-583`): disabled/non-primary
  tracks, fractional dims truncated, rotation matrix ignored, alpha
  track ignored.
- **Stale public header** (`imagedecoder.h:23-37`): still says
  "HEIF, AVIF, BMP and anything else: UNSUPPORTED_FORMAT" though
  HEIF/AVIF are implemented; doesn't disclose HEIF-alpha drop,
  APNG/HEIF-sequence still-only, or BMP sniffed-but-unsupported.
  JPEG/WebP headers accepted at any version (PNG/giflib/libavif/FFmpeg
  are floored); HEIF silently disappears if `NANO_MEDIA_FFMPEG` is
  defined but FFmpeg headers are absent. Setters
  `setAndroidBitmapFormat`/`setDataSpace` validate but store nothing.
- **ISO strictness tail**: size-0 box of any type runs to end-of-data
  and can swallow a following `meta`; trailing bad box after complete
  `meta` is `Invalid` while trailing truncated box is accepted;
  version fields largely unvalidated; `uuid` usertype not skipped.

## Test false confidence

- `imagedecoder_test.cpp:472-476`: JPEG and WebP (still, animated,
  EXIF orientation through the API) have **no fixtures** —
  unconditional `GTEST_SKIP`; `decodeJpegStored` and both WebP paths
  are untested while the suite is green.
- `imagedecoder_isobmff_test.cpp:1027-1044`:
  `HeifDecode.TruncatedIsNotASuccess` explicitly accepts `SUCCESS` on
  a half-truncated file — the name asserts the opposite of the check.
- Real AVIF/HEIF decode tests skip silently without library/encoder;
  `linux/tests/test_img.py` string-matches settings/registration, so
  it passes even if every real decode test skipped.
- `ArgumentChecks` covers nulls only: no stride overflow, animated
  crop/scale, 1-frame animation, sparse/FIFO/offset fd, GIF dispose
  modes or corrupt frames. `FromFd` tests use regular files at
  offset 0 only.

## Refactors, in leverage order

1. One memory budget for the shim: global caps on animation raster
   totals, ISO parser entries, HEIF tiles, resample cross term, and
   concurrent decode bytes; allocation failure returns
   `INTERNAL_ERROR` (wrap the C entry points).
2. Stream GIF frames (or cap slurp) and decode stills scaled where
   libraries allow; probe dimensions without reading whole files.
3. Reject duplicate/empty ISO boxes and apply transformative
   properties in association order; verify decoded size against
   header before crop/orient.
4. Fixtures for JPEG/WebP and hostile inputs (sparse file, many-frame
   GIF, repeated `ipma`, extreme aspect) so the caps are pinned.

## Checked and cleared

Box/Cursor bounds (largesize, size-0, truncation, poisoned `ok`),
`clapRect` int64 arithmetic, PNG/GIF/JPEG/WebP header walks on 64-bit,
`contributions`/`resample` math and premultiplied filtering,
orientation matrices and `applyOrientation` mappings, GIF compositing
and disposal save/restore, NETSCAPE/WebP/AVIF repeat-count semantics,
WebP animation reset logic, AVIF `imageSizeLimit` and frame-size
rejection, HEIF custom-IO ownership and packet ref handling,
`blitTile` clipping, PNG/WebP cleanup, `createFromFd` owned-buffer
swap pointer validity, borrowed-buffer contract honoured by callers,
no globals/statics, one-thread settings applied. Permissive
header-only create for truncated files appears deliberate and
test-covered.

## Gaps

No device/host run, no code executed, no crafted-image PoC; sizes
computed from the code. Library-internal behaviour (giflib, libavif,
FFmpeg mov demuxer) taken from their documented contracts. Dedupe by
report text.
