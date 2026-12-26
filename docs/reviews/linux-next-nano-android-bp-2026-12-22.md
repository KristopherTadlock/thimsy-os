# Adversarial review: `nano/Android.bp` (1,241 lines)

Reviewed at queue base `373eaef6`. Current linux-next `975da983` adds
one line only (`NanoDsLayoutIo.cpp` to `gammaos-nano` srcs, after
`:158`); no finding changes. PR #164 (`remove/drastic-runner`,
`af0ddc04`) deletes 88 lines: `NanoMenuDrasticPark.cpp`, the four
DraStic runner sources (`:196-199`), `librcheevos_nano` (`:422-452`)
and `drastic_nano_shared_srcs` (`:806-832`), plus test-list trims —
findings touching those are marked moot-if-merged. Review only, no
fixes.

Method: both halves mechanical. Every module's `srcs`/`src`/`data`
parsed, globs expanded against a base archive extract, combined with
`nano/build/sources.txt` + all 49 `sources.d/*.txt` fragments; the
repo's own `tools/nano-tree/tests/test_nano_sources.py` run (19 tests,
OK); fast-math NaN folding reproduced with gcc; asset globs audited
against `ASSETS.md`/`ASSET-REVIEW.md`/`ATTRIBUTION.md` because most
`prebuilt_etc` trees are base-supplied, not in this repo.

Dedupe: the NanoButtonMapArt review (Soong-only buttonmap suites,
red-if-run), NanoOskLayouts (generator/licence absence), stb_image
(`-ffast-math` compiling context) and the main adversarial review are
cited where they overlap, not re-raised. The known-unlicensed asset
content itself (Rodin, SE sounds, PS3 icons/wave) is documented in
`ASSETS.md`/`plan_remove_unlicensed_files.md`; only the bp-level
mechanism is raised here.

## Verdict

Source-list hygiene is genuinely strong — this is one of the
best-guarded build files in the tree. `gammaos-nano`'s 152 srcs
entries expand to 205 files (151 explicit + 54 from the
`platform/firmware/*.cpp` glob at `:54`); `sources.txt` partitions
them exactly ([core] 136 + [drm] 2 + [firmware] 67, zero overlap,
order preserved), [dropped-linux] ⊂ [firmware], [scrape]/[rescue]/
[test-unit] match their bp targets, and a checker enforces all of
it. No dead C/C++ entry, no duplicate in any module, every top-level
`nano/*.cpp` (154) compiles somewhere, all 36 `required` + 1
`host_required` modules are defined in-file, and every shared/static
lib has a real user. The weaknesses are around that core: whole-
binary `-ffast-math` whose premise the binary itself violates,
licence metadata that declares everything Apache-2.0, asset globs
over an injected tree with no manifest guard, and test targets whose
wiring stops short of presubmit.

## Medium-high

