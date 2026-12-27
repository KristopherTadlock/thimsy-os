# Adversarial review: `nano/NanoMenuMinima.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,807 lines). Byte-identical at
current linux-next `6a4f8450` and on PR #164 (`af0ddc04`, does not
touch it), so all findings stand at tip. Deduped against PR #160:
`Ps3Level::sel` uninitialized (NanoMenu.h review), title-keyed levels
as a general class (PS3Menu review), synopsis re-wrap/over-wide words
(PS3Menu/Render reviews), font-scale NaN (Render review), boxart-cache
staleness (Scraper review) are cited, not re-raised; Minima-specific
consequences/instances are noted where they add something.

## Architecture verdict

Correctly `[core]` (`nano/build/sources.txt:64`): the Android-looking
includes resolve through compat shims onto the config store, Wi-Fi/BT/
battery arrive via seams upstream, and the Applications row is
capability-gated so the grid is live on Linux, not a dead facade. It
genuinely rides the shared PS3/DSi state machine. But the *theme* has
no home: its constants, accent, legends, settings parsing and modal
chrome are re-implemented across at least six TUs, and the copies have
already drifted (portrait scaling, value-row kinds, bool parsing).
Inside the file, flattening `Ps3Item`s to parallel string vectors is
the root of several duplications, and identity — of levels, rows,
marquee text — is positional or title-based rather than typed. No
compiled test links the TU.

## Medium-high

### 1. The Minima theme has no home; copies have already diverged
Canonical constants are file-local (`:40-46`), so every other
Minima-skinned surface re-declares them: net wizard
(`NanoMenuPS3Menu.cpp:19275`, comment admits mirroring), global search
(`NanoMenuSearch.cpp:586-588`), OSK. The accent and bg presets live in
PS3Menu (`:57-61` acknowledges), and accent-contrast luminance is
open-coded in five places (`:168,243,1498`, PS3Menu, NanoOsk).
Drift already shipped: the list scales by the short edge
(`fminf(rw,rh)/336`, `:132,250,659,787,895,1132,1441`, long comment
`:246-249` on portrait overshoot) but the search skin uses `rh/336` —
exactly the portrait bug the list fixed, so on a portrait panel
Minima search rows/fonts inflate vs the home list behind them. The
wizard copy got it right, proving hand-maintenance. A
`NanoMinimaTheme.h` (constants + `minimaScale(rw,rh)` + contrast +
bg/bool parse), following the `NanoDiscs.h` pattern, kills three
copies and makes the pure parts unit-testable (currently nothing
executes list geometry, grid move/page/filter, `minimaValueMaxW`,
bg/bool parsing or SFX diffing; coverage is two string asserts in
`tests/unit/test_nano_units.py:2105,2768` plus contract tests).

## Medium

### 2. Applications grid is keyed by the title string; a named collection/system hijacks it and taps launch the first item
`minimaAppGridActive()` (`:1281-1283`) is
`stack.back().title == "Applications"`. That title also comes from
untrusted names: collection name (`NanoMenuXmb.cpp:3121`, user/ES-DE
card), system name (`NanoMenuPS3Menu.cpp:1076`, card-supplied),
Game Options title = game display name (`:2957-2958`). A collection
named "Applications" renders as the app grid with search; tile
tap/hold resolve identity by `payloadStr` (`:1656-1670`), empty for
every ROM item, so tapping any tile focuses/launches the **first**
game, hold opens its options. Worse, if the hijacked level's count
equals the last real Applications count, `minimaAppGridSync`'s rebuild
test (`:1316`, dirty-or-count) keeps stale app filter indices and
fitted labels — app names over games. `Ps3Level` already has typed
discriminators (`sysIdx`, `collectionIdx`, …); tag the level at build
time and refuse empty `payloadStr` in `focusTile`. Grid state is also
un-namespaced (`mAppGrid*`, written from PS3Menu/Overlay) and painters
mutate nav state (`:1439,1482-1484`).

### 3. Slider render: float→int UB and NaN thumb from card shader-param meta
`:818-838`, `:1099-1114`. Custom shader params come from
`.shader_param_meta` on shared storage, copied verbatim
(`NanoMenuPS3Menu.cpp:13091-13098`); `gs_param_meta_parse` guarantees
finite values and `step>0` but no magnitude bounds, and saved values
overlay unclamped. `min=-3e38, max=3e38`: `t=(v-mn)/(mx-mn)` is
`inf/inf` = NaN, both clamps false for NaN, fill/thumb widths NaN.
`dec=0`: `(int)lroundf(3e38f)` at `:820` is UB. `min=0, max=1e30,
step=1`: `pxPerStep≈1e-27`, `(int)ceilf(3.0f/pxPerStep)` at `:834`
overflows `int` — UB on mere render of the open slider, before any
touch; the garbage `k` then feeds `minimaSliderStep`. The XMB slider
path has no `k` cast, so this is Minima-specific. Clamp ranges at
load, guard `t` with `isfinite`, cap `k`, format via `ps3FormatNum`.

