# Adversarial review: `nano/nanosvg/nanosvgrast.h` (vendored)

Single-file review, 2026-12-22. Queue base `373eaef6` (1,472 lines, blob
`ba512c74`); byte-identical at current linux-next `975da983` and on PR #164
(`remove/drastic-runner`, `af0ddc04`, unmerged). Review only; no fixes.
Deduped against the `nanosvg.h` review (same directory, earlier in this
series): provenance (byte-identical to upstream `memononen/nanosvg` HEAD
`239e102`, no pin recorded, `_LICENSE_FILES` omits this header), the
tiny-`stroke-dasharray` amplification, CVE-2026-88367 (`curveDivs` cast,
`:605`) and CVE-2026-88368 (`addActive` fixed-point cast, `:881`), the
uncapped theme/boot inputs, and the three call sites (theme engine —
untrusted downloaded/card themes, output box panel ∩ 2048²; ButtonMapArt —
bundled/dev-override art, box <8192/side; boot art — bundled/dev-override,
panel-sized) are filed there and not re-reported. Extensions of those
findings are marked. This pass is static: a local fetch tripped an
execution-risk check, so the vendored header was read as plain text via the
GitHub connector and not compiled or run here; the earlier review's host
execution evidence for dash/CVE behaviour stands, and new triggers below
are by arithmetic/reading.

## Architecture verdict

The stb_truetype-derived scanline core is sound for well-formed, in-canvas
geometry: per-shape edge lists, 5× vertical subsampling with analytic
horizontal coverage, winding/even-odd fill, gradient colour cache, pool
allocator for active edges. The weaknesses are all at the boundary the
parser does not defend: geometry is never clipped to the canvas, work is
never budgeted against the output box, several loops assume each iteration
makes float progress, and allocation failure is handled by corrupting the
very state the next call trusts. One rasterizer instance is mutable,
non-reentrant state (`bitmap/width/height/stride`, buffers, pool) with no
thread-safety note in the header; current callers create one per rasterize
(theme, boot) or per render pass (ButtonMapArt), so that is latent, not
live.

## Findings (new / materially extended only)

### High — dashed stroke can loop forever, not just slowly (extends tiny-dash)

The dash walker (`:802-837`) advances only by moving `cur` to the
interpolated intermediate point; `j` (the segment index) increments only
in the else branch, and there is no iteration cap or progress check. Two
reachable inputs make the intermediate point equal `cur`, so the loop
toggles dash state and restarts on the same segment forever:

- **Distance overflow:** `dist = sqrtf(dx*dx + dy*dy)` (`:805`) is `inf`
  once a scaled segment component exceeds ~1.84e19 (float square
  overflow). Then `d = (dashLen - totalDist) / dist` is 0, `x,y = cur`,
  `addPathPoint` dedupes, dash state toggles, `cur` is unchanged, `j`
  never advances. A 100×100 viewBox theme with one line to `1e20` and any
  `stroke-dasharray` hangs the decode worker (or render thread on a second
  size) permanently — no timeout anywhere above it.
- **Float-ULP stall, much smaller coordinates:** if the dash step is below
  half a float ULP at `cur`'s magnitude, `x = cur.x + dx*d` rounds back to
  `cur.x`. Float spacing at 1e7 is 1.0, so a path offset to x≈1e7 (scaled)
  with a 0.1px dash step stalls the same way. The filed tiny-dash case
  (0.74 s at origin) becomes non-termination when the same shape sits far
  from the origin, which downloaded themes control freely.

Opacity does not save it: the stroke gate (`:1432`) checks paint type and
width only, so an opacity-0 dashed stroke still hangs. Fix direction:
cap total dash iterations against path length / minimum visible step, and
force progress (advance `j` or break when the intermediate point equals
`cur`).

### Medium-high — active-edge management is quadratic, and every shape scans the whole canvas

