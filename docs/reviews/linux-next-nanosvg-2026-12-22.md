# Adversarial review: `nano/nanosvg/nanosvg.h` (vendored) + call sites

Single-file review, 2026-12-22. Queue base `373eaef6` (3,299 lines); the whole
`nano/nanosvg/` directory is byte-identical at current linux-next `8fabee35`
(13 commits past base). PR #164 (`remove/drastic-runner`, unmerged) touches
only `nano/nanosvg/README.md` wording, not the code. Review only; no fixes.
Deduped against the PR #160 reports: prior SVG findings were caller/cache
level (NanoThemeEngine M2 cache budget, second-size synchronous re-raster,
600-byte cache key, badge traversal; stb_image F3 embedded-raster bypass) and
file-by-file C27 (no provenance pin). Those are not re-reported; extensions
are marked. Unlike most files in this series, findings here were confirmed by
host execution: ASan/UBSan (incl. float-cast-overflow) harness, fault
injection, timing, and 300k mutation fuzz against the vendored headers.

## Provenance: current upstream HEAD + one undocumented local patch

This is the opposite of stb_image. The base is exactly upstream
`memononen/nanosvg` HEAD `239e102ec2c6` (2026-07-09, "Prevent zero size
malloc when parsing file (#291)"); there is no newer upstream commit and no
version tag upstream. Verified by cloning upstream and diffing:

- `nano/nanosvgrast.h` (1,472 lines, separate queue entry) is byte-identical
  to upstream HEAD.
- `nanosvg.h` (3,299 lines) = upstream HEAD (3,278) plus a single +21-line
  local patch, 3 hunks: `nonRenderDepth` field (`:476`), start-element skip
  of `<clipPath>`/`<mask>` subtrees (`:2855-2864`, comment cites
  Illustrator/Affinity exports painting a black box), matching end-element
  skip (`:2918-2927`). Nothing else differs; licence banner intact.
- Single copy in tree; `patches/thimsy/*` only reference the lib/includes.
  Sole implementation TU `nanosvg_impl.c` (both `NANOSVG_IMPLEMENTATION` and
  `NANOSVGRAST_IMPLEMENTATION`); built as `libnanosvg_nano` /
  `nano_nanosvg` with `-DNANOSVG_ALL_COLOR_KEYWORDS`, warnings relaxed
  (`nano/Android.bp:387-406`, `nano/CMakeLists.txt:348-358`). Consumers
  include declarations only.
- **No pin anywhere** (extends C27): `nano/nanosvg/README.md` says only "from
  github.com/memononen/nanosvg, zlib license" — no commit, date, hash, or
  mention of the local patch. The file entered in import `d3f13e8e`
  (2026-11-25), so patch authorship/date is not recoverable from history.
  Code is current today; nothing records what to diff against tomorrow, and
  a naive upstream refresh would silently drop the clipPath/mask skip.

Licensing (minor, real): zlib clause 2 requires altered versions be plainly
marked; neither banner, README, nor `nano/NOTICE:25-26` says the file is
modified. `nano/docs/THEME_ENGINE.md:405` calls nanosvg "MIT" (it is zlib).
`linux/package/thimsy-nano/thimsy-nano.mk:24` `_LICENSE_FILES` includes
`nanosvg.h` but not `nanosvgrast.h`. Clause 3 is satisfied — notices intact
in both headers.

## Architecture / trust boundary

Exactly three call-site TUs, all `[core]`, all in the privileged UI process
(Linux still root), no sandbox/rlimit around any parse, no platform seam
around nanosvg itself:

| Site | Input / trust | Caps |
|---|---|---|
| `NanoThemeEngine.cpp:1238,1280-1283` | **Untrusted**: downloaded ES-DE theme zips, card user themes (live-reloaded), `${system.*}` templates; scraped media art does not reach it (png/jpg/webp only) | **None** pre-parse: `nsvgParseFromFile` slurps whole file; output box panel ∩ 2048², aspect-fit |
| `NanoButtonMapArt.cpp:1441,1456-1459` | Bundled controller art (≤7,910 B) via catalogue; `/data` override shadows — dev-trusted | ~2 MiB read cap (silently truncates); box <8192/side, no area cap |
| `bootscreen/NanoBootArt.cpp:56,216-217` | Bundled `thimsy.svg` or dev `/data` override | **None**: unbounded fread; panel-sized output; parses twice per `renderBase` |

First theme size runs on a 1–4 worker decode pool; further sizes rasterize
synchronously on the render thread (prior finding). Tests exercise nanosvg
only on trusted inputs (boot golden, buttonmap golden); no malformed-SVG
test, no fuzz target, despite ASan+UBSan test defaults.

The header itself is thread-safe in practice (per-call heap state; colour
table read-only), but exports non-static `nsvg__parseXML` (`:336`) and
mutable `nsvg__colors[]` (`:1327`) — collision/interposition risk if another
copy is ever linked. `nsvgParse` mutates/destroys its input (documented;
all callers copy).

## Findings (new / materially extended only)

### High — stack overflow via self-referential CSS class; tiny input, confirmed crash

`nsvg__applyClassStyles` (`:1834-1857`) → `nsvg__parseStyle` →
`nsvg__parseAttr` treats `class` as a style property (`:1929-1930`) →
`nsvg__applyClassStyles` again, no depth/visited guard. Trigger:
`<style>.a{class:a}</style><rect class='a' width='5' height='5'/>` (mutual
`.a{class:b}.b{class:a}` likewise). ASan: `stack-overflow`, cycle
`applyClassStyles:1854 → parseAttr:1930 → parseNameValue:1967 →
parseStyle:1986`. A downloaded theme that auto-loads crash-loops the
privileged UI. Class-style support is upstream PR #284 code (landed
2026-05, in the vendored HEAD); the recursion appears unreported upstream.
Fix direction: don't honour `class` inside style declarations, and/or
depth-cap. This one is worth carrying as a second local patch (documented
this time) rather than waiting for upstream.

### High — multiple quadratic CPU blowups, confirmed timings

Host `-O2`; handheld will be worse. No caps on any of these counts:

- `transform` attr: `nsvg__parseTransformArgs` (`:1574-1600`) rescans to
  `)`/end on every failed function; `parseTransform` (`:1690-1722`)
  advances 1 char. `transform='matrix(matrix(matrix(…'` ×80k, 560 KB file
  → **12.2 s** (clean ×4/doubling).
- Class styles: every class token scans all declarations and re-parses
  matches (`:1852-1856`). 20k decls + 20k elements, 1.19 MB → **2.1 s**.
- Gradient lookup: linear `nsvg__findGradientData` (`:842-853`) per shape.
  20k gradients + 20k shapes referencing the list tail, 2.13 MB → **2.0 s**.
- Gradient stops: insertion scan + realloc-per-stop (`:2814-2832`). 80k
  ascending stops, 2.0 MB → **1.8 s**.

Even the 2 MiB-capped button-map path admits multi-second stalls; the theme
path is uncapped and a stall on a decode worker starves a 1–4 worker pool,
while a second size stalls the render thread.

### High — unbounded allocation, large amplification; no input cap

`nsvgParseFromFile` (`:3221-3249`) has no size cap. Measured RSS: 800 KB of
`<line/>` ×100k → 45.6 MB; 2.0 MB style file (32-class selector lists
duplicating 100 KB property text per class) → 65 MB. Path points ~16×,
shapes ~50× amplification. On a memory-constrained handheld a small theme
file OOM-kills the UI. (Also `ftell` stored in `size_t` compared
`size == -1l` at `:3231-3232` — works by conversion, fragile.)

### Medium-high — tiny `stroke-dasharray` amplifies raster work unboundedly

Output-box caps don't bound dash expansion: `nanosvgrast.h:802-836` iterates
path-length/dash-length, expanding stroke geometry per dash; the parser
only rejects dash sum ≤1e-6 (`nanosvg.h:1824`). Verified: 100×100 SVG, one
100-unit line, `stroke-dasharray="0.000005"` (186-byte file) → **0.74 s**
host raster at 100×100. Dash just above 1e-6 with a path zig-zagging to
large coordinates (shapes may extend arbitrarily beyond the viewBox; no
caller checks shape bounds) makes iterations and edge memory effectively
unbounded. Fix at the call boundary: reject/clamp dash sum × scale below
~0.5 px, cap total dash iterations, sanity-bound shape bounds/strokeWidth
against the box. (`nanosvgrast.h` gets its own queue review later; this is
the caller-visible half.)

### Medium — no file-size or shape-count cap on theme/boot SVG (extends prior uncapped findings)

Contrast ButtonMap's 2 MiB, catalogue 4 MiB, theme-XML caps. Verified:
60,000 full-canvas `<rect>`s (3.3 MB) parse+rasterize in **6.8 s** host at
100×100 — per distinct size, up to 4 workers concurrently, retained per
size in the unbounded cache (prior M2). Theme zip download is itself
explicitly unlimited (`NanoMenuEsdeMenu.cpp:966`). Boot override has the
same hole on the cold-boot path, with no fallback to the bundled logo if
the override is corrupt — boot screen lost every cold boot until removed
(`NanoBootScreen.cpp:136-140`). A stat-size cap (2–4 MiB, matching
ButtonMap) plus a post-parse shape/path count check closes most of it.

### Medium — realloc-failure paths write through NULL / corrupt state

Confirmed by fault injection (`--wrap,realloc`). `nsvg__addPoint`
(`:733-742`): `p->pts = realloc(...); if (!p->pts) return;` loses the old
block, leaves `cpts` doubled and `pts==NULL`; next `addPoint` writes
`p->pts[…]` → NULL write (ASan SEGV at `:740`). Gradient stops
(`:2814-2816`): `nstops` incremented before realloc; on failure old stops
leak and a later stop insertion-reads uninitialized `stops[i].offset`.
`nsvg__addShape` malloc failure (`:990,1061`) leaves `p->plist` attached to
the next shape or leaked. Reachable precisely when the allocation finding
above forces OOM — graceful degradation becomes a crash.

### Medium — uninitialized transform arguments

`nsvg__parseMatrix/Translate/Scale/SkewX/SkewY/Rotate` (`:1603-1688`) use
`args[]`/`t[]` without checking `na`: `matrix(1,2)` premultiplies 4
uninitialized floats, `translate()`, `translate` (no paren),
`rotate(45,10)` similarly. Proven by differential build
(`-ftrivial-auto-var-init=pattern` → NaN xform/bounds, `=zero` →
identity-ish, same inputs). Garbage geometry flows to the rasterizer.

### Medium — `nsvg__xformInverse` writes identity to the wrong operand; linear `fx/fy` uninitialized

`:535-541`: on singular determinant it does `nsvg__xformIdentity(t)`
instead of `(inv)`, leaving `inv` uninitialized and mutating the caller's
matrix. In `nsvg__createGradients` (`:3172,3183`) that corrupts
`shape->xform` to identity and feeds stack garbage through
`nsvg__getLocalBounds`; in `nsvg__scaleToViewbox` (`:3149,3154`) a singular
gradient xform stays singular. Separately `nsvg__createGradient` mallocs
without memset (`:886`) and the linear branch never sets `grad->fx/fy`
(radial sets them at `:926-927`, dividing by `r` → NaN when `r=0`).
Trigger: `transform='scale(0)'` + `fill='url(#g)'`, or zero-length linear
gradient. Values vary run to run under `MALLOC_PERTURB_`.

### Medium — no finiteness validation; NaN/inf propagate to callers and UB casts

`nsvg__atof` (`:1125-1181`): `0e999` → NaN, `1e999` → inf. Confirmed:
`width='1e999'` → `image->width=inf`, which passes the theme caller's
`> 0.5f` guard (`NanoThemeEngine.cpp:1243,1274`); then `s=boxW/inf=0`,
`ow=(int)(inf*0+0.5f)=(int)NaN` (`:1278`), same in the embedded-raster
branch (`:1265`). Boot: NaN shape bounds pass `x1<=x0`
(`NanoBootArt.cpp:65`), `logoScale`/casts (`:186-192`) go NaN/huge.
ButtonMap: catalogue `vb` only checked `>0` (`NanoButtonMap.cpp:656`), so
inf/tiny `vb` drives fit casts — dev-trusted, lower weight. Negative
viewBox + `preserveAspectRatio='…meet'` divides by `sx=0` (`:3107-3121`) →
all points NaN. Also `rgb(999999999999999999999%,0%,0%)` → out-of-range
float→`unsigned int` cast at `:1308` (UBSan-confirmed); `rgb(-1,0,0)` wraps
via `%u` and clips to 255 instead of 0. One `isfinite` check per call site
plus clamping in `nsvg__atof`/colour parsing closes the class.

### Medium-low — the three 2026 nanosvg CVEs are present; vendored commit is the CVE'd commit

CVE-2019-1010258/1000032 (sscanf overflow in `nsvg__parseColorRGB`) is
**not** present — rewritten years ago. But all three 2026 CVEs reproduce
under UBSan against the vendored headers, and upstream HEAD is the affected
commit — there is nothing to update *to*:

| CVE | Site | Trigger |
|---|---|---|
| CVE-2026-88366 (7.5) | `nanosvg.h:2312` arc `ndivs` cast | `A 1e38 1e38 …` → NaN→int |
| CVE-2026-88367 (6.5) | `nanosvgrast.h:605` `curveDivs` cast | `stroke-width='1e38'` → inf→int (Fedora patch exists) |
| CVE-2026-88368 (7.5) | `nanosvgrast.h:881` `addActive` | coords ±1e9 in 100×100 viewBox → fixed-point overflow→int |

All reachable from downloaded theme SVGs (arc bug at parse time, before any
scaling guard). Don't take the CVSS at face value: impact is UB, not
demonstrated corruption — plain `-O2` x86_64 rasterized all three without
crashing, aarch64 `fcvtzs` saturates. Real exposure is UBSan-halt builds
(test defaults) and unspecified behaviour in a privileged parser. Fix =
finite/range clamps at the three cast sites as documented local patches.

### Low / correctness with security adjacency

- **XML layer is a tag scanner, not XML** (`:260-375`): comments/CDATA/PI/
  DOCTYPE end at first `>`, so markup inside a comment parses as real
  shapes — confirmed `<!-- > <rect width='99'/> -->` draws the rect.
  Conversely `>` in an attribute value truncates the tag. Entities never
  decoded (breaks `id='a&amp;b'` ↔ `url(#a&amp;b)` matching). Duplicate
  attributes last-wins; ~126 attrs/element cap silently drops the rest;
  `<stop/>` with no attributes is named `stop/` and ignored. No nesting
  validation: stray `</g>` pops a real frame; `pathFlag` checked/cleared
  (`:2870,2930`) but never set — nested-path guard is dead.
- **Attr-stack cap imbalance** (`:783-795`): push beyond 127 groups is a
  no-op, pops still decrement. Confirmed: 200 nested `<g fill='red'>`,
  close 150 → rect renders black though still inside 50 red groups.
- **Gradient semantics**: stops attach to most-recent gradient regardless
  of nesting/closure (a `<stop>` after `</linearGradient>` still appends);
  duplicate ids last-defined wins; `xlink:href` drops first char blindly
  and reads `href+1` for empty href; plain SVG2 `href` unsupported; stop
  offsets unclamped. Ref-chain loop capped (32 + self-check) — good.
- **viewBox parsing** (`:2679-2698`): leading space/comma shifts all four
  values; truncated viewBox `return`s, skipping later attributes; nested
  `<svg>` overwrites size; default align is NONE not meet; percent
  width/height → 0; `em`/`ex` multiply by `fontSize` defaulting to 0.
- **ButtonMap**: re-read/re-parse/re-rasterize every scroll frame, no cache
  or negative cache (wasteful with bundled art, per-frame 2 MiB parse with
  an override; truncation silent). Rasterizer NULL not checked before
  `nsvgRasterize` (`NanoButtonMapArt.cpp:1456-1458`; theme/boot check) —
  OOM NULL deref. Catalogue `dr.file` joined unsanitised (`:1431`) reads
  any ≤2 MiB readable file and displays its shapes — dev-override trust.
- Embedded NUL truncates parse at all sites (C-string API); garbage input
  returns non-NULL zero-size image, not NULL; NULL `input`/`units`,
  `dpi<=0` crash or inf-scale (callers pass constants).

## Checked and cleared

- **No XXE / entity expansion / external fetch**: DOCTYPE subsets skipped
  as bogus tags, `&x;` literal, `url(http://…)` and gradient href resolve
  only against in-document ids; `<image>`/`<use>`/`<script>`/text/fonts
  ignored (probe-verified, no file opens). No billion-laughs surface. Only
  external-content path is the theme embedded-raster branch (prior stb F3).
- Gradient ref cycles terminate; attr stack, dash count (8), classes per
  block (32), attrs/element bounded; arc subdivision bounded; cubic
  flattening level-capped (`nanosvgrast.h:344`) — unbounded terms are
  shape count and dashes, not curves. Scanline fill clips to width.
- Output multiplication overflow: theme box panel∩2048² with `size_t`
  alloc; boot panel-sized; ButtonMap <8192/side (area caveat above).
  Lifetime/ownership clean at all sites; per-call locals, no shared
  mutable state; concurrent parse of same file safe.
- 300k mutated-seed inputs under ASan/UBSan (after removing the H1 seed,
  which it rediscovered) produced no other memory/UB reports. Not a
  proof, but no additional crash class surfaced.

## Refactors, in leverage order

1. **Cap at the theme boundary**: stat-size cap (2–4 MiB) before
   `nsvgParseFromFile`, post-parse shape/path/dash-work budget, `isfinite`
   on image dims/bounds. One place closes the allocation, shape-count,
   dash, and inf-cast findings for the untrusted path; mirror the size cap
   at boot.
2. **Documented local patches**: class-recursion guard (High), three CVE
   cast clamps, realloc-failure handling — each marked in README with the
   upstream base `239e102` so the next refresh is a diff, not archaeology.
   Pin the commit + patch list in `nano/nanosvg/README.md` (closes C27).
3. **Fuzz/malformed test**: feed hostile SVGs (the triggers above) through
   the existing ASan+UBSan test defaults; add a nanosvg fuzz target beside
   json/archive/filejob/rescue/bios.
4. Longer term, if theme supply stays untrusted: parse+rasterize in a
   sandboxed helper with rlimits, same conclusion as the QR/media reviews.

## Gaps

No device run; timings/RSS are host x86-64, handheld impact worse but
unmeasured. `nanosvgrast.h` internals not fully audited (own queue entry;
dash/CVE sites checked as caller-visible). No MSan/valgrind in VM —
uninitialized findings proven via auto-var-init differential and
`MALLOC_PERTURB_`. 32-bit overflow paths reasoned, not executed (need
multi-GB inputs; OOM bites first). Dedupe by report text.
