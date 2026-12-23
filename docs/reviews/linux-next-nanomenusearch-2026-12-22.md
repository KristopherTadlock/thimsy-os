# Adversarial review: `nano/NanoMenuSearch.cpp`

Reviewed at queue base `373eaef6` (1,198 lines). Byte-identical at
current linux-next `5567085d` and on PR #164 (`af0ddc04`), so every
finding stands at tip and survives #164. Review only; no fixes.

Evidence note: a local git operation on the VM clone tripped an
execution-risk notice, so the file and its two pure headers
(`NanoSearchHome.h`, `NanoReturnPlace.h`) were read as plain text via
the GitHub connector at the base ref, and caller/impl checks were
plain-text greps in the laptop review worktree via the relay. No code
was executed, built, or tested for this review.

## Architecture verdict

The pure seams are the right shape and genuinely host-tested:
`NanoSearchHome.h` (home row choice, alphabetical compare) and
`NanoReturnPlace.h` (return-place resolution, property codec) carry
the rules, with 26 + 15 unit tests. What remains in this TU is
everything else, glued onto the `NanoMenu` god-object: the query/OSK
session, the home builder, the cross-library search, three complete
theme renderers (Minima ~110 lines, DSi ~170, XMB/ES-DE ~140) that
re-implement the bar, count, no-results line and row layout with
divergent details, two touch models (zone-based and a hand-rolled
DSi one), and the return-place wiring. It is `[core]` in
`sources.txt`, yet includes `<cutils/properties.h>`,
`<utils/SystemClock.h>` and `<linux/input.h>` directly (`:19-23`),
so the Linux build shares it only through compat impersonation of
Android headers — the same pattern the NanoAudio review flagged.
No compiled test links this TU; coverage is the pure headers plus
substring wiring pins in `tests/unit/test_nano_units.py`.

The recurring weakness is identity: results are bare indices into
live library vectors, the home-refresh signature does not cover what
the home shows, and the return-place placement never verifies it
landed on the game it was asked for.

