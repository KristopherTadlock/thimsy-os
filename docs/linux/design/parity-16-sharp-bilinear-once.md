# Linux: sharp bilinear set once (owner54), after SYNC54
> Design only. Part of the Linux parity plan of 2026-12-20 (plan item 16 of 16). No code in this PR yet.

## Problem

On Android, since nano-144 build 54, RetroArch, PPSSPP and YabaSanshiro 2 start with a sharp bilinear filter, set once so a player's later pick stays. The Button Map also opens on its table when a pad is not mapped yet, and draws thicker leader lines. On Linux none of this exists: RetroArch and PPSSPP start with their own defaults, and the Button Map behaves as before build 54.

Evidence:

- nano-144's two newest commits are in no Linux branch. The SYNC54 stack (#110-#113, top `origin/sync54-top` cb796ff) merged nano-144 at e71728c4 (`docs/linux/DECISIONS.md` CU-SYNC54-1 on that stack, line 2836). nano-144 is at 614ef51b. In between are 8a0ad128 (owner54) and 614ef51b (owner54-7). Both clones are shallow, so `git show 8a0ad128` fails; this doc compares files between `/home/claude/wt-sync54` and `/home/claude/wt-android` and reads `OWNER_DECISIONS_45.md:2320-2380` (owner54).
- The "once" provisioning mode is Android-only. nano-144's patch has it in `NanoHotkeys.cpp` (patch lines 44378-44438: the `<file>#once` record under owner `settings-once`; 45630-45676: `"mode": "once"`, `"onceFile"` and the new `json_keys` format; `shadersInPlace` at 44990-45030). The SYNC54 tree's split file, `nano/NanoProvisionFile.cpp` (CU-SYNC54-4), has no `once`.
- The shared rules exist on Android only. `mods/hotkeys/retroarch.json` on nano-144 adds three `always` rules (`video_shader_enable = "true"` once in `retroarch.cfg`, `RetroArch/config/global.slangp` and `global.glslp` made once with a `#reference` to the GammaShader copy, each with a `requires` on that copy). `mods/hotkeys/ppsspp.json` adds `[PostShaderList] PostShader1 = UpscaleSharpBilinear` once. `mods/hotkeys/yabasanshiro2.json` adds `pref_filter = 7` and `pref_custom_shader` once in the app's shared preferences.
- Linux drops shared provision rules. `linux/tools/hotkey_profiles.py` (docstring) replaces the shared `provision` with the Linux file's, or drops it. On the SYNC54 tree `mods/hotkeys/linux/retroarch.json` has one rule (the hotkey binds, with `mkdir` and a template) and `ppsspp.json` one (`controls.ini`). `linux/tests/test_hotkey_profiles.py:61-84` pins that no Linux rule carries `always` or `requires`, that PPSSPP's rules are `controls.ini` only, and (`:96`) that RetroArch has exactly one rule.
- Linux already ships the shader. `linux/package/retroarch/retroarch.mk:37-47` and `:213-214` install glsl-shaders into `/usr/share/retroarch/shaders/shaders_glsl`, and slang-shaders into `shaders_slang` only with `BR2_PACKAGE_RETROARCH_SLANG`. Linux RetroArch runs the `gl` driver (`nano/platform/linux/Launcher.cpp:1107` writes `video_driver = "gl"` per launch), so the GLSL preset is the one that loads.
- YabaSanshiro 2 on Linux is PR #119 (`origin/yaba-linux` 50d2aa6). Its frontend reads `/storage/.config/yabasanshiro2/yabasanshiro2.ini` (`tools/yabasanshiro2/linux/main.cpp:22-24`, `:313-317`) with `filter` (7 is custom) and `custom_shader`, a RetroArch preset path (`yaba_linux_config.h:21-23`). Its Linux hotkey file `mods/hotkeys/linux/yabasanshiro2.json` has no provision rules.

## Goal

The same first-run sharp bilinear defaults on Linux as on Android, set once and never forced over a player's pick, and nano-144 merged up to 614ef51b so shared Nano code is the same on both builds again.

## Scope

- Merge `origin/nano-144` 614ef51b into the SYNC54 stack, the same way slice 01 merged e71728c4.
- The shared "once" mode, `onceFile` and `json_keys` in `NanoProvisionFile`, as Android has them.
- Linux provision rules for RetroArch and PPSSPP, and for YabaSanshiro 2 (open question 2 says where).
- owner54's Button Map change (table first when not mapped, thicker leader lines), which comes with the merge as shared code.
- Gating the two Android-only steps the merge brings: `shadersInPlace` and owner54-7's `NanoAppRefresh`.

## Not in scope

- Dolphin, Joey64, Azahar, WatermelonDS and SeedlessDS sharp bilinear: no Linux package (FEATURE-GAPS Q-21, Q-23b).
- DraStic: Linux's DraStic gets no DS layout files (Q-23b), and owner54 does not touch it.
- Global Shaders' list of GammaShader files on Linux (`ShaderCompile.cpp:174`'s `GammaShader` root): Linux needs no copy there for these rules.
- The other parts of the SYNC54 stack, already reviewed in #110-#113.

