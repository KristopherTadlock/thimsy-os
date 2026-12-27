# Adversarial review: `nano/NanoOskLayoutsExtra.h`

Queue base `373eaef6` (401 lines). Byte-identical at linux-next tip
`128b5ee5c`, as are the sole consumer `nano/NanoOsk.cpp`,
`nano/NanoOskTypes.h`, and `nano/NanoUtf8Case.cpp`; every finding
stands at tip. Review only; no fixes.

Dedupe: already filed and not re-raised — the Thai row-1 geometry
overflow (`fx=-0.046729` to `1.046729`, the only out-of-box row in
either layout header), the absent `tools/osk/gen_osk_extra.py`
generator/source and missing license notice, literal unchecked
`keyCount`/`rowCount`s, and the absence of any OSK layout test
(`NanoOskLayouts.h` review, findings 1/2/6/11); Korean shifted jamo
committed but not shown on the cap, and codepoint-not-grapheme
backspace/caret (`NanoOsk.cpp` review, finding 12).

Method: parsed all 30 key arrays / 274 keys as text and checked
counts, geometry, edge flags, code/label agreement, duplicates, and
alphabet coverage per keyboard; read the consumer paths that select
and commit these keyboards (`oskSetLanguage`, `oskActivateKey`,
`drawKeyCap`, navigation); standalone compile probe including the
header against `NanoOskTypes.h` (`-Wall -Wextra -Werror`, exit 0:
6 keyboards, 274 keys, 0 popup-bearing, 58 case-foldable).

## Architecture verdict

The table data is internally clean — counts, labels, geometry, and
glyph pairing are consistent throughout (numbers under Cleared),
and the header is platform-free, confined to the one TU that
includes it. The real problem is coverage: these six keyboards have
no second layer at all (every `popupIndex` is -1, and shift is dead
on three of them), so characters the base grid omits are simply
untypable. For Thai that omission is most of the script; for Greek
and Arabic it is the accented/hamza forms ordinary words require.
Russian, Greek base letters, Hebrew, and Korean base jamo are
complete.

## Medium

### 1. Thai keyboard can type only 33 Thai characters; most of the script is unreachable

