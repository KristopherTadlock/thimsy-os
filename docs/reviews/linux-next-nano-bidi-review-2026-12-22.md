# Adversarial review: `nano/NanoBidi.cpp`

Queue base `373eaef6` (381 lines, review #462). At linux-next tip
`37b9da6ac` the file and `NanoBidi.h` differ by one comment line each
(drastic-nano wording dropped after the wrapper removal); code,
`NanoOskArabic.h` and `nano/test/unit/NanoBidi_test.cpp` are
unchanged, so every finding stands at tip. Review only; no fixes.

Evidence: full read of the file, `NanoBidi.h`, the generated
`NanoOskArabic.h` table (76 shape rows, sorted, join flags
consistent with the forms present), the 10-test unit suite, and the
callers (`NanoMenuRender.cpp` `textForDisplay` + `mBidiCache`,
`NanoOsk.cpp` preview branches, `NanoRescueText.cpp`,
`NanoButtonMapArt.cpp`, `NanoBootScreen.cpp`, and the
`nanoTextIsRtl` alignment/touch-zone users in `NanoMenuPS3Menu.cpp`,
`NanoMenuSearch.cpp`, `NanoMenuVideo.cpp`, `NanoBiosUi.cpp`).
Extracted at base (sha256-verified against `373eaef6`), compiled
with ASan/UBSan on this VM: the existing suite passes 10/10 (via a
minimal gtest shim; no gtest on the VM), and three probe harnesses
compared visual order against ICU 74's UAX #9 implementation as an
oracle. Shipped-string counts are from the base `ar.json`/`he.json`
(4,127 values each). Extracts cleaned up after landing.

Deduped against PR #160, cited not re-raised: menu-render (bidi
cache unbounded by bytes, its own UTF-8 decoder not validating
continuation/overlong/surrogates — finding 2 is this file's
separate decoders), OSK (raw invalid UTF-8/control/bidi input
entering the edit buffer, RTL caret/windowing, grapheme clusters),
prompt (invisible format characters surviving `cleanText`),
menu-strings and i18n-check (placeholder mirroring, table
uniformity), button-map-art (its private text engine around this
shared transform).

## Verdict

The architecture is the right shape: genuinely shared core
(`[core]`, rescue and `[test-unit]` in `nano/build/sources.txt`),
no NanoMenu or platform dependency, one small generated shaping
table, and the centre works — Hebrew reversal, embedded
Latin/digit runs, internal number separators (time, date, version,
URL and path probes all match ICU), ASCII bracket mirroring,
Arabic core-letter shaping with lam-alef and ZWNJ, combining marks
travelling with their base, and the real bidi controls
(U+202A–202E, U+2066–2069, U+061C, U+200E/F) stripped. The
weaknesses are at the classification edges the hand-rolled ranges
cannot see: weak number types, punctuation inside the RTL blocks,
malformed UTF-8, and letters outside the 76-row shaping table.
Nothing here is memory-unsafe; the failures are wrong visual
order, wrong alignment decisions, and identity text that displays
as something else.

## Medium