1. **`-ffast-math` is whole-binary, and NaN guards outside NanoJson
   fold away — verified.** `:19-22` puts `-O3 -ffast-math
   -fno-math-errno -fno-trapping-math` on all ~205 TUs including the
   `platform/firmware/*.cpp` glob, justified at `:14-17` by
   "NanoMenu has no IEEE float correctness requirements." The binary
   as built contains untrusted-float parsers (ES-DE theme `strtof`,
   ASS/MKV subtitle floats, shader params, stb_image impl). The
   authors knew the hazard for JSON (`NanoJson.h:27-37` bit-tests;
   the fastmath test target `:948-956`) but three other
   self-comparison NaN guards in the same binary were missed:
   `shade/GlobalShaderModel.h:156` `gs_finite(v){ return v==v &&
   v-v==0.0f; }` (in via `NanoMenuPS3Menu.cpp:50`,
   `NanoMenuVideo.cpp:19`; gates shader-float parsing and override
   validation), `NanoButtonMapReaders.cpp:4504,4515` `if (d != d)
   return false;` in `yabaGetInt` — folds, so `"nan"` via `strtod`
   reaches `(int)d` at `:4522`, the UB float-cast-overflow the
   adjacent comment says it guards against — and
   `NanoMenuMusic.cpp:1180` `!(sec == sec)`, NaN/huge `sec` reaching
   `(int)sec` (reachability weaker; durations are int64 µs).
   Reproduced: `gs_finite` returns 0 for inf/nan/1e999 at `-O2`, 1
   for all three at `-O3 -ffast-math`. No test compiles any of these
   TUs with fast-math; the only fastmath target is NanoJson.
   `-fno-signed-zeros`/associative-math also ride along for the EQ
   DSP and globe/clock trig, and `NanoMenuPS3Bg.cpp:479`
   deliberately *produces* `NAN`/`INFINITY` from f16 wave data into
   code compiled assuming they don't exist. Mitigating: static libs
   (`liba52_nano`, `libnanosvg_nano`, `libtinyxml2`, `libcurl`,
   `libgammaos_sharecfg`) are separate modules and do not inherit
   the cflags — nanosvg's `isnan` and the share-password crypto are
   safe, and ThinLTO (`:42-44`) preserves per-function flags. The
   exposure is the binary's own TUs plus header-only code inlined
   into them. Fix shape: scope fast-math to the render TUs that
   want it (or `-fno-finite-math-only` binary-wide), and add a
   fastmath test target covering the guard TUs, not just NanoJson.

## Medium

