# Adversarial review: `nano/test/i18n_check.py` (642 lines)

Queue base `373eaef6`; byte-identical at linux-next tip `14b93135`
(checked after the tip moved from `fe5b0e7a` during this pass), so all
findings stand at tip. Review only — no fixes.

Run from a base extract (top-level `nano/*.{cpp,h,inc}` + the 21
`ps3xmb/i18n/*.json`): 13 tests, **1 failure** —
`test_source_keys_translated` finds 4 keys missing in every language
(`"Flycast's defaults for this pad"`, `"This game may use its own mapping"`
from `uiStrings()` in NanoButtonMap.cpp:1809, `"Player %d"` and
`"This controller"` in NanoMenuPS3Menu.cpp:2385/2406). The other 12 pass;
the tables are otherwise remarkably uniform (4,127 keys in each of 21
files, 86,667 entries).

Deduped against earlier PR #160 findings: hardcoded NanoMenuStrings
columns checked against nothing, `uiStrings()` listed→translated only
(produced→listed unverified), and settings-tree labels reaching `trDyn`
invisibly are already filed; not repeated below except where this file's
own mechanism is the cause.

## Verdict

The checks themselves are unusually thorough — duplicate keys (NanoI18n
keeps the first), cross-language union, placeholder mirroring of
`NanoI18n.cpp conversions()`/`i18nFormatSafe` including the space-flag
second pass and numbered-reorder, fnText/comboName/comboText placeholder
shapes, literal "Start + Select", brand name outside log calls, and the
card-text whole-sentence rules. The weakness is **where and whether it
runs, and what its extraction silently cannot see**: the full suite is
red at base and nothing in CI runs it whole, several failure modes exit
0 having checked nothing, and the source scan covers a minority of the
keys it purports to hold.

## Findings

### Medium-high

1. **The full checker is failing at base, and CI never runs it whole.**
   The 4 missing keys above fail `test_source_keys_translated` on the
   base tree. The only CI wiring, `tests/unit/test_sd_notice_i18n.py`,
   deliberately runs a 4-test card subset and excludes
   `test_source_keys_translated` (comment: the AOSP base may carry those
   keys); the full 13 run only as the Soong host test
   `gammaos_nano_i18n_check` (`nano/Android.bp:1041`), which CI does not
   build. So new untranslated `trDyn`/`uiStrings` strings — exactly what
   happened with "Player %d"/"This controller" — ship English in all 21
   languages with every CI check green, and the one check that would
   catch them is already red where it does run, training whoever sees it
   to ignore it.

2. **"Not found" exits 0 having checked nothing.** If `ps3xmb/i18n`
   isn't located, `setUpClass` raises `SkipTest`, unittest reports
   `OK (skipped=1)`, `wasSuccessful()` is true, and `main()` exits 0
   (probe-verified: script alone in an empty directory → 0 tests, exit
   0). Same shape one level down: if the Nano sources aren't reachable,
   the seven source-dependent tests each skip and the run still exits 0.
   A packaging/layout change that moves the tables or sources turns the
   gate into a no-op that reports success — the failure mode is
   indistinguishable from a pass in CI logs unless someone reads the
   skip count. There is also no floor on tests run or keys found
   anywhere in the file.

3. **Extraction sees a minority of the keys.** `source_keys()` +
   `card_literals()` find 1,418 keys; the tables carry 4,127. The other
   2,713 are held only to cross-language consistency (present and
   non-empty everywhere, placeholders matching) — nothing checks they
   are still used, still spelled as the code spells them, or that the
   code path that shows them still exists. A renamed label orphans its
   21 translations and the new spelling ships English, green (the
   settings-tree instance is filed; the general shape is this file's:
   no unused/orphan direction at all). Relatedly, `source_files()` reads
   only top-level `nano/*.{cpp,h,inc}` — 1,164 source files in
   subdirectories are never scanned for keys, card texts, or the brand
   name, so a `trDyn` added under `platform/` or `shade/` is invisible
   by construction.

### Medium

4. **Regex-shaped extraction with silent misses, no count floors.**
   `BIOS_ROW` matches 65 of the catalogue's 66 rows at base: the
   `neogeo` row wraps across lines and the pattern requires the whole
   row on one line, so its qualifier/note are unchecked (they happen to
   be translated today). Any reformat — line wrap, a new field, a
   non-`SEC_` section, an id with a hyphen — silently drops rows, and
   nothing asserts how many rows/keys/literals were found, so the check
   can shrink to nothing green. Same shape: `uiStrings()` extraction
   takes literals only up to the first `return` in the function body,
   and `fn_text_keys` treats every `%s` literal in
   `NanoMenuPS3Data.h` as an fnText key whether or not it is one.

