# Adversarial review: `nano/NanoButtonMap.cpp`

Queue base `373eaef6` (1,893 lines). Current `linux-next` `6a4f8450`
deletes 29 lines from this file (`parseHex`/`parseDeviceId` moved inline
into `NanoButtonMap.h`); no behaviour change, every finding stands at
tip. PR #164 (`af0ddc04`, remove/drastic-runner) touches it +10/−13
(drastic-nano context/default/uiString removal); findings unaffected
except those branches disappear. Review only; no fixes.

Dedupe: the Readers review's work-cap/root-read findings, the
readers-test and test-nano-units silent-skip class, the tree-wide
"second hand-maintained lists" and ButtonMap path-duplication findings,
and the nanosvg catalogue-cap note are already filed; below they are
cited or extended only where this file adds a concrete instance.

## Architecture verdict

Classification is honest at compile level, dishonest at semantic level.
The file is `[core]` (`nano/build/sources.txt:155`), zero `#if`, no
Android headers; properties arrive via callback and emulator file
locations via the `ReaderPaths` seam. But the pad half has no seam:
core decides platform state by reading Android gammapad properties
itself, and on Linux those properties are never written, so the shared
model silently runs in "gammapad stopped" mode on a platform where the
virtual pad (padd) always runs. That one missing seam produces the top
finding. Second theme: identity is `vid:pid` everywhere, which cannot
express built-in vs virtual vs mirror vs clone, so entry points
disagree about which pad is in hand. Third: loaders report success on
partial data and callers cache the result for process life, so
degradation is silent and permanent. The TU is five modules in one
(pad model, catalogue, context, row building, settings migration) plus
~260 lines of hand-maintained `uiStrings()`.

Callers: essentially one production caller (`NanoMenuButtonMap.cpp`),
plus `NanoMenuPS3Menu.cpp` (`coreFromSo`, `takeButton`) and
`NanoMenuInput.cpp` (`parseDeviceId`). Nano runs as root; this file
writes nothing (only `O_RDONLY` in `readSmallFile`, `:594`), but the
caller persists `migrateButtonMap` results to
`persist.gammaos.hotkeys.*` as root. Untrusted input reaching it:
emulator configs via Readers' binds, RetroArch `content_history.lpl`
(card), hotkey profile JSON, labels file (card), launch/browser props,
and catalogue/pads JSON from a `/data/system/...` override preferred
over `/system/etc/...`.

## Medium-high

### 1. Linux virtual-pad state is never signalled; core reads Android service state

`gamepadStateFrom` sets `running` from `init.svc.gammapad` (`:1504`) —
nothing on Linux writes it. Everything gated on it takes the Android
"gammapad stopped" branch on Linux, where padd always transforms
output:

- `padModel` (`:398-445`): ABXY Swap and `remap_btn` are ignored in
  the map. The built-in pad over a game is identified as Thimsy Gamepad
  `5448:0001`, matches no entry in `pads.json`, so `standardPadSpec`
  gives generic "Bottom/Right/Top/Left" labels and no drawing instead
  of the built-in's printed B/A/X/Y; with swap on, the SDL-A row still
  names the south button though the east button now sends it. External
  mirrors keep raw codes in the model while padd swaps/remaps output.
- `browserState(gp.running, …)` (`:531-535`): on Linux always
  `kNeedsControllerEnable`, so browser rows are permanently greyed with
  "Browser controls need Controller Enable" — a switch Linux
  deliberately doesn't have (`docs/linux/design/parity-18-web-browser.md:98`).
- `playersFrom` (`:1674-1683`): merge/virtual-pad exclusion never
  applies; the caller counts every evdev node with `BTN_SOUTH`, i.e.
  physical built-in **and** Thimsy Gamepad, so `players >= 2` on a
  lone handheld and the arcade "Each pad is its own player…" note
  (`:1355`) shows wrongly.
- False hotkey collision → persisted rewrite: with swap on,
  `FACE_SOUTH` vs hotkey `BUTTON_A` are different physical buttons, but
  the Linux model collides them, so `migrateButtonMap` (`:498`) moves
  the user's Button Map Button and the caller writes it back to the
  persist prop at startup.