Deduped, cited not re-raised: Minima search skin scaling by `rh/336`
and re-declared Minima constants (NanoMenuMinima review); global
search triggering photo scan/decode (NanoMenuPhotos review); OSK
plain-text fields driving the old `mSearchActive` search and query
retention (NanoOsk review — a different search state from this
file's `mGSearch*`); `property_set` results ignored generally
(nano/main.cpp review); slice-body substring pins over `gsearchBuild`
and unpinned per-theme `renderGlobalSearch` call sites
(test_nano_units review).

## Medium-high

### 1. Results are bare indices into live vectors; nothing invalidates them

A `GSearchResult` stores `a`/`b` indices into `mXmbRecent`,
`mXmbSystems[s].roms/displayNames`, `mMusicTracks`, `mPhotos`,
`mVideos` (`:300-380`), and only IPTV/radio/apps carry a payload
identity (URL/package). Typed results are built once and never
refreshed: `gsearchSync` (`:128-155`) rebuilds only on query change
or, for the home, on signature change. A background rescan, a
music/photo/video scan finishing, a favorite toggle, or a system
re-sort while the view is open silently re-points every index.
`gsearchActivate` (`:482-545`) then launches/plays whatever now sits
at that index — for `PS3_ROM`/`PS3_RECENT` it bounds-checks only the
`mLaunchSearchRom` lookup, then writes the unchecked indices into
`mXmbSystemIndex`/`mXmbGameIndex` and launches; music/video/photo
indices are not checked at all in this file. The label the user
tapped is copied into the result but never compared against the
item activated. The touch zones have the same shape one level down:
taps capture result index + result *count* (`:652-658`, `:906-912`),
so a same-size rebuild (home refresh) between zone registration and
tap dispatch activates a different row than the one drawn under the
finger; the DSi tap path (`:1013-1027`) checks bounds only.

The mirror problem exists at build time: `musicEnsureLoaded` /
`photoEnsureLoaded` / `videoEnsureLoaded` (`:339,355,366`) parse a
cache and kick a stale scan, so a first search can run against a
partial library, and because nothing rebuilds when the scan lands,
the missing hits stay missing until the user edits the query. The
view presents itself as searching everything; on first use it
searches whatever happened to be loaded.

### 2. The search and the home build run synchronously on the render thread, unbounded where it matters

`gsearchBuild` is called from `gsearchSync`, which is called from
`renderGlobalSearch` (`:557-558`): the whole cross-library scan is
on the frame path, debounced 200 ms but repeated in full after
every typing pause. Games are collected *without* a cap and only
trimmed to 250 after a stable sort (`:293-333`), so a one-letter
query over a large library materialises a `GSearchResult` (three
strings) per matching game/recent/app, sorts them all, and discards
almost everything — the exact common-word case the comment at
`:289-292` worries about is the expensive one. IPTV and radio parse
their caches inline on first search (`:380,396`,
`iptvEnsureLoadedSync`/`radioEnsureLoadedSync`) and then scan under
`mIptvMutex`/`mRadioMutex`, holding the lock for the whole
substring scan and URL copying. There is no index, no incremental
narrowing as the query grows, and no budget.

The home build has the same shape with a quadratic term:
`gsearchBuildHome` resolves every favorite through
`collectionResolveRom` (`:198`), which scans every ROM of every
system and calls `sameFile` on each non-exact candidate
(`NanoMenuXmb.cpp:3077-3096`). Favorites × library size, on open,
on Back from "See more...", and on every signature-triggered
refresh — plus a `stat` per recent (`romFileExists`, `:187`; share
paths are exempted there, local ones are not). A few hundred
favorites over a five-figure ROM library is millions of `sameFile`
calls before a frame draws, in a process with an 8 s watchdog.

### 3. The home-refresh signature does not cover what the home shows

`gsearchHomeSignature` (`:159-166`) mixes the recent/favorite
counts, each system's ROM count, the first recent's path and the
last favorite. It does not cover: display names or system names
(a rename or banner-title landing changes labels invisibly),
whether a recent's file still exists (deleting a game externally
leaves its row up; activating it launches a missing file), favorite
order or identity except the last (remove-and-add, or a re-sort,
can keep size and last element), recent order except the front, or
system enabled state. The comment at `:124-127` promises the home
"is rebuilt if the recents or the favorites changed under it"; for
several ordinary changes it is not, and the stale rows are the
index-identity hazard of finding 1 with a fresh coat of paint.
`keepPlace` restoration (`:225-235`) then re-finds the selection by
section+label+sub, so two rows with the same label and sub (the
same game as recent and favorite is section-separated, but two
systems can share a display name and system name spelling) restore
to the first match, and if the selected row vanished the selection
resets to 0 while the scroll offset is kept.

### 4. Return-place placement never verifies it landed on the game

`placeMenuOnGame` (`:1080-1142`) is the wiring behind the
"never another game" promise in `NanoReturnPlace.h`, but it does
not check its own result. In the XMB/DSi/Minima path it searches
the built submenu for `kind == PS3_ROM && b == gameIdx` and, if not
found, leaves `sel = 0` and returns true — the menu is placed on
the system's first game, a different game, and the caller proceeds
to persist that place. Not-found is reachable whenever
`displayNames` (which `buildRomSubmenu` iterates) is shorter than
`roms` (which `gameIdx` indexes), i.e. the parallel-array invariant
is assumed, never checked, in both directions — `gsearchBuild`
also iterates `displayNames` and activates `roms[b]`. The ES-DE
path (`:1091-1107`) writes `mEsdeGameSel = gameIdx` blind, trusting
that the ES-DE game list order is the `roms` order. And
`returnPlaceTick` (`:1177-1195`) clears `mReturnWant` after calling
`placeMenuOnGame` whether it returned true or false, so a
placement that fails because the ES-DE system list or a tile is not
built yet — exactly what the 20 s retry window exists for — is
given up on first attempt, while a not-yet-loaded system retries.
`noteLaunchPlace` (`:1050-1058`) matches the launched path by exact
string equality, so a launch path that was canonicalised or
resolved to another spelling between `gsearchActivate` and commit
loses the return place silently. The per-frame retry also
recomputes `nanoscraper::cacheKey` for every ROM in the system
every frame until the game is found or 20 s pass (`:1187-1190`),
and `returnPlaceApply`'s resolve calls `sameFile` against every
preceding ROM in every system for a recent (empty sysId).