`nsvg__rasterizeSortedEdges` (`:1124-1210`) maintains active edges as a
sorted singly-linked list with linear insertion (`:1188-1190`) and a
bubble-sort resort on every one of the `5*h` subsamples (`:1156-1171`).
Insertion is O(active) per edge, so a shape whose edges start in ascending
x order — comb teeth, hatching, a detailed icon outline — costs
O(nedges²) before any pixel is drawn: 20k such edges is ~200M list steps
from a ~200 KB path, independent of the output box. The resort pass is
O(active) per subsample even when already sorted, so long edges spanning a
2048px-tall box cost active × 10,240 comparisons. Compounding this, there
is no culling at any level: shape bounds are never consulted, off-canvas
and opacity-0 shapes still flatten, sort, and scan, and each shape's
fill and stroke each memset the scanline for every row
(`:1133`, width×height bytes per shape-pass) and walk all `5*h`
subsamples even for a 1px shape in a corner. The filed 60k-rect case
(6.8 s) is this mechanism at shape granularity; the edge-list quadratic is
the same class inside one shape, reachable with far fewer input bytes.
Fix direction: bucket edges by starting scanline (the sort already
exists), keep active edges in an array with insertion only for new
arrivals, and skip shapes whose scaled bounds miss the canvas or whose
effective alpha is 0.

### Medium-high — finite huge `stroke-width` amplifies via `curveDivs` (extends CVE-2026-88367)

The filed CVE is the `inf` cast at `:605`. Finite widths amplify well
before that: `nsvg__curveDivs` returns roughly
`pi / (2*sqrt(tol/r))` divisions, i.e. ~1.57M for a scaled lineWidth of
1e12 and ~157M for 1e16, and that count is spent per round cap and per
round join (`:456-490`, `:548-587`), each division emitting edges into the
doubling edge array. One round-capped line with `stroke-width="1e16"` in a
100-unit viewBox therefore attempts hundreds of millions of edges
(gigabytes) to draw a stroke that covers the whole canvas many times
over; there is no clamp against canvas size, and the parser accepts the
width as an ordinary finite coordinate. Miter joins have the same shape at
smaller scale: the extrusion scale is capped (`s2 <= 600`, `:712-713`) but
still permits ~24.5× lineWidth spikes. Fix direction: clamp `ncap` (a few
hundred divisions is visually lossless at these box sizes) and clamp
effective lineWidth to a small multiple of the canvas diagonal.

### Medium-high — no clipping before fixed-point conversion; overflow threshold is ~2M px (extends CVE-2026-88368)