Fix is a seam, not a prop: platform fills virtual-pad state (firmware:
gammapad; Linux: padd always-on, Thimsy identity → built-in spec; host:
fixture), exactly as `axisTriggerHotkeys` was seamed.

## Medium

### 2. Stale PortMaster launch record hijacks the map over any app, including a browser

`resolveContext` (`:860-871`): the over-app PortMaster branch runs
*before* the browser check and, unlike the standalone branch at
`:915-921`, never requires `fgPkg == launchApp` or a same-emulator
package — only that the foreground package has no hotkey profile. Play
a port, exit, open Cog/Brave (or Settings), press the chord:
`launchSystem`/`launchGame` still name the port, so the map shows that
port's `.gptk` instead of Browser Controls. The launch record persists
until the next launch by design.

### 3. Pad model implements only one of gammapad's six transforms

`remap_btn` is modelled; `blacklist_pass`, `combo_map`, `axis_btn`,
`btn_axis`, and `remap_axis` — all user-facing Settings rows that
`NanoPadTransform.h` applies — are not even read (`:398-460,1500-1518`).
With `blacklist_pass=304` the map still shows the bottom button
pressing the console's A. Modelling `remap_btn` sets the expectation
that the model is what the app sees, so this is a correctness gap, not
a documented limit.

### 4. Pad identity is vid:pid only; unknown pads are silently the built-in

`padModelFor` (`:1520-1535`) matches specs by vendor+product, ignoring
`DeviceId.name/descriptor`; `standardPadSpec` (`:261-330`) families by
vendor alone — any `057e` device (single Joy-Con, SNES pad) is
drawn/labelled Switch Pro. An unknown device (stale/unparseable
`bmap_dev`, the over-app path) falls through to `specs[0]` through
gammapad — an external pad gets the built-in's labels. There is no
explicit "unknown pad" state, so menu-fd, over-app, and Quick-Menu-row
identity produce different models for the same pad and game.

### 5. Loaders report success on partial data; callers cache failure forever

`loadCatalogFrom` (`:726-734`) ignores read failure of
`retropad.json`/`browser.json`; `loadCatalog` (`:664,707`) ignores
their parse failure and still returns true — empty core/browser
tables, `build()` still claims `Source::kConfig` for browser
(`:1227`), no note or downgrade. `loadPadSpecsFrom` (`:1470-1474`)
returns empty on any failure → generic pad, unlogged. Callers pick
`/data/system/...` over `/system/etc/...` by file *existence*, so a
corrupt or oversized `/data` override shadows the shipped copy, and
both results are cached for process life (`catLoaded` set even when
the load fails) — fixing the override or an OTA is never picked up
until restart. Art and data dirs are probed independently, so a
`/data` controllers.json can pair with a `/system` retropad.json of a
different version, silently. `padSpecsFromJson` also re-serializes and
re-parses each pad for no reason.

### 6. Context identity is the Android package namespace, hardcoded in core

`resolveContext`/`emulatorForPackage`/`build` embed
`com.retroarch.aarch64`, `com.dsemu.drastic`, `com.gammaos.drasticsf`,
`org.thimsy.androidgames`, Brave/Fulguris defaults
(`:753,783,826,840,845,1223-1225`), and `defaultSystemFor` (`:767-777`)
is a second emulator→system table duplicating profile/definition data.
Linux works only by emulating Android package names in its launch
record; a Linux-only emulator has no representation in
`ContextInputs`. Concrete bug from the half-seam: `quickMenuMapRow`
(`:940-945`) calls `isBrowserPackage` without the platform defaults,
so over Cog on Linux the Quick Menu Button Map row is missing even
though `resolveContext` would map it.

### 7. Test false confidence: CI-invisible catalogue tests, Soong-only golden/layout

The core logic is genuinely well tested (45 + 19 + 163 reader tests
link the TU; CI runs host Makefile with ASan/UBSan, CMake/CTest, and
the Python harness). But:

- Four catalogue/system tests skip in every GH CI mode
  (`EveryShippedCoreHasATable`, `EveryPerGameCoreHasAnArcadeTable`,
  `EveryShippedSystemHasAMap`, `CoversEveryCaseOfBrowserModeOnButton`,
  `NanoButtonMap_test.cpp:888,915,945,1107`): they need
  `THIMSY_DIR`/`~/thimsy`, CI sets neither even though `mods/` is in
  the checkout, and nothing fails on `[ SKIPPED ]`. Breaking the
  shipped-core/system→catalogue mapping passes green. (Concrete
  instance of the already-filed silent-skip class.)