## Proposed fix

### 1. How the PR is based

This PR is a follow-up sync on top of SYNC54. Its base is the SYNC54 stack top (`origin/sync54-top` cb796ff, which carries #110-#113 and the patch series of CU-SYNC54-18); it is retargeted to `linux-next` once the stack merges. The steps follow CU-SYNC54-1 and CU-SYNC54-18: `git merge origin/nano-144` stops on the modify/delete of `patches/thimsy/0001-thimsy.patch`; `nano_tree.py import-patch --old e71728c4` imports nano-144's Nano changes into `nano/`, takes its framework sections, rewrites the series and removes the single file; conflicts are settled in `nano/` with the same rule (nano-144 behaviour wins, linux-next seam form wins); then `regen --force` and `regen --check`.

### 2. Shared code from the merge

- `nano/NanoProvisionFile.cpp` and `.h`: `once` for `ini`, `retroarch_cfg` and `xml_prefs`; `onceFile`; the `json_keys` format. The record lives in the ownership sidecar (`NanoOwnedFiles.h:42`, `/data/system/nano_pads_owned.json`, which reaches the data partition through the image's `/data` link, CU-W40-C1-3). nano-144's review rounds 2 and 3 come with it: record before write, no write when the record cannot be kept, a missing file never clears the record, a failed write puts the record back.
- `shadersInPlace` copies `/system/etc/nano_shaders` into GammaShader. It runs only when `Host::androidSteps` is true (`nanoseam::hotkeyAndroidEmulatorFiles()`, false on Linux; CU-SYNC54-4), so Linux makes no GammaShader folder.
- `NanoAppRefresh.cpp` (owner54-7) runs `pm install -r` at the home. It is classified `[firmware]` and its two call sites in `NanoMenu.cpp` call a new `nanoseam::apps::refreshImageApps()` in `nano/platform/seams/Apps.h`: the firmware calls `nanoapprefresh::appRefreshFollow()`, Linux does nothing, the host records the call (CU-W40-C1-1's pattern). On Linux YabaSanshiro 2 updates with the A/B image.
- `NanoMenuButtonMap.cpp`: table first for a map with no binds, thicker leader lines; no platform part.
- `tools/nano-tree/linux-ratchets.json`: the new Android literals (`/system/etc/nano_shaders`, `/storage/emulated/0/GammaShader`) are counted once, as CU-SYNC54-5 did, and lowered where a seam takes them.

### 3. Linux rules

`mods/hotkeys/linux/retroarch.json` keeps its hotkey rule and adds two:

- `/storage/.config/retroarch/retroarch.cfg`, `retroarch_cfg`, `"mode": "once"`, `"always": true`, `values {"video_shader_enable": "true"}`, `requires` the installed GLSL preset containing `shader0`.
- `/storage/.config/retroarch/config/global.glslp`, `"onceFile": true`, `"always": true`, `"mkdir": true`, template `#reference "/usr/share/retroarch/shaders/shaders_glsl/interpolation/sharp-bilinear-simple.glslp"`, with the same `requires`. The folder is RetroArch's default `rgui_config_directory` under `HOME=/storage`; the exact preset path inside the pinned glsl-shaders archive (468f67b6) is checked when the rule is written, since newer slang-shaders moved the file to `pixel-art-scaling/`.
- No `global.slangp`: Linux RetroArch runs `gl`. If the owner later turns on glcore (RA-3), a `global.slangp` rule with a `requires` on `shaders_slang` follows.

`mods/hotkeys/linux/ppsspp.json` adds `/storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini`, `ini`, `section` `PostShaderList`, `"mode": "once"`, `"always": true`, `values {"PostShader1": "UpscaleSharpBilinear"}`. PPSSPP 2.0 (SYNC54 slice 4) ships that shader in its assets on every platform (checked at the first build).

`mods/hotkeys/linux/yabasanshiro2.json` (from #119) adds `/storage/.config/yabasanshiro2/yabasanshiro2.ini`, `ini` with no section, `"assign": "="`, `"mode": "once"`, `"always": true`, `values {"filter": "7", "custom_shader": "/usr/share/retroarch/shaders/shaders_glsl/interpolation/sharp-bilinear-simple.glslp"}`, `requires` that preset. YabaSanshiro 2's frontend writes the ini with every default at first start (`main.cpp:314`), so the rule waits for it, as Android's waits for the app's preferences.

`linux/tests/test_hotkey_profiles.py` changes its pins: `always` and `requires` are allowed only in rules whose `mode` is `once` or that set `onceFile`; every `requires` file must be under `/usr/share/`; RetroArch has three rules; PPSSPP has `controls.ini` and `ppsspp.ini`, still with no `ExternalDisplay`.

### 4. With the plane hook's global shaders

The two do not conflict in code: the emulator filters its own picture, and the hook's global shader (`docs/linux/global-shaders.md` 3.1) shades the frame the emulator flips. With a Global Shader on, the picture is filtered twice. 4:3 and 8:7 Cropped with Sharpen Pixels off resample it once more (slightly softer); with Sharpen Pixels on, the shared grid detector already recognises sharp bilinear grids (`PG_SHARP`, CU-W40-C5-1). Android has the same result and owner54-6 says "use one or the other". Linux keeps Android's behaviour: the rules do not look at Global Shaders, and PARITY records the shared note.

## Dependencies

- Open PRs #110-#113 (SYNC54) are the base; #114 (patch series) is in that base.
- Open PR #119 (YabaSanshiro 2 on Linux) owns `mods/hotkeys/linux/yabasanshiro2.json` (open question 2).
- Plan item 3 (Build the v1 emulator set): the rules only matter for emulators the image ships.
- Plan item 11 (Button Map for the Flycast and Mupen64Plus standalones) may touch Button Map code near owner54's change; whichever lands second rebases.

## Risks

- A sync this late in the stack adds review load to #110-#113's base. Keeping it a separate PR keeps their reviews closed.
- PPSSPP's `PostShader1` is replaced once whatever it held, so a user's chain loses its first shader (nano-144's known trade-off, round 2).
- RetroArch's `global.glslp` applies to every core with no per-core or per-game preset, including cores whose picture the owner may not want filtered (arcade vector cores). The same is true on Android.
- If the shader path in the pinned archive differs, `requires` fails and nothing is set: safe, but the feature is silently absent. The package test below catches it.
- First boot: Nano's first provisioning run can come before `/storage` is mounted. nano-144's round 3 keeps the record when a file looks missing, so nothing is forced twice.

## Testing

### Host

- `tests/fixtures/nano_hotkeys/provision_test.cpp` (built by `tests/unit/test_hotkeys_first_game.py` and the other nano_hotkeys suites): nano-144's five cases come with the merge (each a later user pick that stays); add a Linux case for an `ini` file with no section and `assign` `=`.
- `linux/tests/test_hotkey_profiles.py`: the new pins of section 3; the merged profiles for RetroArch, PPSSPP and YabaSanshiro 2 carry the rules with Linux paths only.
- `linux/tests/test_packages.py`: the GLSL preset each `requires` names is installed by the retroarch package.
- A host check that `NanoAppRefresh.cpp` is not in the Linux build (the include census of CU-SYNC54-5) and that the Apps seam's Linux answer does nothing (`nano/platform/linux/tests/apps_keyboards_test.cpp`).
- `tools/nano-tree` suites (`tests/run.sh nano`): `regen --check`, `test_nano_patch_consistent.py`, the ratchets.

### Device (RG ARC-D / ARC-S)

1. Fresh image, first RetroArch game: the picture is sharp bilinear; RetroArch's Shaders menu shows the global preset.
2. Turn the shader off in RetroArch and save; restart the device and launch again: it stays off.
3. First PPSSPP game at 1x: Settings > Graphics shows Sharp Bilinear Upscaler as the first post-shader; remove it; it stays removed after a restart.
4. With #119: first Saturn game in YabaSanshiro 2 uses the custom shader; change the filter in the ini; it stays.
5. Global Shader CRT Simple on over a RetroArch game: both apply; no crash.
6. Button Map on a pad with no binds opens on the table; leader lines are visibly thicker.

## Acceptance criteria

- [ ] The PR is based on `origin/sync54-top` and merges nano-144 614ef51b with `import-patch --old e71728c4`; `regen --check` passes.
- [ ] `NanoProvisionFile` has `once`, `onceFile` and `json_keys`, with nano-144's tests.
- [ ] `shadersInPlace` runs only with `androidSteps`; `NanoAppRefresh` is firmware-only behind the Apps seam.
- [ ] Linux RetroArch and PPSSPP rules as in section 3; YabaSanshiro 2's rule in this PR or in #119.
- [ ] `test_hotkey_profiles.py` pins updated as in section 3.
- [ ] DECISIONS has a CU-SYNC5x entry for this sync; PARITY and FEATURE-GAPS rows for owner54 and owner54-7 updated (owner54-7 N/A on Linux).
- [ ] Host suites pass (`tests/run.sh nano`, `tests/run.sh linux`, `tests/run.sh cxx`); device checks recorded.

## Success criteria

- A player on Linux sees RetroArch, PPSSPP and YabaSanshiro 2 start with sharp bilinear, as on Android, and any change they make stays.
- `nano/` matches nano-144 614ef51b's shared code, so the next sync starts from there.

## Open questions

1. Base this PR on the SYNC54 stack top, or wait for #110-#113 to merge and base it on `linux-next`? Options: (a) stack on `sync54-top` now (default, recommended: the merge base e71728c4 is only on the stack); (b) wait.
2. Where does YabaSanshiro 2's Linux rule go? Options: (a) into #119, if it is still open, so the emulator and its default land together (recommended); (b) into this PR, rebased on #119; (c) a third small PR. Default: (a).
3. Should Linux skip setting the emulators' sharp bilinear while a Global Shader is on, to avoid filtering twice? Options: (a) keep Android's behaviour, set once regardless (default, recommended: parity, and the setting is a one-time default); (b) a Linux-only `requires` on Global Shaders being off, which would differ from Android.
