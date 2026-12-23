# Adversarial review: `tests/unit/test_text_fit.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (816 lines, 24 tests). Current
linux-next tip `b7f38abd` and PR #164 head `af0ddc04` carry the identical
blob (`dfd5ac28`), so every finding below stands at tip and survives
#164 unchanged.

Evidence: full read of the file; the production paths it models
(`NanoMenuRender.cpp` `openFontFaces`/`measureText`/`ensureGlyph`,
`NanoGlyphPack.h`, `NanoDeviceKeys.cpp` `functionPrompt`,
`NanoHotkeyCombo.h`, `NanoMenuMonitorMode.cpp` mode labelling,
`NanoMenuPS3Menu.cpp` description assignment); `tests/util.py`,
`tests/run.sh`, and `.github/workflows/host-tests.yml` for how the suite
is actually run. Local run at base without an AOSP tree:
`python3 -m unittest tests.unit.test_text_fit` → 24 tests, **OK
(skipped=13)**.

## Verdict

The string/translation half is genuinely strong: exact English keys,
old-string absence, conversion-specifier accounting, and 21-language
checks for most keys, plus descriptions wrapped by Nano's own
`NanoTextWrap.cpp` rather than a reimplementation. The fit half is
where the false confidence lives. In the environment CI actually
provides, every width assertion skips; when the fonts are present, the
widths come from a hand-written font parser, a truncated copy of the
face chain, unhinted rounded advances, and hand-copied geometry — none
of it pinned to the renderer it claims to measure "as measureText
does" (`:14-18`). Several displayed strings are asserted as translated
but never fit-tested, and several fit cases silently shrink when a
translation is missing instead of failing.

## Medium-high

### 1. In CI, the fit tests do not run at all — and the geometry test skips with them

Every width/fit assertion needs six font files under `$AOSP`
(`:39-44`, `:367-373`, `:504-505`, `:544-545`, `:559-560`, `:621-622`,
`:672-673`, `:728-729`, `:800-801`). `tests/util.py:25` defaults
`AOSP` to `~/gammaos-src`; `.github/workflows/host-tests.yml` runs
`tests/run.sh quick` (which discovers this file) but never sets `AOSP`
or provides the fonts — it composes the Nano base into
`work/nano-composed` for other suites and does not point this one at
it. So the green CI run exercises only the source-literal and most
translation tests. Locally the same shape: 13 of 24 tests skip,
including `Fit.test_geometry_matches_the_measured_screens`, which
needs no fonts at all but is behind `Fit.setUp`'s chain check
(`:370-373`) — the one test that pins the geometry model to measured
numbers is disabled by the absence of an unrelated input.

`DockNotice.test_nano_shows_them_translated` is worse: it asserts the
dock lines first, then reaches the hint, where `hint_translations()`
calls `skipTest` if the AOSP i18n files are absent (`:707-719`). A
skip discards the whole test as a pass signal, so even the assertions
that did run contribute nothing in CI.

There is also no test-count floor anywhere in the file: deleting a
test method or a whole class leaves the suite green, which combined
with the skip behaviour means "text fit is tested" can decay to
nothing without any signal.

### 2. The measured font chain is not Nano's, and its identity is unpinned

`FONTS` (`:39-44`) is six faces. `openFontFaces`
(`NanoMenuRender.cpp:4692-4795`) loads, in order: an optional theme
font from `persist.gammaos.nano.font`, Rodin, Roboto, **DroidSans**,
Noto CJK, Arabic, Thai, Hebrew, **color emoji**, **FontAwesome**, the
NDS face, and **Akrobat**. The test omits DroidSans — which sits
*before* the CJK/Arabic/Thai/Hebrew faces and therefore wins any
codepoint it covers — plus emoji, FontAwesome, NDS, and Akrobat, and
it cannot model the theme-font override at all. Any codepoint whose
first covering face in production is DroidSans (or a theme font) is
measured here in a different face, or falls through to `'?'`
(`:188-193`).

Nothing pins *which* fonts these are: any six files at the expected
paths in whatever tree `$AOSP` names are accepted, with no version,
hash, or family check. A stale or different AOSP tree silently
changes the evidence while the test name stays the same. The
hand-written `Font` parser (`:142-185`) compounds this: no bounds or
version checks, only cmap formats 12 and 4, first face of a
collection only, glyph ids clamped to the last advance
(`:183-185`). An unexpected-but-valid font errors in `setUpClass`
rather than producing a distinguishable skip/failure, and a font
whose cmap the parser misreads produces confidently wrong widths.