## Medium

- **Caps before ranking in every section except Games.** Music,
  photos, videos, IPTV and radio stop at the first 80 matches in
  library order and only then sort alphabetically (`:339-408`) —
  the failure the Games comment (`:289-292`) describes fixing for
  games, unfixed everywhere else: a prefix match late in the
  library never appears. The result count in the bar (`:610,739,864`)
  then presents the capped total as the exact total.
- **Matching is byte-substring, ASCII-folded only.** `ciContains`
  (`:31-34`) is `strcasestr` over UTF-8 bytes: no accent folding
  (typing `pokemon` does not find `Pokémon`), no tokenisation
  (`kart mario` does not find `Mario Kart`), no punctuation
  normalisation, and case folding beyond ASCII depends on the C
  library. `compareNames` is ASCII-only by design and documented;
  the matcher has no such note. Trimming (`:269-270`) and the blank
  test (`:139`) recognise only space/tab, so a query of other
  whitespace is a search that matches nothing instead of the home.
- **Duplicates by construction.** The same game appears as a
  Recently Played row and again as its system row (`:296-313`);
  home favorites that are also recent are duplicated on purpose
  (documented in the header), typed results are not documented as
  such. Apps are searched without the enabled/hidden filtering
  games get (`:314-320` vs `:307`), and recents from a disabled
  system are included while its ROM rows are excluded.
- **The OSK session is identified by its prompt string.**
  `gsearchSync` and `gsearchClose` decide "the search keyboard" by
  `mOskPasswordPrompt == "Search"` (`:105,133`), a display string
  set via `openOskForPassword` (`:91`) and then un-masked after the
  fact (`mOskPasswordMode = false; mOskPlaintext = true`, `:98-99`).
  Any other field with that prompt hijacks sync/close; localising
  the prompt breaks the session; and `gsearchClose` skips cancelling
  the callback when the keyboard is already closing (`:105`), so a
  submit callback armed by a closed session can fire into a
  reopened one, where `mGSearchActive` is true again and the stale
  value is built (`:92-95`). `gsearchClose` also leaves
  `mGSearchQuery`/pending state behind for the next open to clear.
- **Three renderers, divergent details.** Minima shows headers only
  on the home, DSi/XMB always; Minima falls back to the section
  name as the sub, the others show nothing; label fitting is
  shrink-to-fit in Minima/DSi and absent in XMB, where a long label
  runs under the sub text and off the edge (`:915-920`). The DSi
  shrink has no floor: a long sub makes `labMaxW` negative and
  `fs` negative (`:794-798`), and the DSi bar query width can go
  negative the same way (`:743-745`) — the Minima/XMB copies guard
  this, the DSi copy does not. Shrink-to-fit itself has no minimum
  size or ellipsis, so long labels become unreadable rather than
  truncated. No-results messages are `snprintf` into 160/192-byte
  buffers (`:626,759,872`), truncating a long query possibly
  mid-UTF-8.
- **DSi branch repaints forever.** `renderGlobalSearch`'s DSi path
  sets `mDisplayDirty = true` unconditionally (`:848`), so the view
  repaints at full rate while open — including the scanline loops
  (`:722-724`), whose iteration count grows as the panel scale
  shrinks — defeating idle/power behaviour the other themes keep.
- **Home favorites are unbounded and unpaged in build cost**, and
  the "See more..." list materialises every playable recent
  (`:206-224`); rendering scrolls, but build/rows cost is linear in
  history/favorites on every refresh, with the quadratic resolve
  of finding 2 on top.
- **`gsearchMove` assumes `dir` is ±1** (`:462-478`) and there is no
  page move; callers pass ±1 today, but nothing in the function
  enforces or documents it, and the DSi on-bar entry scans for the
  first visible result while other themes jump to 0 regardless of
  a touch-scrolled offset.