`kKb_thai` (`:245-329`) carries 33 Thai codepoints. Missing include
common consonants ข ค จ ช ต ถ ธ ภ ศ ษ ฮ (and the rarer ฃ ฅ ฆ ฉ ซ ฌ
ญ ฎ ฏ ฐ ฑ ฒ ณ ฤ ฦ ฬ), vowels/marks โ ึ ุ ู ็ ๊ ๋ ์ ํ, and Thai
digits ๐-๙. There is no way to reach them: all 274 keys in this
header have `popupIndex=-1` (no long-press layer, unlike the Latin
keyboards' accent popups), every Thai key is `caseFoldable=false`,
and the consumer's only shift transform for non-foldable keys is
`koreanShiftJamo` (`NanoOsk.cpp:796-798`), so the Shift key on the
Thai (and Hebrew, and Arabic) keyboard toggles state, recolours,
and is consumed one-shot by the next keypress while changing
nothing. A Kedmanee layout puts exactly these characters on the
shift layer; here the layer does not exist. Ordinary words are
untypable: ข้าว (no ข), ชาติ (no ช), โทรศัพท์ (no โ, ศ, or ์).
Search/field entry in Thai is effectively limited to words spelled
from the 33 present characters. Fix: emit the shift layer (or
popups) from the generator for Thai at minimum, and make the
consumer apply it; a dead Shift key should not ship.

## Medium-low

### 2. Greek tonos/dialytika and Arabic hamza forms are unreachable

`kKb_greek` (`:137-199`) has the 24 base letters plus final sigma
ς, all `caseFoldable=true`, but no ά έ ή ί ό ύ ώ, ϊ ϋ, or ΐ ΰ, and
again no popup or shift path to them — shift only uppercases.
Tonos is obligatory in ordinary Greek: καλημέρα (έ) and ευχαριστώ
(ώ) cannot be typed. The consumer even carries tonos handling
(`toUpperCp` exceptions, `NanoOsk.cpp:136-147`) that this keyboard
can never feed. Same shape in `kKb_arabic` (`:331-395`): 32 letters
present, but آ أ إ ئ are absent with no layer to reach them, so
أنا, إلى, رأس, and إسلام are untypable as correctly spelled.
Hebrew by contrast is complete at base layer (22 letters + 5 final
forms), as are Russian (all 33, including ё and ъ) and Korean (26
dubeolsik jamo, tense/compound forms via shift + composition).
Fix: long-press popups on the Greek vowels and Arabic ا/ي (the
mechanism already exists for Latin), or a shift layer.

## Low

### 3. Inset rows carry edge flags that exit/dead-end mid-panel

`edgeLeft`/`edgeRight` are set on the first/last key of every row
regardless of inset: e.g. Greek row 3 spans `fx` 0.187-0.813
(`:176-184`), Hebrew letter rows 0.093-0.907, Korean rows 1-3 and
Arabic row 3 likewise. The consumer trusts the flags absolutely:
Left on an inset first key does nothing, Right on an inset last
key (e.g. Greek μ, a full column from the panel edge) jumps focus
to the Action button (`NanoOsk.cpp:1036-1039`) instead of moving
within the grid. In the Latin tables edge flags coincide with the
panel edge, so this behaviour is new here. Either the flags should
mean panel edge only, or navigation should fall through to the
nearest key when the flagged key is inset.

### 4. Thai combining-mark key caps are bare combining codepoints

Five Thai labels are combining marks with no base character:
ั (U+0E31), ี (U+0E35), ื (U+0E37), ่ (U+0E48), ้ (U+0E49)
(`:283-312`). `drawKeyCap` draws the label as-is
(`NanoOsk.cpp:1506-1510`); whether the bitmap font renders a lone
combining mark visibly (dotted circle, zero advance, or clipped)
is unverified here — if it renders at zero width the caps look
blank or mis-centred, since centring uses `measureText` on the
same string. Prefixing a dotted circle (U+25CC) in the label only
(code unchanged) is the usual fix; needs a device/font check first.

### 5. Locale punctuation and digits missing; SYM page is always US

All six keyboards pair with `OSK_KB_SYM_US`
(`NanoOsk.cpp:418-477`), so locale marks have no home: Arabic
، ؛ ؟ and Arabic-Indic digits ٠-٩, Hebrew ׳ ״ ־, Greek · and « »
(and `;` serving as the Greek question mark), Russian « » and №,
Korean punctuation beyond `,`/`.` on the base grid. ASCII
substitutes exist on the SYM page, so this is correctness/polish,
not untypability of words — unlike findings 1-2.

## Duplication (generated-file cost)

The digit row (r0) and bottom row (r4) are byte-identical across
all six keyboards: 80 of 274 key entries are exact redundant
copies. Harmless beyond size in one TU; a deduping generator would
also make a future per-locale digit row (e.g. Arabic-Indic) an
explicit choice rather than a silent divergence.

## Checked and cleared

- **Counts:** all 30 row `keyCount` literals match actual cells;
  all 6 `rowCount=5` match. No unreferenced arrays; each `kKb_*`
  is selected exactly once in `oskSetLanguage`
  (`NanoOsk.cpp:418-477`) and reachable from the language cycle.
- **Code/label/glyph:** all 238 `GLYPH_NONE` labels decode
  (including `\x` escapes) to exactly the single codepoint `code`;
  no invalid UTF-8, empty labels, code 0, surrogates, or
  out-of-range codes. Negative codes only -1..-5, each ×6, glyph
  pairing exact (DELETE/SHIFT_OFF/SPACE/LEFT/RIGHT/SYMBOLS ×6; no
  SHIFT_ON/LOCK/ALPHABET/ACCENT_CLOSE). Labels on glyph keys match
  their glyphs (`?!#`, `Shift`, `Space`, `Left`, `Right`, `Delete`).
- **Duplicates:** no duplicate codes within any keyboard
  (44/49/41/43/49/48 distinct of 44/49/41/43/49/48 keys).
- **caseFoldable:** true only on Russian (33) and Greek (25)
  letters; `nanoToUpperCp` uppercases all of them correctly,
  including ё→Ё (U+0451→U+0401) and ς→Σ. No non-letter is
  foldable; no foldable key fails to uppercase.
- **Geometry:** pitch 0.093458, `fw` 0.065421 except space
  0.626168 ×6; no overlaps in any row; rows fy
  0/0.209302/0.418605/0.627907/0.837209, fh 0.162791, last row ends
  at 1.0; `edgeTop` only row 0, `edgeBottom` only row 4, all six
  keyboards. Only out-of-box row is the already-filed Thai r1.
  Inset rows preserve physical-keyboard positions (e.g. Greek ς
  sits where `;` would be, ζ under the shift column).
- **Alphabets:** Russian 33/33, Greek 24 + ς, Hebrew 22 + 5 final
  forms, Korean 26 dubeolsik jamo (shift tense ㅃㅉㄸㄲㅆ and ㅒㅖ via
  `koreanShiftJamo`; compound finals are the IME's job). Arabic
  and Hebrew array order matches the physical left-to-right key
  order; `mOsk.dir` RTL affects preview alignment only, and no
  mirroring is needed or applied to the grid.
- **Single TU:** only `NanoOsk.cpp:45` includes this header;
  tables are `static const`, so a second includer would silently
  duplicate them rather than fail to link (same latent pattern as
  the sibling header, already noted there).

## Gaps

No device run: Thai combining-mark cap rendering (finding 4),
font coverage for all six scripts, and Arabic shaping of typed
text were assessed from source, not observed. Layout correctness
beyond alphabet coverage (key positions vs. each locale's standard
physical layout) was spot-checked, not verified against a
reference layout per locale. The generator is absent (already
filed), so whether the missing Thai/Greek/Arabic layers were
dropped by the generator or never in its source data cannot be
determined from the repo. Compile verification was a standalone
probe of the header, not a full Nano build.
