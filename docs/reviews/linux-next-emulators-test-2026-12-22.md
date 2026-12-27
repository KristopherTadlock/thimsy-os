# Adversarial review: `nano/platform/linux/tests/emulators_test.cpp` (1,243 lines, 49 tests)

Reviewed at queue base `373eaef6`. Current linux-next `975da983` grows it
+167/−23 (49→52 tests): folds `joey64-app` into `joey64`'s `app` entry,
replaces the seam `romSeedWriterOnPlatform` with a definition-driven
`romSeedWriterOnPlatformFor` plus a settings-file⇔writer cross-check
(closing finding 5 below), adds Yaba2 settings-file, `choicesReady`,
`romFoldersReady`, turned-screen DS layout and shared `nanodsl::fileIo`.
It does not change findings 1–4. PR #164 (`remove/drastic-runner`,
`af0ddc04`) touches it −32 lines only: deletes
`DrasticFolderRowsOnlyForTheImagesDrastic` and the `folders` block of
`kDrasticDef`, matching the production removal. Review only, no fixes.

Dedupe: the NanoRomSeed/NanoRomSeed_test reviews (seeding writers, the
dead Joey64 gate), NanoBiosWorker/BiosCatalog (install completeness,
slot naming), NanoDsLayout_test (layout-file semantics), launcher_test
(definition loading in the launcher) and the main adversarial review are
cited where they overlap, not re-raised.

## Verdict

One of the better suites in the tree where it runs: real
`NanoEmuDefs::load` over scratch roots, exact ordered-list assertions
(`:226,270,298`), device-visibility matrices, ordered-default fallbacks
with installed-only gating, strict-shape parser tables with error text
required non-empty (`:855-895,993-1030`), and it genuinely runs in CI
sanitized (Make path: `platform.mk:92-94`, `compat.mk:55`
ASan+UBSan `-fno-sanitize-recover`, `-Wall -Wextra -Werror`, timeout;
`host-tests.yml:76-79`). No `GTEST_SKIP`/`DISABLED_` in the file.
False confidence concentrates in three places: the shipped definition
set is never loaded through the C++ path, the production entry glue is
bypassed by injection, and nothing floors the test count.

## Medium-high