2. **Licence metadata declares everything Apache-2.0, including
   GPL/MIT/zlib/OFL/CC modules.** `:2`
   `default_applicable_licenses: ["frameworks_base_license"]` is the
   only licence declaration in the file — and, by grep, in any `.bp`
   in the repo. It therefore covers `liba52_nano` (GPL-2+,
   `liba52/COPYING`, comment `:351`), `librcheevos_nano` (MIT,
   `rcheevos/LICENSE`, `:422`; moot if #164 merges),
   `libnanosvg_nano` (zlib, `:388`), `nano_xmb_controllers{,_svg}` +
   `nano_bootscreen` (CC BY-NC 4.0 per `ATTRIBUTION.md`), OFL fonts
   in `nano_xmb_fonts`/`nano_xmb_nds`, MIT ES-DE icons and Daijishou
   JSON, CC BY 4.0 RetroArch icons. Worst case is `gammaos-nano`
   itself: `nano/NOTICE` states a binary built with `NanoOskKanji.h`
   (GPL-2+ SKK table, in via `NanoOsk.cpp`) and liba52 "is a
   combination distributed under the GPL's terms" — Soong will still
   record/report it as Apache-2.0 in generated NOTICE/compliance
   output. Related: no licence *texts* ship via any `prebuilt_etc`
   except `ps3xmb/controllers/LICENSE` (`:787-794`); the OFL texts
   for Font Awesome 4.7 and Rounded M+ (`dsvecnum.ttf`) and the MIT
   notices for ES-DE/Daijishou assets don't ship through this file
   (Barlow-OFL is installed by `mods/50-nano.sh`, so the project
   does do this elsewhere).

3. **Asset globs over the injected base tree have no manifest/count
   guard; explicit-list discipline is inconsistent.** The authors
   know the pattern — audio is an explicit list "not globbed: the
   folder also holds upstream boot-intro sounds" (`:607-608`), nds
   excludes `dsvec.ttf`/`hs_triangle.png` by listing (`:754-759`),
   i18n is listed (`:699-724`). But fonts/icons/wave/gradients/
   normalmaps/glass/textures/audioplayer/videoplayer/canyon/
   photoviewer/backgrounds/globe/icons_retroarch/icons_ui/
   daijishou/buttonmap/controllers_svg/esde_* are bare globs
   (`:538-798`) over directories that don't exist in this repo.
   Anything the GammaOS base adds upstream ships silently:
   `ps3xmb/fonts/*.ttf` already ships the unused, unlicensed
   `ps3-rodin-bold/light.ttf` and the original Akrobat files
   (`ASSET-REVIEW.md:71` says "drop them from the glob" — still a
   glob at this rev; `mods/50-nano.sh` overwrites Akrobat in-image,
   so a build path that skips the mod ships Fontfabric's font).
   Comments assert counts nothing enforces ("849 icons" `:728`,
   "119 platforms, ~917 players" `:765`), and `ps3xmb/nds/nds_*`
   (`:758`) re-opens the door the explicit list was closing — any
   future `nds_*.ttf/png` in the base ships, licence unchecked.
   The exclusion lists are the only thing between the base tree and
   the image, with no check.

4. **Three e2e test targets are defined but in no presubmit list,
   and their prod lists are a third hand copy.**
   `gammaos_nano_filejob_tests` (`:984`),
   `gammaos_nano_rescue_e2e_tests` (`:1007`) and
   `gammaos_nano_bios_e2e_tests` (`:1018`) inherit `general-tests` +
   ASan/UBSan from `gammaos_nano_test_defaults` (`:839-855`) but are
   absent from `nano/TEST_MAPPING` presubmit (7 entries) and from
   `test/README.md`'s table — despite the README's "the host tests
   are in TEST_MAPPING presubmit." The same tests run in CI only
   through separately hand-maintained prod lists in
   `tests/unit/test_nano_units.py` (`MULTI["filejob"]`,
   `MULTI["biosworker"]`) and `tests/unit/test_nano_rescue.py:40`,
   and that copy already differs intentionally (the filejob harness
   stubs `NanoI18n`/`NanoJson` that `:989-994` links for real). A
   drift in either copy breaks only the un-run Soong target,
   silently. Currently consistent: biosworker lists match exactly;
   filejob differs only by the documented stubs.

5. **The sources checker covers only some of the bp's source lists;
   the rest can drift silently.** `test_nano_sources.py`
   (`AgainstAndroidBp`) checks the gammaos-nano partition,
   [linux]/[host] vs disk, scrape, rescue and test-unit. It does
   not check `drastic_nano_shared_srcs` ⊂ gammaos-nano (`:808-832`;
   moot if #164 merges), `nano-bootlogo` (`:335`), `nano-buttonmap`
   vs `gammaos_nano_buttonmap_tests` (`:1073` vs `:1114`),
   `nano-seedrng`/`nano-powerwatch` (`:467`/`:475`), the
   archive/filejob/bios/rescue-e2e/buttonmap/fuzz prod lists, or
   the vendored libs. All are currently consistent (verified:
   drastic 22/22 ⊂ gamma; buttonmap binary = test prod + main +
   `NanoI18n.cpp` + `NanoDeviceKeys.cpp`, both commented), but e.g.
   removing `NanoButtonMapNav.cpp` from gammaos-nano (`:189`) while
   drastic/buttonmap still compile it would pass every checker.
   Related: Nav/Art's "(host-tested)" claims (`:189-190`) are true
   only via the Soong buttonmap target — they are in neither
   [test-unit]/unit-closure nor any CMake/host-Makefile target, so
   the Linux/host harness never runs their dedicated test, unlike
   the other 36 host-tested claims (all in
   `gammaos_nano_unit_tests`). The Soong-only/red-if-run state of
   those suites is already filed in the NanoButtonMapArt review.

## Medium-low / low

- **Fuzz wiring thinner than it looks.** 3 of 5 fuzzers have no
  corpus (`nds_banner` `:1188`, `bios_zip` `:1201`, `esde_theme`
  `:1214` — an XML parser fuzzed from scratch); the JSON fuzzer
  (`:1178`) builds NanoJson *without* `-ffast-math`, so it doesn't
  fuzz the shipped configuration (finding 1); the untrusted
  demuxers (`NanoTsDemux`, `NanoAviDemux`, `NanoHls`, `NanoDvbSub`,
  `NanoCea608`, `NanoIcyDemux`) plus `NanoScraper`/`NanoSyncthing`
  have no fuzz or unit target at all. `cc_fuzz` defaults are relied
  on implicitly; `gammaos_nano_fuzz_defaults` (`:1169`) sets only
  `-Wall -Werror` + `host_supported`, and unlike the test defaults
  doesn't pin `compile_multilib: "64"`.
- **`NanoRescueCore.cpp` is dead weight in the unit-test prod list**
  (`:939`, and [test-unit]): the only 1 of 51 [test-unit] prod files
  in zero `unit-closure.txt` rows; no `test/unit/*` file references
  it (only the rescue e2e, which has its own target). Its comment
  implies a unit test that doesn't exist.
- **Android compiles four files its own comments say are
  Linux/no-op there**: `NanoShadeCompile.cpp` (`:88`, "does nothing
  on Android"), `NanoMonitorPolicy.cpp`/`NanoMonitorHolder.cpp`
  (`:109-110`, "Linux"), `NanoEmuDefs.cpp` (`:179`, "Android does
  not yet"). They must stay in [core] for Linux and ThinLTO strips
  them, so compile cost/confusion only — but `NanoMonitorPolicy.cpp`
  is referenced by nothing except its unit test.
- **Nested unit tests are outside the bp glob by design**:
  `test/unit/media_apps/` (3) and `test/unit/shaderc/` (7 +
  fuzzer) aren't matched by `test/unit/*_test.cpp` (`:860`) nor in
  [test-unit]; they run via Makefile suites in `tests/run.sh`, not
  Soong presubmit. A new test dropped in a subdirectory of
  `test/unit/` silently gets no Soong target.
- **Vendored-lib comments say `-w`; flags are `-Wno-error` + a
  suppression list** (`:353`/`:366-377` liba52, `:385`/`:393-404`
  nanosvg), including UB-adjacent `-Wno-shift-negative-value` and
  `-Wno-self-assign`; liba52's `tables.h` shift-negative is real
  UB-adjacent upstream code being silenced. `librcheevos_nano` srcs
  are globs (`:424-429`, 31 files today) — a re-vendor adding a
  `.c` (e.g. an un-pruned `rc_client_external.c`) silently joins
  the build (moot if #164 merges).
- **Dep/arch/init_rc nits.** `libcrypto` comment (`:207`, "via
  libgammaos_sharecfg") is stale: `NanoBiosCatalog.cpp` includes
  `<openssl/evp.h>` directly. `libssl` is needed only as static
  `libcurl`'s TLS dep, uncommented as such on scrape (`:314-321`).
  No `compile_multilib` on any device binary (tests pin `"64"`,
  `:840`); fine for the arm64 product and `-mtune=cortex-a55` is
  correctly arch-scoped (`:24-36`), but nothing stops a 32-bit
  variant if product config changes — and `LibretroRunner` dlopens
  aarch64 cores. `init_rc` is only on `gammaos-nano` (`:260`), yet
  `gammaos-nano.rc` defines the services for scrape/seedrng/
  powerwatch/rescue and the four `sh_binary`s; co-install is
  guaranteed by `required` today, but installing/removing modules
  individually silently loses or orphans those services.

## Checked / cleared

- Source partition exact (above); no duplicates in any module or
  sources section; every C/C++ src exists; all 154 top-level
  `.cpp` compile somewhere; `platform/firmware` disk = glob = 54
  (no nested `.cpp` the glob would miss); [linux] = all 91
  non-test `platform/linux/**.cpp`, [host] = all 60 `platform/host`
  + headless main. The 160 files in neither bp nor sources.txt are
  all accounted for (platform tests, host tests, shaderc/shade own
  builds, compat, standalone tools with manual build commands).
- Host-tested claims: 38 in gammaos-nano srcs; 36 link into
  `gammaos_nano_unit_tests`, 2 (Nav/Art) into buttonmap tests —
  none untested (harness caveat in finding 5). Test glob vs hand
  prod list in sync: 118 disk tests = 118 glob hits, [test-unit]
  prod = bp prod exactly (51); deltas are the documented
  drastic-nano sibling files.
- Sub-binaries: [scrape] = bp scrape exactly; [rescue] = bp rescue
  minus Android main/[core]/[firmware] exactly; vendored
  `liba52_nano` (5) / `libnanosvg_nano` (1) / `librcheevos_nano`
  (31) match disk exactly; `drastic_nano_shared_srcs` and
  `librcheevos_nano` have no consumer in this file but are consumed
  by the sibling drastic-nano bp in the patch series. Linux/Android
  divergence is all documented: 67 gamma files not in Linux
  core+drm are the 54 firmware-platform files + 13 reason-commented
  [firmware] files; feature-gated [core] files are left out of
  Linux by named CMake switches, not list drift.
- Required completeness: 60 modules; all 36 `required` defined
  in-file; every installable except `gammaos-nano` itself is
  required; no defined-but-uninstalled, no required-but-undefined.
- i18n: bp list (21) == disk (21) == locale table; install path and
  dev-override match code. `sub_dir`s match the
  `/system/etc/nano_xmb/<sub>` + `/data/system/nano_xmb/<sub>`
  pattern; buttonmap arcade tables are installed by
  `mods/51-buttonmap-arcade.sh`, not missing.
- Deps vs includes: every lib has a real user — HIDL *and* AIDL
  health/light both used (AIDL primary, HIDL fallback),
  `libGLESv3`, `libjnigraphics`, `libnativewindow`, `libandroid`,
  `libaaudio`, `libmediandk`, `libtinyalsa`, `libpdfium`,
  `libziparchive`, `liblzma` all have include+symbol evidence;
  scrape/rescue lists likewise. No unused libs.
- Test data never reaches the scraper credentials (gitignored,
  absent, `__has_include`-guarded); the `:836` claim holds. Test
  defaults: ASan+UBSan, `-Wall -Werror`, `general-tests`,
  `unit_test: true`. Scrape/rescue/seedrng/powerwatch correctly do
  not get `-ffast-math`; `-Wno-deprecated-declarations` is the only
  warning relaxation on first-party code.

## Refactors, leverage order

1. Scope `-ffast-math` to the render TUs that want it (or add
   `-fno-finite-math-only` binary-wide), bit-test or remove the
   three folded NaN guards, and extend the fastmath test target to
   the guard TUs (`GlobalShaderModel`, `NanoButtonMapReaders`,
   `NanoMenuMusic`), not just NanoJson.
2. Per-module `applicable_licenses` for the vendored/asset modules
   (GPL liba52 + the gammaos-nano combination, MIT rcheevos/ES-DE/
   Daijishou, zlib nanosvg, OFL fonts, CC controllers/RetroArch),
   and ship the OFL/MIT texts via `prebuilt_etc` as
   `mods/50-nano.sh` already does for Barlow.
3. Asset manifest guard: explicit lists or a checked-in manifest +
   count check for the base-tree globs (fonts first — the Rodin/
   Akrobat case is already documented as wanted), and replace
   `nds_*` with the explicit list its neighbours use.
4. Wire filejob/rescue-e2e/bios-e2e into `TEST_MAPPING` + README,
   or delete the Soong targets and keep the CI harness as the one
   copy; extend `test_nano_sources.py` to the unchecked lists
   (buttonmap pair, bootlogo, seedrng/powerwatch, e2e/fuzz prod
   lists, vendored globs) so drift fails a checker instead of a
   manual build.

## Gaps

Static + mechanical review; no Soong/AOSP build run (empty-glob
behaviour, `-O3` flag ordering vs Soong's own, and `cc_fuzz`
default sanitizers are flagged as reliance, not asserted as bugs).
Asset-glob contents couldn't be enumerated because the base tree
isn't in this repo — itself part of finding 3. Fast-math folding
verified with gcc, not the shipped clang. Dedupe by prior report
text.
