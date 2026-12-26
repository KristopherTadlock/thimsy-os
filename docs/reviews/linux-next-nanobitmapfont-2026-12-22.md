# Adversarial review: `nano/NanoBitmapFont.h` (2026-12-22)

Single-file review from the line-count queue, real issues only, deduped against
PR #160's earlier reports (no prior NanoBitmapFont/nanofont findings exist).
Reviewed at queue base `373eaef6` (3,860 lines). The file is byte-identical at
current linux-next `8fabee35`; PR #164 (`remove/drastic-runner`, `af0ddc04`)
does not touch it, its includer, or its test. Review only, no fixes.

## Architecture verdict

This is the healthiest shape reviewed so far: a generated data table, not a
subsystem. 3,811 of 3,860 lines are glyph coverage data (224 glyphs × 128 B =
28,672 B, U+0020–U+00FF, 8×16 8-bit coverage); the only code is four
constants and `glyph()` (`:36-39`, `:3853-3857`). Fully shared and
platform-free — only `<stdint.h>`, no `#ifdef`, no GL, no allocation, no
mutable state — used identically by Android `nano-rescue` and Linux
`thimsy-rescue`, which is exactly right for the CPU Quick Menu fallback font
(PLAN.md §4.4/D10). Sole production includer is `nano/NanoCpuRaster.cpp:23`
([rescue] + [test-unit] in `nano/build/sources.txt`, not [core]/[firmware]),
so the table lands only in rescue/test binaries, not the main menu. The copy
embedded in `patches/thimsy/0002-nano-root.patch` is byte-identical at base.
Mixed licensing (OFL-1.1 glyph data / Apache-2.0 code) is documented in the
header and matches `ATTRIBUTION.md:119`. The `android::nanofont` namespace on
Linux is naming debt consistent with the rest of `nano/`, not a defect.
Findings are one caller-side resource issue and a tail of low-severity
data/test/regeneration hygiene.

## Medium-low

### Bitmap fallback has no width/length cap — long single-word name forces unbounded locked-memory allocation in the rescue process
`nano/NanoCpuRaster.cpp:142-144` (sole caller), `nano/NanoCpuRaster.h:117`,
`nano/NanoCpuRaster.cpp:161-163,184,197`

`BitmapText::render` computes `img.w = (int)cps.size() * kGlyphW * k` and
assigns `img.w * img.h` bytes with no cap on code-point count; `measure()`
has the same unchecked `int` product and `scaleFor` is unbounded above (only
the `Text` wrapper clamps `pxHeight` to 512, production `textH ≤ 64`, k ≤ 4).
The FreeType path caps width at `1<<20` (`NanoRescueText.cpp:206-214`,
"a long label at a large size must not wrap the width"); the bitmap fallback —
the path taken exactly when fonts fail — caps nothing. `wrap()` accepts a
single word wider than the line whole (`:184`, documented and tested), and
ellipsis truncation (`:197`) only runs when words were left out. Verified by
host-compiling the base sources: a 100,000-char single word at `textH=64`
survives `wrap()` intact and `render` allocates 3,200,000×64 = 204.8 MB
(2,048 B/char at k=4), although `blit` clips to a ≤40-cell panel.

Trigger: Close-dialog body is `format1(body, targetName)` → `wrap(...,3)` →
`render` per line (`NanoRescueCore.cpp:257-265`); `targetName` derives from
`gameName`/`romPath`/`appLabel` (`NanoCloseLabel.h:64-78`), sourced from
`/data/system/nano_launch_game.txt` read whole and uncapped
(`nano/rescue/nano_rescue.cpp:476-487`) or `/run/thimsy/launch.json` read
whole and uncapped (`RescueLinux.cpp:44-50,141-145`). Writers are privileged
but strings originate in card filenames/port definitions; a normal 255-char
filename is harmless (~0.5 MB) — this needs a crafted/corrupt definition or
launch file, hence medium-low. Amplification: both rescue mains call
`mlockall(MCL_CURRENT|MCL_FUTURE)` (`nano_rescue.cpp:811`,
`platform/linux/rescue/rescue_main.cpp:97`) with no `bad_alloc` handler in
the rescue loop, so the allocation is locked RAM and failure is
`std::terminate` — the safety-net menu dies while asking about closing the
stuck game. Past ~67.1M code points (k=4) `img.w`/`measure` signed-overflows
(UB; negative `w` → huge `size_t` in `assign`).