1. **Weak number types are not modelled, so `%`, currency and
   degree signs detach from their digits.** Classes are only
   L/R/NUM/NEU/MARK (`:113`), numbers fold into LTR runs
   (`:344`), and a neutral beside a number takes the paragraph
   direction (`:330-343`). There is no ET class, so a terminator
   adjacent to European digits is treated as paragraph neutral
   instead of joining the number (UAX #9 W5). Probe-verified
   against ICU, visual order left-to-right: Hebrew + `100%` gives
   `%100 …` (ICU `100% …`), `$123` gives `123$`, `€10`/`10€` and
   `£10` flip likewise, `25°` gives `°25`. This is shipped text,
   not theory: `ar.json` and `he.json` each carry 14 values with a
   literal digit-`%` (e.g. the `100%` white-balance sentences)
   and 7 with `%%` format escapes, before code-side `%d%%`
   values. The same fold makes numbers count as LTR context for
   neutral resolution where UAX #9 N1 counts them as R, so a
   number following an RTL word in a Latin-first string lands on
   the wrong side of it: `abc <hebrew> 123` displays
   `abc <hebrew> 123` (ICU `abc 123 <hebrew>`), and the shipped
   shape `1.5 GB <hebrew> 2 GB` keeps the second number after
   the Hebrew word instead of before it. 275 Arabic and 338
   Hebrew values are first-strong Latin (many placeholder- or
   button-hint-led), so this ordering is reachable in the UI,
   not only in filenames.

2. **Three UTF-8 decoders, none validating, and they disagree.**
   `utf8DecodeAt` (`:53-73`) checks continuation shape but accepts
   overlong forms, surrogates, codepoints past U+10FFFF and
   `F5`–`F7` leads; when the string also contains RTL or
   zero-width text the result is re-encoded canonically, so
   overlong NUL (`C0 80`) becomes a real NUL byte at the head of
   the visual string and overlong ESC (`C0 9B`) a real ESC —
   probe-verified. Every `textForDisplay` caller then truncates
   at that NUL via `c_str()`, so one malformed name can blank a
   label; an embedded literal NUL in a `std::string` input does
   the same (it classifies as strong L, `:314-319`). Overlong
   alef (`E0 97 90`) displays as a genuine alef: malformed
   identity text (filename, SSID, game title, OSK paste — the
   OSK review's raw-input finding) renders as a different,
   well-formed name. Meanwhile `nanoTextIsRtl`/`nanoTextHasRtl`
   (`:244-276`) carry their own inline decoders that do not
   check continuation bytes at all: `D8 41` fabricates U+0601
   and reports RTL, while `nanoBidiVisual` treats the same bytes
   as U+FFFD + `A` and returns them unchanged — so alignment,
   caret and touch-zone decisions can be RTL for a string that
   renders LTR. The malformed-input test (`NanoBidi_test.cpp:
   58-65`) asserts only no-crash, and the no-control-byte
   assertion (`:69-74`) covers a stray lead byte, not the
   overlong forms that actually produce controls.

3. **Block ranges make punctuation strong RTL and emoji/other
   RTL scripts strong LTR.** `bidiIsRtlLetter` (`:144-149`) is
   whole blocks, so Arabic comma/question/semicolon (U+060C,
   U+061F, U+061B — 212/54/37 occurrences in `ar.json`), Hebrew
   geresh (U+05F3, 28 in `he.json`), U+066A and U+0600 are
   first-strong RTL. Probe: `،abc` displays `abc،` where ICU
   keeps the comma neutral and the paragraph LTR; `؟abc` and
   `׳abc` render LTR but `nanoTextIsRtl` returns true, so the
   PS3Menu/OSK right-alignment and the search/video touch-zone
   mirroring disagree with the paragraph the renderer laid out.
   In the other direction, anything unlisted is strong L
   (`:161-171` neutrals stop at U+2BFF), so an emoji prefix
   makes the whole string LTR-paragraph and not-RTL
   (`😀 <hebrew>` probe; ICU: RTL paragraph, emoji last), and
   Syriac, Thaana and NKo — real RTL scripts a filename can
   carry — are neither reversed nor reported RTL, displaying
   backwards. The header scopes the file to Arabic/Hebrew, but
   the punctuation and emoji shapes are inside that scope.

## Low

4. **Arabic shaping stops at the 76-row table, and unshaped
   letters break their neighbours' joins.** Tatweel (U+0640) has
   no row and is not join-transparent, so beh+tatweel+beh shapes
   both behs isolated (probe); 60 Arabic values use lam+tatweel
   before a Latin word (`لـ TheGamesDB` shape), where the lam
   takes its isolated form instead of initial. The RTL ranges
   claim U+0750–077F and U+08A0–08D2, but the table has no rows
   there (nor U+066E, U+06FA, …), and `arNeighbourJoins`
   (`:193-204`) returns false for a table-less neighbour, so
   beh+U+08A0+beh also shapes both behs isolated around an
   unshaped middle letter. Lam-alef ligates only when directly
   adjacent (`:216-227`): a harakat or ZWJ between lam and alef
   keeps separate (connecting) forms instead of the ligature.
   Core Arabic/Hebrew UI text is unaffected; extended-script
   names and decorative tatweel are.

5. **Zero-width stripping is both over- and under-inclusive, and
   caller-gated.** ZWJ and variation selectors are stripped
   even with no RTL present (`:118-126`, `:296-308`), so emoji
   ZWJ sequences and `❤️` lose their joiner/selector in every
   menu label (the renderer has no GSUB to compose them anyway,
   but the codepoints are gone before any face is consulted).
   Tag characters (U+E0041, U+E0062 probe) and deprecated
   formats (U+206A) are not stripped and classify as strong L,
   so invisible identity characters survive into the visual
   stream as `?` boxes or nothing, in LTR-run order.
   `NanoRescueText` only calls the transform when
   `nanoTextHasRtl` is true, so an LTR rescue label keeps its
   bidi overrides/ZWJ that the menu would strip — glyph-only
   there since no downstream engine reorders, but the shared
   core's contract differs by caller.

6. **No base-direction parameter and one paragraph per call.**
   Paragraph direction is always first-strong (`:323-328`); the
   API cannot express "Arabic UI, this label starts with a
   brand/number/button hint", and no caller can pass its known
   locale. That is the documented UBA-lite choice, and forcing
   RTL would break the genuinely LTR-first hint lines, but the
   seam means per-string direction is inexpressible where the
   higher level knows it. A newline inside one call is a
   neutral in the single paragraph: probe `alef bet \n abc
   alef bet` reorders the second line's Hebrew before `abc`
   and moves the newline, so any caller handing over
   multi-line text unsplit gets cross-line garbling.

7. **Bracket mirroring covers ASCII and angle quotes only**
   (`:174-184`). Fullwidth `（）` and `⟨⟩` inside an RTL run
   are reversed into position but keep their glyphs, displaying
   `）…（` / `⟩…⟨` (probe; ICU order plus the mirroring
   property gives the correct pair). Test coverage is the
   matching gap: the 10 tests pin none of findings 1–7 — no
   percent/currency, punctuation-first, emoji-first, tatweel,
   overlong, embedded-NUL, fabricated-RTL or fullwidth-bracket
   case — so each can regress or persist green.

## Cleared

Hebrew run reversal and cluster-wise mark handling (Hebrew
points, harakat, superscript alef stay with their base);
embedded Latin/digit runs with internal separators (colon time,
slash date, comma grouping, version, URL, path all match ICU);
sign/decimal-point placement (`-123`, `.5`, `5.` match ICU —
only ET terminators flip); ASCII/«» bracket mirroring inside
RTL runs; core Arabic shaping incl. lam-alef, ZWNJ blocking,
ZWJ-requested joining forms and marks transparent to join
context; bidi controls and direction marks stripped; stray
lead byte not eating the next character; truncated sequences
at string end in all three entry points (no over-read past the
NUL); null input to `nanoTextIsRtl`/`nanoTextHasRtl`; the
shaping table sorted with join flags matching its forms; no
platform or NanoMenu dependency, no globals, no recursion,
linear scans (neighbour-join walks stop at the first
non-transparent codepoint).

## Gaps

Base extract on this VM with ICU 74 as the UAX #9 oracle; no
device, font or FreeType run, so whether the bundled faces
carry the presentation forms, tatweel and fullwidth brackets
this transform emits was not checked. ICU visual order was
compared at codepoint level; Arabic shaping correctness beyond
the probe shapes (and HarfBuzz equivalence) was not verified.
Shipped-string counts are value-level, not per-screen: which
of the Latin-first or percent values actually reach a drawn
label, and in what substituted form, was not traced. Tip delta
is comment-only and was read, not re-probed.
