# Adversarial review: `nano/test/unit/NanoButtonMap_test.cpp`

Reviewed at queue base `373eaef6` (1,453 lines, 45 tests). Current
linux-next `975da983` grows it +37 lines / a 46th test
(`ButtonMapBrowser.RowsNameThePositionsPaddReads`, `browserState`
`always` asserts) and changes production `browserState`/`ReaderPaths`
plus moving `parseHex`/`parseDeviceId` into the header; it fixes none
of the findings below. PR #164 (`af0ddc04`, branched from base)
removes the drastic-nano expectations (35 lines changed, still 45
tests) with no textual overlap with the tip delta. Review only — no
fixes.

Run evidence: compiled the single program in `/tmp` from a
`git archive 373eaef6` extract (closure from
`nano/build/unit-closure.txt`, compat shims + gtest stand-in, no
ASan; the host Makefile refused on its memory floor) against repo
fixtures + repo `nano/ps3xmb` overlay: **45 tests, 41 passed,
4 skipped, 0 failed**. With `THIMSY_DIR=<archive root>`: 43 passed,
1 skipped, 1 failed (`EveryShippedSystemHasAMap:1066`, pico8 player
missing — it needs the composed tree *and* the env var).

## Verdict

Strong on the Cube pad model, trigger axes, Android-package context
resolution, and chord rows; weak-to-absent exactly where the prior
`NanoButtonMap.cpp` / `NanoMenuButtonMap.cpp` findings live: Linux
platform glue, loader failure, shipped-data drift, and hostile/edge
inputs. Wiring is genuinely good — it runs four times per CI host job
(two Python builds in `quick`, host Makefile `check-unit` with
ASan+UBSan, CMake/CTest) — but the four drift guards skip in every
one of those executions, layout/golden never run in CI at all, and
no harness asserts a count or skip floor for this program.

## High

1. **The four drift-guard tests skip in every CI execution.**
   `EveryShippedCoreHasATable` (`:888-894`),
   `EveryPerGameCoreHasAnArcadeTable` (`:915-921`),
   `EveryShippedSystemHasAMap` (`:945-965`), and
   `CoversEveryCaseOfBrowserModeOnButton` (`:1107-1115`) look for
   the build repo only via `$THIMSY_DIR`/`$HOME/thimsy` and
   BrowserMode only via `$ANDROID_BUILD_TOP`. Nothing sets either
   variable (workflow, `tests/run.sh`, Makefile `UNIT_ENV`, CMake,
   Python), and the CI checkout is not `~/thimsy` — even though
   `mods/retroarch-cores.txt`, `mods/nano-systems.txt`,
   `mods/hotkeys/`, and `mods/buttonmap-arcade/` are in this repo.
   These are the only guards that every shipped core/system/profile
   has a map and that `browser.json` tracks gammapad; 41/45 run in
   CI and the stand-in counts skip as pass. A developer with a
   stale `~/thimsy` runs a different suite than CI. The fix is one
   env var wired to the checkout (Python also needs `mods/`
   extracted; its `BMAPCORE_DATA` omits daijishou, so that test
   would skip there regardless). Even when run, the BrowserMode
   check is substring-grade: only `case BTN_…` in `onButton` is
   collected, the reverse check searches the whole file (a comment
   satisfies it), chord pairing/order is lost by splitting on `+`
   (`:1107-1139`).

2. **`NanoMenuButtonMap.cpp` has no compiled test, so the Linux
   virtual-pad finding passes green.** The TU is in the main binary
   only (`nano/Android.bp:193`), in no unit closure; Python tests
   reference it as text. `gamepadState()`, `padSpecs()` cache,
   `bmapLoadAssets`, context assembly, edit mode are all
   unexecuted. `running` comes solely from
   `init.svc.gammapad == "running"` (`NanoButtonMap.cpp:1504`),
   which nothing on Linux sets; this suite manually sets the
   Android property (`:237`) and asserts the virtual-pad model, so
   it passes while on Linux the Thimsy Gamepad is treated as a
   generic pad, merge never collapses players, and browser rows
   grey out. No test drives Linux seam values into
   `gamepadStateFrom`/`padModelFor`.

## Medium-high

3. **Layout/golden + `NanoButtonMapNav.cpp`/`NanoButtonMapArt.cpp`
   have zero CI coverage.** `gammaos_nano_buttonmap_tests`
   (`nano/Android.bp:1071`) and `nano_buttonmap_golden_test`
   (`:1144`) are Soong-only; no AOSP in CI. Nav/Art appear in no
   unit closure and no Python helper list — CI merely compiles
   them into the Linux program. The known-failing
   `ButtonsByPositionThroughThePadModel` and the red-if-run golden
   suite (172 hashes / 200 frames, from the Art review) cannot
   fail a PR. The golden script is fail-closed when run but never
   checks stale golden lines for deleted scenes.