### 4. App-grid label fitting is O(len²) in time and retained memory
`:1567-1600`. `ellipsize` deletes one codepoint at a time, calling
`measureText(t+"...")` each step; `measureText`
(`NanoMenuRender.cpp:5202-5253`) copies/hashes the whole string as a
cache key and inserts **every distinct prefix** into the unbounded
`mTextWidthCache`. App labels come from
`/data/system/nano_app_labels.txt` with uncapped line length
(`NanoMenuState.cpp:471-508`). A 20k-char label scrolled into view ⇒
~20k measures over ~20k-char keys ≈ 200M char copies/hashes and
~200 MB of retained cache keys in the root UI; 100k chars ~25× worse.
Truncate to a bounded prefix before ellipsizing, or binary-search.

### 5. Row flattening loses the item; per-frame full-list copies; drifted kind lists
`renderMinimaList:272-297` copies every row into three parallel
vectors each frame via `trDyn` (hash lookup + string copy per label),
though only ~9 rows draw; side panel same (`:764-782`), dialog/info
re-wrap whole body every frame (`:955-982,1217-1237`, quadratic
word-trial measures; synopsis from card manifest, no length cap —
instance of the filed rewrap class, Minima copies add unclipped
long-word overflow, no scissor). Idle-skip mitigates a settled
screen; during scroll/marquee/animation a 10k-ROM level copies 10k
strings/frame to draw 9. Status pill is computed twice per frame
(measure `:305`, draw `:553`; grid likewise), each doing
`property_get` + `localtime_r` + `scrapeStatusLabel()` — width can
mismatch contents across a minute tick. Flattening also forces
focused-item re-resolution by open-coded stack walking three times
(`:220-230,572-582,665-675`) plus a fourth level-shape encoding
(`:1061-1068`), and the "show inline value" kind list exists three
times with drift: secondary panel (`:734-736`) omits
`ps3FolderRowKind`, so a focused folder row shows its value on top
but not on the RG DS bottom panel. Checkbox drawing triplicated
(Minima/DSi/XMB). Iterate `Ps3Item` in place for visible rows;
extract `ps3ItemShowsValue(kind)` + `drawCheckBox(...)`.

### 6. Modal chrome is a fourth painter set; the header claims the opposite
Header (`:7-11`) says modals reuse existing chrome via delegation.
Reality: side panel + dialog + info page (`:749-1276`, ~530 lines)
re-implement XMB/DSi/ES-DE chrome; only pickers/wizard/photo grid
still fall back. `renderMinima:93-98` comment is likewise stale.
Each painter advances shared animation state itself (rates 14 vs 15;
dialog/info unconditionally clear `mPs3DlgClosing` — latent
resurrection if a confirm ever gets a close fade); text wrap
re-implemented twice in-file plus wizard instead of shared
`wrapTextToFit`/`wrapTextToWidth`; pager pills ×3. Matches the
PS3Menu review's "wizard painted three times" — Minima makes four
for dialogs. Fix the header at minimum; share dialog/info layout
(wrap, paging, option fit) with skin parameters.

## Medium-low

### 7. Touch callbacks capture row index, not identity
List tap (`:419-426`), side-panel tap (`:851-864`), dialog press
(`:1044-1049`) revalidate only depth/count/sub-open/option-count,
then act on whatever now sits at the captured index. The app grid
explicitly guards by package (`:1655`); these three don't. Hold a
finger on a ROM row while a rescan/re-sort rebuilds the level (or
gamepad nav with the other hand), release launches a different game.
Capture label+kind+payload or a level generation counter.

### 8. Grid state stale between entering Applications and first render
`minimaAppGridReset()` (`:1298-1305`) clears the query but not
`mAppGridIdx/Keys/Lbl`; Move (`:1355`) and Page (`:1394`) don't
sync — only the painter (`:1479`) and one refresh path do. Two
inputs in one frame batch (enter, then Down/L1 before a draw)
navigate on the previous visit's filtered indices: selection jumps
to a filtered-out index (render then eats the move) or out of range
with `minimaAppGridOnTile()` true in between, so an intervening A/X
acts on the stale selection.

