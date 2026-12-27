# Adversarial review: `nano/NanoMenuSbIcons.h`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (462 lines). Byte-identical at
linux-next tip `3f3bc53d`, so every finding stands at tip.

Evidence: full structural read of the header; its only includer
(`NanoMenuRender.cpp`, in `[core]`), the memory-PNG decoder/upload path
in `NanoMenuPS3Icons.cpp`, the status-bar draw/fallback, `ASSETS.md`,
`ATTRIBUTION.md`, and the Linux asset keep-list. The five embedded PNGs
were parsed independently through the relay: declared lengths, chunk
CRCs, IHDR, zlib stream, unfiltered RGBA pixels, alpha bounding boxes
and glyph silhouettes. No device/GL run.

Deduped against PR #160: the `NanoMenuRender.cpp` review filed the
one-shot NDS asset load caching failure permanently (including the
dead status-bar retry) and NPOT mipmap handling in
`createIconTexture`; the `NanoMenuPS3Icons.cpp` subject is a separate
queue file. Cited, not re-raised. This review is the generated header
itself and the five-icon set contract it does not express.

## Architecture verdict

The centre is exact. Five PNGs — speaker, speaker-mute, Wi-Fi,
Bluetooth and music note — total 6,973 bytes, embed with no `/data` or
`/system` dependency, and are tinted at draw with a procedural
fallback behind them. Every declared length equals its array, every
chunk CRC is valid, every image is 96×96 RGBA8 with only IHDR/IDAT/IEND,
every visible pixel is pure white, and the alpha silhouettes match
their names (mute adds the slash; note is the narrow glyph). The
weaknesses are identity at the joins: the header is five loose arrays
plus five loose lengths, with no generator, source identity, table,
dimension/format contract or test tying the set together — so the
caller hand-lists the set twice and already disagrees with itself.

## Medium

### 1. The five-icon set is hand-listed in the caller, and the loaded check omits mute

The header offers no table or set abstraction, so
`ensureNdsAssets()` spells the set out as five `ndsLoadTexMem` calls
and then spells it again as the success predicate — with only four
members (`NanoMenuRender.cpp:945-951`):

```cpp
mNdsSbIconsLoaded = (mNdsSbSpeaker && mNdsSbWifi && mNdsSbBt && mNdsSbNote);
```

`mNdsSbSpeakerMute` is loaded but never checked. If that one decode or
upload fails while the other four succeed, `mNdsSbIconsLoaded` is true,
the procedural fallback is suppressed, and the muted state draws
`sbIcon(0, …)`, which returns without drawing (`:3742-3750`): volume
at zero shows no speaker glyph at all, rather than the fallback's red
slash. The reverse drift is equally available to the next icon added
to the header. A table in the header (name, bytes, length) that the
caller iterates for both load and success makes the set one list; the
one-shot/no-retry behaviour around it is the already-filed
`NanoMenuRender.cpp` finding, not re-raised here.

### 2. "Auto-generated" with no generator, source identity, or identity test

The two-line header comment (`:1-2`) is the whole provenance record:
no generator script in the tree references this file, no SystemUI
vector names, AOSP version, rasteriser or settings are recorded, and
no test reads the header. `ASSETS.md:131` accordingly calls the
attribution only "PLAUSIBLE per the code", and `ATTRIBUTION.md:116`
credits AOSP generically. Nothing pins which glyph is which:
swapping the speaker and speaker-mute arrays, regenerating one icon
from the wrong vector, or producing a non-square image all compile
and pass every gate — the decoder accepts any image at least 2×2
(`NanoMenuPS3Icons.cpp:456-461`) and the caller stretches whatever it
gets into a square quad (`NanoMenuRender.cpp:3742-3745`). The same
five glyphs also exist a second time as shipped PNG files:
`ASSETS.md:131` says they ship through the `nds_*` glob but are unused
("could be dropped"), yet `linux/package/thimsy-data/assets.list`
still keeps all five `nano_xmb/nds/nds_sb_*.png` entries. Those copies
are not in this tree, so embedded-vs-shipped identity cannot even be
checked here; the two representations can drift independently, and
the unused one still costs package space. Either the generator (with
source names/settings) lands beside the header and a test pins
lengths/dimensions/hashes, or the header should record the hashes and
the external copies should go.

### 3. Lengths are hand-duplicated constants, not `sizeof`

Each array is paired with a separate `static const int …Len` literal
(`:97`, `:198`, `:305`, `:412`, `:462`). All five are correct today —
verified byte-for-byte — but nothing ties them to the arrays: no
`static_assert`, no `sizeof`, no span type. A regeneration or edit
that changes an array without its constant is silent in both
directions. A too-small length truncates the PNG and the icon falls
back (or, per finding 1, vanishes if it is mute); a too-large length
hands libpng a buffer longer than the object, and the memory reader
reads past the array into adjacent rodata. The `int` type also
repeats the decoder's signed-length contract instead of stating the
size once. `sizeof(array)` at the call site, or a table entry built
from it, removes the second copy of the fact.

## Medium-low