Fix: cap inside `BitmapText` (truncate code points / clamp width like the FT
path, clamp `scaleFor`), hard-break or ellipsize over-wide single words in
`wrap()`, and/or cap `targetName` at `displayName`/`Inputs`; rendering
clipped to panel width would bound it structurally. A `bad_alloc` guard in
the rescue loop is a worthwhile last resort.

## Low

### 33 identical `.notdef` boxes for U+007F–U+009F: 4,224 B duplication, inconsistent control rendering
`nano/NanoBitmapFont.h:1658-2216`, `:3855`; `nano/NanoCpuRaster.cpp:138-176`

Every glyph U+007F–U+009F is byte-identical (FreeType's `.notdef` box, 32
nonzero bytes) — 4,224 of 28,672 B (~15%) in a rescue binary. Semantically
inconsistent too: `glyph()` maps cp < 0x20 and cp > 0xFF to `'?'`, but DEL/C1
controls (reachable — `decodeUtf8` passes them through, e.g. `C2 85` =
U+0085 NEL) render as a hollow box, so unsupported input shows `?` or `□`
depending on range, and NEL shows as a box mid-text instead of breaking.
Neither `render` nor `wrap` (splits only on `' '`/`'\n'`) filters these, and
names reaching the dialog are unsanitized (`NanoCloseLabel.h:64-78`); U+00AD
soft hyphen is byte-identical to `-`, so it always shows a spurious hyphen
mid-word. The box is the safe failure mode (visible, not escape-like) — this
is semantics/size, not security. Fix: map `0x7F–0x9F` in `glyph()` (to `'?'`
or one shared `.notdef`), handle NEL/SHY in the shared decode/render path,
and drop the duplicated entries.

### `static const` table in a header: per-TU 28,672 B copy, no shape assertion, silent zero-fill
`nano/NanoBitmapFont.h:42`

Internal linkage means every TU including the header and calling inline
`glyph()` gets its own 28,672 B copy (verified symbol size `0x7000`; linker
ICF may fold, not guaranteed on all toolchains), and each TU's `glyph()`
returns a pointer into its own copy (no caller relies on pointer identity —
checked). Today: one production TU per binary, test binary carries two
copies (~57 KB rodata) — harmless, but nothing stops the next includer from
silently doubling the font. C++17 inline variables are already used elsewhere
(`NanoAppFiles.h:36`); `inline constexpr` is a drop-in. Also no
`static_assert` ties the initializer to the declared `[224][128]` shape: too
many initializers is a compile error, but a regeneration slip dropping
trailing glyphs/rows zero-fills silently into blank glyphs.

### Tests check ink presence in ASCII only; regeneration is manual and fails silently
`nano/test/unit/NanoCpuRaster_test.cpp:144-171`, `nano/NanoBitmapFont.h:21-28`,
`nano/tools/gen_bitmap_font.c:10-20`

`TheFallbackFontHasEveryPrintableLatin1Glyph` checks only U+0021–U+007E ink
> 0 plus blank space, despite the name; the only supplement assertion anywhere
is `é != e`. No test asserts ink/identity for U+00A1–U+00FF or `glyph()`
boundaries (`glyph(0)`, `glyph(0xFF)`, `glyph(0x100)`). Regeneration is a
manual step ("rewrite kGlyphs from its output", header `:28`; header also
says `tools/gen_bitmap_font.c`, actual path `nano/tools/…`), and the
generator emits a blank glyph with no diagnostic if `FT_Load_Char` fails,
has no `argc` check, and trusts `b->pitch`/`pixel_mode` (negative pitch or
non-gray mode reads out of bounds / misinterprets — host tool, so impact is a
silently wrong table). A regeneration that blanked, dropped, shifted, or
mirrored glyphs would pass CI and surface only as blank/wrong accented text
in the fallback menu precisely when FreeType has already failed. Fix: extend
the ink loop to U+00A1–U+00FF (all have ink, min 4 px; U+00A0 NBSP is the
sole blank), assert the `glyph()` boundaries, add a table checksum/golden
hash, script regeneration end-to-end, and fail the generator on
`FT_Load_Char` error.

