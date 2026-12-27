# Adversarial review: `nano/NanoThemeEngine.cpp` (6,590 lines)

Reviewed 2026-12-22 at queue base `373eaef6`; current `linux-next`
`9139adde` does not change this file. PR #164 (remove/drastic-runner,
unmerged) does not touch it. Read in full in four ranges, callers/build
wiring checked, deduped against PR #160 (uncapped stb/libpng theme-art
decode, SVG-embedded raster, animated-GIF resident decode, 4-worker
multiplication not re-reported). Review only; no fixes.

## Usage / architecture verdict

This is the ES-DE theme engine: theme-set resolution and live reload,
art decode pool, gamelist metadata, media lookup/deletion, and the
`renderEsde()` frame composer (carousel/grid/textlist/elements) plus
navigation/touch/transitions. It is `[core]` shared code
(`nano/build/sources.txt:67`), compiled for Android firmware, Linux
`thimsy-nano`, and host — but it contains no `Cap::`/`nanoplat::` seam:
it is `NanoMenu::` methods on the god-class (no header of its own;
declarations in `NanoMenu.h`), directly using AImageDecoder,
`property_get`/`persist.gammaos.*`, `__system_property_serial`,
hardcoded `/data/system`, `/system/etc`, `/storage/emulated/0/ES-DE`
roots, and GLES2. Linux works because the compat layer emulates Android
and the image provides those paths — Android-shaped shared code, not
seam-isolated. The genuinely shared part is the GL-free
`NanoEsdeTheme` parser, correctly treated as a separate model; but the
parser validates structure only (512 files / 16 MB / 64 KB value caps,
path confinement), not numeric ranges, so every render branch
re-derives its own clamps, inconsistently. Cache invalidation is the
recurring weakness: tex/svg/anim/dims/mediaPath/fontFaces each clear a
different subset on theme switch/delete/evict, keyed by bare path with
no generation or mtime. No unit tests cover this file; coverage is
parser-only. Theme supply is untrusted by design: downloaded sets in
`/data/system/nano_esde_themes`, bundled sets, and user sets on card
watched/reloaded live; gamelist metadata comes from card/scraper
`gamelist.xml`.

## High

**H1. Grid column loop hangs forever on NaN / huge theme geometry**
(`:3638-3667`). `clampf` passes NaN through; the parser feeds theme
text to `strtof` with no `isfinite` check (`NanoEsdeTheme.cpp:748,760`),
so `<itemSize>nan nan</itemSize>`, `<itemSpacing>nan 0</itemSpacing>`, or
`<size>nan 1</size>` makes `acc > w` permanently false — infinite loop
on the render thread every frame, and the persisted theme selection
re-hangs on every entry. Finite huge values are nearly as bad:
`<size>1000000 1</size>` is ~2×10⁷ iterations/frame and eventual signed
overflow of `columns`. No iteration cap.

## Medium-high

**MH1. No element-count cap; per-frame cost scales with theme × library**
(`:4270`, `:4678-4681`, `:4763-4766`). A 16 MB theme of minimal
unique-named `<text>` elements is ~10⁵ elements walked/measured/drawn
every frame, no culling. Each `gamelistinfo` and each
`systemdata=gamecount*` text recounts favourites by iterating all roms
with a metadata lookup per rom, per element, per frame. Cache the
per-system count; cap element/property counts at parse time.

## Medium

**M1. Uncapped `gamelist.xml` DOM parse + blocking waits**
(`:2275-2323`, `:2341`, `:2393`). `tinyxml2::LoadFile` with no
file-size/entry/duplicate/field-length cap (contrast theme parser
caps). Huge DOM or millions of duplicate `<game>` entries OOM the
worker; `kGlWait` blocks the render thread with no timeout/cancel,
head-of-line behind prefetch; pool destructor joins unconditionally.
One pathological gamelist stalls toward the watchdog / hangs teardown.

**M2. Theme texture/SVG caches have no byte/entry budget**
(`:1467-1497`, `:1752-1790`). Every distinct theme raster/SVG ever
drawn stays resident until theme reload/park; the 16/48 MB budget
gates only finished-but-not-uploaded decodes, and the game-media LRU
does not cover theme art. ~100 full-screen backgrounds ≈ 300 MB
retained by browsing systems on 1–3 GB handhelds.

**M3. Gameselector rescans the whole library per element per frame**
(`:4253-4267`, `:2012-2093`). Walks every rom calling
`esdeGameMediaPath` until a hit; no-match systems rescan every frame
per bound element (first pass ~10⁵ `access()` probes on the render
thread for 10k roms). Media-path cache hits are never invalidated and
the map grows uncapped per rom × theme-supplied `imageType`.

**M4. Unbounded theme floats reach UB float→int casts**
(parser `NanoEsdeTheme.cpp:332-345,760`; sinks `:4370-4375`,
`:4438-4441`, `:4511`, `:4125`, `:4043`, `:4857-4859`, `:5166`,
`:5244`, `:5516`, `:5797`, `:6466-6467`, rotation `:193-207`).
`nan`/`inf`/`1e30` pass `strtof`; casts are UB (benign on current
ARM/x86 codegen, optimizer-dependent), NaN lands in
`scissorLogicalRect`, tiny/huge `fontSize` defeats textlist/grid
windowing so whole lists draw per frame. Rating metadata sibling:
`atof` unclamped (`:5210`), negative/NaN `clipW` into scissor.
Fix once at the parser: reject non-finite, clamp normalized pairs.