4. **Stale PortMaster hijack: zero coverage here, and the readers
   suite encodes the behaviour.** The over-game branch
   (`NanoButtonMap.cpp:861-870`) returns the port without checking
   `fgPkg == launchApp`, unlike the standalone guard
   (`:901-915`, tested at `:707`). This file never sets
   `portsSystem`; `NanoButtonMapReaders_test.cpp:3855` sets no
   `fgPkg` in the over-game case and expects `portmaster`, so the
   existing test stays green with the hijack and would need
   changing to catch it.

5. **Loader partial-success is asserted, not challenged; cache
   poisoning untestable here.** `loadCatalog` returns true if only
   controllers JSON is an object, missing/malformed
   retropad/browser silently empty (`NanoButtonMap.cpp:615-724`);
   `:851` encodes it: `EXPECT_TRUE(loadCatalog("{}", "{\"cores\":5}",
   "[]", &bad))`, with no check that `bad` is reset.
   `loadCatalogFrom` ignores read failure for two of three files;
   `loadPadSpecsFrom` has zero direct tests anywhere,
   `padSpecsFromJson` only three trivial cases in the Nano sibling.
   The process-life caches (`NanoMenuButtonMap.cpp:135-138,384-403`,
   `catLoaded = true` unconditionally after a failed/partial load,
   `/data` override shadowing complete `/system`) have no test for
   missing/malformed each file, partial shadowing, or recovery
   after the file appears. The `catalog()` helper (`:43-54`) only
   `EXPECT_TRUE`s the load, inside a static initializer, caching
   an empty catalog for all later tests on failure.

## Medium

6. **No count/skip floor.** Python asserts only `\d+ tests,
   0 failed` plus 5+6 named OKs (`tests/unit/test_nano_units.py:340,
   509-540`) — unlike the readers' ≥70 floor (`:473`). The host
   Makefile totals but fails only on nonzero exit/missing summary;
   CTest is unchecked. Deleting or `GTEST_SKIP`-ing up to ~34 of
   45 tests passes every harness. Omission outside CI's exact deps
   is also green: `check-unit-0` excludes this program
   (openssl/zlib/@ps3xmb needs), CMake `SKIP`/`DISABLED` without
   deps/`NANO_DATA`, Python header skips — all printed, none
   failing, so a future workflow change could silently stop
   running it in one harness.

7. **Gammapad transforms and `remapCode` divergence untested.**
   Only `remap_btn` (+swap) is modelled
   (`NanoButtonMap.h:108-122`); `remap_axis`, `combo_map`,
   `axis_btn`, `btn_axis`, `blacklist_pass`, invert have no field,
   reader, or test noting them. `remapCode`
   (`NanoButtonMap.cpp:344-361`, hand-rolled `atoi`) is tested with
   one valid south/east pair and junk not touching south;
   north/west code-space crossing, duplicate `from`, chains,
   `to`=0/≥0x300/negative, `304x:305` trailing junk, hex,
   overflow, and collisions all pass green untested.

8. **`gamepadStateFrom` tested only for `digital_triggers`; three
   bool parsers unpinned.** `:202-245` is an exemplary
   digital-triggers/device-identity matrix, but `running` other
   values, `swap` spellings, `remap` passthrough, `name`, `merge`,
   `hideSource`, vid/pid parse failures, `axisHotkeys` default are
   never asserted. `abxy_swap` whitelist (`1/true/y/yes/on`,
   `NanoButtonMap.cpp:1506`) vs `NanoAbxy.h:65` int parse diverge
   on `"2"`/`"-1"`/`"0x1"`; `chordRows` treats `"false"`/`"00"`/
   `"off"` as on (`:1404,1429,1443`) and tests only ever set
   `"0"`. Masking conjunctions: `:230` `id.keys == (g.l2Key &&
   g.r2Key)` passes with exactly one trigger key set.

9. **vid:pid identity collisions and shipped axes by size only.**
   Matching never consults name/descriptor
   (`NanoButtonMap.cpp:1520-1535,1674-1683`). Untested: real Xbox
   `045e:0b13` while gammapad runs (modelled as built-in),
   custom vid/pid colliding with a spec'd pad, two same-model
   pads, vendor-only/product-only ids, empty specs. Shipped
   `pads.json` vs fixture compares buttons but axes only by count
   (`NanoButtonMapNano_test.cpp:126`), never
   `gammapadLinux`/`drawing`/`name`/`motionSensor` — swapping
   shipped axis codes/names passes. `padSpecFromJson` thin:
   `gammapad` branch never taken by any fixture, duplicate/unknown
   phys, invalid vendor, non-array buttons/axes, `axisFromName`
   beyond the Cube's, >1 MiB input all untested; bad-input cases
   (`:87-90`) reuse one `bad` object without checking it's
   untouched.