### 3. The advance model is not `measureText`'s

The docstring claims advances are measured "as measureText does"
(`:15-16`). Production rasterizes with FreeType light hinting
(`NanoMenuRender.cpp:5056-5063`) and truncates the hinted advance,
`face->glyph->advance.x >> 6` (`:5152`). The test rounds the
*unhinted* `hmtx` advance to the nearest pixel (`:193`). Those agree
often and differ by a pixel per glyph often enough that a line
measured as fitting here can be wider on device, and vice versa —
exactly at the boundary these tests exist to police.

Two more divergences: `raster()` caps at 64 px (`:196-197`) while
production's `nanoglyph::kMonoRasterMax` is 128
(`NanoGlyphPack.h:42`, used at `NanoMenuRender.cpp:5214-5215`) — inert
for the currently modelled screens, whose em sizes stay under 64, but
the model is already stale; and production measures the
bidi-shaped visual string (`textForDisplay`, `NanoMenuRender.cpp:
5190-5205`), while the test measures logical-order base letters. The
docstring acknowledges Arabic as "a close stand-in" (`:18`), but the
same applies to Hebrew ordering and to combining marks in Thai and
elsewhere: shaped/combining text is precisely where unshaped advance
sums diverge most.

### 4. Displayed strings that are never fit-tested, and cases that shrink instead of failing

- `QUIT` (`:53-54`) is asserted used and translated (`:319`, `:352`)
  but is absent from `check_screen`'s description cases (`:458`),
  even though it is assigned to `it.desc` like the descriptions that
  are tested (`NanoMenuPS3Menu.cpp:3503`). It is one of the longest
  descriptions in the set.
- `MAIN_KEEP` title/body (`:117-118`) are asserted used and
  translated (`:509`, `:517`) but absent from
  `MainScreen.test_messages_fit` (`:557-569`), which fits only
  `MAIN_MESSAGES + MAIN_REFUSALS`. The body is shown with `%d`
  filled by the countdown seconds (`NanoMenuMonitorMode.cpp:
  759-764`); neither the title nor any filled body is measured.
- `AUTO`, `AT` (`"%s at %s"`), and `HZ` (`"%s Hz"`) translations are
  never asserted in the every-language tests (`:352` covers `NATIVE`
  but not `AUTO`; `AT`/`HZ` appear in no translation test).
  `texts()` filters out missing translations (`:375-378`), and the
  rate-row test falls back to English `AT`/`HZ` per language
  (`:416-424`), so a missing translation shrinks the case set
  instead of failing — the opposite of the 21-language discipline
  applied to neighbouring keys.
- `existing()` (`:531-540`) similarly omits any language whose patch
  section does not contain the key, so pre-existing choice
  translations (Main Screen choices, `Auto`, `Classic`) can silently
  drop out of the side-panel fit cases.
- The arcade message test fits only `Arcade Layout` + `Core default`
  / `Fight pad` (`:685-698`): not the `Auto` message, and not the
  Neo Geo Layout label or its choices in the message box, though
  both layouts share the mechanism.

### 5. The case enumeration is hand-copied and already narrower than production

- `COMBOS` (`:56`) lists two of the six pairs `NanoHotkeyCombo.h`
  allows (any two of Start/Select/L3/R3). `Start + Select` is the
  widest today, so width coverage happens to hold, but nothing pins
  that: a label change in `kButtons` does not enter the cases.
- `button_names()` (`:273-281`) takes only `keys[0]`'s prompt-or-label
  per device entry. `functionPrompt()` (`NanoDeviceKeys.cpp:
  115-121`) returns the first *non-empty* prompt-or-label in the
  list, and `resolve()` inherits the default entry's function/back
  lists when a device entry overrides only some fields. An entry
  whose first key has neither prompt nor label, or which inherits a
  wider default name, produces a prompt this enumeration never
  measures. A wider prompt added to `mods/device-keys.json` in a
  non-first position likewise never enters the fit cases.
- `NATIVE_LABELS` / `AUTO_PICKS` (`:75-76`) are hand lists. Production
  labels a kept non-entry mode through `modeWords`
  (`NanoMenuMonitorMode.cpp:83-95`) — e.g. an ultrawide or
  high-refresh native mode renders as `"%s at %s"` words, wider than
  any listed label — and the exclusion of `1080p 120Hz` rests on a
  driver invariant stated only in a comment (`:73-74`), pinned by
  nothing in this test.
