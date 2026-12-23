# Linux: sharp bilinear set once (owner54), after SYNC54
> Part of the Linux parity plan of 2026-12-20 (plan item 16 of 21). Implemented on this branch (2026-12-21): see "Implementation" at the end; DECISIONS.md CU-SYNC56-1 to 9, PARITY.md PA-260 to PA-264.

## Problem

On Android, since nano-144 build 54, RetroArch, PPSSPP and YabaSanshiro 2 start with a sharp bilinear filter, set once so a player's later pick stays. The Button Map also opens on its table when a pad is not mapped yet, and draws thicker leader lines, and every app settings file is read up to 16 MB (bmapsize56). On Linux none of this existed: RetroArch and PPSSPP started with their own defaults, and the Button Map behaved as before build 54.

Evidence (read in the fork clone):

- SYNC54 (#109-#114) is merged into `origin/linux-next` by merge commits (ab1a6ed2 #110, 9c7d675a #111, d07c5dc6 #112, 7a4875ba #113, 30bba999 #114; tip f679d80e), and `git merge-base origin/linux-next origin/nano-144` is e71728c4 (CU-SYNC54-1). nano-144 has moved on to 1db06f9f: `git show 8a0ad128 614ef51b d324c0e6` are owner54, owner54-7 and bmapsize56 (`OWNER_DECISIONS_45.md` owner54).
- The "once" provisioning mode was Android-only: nano-144 has it in `NanoHotkeys.cpp` (the `<file>#once` record under owner `settings-once`; `"mode": "once"`, `"onceFile"` and the `json_keys` format; `shadersInPlace`). `linux-next`'s split file, `nano/NanoProvisionFile.cpp` (CU-SYNC54-4), had no `once`, and its `provisionFile(path, rule, RuleState)` returns a bool that callers act on (`Launcher.cpp` `applyRotationSettings` through `provisionFileLocked`).
- The shared rules exist on Android only. `mods/hotkeys/retroarch.json` adds three `always` rules (`video_shader_enable = "true"` once in `retroarch.cfg`, `RetroArch/config/global.slangp` and `global.glslp` made once with a `#reference` to the GammaShader copy, each with a `requires` on that copy). `mods/hotkeys/ppsspp.json` adds `[PostShaderList] PostShader1 = UpscaleSharpBilinear` once. `mods/hotkeys/yabasanshiro2.json` adds `pref_filter = 7` and `pref_custom_shader` once in the app's shared preferences.
- Linux drops shared provision rules. `linux/tools/hotkey_profiles.py` (docstring) replaces the shared `provision` with the Linux file's. `mods/hotkeys/linux/retroarch.json` had one rule (the hotkey binds, with `mkdir` and a template) and `ppsspp.json` one (`controls.ini`). `linux/tests/test_hotkey_profiles.py` pinned that no Linux rule carries `always` or `requires` (`test_no_shared_provision_state_leaks`), that PPSSPP's rules are `controls.ini` only (`test_ppsspp_provision_is_controls_only`), and that RetroArch has exactly one rule (`test_retroarch_cfg_is_made_before_the_first_game`).
- Android ships its own pinned copy of the shader: `mods/shaders/thimsy/` (glsl-shaders 69d34290 `interpolation/`, slang-shaders 3f4b8a35 `pixel-art-scaling/`, public domain), installed by `mods/54-shaders.sh`. Linux's retroarch recipe installs the glsl-shaders archive (468f67b6) in `/usr/share/retroarch/shaders/shaders_glsl` (`RETROARCH_INSTALL_SHADER_SET`), and slang-shaders only with `BR2_PACKAGE_RETROARCH_SLANG`. Linux RetroArch runs the `gl` driver (`nano/platform/linux/Launcher.cpp:1120`, `retroarchAppend` writes `video_driver = "gl"` per launch), so the GLSL preset is the one that loads. CU-RA-PATCH-7 is the precedent for Thimsy's own shader files (`archive - retroarch-presets mods/retroarch-shaders`, `RETROARCH_INSTALL_THIMSY_PRESETS`).
- YabaSanshiro 2 on Linux is PR #119 (`origin/yaba-linux` a7327cd3, chained through the installer stack #115-#118 into `linux-next`). Its frontend reads `/storage/.config/yabasanshiro2/yabasanshiro2.ini` with `filter` (7 is custom) and `custom_shader`, and makes the ini with `writeFileIfAbsent` when it starts (`tools/yabasanshiro2/linux/main.cpp`), after Nano's launch-time run.

## Goal

The same first-run sharp bilinear defaults on Linux as on Android, set once and never forced over a player's pick, and nano-144 merged up to 1db06f9f so shared Nano code is the same on both builds again.

## Scope

- Merge `origin/nano-144` 1db06f9f into this branch, based on `linux-next` with SYNC54 merged, the way CU-SYNC54-18 merges nano-144.
- The shared "once" mode, `onceFile` and `json_keys` in `NanoProvisionFile`, on its `RuleState` and bool API.
- bmapsize56 (shared): app settings files read up to 16 MB.
- Linux provision rules for RetroArch and PPSSPP, and Thimsy's shader files in the Linux image. YabaSanshiro 2's rule is written in section 3 but lands with #119, so the emulator and its default land together.
- owner54's Button Map change (table first when not mapped, thicker leader lines), which comes with the merge as shared code.
- The two Android-only steps the merge brings behind seams: `shadersInPlace` (HotkeyPaths) and owner54-7's app refresh (Apps).

## Not in scope

- Dolphin, Azahar and WatermelonDS sharp bilinear: no Linux package (FEATURE-GAPS Q-21, Q-23b). *(SeedlessDS and Joey64 have one since #138 and #143: SeedlessDS by the shared layout step, Joey64 by `mods/hotkeys/linux/joey64.json`.)*
- DraStic: Linux's DraStic gets no DS layout files (Q-23b), and owner54 does not touch it.
- The other parts of the SYNC54 stack, already reviewed in #110-#114.

PARITY records the one visible difference: Linux lists Thimsy's sharp-bilinear-simple under RetroArch's shaders (`shaders_glsl/thimsy`), not under `GammaShader/thimsy`; no copy is made, so Global Shaders' GammaShader root does not list it on Linux (PA-260).

## Proposed fix

### 1. How the branch is based

SYNC54 (#109-#114) is merged into `linux-next` with merge commits; e71728c4 is the merge base with nano-144. The branch takes `linux-next` and the CI-fix PR (#144) that makes it green, then:

1. `git -c core.commitGraph=false merge origin/nano-144` (1db06f9f) stops on the modify/delete of `patches/thimsy/0001-thimsy.patch`.
2. `py -3.12 -B tools/nano-tree/nano_tree.py import-patch --old e71728c4` imports nano-144's Nano changes into `nano/` (42 files, 5 conflicts: `NanoHotkeys.cpp`/`.h`, `NanoButtonMapReaders.cpp`/`.h`, `NanoMenuXmb.cpp`).
3. The conflicts are settled in `nano/` with CU-SYNC54-1's rule (nano-144 behaviour wins, `linux-next`'s seam form wins); the series is regenerated over nano-144's framework sections (the incoming side's, as `import-patch` takes them when it finishes a merge), then `regen --force`, `regen --check` and `include_census.py check`.

### 2. Shared code from the merge

- **NanoProvisionFile.** Ported into `NanoProvisionFile.cpp`/`.h` on `RuleState` (its sidecar already there for `stickClicks`): `onceDone`, `onceRecord`, `onceValue`, `onceRecordAll`, `onceRestore`, `onceSettled`, `applyJsonKeys`, the `json_keys` branch, and once handling in `applyLines` and `applyXmlPrefs`. The record lives in the ownership sidecar (`NanoOwnedFiles.h`, `/data/system/nano_pads_owned.json`, which reaches the data partition through the image's `/data` link, CU-W40-C1-3; Linux's factory reset clears it). nano-144's review rounds 2 and 3 come with it: record before write, no write when the record cannot be kept, a missing file never clears the record, a failed write puts the record back. `provisionFile` checks `onceSettled` before `requirementMet`. Its bool for the new paths:
  - true (nothing to do): settled; `@file` recorded already; no sidecar (nothing is set without a record, by design); `requires` not met yet;
  - false: the record cannot be written (nothing written); the write or the template fails (after `onceRestore`), so a caller sees the file as not provisioned.
  The `requires` file is read raw (`raRawPath`, not through FUSE) on Android only: Linux has no FUSE layer, and `raRawPath` would send `/storage/.config` to `/mnt/media_rw`.
- **bmapsize56 (d324c0e6).** Every app settings file is read up to `appdef::kMaxSettingsFile` (16 MB) in `NanoButtonMapReaders`, `NanoArcadeRemap`, `NanoMenuXmb`'s disc reads and provisioning (`nanoprovision::kMaxSettingsFile`, held equal to `appdef::kMaxSettingsFile` by a `static_assert` in `NanoHotkeys.cpp`); an unreadable file shows "<emulator>'s settings file could not be read" (new in all 20 `ps3xmb/i18n/*.json`). `nanohotkeys::readSettingsFile` reads through `nanoprovision`'s `Target`. Shared, no platform part.
- **shadersInPlace** copies the image's shaders into GammaShader. Its two folders come from the HotkeyPaths seam: `std::pair<std::string, std::string> hotkeyShaderCopy()` fills `Host::shaderImage`/`shaderFolder` (firmware and host: `/system/etc/nano_shaders` and `rootPath(Root::GammaShader)`; Linux: empty, no copy), so Linux makes no GammaShader folder and the two literals leave `[core]`.
- **owner54-7.** `NanoAppRefresh.cpp` is pure, host-tested logic (`test/unit/NanoAppRefresh_test.cpp`, in `gammaos_nano_unit_tests`); `NanoMenuAppRefresh.cpp` is its device runner (`appRefreshFollow`, `waitWhileInstalling`). Three `[core]` call sites reach it: the home's start and the overlay's return to the home (`NanoMenu.cpp`) and every launch path's wait (`NanoSdMove.cpp` `NanoMenu::emuSettingsSyncLaunch`). They call `nano/platform/seams/Apps.h`: `refreshImageApps()` (firmware `nanoapprefresh::appRefreshFollow()`, Linux nothing, host records "refreshImageApps") and `waitWhileAppRefreshes(package)` (firmware `nanoapprefresh::waitWhileInstalling(package)`, Linux returns at once, host records "waitWhileAppRefreshes <package>"). This departs from CU-SYNC54-5, where the MaliSX2 refresher stayed `[core]` and was called directly: both owner54-7 files are `[firmware]` (`split_decisions.d/sync56.json`), so the `pm` command lines stay out of Linux's build, and `NanoAppRefresh.cpp` stays in `[test-unit]` with its test (`sources.d/sync56.txt`). On Linux every program updates with the A/B image.
- **NanoMenuButtonMap.cpp:** table first for a map with no binds, thicker leader lines; no platform part.
- **Ratchets** (`tools/nano-tree/linux-ratchets.json`): raised once at the merge for nano-144's literals, then lowered by the two seams; what is left is recorded (CU-SYNC56-6).

### 3. Linux rules

Thimsy's shader goes into the image as Android ships it: `linux/build.sh` archives `mods/shaders/thimsy` as `emulator-shaders-<sha>.tar.gz`, and the retroarch recipe (`RETROARCH_SHADERS_TARBALL`, `RETROARCH_INSTALL_THIMSY_SHADERS`) installs `sharp-bilinear-simple.glslp` and `shaders/sharp-bilinear-simple.glsl` in `/usr/share/retroarch/shaders/shaders_glsl/thimsy/`, and with `BR2_PACKAGE_RETROARCH_SLANG` the `.slangp` and `.slang` in `shaders_slang/thimsy/`, after the shader sets.

`mods/hotkeys/linux/retroarch.json` keeps its hotkey rule and adds two:

- `/storage/.config/retroarch/retroarch.cfg`, `retroarch_cfg`, `"mode": "once"`, `"always": true`, `values {"video_shader_enable": "true"}`, `requires` `/usr/share/retroarch/shaders/shaders_glsl/thimsy/sharp-bilinear-simple.glslp` containing `shader0`.
- `/storage/.config/retroarch/config/global.glslp`, `"onceFile": true`, `"always": true`, `"mkdir": true`, template `#reference "/usr/share/retroarch/shaders/shaders_glsl/thimsy/sharp-bilinear-simple.glslp"`, with the same `requires`. The folder is RetroArch's default `rgui_config_directory` under `HOME=/storage`.
- No `global.slangp`: Linux RetroArch runs `gl`. If the owner later turns on glcore (RA-3), a `global.slangp` rule with a `requires` on `shaders_slang/thimsy` follows.

`mods/hotkeys/linux/ppsspp.json` adds `/storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini`, `ini`, `section` `PostShaderList`, `"mode": "once"`, `"always": true`, `values {"PostShader1": "UpscaleSharpBilinear"}` (Android's rule on Linux's file). `linux/package/ppsspp/ppsspp.mk` fails the build when the installed `assets/shaders/defaultshaders.ini` has no `[UpscaleSharpBilinear]`.

`mods/hotkeys/linux/yabasanshiro2.json` is #119's file; #119 landed without the rule, so batch parity-3 adds it (CU-SYNC56-9): `/storage/.config/yabasanshiro2/yabasanshiro2.ini`, `ini` with no section, `"assign": "="`, `"mode": "once"`, `"always": true`, `"template": "# Thimsy: sharp bilinear once (owner54-6)\n"`, `values {"filter": "7", "custom_shader": "/usr/share/retroarch/shaders/shaders_glsl/thimsy/sharp-bilinear-simple.glslp"}`, `requires` that preset's `shader0`. The template matters: the frontend makes the ini only when it starts, after Nano's launch-time run, so without it the first Saturn game would run with filter 0. With it, the once write makes the file with the two keys before the first game, and the frontend's `writeFileIfAbsent` leaves it (`yabaParseConfig` starts from the defaults, so a partial ini is safe). On Android Nano also gives the app its settings before the first game. `/storage/.config` is root's and Nano cannot make folders in it, so #119 also adds `/storage/.config/yabasanshiro2` to S00base's tree (beside `/storage/.config/ppsspp`); the rule has no `mkdir`.

`linux/tests/test_hotkey_profiles.py`'s pins: `always` and `requires` only in rules whose `mode` is `once` or that set `onceFile`, and every `requires` file under `/usr/share/retroarch/shaders/shaders_glsl/thimsy/` (`test_no_shared_provision_state_leaks`); `test_retroarch_cfg_is_made_before_the_first_game` picks the rule with `mode == "add"`; `test_retroarch_sharp_bilinear_once` pins three rules (add, once, onceFile), `global.glslp` with `mkdir` and its template's `#reference` equal to the `requires` file; `test_ppsspp_provision_is_controls_and_shader` pins `controls.ini` and `ppsspp.ini`, the shader rule equal to Android's but for its file, and still no `ExternalDisplay`. The general pins cover YabaSanshiro 2's rule once #119 adds it; #119 adds its own pin for that rule.

### 4. With the plane hook's global shaders

The two do not conflict in code: the emulator filters its own picture, and the hook's global shader (`docs/linux/global-shaders.md` 3.1) shades the frame the emulator flips. With a Global Shader on, the picture is filtered twice. 4:3 and 8:7 Cropped with Sharpen Pixels off resample it once more (slightly softer); with Sharpen Pixels on, the shared grid detector already recognises sharp bilinear grids (`PG_SHARP`, CU-W40-C5-1). Android has the same result and owner54-6 says "use one or the other". Linux keeps Android's behaviour: the setting is applied once regardless of a Global Shader, the rules do not look at Global Shaders, and PARITY records the shared note (PA-260).

## Dependencies

- The CI-fix PR that makes `linux-next` green (#144); this branch carries it until it lands.
- Open PR #119 (YabaSanshiro 2 on Linux) owns `mods/hotkeys/linux/yabasanshiro2.json` and carries YabaSanshiro 2's rule and its S00base folder. Its rule needs the `once` mode this PR brings, so #119's rule lands after this PR, or #119 merges it.
- Plan item 3 (Build the v1 emulator set): the rules only matter for emulators the image ships.
- Plan item 11 (Button Map for the Flycast and Mupen64Plus standalones) may touch Button Map code near owner54's change; whichever lands second merges.

## Risks

- PPSSPP's `PostShader1` is replaced once whatever it held, so a user's chain loses its first shader (nano-144's known trade-off, round 2).
- RetroArch's `global.glslp` applies to every core with no per-core or per-game preset, including cores whose picture the owner may not want filtered (arcade vector cores). The same is true on Android.
- First boot: Nano's first provisioning run can come before `/storage` is mounted. nano-144's round 3 keeps the record when a file looks missing, so nothing is forced twice.
- PPSSPP makes `ppsspp.ini` at its first start, so its first game can run before the once rule applies; Android's rule has the same wait (parity kept).

## Testing

### Host

- `nano/test/unit/NanoProvisionFile_test.cpp` (`[test-unit]`, the cxx suite): a case for each of `provisionFile`'s answers on a once rule, and Linux's `ini` with no section and `assign` `=` from its template (YabaSanshiro 2's rule): `ProvisionFileOnce.*`, `ProvisionFile.SettingsFilesUpToSixteenMegabytes`.
- `tests/fixtures/nano_hotkeys/provision_test.cpp` (built by `tests/unit/test_ds_layouts.py` `Engine.test_provisioning` with `NanoHotkeys.cpp`, `NanoJson.cpp`, `NanoProvisionFile.cpp` and `NanoHotkeysRun.cpp`): nano-144's seven new cases (five from 8a0ad128, plus `SettingsFilePastOneMegabyteIsProvisioned` and `AppSettingsReadIsBoundedAndFollowsNoLink`) and the stub changes (`stubs/NanoOwnedFiles.h`, `stubs/NanoRaConfig.h`, `stubs/NanoAppFiles.h`, and `stubs/platform/seams/HotkeyPaths.h`'s `hotkeyShaderCopy`) come with the merge; each builds against the split `NanoProvisionFile`.
- `linux/tests/test_hotkey_profiles.py`: the pins of section 3.
- `linux/tests/test_retroarch.py` `ThimsyShaders`: `build.sh` archives `mods/shaders/thimsy`, the recipe installs both files (and the slang half with the option) after the shader sets, the preset names its shader, the overlay rules name the installed path. `linux/tests/test_packages.py` `test_ppsspp_holds_the_sharp_bilinear_upscaler`.
- The seams: `apps_keyboards_test` `LinuxApps.ImageAppsAreNotRefreshedAndLaunchesNeverWait`, `fake_appskb_test` `FakeAppsKeyboards.RecordsTheImageAppRefresh`, `hotkeypaths_test` `HotkeyPaths.NoShaderCopy`; `tests/unit/test_nano_units.py` pins the seam calls in `NanoMenu.cpp` and `NanoSdMove.cpp`.
- `tools/nano-tree` suites (`tests/run.sh nano`): `regen --check`, `test_nano_patch_consistent.py`, the ratchets, the include census.

### Device (RG ARC-D / ARC-S)

1. Fresh image, first RetroArch game: the picture is sharp bilinear; RetroArch's Shaders menu shows the global preset.
2. Turn the shader off in RetroArch and save; restart the device and launch again: it stays off.
3. First PPSSPP game at 1x (after PPSSPP has made its ini): Settings > Graphics shows Sharp Bilinear Upscaler as the first post-shader; remove it; it stays removed after a restart.
4. Once #119 with its rule is in: the first Saturn game in YabaSanshiro 2 uses the custom shader; change the filter in the ini; it stays.
5. Global Shader CRT Simple on over a RetroArch game: both apply; no crash.
6. Button Map on a pad with no binds opens on the table; leader lines are visibly thicker.

## Acceptance criteria

- [x] Based on `linux-next` with SYNC54 merged (merge base e71728c4) and the CI-fix PR; merges nano-144 1db06f9f with `import-patch --old e71728c4`; `regen --check` and `include_census.py check` pass.
- [x] `NanoProvisionFile` has `once`, `onceFile` and `json_keys` with the bool returns of section 2, nano-144's tests and its own.
- [x] `shadersInPlace`'s folders come from the HotkeyPaths seam (none on Linux); `NanoMenuAppRefresh.cpp` is firmware-only behind the Apps seam and `NanoAppRefresh.cpp` is host-tested logic.
- [x] Linux RetroArch and PPSSPP rules and Thimsy's shader in the image as in section 3; YabaSanshiro 2's rule is in #119, not in this PR.
- [x] No rule checks Global Shaders: the defaults are set once regardless, as on Android.
- [x] `test_hotkey_profiles.py` pins updated as in section 3.
- [x] DECISIONS CU-SYNC56-1 to 9 (how merged, the port, the seams, the shader package, the ratchet raises with each literal and file and what lowers them); PARITY PA-260 (owner54-6), PA-261 (owner54-4, bmapsize56), PA-262 to PA-264 (owner54-7, -1, -2, -3, n/a with the reason); FEATURE-GAPS Q-21 and Q-23b notes; `mods/hotkeys/linux/README.md` on `always`/`requires`.
- [ ] Host suites pass in CI (`tests/run.sh nano`, `tests/run.sh linux`, `tests/run.sh cxx`); device checks recorded.

## Success criteria

- A player on Linux sees RetroArch, PPSSPP and (with #119) YabaSanshiro 2 start with sharp bilinear, as on Android, and any change they make stays.
- `nano/` matches nano-144 1db06f9f's shared code, so the next sync starts from there.

## Open questions

- Settled (same as Android): YabaSanshiro 2's rule goes with #119, so the emulator and its default land together.
- Settled (same as Android): the sharp bilinear defaults are applied once regardless of a Global Shader; owner54-6's "use one or the other" note is in PARITY.

None open.

## Implementation

In order, as done on this branch (DECISIONS.md CU-SYNC56):

1. Merged `linux-next` and the CI-fix PR, then `git merge origin/nano-144` (1db06f9f) and `import-patch --old e71728c4`; the five conflicts settled, the once code ported into `NanoProvisionFile`, the series regenerated over nano-144's framework sections; ratchets raised once for nano-144's literals.
2. `hotkeyShaderCopy` on the HotkeyPaths seam (`Host::shaderImage`/`shaderFolder`); ratchets lowered.
3. `refreshImageApps` and `waitWhileAppRefreshes` on the Apps seam, the three call sites rewired, the owner54-7 files `[firmware]` with `NanoAppRefresh.cpp` in `[test-unit]`; ratchets lowered.
4. Host tests: `NanoProvisionFile_test.cpp`, `apps_keyboards_test.cpp`, `fake_appskb_test.cpp`, `hotkeypaths_test.cpp`.
5. The shader package (`linux/build.sh`, `retroarch.mk`), the RetroArch and PPSSPP rules, the PPSSPP asset guard, the test pins.
6. Docs: DECISIONS CU-SYNC56-1 to 9, PARITY PA-260 to PA-264, FEATURE-GAPS, TODO, `mods/hotkeys/linux/README.md`, this document.
7. Commit messages carry the android-surface lines for the seam and test changes under `nano/`, with "Flagged for cherry-pick to nano-144 after the AOSP job."

Left: YabaSanshiro 2's rule, its S00base folder and its pin in #119; the device checks; the first build's PPSSPP asset guard.