### Wide glyphs clipped / zero side bearing; generator silently discards overflow
`nano/NanoBitmapFont.h:2304` (¥), `:2372` (©), `:2457` (®), `:2593` (¶),
`:2695/:2712/:2729` (¼½¾), `:2865` (Æ), `:2763-3000` (À–Í accents in row 0);
`nano/tools/gen_bitmap_font.c:17-20`

Edge-column coverage is strong (¼ left col 149 / right 86, © 101/52) — no
side bearing, so adjacent characters visually merge in fallback text. The
generator centres by advance and silently drops any pixel outside the 8×16
cell with no clipping report. Cosmetic legibility only, in an
already-degraded fallback. Fix: fit-to-cell scaling for wide glyphs or at
minimum report clipped glyphs at generation; edge-column test with allowlist.

### Adjacent caller: `decodeUtf8` accepts overlong forms/surrogates, aliasing invalid bytes to ASCII
`nano/NanoCpuRaster.cpp:113-136` vs `nano/NanoCpuRaster.h:99`

No overlong/surrogate/range validation; verified against base code:
`C0 AF` → `/`, `E0 81 A1` → `a`, `ED A0 80` → U+D800 (renders `?`). A name
with invalid UTF-8 can display as different ASCII text in the Close dialog
than a strict decoder (e.g. the overlay) would show. Display-only, name
already attacker-influenced. Distinct decoder from the same class reported
in the NanoMenuRender review. Fix: reject overlong/surrogate/>U+10FFFF as
U+FFFD, matching the documented "malformed bytes become U+FFFD".

## Checked and cleared

- **Data integrity (script-verified whole table):** exactly 224 glyphs,
  U+0020–U+00FF sequential, every glyph exactly 128 bytes, uniform 17-line
  stride, comments match code points; indexing aligns, no off-by-one. Only
  blanks are U+0020 and U+00A0 (NBSP, correct); U+00AD duplicates `-`; no
  other duplicates among printables; all U+00A1–U+00FF non-blank and pairwise
  distinct. Spot-rendered glyphs across all ranges (`# A M W @ Y \ ^ _ g j
  { | } ~ ¡¢£¤¥¦§¨©ª«¬®¯°±²³´µ¶·¸¹º»¼½¾¿À–Í Î Ð Þ ß ÷ ÿ`): correct shapes,
  orientation, baseline (row 12), descenders inside the cell, row 15 blank.
- **`glyph()` bounds (`:3854-3856`):** correct for every `uint32_t` input
  (ASan/UBSan harness over boundaries): out-of-range incl. 0, surrogates,
  `UINT32_MAX` → `'?'`; in-range index ∈ [0,223]; no overflow path. Caller
  reads exactly 128 bytes/glyph. Controls/NUL/bidi/CJK/emoji render `?`/box —
  no bidi/spoofing surface, at the cost of Latin-1-only fallback text
  (documented, intentional).
- **Memory/threading/GL:** immutable const data, static storage, no
  allocation, no GL, pure function — thread-safe, pointers never dangle.
- **Architecture/licensing:** shared platform-free header, correct binary
  placement, patch copy byte-identical, OFL/Apache split documented and in
  ATTRIBUTION.md. Comment at `:3853` ("anything else is '?'") is slightly
  loose re C1 boxes; behavior is safe.
- **Production `pxHeight`:** clamped to 512 by `Text`, ≤64 by layout; only
  direct `BitmapText` API use is unclamped (folded into the medium-low fix).

## Refactors (leverage order)

1. Bound `BitmapText` width/allocation (panel-clipped render subsumes most).
2. `inline constexpr` (or extern + generated `.cpp`) + `static_assert` shape.
3. Dedupe `.notdef` range; uniform unsupported/control rendering.
4. Scripted regeneration emitting the header directly (names, clipping
   warnings, fail on missing glyph) + checksum/ink tests over U+00A1–U+00FF.

## Gaps

No device run; host-compiled checks only (wrap/render allocation, decoder
aliasing, ASan/UBSan `glyph()` harness, table parsing). Dedupe by report
text. Generator not re-run (font/FreeType version not pinned in tree).
