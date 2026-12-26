# Adversarial review: `nano/NanoMenuStrings.cpp` (668 lines)

Queue base `373eaef6`. At linux-next tip `fe5b0e7a` the file changed only in
`nanoInitLocaleFromSystem`, which now delegates parsing to the shared
`NanoLocaleCode.h` (subtags lower-cased, `_` accepted, Chinese split by script
subtag). That fixes the base parser's case/underscore/`zh-Hant-TW` misses, so
they are not filed. Everything below stands at tip. Review only.

## Verdict

The fallback design is sensible — a compiled-in table for 15 of 22 locales,
`EN_ONLY` rows and the 7 column-less locales (el/he/th/da/fi/sv/nb) falling
through `tr()` to the JSON `trDyn` tables, which do carry those keys
(spot-checked). The problems are that there are now **two sources of truth
with different override rules**, and the small API around the table
(`nanoGetLocaleInfo`, `nanoSetLocale`, `nanoApplyLocaleToSystem`) is less
careful than `tr()` itself.

## Findings

### Medium

1. **Hardcoded columns shadow the JSON tables and the `/data` override.**
   `tr()` consults `trDyn` only when the compiled cell is null/empty. So for
   the ~38 fully-translated rows, a corrected translation shipped in
   `ps3xmb/i18n/<code>.json` — or dropped into `/data/system/nano_i18n/` as
   an OTA/user override, the mechanism `NanoI18n.h` advertises — silently
   has no effect, while for `EN_ONLY` rows it does. `i18n_check.py` only
   treats `EN_ONLY(...)` literals in this file as keys; the 15 hardcoded
   columns are checked against nothing, so the two tables can drift apart
   (and duplicate rows inside the table — Settings, Recently Played — can
   drift from each other) with every check green.

2. **`nanoApplyLocaleToSystem` is a shell-out in `[core]` that reports
   success unconditionally.** It builds `setprop persist.sys.locale <code>-<region>`
   and calls `system()`, ignoring the result and logging "applied" either
   way. On Linux (this file is `[core]` in `sources.txt`, property/log via
   compat shims) there is no `setprop` in the image's contract, so the call
   fails silently and persistence depends on some other path remembering —
   the function gives its callers (PS3 menu, setup wizard) no way to know.
   It also **rewrites the user's region to the table's default** on every
   apply: en-GB → en-US, es-MX → es-ES, pt-PT → pt-BR, because
   `kLocaleInfo` carries one region per language and apply writes
   `code-regionCode` rather than preserving the region that init parsed.

3. **`nanoGetLocaleInfo` has no bounds check**, unlike `tr()` and
   `nanoSetLocale` in the same file. Callers cast picker state
   (`(NanoLocale)i`, `mLangSelected`) and index directly; an out-of-range
   value is an OOB read of `kLocaleInfo` returning a reference callers then
   dereference for `.code`/`.nativeName`. The guard exists one function
   away; this one just doesn't have it.

### Medium-low

4. **`nanoSetLocale` with an invalid value silently keeps the old locale
   but still reloads it** (`i18nLoad` runs outside the guard). The language
   picker's live preview calls this every frame while scrolling; a bad
   index previews the previous language while the UI believes it changed,
   with no signal. Same shape: `sCurrentLocale` is a plain global read by
   `tr()`/`nanoGetLocale()` with no synchronisation, while `NanoI18n`
   carefully makes its half atomic for worker threads — a locale change
   racing a worker-thread `tr()` is a data race on the enum even though
   the string pointers themselves stay valid.

5. **Positional table, no shape checks.** Rows are bare positional
   initialisers: 15 entries for a 22-wide array, 80 rows for `STR_COUNT`.
   Inserting a locale mid-enum (or a StringId mid-enum) shifts every
   following column/row with no compile error — the array type only
   catches *too many* entries, and a missing row zero-fills to English
   fallback, i.e. silently untranslated rather than broken. Nothing
   static-asserts row/column counts against the enums, and the
   `EN_ONLY` macro is defined mid-table, so the file's own convention
   isn't visible at the top where a contributor starts.

6. **`LocaleInfo.code` cannot distinguish the Chinese variants** (`"zh"`
   for both), and the disambiguating `i18nResCode()` is file-local.
   Consumers that need a language identity from `nanoGetLocaleInfo()`
   (BIOS region, OSK language) get code+region and must re-derive the
   variant themselves; the one place that knows (`zh-cn`/`zh-tw`) isn't
   exported.

### Low

7. `tr()` treats an empty-string translation as missing and falls to
   `trDyn`, so a deliberately blank translation is inexpressible; and
   `STR_SETUP_INSTALL_AUTO` (`"Continuing in %d s"`) is `EN_ONLY`, meaning
   its format safety rests entirely on `i18nFormatSafe` in the JSON path —
   fine today, but the compiled table has no equivalent check for the
   rows it does carry.

## Cleared

- `tr()` bounds-checks the id and never returns null.
- Base init parser's iw/no legacy spellings were handled; tip's shared
  `NanoLocaleCode.h` additionally fixes case, `_` separators and
  script-subtag Chinese — verified by reading the tip diff.
- JSON fallback tables exist for all 7 column-less locales and carry the
  `EN_ONLY` keys (spot-checked el/es/da/th/he/fi/sv/nb).

## Gaps

Static review of the file, header, `NanoI18n.{h,cpp}`, `i18n_check.py`
key extraction, `sources.txt` placement and callers at base, plus the tip
diff. No device run; whether Linux persistence actually breaks (finding 2)
depends on the Settings seam re-persisting, read only at the call sites.
Translation quality itself not assessed.
