# nano/stb_image.h — vendored adversarial review (2026-12-22)

Base `373eaef6` (file byte-identical at current `origin/linux-next` `9139adde`).
Review only; no fixes. Deduped against PR #160: A3 (uncapped decode at 3 of 4
nano sites, HIGH), its libpng extension, PS3Menu medium 10, NanoMenuRender
PNG extensions, and C07 (shaderc LUT byte budget) are **not re-reported**
except where this pass materially extends them. PR #164
(`remove/drastic-runner`) does not touch this header or any stb call site;
all findings apply unchanged on top of it.

## Provenance — exact snapshot, no local hardening

- v2.27 label (2021-07-11), 7,877 lines, 278,006 bytes, blob `1734526f`,
  sha256 `e4b91dc70192b9d998b0103c5e7e2abf531329a27309d239bee9057c519c4b24`.
- Code is **byte-identical to upstream `nothings/stb` commit `5ba0baaa`**
  (2021-07-26, "Reject fractional JPEG component subsampling ratios"), two
  commits past the 2.27 bump — a late-July-2021 snapshot still labelled
  2.27. The **sole local modification** is the licence footer
  (`stb_image.h:7857-7859`): upstream's dual MIT/public-domain text replaced
  by a Google-internal third-party note ("Dual-licensed, using the least
  restrictive per go/thirdpartylicenses#same. Public Domain"), consistent
  with vendoring through a Google/Android `third_party` tree via GammaOS.
  No code changes, no backported fixes: every upstream bug fixed after
  2021-07-26 is present. Upstream latest is 2.34 (2026-11-19); 2.28
  (2023-01-29) is self-described "many error fixes, security errors, just
  tons of stuff".
- In-tree: single addition `d3f13e8e`, never modified; only stb header in
  the tree (no write/resize/truetype, no duplicates). It is **inherited
  verbatim from upstream GammaOS** — absent from `fork_only` in
  `tools/nano-tree/upstream.json`, no `patches/thimsy/` diff for it. Nobody
  owns it, and updating it creates a ~7,900-line patch delta against
  upstream, which is presumably why it has never been updated. No pin,
  sha256, version record, or update process anywhere in tree (contrast
  nanosvg's README, liba52/rcheevos version+licence in `nano/Android.bp`,
  Buildroot `.hash` files).

## Compile-time config — two instantiations, divergent allowlists

| TU | Defines | Formats compiled |
|---|---|---|
| `nano/NanoMenuPS3Icons.cpp:46-51` (impl for all of nano) | `STB_IMAGE_IMPLEMENTATION`, `STBI_ONLY_JPEG/PNG/BMP`, `STBI_NO_FAILURE_STRINGS` | JPEG, PNG, BMP |
| `nano/shaderc/Image.cpp:38-46` (separate `thimsy-shaderc` process) | `STB_IMAGE_STATIC`, `STBI_NO_STDIO`, `STBI_ONLY_PNG/JPEG/BMP/TGA`, `STBI_MAX_DIMENSIONS=8192` | PNG, JPEG, BMP, TGA |

Declaration-only includers (`NanoMenuPS3Menu.cpp:57`,
`NanoMenuScraper.cpp:31`, `NanoThemeEngine.cpp:27`) repeat none of the
defines, so they see declarations for all formats/APIs; nothing stops a
future `stbi_load_gif_from_memory` call failing only at link time — or
someone "fixing" that by widening the allowlist (see GIF CVEs below).

Defaults in force: stdio enabled in nano; plain malloc/realloc/free, no
allocator cap; `STBI_ASSERT` = `assert` with `NDEBUG` not set by the tree
(assert liveness depends on build variant); `STBI_NEON` never defined, so
the ARM NEON JPEG path is off even on the arm64 target (SSE2 only on x86
host builds); `thread_local` failure/flip globals (failure reason never
set in nano TU). Nano TU has **no `STBI_MAX_DIMENSIONS` override** — the
default per-side cap is 1<<24, which bounds neither total pixels nor chunk
allocation. All call sites are 8-bit, `req_comp=4`; no flip, 16-bit,
float, callback, or GIF API use anywhere.

## Known vulnerabilities in this snapshot

### Reachable as configured (JPEG both TUs; TGA shaderc only) — HIGH

1. **CVE-2021-37789** (8.1) heap overflow in `stbi__jpeg_load`, explicitly
   v2.27. https://nvd.nist.gov/nvd.cfm?cvename=CVE-2021-37789
2. **CVE-2022-28042** (8.8) heap use-after-free in `stbi__jpeg_huff_decode`,
   v2.27, fixed 2.28. https://www.cve.org/CVERecord?id=CVE-2022-28042
3. **CVE-2022-28041** (6.5) integer overflow in progressive-JPEG DC decode,
   v2.27, fixed 2.28. https://github.com/nothings/stb/pull/1297
4. **CVE-2023-45663** (5.3–5.5) unchecked `stbi__getn` in `stbi__tga_load`:
   uninitialized-memory disclosure, attacker-controlled size; ≤2.28, **no
   upstream fixed version recorded**. Reachable only via shaderc TGA.
   https://security-tracker.debian.org/tracker/CVE-2023-45663

JPEG inputs are genuinely untrusted: scraped box/fan art
(`NanoMenuScraper.cpp:740`), downloaded-theme art
(`NanoThemeEngine.cpp:1173,1259`), album covers from SD/network shares
(`NanoMenuPS3Icons.cpp:567`). Extension is never a boundary — stb sniffs
content (PNG→BMP→JPEG, TGA last in shaderc), so JPEG payloads arrive
under `.png`/`.bmp`/`.webp` names too. This is the material extension of
A3: A3 framed the risk as OOM from missing caps; the decoder itself is
memory-unsafe against crafted JPEGs in a long-lived, privileged UI
process, and caps do not fix that. **Updating the header is the fix**;
2.28+ closes 1–3.

Non-CVE, same class: the 2.28 batch (PR #1297) fixed PNG second-IDAT
huge-length → multi-GB realloc OOM (reject IDAT >1 GiB — directly
relevant: nano has no input-size cap), JPEG `grow_buffer_unsafe` negative
`code_bits` UB shift, Huffman bounds, signed-overflow checks, invalid
DEFLATE codes. 2.31–2.34 add BMP header/dimension and progressive-JPEG
hardening. No PNG/BMP CVEs exist in any version.

### Compiled out — present in source, live if the allowlist widens

GIF: CVE-2023-45661/45664/45666/45667, CVE-2023-43281, and 2026's
CVE-2026-5185/5186/5313 (≤2.30, no fixed version in records). HDR:
CVE-2021-42715. PNM: CVE-2021-42716. PIC: CVE-2021-45340/2023-43898.
Vertical-flip CVE-2023-45662 requires flip-on-load, never enabled.
CVE-2021-28021 (JPEG, 2.26) is fixed in this snapshot. The `ONLY_*`
allowlist is currently load-bearing security policy that exists only as
defines inside an album-art file (see Architecture).

## Call sites (6 decode + 2 info, 5 files, no tests)

| Site | Input / trust | Cap before decode | Notes |
|---|---|---|---|
| `NanoMenuPS3Icons.cpp:564,567` album art | SD/network-share cover beside music; untrusted pack | **Only capped nano site:** `stbi_info`, >4 MP reject | TOCTOU (F5 below); failure cached |
| `NanoMenuPS3Menu.cpp:9425` cinfo bg | Fixed bundled/privileged paths | None | Render thread, tried-once latch (F7) |
| `NanoMenuScraper.cpp:740` scraped/ES-DE/PICO-8 art | Downloaded (≤32 MiB at download), SD media, `.p8.png` ROM itself | None; `maxDim` is post-decode | Also sync on render thread via ES-DE viewer; fanart retry loop (F1) |
| `NanoThemeEngine.cpp:1173` theme art | Downloaded theme zip, SD theme, scraped art | None; 2048 box cap post-decode | Universal fallback AID→stb→libpng any ext; 2× native copy; 1–4 workers (F4) |
| `NanoThemeEngine.cpp:1259` SVG-embedded base64 raster | Same theme trust | None at any layer | No downscale, native texture, per-size re-decode on render thread (F3) |
| `NanoThemeEngine.cpp:1797` `stbi_info` | Theme raster dims | Header only | Cached either way |
| `nano/shaderc/Image.cpp:62` shader LUT | RetroArch/user packs, roots-restricted, ≤64 MiB | Side ≤8192, no area cap | Separate process, RLIMIT/cgroup, `bad_alloc` caught (F6, cf. C07) |

Cleared: NULL checks and `stbi_image_free` on every path, no double-free,
`req_comp=4` everywhere, downstream `w*h*4` in `size_t`/64-bit (no wrap on
arm64), scraper download cap + magic check, shaderc int-length guard.

## New / materially extended findings

**F1 — Medium: focused fanart with an undecodable file re-decodes
forever.** `drawPs3CinfoBg:9402` re-requests whenever `!mFanartTex`;
`saArtThreadFunc:840` publishes only successes — no negative cache for
`SA_CINFO_FAN`, unlike box/theme/album/cinfo-bg/viewer. A tiny truncated
file claiming ~500 Mpx, or a missing file on a network share, re-queues
every frame after 0.5 s dwell; in-flight dedupe limits it to one at a
time, permanently saturating the single scraper worker and starving all
other boxart while that game is focused.

**F2 — Medium (extends A3 to non-PNG): tiny-file → giant alloc.**
BMP header dims then `malloc_mad3` before pixel data is read
(`stb_image.h:5516-5520`): a ~100-byte truncated `.bmp` — or BMP content
named `.box.png` — attempts up to ~2 GB at scraper/theme/cinfo sites.
JPEG SOF dims (≤65535²) drive plane allocs from header (`:3263,3302`)
the same way. Download caps and theme box sizes are irrelevant; the
ES-DE viewer variant does it on the render thread. Local UI OOM-kill via
malicious theme/art pack or compromised scraper response; no privilege
boundary crossed beyond the already-privileged UI process.

**F3 — Medium-low: SVG-embedded raster bypasses every theme cap**
(`NanoThemeEngine.cpp:1246-1268`). Uncapped SVG read + base64 decode +
decode + copy (~4× native), uploaded native-size despite the 2048 cap
the sibling path enforces; focus-scale animation re-decodes
synchronously on the render thread per new box size, caching one
full-native texture per size, no eviction until theme reload.

**F4 — Medium-low: theme pool concurrency multiplies F2.** Up to 4
workers (`NanoThemeEngine.cpp:288-294`) decode uncapped simultaneously,
each holding stb buffer + vector copy (+downscale buffer); the 16/48 MB
done-budget gates only finished results. Four huge backgrounds in one
theme = four concurrent giant allocs on a 1–3 GB handheld.

**F5 — Low: album cap is TOCTOU and input-unbounded**
(`NanoMenuPS3Icons.cpp:564-567`). `stbi_info` and `stbi_load` reopen the
path; decoded dims never rechecked against 4 MP, so a swapped/grown file
on a writable share decodes unbounded. No file-size/CPU bound either: a
multi-GB ancillary-chunk PNG cover stalls the shared art worker
indefinitely.

**F6 — Low: shaderc TGA + area** (`nano/shaderc/Image.cpp:62-69`). Only
TGA exposure in tree (CVE-2023-45663 above); 8192×8192 = 256 MB RGBA per
LUT, ≤64 LUTs retained, bundle cap checked after (cf. C07). Contained on
Linux by cgroup/RLIMIT + caught `bad_alloc`; Android `limitMemory` is a
no-op. Preset author DoSing own compile.

**F7 — Low: cinfo background** (`NanoMenuPS3Menu.cpp:9420-9425`) uncapped
synchronous render-thread decode of a fixed path, tried-once; replaced
`/data` file can hang/OOM UI once per boot. GL upload result unchecked
(also theme/scraper upload helpers).

**F8 — Low: scraper/album queues unbounded** (path strings; CPU backlog,
stale fan jobs still decode).

## Architecture verdict

**Shared core is right; placement and ownership are wrong.** A
platform-neutral single-header decoder in `[core]` is exactly the
shared-code pattern: identical decode on Android/Linux/host, covering
the cases the platform decoder demonstrably fails (scrape art,
`NanoMenu.h:5327-5328`) or is absent (shaderc LUTs, minimal boot).
Replacing it per-platform would fork behaviour for no gain.

What's wrong: (1) the implementation lives inside
`NanoMenuPS3Icons.cpp` — an album-art file — so the format allowlist,
failure-strings, and missing dimension cap are global side effects of an
unrelated feature; (2) it sits in nano root masquerading as first-party
code, absent from `nano/build/sources.txt`, classified `production` in
the PR #160 ledger, compiling under nano's `-ffast-math`/`-Werror`
regime, while liba52/nanosvg/rcheevos get directories, READMEs, NOTICE
entries, separate libs, relaxed warnings (shaderc's instantiation does
get pragma isolation — the better pattern); (3) no wrapper — four
callers open-code load/downscale/free with divergent caps (A3), `stbi_*`
types leak into four files; (4) theme dispatch is extension-first then
universal fallback through stb/libpng/AImageDecoder, so any cap added to
one decoder is bypassed by fallback unless enforced pre-dispatch; PNG is
decodable three ways in one process, JPEG three ways on Linux; (5)
upstream-inherited status makes the obvious fix (update) the one nobody
can do cheaply.

**Licence/hygiene — Low.** The header tail is public-domain only (no MIT
text in file), yet `nano/shaderc/Image.cpp:5`, `nano/shaderc/README.md:5`,
and `linux/package/thimsy-shaderc/thimsy-shaderc.mk:22` claim "public
domain or MIT". `nano/NOTICE`, root `NOTICE`, and `ATTRIBUTION.md` omit
stb_image.h entirely — the only vendored component in nano with no
NOTICE entry, version, or pin. The Linux image also ships a **second,
downloaded stb** inside SDL2_image 2.8.12
(`linux/package/thimsy-sdl2-image/`, `SDL2IMAGE_BACKEND_STB=ON`, PortMaster
GUI) of unrelated vintage, tracked only via the SDL_image version/hash
and never named in licence files; `thimsy-sdl2-mixer` similarly bundles
stb_vorbis. Legally low-risk (public domain); as hygiene, untracked.

## Refactor, in leverage order

1. **Update the header** to current upstream (2.34) wholesale — never
   patch in place — accepting the one-time divergence from GammaOS:
   move it to `fork_only` in `tools/nano-tree/upstream.json` (or
   `nano/third_party/stb_image/`), regenerate patch series + census in
   the same change, record version + sha256 + source in a README
   mirroring `nanosvg/README.md`, add the NOTICE entry, fix the MIT
   claim. Re-run a fuzz/ASan host corpus of theme/scrape/album samples.
   Until then, items 2–3 are the mitigation that makes the stale
   decoder safer to keep; they do not fix the JPEG CVEs.
2. **One shared capped wrapper in core** (`nano/NanoImageDecode.h/.cpp`)
   owning the single implementation TU, moved out of PS3Icons:
   file-size cap → read once → `stbi_info_from_memory` gate (checked
   64-bit `w*h`, side + pixel caps) → decode → downscale in place.
   Compile-time backstop `STBI_MAX_DIMENSIONS` (e.g. 8192) in the impl
   TU as shaderc already does. Ratchet test: `stbi_` appears only in the
   wrapper and `nano/shaderc/Image.cpp`. Negative-cache every art kind
   (F1).
3. **Format allowlist as a reviewed constant per profile**
   (`JPEG|PNG|BMP` core, `+TGA` shaderc — or drop TGA and close
   CVE-2023-45663), stated at the call site, not as a TU side effect.
   Enforce the same limits pre-dispatch in libpng
   (`png_set_user_limits`) and AImageDecoder paths so the theme fallback
   chain cannot route around them.
4. **Update cadence**: check upstream quarterly and on any stb security
   fix; name SDL_image's bundled stb in thimsy-sdl2-image licence files.

## Gaps

No device run; no crafted-image repro executed (CVE reachability is from
format/config/call-site analysis, not PoCs); assert liveness in shipped
builds undetermined from tree; SDL_image's bundled stb version not
audited; older 2.19/2.23-era CVE records could not be confirmed
present/absent in this snapshot from records alone.