Edges go from float path coordinates straight into 10-bit fixed point in
`nsvg__addActive` (`:860-888`) with no clipping to the destination.
`z->x`/`z->dx` overflow signed int once x travel exceeds
2^31/1024 ≈ 2.1M px — three orders of magnitude below the filed ±1e9
trigger, and reachable by an ordinary large-coordinate theme shape
(viewBox 100, point at 3e6, box 2048) rather than an exotic one. Slope is
worse: `dxdy` divides by the y-extent in subsample units, so a near-
horizontal stroke cap/join edge (x-extent = lineWidth, y-extent ~0 but not
exactly 0, so `addEdge`'s horizontal skip at `:295` does not fire) casts
an arbitrarily large float to int even with all coordinates inside the
canvas. Long edges starting far above the canvas are extrapolated from
`e->y0` to the first scanline (`:881`), multiplying the same error.
Signed overflow here is UB, and on the handheld it silently wraps edge
positions, so fills can paint spans at wrong x rather than merely
clipping. Fix direction: clip edges to an expanded canvas rect in float
space before `addActive`, and clamp `dxdy`/`z->x` to the fixed-point range
the scanline code can represent.

### Medium — allocation failure crashes or corrupts state (extends parser realloc finding)

The parser review filed realloc-failure corruption in `nanosvg.h`; the
rasterizer repeats the pattern and adds an immediate NULL deref:

- `nsvg__alloc` (`:223-233`): if `nsvg__nextPage` fails it returns NULL,
  `r->curpage` becomes NULL, and the next line dereferences
  `r->curpage->mem`. The NULL check in `addActive` (`:871`) is unreachable
  for this failure. Pool exhaustion under memory pressure is a crash, not
  a dropped edge.
- `addPathPoint`/`appendPathPoint`/`addEdge` (`:252-260`, `:267-276`,
  `:296-304`): capacity is doubled and the pointer overwritten before the
  realloc result is checked, so on failure the old block leaks, the
  pointer is NULL, and capacity claims room that does not exist; the next
  call that fits within the claimed capacity writes through NULL.
  `duplicatePoints` (`:278-288`) memcpy's into the possibly-NULL
  `points2` immediately — the dashed-stroke path again.
- Scanline (`:1391-1396`): `cscanline` is set to `w` before realloc; on
  failure `scanline` is NULL, the function returns with `bitmap/width/
  height/stride` still set and `dst` untouched (not even cleared), and
  the void API reports nothing — the caller displays stale/uninitialized
  pixels as a successful rasterize. A later call with `w <= cscanline`
  skips the realloc and memsets through the NULL scanline in
  `rasterizeSortedEdges`.

All reachable precisely when the unbounded-allocation findings force OOM
in the privileged UI. Fix direction: check before committing capacity/
pointer (temp variable), make `nsvg__alloc` propagate NULL, and give
`nsvgRasterize` a failure signal or at minimum clear `dst` on the early
return.

### Medium — cubic flattening: overflow defeats the flatness test, max depth drops endpoints

`nsvg__flattenCubicBez` (`:336-372`) decides flatness with squared terms
(`(d2+d3)^2 < tessTol*(dx*dx+dy*dy)`). At large coordinates the squares
overflow to `inf`/`NaN`, the comparison is false for even a straight
line, and subdivision always runs to the level cap: up to 1024 points per
cubic segment regardless of need. A path of 10k straight-but-huge segments
(~300 KB input) becomes ~10M points plus edges before any drawing. At the
cap itself, `level > 10` returns without emitting the segment endpoint
(`:344`), so genuinely sharp curves lose their vertices — the outline
cuts the corner to the next emitted point, and stroke joins at that
vertex never happen. Neither is bounded by the output box: flattening
tolerance is absolute (0.25px) but there is no per-path point budget.
Fix direction: normalize the flatness test (compare without squaring both
sides, or clamp coordinates first — the clipping fix above subsumes the
overflow half), emit the endpoint at max depth, and budget total points
per shape.

### Medium — dash offset lands in a gap but renders as a dash

Offset handling (`:792-800`) walks `idash` to the pattern segment
containing `strokeDashOffset` but never toggles `dashState`, which starts
at 1. `stroke-dasharray="10 10" stroke-dashoffset="15"` should start with
5 units of gap; instead the first 5 units are drawn and the whole pattern
is inverted from the offset point. Odd-length patterns (where the
doubled `allDashLen` at `:790-791` is meant to handle phase) have the
same inversion. Related dash correctness, same function: a zero-length
dash (`"0 10"`) draws nothing where SVG requires a dot under round/square
caps, because the zero-length segment has `npoints == 1` and is never
stroked (`:815`); and a closed path's dash seam is capped on both sides
instead of joined, since each dash run is expanded as an open stroke
(`:817`, `:840`). These are plain wrong-output bugs in shipped behaviour,
not just hostile-input cases.

### Medium-low — gradient spread/focus, hairlines, defringe edges, double unpremultiply

- `cache->spread` is stored (`:1286`) and never read; both gradient
  scanlines clamp to the end colours (`:1045`, `:1092`, TODOs in code), so
  `spreadMethod="repeat"/"reflect"` themes render as pad. Radial focus
  (`fx/fy`) is likewise ignored (`:1077` TODO).
- Strokes with scaled width ≤ 0.01px are dropped entirely (`:1432`)
  rather than drawn as faint AA — hairline detail in downscaled icons
  vanishes instead of fading.
- A path whose endpoints coincide without `Z` is treated as closed
  (`:764-768`), so it gets joins instead of the specified caps.
- Defringe neighbour checks are `x-1 > 0` / `y-1 > 0` (`:1236`, `:1248`)
  instead of `x > 0` / `y > 0`, so transparent pixels in column 1 / row 1
  never borrow colour from column 0 / row 0 — a one-pixel fringe seam
  along the top/left inside edge.
- Caller contract mismatch: the header promises non-premultiplied output
  (`:54`) and `nsvgRasterize` unpremultiplies (`:1462`), but
  `NanoButtonMapArt.cpp:1464-1467` comments "nanosvg writes premultiplied
  colour" and divides by alpha again, brightening every semi-transparent
  (AA edge) pixel toward white. Theme/boot callers treat output as
  straight alpha correctly.

### Low — API contract gaps the current callers happen to cover

`nsvgRasterize` validates nothing: NULL rasterizer/image/dst, negative
`w`/`h` (negative `w` reaches `memset` as a huge `size_t` at `:1398`),
`stride < w*4`, NaN/inf `scale`/`tx`/`ty` (NaN points pass `addEdge`,
poison the qsort comparator at `:849-857`, and cast in `addActive`), and
invalid `fillRule`/paint-type enum values (silently no fill, or
`initPaint` dereferencing the gradient union member, `:1272-1286`) are
all caller-trusted. It also clears `dst` unconditionally (`:1397-1398`),
undocumented in the header — a caller expecting compositing over existing
pixels would lose them. `y*stride` and `w*4` are int arithmetic
(`:1205`, `:1399`, `:1218`), overflowing before pointer math for very
large boxes; the ButtonMap <8192/side cap with no area cap (filed) is
the only caller anywhere near that. Current callers guard dimensions and
scale derivation, so this is robustness debt in a vendored API, weighted
accordingly. Buffer/pool capacities are retained for the rasterizer's
life and never shrunk, which is fine for per-call instances but means a
future long-lived instance pins its worst-shape memory.

## Checked and cleared

- Scanline fill clipping: `fillScanline` bounds its writes to `[0,len)`
  including the same-pixel and off-edge cases (`:896-924`); coverage
  accumulation cannot exceed 255 within a shape under nonzero/even-odd
  winding (51 × 5 subsamples), and `xmin/xmax` are clamped before blit
  (`:1200-1206`).
- Gradient cache construction (`:1272-1332`): pre-fill, per-segment lerp,
  and tail-fill cover all 256 entries for any stop offsets including
  descending/NaN (clamped via `nsvg__clampf`, which maps NaN to the low
  bound); `lerpRGBA`/`applyOpacity` clamp their parameter, `div255` is
  exact at the endpoints, and blending maintains premultiplied invariants
  internally before the final unpremultiply.
- Pool allocator alignment: only `NSVGactiveEdge` is pool-allocated and
  its size is a multiple of its alignment on 32- and 64-bit, so page
  carving stays aligned; `resetPool` + freelist reset per shape-pass
  cannot resurrect stale active edges into the next pass.
- Recursion is bounded (flatten depth 11); round cap/join division counts
  have a floor of 2 with no division by `ncap-1 == 0`; the round-join
  angle wrap (`:561-562`), though convoluted, is correct for all inputs.
- Uninitialized fields (`NSVGpoint` dx/dy/len/dm*, `NSVGedge.next`,
  colour-cache xform/spread) are all overwritten before any read on the
  paths that use them; `dst` is fully cleared before drawing and padding
  beyond `w*4` per row is untouched.
- Lifetime: create/delete are NULL-safe, delete frees pages/edges/points/
  scanline and does not free caller `dst`; internals are `static`, the
  three exported symbols match the header, single implementation TU.
- Licence banner intact and file unmodified from upstream (prior review);
  the missing `_LICENSE_FILES` entry and missing provenance pin are
  already filed there.

## Refactors, in leverage order

1. **Budget work against the output box at the theme boundary** (with the
   parser review's caps): shape/path/point/edge counts, dash iterations,
   and stroke width all bounded by canvas size; reject or clamp before
   flattening. This closes the dash hang, curveDivs amplification, and
   most of the quadratic exposure for the untrusted path in one place.
2. **Clip edges in float space** to an expanded canvas rect before
   fixed-point conversion, and clamp slope/position in `addActive` —
   documented local patch, same series as the CVE cast clamps.
3. **Active-edge array + scanline buckets** instead of sorted linked list
   with per-subsample bubble resort; skip off-canvas/alpha-0 shapes and
   limit row scans to each shape's y-range.
4. **Allocation-failure hygiene**: temp-variable realloc pattern,
   NULL-propagating pool alloc, failure-visible rasterize entry.
5. Correctness batch: dash offset state, zero-dash dots, spread/focus,
   defringe edge conditions, ButtonMapArt double-unpremultiply.
6. Hostile-SVG regression tests for the triggers above in the existing
   ASan/UBSan suites (none of these paths has a malformed-input test
   today).

## Gaps

Static review only — no code executed this pass (execution-risk notice on
the local fetch; file read as plain text at base/tip/PR #164 blob
identity), no device run, timings are arithmetic estimates from the
algorithms, not measurements. Upstream behaviour beyond the prior
review's HEAD identification was not re-verified. Dedupe by prior report
text.
