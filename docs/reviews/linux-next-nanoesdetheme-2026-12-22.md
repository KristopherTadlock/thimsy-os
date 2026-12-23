# Adversarial review: `nano/NanoEsdeTheme.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (950 lines). Byte-identical at current
linux-next `b7f38abd`; PR #164 (`af0ddc04`) does not touch it, so every
finding stands at tip and survives #164.

Deduped against the NanoMenuEsdeMenu review (unbounded `capabilities.xml`
parse in `parseCapabilities`, cited not re-raised), the NanoThemeEngine
review (non-finite/unclamped numerics reaching render loops, no
element-count cap, path confinement checked before `${system.*}`
substitution — cited, not re-raised), and NanoEsdeStore. What follows is
this file's own behaviour.

Evidence: static review of the file, `NanoEsdeTheme.h`,
`NanoEsdeTheme_test.cpp` (312 lines), the fuzzer harness, and the
ThemeEngine/Menu call sites. No build/run: no tinyxml2 on this VM and the
host Makefile guard was not bypassed. Reachability claims are from code
reading; the duplicate-token and symlink findings are arithmetic/code-path
certainties, not probe results.

## Verdict

The bomb defences are real and tested: 512-file / 16 MB include caps,
cycle stack, 64 KB value / 16 MB expansion caps, realpath confinement for
includes, ES-DE parse order with per-definition variable resolution, and
golden hashes over real themes. The holes are beside those defences:
repetition that never loads a file, asset paths confined lexically while
includes are confined by realpath, and merge order decided by map key
rather than by the layering the parser worked to preserve.

## Medium-high

### 1. Duplicate name tokens re-parse blocks unboundedly; caps and cancel don't apply

`splitNames` (`:346-357`) does not dedupe, and every block dispatcher
loops over its tokens re-running the body per match:
`parseVariants` (`:576-588`), `parseColorSchemes` (`:590-600`),
`parseFontSizes`, `parseLanguages`, `parseAspectRatios`, and inside
`parseViews` both the view-name loop (`:636-644`) and the element-name
loop (`:650-652`). A `<variant name="all,all,all,…">` with a million
tokens (4 MB of the 16 MB file budget) re-runs variables + views a
million times. None of the existing limits bite: no file is loaded, so
the file/byte caps never move; `stopped()` is checked only in
`parseFile`/`loadThemeFile`, and `parseViews`/`parseVariables` never
check it — so once `overLimit` trips (or the builder cancels), the loops
keep walking elements and inserting props, with only `subst` short-
circuiting. The cancel test (`NanoEsdeTheme_test.cpp:176-182`) sets
cancel before load; a cancel arriving mid-parse of one large file is
honoured only at the next include. Fix: dedupe tokens in `splitNames`
(or cap list length), and check `stopped()` in the token/element loops.

### 2. Asset paths are confined lexically; a symlinked asset escapes the theme folder

Includes get the strong treatment: `loadThemeFile` (`:394-414`)
realpaths and checks `underDir(real, mRootReal)`, with a test for a
symlinked include leaving the folder. Asset paths get `confine`
(`:416-420`), a pure string prefix check against `mRootNorm` (the
theme dir with `.`/`..` collapsed, never realpathed). A theme shipping
`art/bg.png -> /data/system/…` or `font.ttf -> ../../other-set/font.ttf`
passes `confine` and the renderer opens the target: image, font, sound,
video-default and custom-icon paths all go through this one check
(`:667-670`, `:692-695`). Downloaded/user themes are untrusted input
(EsdeMenu review), and the header promises "a theme may not point an
image, font or sound at the rest of the file system" (`NanoEsdeTheme.h`)
— true for `..` in the string, false through a symlink, which is the
one escape the include path explicitly defends. Fix: realpath the
existing asset (or its parent for `${system.*}` templates) and check
against `mRootReal`, as includes do. Distinct from the ThemeEngine
finding (confinement before `${system.*}` substitution); both need the
re-check, this one even without placeholders.

### 3. Primary-element merge and draw order follow map-key order, inverting layering

`finalize` (`:712-738`) picks the canonical primary as the first in
`std::map` key order (`type\x1fname`, so carousel < grid < textlist,
then name alphabetical) and merges same-type primaries in that order,
later key winning — regardless of parse order. The parser's whole
design (base < variant < aspect, `:512-524`) is discarded here: a base
`<carousel name="zebra">` and a variant `<carousel name="alpha">`
override merge with zebra's props winning, so the variant silently does
nothing for any prop the base also sets. Same for aspect overrides with
alphabetically-earlier names. The comment claims ES-DE merges in
element-key order; even if upstream does, nano's elements arrive from
separate layers ES-DE would have applied sequentially to one component.
Draw order has the same shape: `drawOrder` is built in key order and
stable-sorted by zIndex only (`:750-761`), so same-z elements draw
alphabetically by type+name, not in document/layer order (the header
says "then insertion", which the map does not preserve). Fix: record a
parse sequence number per element/prop and merge/sort by it.

### 4. XML nesting depth is uncapped into a recursive DOM parser