**M5. Delete-media can delete another system's media**
(`:1968-2001`). Shared-media protection scans only the same system's
roms, but deletion loops all roots × all `sysDirs` variants. Two
systems mapping to the same media dir (shared rom folder, same canon
name e.g. `PS` vs `psx`): deleting a game+media from one silently
deletes the other's cover/fanart/video/manuals.

## Medium-low

- **Prebuild record injection + unbounded records/builds**
  (`:472-535`, `:589-625`). Records written raw joined by `\x1f`/`\n`;
  theme variant text can contain those bytes via XML character
  references, forging records that persist and queue unbounded full
  theme parses at every boot. No file/record cap; `aspect` NaN defeats
  dedupe. Cap records, reject delimiters, validate aspect.
- **Quadratic text wrap, redone per frame** (`:2889-2931`,
  `:3005-3015`). Re-measures growing strings per word/char; 64 KB
  theme text or unbounded gamelist `<desc>` with a huge box is a
  per-frame render-thread hang. No wrap cache. Sibling: `imageType`
  token parsing per cell per frame (`:3493`, `:3921`, `:4489`).
- **Second-size SVG rasterizes synchronously on render thread,
  uncapped** (`:1580-1589`, `:1236-1292`). New box sizes re-parse and
  rasterize inline; focus-scale animation stalls frames repeatedly.
  Vector sibling of stb F3.
- **Rotated-text FBO failure leaves scratch FBO bound**
  (`:6439-6451`, `:6475`). Returns without restoring
  `prevFbo`/viewport/scissor; rest of frame renders into scratch.
  Slide path handles the same failure correctly.
- **Live-reload watch misses most edits; failed art cached forever**
  (`:802-848`, `:1464-1497`). Watch signatures only
  `theme.xml`+`capabilities.xml` mtime/size at FAT granularity;
  included/per-system/art edits trigger nothing, and a failed decode
  caches an empty texture permanently, so adding the missing art
  never makes it appear until manual switch.

## Low

- SVG cache key truncation at 600 bytes (`:1556-1579`): distinct
  long-path SVGs collide; pending checks never match, re-submitted
  every frame.
- Controller badge path traversal (`:5513`, gamelist `<controller>`
  at `:2320`): `../../…` escapes asset dir, arbitrary `.svg`
  decoded/displayed. Read/display only. Same helper family:
  `esdeSetDir`/`esdeUserThemes` trust property values (defense in
  depth), and path confinement is checked before `${system.*}`
  substitution, not after (`:3440` etc. → `:1593-1608`).
- Theme fonts permanently exhaust face slots (`:2876-2878`):
  synchronous `FT_New_Face`, no size cap, never freed,
  `MAX_FT_FACES=48` shared with built-ins.
- Prefetch expensive half on render thread (`:2497-2502`,
  `:2398-2443`): builds maps for every system on first frame, queue
  unbounded, superseded jobs still parse, latch never re-runs.
- Gamelist stamp signed overflow (`:2371-2373`, nanosecond mtime
  ×31) + shared-file reparse ping-pong; same-size/same-mtime edits
  never picked up.
- Metadata number overflows (`:2609-2635`, `:2579-2592`): playtime
  truncation/overflow, rating `inf`, unvalidated dates normalised by
  `timegm`. Cosmetic.
- Default rating-star write (`:2663-2675`): symlink-following
  `fopen("wb")` inside theme root, trusts pre-existing file forever,
  leaf-only `mkdir` so stars silently never appear on bundled-only
  installs.
- Badges `slots` unbounded, re-parsed per frame (`:5399-5448`);
  `<video imageType="none">` never draws `<defaultImage>` (`:5117`);
  transition/rotated-text FBOs survive `overlayGpuPark` (~7–15 MB);
  GL mag-filter leakage on shared textures and scissor assumed
  unowned (`:3749-3750` etc.); art-queue thrash >~68 images
  (`:1321-1449`); base64 signed-overflow UB (`:1016-1034`); small
  art-path defects (`.SVG` case, permanent 1×1 dims, failed-upgrade
  retry loop); clock `%%S` substring, badges alignment/dead `rows`.
- Correction to PS3Menu report: `texFor` (`:2822-2831`) has no
  callers — dead code; that reachability claim is overstated (other
  `loadColorIconTexAbs` callers stand).

## Refactors, in leverage order

1. Parser-level float validation (reject non-finite, clamp to ES-DE
   ranges) — kills H1 and the M4 cast class at one boundary.
2. Cap element/property counts beside existing file/byte caps; cap
   gamelist.xml size/entries/fields the same way.
3. Byte-budgeted LRU for theme art; cache favourite counts and
   gameselector picks; wrap cache keyed by (text,width,scale,face).
4. One boundary policy for theme + gamelist inputs: caps, clamps,
   path-component validation, re-confine after substitution.
5. Split builder/art-pool/render into own TUs; RAII for GL state
   (scissor/FBO/filter) instead of manual save/restore.

## Checked and cleared

Builder generation/cancel atomics and art-pool accounting sound;
decode target sizing overflow-safe; AImageDecoder/libpng cleanup on
all paths; variant-trigger/stand-in logic and index bounds; nav/
touch/transition bounds and input blocking; gamelist `../` rejection
and ambiguous-basename refusal; media LRU eviction; aspect-swap
backoff; carousel count/scale clamps; `strftime` buffers; scope/
default clock-status synthesis; help filtering/dedup.

## Gaps

No device run, no code executed, no crafted theme/gamelist PoC.
Linux conclusions from code/compat contracts. Dedupe by report text.