1. **The shipped `mods/emulators/*.json` are never loaded through C++.**
   Every definition is a hand-cut string fixture (`:64-111`, "cut down
   to what these tests read") written to a scratch root. Fixtures
   already diverge from shipped: `kPpssppDef:70` invents
   `devices.not_families:["rk3326"]` (shipped `ppsspp.json` has no
   devices block) and drops `config.main`, `defaults` and the `app`
   launch entry; `kRetroarchDef:72-78` drops `config`, the second
   package and all 33 shipped `defaults`; `kRetroarchDefaults:651-665`
   invents device-specific `gpsp`/`mamearcade` defaults and a `saturn`
   default the shipped file deliberately does not have (Saturn is
   YabaSanshiro 2's, per its notes). The mitigation is a Python
   reimplementation (`linux/tests/test_emulator_defs.py`) that loads the
   shipped JSON and recomputes `image_defaults` in Python — so C++
   `imageDefaultsFor`/`biosLayoutFor`/`applicationsFor` over the real
   17-file set together (default conflicts such as Flycast vs RetroArch
   dreamcast/naomi, slot collisions, first-definition-wins, app-entry
   listing) is never executed, and Python/C++ logic can drift silently
   with both suites green.

2. **Production glue bypassed; one accidental production read.** Tests
   always inject `o.defs`+`o.facts` (`:119-124,186-194`) and call the
   `*For` helpers, so `emulatorDefinitions()` (image+user dirs,
   safe-mode property, `call_once`), `deviceFacts()` (properties),
   `publishAppsListed()` (incl. `THIMSY_BROWSERS_FILE`,
   `sys.thimsy.apps.listed`) and nearly all `nanoseam::` wrappers in
   `EmulatorPaths.cpp` (card-root-from-Volumes, `contentExtensions`,
   `scummvm*`, `retroarchDefault*Dir`, `seedlessDataDir`) have no
   coverage here or elsewhere in `nano/platform/linux/tests/`. A wrong
   default image dir, safe-mode key or card-root wiring passes green.
   Conversely `FailsClosed:150-152` builds `makeEmulators(o)` with
   `defs`/`facts` unset, triggering the process-wide load of the
   **host's** `/usr/share/thimsy/emulators` and user dir plus
   `deviceFacts()` — the exact read `launcher_test.cpp:851` avoids.
   The assertion is host-independent only because the scratch core is
   missing; it still pollutes the `call_once` cache for the process.

3. **No count/skip floor; `GTEST_FILTER` not scrubbed.**
   `platform.mk:147-159` requires only exit 0 and a
   `^[0-9]+ tests, [0-9]+ failed$` line per binary; totals are summed,
   never floored, skipped is not even parsed. The gtest stand-in honors
   `GTEST_FILTER` and counts only selected tests, so
   `GTEST_FILTER=-*`, deleting tests, or `GTEST_SKIP`-ing them yields
   `0 tests, 0 failed`, exit 0. CI does not set the filter today, so
   all 49 run there; nothing guards shrinkage. (Same class as the
   overlay_plane/chords findings; this binary's runner parses even
   less than `compat.mk:174-185`.)

## Medium

4. **All list sorts can be deleted.** In every multi-entry list test,
   filename/load order already equals asserted label order:
   PerAppActions defines retroarch/ppsspp/scummvm/drastic and expects
   drastic/ppsspp/retroarch (`:216-234`, load order is alphabetical by
   file); Applications `a-tool` before `portmaster-gui` (`:253-273`);
   standalones flycast/ppsspp/scummvm (`:275-299`). Deleting any of
   the three sorts, or sorting by id/package instead of label, passes.
   No fixture has label order ≠ file/id order, and duplicate labels
   (two "Joey64"/"PortMaster" definitions — the shipped shape) are
   never listed together.

5. **Writer-list inconsistency encoded, not caught (base; fixed at
   tip).** `romSeedSettingsFileFor` returns Joey64's DataStore
   (`:557-559`) but the hardcoded `romSeedWriterOnPlatform` list omits
   `com.joeysretro.joey64`, and
   `RomSeedWriterOnPlatform.RetroArchFlycastAndPpssppOnly:578-586`
   cross-checks neither list against the other (Joey64 on neither
   side). This is the test-side half of the dead-Joey64-seeding HIGH
   from the NanoRomSeed_test review; tip's cross-check closes it.

6. **Process-global state inherited across tests.** `Browsers…:320`
   and `RomSeedReady:1035-1037` call `nanocompat::init` and install a
   global platform; the comment "Last in this file: it installs the
   platform" (`:1031`) is stale — SeedlessDS tests follow (`:1097+`).
   Harmless today only because later tests use `*For` helpers; any
   future test touching a seam wrapper silently inherits this
   platform, property store (`sys.boot_completed=0` left set,
   browsers generation left at 9) and Volumes-less state. Test order
   is load-bearing and unasserted.

7. **Browser-list publishing is single-entry happy path.**
   `publishBrowserList` is tested with one browser and with none
   (`:345-355`): no multiple browsers (order/dedupe), no label/package
   containing `|` or newline (the `package|label|component` line format
   is parsed by Nano — a user definition's name is free text), no
   unwritable path (return value, generation bump on failure), no
   non-numeric/overflowing generation property. `browsers()` itself:
   one browser definition, no device-hidden browser, no user-origin
   browser, no duplicate-id shadowing.

8. **Branch gaps in otherwise exact tests.**
   `catalogAppReady(pkg, true)` — the in-package-list branch — is
   never called (`:629-638` passes only `false`);
   `ImageDefaultsAreReadOnce:845-853` asserts only size, not content,
   and never that a *changed* (not deleted) definition is ignored;
   `coreInstalled` accepts any non-empty regular file (fixtures write
   `\x7fELF` but nothing checks magic — a truncated/garbage `.so`
   counts installed; symlink-to-file, unreadable file and
   case-variant names untested); `parseImageDefaults`/
   `parseCoreOptions` caps (`kMaxImageDefaults`, entry/option limits),
   duplicate systems/keys and non-object `devices` are absent from
   the bad tables; `seedlessPrefsVersion` overflow/negative/leading
   `+` untested (`:1145-1154`).

9. **`NanoBiosWorker.cpp` is not linked** — header only (`:41`) for
   `Layout`/manifest constants. `biosLayoutFor` output is asserted as
   strings, never fed to the worker that consumes it, so a layout the
   worker would reject (slot dir outside `allowedRoots`, manifest dir
   unwritable shape) passes. Several linked TUs (ControlKeys,
   ShellGate, GamePause, NanoLaunchCommit, NanoPkgList,
   NanoOwnedFiles) are link-satisfiers only, which inflates any
   coverage reading of this binary.

## Medium-low / low

- Load errors asserted empty at only 4 of 16 `load()` call sites
  (`:380,462,490,1103`); elsewhere a refused fixture would surface
  only indirectly. Positive counterparts exist in the main paths, so
  this is diagnosability, not vacuity.
- `bySystem:681-687` uses `EXPECT_` inside a helper and tests then
  index `d["x"]`, default-constructing missing systems — failures
  read as empty-core mismatches rather than missing defaults.
- `DsLayoutPlacesForSeedlessDs:1209-1212` asserts written XML by
  substring (`sharp_bilinear`, `top_scale`) — the shared step's own
  suite owns content; here it proves only that *something* was
  written through the plain Io.
- `PlainFileIoKeepsModesAndFollowsNoLink:1224-1243`: write-through
  symlink not attempted (only read/create), `mkdirs` through a
  symlinked parent and `isDir` on a symlink untested — the link
  refusal is half-pinned.
- Fixture programs are `#!/bin/sh` scripts chmodded 0755; a
  non-executable program file, a directory at the program path, and
  argv[0]-relative programs are untested shapes of "installed".
- Make-only registration: the CMake `NANO_BUILD_TESTS` build compiles
  production `nano_platform_linux` unsanitized and never builds this
  test, so a CMake-only source-list drift (a TU dropped from
  `nano/CMakeLists.txt`) is caught by neither path's test run.

## Checked / cleared

- Genuinely in CI on push/PR to linux-next (paths include `nano/**`,
  `mods/**`), sanitized, `-Werror`, timeout-bounded; guard refusal
  fails the mode rather than skipping.
- Exact ordered assertions for pad-action apps, applications,
  platform systems, core options (incl. first-entry-wins merge) and
  browser line format + generation bump.
- Device visibility (families/not_families/min_ram, unknown family
  hides nothing, unknown RAM disables RAM rule), safe mode,
  user-vs-image origin for defaults/core-hiding/core-options, and
  installed-only default fallbacks in both directions
  (core→standalone, standalone→core preference, device-specific
  still wins, specific-missing falls to plain).
- Parser bad-shape tables require non-empty error text; rom-seed
  settings-file containment (`..`, `//`, outside home, wrong name)
  and Joey64 DataStore path rules are pinned both ways.
- `romSeedReady` state machine walked step by step incl. deferred
  scan gating and mounted-but-not-showing.

## Refactors, leverage order

1. Load the shipped `mods/emulators/` set through C++ in one test
   (scratch root populated from the repo files, all programs/cores
   stubbed installed) and assert the composed defaults/applications/
   bios layout per device family; keep Python schema checks, drop the
   Python `image_defaults` reimplementation or pin it against the C++
   output.
2. Floor the platform.mk runner (expected count per binary, parse
   skipped, scrub `GTEST_FILTER`/`GTEST_SHARD_INDEX` in the run env).
3. Cover the glue: `emulatorDefinitions`/`deviceFacts`/
   `publishAppsListed` with injected dirs/props, and remove the
   accidental host read in `FailsClosed` by injecting empty defs.
4. Sort fixtures with label order ≠ file/id order and duplicate
   labels; multi-browser publish with hostile label text.
5. Restore `RomSeedReady` to last (or uninstall the platform/store)
   and assert order independence by shuffling in CI once.

## Gaps

Static review plus wiring/CI tracing; no local build/run of this
binary was performed for this review, mutation escapes are by
reading, dedupe is by prior report text. No device run.

## Addendum (second review pass)

Additional escapes/drift from a parallel test-quality pass, same base:

- **Empty browser publish never re-read** (`:352-354`): only the
  generation bump to 9 is checked; leaving the previous
  `emu:cog|...` line in place while bumping passes.
- **Default priority tiers never crossed:** specific-vs-plain is
  tested within RetroArch and RetroArch-vs-standalone with both
  plain, but not specific-standalone vs plain-RetroArch — swapping
  those precedence tiers passes. Also untested in `imageDefaultsFor`:
  empty/directory core file (its own stat branch), malformed
  `defaults` beside a good definition, empty `devices:{}` specific
  default, `not_families` inside a default/core-options block.
  `bySystem` discards output order; only NES/PSP assert
  package/coreSo/intent emptiness, other picks could carry both.
- **Core-options merging single-definition/single-core only**
  (`:956-991`): deleting cross-definition dedup/first-value-wins,
  dropping a second named core, or reversing multi-core order passes.
  Empty core `.so`, empty/malformed `corename` untested; parser bad
  table lacks `"options":{}` (production accepts it despite the
  header's "entry with no options" refusal); `c[0].options[0]:978`
  has no options-size assert.
- **BIOS layout reuse/staleness:** slot assertions use `operator[]`
  with no `slotDirs.size()` check (`:387-394`), extra slots pass;
  reused `Layout` objects overwrite the same slot (`:483-499`,
  `:1097-1113`), so deleting `slotDirs.clear()`/ScummVM clearing
  passes. Duplicate-slot first-wins, `{card}` with no card and no
  `no_card_dir`, hidden-definition slots untested.
- **Beetle PSX HW fixture is opposite shipped behaviour:** fixture
  hides only h700 and invents a `hardware`/`bios_skip` fallback
  (`:945-954`), asserting sm8250/unknown get hardware (`:974-979`);
  shipped hides h700/rk3326/rk3566 with one software-renderer entry,
  sm8250/unknown get no core options. DoubleCherryGB likewise
  invents `not_families:["tst"]` (shipped: never hidden); ports
  defaults fixture drifts name/argv to `Ports`/`/bin/bash`.
- **DS places "left alone" not asserted:** not-installed/other-package
  check only `io.read` false (`:1167-1178`), no sentinel prefill, so
  partial mutation before bailing passes; stale
  `melonVersion`/`melonShader`/`azaharShader` never asserted;
  seedless data-dir test comments "user definition" but writes to
  the image dir (`:1136-1142`).
- **Plain-file IO mode test masks `fchmod` deletion:** preserving
  0600 (`:1230-1237`) is what umask already gives; 0666/0777
  preservation, new-file mode, write-through-symlink, >16 MiB/FIFO/
  directory reads, `mkdirs` over a file untested.
- **Playlist/list details:** `shortName == "PM"` never asserted
  (`:301-314`); multiple port definitions, multi-extension joining,
  empty name→id, hidden/user port, and name-empty→id / user-origin
  entries for pad/apps/browsers lists untested.
  `romSeedPlainFoldersFor` false-checked for Flycast only with no
  Flycast definition present (`:566-567`); writer-on-platform
  negatives omit Joey64/ScummVM/SeedlessDS/`com.retroarch`.
