# Adversarial review: `nano/test/unit/NanoCpuRaster_test.cpp`

Queue base `373eaef6` (383 lines, review #460). The test file and
its subject (`nano/NanoCpuRaster.cpp`/`.h`, `nano/NanoBitmapFont.h`)
are byte-identical at linux-next tip `37b9da6ac` and at review head
`8435fe4b8`, so every finding stands at tip. Review only — no
fixes, no merges.

Evidence: read the file in full (17 tests); the subject header and
implementation; the production callers (`NanoRescueCore.cpp`
layout/wrap/paint/dialog, `NanoRescueText.cpp` FreeType
render/measure, `NanoRescueAsyncSurface.h`, Android
`nano/rescue/nano_rescue.cpp` and Linux `RescueSocket.cpp` surface
locks, `NanoRescueMenu.h` rows/labels); the host harness
(`tests/unit/test_nano_rescue.py`, `test_nano_units.py`
`build_and_run_sources`). Built the suite from a base extract with
the repo gtest stand-in: **17/17 passed** under ASan/UBSan
(`-O1`). Then ran 9 targeted subject mutations (below): all 9
survived every functional test; the only failures were the timing
test at `-O0` (finding 6). A small probe exercised `wrap`,
`canvasRotation` and degenerate layouts directly.

Deduped against prior PR #160 reviews, cited not re-raised: the
bitmap-font review (Latin-1 ink checked for ASCII only despite
`TheFallbackFontHasEveryPrintableLatin1Glyph`'s name, unbounded
`BitmapText` allocation, `decodeUtf8` overlong/surrogate aliasing
— the `Utf8Decodes` cases here do not cover those forms), the
test-nano-rescue review (only 4 of these 17 test names are
name-pinned in CI), and the rescue e2e / Linux rescue-test reviews
(their fakes also return stride == width; finding 1 is this
suite's own share of that). The shade/PixelGrid reviews cover the
GL shade path, not this CPU rasterizer, and raise nothing here.

## Verdict

The centre is genuinely strong: menu/dialog containment over 8
panels × 4 rotations × header/row counts, exact fill/frame pixel
counts with clipping in every rotation, logical rotation equality,
and a move-repaint test that checks the dirty rects, that nothing
outside the two rows changed, and that the result equals a full
paint. The weakness is that the suite almost never looks at the
physical buffer or at painted content: it reads pixels back
through the same mapping, colour constructor and theme it painted
with, and asserts presence (`anyPixel`) where it asserts anything
at all. A menu rotated the wrong way, with red and blue swapped,
its header and dialog text missing, and its rows in reverse order
passes all 16 functional tests (mutation-verified).

## Medium

### 1. The physical buffer is never pinned: rotation direction, pixel format and stride are self-referential (mutation-verified)

Every pixel read in the suite goes through `Canvas::at()`, every
expected colour through `rgb()`, and the test `Buffer` always has
`stride == w` (`:18-23`). Three mutations therefore survive all
16 functional tests:

- **Swap the 90 and 270 mappings** in both `Canvas::at` and
  `Canvas::toBuffer`: `RotatedOutputIsTheUnrotatedOutputRotated`
  compares logical pixels via `at()`, so a consistently wrong
  mapping is invisible; `ToBufferMapsCornersForEachRotation`
  asserts only area and that `at()` points land inside the
  `toBuffer` rect, never an exact buffer coordinate. The header
  pins the contract (`90: (W-1-y, x)`) and production depends on
  it — the Linux hook sends `rot` in its hello
  (`RescueSocket.cpp` `geometryOf`), Android passes the
  `persist.gammaos.nano.rescue.rotate` property through
  `canvasRotation` — but no test asserts that logical (0,0) lands
  on a specific physical corner for any rotation. The rescue
  menu turned 90° the wrong way on a portrait panel is green.
- **Swap red and blue in `rgb()`**: expected and actual colours
  are both built with `rgb()`, the blend test is white-on-black
  checking only `red()`, and the theme is compared against itself
  (`Theme th; anyPixel(..., th.selected)`). Nothing asserts the
  raw value the header documents for `PIXEL_FORMAT_RGBX_8888`
  (`rgb(255,0,0) == 0xFF0000FF`, probe-confirmed today), so a
  channel swap — blue selection band rendered red — ships green.
- **Ignore `stride`** (use `w` in `at`, `fill` and `blit`): the
  suite cannot tell. Today this is partly masked in production —
  `AsyncSurface::lock` hands the core a frame with `stride == w`,
  and the backends copy row-wise honouring the real stride — but
  the rasterizer's own contract is "stride in pixels"
  (`NanoCpuRaster.h:64-72`), the Android prefill in
  `nano_rescue.cpp` `configure()` fills a backend canvas whose
  `stride` is `buf.stride`, and the Linux canvas stride is
  `mBuf.stride / 4` from the dumb buffer. The one suite that
  could pin the contract doesn't construct a padded canvas.

### 2. Painted content is mostly unasserted: header text, all dialog text and both frames can be deleted (mutation-verified)

One combined mutation — remove the header `drawText` in
`paintMenu`, all four `drawText` calls in `paintDialog`
(title, body, No, Yes), and both `frame()` calls in the painters
— passes all 16 functional tests. The dialog test
(`:310-335`) checks only the selected-button fill and that
changes stay inside the box; it never checks that any text pixel
exists in the title, body or buttons, so a confirmation dialog
with no question and unlabelled buttons is green — for the one
dialog whose whole job is asking before Close/Restart/Power Off.
The menu test checks white pixels in the title and each row
(`anyPixel`, so a mostly-clipped or shifted label still passes)
but never the header/status line, the background, the panel fill
or the panel edge. `FillsAndFramesStayInsideTheirRectangle`
tests `frame()` as a primitive; nothing tests that the painters
call it, at either thickness (`s/2` is 2 only at 1080p scale,
where the move test compares repaint against full paint — both
frameless together).

### 3. Layout tests assert containment, not layout: stacked headers, off-centre panel and reversed rows pass (mutation-verified)

`TheMenuFitsEveryPanelInEveryRotation` checks screen ⊇ panel ⊇
title/rows, rows pairwise non-overlapping and clear of
title/header, and a generous `textMaxW` floor. It never checks
header-vs-title or header-vs-header overlap, row order, panel
position/size, or the `textH`/`rowH`/`margin` relations.
Mutations that survive: all header lines given the same rect
(y not advanced), panel pinned to `x = 0` instead of centred,
and `l.rows` reversed (Close at the bottom, Power Off at the
top — labels and selection follow the rects, so every pixel
check still passes). The dialog layout test has the same shape:
body lines are checked against `no` but not `yes`, title or each
other; only `no.w` gets a width floor although the comment says
"No and Yes fit their buttons" (`Yes` is the longer label);
button heights, alignment and the box's centring are unchecked.
Scale is pinned only at panel sizes: `scaleFor` with divisor 239
instead of 240 survives (no boundary cases at 479/480, 719/720,
959/960), so the documented `min(W,H)/240` rule can drift until
a real panel crosses a boundary.

## Medium-low

### 4. `wrap` is tested only through a monospace rasterizer, and content preservation is not asserted (mutation-verified)

Production wraps with the FreeType rasterizer (proportional
advances, bidi-visual order, `NanoRescueText.cpp`) for the header
(status + controller-view lines, ≤2+2) and the dialog body
(≤3 lines, with the app name substituted in); the bitmap fallback
is the degraded path. `LongTextWraps` uses only `BitmapText`
(measure = code points × 8), so a proportional-measure regression
— or `wrap` assuming measure is additive per word — is invisible
here. Within the bitmap cases: changing `<= maxW` to `< maxW`
(exact-fit line breaks early) survives; the normal-wrap case
asserts line count, widths and the first line only, so dropping
the last word still passes; the truncation case asserts only the
`...` suffix and width, not what was kept. The explicit
code-point-safe ellipsis cut for a single long word
(`NanoCpuRaster.cpp:197-210`) has no non-ASCII case, although
the dialog body is exactly where a long non-ASCII app name
lands. Probe: `wrap` with `maxW` narrower than `"..."` returns
`["..."]` wider than `maxW`, against the header's "lines no
wider than maxW" — unreachable at production widths, but the
contract the test should pin at the boundary it can reach
(exact fit, `maxLines == 1`, long non-ASCII word) is unpinned.
Tabs are not word separators (only space/newline), also untested
either way.

### 5. Blending and clipping are checked at one point of their space (mutation-verified)

`BlendingIsExactAtTheEnds` is white over black in a 4×1 buffer,
checking the red channel at alpha 0/64/128/255 and a right-edge
clip at rotation 0. Swapping the green/blue blend channels and
dropping the `+127` rounding both survive (64 and 128 are exact
either way; alpha 1–2, where rounding decides whether faint
FreeType edge pixels exist at all, is untested). `blit` clipping
is never exercised at a negative origin, a non-zero clip origin,
the bottom edge, or in a rotated canvas — although `drawText`
clips every label through it, and a long translated row label or
dialog title (neither is wrapped) relies on that clip to stay
inside its row. No test paints text wider or taller than its
rect, or checks button-label centring, so `drawText`'s inset/
centre arithmetic is covered only by "some white pixel exists".

### 6. The timing test is flaky where it runs and measures neither production path

`AFull1080pFrameIsFast` asserts <50 ms/frame at 1080p and
<100 ms rotated. The host harness compiles with no `-O` flag
(`build_and_run_sources`: `-std=c++17 -Wall -Wextra -Werror`,
no optimisation, no sanitizers), so the guard runs at `-O0` on
whatever CI host; in this review's mutation runs at `-O0` it
failed in 8 of 9 runs on a loaded VM while passing at `-O1`
under ASan/UBSan — the threshold is measuring host load and
build flags as much as the rasterizer. Conversely it cannot
catch the slow paths that matter on device: texts are
pre-rendered with `BitmapText` (FreeType render excluded), the
`AsyncSurface` whole-frame copy and backend post are excluded,
the rotated case times a single frame and includes the
`texts()` rendering inside the timed region (`:380`), and a
host x86 number says little about a locked-memory buffer on the
handheld SoC. It is one of only 4 name-pinned tests in CI
(deduped above), so its flakiness is load-bearing.

## Low

- **Rotation snapping boundaries untested.** `canvasRotation`
  is checked at exact quarter turns, −90 and 85; probe:
  44→0, 45→90, −45→0 (ties snap asymmetrically), 725→0. The
  only production caller passes a user-set property, so odd
  values are real input; the snap rule is a comment, not a pin.
- **Degenerate geometry untested.** Probe: `layoutMenu(0,0,2,4)`
  yields a negative-width panel and `textMaxW = -32`; Core lays
  out before checking the surface can lock, and `wrap` at
  negative `maxW` ellipsizes to `"..."`. No crash today (paint
  is gated on `lock`), but nothing pins that.
- **Invalid selection/choice untested.** `paintMenu` with
  out-of-range `sel`/`prevSel` and `paintDialog` with a choice
  other than 0/1 are guarded in the subject and unreachable from
  Core's menu model; the guards themselves have no test.
- **Test-helper hazards.** `anyPixel`/`countPixels` read through
  `at()` with no bounds check, so a layout regression that puts
  a row off-screen turns a clean `EXPECT` failure into an
  out-of-bounds read in the helper. Several loops (fill
  rotations, dialog line counts, `toBuffer` rotations) have no
  `SCOPED_TRACE`, unlike the panel loops.

## Checked / cleared

- Fill/frame exact pixel counts and corner clipping in all four
  rotations; frame perimeter count at `t = 1`.
- Move repaint: dirty rects exact, nothing outside the two rows
  changes, same-selection repaint empty, repaint equals full
  paint byte for byte.
- Menu/dialog containment across the 8 named panels, all
  rotations, header 1–4, rows 3–4 (the production row counts),
  dialog body 1–3; scale reduction when 8 header lines do not
  fit 640×480.
- Bitmap scaling exact at 2× (per-pixel block check), non-Latin-1
  → `?`, `é` distinct from `e`, space blank, basic UTF-8
  including lone-continuation and truncated-sequence replacement
  (overlong forms deduped to the bitmap-font review).
- `wrap` basics: greedy lines fit, ellipsis truncation fits,
  over-wide single word gets its own line, empty text → no lines.
- Suite green from a clean extract under ASan/UBSan; subject and
  test byte-identical base → tip → review head.

## Refactors, in leverage order

1. Pin the physical buffer: exact `toBuffer` rects and corner
   pixels per rotation, raw `rgb()` values, and one padded-stride
   canvas through fill/blit/paint. This kills finding 1's three
   mutations with a handful of assertions.
2. Assert painted content, not presence: header dim-text pixels,
   dialog title/body/button text pixels, panel-edge frame pixels
   at both thicknesses, and a golden-hash or exact-count check
   for one menu and one dialog frame.
3. Assert layout relations: header/title/row ordering and
   non-overlap for all pairs, panel centring, dialog body vs
   both buttons, `yes.w` floor, and `scaleFor` boundary values.
4. Give `wrap` a proportional fake `TextRasterizer` and assert
   full line contents: exact fit, `maxLines == 1`, non-ASCII
   ellipsis cut, word preservation.
5. Blend/clip matrix: coloured source over coloured dest at
   alpha 1/127/254, blit clipped on each edge and rotated,
   over-wide/taller text through `paintMenu`/`paintDialog`.
6. Replace the wall-clock guard with a work bound (pixels
   touched / dirty area) or move timing to a device benchmark;
   if kept, warm up, take a median, and exclude text rendering
   from the rotated case.

## Gaps

Static review plus host build/mutation probes of the test and
subject; no device run, no SurfaceFlinger/dumb-buffer present,
no FreeType render (the proportional path is assessed from
`NanoRescueText.cpp`, not executed), and tip callers were read
at the seams named above rather than in full. Dedupe by prior
report text.