- Layout + golden + i18n tests are Soong-presubmit only
  (`nano/Android.bp:1045-1165`), absent from CMake/host-Makefile/GH
  CI. Areas only the golden frames pin are CI-unpinned: most
  browser-row keys (`build()` `:1213-1288` — swapping
  `BTN_THUMBL`/`BTN_THUMBR` in `codePhys` passes CI) and the
  `chordRows` tail (`:1447-1449` — swapping Start/Select passes CI).
- `gamepadStateFrom` (`:1495-1518`) is pinned only for
  `digital_triggers`/vid/pid: `running`, `abxy_swap` spellings,
  `remap_btn`, `device_name`, `merge`, `hide_source`, and malformed
  vid/pid fallback are unasserted — swap-accepts-only-`"1"`,
  hideSource-inverted, merge-ignored mutations all pass. This is the
  function every caller feeds from properties.
- Shipped pad table comparison ignores axes (size only,
  `NanoButtonMapNano_test.cpp:126`) and never asserts `specs().size()`;
  `loadPadSpecsFrom` has zero test callers.
- Catalogue/pad-spec parsers have no synthetic malformed-input tests:
  size caps, missing retropad/browser silently yielding empty-but-true,
  `systems` vs `platforms` precedence, unknown `phys` skipped, the
  `gammapad` field (present in no shipped/fixture JSON, so that branch
  is dead in practice and deleting it passes) are all unpinned.
  `profileActions` likewise.

## Medium-low

8. **`remapCode` re-parses `remap_btn` divergently from the shared
   parser** (`:344-359` vs `padremap::parseRemap`). Decimal `atoi`
   only, first match wins; the shared format is decimal-or-`0x` hex
   (leading-zero octal) with last-entry-wins. `remap_btn="0x130:0x131"`
   works in gammapad/padd and is silently ignored by the map; a
   duplicated source resolves to the opposite entry. `atoi` on an
   out-of-range side is UB where `parseRemap` uses `strtol`.
9. **`parseContentHistory` DOM amplification + empty-path acceptance**
   (`:947-961`). 8 MiB cap but no node budget:
   `{"items":[0,0,…]}` at 8 MiB is ~4M `njson::Value` ≈ 380 MB
   allocated on the UI thread when the chord is pressed over RetroArch,
   from a file whose directory RetroArch config can point at the card
   (extends Readers finding 2, which listed the emulator JSON readers,
   not this one). Only `core_path` is validated: an entry with empty
   path is accepted and becomes `romPath=""` while claiming history is
   newer.