### 4. Transparent pixels are black, so linear filtering darkens every edge

"Mono-white" holds only where alpha is non-zero: every visible pixel
is `(255,255,255)`, but every fully transparent pixel is
`(0,0,0,0)` (verified across all five images). The caller decodes
with `monoWhite=false` (`NanoMenuPS3Icons.cpp:459`), so the black
survives into the texture, which is sampled with `GL_LINEAR`
(`uploadRGBA`, `:249-269`). Filtering interpolates RGB and alpha
independently: a sample halfway between an opaque white texel and a
transparent black one is `(0.5,0.5,0.5,0.5)`, and src-alpha blending
then contributes a quarter of the tint instead of half — a dark
fringe on every glyph edge, most visible exactly where the tint is
lightest. The tree already knows the fix shape: `decodeRGBA`'s
`monoWhite=true` arm forces RGB to white everywhere, transparent
included, and the embedded console icons use it (`:1154-1155`). Either
the generator emits white RGB under zero alpha, or this load passes
`monoWhite=true`; today the header's own claim is what makes the
caller pass `false`.

### 5. 96×96 is NPOT, and the upload never mipmaps, so the downscale aliases

The glyphs draw at 12–13.5 DS units (`NanoMenuRender.cpp:3750-3760`),
which is roughly 34–38 physical pixels on a 720-wide panel — a
2.5–2.8× minification of the 96×96 source. `ndsLoadTexMem` uploads
through `uploadRGBA` with `wantMipmap` defaulted false, and 96 is not
a power of two, so GLES2 could not mipmap it even if asked
(`uploadRGBA` POT-guards exactly this). Minification is therefore
plain `GL_LINEAR`: each output pixel samples a 2×2 neighbourhood of
a source area roughly eight times larger, so thin strokes (the
Bluetooth diagonals, Wi-Fi arcs, mute slash) shimmer and change weight
with panel scale instead of averaging. A 128×128 rasterisation plus
`wantMipmap=true` for this caller, or generating at the drawn size,
closes it; as generated, the extra resolution the header pays for is
mostly discarded by the sampler. (The already-filed NPOT finding was
`createIconTexture` requesting mipmaps unconditionally; this is the
opposite join — a generated size that can never have them.)

### 6. Header linkage and naming are latent duplication

All ten symbols are `static const` at global scope with no namespace:
internal linkage, so every translation unit that includes the header
gets its own 6,973 bytes of arrays (and distinct addresses), and the
`kNdsSb…` names sit in the global namespace of a `[core]` TU that
already includes `xmb_icons.h`'s similarly loose symbols. Today there
is exactly one includer, so nothing is duplicated yet; the first test
or second renderer to include it pays for a private copy and cannot
compare pointers. `inline constexpr` variables (or one table in a
namespace, per finding 1) state the intended sharing. `nano/docs/
SUBSYSTEMS.md:34` also describes this header as "glass icon relight
(normal map, fresnel)", which it is not — the doc line belongs to
`NanoMenuPS3Icons.cpp`.

## Cleared

- All five declared lengths equal their arrays; all chunk CRCs valid;
  single IDAT each; no ancillary chunks, metadata or trailing bytes.
- Every image is 96×96, 8-bit RGBA, non-interlaced; visible pixels
  are pure white with alpha as the only signal, so tinting is exact
  away from edges.
- Glyph identities match names by silhouette and bounding box
  (speaker 12–83, mute 5–84 with slash, Wi-Fi full-bleed 0–95,
  Bluetooth 12–83, note 24–71); no swapped pair.
- Embedding genuinely removes the file dependency, and the procedural
  fallback covers a whole-set decode failure.
- Attribution exists (`ATTRIBUTION.md:116`, Apache-2.0); the gap in
  finding 2 is reproducibility/identity, not a missing credit.
- `#pragma once`, const data, no writable state, no platform headers:
  the header itself is platform-neutral and belongs in `[core]` with
  its includer.

## Refactors, in leverage order

1. One table in the header (name, data, `sizeof` length) iterated by
   the caller for load and for the all-loaded predicate, mute
   included.
2. Land the generator with source vector names, AOSP version and
   raster settings; pin dimensions and hashes in a test; drop the
   unused shipped `nds_sb_*.png` copies (or generate both from the
   one source and check identity).
3. Emit white RGB under transparent pixels (or decode
   `monoWhite=true`), and rasterise at 128×128 with mipmaps enabled
   for this caller.
4. `inline constexpr` / namespaced symbols so a second includer
   shares rather than copies.

## Gaps

Static review plus independent PNG parsing through the relay; no
device or GL run, so the edge fringe and minification aliasing are
assessed from the pixel data, sampler state and draw sizes, not
observed on a panel. The shipped external PNG copies are not in this
tree, so embedded-vs-shipped byte identity could not be checked, and
the source SystemUI vectors are unnamed, so glyph-to-vector identity
rests on silhouettes. Tip assessed by diff (empty). No extract was
created locally; the local checkout tripped an execution-risk notice,
so the file was read as plain text through the relay.
