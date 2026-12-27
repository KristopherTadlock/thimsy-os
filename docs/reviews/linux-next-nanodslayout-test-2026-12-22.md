# Adversarial review: `nano/test/unit/NanoDsLayout_test.cpp`

Queue base `373eaef6` (2,049 lines, 67 tests). Current `linux-next`
`54a8247f` is byte-identical for this file, `NanoDsLayout.h`, and
`NanoDsLayout.cpp` (verified on the laptop review worktree); PR #164
(`af0ddc04`, DraStic-wrapper removal) touches neither the test nor its
subjects (sha256-identical). Review only; no fixes.

Dedupe: the `NanoDsLayout.cpp` review earlier today already filed
finding 12 (test false confidence: write counter blind to
choices/sidecar, symlink-following fake with no error injection,
broken-`layouts.json` guard scope, self-referential oracles,
no adversarial parser cases) and noted generic silent-skip /
helper-duplication items G04/G11 already on PR #160. Below is what is
new or materially more specific than that; production findings are
cited as F1–F13 from that review, not re-raised.

Run evidence: extracted at base and built with
`g++ -std=c++17 -fsanitize=address,undefined` against the production
TU — 67/67 passed, sanitizer-clean. One mutation run (finding 2).

## How it runs (checked)

It genuinely runs in CI, three times, always against the production
TU: host Makefile `check-unit`/`check-unit-0`
(`nano/build/unit-closure.txt:116`, ASan+UBSan, `-Werror`), CMake/CTest
(`nano/CMakeLists.txt:569`, sanitizers default on), and the Python
harness `tests/unit/test_ds_layouts.py:295-310`. No `GTEST_SKIP`,
`DISABLED_`, or env gating in the file; the one golden fixture fails
loudly if absent. The odd one out is the Python harness: it extracts
the test and helpers **from the thimsy patch text** and compiles with
plain `g++` — no sanitizers — asserting only ≥40 cases and all `[ OK ]`.
So the patch-shipped copy gets the weakest check, and a case count
regression from 67 to 41 would pass it. (The two sanitized builds
would still catch a compile break; the count floor is the gap.)

## Architecture verdict

The suite is genuinely strong on the axis it chose: geometry
(18 sizes × 5 profiles × swap × both consoles, invariants + goldens)
and happy-path ownership/stand-down for all three apps, with
byte-for-byte preservation of user layout entries and cross-size
card-copy recognition pinned. It is almost entirely blind on the
other axis: failure. Every production finding F1–F11 and F13 would
pass green today, several tests stop exactly one launch short of the
bug, and the fake `Io` cannot express the failures that matter most.
`run()` outcomes are uneven (`kWritten`×51, `kKept`×19,
`kUnchanged`×18, `kRunning`/`kFailed`/`kNotDs`×1 each);
`Result::written` is never asserted anywhere, so the relabel contract
is unverified; the Apply glue (`beforeLaunch` lock/timeout/relabel),
menu-row gating, and the firmware places seam are untested at any
level, while the Linux seam is covered separately in
`emulators_test.cpp` — this file hand-simulates Linux places instead
(`:1524-1550`), duplicating platform decisions in the shared test.

## Findings (new / materially extended only)

### Medium-high

1. **`testIo` actively lies about failure, so whole failure classes
   are unreachable** (`:62-92`; extends F12). `read` returns `true`
   with `""` when `stat` succeeds but the file is unreadable — the
   exact distinction F1 (unreadable treated as absent, then
   overwritten) turns on, and the fake cannot express it. `write`
   truncates in place, follows symlinks, and returns 0 even if the
   stream failed; `create` truncates an existing file instead of
   failing; `mkdirs` treats `EEXIST` as success even when the
   component is a regular file (real Linux Io returns `ENOTDIR`).
   No `EACCES`/`ENOSPC`/`EROFS` injection exists, so F1, F2 (fixed
   `.nanotmp`, unlocked choices RMW — no concurrency, mode-0600,
   symlink, or leftover-temp assertion anywhere), and F7 (partial
   failure spends the explicit pick; prefs written before the layouts
   merge) are invisible by construction. The broken-`layouts.json`
   guard (`:1356-1358`) still asserts only that file is unchanged,
   not what prefs/choices/sidecar already did.