10. **Row notes produced here never reach the panel; dim reasons
    untranslatable** (`:1250,1257-1258`, `makeRows:1110`). `Row.note`
    (browser cursor-mode line, "Not on this device"/"Not in this
    browser", reader bind notes) is dropped by `bmart::sceneFor` —
    `SceneRow` has no note field — so CU-BROWSER rows are greyed
    *without* the reason the comment at `:1254-1256` promises. The two
    reason strings are also absent from `uiStrings()`.
11. **`collapseGroup` discards three of four rows' data unchecked**
    (`:1064-1100`). It verifies phys groups and label equality, but the
    merged row keeps only the Up row's `note`, `keys`, `dim`, and
    `aliases`. A direction set where each direction also has a chord
    alternative collapses to one row whose `keys` is Up's string,
    showing one direction's chord as the whole d-pad's.
12. **Boolean/int property parsing reimplemented, divergently**
    (`chordRows:1400,1424,1433`; `gamepadStateFrom:1500-1518`).
    `hotkeys.enable`/`quithold`/`bindings.enabled` read as `!= "0"`,
    but every other reader uses `property_get_bool`, where
    `"false"`/`"off"`/`"no"` are off — here they read as on, so the
    hotkeys section can list chords that do nothing. Conversely
    `abxy_swap` accepts `true/y/yes/on` here while `nanoabxy::swapOn()`
    reads it as `property_get_int32 != 0`, so `abxy_swap=true` makes
    the map model a swap Nano's own input path doesn't apply.
13. **Hotkey-combo resolution hardcodes device capability.**
    `hkcombo::resolve(..., /*stickClicks=*/true)` at `:1262` and
    `:1432`; every real detector passes
    `devkeys::current().stickClicks`. On a device without L3/R3 with
    combo stored as L3+R3, the detector falls back to Start+Select but
    the map displays the L3+R3 rows.
14. **Duplicated defaults/tables that must be hand-synced** (specific
    instances of the tree-wide second-lists finding): `chordRows`
    re-states hotkey prop names *and defaults* (`:1400-1450`) also held
    by the settings table, NanoHotkeys and padd's `Chords.h`; evdev
    constants (`:62-69`) duplicate Readers'; `readSmallFile`
    (`:594-612`) duplicates Readers' but follows symlinks where
    Readers' app-file path walks `O_NOFOLLOW` component-wise — same
    name, weaker discipline, on a root reader of a `/data` override;
    keycode name table (`:96-126`) duplicates Java `ThimsyDeviceKeys`.
15. **`translate()` recursion + manual string registry.**
    `translate` (`:1754-1775`) recurses once per separator segment; row
    console names/notes are not clipped in `makeRows`, so an unclipped
    reader-supplied name with repeated separators is ~10⁴-deep
    recursion in the root UI. `uiStrings()` (~436 entries) is a hand
    registry; `i18n_check.py` only verifies listed→translated, nothing
    verifies produced→listed. Unlisted strings silently stay English.
16. **Quadratic row/hotkey/translate work** (extension of Readers
    finding 1): hotkey merging is `find_if` over accumulated rows plus
    a substring scan of the growing `keys` string per duplicate action
    (`build:1362-1376`), and `translate()` runs a full `uiStrings()`
    scan per split part. A crafted config that survives the readers
    gets a second quadratic pass at scene-translation time.

## Low

17. `takeButton`/`settingButton` assume one button per code
    (`:472-491,1590-1615`): `settingButton` returns `physFor(...)[0]`;
    when two physical buttons send the same keycode, collisions
    involving the second are invisible, and pre-existing duplicate rows
    each receive the swapped-in old value.
18. Browser rows assume controls exist (`:1237-1248`):
    `LSTICK`/`RSTICK`/`DPAD` return phys unconditionally and the
    trigger fallback invents `Phys::L2/R2`. Only reachable with a
    custom `pads.json`.
19. Motion-sensor row overwrites a chord (`:1180-1186`): checks
    `phys.empty()` but not `keys`. Only the first off-pad input is ever
    shown (`:1140`); chord parts use `ps[0]` only (`:1147`).
20. `translate()` format substitution can consume a `%s` inside an
    argument (`:1740-1749`); separator splitting runs before format
    matching, so `"Core remap: a / b.rmp"` never matches its format key
    whole. Cosmetic.
21. Integer wrap in JSON code parsing (`jsonCode:147-160`,
    `gamepadStateFrom` `num`): string codes go through `strtol` then a
    narrowing cast with no range check — `"4294967600"` wraps to 304
    and is accepted as BTN_A in `pads.json`. Neighbouring
    `axisFromName`/`parseHex` do bound-check.
22. Dead state: `GamepadState::name`/`hideSource` parsed, never read;
    `Drawing::aspect`/`SystemArt.alt` loaded, never consumed;
    `southKeycode`/`southEvdev`/`physId` have no production caller
    in-tree. `resolveContext` returns a fresh `Context()` on two paths
    (`:846,881`), discarding the browser flags set at entry.
23. `readSmallFile` follows symlinks and breaks on `EINTR`
    (`:594-611`) — same class as Readers findings 8/16; impact here is
    a spurious load failure compounding finding 5.
24. Test tail: `kKeyNames` (~110 entries) has no round-trip test
    (swapping F2/F3 passes); `standardPadSpec` non-face labels
    unpinned; local default runs execute none of these tests
    (closure needs openssl/zlib/`@ps3xmb`, excluded from
    `check-unit-0`, SKIPs exit 0 — prior class); test deletion passes
    (Python pins ~11 named tests, no count assertions); `parseDeviceId`
    length caps unpinned; no fuzz target for
    `loadCatalog`/`padSpecFromJson`/`parseContentHistory`/`translate`.

## Checked and cleared

- Memory safety proper: no OOB indexing reachable from parsed data
  (`physFromId` gates `Phys`, `padModel` bounds-checks, `labelOf`/
  `physId` guard the top end); `snprintf` formats are internal
  constants with untrusted text only as arguments; `clipText` UTF-8
  boundary handling correct including all-continuation input.
- Byte caps present on pad-spec/profile/history/catalogue inputs
  (node counts are findings 5/9).
- Swap/remap ordering in `padModel` and the browser `codePhys`
  inverse-swap identity hold even with a remap present; trigger-key
  suppression vs `l2Key/r2Key` and the synthesized BTN_TL2/TR2 evdev
  key are consistent with `settingButton`'s axis fallback.
- `standardPadSpec` evdev codes are deliberately
  gamepad.rst-normalized and consistent with `NanoPadStandard.h` (the
  header's "raw evdev code" wording is wrong for that path, the codes
  are not).
- `sameRomPath` alias/archive handling, `coreFromSo` suffix order,
  `isBrowserPackage` trimming, `migrateButtonMap` free-face search,
  `virtualPadTriggerKeys` `GetIntProperty` emulation, static-init
  thread safety; no mutable globals, no writes/exec in-file.
- `[core]` placement, prop access via callback, `ReaderPaths` and
  `axisTriggerHotkeys` seams themselves; stale-launch guard in
  `resolveContext` (`:909-925`).
- Tests: pad model through gammapad/swap/remap exact codes,
  axes-only triggers + digital-triggers matrix,
  `settingButton`/`sameButton`/`migrateButtonMap`/`takeButton`
  collision rules, `resolveContext` menus/over-app/ports/browser,
  `chordRows` main rows + gating, `translate` formats incl. numbered
  slots, `build()` end-to-end via 163 reader tests, ASan/UBSan in both
  CI C++ paths.

## Refactors, leverage order

1. **Virtual-pad seam**: platform supplies
   running/transform/browser-active/player-count/virtual-identity
   (firmware gammapad, Linux padd, host fixture); core stops reading
   `init.svc.*`/`device_vid`. Kills finding 1 whole, and feeding the
   model from `NanoPadTransform`'s `Config` closes findings 3, 8, 12.
2. **One context-inputs struct for platform facts** (browser
   defaults+labels, emulator-id, emulator→system from
   profiles/catalogue) passed to `resolveContext`, `quickMenuMapRow`,
   and `build` alike — kills finding 6 and the `defaultSystemFor`
   second list; add the launched-app guard to the PortMaster branch
   (finding 2).
3. **Caps at the `build()` boundary**: max rows/hotkeys/keys length,
   clip row name/note/labels, node budget (or streaming first-entry
   read) for `parseContentHistory` — closes findings 9, 15, 16
   regardless of reader behaviour.
4. **Loader fallback chain + tri-state results**: try `/data` then
   `/system` on validity, not existence; partial load surfaces as a
   note/source downgrade; caller retries after failure; parse pads
   once without serialize/reparse (finding 5).
5. **Real device identity** in `DeviceId` (kind:
   built-in/virtual/mirror/physical + family), explicit unknown state
   (finding 4); `stickClicks` into `ReaderEnv` (finding 13).
6. **Tests**: `THIMSY_DIR=$PWD` in CI + fail-on-skip for the four
   catalogue tests; assert browser-row keys + `chordRows` tail or wire
   layout/golden into CMake; synthetic-input tests for
   `gamepadStateFrom`, loaders, `padSpecFromJson`, `profileActions`;
   shipped-pad axes field-by-field; `kKeyNames` round-trip.
7. **Split the TU** along its existing seams and generate
   `uiStrings()` from the string tables that emit them, with a
   produced→listed check (findings 10, 15). Lowest leverage; locality
   within each part is already good.

Gaps: static review only, no device/host run, no code executed, no
crafted-config PoC (sizes computed from caps/struct sizes); Linux
consequences traced through padd/Router/LaunchWatch sources at the
same commit, not executed; dedupe by report text.