### 9. Settings: per-frame raw `property_get`, bool parse accepts "off"
Three keys read live every frame (`:81,137,264`), status pill twice
— reintroducing the per-frame name-lookup cost `NanoMenu.cpp` already
documents avoiding. Bool parse `:138,265`:
`v[0]=='1' || 't' || 'o'` matches **"off"**; canonical
`property_get_bool` exists in the same shimmed header. Writers emit
`0/1`, so impact is hand-edited/card-imported values
(`battpct=off` shows the percentage). Same bug copied in DSi status
bar (`NanoMenuRender.cpp:3871`). Bg parse `:84`
`sscanf("%2x%2x%2x")` accepts partial/signed hex (`-1…` → channel
>1.0, GL-clamped, cosmetic), duplicated in EsdeMenu without guards;
key strings are literals in 5+ places with no shared constant.

### 10. Marquee keyed by row index only; long labels never reveal their tail
`:500,512-548,1631-1645`. One offset shared by list label, list
value and grid tile, reset only on index change: same index in a
different level inherits a stale offset (one `loopW` subtracted per
frame, so the pill can sit blank for many frames) and skips the
700 ms read pause. `measureText` measures the full label but
`drawText` emits at most 256 glyphs, so a >256-glyph label marquees
its first 256 glyphs then blank — the tail never appears.

## Low

- Secondary panel is a partial backdrop copy (`:650-656`): different
  precedence (bottom wallpaper beats in-game scrim; primary scrim
  wins), no wave/video branch, hardcoded panel 1; header/value/side-
  panel titles unshrunk and unclipped (`:697-701,734-742,801`) while
  dialog/info titles shrink.
- Spurious nav SFX after leaving/returning to Minima (`:63-73`):
  depth/sel diff fires for movement that happened in another theme.
- NaN font scale (`persist…fontscale="nan"`, filed clamp issue)
  makes `labelKey` NaN, true-unequal every frame, so visible tiles
  re-run `fitLabel` per frame and strip to `"..."` (`:1559-1560`).
- Legend pills ×2 in-file + wizard, app-grid version grew
  SELECT-badge/narrow-drop logic the list version lacks; header block
  interleaves DSi accent methods; `mMinima*` referenced from 17 TUs.

## Refactors, leverage order

1. `NanoMinimaTheme.h` — constants, `minimaScale`, contrast, bg/bool
   parse; adopt in Minima/Search/wizard/OSK. Fixes portrait-search
   drift + bool bug, enables unit tests. (1, 9)
2. Typed level kind for Applications + namespace app-grid state/reset
   in one place; sync in Move/Page. (2, 8)
3. Shared row helpers (`ps3ItemShowsValue`, `drawCheckBox`, focused-
   item resolver); stop flattening rows; cache wrapped lines; pill
   layout computed once. (5)
4. Shared dialog/info layout across skins; correct the stale header.
   (6)
5. Extract app-grid model (filter/move/page/reveal) as a testable
   unit; settings via registry/serial cache. (2, 9)

## Checked and cleared

- Platform: `[core]` honest, compat shims real, no Android paths/
  JNI, no persistence writes; Applications live on Linux; all three
  props in the Linux allowlist/card contract.
- i18n: `trDyn` consistent incl. dynamic labels; search lowercases via
  shared `nanoUtf8Lower` (English labels only — translated app names
  unsearchable, minor).
- Bounds: `rows/vals/checks` same length, `sel` clamped in painters,
  sub-row accesses gated by `minimaOptSubOpen()`, grid indices
  in-range given sync-before-draw; empty list/grid/dialog/panel/info
  render safely; no sorting comparators, file I/O or manual resource
  management (RAII throughout).
- GL state: `mTextOutlineMode` save/restore incl. early returns;
  scissor disabled after use; touch zone ordering/precedence and
  panel/modal gating correct.
- App-grid math: move/page/reveal clamping, short last row, search-
  bar entry, clear-× precedence; ellipsize UTF-8 handling degrades
  safely on invalid sequences.
- Timers: no `mEffectTime` use; int64 `uptimeMillis` diffs; list/grid
  `dt` sanitizes NaN. Boxart aspect guards handle 0/negative/NaN;
  battery % clamped; net state under mutex.
- Slider clamping/quantisation for finite in-range values (finding 3
  is the unbounded-magnitude case); SFX diffing incl. modal snapshot.

## Gaps

Static review only: no device/host run, no code executed, no crafted
card/label/shader-meta PoC; dedupe by report text. Label-length and
shader-meta magnitude claims traced through loader code at the same
commit, not demonstrated on device.