2. **No golden for any persistent on-disk identifier; a consistent
   rename passes everything.** Layout ids are only compared against
   production's own `melonLayoutId`/`isMelonThimsyId`/`melonIdProfile`
   (`:437-471`, `:1958-1972`), names against `profileLabel`, and the
   choices file only round-trips through production's own serializer
   (`:317-333`; the game entry created at `:320` is never asserted
   after parsing back). Mutation-verified: changing the Thimsy UUID
   prefix in `melonId` (`9000`→`9001`, all 12 persistent layout ids)
   passes 67/67 — on a device that orphans every owned/kept record
   and every user's `input_layout_id`/cycle list. Same shape for
   `profileId` strings: renaming `"stacked_bl"` in the file format is
   undetectable. The Java-hash vectors (`:971-1007`) are real
   independent goldens — the exception that shows what the ids lack.

3. **Every "user changed an extra key" test stops after exactly one
   launch** — the one launch F3 gets right. Melon shader
   (`:1394-1396`), melon cycle list (`:1446-1448`), Azahar cycle list
   (`:1679-1681`), Azahar beside-keys (`:1926-1928`): mutate, run
   once, assert kept, never run the second launch where the ownership
   record has forgotten the change and Nano reimposes its value. A
   two-launch assertion in any one would have caught F3. Same
   one-step shape for F4: edited Thimsy entry + explicit re-pick is
   never run (merge test `:717` keeps the edit with no pick;
   `:1311` picks after changing the prefs id, not entry geometry),
   and SeedlessDS/Azahar `kKept` → pick → rewritten is untested.

4. **Fixtures are generated by the code under test, so parser/writer
   shared bugs cancel.** `World` (`:1228-1273`) seeds prefs via
   production `emptyPrefs()`; every simulated app/user write uses
   production `prefSet`/`iniSet`. There is no captured real file from
   any of the three apps — no Android prefs with other keys/ordering,
   no full Azahar `config.ini`, no Gson-emitted `layouts.json`
   (nested reordering, int→double fields, unicode escapes untested).
   The SeedlessDS golden fixture is likewise self-generated (values
   "as Nano writes it", rects via production `solve`), two sizes,
   never Dual: it catches change, not correctness against
   SeedlessDS 1.0.1. This is the mechanism behind F5/F6 having zero
   coverage: prefs/INI tests (`:741`, `:769`, `:1208`) use only the
   exact format production writes — no minified file, duplicates,
   attribute order, numeric entities, or wrong-typed pref.

### Medium

5. **Helper oracles erase the distinctions the bugs live in.**
   `World::pref` (`:1264-1268`) discards `prefGet`'s found flag and
   type, so missing == empty and int == string == set in every run
   assertion — F6 cannot be seen through it. `iniGet` assertions
   ignore `found`, so erased vs present-but-empty (F8's
   restore-writes-empty) is indistinguishable; shader-off checks
   assert one key, not the preset/filter keys. `std::map` key maps
   (`:866`, `:953`, `:1039-1043`) last-win duplicates and
   default-insert `""` for missing. `slurp` missing == empty makes
   the `npos` check at `:1439` pass if `layouts.json` was deleted
   outright; the notes loop at `:1818` passes vacuously if empty.
   Fixture setup results are unchecked; if `mkdtemp` fails, paths
   become `/choices.json` at filesystem root.

6. **Silent-skip loops and first-match oracles.**
   `TheProportionMatchesItsOwnLayout` `continue`s on Custom
   (`:1060`) with no checked-case count: a regression making every
   big+little plan Custom passes vacuously; it asserts `t.x/y/w`,
   `b.x/y/h` but never `t.h`/`b.w` (F12), tolerance ~10 px at 4K.
   `screensAt` (`:488-500`) returns the first variant matching a
   uiSize, so duplicate/missing variants balance out unchecked;
   dual-variant rects are never checked beyond component names.
   `appLookup` (`:546-574`) decides identity via production
   `entryHash` — a hash ignoring a field the app compares passes
   here while WatermelonDS would miss. `melonEntryValid` is only ever
   asserted true on production's own output (`:437,440`); no negative
   case, no zero-variant entry (F13).

7. **Mode transitions tested in one direction only.** Dual is entered
   for all three apps but, melon cycle list aside, never exited in a
   run test; Custom→preset and portrait→landscape likewise never.
   That is exactly F8 (stale `enable_secondary_display`, SeedlessDS
   alignment/fill/border, `custom_*`, `portrait_layout_option`).
   Restore-with-pre-existing-user-value for extras is also untested:
   no user's own `video_filtering`, no absent `graphics_api`, no
   SeedlessDS `_CurrentFx` user change at all.