- `MOVE_FILL` (`:757-758`) assumes the widest fillings: app label
  `RetroArch`, emulator offer `hakuX, Dolphin`, size `999.99 MB`.
  The app label and emulator list are dynamic
  (`NanoSdMove.cpp` fills them from the queued launch / the offer);
  a longer app label or a three-emulator offer is wider than the
  case measured, with no bound asserted anywhere.
- `widest()` (`:380-382`) preselects, per language, the single
  widest filled string and wraps only that. Wrap line-count is not
  monotone in total width: a slightly narrower filling whose long
  token lands differently can wrap to more lines. The discarded
  fillings are never wrapped.

### 6. Patch-additions oracle: presence in the patch is not presence in the shipped tree

Source assertions read added lines only, via `literals()` over
`monaudio.added(...)` (`:284-297`, `:317-329` and siblings).
Consequences:

- A key present in a comment, dead code, or an `#if 0` block in an
  added line satisfies "Nano uses it"; nothing checks the literal is
  reachable, wrapped in `trDyn`/`fnText`, or assigned where the test
  assumes. Conversely `assertNotIn` for old strings only proves the
  old string is not *added*; if it survives in base/context lines it
  still ships.
- `literals()` joins adjacent literals whenever only whitespace
  separates them in the added-lines text — but removed/context lines
  are absent from that text, so two literals separated in the real
  file by a removed line join falsely here. Escapes are not decoded,
  so a key spelled with `\n`, `\"`, or a unicode escape is a
  different string to this test than to the compiler.
- `translations()` (`:300-309`) matches only added lines of one exact
  shape (`+ "key": "value",`). A translation already correct in base
  reads as missing (false failure pressure to churn the patch); a
  duplicate key resolves to the *first* added match here while JSON
  loading at runtime takes the last; reformatting the i18n files
  (spacing, line breaks) breaks extraction without changing meaning.
- The language set is "21 i18n files the patch changes" (`:348-352`
  and the `len(found) == 21` checks), never the exact shipped set of
  language names. A renamed/deleted language section still counts;
  a shipped language the patch does not touch is invisible.
- `Strings` translations may equal the English key and pass
  (`:348-360` has no not-English check, unlike the later classes), so
  an untranslated copy of `DESC`/`HOTKEYS`/`QUIT` in some language
  satisfies both the translation and fit tests.
- The subject throughout is the logical patch, not the composed
  tree: descriptions wrap with `NanoTextWrap.cpp` as the patch
  creates it (`:431-447`). If `nano/` and the patch series diverge
  (a regen miss), this test measures the patch's text and wrap while
  Linux Nano renders the tree's. Regen consistency is other suites'
  job; this file's green does not imply it.

## Medium

- **Geometry is hand-copied and only spot-pinned.** `layout`,
  `desc_geometry`, `toast_geometry`, `side_panel_geometry`,
  `message_geometry`, and `modal_geometry` (`:205-262`, `:490-494`,
  `:761-765`) re-derive renderer constants (683+60 submenu shift,
  1329 clock frame, 1100/1340 side-panel text x, 0.6 choice floor,
  24·sf message padding, 0.62·0.9 modal room). The only pin is four
  numbers at three screens within ±1.5 px (`:480-487`) — and that
  test skips without fonts (finding 1). Mutating a renderer constant
  (description offset, right padding, clock frame, floor) leaves
  this suite green; mutating the model's constants is a self-oracle.
- **Settled-state, default-settings scope.** Everything is modelled
  at menu zoom 1.12 and Font Size 1.0 (`:139`, docstring `:17-18`),
  four screen sizes (`:136-137`), settled submenu shift for every
  description, opened side panel without its opening shift or
  row-icon offset, and only the fresh XMB clock-bar toast path — not
  the fallback card when the clock bar is stale/absent or in
  DSi/Minima themes. That scope is stated, but the test names
  ("fits", "in every language") read broader than it; other UI/font
  scales, check-row label shift, and submenu animation can all make
  the real box narrower than the modelled one.
- **Rate-row floor check measures the wrong size.** `:427` checks
  `px * 0.6 > room` using the full-size width scaled linearly,
  rather than measuring at the actually reduced raster size, so
  per-glyph rounding at the reduced size — the effect finding 3 is
  about — is unchecked exactly where text is drawn smallest.