## Medium-low / low

- `gsearchBuildHome` dereferences `mXmbSystems[s]` for a favorite
  (`:218-222`) trusting `resolved` implies a valid `s`; the name
  lookup above it (`:199-202`) guards `s`/`r`, the row build does
  not. Row `src` indices into recents/favorites are likewise
  trusted from the pure header.
- Recent sub-label lookup matches a system by shortname *or* romDir,
  first match wins (`:214-216`): two systems sharing a romDir, or a
  shortname colliding with another system's, mislabels the row.
- Empty music title+album produces an empty-label row (`:344`);
  an app with an empty package is a dead row that does not even
  close the view (`:517`); unknown result kinds return leaving the
  view open (`:543`).
- The one-shot return property silently does not persist when
  `encode` output reaches `PROPERTY_VALUE_MAX` (`:1161-1163`), so
  long system ids/keys lose the return place with no signal; the
  property is cleared on read before placement succeeds
  (`:1171-1175`), so a crash between read and tick loses it.
- Hint-bar touch zones parse the translated hint string for a
  triple-space gap (`:933-947`); a translation with different
  spacing falls back to a pair zone, and one with a triple space
  inside a word splits in the wrong place.
- `mGSearchAnim`/`mEffectTime` blink and pulse use `fmodf`/cosine
  and are wrap-safe; the bar caret appends `|` to the query text
  for display (`:566`), so a query ending in `|` blinks ambiguously
  — cosmetic.
- Section identity is bare ints 0-6 with `kSectionName[7]` and
  header encoding `-(section+1)` in the rows vector (`:27-29`,
  `:421-432`); every renderer re-validates `sec < 7` by hand.

## Checked / cleared

Debounce logic (200 ms, blank-to-home immediate, Back-closed text
built on sync); home row choice and alphabetical ordering via the
pure header; games cap ranking (prefix before substring) within
the kept set; IPTV/radio payload identity (URL carried, not just
index); disc-chooser cancel and refused-launch paths clearing
`mLaunchSearchRom` (callers in NanoMenu.cpp/NanoMenuPS3Menu.cpp/
NanoMenuXmb.cpp); `romFileExists` share/content-URI exemptions;
result storage freed with `shrink_to_fit` on close; DSi touch
layout sharing the render constants and pitch helper; RTL hint
zone mirroring; scroll clamping in all three renderers.

## Refactors, leverage order

1. Give results identity, not indices: carry the ROM path / track
   id / photo path (as IPTV/radio already carry the URL), resolve
   at activation, and drop or refresh rows whose identity is gone.
   Rebuild (or mark stale) when a library scan completes while the
   view is open.
2. Move search off the frame path or bound it: cap during
   collection with a bounded top-K by the existing ranking, parse
   IPTV/radio caches asynchronously like the other libraries, and
   replace per-favorite `collectionResolveRom` scans with one
   path→(system,rom) map built per home build.
3. Make the home signature cover what is shown (names, existence,
   order, enabled) or version the underlying lists and compare
   versions; restore keep-place by identity from (1).
4. Verify placement: `placeMenuOnGame` returns false when the game
   row is not found (no sel=0 fallback), ES-DE selection checked
   against the game identity, and `returnPlaceTick` keeps retrying
   on placement failure until the window ends; cache the
   cacheKey scan per system instead of per frame.
5. One shared list renderer parameterised by theme skin (bar,
   count, headers, row fitting with a floor + ellipsis), replacing
   the three divergent copies; drop the DSi unconditional repaint.
6. Session identity for the search OSK (a flag/enum, not the prompt
   string), with callback cancellation on close regardless of
   closing state.

## Gaps

Static review only: plain-text reading via connector and relay
greps after the execution-risk notice; no build, no host run, no
device. Caller behaviour cited from grep/sed excerpts of the laptop
review worktree (branch head `da8b959d`), whose
`NanoMenuSearch.cpp` line numbers match base; the file itself is
byte-identical base→tip→#164 by hash. Dedupe by prior report text.
Library sizes, scan timing and watchdog margins are reasoned from
the code, not measured.