5. **The C-literal decoder is not C.** `decode_c_literal` handles
   `\uXXXX` but not `\UXXXXXXXX` (probe: `caf\U000000e9` decodes to the
   literal bytes `cafU000000e9`), unknown escapes drop the backslash
   (`\q` → `q`, where C keeps implementation-defined behaviour and the
   compiler warns), and `\x` is greedy exactly as C is — so `"\x41B"` is
   one byte 0x1B, correctly, but a key written that way will never match
   its JSON spelling and the failure reads as "missing translation"
   rather than "undecodable literal". Raw strings `R"(...)"` and
   prefixed literals (`u8"..."`) are not recognised as literals at all:
   `strip_comments` treats the `//` inside `R"(http://x)"` as a comment
   start (probe-verified), which can eat the rest of the line's keys,
   and a raw-string key is extracted as whatever `LIT` happens to match
   inside it. Digit separators (`1'000'000`) survive only because `CHR`
   happens to match `'000'` as a char literal.

6. **Language identity is a count, not a set.** `test_files_present`
   asserts exactly 21 `.json` files, not which 21: renaming `de.json`
   to `xx.json` passes, with German silently gone and a language Nano
   never loads checked instead. A file named `DE.json` or `de.JSON` is
   ignored entirely (not counted, not parsed), and a stray extra
   `.json` in the folder fails the count with a message that lists
   languages but the real fault may be the stray. Nothing ties the set
   to the locale codes Nano actually loads (`NanoMenuStrings` /
   `i18nLoad`), which is the list that matters.

7. **Card-text filters exclude real card sentences.** `card_literals`
   drops any text under three words ("SD card" as a label), starting
   lower-case, or containing `;`, `{`, `/proc`, `/sys`, or `/data`
   anywhere — so "Insert the SD card; then try again" (semicolon) and
   "the card is not inserted yet" (lower-case start, e.g. a sentence
   fragment after a colon) are never held to a translation. The filters
   exist to exclude log/path text, but they operate on the sentence
   content, so ordinary punctuation in a user-facing notice opts it out
   of the check that exists precisely for those notices.

8. **Brand check is case- and concatenation-sensitive in the wrong
   places.** `BRAND = 'Anbernic'` is matched case-sensitively, so
   "anbernic" or "ANBERNIC" in UI text or a translation passes;
   `brand_literals` examines each literal separately, so
   `"Anber" "nic button"` — which `literal_groups` elsewhere joins
   correctly — is missed; and subdirectory sources aren't scanned at
   all (finding 3). The two `BRAND_ALLOWED` exceptions are exact
   (file, literal) pairs, so moving the device-table literal to another
   file fails the check while renaming the brand's case passes it.

### Medium-low

9. **Location fallbacks can check the wrong tree silently.**
   `find_i18n_dir`/`find_source_dir` fall through from a wrong
   `nano_arg` to candidate dirs derived from `sys.argv[0]`, `__file__`,
   `$ANDROID_BUILD_TOP`, and finally the cwd — a mistyped argument in a
   tree that happens to contain another `ps3xmb/i18n` checks that one
   and passes. Conversely `$NANO_I18N_DIR` is trusted unconditionally:
   pointing it at a nonexistent directory crashes with a raw
   `FileNotFoundError` traceback (probe-verified) rather than the skip
   path, and pointing it at a stale copy checks the stale copy.
   `main()` also ignores unknown flags and extra positional arguments,
   so `--verbse` or a second path is silently accepted.

10. **Stale-source cache and quadratic scans.** `_STRIPPED` caches file
    contents by path for the life of the process with no mtime check —
    the sd-notice wrapper already works around this by giving each
    synthetic tree its own directory. Line numbers are computed as
    `src.count('\n', 0, m.start())` per match and `brand_literals`
    tests every literal against every log-call span, so the run is
    quadratic in file size (7.2 s on the base extract); harmless today,
    but it is why the check is expensive enough that wrappers subset it.

11. **Placeholder strictness is exact-string, in both directions.**
    `format_safe` faithfully mirrors `i18nFormatSafe`, so this is
    consistency, not drift — but the consequence is that a translation
    changing only field width/alignment (`%5d` → `%-5d`, `%s` → `%.3s`)
    is rejected and the string stays English, while `%n` and `%*d` are
    accepted conversions if the key contains them. The one self-test
    (`test_numbered_placeholders_may_change_order`) covers five cases;
    the space-flag pass, `%%`, and width/star shapes that the mirror
    exists for are untested here, so a future edit to either copy of
    `conversions()` can drift from the other green.

## Cleared

- Duplicate-key detection via `object_pairs_hook` (first-wins semantics
  of NanoI18n correctly identified as the hazard).
- Cross-language union treats empty string as missing, matching
  `buildMap` dropping empty values.
- `conversions()`/`format_safe()` mirror the C++ including the
  space-flag second pass and numbered-reorder sorted comparison.
- fnText/comboName/comboText placeholder shapes and the literal
  "Start + Select" ban.
- `without_other_strings` keeping ternary arms while dropping compared
  literals and nested-call arguments.
- Tables at base: 21 files × 4,127 keys, no duplicates, no non-string
  values, no placeholder mismatches, no brand name, card texts all
  translated.

## Gaps

Static review plus probes on a base extract (top-level sources + tables
only, which is also all the checker reads). Soong host-test execution
not observed; whether `gammaos_nano_i18n_check` is run in any AOSP
build gate is from `Android.bp` wiring only. Translation quality not
assessed. Tip assessed by byte-identity of the file, not by re-running
against tip sources/tables.