- **Case-file encoding limits.** Description cases are written as
  `geo\ttext` lines (`:464-468`); a translation containing a newline
  (which `NanoTextWrap` handles as a paragraph break) splits into a
  malformed extra line and fails the count check (`:477`) as a
  harness error rather than being measured. `zip(cases, out)`
  (`:471`) truncates silently before the length assertion catches
  it, so a short driver output reports the length mismatch, not
  which cases were lost.
- **Conversion checks are uneven.** `ArcadeSettings` does not count
  `%` (`:655-668`), so a translation containing `%%` passes and
  displays literally, since labels/choices are not `snprintf`'d.
  `MainScreen`/`MoveGateText` require exact conversion order, so a
  correct positional reordering (`%2$s … %1$s`) fails where the
  runtime would accept it — false-failure pressure in the other
  direction.
- **`shipped_translations` substring drop detection** (`:578-591`):
  a removed line merely *containing* the key needle counts as
  dropping the key, and if any one language file is absent from the
  AOSP tree the whole lookup returns `{}` and the caller skips —
  one missing file disables the hint check for all 21 languages.

## Cleared

- Exact English source strings for the covered features, old-string
  absence in added lines, and conversion-specifier counts for most
  translated keys; 21-language presence for the keys that assert it.
- Descriptions are wrapped by Nano's own `NanoTextWrap.cpp` extracted
  from the patch and compiled with `-Wall -Wextra -Werror`
  (`:438-447`), not by a Python reimplementation — the wrap oracle
  itself is production code.
- The geometry constants, where compared against the renderers at
  the stated defaults, currently match: `layoutCompute`, `drawDesc`,
  side-panel chooser, clock-bar toast, launch-message box, dock
  notice, and scrape/move modal. The message-box room
  (`w - 48·sf`) is exact for the centred box; the modal room is
  stricter than the panel edge.
- Toast cases measure the unshortened dock hint; `themeButtonText`
  only keeps or shortens it, so that direction is conservative.
- Failure reporting collects all bad cases with language, screen,
  text, and pixel counts rather than stopping at the first.

## Refactors, in leverage order

1. **Make the fit half run where it is claimed to run.** Ship or
   fetch the six fonts in CI (the composed Nano base already exists
   there), set `AOSP` for the quick step, and fail — not skip — when
   fonts are absent under CI, as the scenarios mode already does for
   its binary. Move the geometry test out from behind the font
   check. Add a test-count floor.
2. **Measure with the renderer's own machinery.** Drive width
   measurement through FreeType (or a small host harness over
   `ensureGlyph`'s rules: light hinting, truncated advances,
   `kMonoRasterMax`, `textForDisplay` shaping) and the real
   `openFontFaces` chain including DroidSans and the theme-font
   slot; pin font identity by hash so a different tree is a
   different, visible result.
3. **Close the enumeration gaps from production data, not hand
   lists:** derive combos from `NanoHotkeyCombo.h`'s button table,
   button names by simulating `functionPrompt`/`resolve` inheritance
   over `device-keys.json`, native/Auto labels from the mode table
   including `modeWords` fallbacks, and MoveGate fillings from a
   stated bound on app-label/emulator-list length. Wrap every
   filling, not only the widest.
4. **Fit-test what is asserted:** add `QUIT` to the description
   cases and `MAIN_KEEP` (title and filled body) to the message
   cases; assert `AUTO`/`AT`/`HZ` translations in every language;
   make `texts()`/`existing()` fail on a missing language instead of
   filtering.
5. **Read the composed tree, not only patch additions:** assert
   source strings and translations against the shipped files (the
   nano-tree compose step already produces them), with exact
   language-set equality and last-wins duplicate handling matching
   the JSON loader. Keep patch-shape checks only where the patch
   itself is the subject.
6. **Pin geometry to the renderer:** extract the layout constants
   from the production sources (or assert them by targeted source
   checks, as `test_the_line_cap_uses_the_settled_label` already
   does for one) so a renderer change that narrows a box turns this
   suite red.

## Gaps

No AOSP tree was available in this environment, so the fit half was
reviewed by code-reading and by its skip behaviour, not by executing
the width assertions; whether the current translations actually fit
at the modelled geometry is therefore unverified here — which is
finding 1 restated. Renderer geometry was compared by reading, not
by rendering on device; theme-font, DSi/Minima toast fallback, and
non-default zoom/font-size behaviour are assessed from code paths,
not observed. Tip/PR #164 deltas are nil by blob identity, so no
separate tip run was needed.