10. **Self-referential and existence-only assertions.**
    `StandardTableIsWhatSettingButtonReads` (`:368-412`) iterates
    production `kStandardButtons` and asserts table-derived
    functions agree with it — a wrong evdev/keycode/name *in the
    table* passes; only anchors at `:405-408` pin absolute
    values. `firstPhys` (`:70-73`) discards all but the first
    mapping, so a spurious second `Phys` escapes everywhere;
    face-button asserts check `.code`, never `.kind`.
    `RetropadAnchorsExist` (`:853-885`) iterates whatever the
    catalog contains (deleting a core/system/map escapes; floor
    only ≥30 cores), skips non-`anchorLike` values (typo'd anchor
    passes), and never anchor-checks the 5 non-`@system` variants.
    Row `has()` helpers assert existence, never exact
    set/order/duplicates; several negative loops are vacuous if
    rows come back empty (`:278-281,1209-1210,1359,1363`), and
    `:1206` dereferences `byAction["Enter"]` with no count assert.
    `ListedOnceAndNonEmpty` (`:1382-1391`) proves no
    duplicates/empties, not completeness.

11. **Fake profiles drift; hostile inputs thin.**
    `profiles()` (`:504-514`) hand-copies 7 of 17 shipped
    `mods/hotkeys/*.json` profiles; the only real-profile test is
    the skipping `EveryShippedSystemHasAMap`, whose own parser
    silently drops unparseable files (`:952-961,1044-1047`),
    asserts only existence-level facts per system, and
    `ASSERT`s inside loops so first failure masks the rest
    (observed with pico8). `quickMenuMapRow`'s browser-list
    parameter is always `""`. `parseContentHistory`
    (`NanoButtonMap.cpp:947-963`, full DOM of up to 8 MiB for
    `items[0]`) is tested with five benign inputs; nested/oversize
    DOM blowup, non-array `items`, missing `path` returning true
    with empty path, duplicate keys, BOM untested, and the valid
    entry's `path`/`corePath` never directly asserted.
    `translate` has exactly two calls (`:1445-1453`); the
    translation-order claim is untested here, recursion depth on
    long composed strings unbounded and untested.
    `collapseGroup` discard semantics (differing note/keys/dim
    across four same-label directions silently dropped,
    `NanoButtonMap.cpp:1078-1090`) untested even counting the
    readers suite. Zero-direct-test API: `physFromId`,
    `physIsDpad/LStick/RStick`, `keycodeName`, `keyboardKeyText`,
    `knownSystem`, `coreSystem`, `loadPadSpecsFrom`.
    `slurp` (`:37-42`) never checks the file opened; missing
    fixtures become `""` and abort via `.at()` downstream.

## Checked / cleared

- Absolute hard-coded expectations where it matters: face-button
  keycode/evdev tables across gammapad off/on/swap with labels
  (`:96-121`), remap-after-swap, axes-only virtual triggers
  incl. one-sided, the `digital_triggers` property matrix
  mirroring gammapad's `GetIntProperty` semantics (`:202-245`).
- Context resolution is genuinely adversarial: stale launch
  records per-app (`:707-748`), catalog-made systems incl.
  no-reader notes, labels-key agreement across
  menu/running/history spellings, combo-over-game suppression.
- Catalog guards that do run are strong: exact drawing count 54,
  alias resolution, anchor existence for base + `@system` maps,
  arcade panel anchors cross-checked against actual SVG ids
  (`:1395-1424`).
- Registration is ratcheted: `[test-unit]` ≡ Soong glob and
  closure currency are checked by `tests/run.sh nano`, so silently
  deregistering the file would fail. Sanitizers (ASan+UBSan, leak
  detection, UBSan halt) in Makefile/CMake/Soong; only the Python
  builds are unsanitized, and they duplicate rather than extend
  coverage.
- Sibling suites genuinely cover some thin areas (translate
  basics, `takeButton`, `menuContextInputs`, `launchStateFrom`,
  reader `build()` rows) — deduped above; only gaps where the
  specific prior finding still passes are flagged.

## Refactors, in leverage order

1. Wire `THIMSY_DIR` to the checkout (and extract `mods/` for
   Python) so the four drift guards run in CI; fail instead of
   skip when the tree is present but data is missing.
2. A compiled test (or seam extraction) for
   `NanoMenuButtonMap.cpp` state assembly, including Linux
   virtual-pad signalling into `gamepadStateFrom`/`padModelFor`.
3. Count/skip floor for this program in Python/Makefile/CTest,
   following the readers' ≥70 precedent.
4. Bring layout/golden (or at least Nav/Art unit coverage) into a
   host harness; check stale golden lines.
5. Loader partial-failure + cache-retry cases; stale-PortMaster
   and transform/`remapCode` tables; `gamepadStateFrom`
   full-field/bool-spelling table; shipped-axes field comparison;
   absolute anchors for `kStandardButtons`.

## Gaps

Static review plus the single-program run above; no ASan run, no
composed-`NANO_DATA` run, no device/AOSP/Soong run, no mutation
execution (escapes are by reading). Dedupe by prior report text.