Include depth is capped at 40 (`:525`), file size at 16 MB, but nothing
limits element nesting inside one file before `doc->LoadFile`
(`:408`, and `parseCapabilities` `:477`). tinyxml2 builds its DOM
recursively, so a theme.xml of a few hundred KB of nested `<a>` tags
(the fuzzer harness itself feeds up to 256 KB) recurses tens of
thousands of frames in parse and again in `XMLDocument` destruction —
stack overflow on the builder thread, in a parser whose stated contract
is that hostile themes are "refused or defused in well under a second"
(test header). Not probe-verified here (no tinyxml2 on the VM; the
linked libtinyxml2's exact recursion is the open question), but no
depth pre-scan or size-proportional guard exists in this file. Fix:
cheap depth scan before LoadFile, or confirm/enforce a parser limit,
with a nested-tags bomb test beside the include/variable ones.

## Medium

- **Theme can redefine the seeded `system.*` variables.**
  `mVars = sysVars` (`:888`) then `parseVariables` overwrites any name,
  including `system.theme`/`system.name` (valid XML tag names).
  Non-path props and include paths (`keepSystem=false`) then resolve
  against theme-chosen values; include confinement still blocks escape,
  and path props keep `${system.*}` raw for the renderer, so impact is
  wrong text/includes rather than traversal — but the seed is presented
  as system truth and nothing reserves the namespace.
- **`swap()` is incomplete** (header, adjacent): it exchanges views,
  vars, caps and stats but not `mRootNorm`/`mRootReal`, `mOverLimit`/
  `mLimitWhy`, `mIncludeStack` or `mConfineWarnings`. A theme swapped
  in over a previously over-limit one keeps `mOverLimit=true`, so public
  `subst()` returns "" for everything; `confine` would test against the
  other theme's root. `load()` resets all of these, so today this is a
  latent contract bug for the builder's swap-in pattern, not a live one.
- **Selection fallback ignores `selectable`.** `resolveOne`
  (`:823-827`) accepts any declared variant name and falls back to
  `opts.front()`; a theme whose first variant is a non-selectable
  trigger override, or a persisted selection that became non-selectable,
  loads that variant as the main one. `docs/theme-engine/LAYERING.md`
  says the setting applies only if selectable. (Explicit trigger
  selection by the renderer must keep working — the fix is in fallback/
  persisted validation, not a blanket ban.)
- **Value cap only applies to substituted values.** `subst` returns
  placeholder-free input unchecked (`:423`), so a single 16 MB `<text>`
  or variable value is stored whole and handed to the renderer; the
  64 KB cap and `longestValue` stat only see values that contained
  `${`. Element-count side already filed in ThemeEngine MH1; this is
  the per-value sibling.
- **Silent numeric coercion** (sibling of ThemeEngine H1, parser side):
  `parseColor` (`:326-335`) accepts any 6/8-char string —
  `zzzzzz` becomes transparent black via `strtoul` stopping at `z`,
  `12zz4567` truncates mid-value; `PT_UINT` (`:698`) wraps negatives
  (`-1` → 4294967295) and truncates `3.9` to 3; `splitFloats` leaves
  missing pair components 0 and stops at a comma, so `pos="0.5,0.5"`
  is (0.5, 0). All silent; a typo'd theme renders wrong instead of
  falling back.
- **Relative-path variables are absolutised by shape, not by use.**
  Any variable value starting `./`/`../` is rewritten to an absolute
  path at definition (`:539-542`), even if later used as display text;
  conversely a bare `assets/../../x` or absolute value is left for the
  element-site `confine` to reject. A text variable beginning `./`
  displays the full theme path.
- **Failed loads retain the DOM.** On over-limit/cancel after parsing,
  `mDocs` (up to 16 MB of XML, far more as DOM) stays alive until the
  next `load()` or destruction (`:884-886` clears only at load start;
  `finalize` frees on success). The retained failed theme in the
  builder holds it indefinitely.
- **Transitions partially dropped.** All four profile fields parse
  (`:468-471`) but `load` keeps only system↔gamelist (`:814-819`);
  system→system and gamelist→gamelist profiles are silently INSTANT.
  May match the renderer, but the capability data is accepted then
  discarded with no note.
- **Duplicate capability names unvalidated.** `parseCapabilities`
  appends duplicate variant/colorScheme/fontSize entries verbatim;
  menus list them twice and `resolveOne`/block matching treat the name
  as one. Cosmetic beside the unbounded-parse finding already filed.

## Checked and cleared

Include cycle stack + fan-out/byte caps with tests; variable doubling
and total-expansion caps; `${system.*}` kept raw in paths; variable
resolution at definition site incl. `./../` absolutisation for real
themes (gameOS case); ES-DE parse order; aspect-ratio automatic
selection seeded at 16:9 exactly as upstream; font-size medium default;
language fallback chain; unknown element/property/view skipping;
custom-icon attribute-keyed props confined like other paths; primary
collapse itself (one navigation component per view, other-type
primaries dropped); cancel-before-load; destructor freeing docs on
error paths; `getS` by-value accessor in the header.

## Refactors, in leverage order

1. One repetition budget: dedupe/cap name-token lists and check
   `stopped()` inside view/variable loops — closes finding 1 and makes
   cancel real mid-file.
2. Realpath confinement for asset paths (parent-dir form for
   `${system.*}` templates), reusing the include check — finding 2,
   and the natural place to also re-confine after substitution
   (ThemeEngine item).
3. Parse-sequence numbers on elements/props; merge primaries and sort
   draw order by sequence within zIndex — finding 3.
4. Depth pre-scan (or verified parser limit) + nested-tags bomb test —
   finding 4.
5. Reserve the `system.*` namespace in `parseVariables`; complete
   `swap()`; selectable-aware fallback.

## Gaps

No build or probe run (no tinyxml2 on this VM); tinyxml2 recursion
depth behaviour and ES-DE upstream merge-order claims taken from code
comments, not verified against upstream; renderer consumption of the
coerced numerics covered by the ThemeEngine review, not re-traced here.