8. **Choices-file adversarial surface is one invalid input.**
   `parseChoices("[1]")` (`:332`) is the only corrupt case: no
   truncated JSON, wrong types, unknown profile ids, duplicate keys,
   huge `picked` (F9's `1e100` cast UB), low counter vs entry
   `picked`, future `version`/unknown fields dropped on save,
   oversized/unreadable file loaded empty then saved over (F1),
   `saveChoices` failure, mode, or symlink. `TheCycles` asserts only
   length and last element. `knownSizes()` is never called — the test
   hand-copies it (`:21-23`, F12) — so dropping a size from
   production, breaking card-copy recognition for that device, passes.
   `consolePackages`, `seedlessOwnLayout`, `melonCycleValue`,
   `azaharAdopt`, `ranName`, `systemKey` are never called directly.

9. **First-write and attribution gaps mirror F10/F11.** Azahar
   first-run keeps only `layout_option = 5` (`:1683`), never
   preset+proportion+swap. SeedlessDS ctrl protection seeded only via
   `bot_scale` (`:1499-1503`), never `screen_*`/`ext_scale` alone.
   `melonGameLayout` tests codify the filename fallback for an
   unreadable URI but never the sole same-name entry whose URI
   decodes to a concrete different path; no duplicate-URI or
   oversized/newline `layoutId`; stale `melonGames` entry after
   `rom_data.json` deletion untested. `World` always supplies every
   directory, exact versions, shader sources, and a rom path:
   `azaharUser == ""`, missing dirs, corrupt sidecar after writes
   (F7's lost-record stand-down), missing shader source,
   `romPath == ""`, degenerate screens never occur. Geometry never
   tests `autoProfile` with swap, exact Auto ties, or tiny windows.

### Low

10. **Weak assertions and crash-instead-of-fail.**
    `EXPECT_NE(r.ran, Ran::kKept)` (`:1596` et al.) passes on
    `kFailed`/`kNotSetUp`; `EXPECT_FALSE(iniGet(...) == "1")`
    (`:1564`) passes on missing/anything. Conversely unchecked
    `find(...)->` derefs, `arr[0]`, `plan.at(...)`, `r.notes.at(0)`
    (`:1597`), and `std::stod` on a possibly default-inserted `""`
    turn a regression into a crash that takes the rest of the binary
    with it. `TheSizesItCovers` (`:359`) asserts count and second
    element only — four `(720,720)` pairs would pass.

## Refactors, in leverage order

1. Error-injecting fake `Io` matching the production contract
   (no-follow, caps, atomic rename, fail read/write/create/mkdirs at
   chosen points), counting **all** writes including choices/sidecar;
   assert `Result::written`. This one change makes F1/F2/F7 testable.
2. Two-launch assertions after every extra-key user change, plus
   edited-Thimsy-entry + explicit pick (F3/F4) and Dual-exit /
   Custom→preset transitions (F8).
3. Golden pins for persistent identifiers (12 layout ids, profileId
   strings, a literal choices file) and captured real app fixtures
   (Android prefs, Azahar config, Gson layouts) instead of
   production-generated ones.
4. Adversarial prefs/INI/choices fixtures (duplicates, minified,
   wrong type, corrupt/oversized/future-version); consume
   `knownSizes()` instead of copying it; count checked cases in
   skip-loop tests.
5. Raise the Python harness case floor to the real count (or drop
   the patch-extracted duplicate build); assert found/type in
   `World::pref`/`iniGet` helpers.

## Checked and cleared

- Runs in CI three ways against the production TU (above); no silent
  skips, no time/random/network dependence, fresh `mkdtemp` per
  `World`, order-independent, golden fixture fails loudly.
- Geometry invariants + goldens, byte-for-byte user-entry
  preservation (`:684`), edited-vs-owned entry handling (`:717`),
  Azahar R3/L3 adoption incl. unrelated-pick and per-game cases,
  cross-size card-copy recognition, second-run `kUnchanged` for all
  three apps — genuinely asserted, subject to the write-counter
  blind spot (F12).
- Sanitizer-clean under ASan+UBSan as run above; crash risks in
  finding 10 are regression-path only.
- Java-hash vectors incl. astral-plane names are real goldens;
  invalid-UTF-8 input (F13) is the remaining gap there.

Gaps: no device/AOSP run, host Makefile/CMake not run here (direct
g++ build instead), dedupe by report text. Firmware Io behaviour
taken from its source, not executed.
