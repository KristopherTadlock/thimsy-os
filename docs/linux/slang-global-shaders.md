# RetroArch slang presets as global shaders, on Android and Linux

Date: 2026-11-30, revised the same day after review, and again for the owner's Parameters sub-menu (OA-74, section 9). Revised 2026-12-06 for OA-78: surface presets on the game's native pixels (7.3), and the menu's shape as Android built it (9). Status: the design, Linux v1 (OA-74). Written as a design only; most of it has code since, and what is written is in the Status line of "In brief" below. What the text says was not built or run is as of its date. A claim not checked against a cited source is marked *(unverified)*. **SL1 written 2026-12-08, uncompiled (CU-SHADERC):** `nano/shaderc/` (thimsy-shaderc), `nano/shade/ShadeBundle.h` and `gs_target_resolve()` in `GlobalShaderModel.h`; where the code differs from this design, `DECISIONS.md` CU-SHADERC-1 to -18 say so. **SL2 written 2026-12-08, uncompiled (CU-SHADE-CHAIN):** the shared GL runner `nano/shade/gl/ShadeGlRunner.c` with format 2, the planner `nano/shade/ShadeChainPlan.h`, `manifest.c` through `ShadeBundle.h`, the hook's reader of `<target>:<key>` and its `SRC`/`CRTC` handling per target, the test overlay, and test 12.4's rules on llvmpipe; where the code differs, `DECISIONS.md` CU-SHADE-CHAIN-1 to -14 say so.

## In brief

- **What it does.** Any RetroArch `.slangp` preset (and a legacy `.glslp`) can be chosen as the global shader on Android and on Linux. A preset draws on the game's own picture by default (`surface`). One line in its source, `#pragma thimsy_target composition`, makes it draw over the whole screen instead. So does the preset key `thimsy_target = "composition"`.
- **The menu (OA-74, in the shape Android built, OA-78).** Global Shaders gets, for the custom preset that is on, an **Apply To** row: **Preset's Choice**, **Just Games** (surface) or **Whole Screen** (composition). It is one property, `persist.gammaos.shader.custom.target`, cleared when a new preset is chosen. Just Games adds a **Shape** row; Whole Screen keeps Resolution Scale and Scanline Density. Global Shaders > Parameters has one slider per `#pragma parameter`, saved per preset in Nano's own override file. Nothing is written to the preset or shader files. Reset to Defaults returns the target and the values to the preset's own. A change is a runtime input: nothing recompiles (section 9).
- **Native pixels for surface presets (OA-78).** A preset on Just Games runs on the game's native pixels, rebuilt from the detected pixel grid, and its output is drawn at the picture's display size (7.3). 4:3 and 8:7 Cropped get the same detection behind a **Sharpen Pixels** row, off by default.
- **Order of precedence for the target:** the menu's choice, then the preset key, then the pragma, then `surface` (3.6).
- **How.** One compiler, `thimsy-shaderc`, turns a preset into a cached **bundle**: GLSL ES source per pass, plus a manifest that says how to bind and size everything. SPIR-V exists only inside the compiler, so no device needs Vulkan. The runners on both builds only draw what the bundle says.
- **Where the shared code lives.** `nano/shaderc/` (the compiler), `nano/shade/ShadeBundle.h` (the bundle parser), `nano/shade/ShadeChainPlan.h` (the per-frame plan: pass sizes, formats, history and feedback, uniform values), the GL runner itself in `nano/shade/gl/` where Android can compile it (5.6), and the compile launch policy in `nano/shade/` with only spawning behind `nanoplat` (4.10). The target precedence and the per-preset override file are in `nano/shade/GlobalShaderModel.h`, and the Parameters sub-menu is in shared Nano (9.9). The pixel-grid detector and its planning maths go in `nano/shade/PixelGrid.h` (7.3). Each build keeps only its import and hand-back: the overlay hook on Linux, RenderEngine on Android.
- **Phases.** Linux SL1 to SL4 at the first Linux build (Linux v1, OA-70 and OA-74); the Parameters sub-menu comes in SL3. Android SA0 to SA3 in the AOSP windows after it. Android's Apply To, Shape and Sharpen Pixels rows, and surface presets on native pixels, are already written (ad08f59, OA-78), ahead of SA1. Section 13.
- **Status.** Design (OA-74). SL1 written (CU-SHADERC, 2026-12-08), its tests that need no glslang run on GitHub; SL2 written, uncompiled (CU-SHADE-CHAIN, 2026-12-08); SL3's shared launch policy written and tested in the cloud (`nano/shade/ShadeCompile.h`, CU-W40-D6-1, 2026-12-11), as are thimsy-session's runner (the `ShaderCompile` module, CU-W40-D6-2, 2026-12-11) and Nano's wiring (the moments, the spawn, the roots, `Cap::CustomShaders`, the row's status, CU-W40-D6-3, 2026-12-11), and the override file per preset with tests 12.7 and 12.8 and the Custom Shader row's target info (CU-W40-D6-4, 2026-12-18; CU-GROUP-W40-3 and -9, 2026-12-22): host tests only, not on a device. Left of SL3: `--panel` (still passed as 0). SL4 and Android's SA phases not written.

**Decisions the owner is asked to make** (section 17, each with a recommendation):
- Q1: ship Android's composition and surface runners together;
- Q2: leave Nano's Quick Menu unshaded under composition on Android, as on Linux;
- Q3: **answered by OA-75, reversed by OA-78**: a surface preset runs on the game's native pixels, rebuilt from the detected pixel grid; native-size rendering in the emulators is still not pursued (7.3);
- Q4: glslang and SPIRV-Cross, not rslc;
- Q5: one Custom row;
- Q6: border wrap by default;
- Q7: **answered by OA-75**: no second copy of RetroArch's shaders; the presets RetroArch itself ships are used;
- Q8: **answered by OA-74** (parameters saved per preset, with Reset; section 9);
- Q9: no content wildcards in v1;
- Q10: one set of property names;
- Q11: **answered by OA-74** for the preset-level `thimsy_target` key (3.3); its `thimsy_builtin` part is still open;
- Q12: what a surface preset does on Nano's home;
- Q13: integer lowering, so GLES 2 games get custom presets;
- Q14: which built-in types get the Apply To row (9.8);
- Q15: **answered by OA-79**: Android's Apply To shape on both builds, one property cleared on a new preset, in place of OA-74's per-preset target;
- Q16: **answered by OA-79**: one C11 copy of the pixel-grid detector for both builds, with Android moving to it. Until SA1, nano-144's C++ (`ThimsyPixelGrid.cpp` in the merged patch) is the reference the C copy follows, and the commit `pixel_grid_parity` takes it from moves with each sync. Open at W39-SYNC035B: `nano/shade/PixelGrid.c` is at PIXGRID-15 and lags nano-144's builds 49 and 50 (wide spans and `GridType::Sharp`, snap-back after toasts, re-checking suspect locks, nearest grids held at 2.5x: `pixel_grid_plan.md` sections 17 and 18), so the parity test fails against the merged patch until they are ported (TODO.md);
- Q17: **answered by OA-79**: every surface preset runs on the native pixels, with no way for a preset to opt out.

**Citation keys.**
- `P:N` is line N of `patches/thimsy/0001-thimsy.patch` on `linux` at `e431ccd`.
- `RE:` is GammaOS's base renderengine at `https://raw.githubusercontent.com/TheGammaSqueeze/GammaOSNextDistribution-14/0bc531e2d64698316f28cedc8992ffa0e44f1a76/frameworks/native/libs/renderengine/skia/` (`filters/` for the `Gamma*` engines). `SF:` is `frameworks/native/services/surfaceflinger/` at the same commit.
- `GS:` is `docs/linux/global-shaders.md`, `SHADE:` is `linux/src/libthimsy-shade/`, `PS3:` is `nano/NanoMenuPS3Menu.cpp` and `GSM:` is `nano/shade/GlobalShaderModel.h`, all on branch `step/w26-shaders` at `f28c533`. They are not on `linux` yet; this document's references to them hold once W26 merges.
- `DECISIONS.md` line numbers are on `linux` at `68596c6`.
- `AP:N` is line N of `patches/thimsy/0001-thimsy.patch` on the Android branch `claude/global-shader-locking-fix-b24c3c` at `ad08f59` (OA-78), and `PGP:` is that branch's `pixel_grid_plan.md`. Read with `git show`; nothing there is built or run on a Cube yet.
- `PLAN:` is `global_shader_extension_plan.md`. `RA:` is RetroArch at tag `v1.22.2` (`https://raw.githubusercontent.com/libretro/RetroArch/v1.22.2/`). `SLANG:` is `https://raw.githubusercontent.com/libretro/slang-shaders/master/README.md`.

---

## 0. The requirement and the rules it sits under

- **OA-74** (`DECISIONS.md`:1453-1462). The owner: "Create a design document for supporting RetroArch slang filters in Android and Linux with the Pragma directive that we discussed. Add it to the to-do list. Note that this is for the V1 Linux build. Let's go ahead and tackle it on the first build, but don't implement it." The shape agreed, as recorded there:
  - one preset format, RetroArch `.slangp`, with `.glslp` still read;
  - one shared compiler, `thimsy-shaderc`, which goes through SPIR-V internally and writes GLSL ES, so no device needs Vulkan, and caches a **bundle**;
  - thin runners: Linux's `libthimsy-shade` in the hook, and Android's GLES chain reading the same bundles, with SkSL output only where an Android device's SurfaceFlinger draws with Vulkan;
  - `#pragma thimsy_target surface|composition`, read by the compiler, recorded in the bundle and honoured on both builds.
- **OA-74, the default and the name.** A preset with **no pragma draws on the game's surface**; `#pragma thimsy_target composition` is needed to draw over the whole screen. This reverses PLAN section 4 rule 4 on both builds. The pragma is `thimsy_target`. No code reads a `gammaos_target` pragma today, so no old name is kept as an alias.
- **OA-74, the paths.** Android already has both paths: `GammaShaderMode` Off/Surface/Composition (P:184372-184402) and the per-layer `ThimsySurfaceFilter`. Today the shader type picks the path (4:3 and 8:7 Cropped draw on the surface, every other type on the composition). The pragma generalises that choice from per-type to per-preset.
- **OA-74, the Parameters sub-menu** (`DECISIONS.md`:1459-1462). The owner: "add to the design the ability to toggle the pragma directive for a shader that's turned on between surface and composite without writing to the shader file. Also the ability to add values to the input parameters of the shader. This would exist in a sub-menu of global shaders under a name that makes sense, like parameters." And: "the user will see option just games, and the other option will be whole screen." Recorded:
  - a **Parameters** sub-menu under Global Shaders, on both builds, for the shader that is on;
  - a target row with two options, **Just Games** (surface) and **Whole Screen** (composition). It starts at what the preset declares (Just Games when nothing). A change is saved per preset as an override, never written to the shader or preset files. Reset returns it to the preset's own target. *Changed by OA-78, confirmed by OA-79 (Q15):* the choice is one property, cleared on a new preset, with a third option, Preset's Choice, as Android built it (9.3);
  - a value row per `#pragma parameter` input, saved per preset, with Reset to the preset's own values;
  - **precedence for the target:** the menu's choice, then the preset key, then the pragma, then surface.

  This answers Q8 and Q11 (the `thimsy_target` key), and section 9 designs it.
- **OA-78, native pixels (2026-12-06, relayed from the owner's Android global-shader session).** The owner: "Turn off grid reconstruction by default (only necessary for shaders that require it)", and users' own global shaders run on the same grid reconstruction, without recompiling anything. A surface preset runs on the game's native pixels, rebuilt from the detected pixel grid; 4:3 and 8:7 Cropped detect only with Sharpen Pixels on. This reverses OA-75 Q3's "finished frame" rule for surface presets (7.3).
- **OA-70:** every global shader and every global-shader feature is in Linux v1.
- **OA-72:** same behaviour on both builds. An exception is allowed only where a platform truly cannot do it, and it is recorded in `FEATURE-GAPS.md`.
- **OA-73:** shared code through `nano/` and `nanoplat`. Tests only where they are effective.
- **OA-69 Q12:** no compositor in the Linux frame path, and no per-frame GPU work unless a feature the user turned on needs it.

> The earlier discussion used `gammaos_target` and a composition default; OA-74 changed both. This document uses `thimsy_target` with a **surface** default.

---

## 1. Goals and non-goals

### Goals

1. **Any RetroArch slang preset runs as a global shader on both builds**, with every preset feature RetroArch 1.22.2 has for GL: scale types, filters, wrap modes, mipmaps, float, sRGB and the `#pragma format` targets, aliases, `frame_count_mod`, LUTs, `OriginalHistory#`, `PassOutput#`, `PassFeedback#`, `#pragma parameter`, `#reference` and parameter overrides.
2. **One compiler and one bundle format**, in shared code. Their output is byte-identical on both builds for the same inputs, because both builds compile shaderc and its glslang and SPIRV-Cross from the same pinned sources with the same flags (4.1).
3. **Thin runners.** A runner binds what the bundle tells it to bind. It never parses a preset, never reflects a shader and never compiles from slang. The per-frame logic (sizes, formats, history, feedback, uniform values, budget) is one shared planner (5.6), so the two builds cannot drift.
4. **The pragma chooses the target per preset.** `surface` is the default. The preset key and the menu can override it (3.6). The choice is known before composition strategy is selected (PLAN section 5).
5. **The same menu in Nano on both builds,** with the values saved per preset, the target as one property (OA-78), and nothing written to the preset's files (9).
6. **No CPU sync, readback or Vulkan requirement** in any runner's frame path. The pixel grid's readback is asynchronous and never waited on (7.3.2).
7. **The built-in types become presets later,** with proof that they look the same.
8. **A surface preset runs on the game's native pixels** (OA-78, 7.3), on both builds.

### Non-goals

- `.cgp` (Cg) presets. They are refused with `parse_fail`, reason "Cg presets are not supported".
- HDR and sensor semantics from RetroArch's unreleased master (`HDRMode`, `PaperWhiteNits`, `Gyroscope` and the rest; section 4.6). They are bound as 0, and a preset that reads them still runs.
- Subframes: `TotalSubFrames` and `CurrentSubFrame` are always 1.
- Running a global surface preset and a global composition preset at the same time. PLAN section 5 keeps separate slots for later.
- Per-app profiles and touch remapping through the projection (PLAN sections 6 and 11). They stay later work. The crop for custom presets (PLAN section 7) is no longer a non-goal: OA-78's Shape row gives a surface preset the 4:3 or 8:7 crop (9.2).
- Changing RetroArch's own in-game shader pipeline. It stays independent (PLAN section 5; `GS:96-105`).
- Shading Nano's Quick Menu on Linux. The menu stays on its own plane (`GS:120-127`).
- Showing games a rotated (landscape) screen (OA-70).
- Compiling slang inside SurfaceFlinger, or inside a game's process.

---

## 2. Preset formats accepted

| Format | Read | Notes |
|---|---|---|
| `.slangp` with `.slang` passes | yes: the canonical format | everything in sections 3 and 4 |
| `.glslp` with `.glsl` passes | yes | RetroArch's legacy GLSL. Each `.glsl` holds both stages behind `#if defined(VERTEX)` and `#if defined(FRAGMENT)`. shaderc preprocesses it and emits it as GLSL ES without SPIR-V, as `GS:230` plans. The legacy uniform and sampler names (`MVPMatrix`, `Texture`, `OrigTexture`, `PassNTexture`, `PassPrevNTexture`, `PrevNTexture` and the rest; `RA: gfx/drivers_shader/shader_glsl.c`) map to the same bind table as slang (4.5), so the runners have one binding scheme. `PassFeedback` does not exist in `.glsl` |
| `.cgp` with `.cg` | no | `parse_fail`, reason "Cg presets are not supported" |

The format is chosen by extension, case-insensitively, as RetroArch does (`video_shader_get_type_from_ext`, `https://raw.githubusercontent.com/libretro/RetroArch/master/gfx/video_shader_parse.c`). A preset may not mix formats: a `.slangp` whose pass is a `.glsl` file gets `parse_fail`.

### 2.1 Preset keys

**Per-pass keys,** as RetroArch's `video_shader_parse_pass` reads them (`video_shader_parse.c`, master):
- `shaderN` (required);
- `aliasN`, `wrap_modeN`, `mipmap_inputN`, `frame_count_modN`, `filter_linearN`;
- `srgb_framebufferN`, `float_framebufferN`, `rgb10_framebufferN` (the last for `.slang` only);
- `scale_typeN`, `scale_type_xN`, `scale_type_yN`, with the values `source`, `viewport`, `absolute` or `original`; any other value is an error;
- `scaleN`, `scale_xN`, `scale_yN`;
- `use_simulated_resN`, which is accepted and ignored.

**Preset-level keys:**
- `shaders` (required, and only in the root file);
- `textures`, a semicolon list, with each LUT's `<id>`, `<id>_linear`, `<id>_mipmap` and `<id>_wrap_mode`;
- `feedback_pass`, which is read; *(unverified: what RetroArch's runtime does with it; recorded, not used)*;
- `hdr_mode`, which is ignored;
- **`thimsy_target`**, Thimsy's own key, accepted by OA-74 (section 3.3);
- **`thimsy_builtin`**, Thimsy's own key for the shipped built-ins only, **proposed** (section 11.1).

**Parameter values.** Every `#pragma parameter` id is looked up as a preset key, which is how current RetroArch reads them (`video_shader_load_current_parameter_values`). An old `parameters = "a;b"` list line is accepted and changes nothing.

**`#reference`.**
- References are followed to depth 16, as RetroArch's `SHADER_MAX_REFERENCE_DEPTH` allows; the depth limit also guards against cycles.
- A file may have several `#reference` lines. The first leads to the root, the preset with the passes; only the root may define `shaders`. The later ones bring parameter values and texture paths only: they may name a file of any extension (often `.params`), and one that is not there is left out with a warning.
- Override files apply in post-order: a file wins over the files it references, a later `#reference` over an earlier one, and the file the user picked over all.
- A relative path resolves against the directory of the file that holds the `#reference` line.

**Wildcards (`$...$`)** follow RetroArch's rule: a path is replaced only when it contains `$`, and the replaced path is used only if it exists. v1 substitutes:

| Wildcard | Value in v1 |
|---|---|
| `$PRESET-DIR$` | the name of the preset's folder |
| `$PRESET$` | the preset's name |
| `$VID-DRV$` | `glcore` |
| `$VID-DRV-SHADER-EXT$` | `slang` |
| `$VID-DRV-PRESET-EXT$` | `slangp` |
| `$CORE-REQ-ROT$`, `$VID-ALLOW-CORE-ROT$`, `$VID-USER-ROT$`, `$VID-FINAL-ROT$` | `0` |
| `$SCREEN-ORIENT$`, `$VIEW-ASPECT-ORIENT$` | from the panel |

The content wildcards (`$CORE$`, `$GAME$`, `$CONTENT-DIR$`, `$CORE-ASPECT-ORIENT$`) are left unreplaced in v1, so RetroArch's fallback to the original path applies (question Q9).

---

## 3. `#pragma thimsy_target`

### 3.1 Grammar

The grammar applies to a line of a `.slang` or `.glsl` file, or of any file either one includes:

```
target-line  := ws* "#" ws* "pragma" ws+ "thimsy_target" ws+ value ws* comment? EOL
value        := "surface" | "composition"
comment      := "//" any-char*
ws           := " " | "\t"
```

- **Case.** Keywords and values are case-sensitive ASCII. `Surface` is an error, not a synonym.
- **A bad line.** A line that starts `#pragma thimsy_target` and does not match the grammar is an error. That covers a missing value, a second token, a `/* */` comment and an unknown value. The error is `parse_fail` with the reason `<file>:<line>: thimsy_target: expected surface or composition`.
- **Lines that are not the pragma.** A line with a different word after `#pragma` (for example `#pragma thimsy_targets`) is not this pragma. It is passed through like any unknown pragma (3.5).

### 3.2 Rules

These replace PLAN section 4 "Parsing rules" for both builds; the numbers match the plan's.

1. **Metadata, read by the compiler only.** `thimsy-shaderc` reads the pragma in the same text pass that resolves `#include` and `#pragma include_optional`. That pass runs before the source is split by `#pragma stage`, so a declaration on a shared line counts for both stages. Runners never see the pragma. The bundle's `target` line (5.2) records the preset's own target; the runners draw to the **effective** target, which Nano publishes with the bundle key (3.6, 4.11).
2. **Stripped, with the line kept.** The line is replaced by spaces up to its newline before the source reaches glslang or the GLSL ES emitter, so compiler line numbers stay right. RetroArch's legacy GLSL backend does the same with `#pragma parameter` (`gl_glsl_strip_parameter_pragmas`, `RA: gfx/drivers_shader/shader_glsl.c`).
3. **Stored as one value per preset:** `surface` or `composition`, with where it came from (`preset`, `pragma` or `default`). The menu's override adds a fourth origin, `menu`, at run time only; it is never in the bundle (3.6).
4. **Absent everywhere means `surface`** (OA-74; this reverses the plan's rule 4).
5. **Unknown values and contradictions are load errors** (`parse_fail`) with a clear reason.
6. **One target per preset.** Every declaration in every pass, and in every file those passes include, must give the same value. A pass without one inherits it. If two passes disagree, the result is `parse_fail` with the reason `thimsy_target: <file>:<line> says composition, <file>:<line> says surface`.
7. **Conditionals are not evaluated.** Includes and pragmas inside `#if`/`#ifdef` are still processed, as RetroArch's include pass does (`https://docs.libretro.com/development/shader/slang-shaders/`). So a declaration inside a conditional still counts. Preset authors are told not to put one there.
8. **Read once per compile and cached in the bundle.** A change to any source file changes the cache key (4.9), so the target is never stale.
9. **The same rules apply to `.glslp`.** The pragma is read from each `.glsl` file the same way.

### 3.3 The preset key (OA-74; was question Q11)

OA-74's order of precedence names the preset key, so the key is part of the design. It was proposed as Q11; that question is answered.

`thimsy_target = "surface"` or `thimsy_target = "composition"` may appear in a `.slangp` or `.glslp` file, with the quotes optional as in RetroArch's config syntax.

- **In a `#reference` chain,** the outermost file's value is the preset's value, as with a parameter override.
- **If the preset key and the source both declare a target, the key wins** (OA-74: the preset key comes before the pragma). This is a change from the first draft, which made a disagreement `parse_fail`. shaderc writes a `warning:` line to the status file naming both (4.11), so the user can see why a preset does not draw where its source says. A bad key value (`Surface`, an unknown word) is still `parse_fail`.
- **Pass disagreements are still errors.** Rule 6 of 3.2 is about the sources: two passes that declare different pragmas are `parse_fail` even when a preset key would override both, because the sources contradict each other.
- **Why the key exists.** It lets a user run a pragma-less upstream preset over the whole screen as a file that can be shared, without editing its sources. The user writes a small preset with `#reference "crt-geom.slangp"` and `thimsy_target = "composition"`. For a choice on one device only, the menu's Whole Screen option (9.3) does the same with no file at all.

### 3.4 What the two values mean

| | `surface` (the default) | `composition` |
|---|---|---|
| **Input (`Original`)** | the game's native pixels, rebuilt from the pixel grid detected in its picture, turned upright (OA-78, 7.3). On an axis that does not lock, the game's own pixels on that axis: on Linux the plane's source rectangle (7.2); on Android the layer's buffer with its crop and transform undone (8.5) | the image the user sees: on Android the composed display; on Linux the game's whole frame as the display shows it, at the mode's size, with the bars around a plane-scaled picture included (7.2) |
| **Output (`viewport`, `FinalViewportSize`)** | the picture's size on the screen, drawn in the picture's place | the whole output (Android: the display's output surface; Linux: the whole mode, committed full screen) |
| **Nano's Quick Menu and button map** | not shaded, on both builds | Android: shaded today (question Q2); Linux: not shaded, because the menu is on its own plane |
| **Other Android layers (status bar, toasts, other apps)** | not shaded | shaded |
| **Android composition cost** | forces client composition for the game's layer only (P:186872) | forces client composition of the whole display (`gammaCompositionShaderOn`, P:187018-187051) |

### 3.5 Compatibility with other hosts

- **RetroArch.** A `.slang` file carrying the pragma still runs in stock RetroArch. Its `glslang_build_stage_source` drops only `#pragma stage`, `name` and `format`, and passes any other pragma (`parameter` included) to glslang, which ignores it (`RA: gfx/drivers_shader/glslang_util_cxx.cpp`:40-90).
- **GLSL.** The GLSL ES 3.00 specification (section 3.4) says an unrecognised pragma is ignored, and only the `STDGL` prefix is reserved.
- **librashader** skips any pragma it does not know (`https://raw.githubusercontent.com/SnowflakePowered/librashader/master/librashader-preprocess/src/pragma.rs`).
- **The preset key.** RetroArch ignores preset keys it does not know *(unverified: whether it logs a warning)*.
- **Not checked:** whether glslang warns about the pragma *(unverified)*. Thimsy strips it before glslang sees it, so it does not matter here.
- **Name clashes.** No other host was found using a `thimsy_target` pragma.

### 3.6 Order of precedence (OA-74)

The effective target is the first of these that is set:

| Order | Source | Where it is read | Who resolves it |
|---|---|---|---|
| 1 | the menu's choice: Just Games or Whole Screen (9.3); Preset's Choice sets none | `persist.gammaos.shader.custom.target` (OA-78; was the per-preset override file) | Nano's launch policy, through the shared model (9.9) |
| 2 | the preset key `thimsy_target` (3.3) | the `.slangp` or `.glslp`, outermost file of a `#reference` chain | shaderc |
| 3 | the pragma `#pragma thimsy_target` (3.1) | the sources and their includes | shaderc |
| 4 | `surface` (OA-74) | — | shaderc |

- **Two steps, one rule.** shaderc resolves orders 2 to 4 and writes the result in the bundle as the preset's own target (`target` and `target-from`, 5.2). Nano applies order 1 on top and publishes the effective target with the bundle key (4.11). Both steps call one shared function, `gs_target_resolve()` (9.9), so the order is written once.
- **The preset's own target** is what orders 2 to 4 give. It is what the Apply To row's Preset's Choice gives, and what Reset to Defaults and a new preset return to (9.5).
- **The resolved target is published** in `sys.gammaos.shader.custom.target_now` (`surface` or `composition`), which Nano reads to pick the rows to show (9.2). On Android SurfaceFlinger publishes it (`gammaCustomTarget`, AP:221263); on Linux the launch policy does, with the bundle key.
- **As Android built it (OA-78).** Until shaderc reaches Android (SA1), SurfaceFlinger resolves all four orders itself from the preset file and its sources (`resolveTarget`, AP:221244), reading the file again at most once a second. That reader is lenient where 3.1 and 3.2 are strict: values are matched without case and with quotes, an unknown value is skipped, and the first pragma found wins. Once shaderc writes the bundle on Android, the strict rules apply there too and the two builds agree.
- **The origin** of the effective target (`menu`, `preset`, `pragma` or `default`) is kept for diagnostics: Nano's log line when it publishes, and the bundle's `target-from` for orders 2 to 4.

---

## 4. The compiler: `thimsy-shaderc`

### 4.1 What it is and where its source lives

- **What it is:** a command-line program, C++17, licensed MIT, that turns one preset into one bundle. glslang and SPIRV-Cross are in C++, so this is the I12 split `GS:463` already records.
- **Where its source lives:** `nano/shaderc/`, shared between the builds (OA-73). It is built as:
  - **Linux:** a Buildroot package in the BR2_EXTERNAL tree, installed as `/usr/bin/thimsy-shaderc`.
  - **Android:** an AOSP `cc_binary` named `thimsy-shaderc`, installed as `/system/bin/thimsy-shaderc`, and run as an init service (4.10). How an AOSP module reaches the shared `nano/` sources is the same question Nano's own AOSP build already answers *(unverified for a `cc_binary` outside Nano's module; a build-window check)*.
- **shaderc builds its own glslang and SPIRV-Cross; it does not reuse GammaOS's libraries.** GammaOS's `libspirv_cross_ra` is itself built with `-fno-exceptions -fno-rtti -DSPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS` (`GH external/spirv-cross/Android.bp`:21-32), and `librenderengine` repeats the define (`renderengine/Android.bp`:137). In that build every SPIRV-Cross refusal is an `abort()`, not an exception. shaderc must catch refusals: the ES 1.00 attempt (4.7), the retry at ES 3.10, and the slang semantic checks. Linked against `libspirv_cross_ra`, shaderc would abort on nearly every preset, since ES 1.00 is refused for almost every pass (4.7). So:
  - shaderc's glslang and SPIRV-Cross are static libraries of its own (`libthimsy_glslang`, `libthimsy_spirv_cross` on AOSP; the two Buildroot recipes below on Linux), built from **the same pinned sources** with **the same flags** on both builds: exceptions and RTTI on, and no `SPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS`;
  - the AOSP modules are `host_supported`, so the same code also builds on the host (11.1, 12);
  - the pin is the commits GammaOS's `external/glslang` and `external/spirv-cross` carry, so shaderc's output matches what GammaOS's own engines saw *(unverified: those commits are not recorded in GammaOS's Android.bp; read at the build window)*. If they cannot be identified, both builds pin to the commits RetroArch 1.22.2's `deps/` carries.
  - `libglslang_ra` and `libspirv_cross_ra` stay as they are for `librenderengine` until the Vulkan chain retires (8.6).
- **Why not inside SurfaceFlinger** (the opposite of today's Vulkan chain, which compiles there on the composition frame, `RE:filters/GammaVulkanShaderChain.cpp:1474-1501`):
  - inside `librenderengine` every SPIRV-Cross refusal on a bad preset calls `abort()` and kills SurfaceFlinger (above; `GH external/spirv-cross/spirv_cross_error_handling.hpp:42-60`);
  - a compile also stalls composition;
  - in a separate process, a crash or a hang only fails that bundle.
- **Buildroot needs two new recipes.** Buildroot 2026.08.2 (the fork's pin, `linux/build.sh:60-62`) has no target `glslang`, `spirv-cross` or `shaderc` package; neither does master. It has `spirv-tools` and a host-only `python-glslang` (`https://raw.githubusercontent.com/buildroot/buildroot/2026.08.2/package/python-glslang/python-glslang.mk`). So two recipes are needed:
  - `glslang`: target CMake, built like `python-glslang` but with the optimizer off (`ENABLE_OPT=OFF`), so `spirv-tools` is not needed, with exceptions on (upstream's default) *(unverified option name for the pinned glslang)*;
  - `spirv-cross`: static, without its command-line tool, with exceptions on and without `SPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS` (upstream's default, and the same flags as the AOSP module above).

  These correct `GS:388`'s guess that Buildroot has glslang.
- **The rejected alternative, rslc.** RetroArch master has `rslc`, a C89 slang compiler with an MIT-style licence that emits GLSL ES directly. Its corpus census compiles 1631 of 1653 presets to SPIR-V (`https://raw.githubusercontent.com/libretro/RetroArch/master/samples/gfx/rslc_corpus/census.md`). It is in no RetroArch release (v1.22.2 lacks it), and its GLSL ES coverage is not reported. Question Q4 asks whether to revisit it.

### 4.2 Invocation and inputs

```
thimsy-shaderc --preset <path> --cache <dir> --meta <GammaShader>/.shader_param_meta
               [--sksl] [--panel <w>x<h>] [--max-mem <MB>] [--status <file>]
```

- **The preset:** the path in `persist.gammaos.shader.custom.preset`, unchanged on both builds. Android maps `/sdcard/` and `/storage/emulated/0/` to `/data/media/0/` (`RE:filters/GammaGLSLShaderChain.cpp:89-100`). Linux resolves Android paths through the path links (`GS:239`). As an Android init service (4.10), shaderc runs with `--preset-from-property` and reads the property itself, since init passes no per-start arguments.
- **`--sksl`, `--spirv`:** also emit SkSL or SPIR-V for a Vulkan RenderEngine (4.8). Only Android passes them, and only when SA0 found that the device needs them and SA2 built that route.
- **`--panel`:** the panel size, for the orientation wildcards only. A bundle does not depend on any size.
- **What it never takes:** GPU capabilities. A bundle carries every GLSL ES variant it can (4.7), and each runner picks one at load. So one cached bundle serves a game's context, Nano's home and an HDMI output alike.

### 4.3 Reading the files

**Allowed roots.** Files are read only under these roots, checked after `realpath`:
- the preset browser's three roots (P:47327-47340): `GammaShader`, RetroArch's shaders and RetroArch's config, plus the RetroArch Folder's config folder when it has been moved;
- the directory of the preset itself.

A path that resolves outside them is refused with `parse_fail`, reason `<path>: outside the shader folders`.

**Includes.**
- `#include "file"` and `#pragma include_optional "file"` resolve relative to the including file.
- `..` is allowed, within the roots. The slang-shaders corpus relies on it *(unverified count)*, even though the libretro docs call it undefined.
- Absolute paths are refused.
- The depth limit is 16, as in the Vulkan chain (`RE:filters/GammaVulkanShaderChain.cpp:256-349`). A cycle is detected from the stack of real paths.

**The text pass.** As RetroArch's `glslang_util.c` does, the pass:
- puts each included file's text in place;
- emits `#line N` after each include, using numeric file ids: GLSL ES has no file names in `#line`, so the ids are mapped back to names in error messages;
- handles every pragma (4.4).

### 4.4 Every pragma

| Pragma | Where | What shaderc does |
|---|---|---|
| `#pragma stage vertex\|fragment` | `.slang` | Splits the stages. Lines before the first `stage` are shared by both stages |
| `#pragma name <id>` | `.slang`, at most one per file | The pass alias. A preset's `aliasN` wins, as in RetroArch (`RA: gfx/drivers_shader/slang_process.cpp`:436-437, `shader_gl3.cpp`:2597-2602). RetroArch 1.22.2 has no `#pragma alias`, so shaderc does not read one; it is an unknown pragma like any other |
| `#pragma format <VK format>` | `.slang`, at most one per file | The pass's target format (4.5.3). Absent means `R8G8B8A8_UNORM` |
| `#pragma parameter ID "desc" initial min max [step]` | both formats | One parameter. A duplicate is allowed only if it is identical; the first pass that declares a parameter owns it; the limit is 1024, as in RetroArch since 1.9.7 (`RA: CHANGES.md`). Written to `.shader_param_meta` (9.1) |
| `#pragma include_optional "file"` | `.slang` | An `#include` that may be missing (RetroArch 1.20.0) |
| `#pragma thimsy_target surface\|composition` | both formats | Section 3. Stripped |
| Any other pragma | both formats | Passed to the compiler unchanged, as RetroArch does |

`stage`, `name` and `format` lines are removed from each stage's text, as RetroArch removes them (`RA: gfx/drivers_shader/glslang_util_cxx.cpp`:40-90). RetroArch leaves `#pragma parameter` lines in and glslang ignores them. shaderc blanks them as well (replaced by spaces, so line numbers hold), only so the text it hands glslang is the same whatever glslang's pragma handling; the result is the same.

### 4.5 Slang to GLSL ES

#### 4.5.1 Per pass

1. **glslang compiles each stage to SPIR-V,** with Vulkan rules and `EShMsgDefault | EShMsgVulkanRules | EShMsgSpvRules`, as RetroArch's slang path does (`RA: gfx/drivers_shader/glslang.cpp`:427). After `#version`, shaderc defines `_HAS_ORIGINALASPECT_UNIFORMS` and `_HAS_FRAMETIME_UNIFORMS`, as RetroArch 1.22.2 does. It also enables `GL_GOOGLE_cpp_style_line_directive`.
2. **SPIRV-Cross reflects the SPIR-V, and every resource is checked against slang's rules** (`SLANG:`):
   - at most one UBO and one push-constant block, the push block at most 128 bytes;
   - all resources in set 0;
   - `sampler2D` in the fragment stage only;
   - no SSBOs, images or atomics.

   Every UBO or push member the stage reads, and every sampler, must map to a known semantic (4.5.2) or to a parameter. A member it only declares gets no bind line and is not checked, as in RetroArch (`add_active_buffer_ranges`, `RA: gfx/drivers_shader/slang_reflection.cpp`). Otherwise the result is `compile_fail`, reason `<pass>: unknown uniform <name>`, as RetroArch rejects it. Member types must match their semantic: `MVP` a `mat4`; `FrameCount`, `Rotation`, `FrameTimeDelta` and the subframe counters `uint`; `FrameDirection` an `int`; `OriginalFPS` and the aspects `float`; sizes `vec4`; and no arrays (`validate_type_for_semantic`, `RA: gfx/drivers_shader/slang_reflection.cpp`:235-286).

   The same reflection also records, per pass, what rules out GLSL ES 1.00: `uint` anywhere (a declared `uint FrameCount` counts even if unused, because glslang keeps unused block members), `textureSize`, `texelFetch`, bit operations, integer outputs and integer targets. A pass with any of these never gets an ES 1.00 attempt (4.7).
3. **SPIRV-Cross emits GLSL ES** (`CompilerGLSL`), with the settings RetroArch's GL core driver uses on GLES 3 (`RA: gfx/drivers_shader/shader_gl3.cpp`:142-246, 317-334):
   - `es = true` and `version` 300 (or 310, or 100; 4.7);
   - default float and int precision `highp` in both stages;
   - `enable_420pack_extension = false`, so binding layouts are stripped.

   On top of RetroArch's settings, shaderc sets `emit_uniform_buffer_as_plain_uniforms = true` and leaves `emit_push_constant_as_uniform_buffer = false`. Every member then becomes a plain uniform the runner sets with `glUniform*`. This matches what `libthimsy-shade` does today (`SHADE:src/gl/runner.c`:282-382, 685-706) and avoids UBO buffers. **This is a Thimsy choice, not RetroArch's:** RetroArch's GL core keeps real UBOs, or flattens a block into a `vec4` array with `flatten_buffer_block` (`RA: gfx/drivers_shader/shader_gl3.cpp`:172-257).
4. **Stable names, chosen by Thimsy.** SPIRV-Cross is told the names to emit. RetroArch's GL core also renames, but with its own names (`RARCH_ATTRIBUTE_<location>`, `RARCH_VARYING_<location>`, `RARCH_PUSH_VERTEX` and `RARCH_PUSH_FRAGMENT`, `RARCH_UBO_VERTEX` and `RARCH_UBO_FRAGMENT`, `RARCH_TEXTURE_<binding>`; `shader_gl3.cpp`:172-257). Thimsy's names:
   - **Per stage.** The push block's instance is `TPV` in the vertex stage and `TPF` in the fragment stage; the UBO's is `TUV` and `TUF`. The plain uniforms are then `TPV.<member>`, `TPF.<member>` and so on, as the driver reports them. A member both stages use gets two bind lines (5.3), and the runner sets both. One shared name in both stages would make them one uniform, which GLSL ES 3.00 allows only if both stages declare it identically, precision included, and that is not guaranteed for two separately compiled stages.
   - Vertex inputs are renamed by location: `Position` at 0 and `TexCoord` at 1, the names the runner binds.
   - Varyings are renamed `TV<location>` in both stages. GLSL ES 3.00 links varyings by name, and the two stages are compiled separately; RetroArch renames them by location for the same reason.
   - Samplers keep their slang names, which the bind table lists.
   - **The gate.** The pixel tests against RetroArch (12.4) decide whether plain uniforms hold for the corpus. If they do not, the fallback is `flatten_buffer_block`, as RetroArch does, with the bind table giving each member's array offset.
5. **The two stages are merged into one file per variant,** `pass<i>.es300.glsl`:
   - each stage's `#version` line is removed;
   - the vertex text is wrapped in `#if defined(VERTEX)` and the fragment text in `#elif defined(FRAGMENT)`.

   **A separate, bare preamble for format 2.** The format-1 preamble (`SHADE:src/gl/runner.c`:168-190) declares `out vec4 ts_FragColor;` and its own precision lines for ES 3.00 fragment shaders. SPIRV-Cross's ES 3.00 fragment output declares its own `layout(location = 0) out highp vec4 FragColor;`. GLSL ES 3.00 (section 4.3.8.2) requires every output to have a location once there is more than one, so the format-1 preamble would make every format-2 pass fail to compile or link on a strict driver, and an integer output (`uvec4`, `ivec4`) makes it worse. So a format-2 pass gets only `#version`, the stage define (`#define VERTEX 1` or `#define FRAGMENT 1`) and `#line 1`: no `TS_*` macros, no outputs and no precision lines. Each pass's text is self-sufficient: SPIRV-Cross emits its own precision and outputs, and for a `.glslp` pass shaderc adds a default precision when the source declares none. The bundle records this with the `preamble bare` item (5.2), so the runner cannot apply the wrong one.
6. **`gl_FragCoord` in the last pass** sets `fragcoord-last` (`GS:145-155`). slang discourages `gl_FragCoord` (`SLANG:`), but some presets use it.

#### 4.5.2 Semantics: names, types and what each runner binds

`Original` is the chain's input and `viewport` is the chain's output rectangle, both as defined by the target (3.4).

| Slang name | Type | Bind kind (5.3) | Value on both builds |
|---|---|---|---|
| `MVP` | mat4 | `mvp` | The orthographic matrix that maps the 0..1 quad to clip space (5.4). A preset that moves `MVP` into its UBO is bound the same way |
| `OutputSize` | vec4 | `output-size` | The current pass's target `(w, h, 1/w, 1/h)` |
| `FinalViewportSize` | vec4 | `final-viewport-size` | The viewport |
| `FrameCount` | uint | `frame-count` | The runner's count of frames shaded, modulo `frame_count_modN` when set. It does not advance on Android's mirror replay (`gammaShaderReplay`, P:184403-184410) |
| `FrameDirection` | int | `frame-direction` | 1. Rewind is not known to the OS |
| `Rotation` | uint | `rotation` | 0, because every chain runs in the picture's logical orientation (`GS:145-155`) |
| `OriginalAspect` | float | `original-aspect` | `Original` width / height |
| `OriginalAspectRotated` | float | `original-aspect-rotated` | The same as `OriginalAspect`, because `Rotation` is 0 |
| `OriginalFPS` | float | `original-fps` | The game's measured present rate, a 1 s average, with 60 until measured; a gap of a second or more (the Quick Menu, sleep) is left out of it *(unverified that games' rates measure stably)* |
| `FrameTimeDelta` | uint | `frame-time-delta` | Microseconds between the game's last two presents |
| `TotalSubFrames`, `CurrentSubFrame` | uint | `subframes` | 1 and 1 |
| `Original`, `OriginalSize` | sampler2D, vec4 | `original` | The input (3.4) |
| `Source`, `SourceSize` | sampler2D, vec4 | `source` | The previous pass's output; `Original` in pass 0 |
| `OriginalHistory#`, `OriginalHistorySize#` | sampler2D, vec4 | `history:#` | The input # frames back. `OriginalHistory0` is `Original` |
| `PassOutput#`, `PassOutputSize#` | sampler2D, vec4 | `pass-output:#` | Pass #'s output this frame. Must be causal: shaderc rejects a pass that reads a later pass |
| `PassFeedback#`, `PassFeedbackSize#` | sampler2D, vec4 | `pass-feedback:#` | Pass #'s output from the previous frame, cleared to 0 on the first frame |
| `<alias>`, `<alias>Size`, `<alias>Feedback`, `<alias>FeedbackSize` | | `pass-output:#`, `pass-feedback:#` | shaderc resolves an alias to its pass index, so runners never see alias names |
| `<lut id>`, `<lut id>Size`, `User#` | sampler2D, vec4 | `lut:<name>` | The LUT |
| `<parameter id>` | float | `param:<id>` | The live value (9.1) |
| Master-only semantics (`HDRMode`, `BrightnessNits`, `SwapCount`, `Gyroscope` and the rest) | | `zero` | 0. Accepted so presets written for newer RetroArch still compile *(unverified: which of these the pinned slang-shaders commit uses)* |

**`.glslp` legacy names** map onto the same kinds:
- `MVPMatrix` → `mvp`;
- `InputSize` → the source size, as vec2;
- `TextureSize` → the source's texture size, as vec2;
- `OutputSize` → the output size, as vec2;
- `Texture` → `source`;
- `OrigTexture` → `original`;
- `PassNTexture` → `pass-output:N-1`;
- `PassPrevNTexture` → `pass-output` counted back from the current pass;
- `PrevTexture`, `PrevNTexture` → `history`.

The bind table records the vec2 form, so the runner sets two components.

#### 4.5.3 Preset options and target formats

- **`filter_linearN`** sets how pass N samples its inputs, as in RetroArch. Today's Vulkan chain applies it off by one (`RE:filters/GammaVulkanShaderChain.cpp`:1960-1965, 1072). Unset means `unspec`, which the runner resolves to linear *(unverified: RetroArch glcore's rule for an unset filter; the corpus pixel test, 12.4, settles it)*.
- **Scale.** A pass with no scale keys gets `source:1`, and the last pass `viewport:1` (the existing manifest default, `SHADE:include/thimsy/shade_core.h`:197-200; *unverified that it matches RetroArch for every pass*). `original` is a fourth scale type, which the format-1 runner lacks.
- **`wrap_modeN`:** `clamp_to_border` (the slang default, transparent black), `clamp_to_edge`, `repeat` or `mirrored_repeat`. Border needs GLES 3.2 or `EXT_texture_border_clamp` / `OES_texture_border_clamp`. Without either, the runner uses edge and notes it in the status reason. RetroArch's own GLES path always uses edge (`RA: gfx/drivers_shader/shader_gl3.cpp`). The choice is question Q6.
- **`mipmap_inputN`:** the runner calls `glGenerateMipmap` on the pass's input and samples it with the mipmap minification filter. `glGenerateMipmap` needs a level-0 format that is both colour-renderable and texture-filterable, or it raises `INVALID_OPERATION` (the GLES 3.0 specification's rule for `GenerateMipmap`).
- **Target formats.** `#pragma format` and the preset's framebuffer flags map to GLES internal formats; the preset flags win where they apply:

| Source | GLES internal format | Needs |
|---|---|---|
| `R8G8B8A8_UNORM` (the default) | `RGBA8` | — |
| `R8G8B8A8_SRGB`, `srgb_framebufferN` | `SRGB8_ALPHA8` | ES 3.00 |
| `R16G16B16A16_SFLOAT`, `float_framebufferN` | `RGBA16F` | `EXT_color_buffer_half_float` or `EXT_color_buffer_float` |
| `R32G32B32A32_SFLOAT` and the other 32-bit floats | `RGBA32F` and the like | `EXT_color_buffer_float` |
| `A2B10G10R10_UNORM_PACK32`, `rgb10_framebufferN` | `RGB10_A2` | ES 3.00 |
| `R8_UNORM`, `R8G8_UNORM` | `R8`, `RG8` | ES 3.00 |
| `R16_SFLOAT`, `R16G16_SFLOAT` | `R16F`, `RG16F` | as RGBA16F |
| the `*_UINT` and `*_SINT` formats | `R8UI` and the like | ES 3.00, with integer outputs in the shader |

  **Capability fallbacks.** Each is decided once at load by the shared planner (5.6) from the context's capabilities, and each adds a note to the status reason, the same text on both builds:

| Missing capability | Effect without a fallback | Fallback |
|---|---|---|
| rendering to a float or sRGB format | incomplete framebuffer | RGBA8, as `GS:366` plans |
| `OES_texture_float_linear`, for linear filtering of `RGBA32F`, `R32F`, `RG32F` (a pass's input, a feedback or a history read) | the texture is incomplete and samples black | nearest filtering for that input |
| a format that is colour-renderable and filterable, for `mipmap_input` on that input (for example a 32-bit float target without `OES_texture_float_linear`) | `glGenerateMipmap` raises `INVALID_OPERATION` | no mipmaps for that input: plain linear (or nearest, by the row above) |
| rendering to an integer format | — | none: `compile_fail` |

  Integer formats are never filterable in GLES, so a pass that asks for linear filtering of an integer input gets nearest for that input, as on any GL driver. Its own target's format changes nothing about how it reads its inputs.

#### 4.5.4 LUTs

- shaderc decodes each LUT (PNG, plus the other formats RetroArch's image loader reads that `stb_image` also reads) to raw RGBA8 in the bundle, so neither runner needs an image decoder (`GS:196`).
- `stb_image.h` (MIT or public domain) is vendored once in `nano/third_party/`, so decoding is identical on both builds *(an assumption: the corpus's LUTs are PNG)*.
- The image is stored top row first. The runner uploads it so that `texture(lut, uv)` matches RetroArch *(unverified: the row order RetroArch's glcore uploads; checked by the LUT preset in the pixel tests)*.
- `_linear`, `_mipmap` and `_wrap_mode` are recorded per LUT.

### 4.6 What a preset can use that a runner may not have

| Feature | Handling |
|---|---|
| A uniform name that maps to no semantic, in a `.slang` pass | `compile_fail`, as RetroArch's slang path |
| A uniform name that maps to no legacy name, in a `.glsl` pass | left unset, with a warning in `.shader_error`, as RetroArch's legacy GLSL path leaves an unknown uniform unset (it only looks up the names it knows, `RA: gfx/drivers_shader/shader_glsl.c`:197-230). The bind line is `bind <pass> <name> unset`, so the runner does not treat it as a mismatch (5.3) |
| HDR and sensor semantics from master | bound to 0 (`zero`) |
| More than 64 passes | `parse_fail`, as RetroArch's `GFX_MAX_SHADERS` 64 (`RA: gfx/video_shader_parse.h`:30); today's Vulkan chain also allows 64 (`RE:filters/GammaVulkanShaderChain.cpp:121-250`) |
| More than 64 LUTs | `parse_fail`, as `GFX_MAX_TEXTURES` 64 (`video_shader_parse.h`:34) |
| `OriginalHistory` deeper than 32 | `parse_fail`. RetroArch allows 128 (`GFX_MAX_FRAME_HISTORY`, `video_shader_parse.h`:42); 32 keeps the ring inside the memory budget, and no preset in the corpus is known to go deeper *(unverified; the corpus compile, 12.2, lists any that do)* |
| More than 2048 inputs (`bind` lines) over all passes, a shader file or a manifest over 1 MB, or a bundle over 64 MB | `compile_fail`, naming which. They are the runner's own limits (`ShadeBundle.h`'s `SB_MAX_BINDS`, `SB_MAX_SOURCE_BYTES` and `SB_MAX_BUNDLE_BYTES`), so shaderc never publishes a bundle the runner then refuses. shaderc names only the members a stage reads, so a preset whose passes each declare all of its parameters does not go over for that *(unverified; the corpus compile, 12.2, lists any that still do)* |
| A LUT wider or higher than the GPU's largest texture | the runner refuses the preset as `unsupported`, naming the LUT and both sizes; it would read black with no word of why |
| A chain bigger than the device's memory budget | the runner refuses it with `passes:<n>` (7.6) |

These limits replace the format-1 limits (32 passes, 128 parameters, 16 LUTs, history 16; `SHADE:include/thimsy/shade_core.h`:215-218).

### 4.7 GLSL ES 1.00 or 3.00, and per-GPU selection

- **3.00 always.** shaderc emits ES 3.00 for every `.slang` pass. SPIRV-Cross does not raise the version by itself when a pass needs ES 3.1 (an ES 3.1 built-in such as `textureGather`): it throws, for example "textureGather requires ESSL 310." (`GH external/spirv-cross/spirv_glsl.cpp`:7157-7170). shaderc catches that and retries the pass at version 310; the pass is then marked `es310`. Any other refusal is `compile_fail`.
- **1.00 only when reflection allows it.** shaderc tries ES 1.00 only for a pass whose reflection found nothing ES 1.00 lacks (4.5.1 step 2), so legacy code generation is never started on a pass that cannot pass. If SPIRV-Cross still refuses (for example "Unsigned integers are not supported on legacy targets.", `spirv_glsl.cpp`:5055, 7812, 14617), the refusal is caught and the pass simply has no 1.00 variant.
- **What that means in practice: almost no preset gets a 1.00 variant.** RetroArch requires `uint` for `FrameCount`, `Rotation`, `FrameTimeDelta` and the subframe counters (`RA: gfx/drivers_shader/slang_reflection.cpp`:235-286). Even libretro's `stock.slang` declares `uint FrameCount` in its push block, and glslang keeps unused block members, so the declaration alone rules out ES 1.00. The expected coverage of the 1.00 variant is a small minority of the corpus *(unverified figure; the corpus compile, 12.2, reports the count of presets whose every pass has a 1.00 variant)*. Consequences:
  - GLES 2 contexts (a GLES 2 game that falls back to Linux path S2, `GS:107-115`) run almost no custom presets. The built-ins are unaffected: they stay format 1 in v1 (13).
  - The SkSL path (4.8), if built from the 1.00 variant, would also run almost nothing.
- **Integer lowering (question Q13).** A shaderc step could rewrite the `uint` semantic members and their uses to `int` or `float`, in the source before glslang or in the SPIR-V, so that ES 1.00 (and SkSL from it) covers ordinary presets. It is not in the first build: no known Thimsy device runs a GLES 2 RenderEngine, and on Linux only GLES 2 games on path S2 need it. Q13 asks whether to add it later.
- **The bundle's `needs` line** is the lowest version every pass has a variant for: `es100` only when every pass has a 1.00 variant.
- **Per GPU, at load.** Each runner picks the highest variant its context supports: 3.10 if the context is ES 3.1 or later, else 3.00, else 1.00. If none fits, the status is `unsupported`, reason `needs GLES 3.0`. Who can run what:

| Context | GPUs | Bundles it runs |
|---|---|---|
| ES 3 | every Thimsy device known today: Mali-G57 (RG Cube), Mali-G52 (RK3566, S922X), Mali-G31 (RK3326, H700) on Panfrost, Adreno on Freedreno, the Android devices' Mali and Adreno GPUs (`multi_device_plan.md`:39-68). Panfrost's GLES 3.1 on Bifrost is *(unverified for the shipped Mesa)* | every bundle |
| ES 2 | Linux path S2 inside a GLES 2 game (`GS:107-115`); an Android device whose RenderEngine falls back to an ES2 context (`RE:SkiaGLRenderEngine.cpp`:217-253). No such device is known *(unverified)* | bundles marked `es100` only |

- **`.glslp` sources** get the version they ask for: `#version 100`, or `300 es` for 130 to 329, as RetroArch's legacy GLES path maps them (`RA: gfx/drivers_shader/shader_glsl.c`).

### 4.8 Vulkan RenderEngine devices: SkSL or SPIR-V, only if needed

- **When it is needed.** Android's GLES chain works only when Skia's RenderEngine runs on GL. On Vulkan it cannot get a GL texture and falls back to a plain blit (`RE:filters/GammaGLSLShaderChain.cpp`:1653-1657). A device needs SkSL only if its RenderEngine draws with Vulkan for a reason other than `custom-vk`. SurfaceFlinger chooses the backend once, at start (`SF:SurfaceFlinger.cpp`:930-1005), from:
  - `debug.renderengine.backend`;
  - then `persist.gammaos.renderengine.backend`;
  - then `custom-vk` (which forces Vulkan);
  - then the read-only `vulkan_renderengine` flag (FlagManager).
- **Vulkan can be chosen for reasons other than `custom-vk`.** `persist.gammaos.renderengine.backend` is a persistent override any user can set: Nano shows it as Settings > RenderEngine Backend (`nano/NanoMenuSettingsTree.cpp`:308-309), and the GammaShader menu's preferred-backend star is driven by `vk_ok` (comment at `SF:SurfaceFlinger.cpp`:688-694). Any persisted `skiavk` or `skiavkthreaded` selects Vulkan on any device that can run it. The read-only `vulkan_renderengine` flag can too.
- **No Thimsy device is known to need it by default.** Thimsy's patch sets none of these per device (a grep of P finds no `renderengine.backend`). Section 8.4 stops `custom-vk` from forcing Vulkan, so the expected answer is: none, unless the user persisted `skiavk`.
- **The per-device check (phase SA0, section 13)** reads the properties SurfaceFlinger already publishes: `sys.gammaos.renderengine.vk_ok` and `sys.gammaos.renderengine.active` (`vk` or `gl`), set once in `SurfaceFlinger::run()` (`SF:SurfaceFlinger.cpp`:687-700), with `active` refreshed per frame while a shader is on (P:184626-184643). It also reads `persist.gammaos.renderengine.backend`, `debug.renderengine.backend` and the flag. Both SA0 and the runtime treat any persisted `skiavk` value as a Vulkan RenderEngine.
- **When a bundle preset is chosen on a Vulkan RenderEngine** because of the persisted override, Nano shows the conflict on the Custom Shader row ("Needs the GL RenderEngine: Settings > RenderEngine Backend"), and does not change the user's setting itself *(a choice; the alternative, resetting the property when a bundle preset is picked, needs a SurfaceFlinger restart and overrides the user)*.
- **The SkSL route, if SA0 finds a device that needs it.** SkSL generated from the ES 1.00 variant would run almost no corpus presets, because almost no pass has a 1.00 variant (4.7). So a 1.00-based SkSL path is not designed. If SA0 finds such a device, phase SA2 picks one of these, in this order:
  1. **SkSL from the ES 3.00 variant,** using Skia's private ES3 runtime-effect option, which platform code can use *(unverified: that the Skia in this AOSP tree has the option and that RenderEngine can reach it; checked in SA2)*. The per-pass shader is `half4 main(float2 coord)`; each input is a child shader. A pass's `filter_linear`, `wrap_mode` and `mipmap_input` map onto how the child is made: `SkImage::makeShader` with the tile mode (`kClamp` for edge, `kDecal` for border, `kRepeat`, `kMirror`) and `SkSamplingOptions` (`SkFilterMode::kLinear` or `kNearest`, with `SkMipmapMode::kLinear` when `mipmap_input` is set and the image has mipmaps). Sampling is then `s.eval(uv * <s>Size.xy)`.
  2. **Integer lowering** (Q13), then SkSL from the 1.00 variant.
  3. **A Vulkan runner fed from SPIR-V stored in the bundle** (`pass<i>.vert.spv` and `pass<i>.frag.spv`, written only with `--spirv`), for Vulkan RenderEngine devices. That is the only case where a device would use Vulkan for shaders.
  A chain with any pass that the chosen route cannot express is `unsupported` on such a device.
- **SkSL is not built until a device needs it.** If SA0 finds none, `--sksl` and the SkSL runner are not built, and `GammaCustomShader` (the text-rewriting SkSL engine) is retired with the other old engines (8.6). `GammaVulkanShaderChain` retires only after SA0 has run (8.6).

### 4.9 Writing the bundle, and the cache

**Writing.**
- shaderc writes the bundle into `<cache>/<key>.tmp-<pid>/`, then renames it to `<cache>/<key>/`. The rename makes the bundle appear atomically; a runner never sees a partial bundle.
- **A concurrent compile of the same preset.** If the rename fails with `EEXIST` or `ENOTEMPTY`, another shaderc has already published the same key, which by construction holds the same bundle. shaderc treats that as success and deletes its temporary directory. A bundle there that is not whole (below) is replaced instead.
- shaderc writes `.shader_param_meta` and `.shader_target` **first**, before compiling anything, as `GS:236` plans for the meta. So the Parameters sub-menu's rows show even while a long compile runs.

**The key.** The cache directory name is the first 32 hex digits (128 bits) of `sha256(shaderc version, bundle format number, flags, the canonical path and contents of every file read)`. 32 digits keep the published property inside Android's 92-byte property value limit (4.11). The key includes paths, because includes, `#reference` and wildcards resolve against them and the bundle's `source` and `deps` lines name them. So **two presets at different paths never share a bundle,** even with identical contents. That costs a little cache space and keeps the key simple.

**Finding a bundle without hashing.** Hashing every file on each check is slow on SD cards. So:
- the cache keeps an **index**, `<cache>/index/<first 32 hex digits of sha256 of the preset's canonical path>`, a one-line file naming the preset's current key. shaderc rewrites it by atomic rename after each publish;
- a bundle carries `deps`, one line per file read: path, size, mtime in nanoseconds, and ctime in nanoseconds. A path that was looked for and not there (a later `#reference`, an optional include, a wildcard's path) has a line with three zeros: the bundle is reused while nothing is there, and shaderc runs again once a file is;
- the launcher (4.10) looks up the index, then reuses the bundle when every `deps` line still matches. On any change it reruns shaderc, which hashes the contents.
- **Coarse timestamps.** FAT keeps mtime to 2 s, so an edit within 2 s of the compile could keep the same size and mtime. As git does for its index, a `deps` line whose mtime is within 2 s of the bundle's own creation time counts as unproven, and the launcher reruns shaderc for it (a rerun whose hash matches only rewrites `deps`). *As written (CU-W40-D6-1): the time compared is the `deps` file's own mtime, which that rerun renews, so the next look reuses the bundle.* A file dated later than those 2 s (a PC whose clock is ahead, a device that starts with its clock behind) counts as proven: no rerun could pass its date, and an edit would give it the time of the edit.
- **A damaged bundle.** A bundle carries `files`, the size and name of every file the compile wrote (all but `deps` and the use stamp, which are written again), the manifest's line last so that a cut list shows. The launcher and shaderc both check it, one `stat` a file, before they reuse a bundle; one with a file missing or cut short, or with no list, is compiled again and replaced. Without the check a bundle the card had damaged was refused by the runner at every start for as long as its sources stayed the same. The runners do not read the list. It holds sizes, not hashes: bytes that changed inside a file of the same size are not noticed.

**What is not in the key.** Parameter values (they apply live as uniforms), the menu's target override, the panel and the GPU (the bundle carries every variant). shaderc never reads Nano's per-preset override file (9.6), so nothing the Parameters sub-menu saves can change a key or start a compile. Nothing shaderc emits depends on the target either: the target only changes what the runner binds to `Original` and the viewport, and how big the output is (3.4), all at run time. So one bundle serves both targets.

**Where the cache lives.**
- Linux: `/storage/.cache/thimsy/shaders/` (`GS:237`'s path; *unverified as final*). It is written only by shaderc's user (4.10) and read by the hook inside games.
- Android: **`/data/misc/thimsy/shaders/`**, owned by shaderc's own uid (4.10), mode 0750, readable by SurfaceFlinger's group and by Nano, and writable by nothing else. The cache is not put in `/data/media/0/GammaShader/`: anything there can be rewritten by any app with all-files storage access, and SurfaceFlinger parses the manifest and passes the GLSL to the driver's compiler. (Parsing `.glslp` from `/sdcard` has that exposure today; the bundle design should not make it the main input.) Only the user-facing files stay in `GammaShader`: `.shader_param_meta`, `.shader_target`, `.shader_params`, `.shader_error` and the per-preset override files (9.6). *(Unverified: the SELinux file context and the `surfaceflinger` read rule for `/data/misc/thimsy`; a build-window item.)*

**Eviction.** The eight most recently used bundles are kept (`GS:237`'s guess). *As written (CU-SHADERC-6):* shaderc, the cache's only writer, keeps the index, stamps use and evicts; the launch policy only reads. Use is stamped in an `atime` file, because SD cards are mounted `noatime` *(unverified)*. Index entries that name an evicted key are removed with it. Built-in bundles live in the image and are never evicted.

### 4.10 Where it runs, sandboxing and memory

**One launch policy, in shared code (OA-73).** When to compile, the index and `deps` check (4.9), eviction, the timeouts, and the mapping from shaderc's exit and status file to the published properties and Nano's texts live once, in `nano/shade/ShadeCompile.h` beside `GlobalShaderModel.h`, and Nano runs them on both builds. The moments are the same on both: a preset picked, a custom type enabled, boot with one already set, and a `deps` mismatch found on enable. A preset that was not there at the last look (its card or games drive not in yet) is looked up as at boot once it is. A target change on the Apply To row is not one of them: the policy only republishes the published value with the new target, and spawns nothing (9.7). Only **spawning and sandboxing** sit behind a `nanoplat` call (`spawnShaderCompiler()`), because that is what differs. This replaces `GS:238`'s plan that `thimsy-session` decides when to compile on Linux.

| | Linux (`nanoplat` asks `thimsy-session`) | Android (`nanoplat` starts an init service) |
|---|---|---|
| **Spawned by** | `thimsy-session`, which owns the cgroups, on Nano's request | init, as the service `thimsy_shaderc` (`oneshot`, `disabled`), which Nano starts with `ctl.start`. The service reads the preset from `persist.gammaos.shader.custom.preset` itself, so no argument has to pass through init *(unverified: that Nano's SELinux domain may set `ctl.start` for it; a build-window item)* |
| **Runs as** | user `nano`, no capabilities | its own uid, an OEM AID from `config.fs` (in 2900-2999), with the supplementary group `media_rw` so it can read the shader folders and write the user-facing files in `GammaShader`; its own SELinux domain; no capabilities *(unverified: the AID and domain; build-window items)* |
| **Memory** | its own cgroup, `memory.max` at 256 MB on devices with more than 1.5 GiB of RAM and 128 MB at or below *(guesses; measured in check SL-8)* | its own memory cgroup, through the service's `memcg.limit_in_bytes` option, at the same figures (cgroup v2 `memory.max`, or the v1 `/dev/memcg` limit, whichever the kernel has) *(unverified per kernel)*. **Not `RLIMIT_AS` or `RLIMIT_DATA`:** on 64-bit Android, bionic's Scudo allocator reserves several GB of `PROT_NONE` address space for its primary regions at the first `malloc`, which `RLIMIT_AS` counts, so a 128 or 256 MB limit would make allocator start-up fail before any compile *(the Android allocator's general behaviour; not checked against this tree's Scudo configuration)*. If the kernel has no memory cgroup, the fallback is an RSS watch: the launcher reads `/proc/<pid>/status` once a second and kills the process over the limit |
| **Time** | 60 s of wall time, then killed | the same |
| **Priority** | `nice 10`; `SCHED_IDLE` while a game runs | `nice 10`, through the service's `priority` option |
| **Output limit** | 64 MB per bundle (LUTs dominate) | the same |
| **Files** | reads only the allowed roots (4.3); writes only the cache and the user-facing files | the same |

The game, the runner and SurfaceFlinger never wait for shaderc. The runner keeps the previous chain, or none, until the bundle is published (`GS:428`, divergence 5).

### 4.11 Error reporting

shaderc writes a status file (`--status`). Its first line is one of `ok`, `parse_fail` or `compile_fail`. Up to 4 KB of `<file>:<line>: <message>` lines follow, with paths relative to the preset's directory. Every glslang and SPIRV-Cross refusal is an exception that shaderc catches and writes there (4.1), on both builds. Warnings (an unknown `.glsl` uniform, a capability fallback known at compile time) follow the first line too, prefixed `warning:`. A process that dies anyway (a crash, or killed by its limits) becomes `compile_fail` with the reason `crashed`, `out of memory` or `timed out`; the launcher captures stderr for it.

The launcher then publishes:

| Property (both builds; question Q10) | Value |
|---|---|
| `sys.thimsy.shader.bundle` | `<target>:<key>`, for example `surface:3f2a…` (32 hex digits), or empty on failure. `<target>` is the **effective** target: the menu's override when one is saved, else the bundle's own (3.6). The target and the key travel in **one value,** so a reader never pairs one bundle's target with another's key, and SurfaceFlinger learns the target without reading a file (8.2). A change on the Apply To row republishes this value with the same key and runs no compile (9.7). The runners know their cache directory and build the path from the key. The value stays under Android's 92-byte limit. Already planned for Linux (`GS:238`, as a path); new on Android |
| `sys.thimsy.shader.compile` | `compiling`, `ok`, `parse_fail` or `compile_fail` |
| `GammaShader/.shader_error` | the status file's message lines, which Nano shows (10) |
| `GammaShader/.shader_target` | one line, `<target> <origin>`, the preset's own target from orders 2 to 4 of 3.6. shaderc writes it with `.shader_param_meta`, after the text pass and before compiling. It is the target Preset's Choice stands for (9.3), the same as the bundle's `target` and `target-from` (5.2), so Nano has it while a long compile runs |
| `sys.gammaos.shader.custom.target_now` | `surface` or `composition`: the resolved target, for Nano's rows (3.6, 9.2). Published with `sys.thimsy.shader.bundle`. Android: SurfaceFlinger, until SA1 |

The runners keep publishing their own result (`ok`, `passes:<n>[/<max>]`, `compile_fail` for a driver link error, `unsupported`): `sys.gammaos.shader.status` on Android (`RE:filters/GammaGLSLShaderChain.cpp`:50-56), and the hook's status on Linux (`GS:357-375`).

---

## 5. The bundle format (format 2)

### 5.1 Layout

```
<key>/
  manifest              the items below, one per line
  deps                  size mtime_ns ctime_ns path, one line per file read (the path last, CU-SHADERC-5),
                        and 0 0 0 path for a path looked for and not there (4.9)
  pass0.es300.glsl      one file per pass and variant, both stages behind VERTEX / FRAGMENT
  pass0.es100.glsl      only when that variant compiled
  pass0.sksl            only with --sksl (4.8)
  pass0.vert.spv, pass0.frag.spv   only with --spirv (4.8)
  lut-<name>.rgba       raw RGBA8, top row first
  param_meta            a copy of the .shader_param_meta written for this preset
  files                 size name, one line per file above but deps, the manifest last (4.9)
```

### 5.2 Manifest items

Format 2 extends the format-1 manifest that `libthimsy-shade` already parses (`SHADE:include/thimsy/shade_core.h`:188-212).

| Item | Meaning |
|---|---|
| `thimsy-bundle 2` | **The first line.** A manifest without it is format 1, which is today's built-in bundles. A runner that does not know the number refuses the bundle with `unsupported`, reason `bundle format <n>`, not `parse_fail` |
| `target surface\|composition` | Required in format 2. The preset's **own** target, orders 2 to 4 of 3.6. The runners do not draw to it directly: they draw to the effective target published with the key (4.11), which is this value unless the menu overrides it |
| `target-from preset\|pragma\|default` | For Nano's info row and for diagnostics |
| `needs es100\|es300\|es310` | As in format 1 (4.7) |
| `geometry quad01` | The slang vertex contract (5.4). Format-1 bundles keep the runner's big triangle |
| `preamble bare` | The source contract (4.5.1 step 5): the runner prepends only `#version`, the stage define and `#line 1`. Required in format 2; format 1 keeps the `TS_*` preamble |
| `pass <i> <stem> scale=<x>,<y> filter=linear\|nearest\|unspec wrap=border\|edge\|repeat\|mirror mipmap=0\|1 format=<fmt> [alias=<name>] [mod=<n>] [final-logical] variants=<es100,es300,es310,sksl,spirv>` | Format 1's pass line with: `filter=unspec`; `wrap=edge` (format 1's `clamp`, which is still read); the `original` scale type; the formats in 4.5.3 (`rgba8`, `srgb8`, `rgba16f`, `rgba32f`, `rgb10a2`, `r8`, `rg8`, `r16f`, `rg16f`, `r32f`, `rg32f` and the integer formats); and `variants` |
| `bind <pass> <glsl-name> <kind>[:<index or name>] [vec2]` | The bind table (5.3) |
| `param <id> file:<id> <default> <min> <max> <step>` | Format 1's line. `<default>` is the preset's override if it has one, else the pragma's initial value: the preset's own value, which Reset to Defaults returns to (9.5). The same value is the `initial` field of `.shader_param_meta`. The description goes in `param_meta` |
| `builtin <type>` | As in format 1: parameters bound from the shared model by type. Built-in presets use it, from the proposed `thimsy_builtin` key (11.1) |
| `lut <name> <file> <w> <h> <filter> <wrap> <mipmap>` | As in format 1 |
| `history <depth>` | The highest `OriginalHistory#` read |
| `feedback <pass>` | One line per pass whose feedback is read |
| `fragcoord-last` | As in format 1 |
| `source <path>` | The preset, for status texts |
| `compiler <shaderc version> glslang=<ver> spirv-cross=<ver>` | Diagnostics |

Within a format the parser stays strict: an unknown item is refused (`SHADE:src/core/manifest.c`:288-321), so a mistake in shaderc shows up at once rather than being ignored. A new item means a new format number. shaderc and both runners ship in the same image, and the cache key includes the format number, so a newer shaderc never leaves an old runner a bundle it cannot read.

### 5.3 The bind table

Format 1 binds by plain uniform names that the runner knows (`SHADE:src/gl/runner.c`:282-382). Format 2 lists every uniform a pass reads and every sampler it declares, with the name the driver will report and what to put in it. For example:

```
bind 0 TUV.MVP mvp
bind 0 TPV.SourceSize source-size
bind 0 TPF.SourceSize source-size
bind 0 Source source
bind 2 TPF.PassOutputSize1 pass-output-size:1
bind 2 crt_glow pass-output:1
bind 3 TPF.BLOOM_STRENGTH param:BLOOM_STRENGTH
bind 3 shadowMask lut:shadowMask
```

A member that both stages read has one line per stage (4.5.1 step 4).

- **Why.** Only shaderc has the reflection, so semantics are resolved once, in shared code. The runners then need no slang knowledge and cannot disagree about a name. This is the "thin runner" OA-74 asks for.
- **A name the driver does not report** (optimised out) is skipped silently.
- **A name the driver reports that is not in the table** is a driver or shaderc mismatch. It gets `compile_fail`, reason `unbound uniform <name>`. There are two exceptions, and the runner leaves both at the driver's default. One is a `.glsl` pass's unknown uniform, which shaderc lists as `unset` (4.6), as RetroArch does. The other is a block member (`TUV.`, `TUF.`, `TPV.`, `TPF.`): shaderc names only the members the pass reads, and a driver may report every member of a block once one is read.

### 5.4 The vertex contract (`geometry quad01`)

- slang vertex shaders compute `gl_Position = MVP * Position`, with `Position` in 0..1 and `TexCoord` in 0..1 *(unverified: the exact quad and matrix RetroArch's glcore passes use; read from `RA: gfx/drivers/gl3.c` at the build window)*.
- Some presets also read `Position` directly. The format-1 runner draws one clip-space triangle with an identity `MVP` (`SHADE:src/gl/runner.c`:688-691, 727). That is fine for the built-ins but wrong for such presets.
- So a format-2 bundle declares `geometry quad01`. The runner then draws a 4-vertex strip with `Position = (x, y, 0, 1)` and `TexCoord = (x, y)` for x, y in {0, 1}, and binds `MVP` to the orthographic matrix that maps 0..1 to -1..1.
- The texture origin follows RetroArch's GL convention *(unverified: the y-flip of intermediate targets; settled by the pixel tests, 12.4)*.

### 5.5 One shared parser (OA-73)

- **Where it goes.** The format-1 parser lives only in `linux/src/libthimsy-shade/src/core/manifest.c`. It moves to `nano/shade/ShadeBundle.h`: header-only C11 that also compiles as C++, licensed Apache-2.0 OR MIT, like `nano/shade/GlobalShaderModel.h` (`GS:193`). It is extended to format 2.
- **Who includes it:**
  - `libthimsy-shade` (the Linux hook and Nano's home);
  - Android's `librenderengine` (the bundle runner, 8.3);
  - Nano on both builds (the info row);
  - shaderc's writer, which uses its item tables so writer and parser cannot drift.
- **Not checked:** how `frameworks/native` includes a file from `nano/` *(unverified; the same mechanism as Thimsy's other patch-carried files, settled at the build window)*.

### 5.6 One shared planner, and one GL runner where it can be (OA-73)

*Written 2026-12-08 (SHADE-CHAIN), uncompiled:* `nano/shade/ShadeChainPlan.h` and `nano/shade/gl/ShadeGlRunner.h` and `.c`. The runner keeps format 1 for the built-ins; libthimsy-shade's `src/gl/runner.c` compiles it in and turns Linux's frame (panel orientation, rotation, a plane's `SRC` rectangle, bottom-up rows) into the runner's logical one. Android lists `ShadeGlRunner.c` in its own sources at SA1. `DECISIONS.md` CU-SHADE-CHAIN-1 to -6.

The bind table removes slang knowledge from the runners, but a chain still needs logic every frame. Written twice, once per build, it would drift, and the pixel tests (12.4) would cover only one copy. So it is shared.

**The planner, `nano/shade/ShadeChainPlan.h`.** Header-only C11 that also compiles as C++, beside `ShadeBundle.h`, with no GL calls and no I/O. Its inputs are the parsed bundle, the input and viewport sizes, the logical orientation, and the GL capabilities (version, the extensions in 4.5.3 and 4.7). It returns:
- **at load:** the variant per pass (4.7); each pass's format after the capability fallbacks (4.5.3) and the status notes they add; the memory budget verdict (7.6), from the device's RAM figure passed in;
- **per size change:** each pass's size for the four scale types, `original` included, and the history and feedback allocations;
- **per frame:** the history ring and feedback indices; whether this frame advances state (8.3, the frame rules); and the value of every bind kind: `FrameCount` with `frame_count_mod`, `OriginalAspect`, `OriginalFPS` and `FrameTimeDelta` from the frame times passed in, `MVP`, the sizes, and the texture each sampler gets.

**The GL runner, `nano/shade/gl/`.** `libthimsy-shade`'s GL runner (`SHADE:src/gl/runner.c`) is MIT-licensed C11 that uses only `GLES3/gl3.h` and `GLES2/gl2ext.h` on the current context, with no EGL (its includes, lines 14-24). Nothing found stops it from compiling into `librenderengine` as well: RenderEngine already makes raw GL calls on Skia's context and resets Skia's state after them (`RE:filters/GammaGLSLShaderChain.cpp`, `grContext->resetContext()`). So the runner moves to `nano/shade/gl/` and both builds compile it. What each build keeps is only the import and the hand-back:
- **Linux:** the hook's EGLImage import and scanout hand-back (`libthimsy-plane/src/shell/shade_pass.c`), and Nano's home;
- **Android:** `ThimsyBundleChain`, a thin C++ adapter: the Skia texture import (with the OES copy), the per-output state (8.3), `BorrowTextureFrom`, and the Skia state reset.

*Build-window checks, recorded as OA-73 asks:* that this tree's `libGLESv2` exports the ES 3 entry points `librenderengine` would then call (*unverified*), and how `frameworks/native` compiles a C file from `nano/` (the same question as 5.5). If either fails, the reason is recorded in the commit and Android keeps a C++ runner that makes the same GL calls, still driven by the shared planner.

---

## 6. Parameters, keys and properties shared with Nano

### 6.1 Keys (unchanged)

These are the same keys on both builds, as `GS:241-283` lists:
- `persist.gammaos.shader.enable`, `.type` and `.custom.preset`;
- `.custom.res_scale` and `.custom.scanline_density`, applied as the GL chain does (`GS:233-234`). The runner does the downscale and the effect height, not the bundle. Since OA-78 they apply only to Whole Screen: on Just Games the source is the game's native pixels, and Nano hides both rows (9.2).

### 6.2 The type values

| Stored value | Today (Android) | With bundles (both builds) |
|---|---|---|
| `custom-gl` | GLES `.glslp` chain | the bundle runner |
| `custom-vk` | Vulkan `.slangp` chain; forces the Vulkan RenderEngine (`SF:SurfaceFlinger.cpp`:930-980) | the bundle runner. **It no longer forces Vulkan,** so no SurfaceFlinger restart is needed |
| `custom` | SkSL engine (offered by ShaderControl, not by Nano; P:47327-47340) | the bundle runner |

All three are one engine. Nano shows one row (question Q5).

### 6.3 New properties

Section 4.11 lists most of them: `sys.thimsy.shader.bundle`, `sys.thimsy.shader.compile`, `GammaShader/.shader_error` and `GammaShader/.shader_target` (also 9.1). The Parameters sub-menu adds the per-preset override file `GammaShader/.params/<name>.ovr` (9.1, 9.6).

OA-78 adds these, with the names, values and defaults Android uses (the filters README, AP:223505-223508 and 223587; the readers at AP:221271, 221367 and 227668):

| Property | Values | Meaning |
|---|---|---|
| `persist.gammaos.shader.custom.target` | empty (the default: Preset's Choice), `surface` (Just Games), `composition` (Whole Screen) | Apply To, order 1 of 3.6. Nano clears it when a new preset is chosen and on Reset (9.3, 9.5) |
| `persist.gammaos.shader.custom.crop` | `none` (the default: As Shown), `4x3`, `8x7` | Shape, for a custom preset on Just Games: the crop 4:3 and 8:7 Cropped make |
| `sys.gammaos.shader.custom.target_now` | `surface`, `composition` | the resolved target, for Nano's rows (3.6). Android: SurfaceFlinger. Linux: the launch policy |
| `persist.gammaos.shader.crop.reconstruct` | `off` (the default), `on`; the old default `auto` reads as `on` | Sharpen Pixels, for 4:3 and 8:7 Cropped. Off: no detection, plain bilinear. A custom preset on Just Games always detects, whatever this says |
| `persist.gammaos.shader.crop.debug` | bool | logs each lock change and publishes it in `sys.gammaos.shader.crop.state` (for example `x=320/2.250/bilinear y=unlocked(bob)`), with ` border=held`, `border=detail` or `border=same-size` after it while an emulator's border ring is known (7.3.2) |
| `persist.gammaos.shader.crop.border` | `on` (default), `off` | whether the pixel grid is read from the border ring an emulator's Thimsy shader draws (7.3.2). `off`: always detected in the picture |

---

## 7. The Linux runner

### 7.1 Where it runs

`libthimsy-shade` in the overlay hook `libthimsy-plane`, path S1 (`GS:80-95`):
1. The hook imports the game's framebuffer as an EGLImage.
2. It runs the chain in its own GLES context.
3. The result goes into one of three scanout buffers.
4. The hook substitutes that buffer's fb id in the game's flip (`SHADE:` and `libthimsy-plane/src/shell/shade_pass.c`:203-362, 553-726).

Nano's home uses the same runner (`GS:129-131`). Format 2 adds to the runner, which moves to `nano/shade/gl/` and is driven by the shared planner (5.6):
- the bind table and the bare preamble;
- `geometry quad01`;
- the `original` scale type;
- the extra formats and their fallbacks;
- border wrap;
- the new limits.

History and feedback are already in the format-1 runner's design (`GS:194-198`); their indices now come from the planner.

### 7.2 Composition and surface on Linux

**What the hook sees today.**
- The hook tracks only `FB_ID` and `rotation` in atomic requests (`libthimsy-plane/src/shell/interpose.c`:276-307, 346-443).
- It shades the whole submitted buffer at buffer size and puts the result back in the same plane. If the game asked the plane to scale, the plane then scales the shaded image.
- So the hook already gives **surface** semantics for games that do not use plane scaling. It cannot give composition for a plane-scaled game, and it ignores a source rectangle smaller than the buffer.

**What the two targets mean on Linux,** as discussed and recorded in OA-74: composition is the game's whole frame as the display shows it; surface is the game's frame at the size it submitted. They differ exactly when the plane does the scaling.

**How games present** (from their source at Thimsy's pinned versions):

| Game presents | Examples | `surface` | `composition` |
|---|---|---|---|
| A mode-sized buffer, no plane scaling, picture and bars drawn by the game | RetroArch 1.22.2 `drm_ctx` (mode-sized GBM surface, `drmModeSetCrtc` and `drmModePageFlip`, no plane API; `RA: gfx/drivers_context/drm_ctx.c`:527-545, 829-913); SDL2 2.32.10 KMSDRM (`SDL_kmsdrmvideo.c`:1150-1169) | `Original` = the game's native pixels, rebuilt from the grid found in the picture inside the frame (its bars left out), or the frame's own pixels on an axis that does not lock; viewport = the picture's size in the frame, drawn in its place, with the bars copied from the frame (OA-78, 7.3) | `Original` = the whole frame, viewport = the whole frame. Before OA-78 this was the same image as surface; now surface sees the native pixels and composition the finished frame. This is Android's RetroArch window case (`GS:158-172`) |
| A mode-sized buffer of which only the top-left `SRC` rectangle is used, scaled by the plane to `CRTC` | SDL3 3.4.12 atomic with a window smaller than the mode (`SDL_kmsdrmvideo.c`:1736-1752) | `Original` = the `SRC` rectangle's native pixels: usually the `SRC` texels themselves, since a game that lets the plane enlarge often submits its native size, where no coarser grid is found (7.3); viewport = the `CRTC` rectangle's size. The hook writes a `CRTC`-sized scanout buffer and commits `SRC` = that whole buffer at the game's `CRTC`, so the shader does the scaling | `Original` = the picture as the display would show it: a first step scales `SRC` into the `CRTC` rectangle of a **mode-sized** image, with the plane's filter (linear), and black bars around it. Viewport = the whole mode. The hook writes a mode-sized scanout buffer and commits it full screen (`SRC` = the whole buffer, `CRTC` = the whole mode). Scanline density and curvature then follow the panel, and a bezel or whole-screen curvature preset covers the bars, as on Android |
| A buffer smaller than the mode, plane-scaled | any game using `drmModeSetPlane` with a smaller buffer | as above | as above |

- **The hook change this needs.** It tracks `SRC_X/Y/W/H` and `CRTC_X/Y/W/H` on the primary plane in atomic commits (and `drmModeSetPlane`, which is not interposed today). For surface it allocates its scanout buffer at the `CRTC` size; for composition on a plane-scaled game, at the mode size. It rewrites `SRC` and `CRTC` to match. *Written 2026-12-08 (SHADE-CHAIN), uncompiled:* atomic games only, the rule in the shared `scp_geometry_plan`; a plane that also rotates keeps the whole-buffer path, a surface preset on a plane's rectangle runs on the `SRC` texels without the pixel grid, and the gaps (`drmModeSetPlane`, the hook's re-shade with the shader turned off) are in `DECISIONS.md` CU-SHADE-CHAIN-11 and TODO.md. After a rewritten frame, the next frame drawn at the game's size puts the game's own rectangle back, and the mode is read again when it changes (CU-SHADE-CHAIN-16, -17).
- **Cost.** Composition on a plane-scaled game adds the first scaling step, a single cheap pass, and runs the chain at the mode's size. It runs only while a composition preset is on (OA-69 Q12).
- **Families whose primary plane cannot scale.** S922X's OSD1 must fill the CRTC and cannot downscale (`overlay.md`:327-342). There a game cannot present a smaller rectangle at all, so composition always sees the game's whole frame, with no scaling step. Surface still differs: it runs on the native pixels rebuilt from the grid (7.3).
- **What differs from Android.** On Linux the menu is on its own plane under either target, and there are no other layers (status bar, toasts). Before OA-78, a game that scales to the panel itself gave the same image under both targets on Linux. Now the targets differ for every game, as on Android: surface runs on the picture's native pixels, composition on the finished frame (7.3). The effective target (3.6) is honoured in every case; a change from the menu reaches the hook as described in 9.7. It is also read:
  - for the status row;
  - over Nano's home: a composition preset shades Nano's whole frame; what a surface preset does there is question Q12 (the home has no game surface).

### 7.3 Native pixels for surface presets (OA-78; was OA-75 Q3, not pursued)

- **The rule, on both builds (OA-78).** A preset whose effective target is surface (Just Games) runs on the game's native pixels. The owner: "Turn off grid reconstruction by default (only necessary for shaders that require it)", and "allow users to implement their own global shaders" on the same grid reconstruction, without recompiling anything.
  - Android reads "shaders that require it" as every surface preset: a preset cannot opt out. This design follows Android on both builds, because surface presets are written for the game's own pixels, as in RetroArch (Q17, answered by OA-79).
  - The native pixels are rebuilt from the pixel grid detected in the game's picture. On an axis that does not lock (no grid, a grid under 1.5 texels per pixel, bob deinterlacing, a high internal resolution), the emulator's own pixels are used on that axis.
  - They are turned to the picture's upright axes (the game's logical orientation, 7.4). So the preset's `SourceSize` and `OriginalSize` are the native size, and its rows run along the game's rows.
  - The output is drawn at the picture's display size, in the picture's place. Outside the native image's area (the bars), the game's own frame shows. The Shape row (`custom.crop`, 6.3) can add the 4:3 or 8:7 crop.
  - Composition (Whole Screen) is unchanged: it sees the finished frame.
  - Target precedence is unchanged: OA-74's order (3.6).
- **4:3 and 8:7 Cropped** use the same detector behind the Sharpen Pixels row, off by default (6.3). Off, they scale with plain bilinear and nothing is detected.
- **Still not pursued** (the rest of OA-75 Q3): native-size rendering through patched SDL3 or RetroArch; fake small display modes in the hook; RetroArch's CRT SwitchRes caught by the hook; handing presets to RetroArch's own shader system. Research from 2026-11-30: no Windows tool (ShaderGlass, Magpie, Lossless Scaling, ReShade, Special K) detects native resolution; they see the window or back buffer and fall back to a manual pixel size.
- **What stays:** the runner follows the size of each frame it receives and rebuilds its targets when that size changes (5.6). A new lock or a new native size is a size change of `Original`.

#### 7.3.1 What Android built (AP:223596-223636, PGP section 15)

Written in ad08f59, not built or run on a Cube yet. For a custom preset on the game layer:
1. **Pass A** (per new buffer): one SkSL pass sums each column's and row's difference energy over 96 sample lines into a `max(w, h) x 4` F16 surface. It is read back asynchronously; nothing waits on the GPU. It always runs for a surface preset, whatever `crop.reconstruct` says.
2. **The estimator and tracker** (`ThimsyPixelGrid`, plain C++ with no Android or Skia includes) run on a normal-priority worker thread. They find the picture's span, the grid on each axis (1.5 to 8 texels per native pixel; bilinear, nearest and sharp bilinear scaling), and lock an axis when 2 distinct frames agree.
3. **Pass B** rebuilds every axis: the native pixels where locked, the buffer's texels where not. It turns the image upright (a buffer turned a quarter or flipped is turned back), in 8-bit RGBA.
4. **The preset** runs on that image (`applyNative`) into a surface the picture's display size, with no Resolution Scale, Scanline Density or rotation of its own. `FrameCount` moves on with each new game frame only.
5. **Pass C** draws the output in the picture's place, one output pixel per display pixel, and the buffer itself outside the native image's area.

When the preset cannot run, the layer is drawn as 4:3 Cropped draws it with reconstruction off. Known and not changed: a slightly soft bilinear picture can lock its grid's alias, `s / (s - 1)` (224 rows found as 317; PGP section 15).

#### 7.3.2 The Linux plan

*Written 2026-12-07 (W37-shade), uncompiled:* the shared detector `nano/shade/PixelGrid.h` and `PixelGrid.c`; libthimsy-shade's `shade_grid.h`, `src/core/grid.c` (which detection, the plan) and `src/gl/grid_gl.c` (Passes A, B and C, the readback); libthimsy-plane's `grid_worker.c` and path S1's use of them. *Written 2026-12-08 (CU-GRID), uncompiled:* path S2 (CU-GRID-1), the GLES 2 variant (Pass C alone, CU-GRID-2), the GL half of test 12.9 (`grid_gl_test.c`, CU-GRID-5), and nano-144's grids from 1.1 to 1.5 texels per pixel (3ba12d96: the exact fit of raw lines Pass A reads only when the tracker asks, `pg_tracker_wants_lines`; Pass B's tap tables for a bilinear grid under 1.5; CU-GRID-6, CU-GRID-7). Not yet: `sys.gammaos.shader.crop.state` and the status note. Where the code differs from the plan below: `DECISIONS.md` W37-shade-1 to -7 and CU-GRID-1 to -7. The plan as written follows the next part.

**The border ring (written 2026-12-24, CU-BORDER59-5 to -8; tested on the PC only, no device has run it).** Thimsy's shader for the emulators (`thimsy-border`, format 5) writes the size of the game's picture and its place on the screen into the outermost pixels of what it draws. The hook reads that ring and takes the grid from it, by the rules Android uses (PGP section 19 says what they are and why):
- **Reading.** While a grid is looked for, the *line pass* copies a few whole rows and columns of the game's frame, texel for texel, into an RGBA8 target of `max(w, h) x 32` and reads it back like Pass A, never waiting. Without a ring: 6 lines on the first 5 frames, on every 8th to frame 64, then on every 32nd. With one: 4 lines a frame, more on the few frames that measure whether the frame only repeats a smaller picture (an emulator's 2x).
- **Deciding.** The hook's worker runs `nano/shade/BorderGrid.h` over the reader `ThimsyGridBorder.h` and the tracker, and publishes one view: the grid, and which lines to read next. While the ring gives the grid (`border=held`), Pass A and the tracker stop. With a fine grid (`border=detail`) the tracker says when an axis locks and the ring says to what. A frame of exactly its viewport's size (`border=same-size`) says nothing, and the tracker decides. Three new frames without the ring let go of it. A message over an enlarged picture at about one screen pixel per frame pixel hands the grid to the tracker while it is up (CU-BORDER59-9), and the tracker never sees the ring's own lines (CU-BORDER59-10).
- **Drawing.** Pass B's taps stay inside the ring, whose own pixels are not the picture's. A frame larger than its viewport (a high internal resolution) is on the screen's own pixels, so 4:3 and 8:7 Cropped draw it with Pass C alone.
- **Where it can't be read:** a GLES 2 context (no readback that never waits), no float colour buffers (no pixel-grid work at all there), an RGB565 frame (the ring's values, 1 to 4 of 255, are lost in it), an sRGB frame that the GPU turns to light as it samples, and a frame with a side over 4096. The grid is then detected in the picture as before. A 10-bit frame is read: the shader rounds each value to its byte.
- **Who draws it.** No emulator on the Linux image draws the ring today: the image does not carry the shader, and no setting names it. On Linux RetroArch (GLSL, and slang with glcore), PPSSPP (a post-shader) and YabaSanshiro 2 (a custom shader) take a shader file by a setting that Thimsy already writes for sharp bilinear, so a player who copies the shader there could have the ring; ScummVM and Joey64 take one in their Android builds, and their Linux builds were not checked for it. The shader was only ever run on Android. Flycast, SeedlessDS and M64Plus have no such setting that we know of. *Whether Thimsy ships the shader and turns it on is a separate decision for the owner, not made.* Until then every game gets the detector's grid, as before, and the reader's look costs what CU-BORDER59-8 says.

**Where it runs.** In `libthimsy-shade`'s surface path inside the hook `libthimsy-plane`, at the game's flip (path S1: `overlay.md` 2A.7, `GS:80-95`), in the hook's own GLES context, before the chain:
1. **Pass A** over the picture's source: the whole frame for a game that scales itself (the span finder leaves the bars out), the `SRC` rectangle for a plane-scaled game (7.2). It works on the buffer's own axes, as Android works on texel axes; the tracker is told when the panel is turned a quarter (`setTurned`), so the bob check watches the game's vertical axis. The target is RGBA16F, which needs float colour buffers *(unverified per GPU: `EXT_color_buffer_half_float` on Panfrost and Freedreno; SL-9)*. Without them, nothing is detected on that GPU and the preset runs on the game's own pixels, with a status note.
2. **The readback, without waiting.** `glReadPixels` into a pixel pack buffer, then `glFenceSync`. A later flip checks the fence with `glClientWaitSync` and a timeout of 0, and maps the buffer only once it has signalled. At most 3 are in flight, as on Android. A GLES 2 context (path S2 in a GLES 2 game) has no pixel pack buffer, so nothing is detected there; only Pass C runs, so the crops still draw at `gammaCropScale`'s size (CU-GRID-2). Pass A's 16 raw-line rows (8 per axis, for the exact fit of grids under 1.5 texels per pixel) are drawn and read only while the worker says the tracker wants them; otherwise Pass A draws and reads its 4 rows, as before.
   - **Path S2 in a GLES 3 game.** It detects. Passes A to C, the pixel pack buffers and the fence run in the game's context at its swap, as the chain does there (`GS:107-114`). The GL state S2 already saves and restores (`GS:111`) gains the pixel pack buffer binding and the pack alignment, row length and skips. The buffers and the fence belong to the game's context and are freed with it. S2's rows run bottom-up; the plan carries the flip (CU-GRID-1).
3. **The worker.** A thread in the hook, beside its compile thread (`GS:94`), at normal priority, runs the tracker on the profile (about 23 KB at 720x720) and hands the locks to the flip thread with one atomic swap. The flip never waits for it; each frame uses the latest locks.
4. **Pass B** rebuilds the native image upright, in the picture's logical orientation (7.4: the shader's rotation, `R_panel - R_plane`), in RGBA8. When an axis is a bilinear grid under 1.5 texels per pixel, both axes' taps come from tables (Android's `kReconTapsSkSL`: up to 6 exact taps per axis, packed as RGBA F16 by `pg_pack_taps`), made on the CPU only when a lock changes.
5. **The chain** runs on it through the shared planner (5.6): `Original` is the native image, the output is the picture's display size in logical orientation.
6. **Pass C** draws that output into the scanout buffer in the picture's place, turned to the panel as 7.4's last pass is, and copies the game's frame outside the native image's area.

The detector's state is per game. It starts over when the mode, the `SRC` rectangle or the frame size changes, as Android's per-layer state does.

**While the pause gate holds.** A settings change re-runs the shader on the game's last frame from the hook's thread (`overlay.md` 2A.7 on `linux-next`). That re-run runs no Pass A and no readback: it uses the locks the detector holds for the game. Locking needs 2 distinct frames, and a paused game sends none. So if the detector holds no locks yet (the preset was on Whole Screen until the pause, and the user picks Just Games in the Quick Menu), the preview runs on the emulator's own pixels. It changes to the native pixels within a few frames of play resuming.

**`overlay.md` 2A.6 on `linux-next` ("Small. The hook keeps no state that a game frame depends on").** The detector's locks, its worker and its buffers are state a game frame depends on, as the chain's history and feedback already are. The exception is the global shader's own state, and it exists only while a surface preset or Sharpen Pixels is on. The hook's core (the path picker, the gate, the timers) stays as 2A.6 says.

**What is shared (OA-73).**
- **The detector and its maths,** in `nano/shade/PixelGrid.h` (with a `.c` if it is too large to be header-only): the profile unpack, the span, the estimator and the tracker, and the pure planning (`planResample`, `planNative`, `uprightOf`, `nativeTaps`, `sharpCoordinate`), with Android's crop geometry (`gammaCropScale`). No GL and no I/O; the clock is passed in.
- **Its language.** `libthimsy-plane` and `libthimsy-shade` are C11 and must not bring in libstdc++ (`overlay.md` section 10, I12). `ThimsyPixelGrid` is C++17 with `std::vector` and `std::string`. So the shared copy is a C11 port that also compiles as C++, as `GlobalShaderModel.h` is, with buffers the caller owns. Android's `ThimsySurfaceScaler` then includes it in place of `ThimsyPixelGrid.cpp` (Q16, answered by OA-79). Until Android moves, its C++ is the reference, and a host test runs both on the same fixtures and requires the same locks. The reference moves with each nano-144 sync; at W39-SYNC035B the C copy has not yet taken builds 49 and 50 (Q16, open).
- **The border ring's reader** in `nano/shade/ThimsyGridBorder.h` and `.c`, the same file as Android's, and `nano/shade/BorderGrid.h` and `.c`, a C port of Android's `ThimsyBorderGrid` that a host test runs beside it (CU-BORDER59-2, -5). Android moves to both with the detector (SA1).
- **Its settings,** in `GlobalShaderModel.h`: the parse rules and option lists for `crop.reconstruct`, `custom.target`, `custom.crop` and `crop.debug` (6.3), with Nano's labels (Sharpen Pixels: Off, On; Apply To: Preset's Choice, Just Games, Whole Screen; Shape: As Shown, 4:3 Cropped, 8:7 Cropped). The hook reads the keys from the store (`GS:268-279`).
- **The row logic:** which rows Global Shaders shows for a type and a resolved target (9.2), as one pure function in the model, `gs_shader_rows()`, called by shared Nano's `buildShaderSubmenu`.
- **Per build:** only the GPU passes (SkSL on Android, GLSL ES on Linux), the readback and the worker thread.

**When it runs, and what it costs.**
- **Only when needed:** a custom preset whose effective target is surface, while a game runs, or 4:3 or 8:7 Cropped with Sharpen Pixels on. Otherwise there is no Pass A, readback or worker, and the hook costs what it does today (OA-69 Q12). A composition preset never detects.
- **Per new game frame** (Android's figures at 720x720, PGP section 10): Pass A about 0.55 M fetches into 2,880 tiny fragments; a readback of about 23 KB; Pass B at most about 0.3 M fetches for a 320x240 game; Pass C one fetch per output pixel. That is about one and a half extra full-screen passes of GPU work. CPU: tens of microseconds per frame while locked, about 1 ms on a little core while acquiring, on the worker. On a Mali-G31 at 640x480 *(guess: 0.5 to 1 ms of GPU time; SL-9 measures)*.
- **Memory:** the profile target, three readback buffers and the native image (at most the frame's size), counted in the budget (7.6).

**The tests.**
- **Android's fixtures, shared.** The Android branch's `tests/fixtures/pixel_grid` (`crop_scale_test.cpp`: the crop geometry, the layer marking and the target resolver; `dump_reference.cpp`: the C++ reference frames and profiles for Passes A, B and C; `verify_sksl.py`: Android's SkSL against that reference), and the 73 host tests of `ThimsyPixelGrid_test.cpp` with their synthetic frame generator (bilinear, nearest and sharp bilinear at 1.5 to 4.5 texels per pixel, bars, offsets, interlacing, overlays, 30 and 20 fps repeats, Sonic 2's slightly soft rows).
- They move with the detector to `nano/shade/tests/pixel_grid/` and run against the C11 copy in both builds' host suites. The Linux suite adds the GLSL ES Passes A, B and C on llvmpipe against `dump_reference`'s output (Linux's counterpart of `verify_sksl.py`), the resolver cases against `gs_target_resolve()` (12.6), and the cases of `gs_shader_rows()`. This is test 12.9.
- On devices: checks SL-9 and SL-10 (13).

**`FEATURE-GAPS.md`.** Nothing here is impossible on Linux, so no row is added. The one case with no detection, a GLES 2 context on path S2, falls under the exception already proposed for path S2 (15, Q13); the preset still runs there, on the game's own pixels.

**`global-shaders.md` follows.** On `linux-next`, its 4.3 says no detection runs for any type, and its 4.4 ports `gammaCropProjection`. Android has since replaced that with `gammaCropScale` (a fixed scale about the display's centre: 10/9 both ways for 4:3 Cropped; for 8:7 Cropped, factors from the display's largest centred 4:3 area, AP:223523-223534) and added Sharpen Pixels. Those sections, and that document's Q2 on crop sizes, are updated when the crops' Linux port is next touched (`TODO.md`). The same pass updates:
- its 6.1, the key table, which lacks `crop.reconstruct`, `crop.debug`, `custom.target`, `custom.crop` and `sys.gammaos.shader.custom.target_now`;
- its 7, the Nano rows, which list Custom Shader browser, Resolution Scale, Scanline Density and Parameters, with no Apply To, Shape or Sharpen Pixels;
- its 14, the divergences, for the rows above and native pixels for surface presets;
- `overlay.md` on `linux-next`: 2A.7 gets a line for the detector (its worker thread, its readback without waiting, its per-game state, and the pause-gate re-run above), and 2A.6 the exception above.

### 7.4 Rotation

Unchanged from `GS:145-155`:
- The chain runs in the picture's logical orientation, with `Rotation` 0.
- A program the plane hook turns (CU-TURN: a Vulkan window, RetroArch on a rotating plane) hands the runner an upright frame: the chain runs with no turn, and a plane or the turned copy turns its output. The rest of this section is for a program that draws turned.
- On a portrait panel, the runner adds one derotation pass for `Original` and history when a chain samples them by `TexCoord`.
- The last pass draws rotated into the scanout buffer, unless it is `fragcoord-last`, which renders logical and is then copied.
- The surface target's `SRC` and `CRTC` rectangles are converted to logical space before sizing.

### 7.5 Frames and timing

- The rule is the same on both builds (the planner's, 5.6): **state advances only on new content.** `FrameCount`, history and feedback advance once per new game frame, never per run of the chain.
- On Linux the chain runs once per game present, and every present is new content, so every run advances. Nothing else runs the chain: there is no screenshot or virtual-display path through the hook. On Android the chain also runs for captures and recompositions, which do not advance it (8.3).
- `OriginalFPS` and `FrameTimeDelta` come from the hook's clock at each present.

### 7.6 Budget

The format-1 budget stays (`SHADE:` and `libthimsy-plane/src/shell/shade_pass.c`:65-80), computed by the shared planner on both builds (5.6) from the RAM figure each build reads (`/proc/meminfo` on both): a custom chain's targets may total 32 MB of RGBA8 on devices with at most 1.5 GiB of RAM, and 128 MB above that *(guesses until SH-10)*.
- **What counts:** history ring entries and feedback copies count at their real size, and float targets at their real bytes per pixel.
- **Over the budget:** `passes:<n>` and no shader.

---

## 8. The Android runner

### 8.1 What exists

- **The dispatch.** `SkiaRenderEngine::drawLayersInternal` composes every layer into a scratch surface when a composition shader is on. Then, per frame, it runs the engine chosen by `persist.gammaos.shader.type` (`RE:SkiaRenderEngine.cpp`:114-126, 759-770, 1210-1361).
- **The GLES chain (`custom-gl`, `GammaGLSLShaderChain`)** already has the plumbing (`RE:filters/GammaGLSLShaderChain.cpp`:1521-1942):
  - raw GL on Skia's own context;
  - texture import, including the `GL_TEXTURE_EXTERNAL_OES` copy;
  - an FBO chain;
  - LUT upload;
  - the orientation and `res_scale` passes;
  - `SkImages::BorrowTextureFrom` to hand the result back.

  It has no readback, and Thimsy removed its CPU wait (P:184712-184720).
- **Thimsy's patch** gates the post-pass on `gammaShaderMode() == Composition`, skips it on a mirroring monitor's pass and sets `gammaShaderReplay` on the mirror replay (P:184505-184527, 184644-184708, 184988).
- **The surface path.** `SurfaceFlinger::moveSnapshotsToCompositionArgs` marks one layer through `thimsySurfaceFilterTarget` and `gammaSelectSurfaceFilterLayer` (P:187437-187576). The layer gets client composition alone (P:186872). RenderEngine replaces its buffer image with `ThimsySurfaceScaler::make`, a single-pass SkSL child shader placed by `gammaCropProjection` (`RE:SkiaRenderEngine.cpp`:994-1055; P:184528-184601, 185115-185240).

### 8.2 Knowing the target before composition (PLAN section 5)

`gammaShaderMode()` reads only the type today (P:184372-184402). It becomes:
- **Off** when `enable` is off;
- **Surface** for `4x3-cropped` and `8x7-cropped`;
- **for a custom type:** the effective target in `sys.thimsy.shader.bundle` (the menu's override, else the bundle's own; 3.6). If no bundle is published yet, the mode is **Off**, never a guess, so a surface preset is never drawn over the composition (PLAN section 5);
- **Composition** for the other built-ins, until they are presets (11).

*As Android built it (OA-78, ad08f59):* before bundles, SurfaceFlinger takes a custom type's target from `gammaCustomTarget()` (AP:221263), which reads `persist.gammaos.shader.custom.target` and, when that is empty, the preset itself (3.6), and publishes the result in `sys.gammaos.shader.custom.target_now`. A surface result marks the game layer as the cropped types do (`GammaSurfaceKind::Custom`, with the crop of `custom.crop`). With SA1 the target comes from `sys.thimsy.shader.bundle` as above, and SurfaceFlinger still publishes `target_now` for Nano.

**Where SurfaceFlinger gets the target.** From the value of `sys.thimsy.shader.bundle` alone, `<target>:<key>` (4.11). SurfaceFlinger's main thread reads **no file** during composition: the launcher put the target in the property, in the same value as the key, so the two cannot race. Today SurfaceFlinger already re-reads its shader properties every frame (`gammaShaderMode` calls `GetProperty`), so a cached property-serial check is cheaper still. A target change, like a type change, requests a new composition and invalidates the cached composition requests (PLAN sections 5 and 11). That includes a change from the Apply To row, which republishes the property with the same key and the other target (9.7): `gammaShaderMode()` then flips between Surface and Composition, and the existing paths take over, with no new switch. `LayerSettings` equality (P:184313-184321) gains the bundle generation and the parameter generation.

### 8.3 Composition target: the GLES chain reads bundles

`GammaGLSLShaderChain` becomes `ThimsyBundleChain`: the thin adapter around the shared GL runner and planner (5.6). These change:
- **Loading:** it reads the bundle through `ShadeBundle.h`, not the `.glslp`. It drops its own preset parser and its `#pragma parameter` `sscanf` (`RE:filters/GammaGLSLShaderChain.cpp`:149-302, 583-624).
- **Binding:** by the bind table, with vec4 sizes and slang names, in place of the legacy `Texture`, `PassNTexture` and vec2 sizes (`RE:filters/GammaGLSLShaderChain.cpp`:1145-1331).
- **New:** history (a ring of copies of `Original`) and feedback (each pass keeps two targets and swaps them), as RetroArch's GL core does (`RA: gfx/drivers_shader/shader_gl3.cpp`), advanced only by the frame rules below.
- **New:** sRGB and the other target formats, per-pass and per-LUT wrap (it always clamps to edge today), `mipmap_input`, `geometry quad01`, the `original` scale type.
- **The pass limit** of 8 goes, replaced by the memory budget (7.6), computed by the shared planner.
- **Kept:** the import path, the OES copy, orientation, `res_scale` and `scanline_density`, alpha forced to 1, `BorrowTextureFrom`, the skip below 480x320, and the wait for `sys.boot_completed`.
- **`sys.gammaos.shader.status`** keeps its values (section 10).

**Chain runs are not game frames.** Today the GL chain increments one global `sFrameCount` on every `apply()` (`RE:filters/GammaGLSLShaderChain.cpp`:580, 1612). But `drawLayersInternal`'s post-pass also runs for screenshots, `screenrecord` and virtual displays (the chain's own comment, `GammaGLSLShaderChain.cpp`:1695-1700), and Nano's frozen-frame capture for the Quick Menu is one of these (root may screenshot, `SF:SurfaceFlinger.cpp`:9055-9063). It also runs on recompositions that other layers cause (the status bar, Nano's overlay animating). With real history and feedback, each of these would advance `FrameCount`, history and feedback, and a target of another size (a landscape screenshot, a `screenrecord` display) would resize or reset them every frame. So, for both targets:
- **Per-output state.** History, feedback, pass targets and `FrameCount` are kept per output, keyed by display id and output size; for the surface target also by layer id (8.5). One output's runs never touch another's state.
- **Advance only on new content.** Surface: when the game layer's buffer `frameNumber` changes. Composition: when the output composes a new frame, that is, a `drawLayers` call for the physical display whose layer stack or any layer's buffer changed since the last one. Any other run draws in replay mode: the same passes, with the previous state and no advance. The mirror replay (`gammaShaderReplay`) is one such case.
- **Captures and virtual displays** (screenshots, Nano's frozen frame, `screenrecord`, virtual displays) never run the chain against the physical display's state. **The rule:** a capture of a physical display draws that display's last shaded output, scaled to the capture, so a screenshot and Nano's frozen frame show what the user saw; a virtual display or a capture with no shaded output yet is drawn unshaded. This is the same on both builds, since Linux has no capture path through the chain (7.5).
- **No flattening of a surface-filter layer.** The planner's flattener does not exclude client-composited layers (its cost function counts them, `SF:CompositionEngine/src/planner/Flattener.cpp`:215-236). With layer caching on, a `CachedSet` render would run the surface chain for the cached set. The layer marked `thimsySurfaceFilter` is excluded from flattening *(unverified: whether layer caching is on for Thimsy's devices; the exclusion is cheap either way)*.

**Adopting a new bundle without stalling composition.**
- **Files are read off the RenderEngine thread.** A loader thread reads and decodes the manifest, the pass sources and the LUTs (up to 64 MB, 4.10), and `.shader_params`. RenderEngine only uploads and links.
- **LUTs upload in slices:** at most a fixed byte count per frame with `glTexSubImage2D` *(4 MB per frame, a guess until SL-4)*.
- **Program linking:** at most one pass per frame. A large pass can still take a long time to link on some drivers (hundreds of ms on Mali is possible *(unverified)*), so linked programs are cached with `glGetProgramBinary` (core in ES 3.0), keyed by bundle key, pass, variant, `GL_RENDERER` and `GL_VERSION`. A cached program loads in a fraction of a link. The shared runner takes a cache directory from each build: `/data/misc/thimsy/programs/` on Android, owned by SurfaceFlinger, and `/storage/.cache/thimsy/programs/` on Linux.
- The old chain keeps drawing until every pass of the new one is ready. A shared EGL context on the loader thread, which would take even the link off the frame, is a later option, because of RenderEngine's threading.

### 8.4 Removing CPU syncs and readbacks

Most are gone already; the rest go with the engines that hold them:

| Where | Today | With bundles |
|---|---|---|
| GLES chain | `flushAndSubmit(GrSyncCpu::kYes)` removed by Thimsy; only `FlushAndSubmit(srcSurface)` is left (P:184712-184720) | kept as is, with no CPU wait |
| Vulkan chain | it waits for the previous frame's fence (pipelined by Thimsy, P:184813-184911); compile, pipeline creation and LUT upload with `vkQueueWaitIdle` run synchronously inside `apply()` (`RE:filters/GammaVulkanShaderChain.cpp`:1454-1666) | the engine is retired after SA0 (8.6): `custom-vk` runs on the GLES bundle runner, and the RenderEngine stays on GL |
| SkSL engine | recompiles when a parameter changes (parameters are inlined as constants) | retired; SkSL bundles (4.8) take parameters as uniforms |
| Readbacks | none in the GL chain | none. A debug dump for device checks (12.5) reads back only while `debug.thimsy.shader.dump` is set |

### 8.5 Surface target: built from the 4:3 crop path

1. **Marking.** `thimsySurfaceFilterTarget` is gated on `gammaShaderMode() == Surface`, not on `gammaSurfaceCrop()`. The rest stays the same: the launched app from `sys.gammaos.nano.launch_app`, the exclusion list, and the layer pick (the SurfaceView first, the window for RetroArch, opaque, then largest; secure and protected layers skipped).
2. **Drawing a custom surface preset, in the game's logical orientation** (as 7.4 does on Linux). The layer's image reaches the screen through two transforms: the buffer transform (rotation or flip in `item.textureTransform`, which RenderEngine folds into the image matrix, `RE:SkiaRenderEngine.cpp`:1031-1046) and the panel's install rotation, which the composition chain explicitly undoes (`orientIdx` and `kDihedral`, `RE:filters/GammaGLSLShaderChain.cpp`:1686-1705). Without undoing both, a scanline preset on a portrait-native panel (the 1080x1920 Snapdragon row in 14) would draw along the wrong axis. For the marked layer, RenderEngine runs `ThimsyBundleChain` with:
   - `Original` = **the game's native pixels** (OA-78, 7.3): Pass B's image, rebuilt from the grid detected in the layer's buffer (its texels on an axis that does not lock), cropped by the layer's source crop and **derotated and unflipped into the game's upright picture** by the inverse of the layer's full transform (buffer transform, then the display's install orientation) *(unverified: whether `texMatrix` carries a crop for SurfaceViews; checked on the Cube)*. Android builds it this way (`planNative`, `uprightOf`; AP:223596-223636);
   - viewport = the picture's display size on this output, in the same logical orientation (width and height swapped under a 90 or 270 degree transform), and the crop of the Shape row (`custom.crop`) when one is set;
   - `Rotation` = 0, as on Linux.

   The chain renders into a per-layer offscreen target in logical orientation. The last pass's result is then drawn over the layer's display frame with the forward transform, in place of the buffer's image shader (`RE:SkiaRenderEngine.cpp`:994-1055). With an identity transform both steps are no-ops. The derotation is the planner's (5.6), shared with Linux.
3. **The per-layer targets** are kept per layer id and output, with the per-output state of 8.3, and advance only when the layer's buffer `frameNumber` changes. They are resized when the buffer size, the transform or the display frame changes, and freed when the layer leaves the output or the preset changes. They count against the budget (7.6).
4. **The cropped built-ins** keep `ThimsySurfaceScaler` until they are presets (11). Android replaced `gammaCropProjection` with `gammaCropScale` (2b90598, 2026-12-04). With OA-78 its grid detection sits behind Sharpen Pixels, off by default (6.3).
5. **No global scratch surface or post-pass** while only a surface preset is on (PLAN section 5). The display is not forced to client composition (`gammaCompositionShaderOn` is false).
6. **Protected and secure layers** are drawn unshaded, as today.
7. **Mirror replay, captures and virtual displays** follow 8.3's rule: the last shaded result, without advancing the chain.

**Multi-pass from the start.** The discussed phasing had single-pass surface first. But with OA-74's default, every upstream preset without the pragma is a surface preset, and most are multi-pass. So Android's surface runner must run multi-pass chains in the first Android window, or every existing custom preset stops working there (question Q1). On the GL backend the per-layer path above is the same chain with a different input and output, so it costs no more design.

### 8.6 What retires

The bundle runner replaces three engines once it has run for one release beside them:
- `GammaVulkanShaderChain`, whose history and feedback are reflected but never filled, contrary to `TODO.md`:36 (`RE:filters/GammaVulkanShaderChain.cpp`:731-744, 1396-1427, 1808-1846). **It retires only after SA0 has run.** If SA0 finds a device whose RenderEngine must run on Vulkan, that device's custom presets would otherwise go from working to `unsupported`; the Vulkan chain then stays for it until SA2's route (4.8) covers it;
- `GammaCustomShader` (SkSL), which fakes history and feedback;
- the `.glslp` parser in `GammaGLSLShaderChain`.

The `custom-vk` path in `chooseRenderEngineType` stops forcing Vulkan. "One release beside them" means a debug property (`debug.thimsy.shader.legacy_engine`) still selects the old engine for comparison captures.

---

## 9. The Parameters sub-menu, shared with Nano (OA-74)

OA-74 asks for two things in a sub-menu of Global Shaders, on both builds, for the shader that is on: switching the target between surface and composition without writing to the shader file, and setting the values of the shader's `#pragma parameter` inputs. This section answers Q8 (save per preset, with Reset) and folds it in. Since OA-78 it follows the shape Android built: the values are saved per preset, and the target is one property, cleared on a new preset (9.3, Q15, answered by OA-79).

### 9.1 Files

- **`.shader_param_meta` (contract unchanged):** lines of `id|desc|initial|min|max|step`, written by shaderc first (4.9), as `GS:236` plans. `initial` is the preset's own value: the preset file's override if it has one, else the pragma's initial value (5.2, `param`). On Android it was SurfaceFlinger's job until now (`RE:filters/GammaGLSLShaderChain.cpp`:1579-1605). The GL chain forced `overscale`'s minimum to -3; that special case is dropped, because the bundle carries the preset's own range *(a small Android behaviour change)*.
- **`.shader_target` (new):** one line, `<target> <origin>`, for example `surface default`. It is the preset's own target (orders 2 to 4 of 3.6), written by shaderc with the meta (4.11). It is separate from the meta so the meta's six-field lines stay as every reader expects them.
- **`.shader_params` (contract unchanged):** lines of `id=value`, written by Nano by atomic rename and read by the runner:
  - Linux: by inotify on the directory (`GS:236`);
  - Android: by mtime, as the GL chain does today (`RE:filters/GammaGLSLShaderChain.cpp`:1828-1864).

  Values apply live as uniforms on both builds. The runner no longer truncates `.shader_params` on a new preset; Nano owns the file (9.6).
- **`.params/<name>.ovr` (new):** the per-preset override file (9.6), written and read by Nano only. It holds parameter values only; the target is a property since OA-78 (9.3).

All of them live in `GammaShader/`, which is `/data/media/0/GammaShader` on both builds; on Linux it resolves through the path links (`GS:239`).

### 9.2 Where it sits

- **Global Shaders today** (`buildShaderSubmenu`, `PS3:11779-11834`): the types, with the active one starred; for a custom type, Custom Shader (the browser), Resolution Scale and Scanline Density; then **Parameters** (`QA_SHADER_PARAMS`) and Reset to Defaults. Off, an unknown type and the two cropped types show no Parameters row.
- **Parameters today** (`buildShaderParamsSubmenu`, `PS3:11836-11869`): one row per parameter (a built-in's from the shared table, a custom preset's from `.shader_param_meta`), Blur Fill's Orientation row, and Reset to Defaults. With no preset chosen it shows "Select a custom shader first"; before the meta arrives, "Loading parameters...".
- **The rows, in the shape Android built (OA-78; AP:58561-58640).** The design first put Apply To inside Parameters. Android put it in Global Shaders itself, beside the rows it decides, and this design adopts that on both builds (Q15, answered by OA-79). Nano's menu code is shared, so one shape is also the one that costs nothing to keep.
  - **Global Shaders, for a custom type:** the types; Custom Shader (the browser); **Apply To** (9.3); then, by the resolved target, **Resolution Scale** and **Scanline Density** for Whole Screen, or **Shape** for Just Games; **Parameters**; Reset to Defaults.
  - **Global Shaders, for 4:3 and 8:7 Cropped:** the types and **Sharpen Pixels** (Off, On; `crop.reconstruct`, 6.3). Still no Parameters row.
  - **Parameters, for a custom preset:** one row per `#pragma parameter` (9.4), then Reset to Defaults (9.5). No level is added.
  - **Shape** (`custom.crop`): As Shown, 4:3 Cropped or 8:7 Cropped. As Shown keeps the picture where the emulator put it; the other two stretch and crop it as those shaders do.
  - **The three new rows carry descriptions** (the row's `desc`, AP:58586, 58609, 58628), localised with the labels (9.3):
    - Sharpen Pixels: "Finds the game's own pixels in what the emulator drew and keeps each one sharp. Off scales the picture smoothly."
    - Apply To: "Just Games runs the shader on the game's own pixels, where the picture is. Whole Screen runs it over everything on the screen."
    - Shape: "As Shown keeps the picture where the emulator put it. 4:3 Cropped and 8:7 Cropped stretch and crop it as those shaders do."
  - **Which rows show** follows the resolved target: the Apply To choice when one is made, else `sys.gammaos.shader.custom.target_now`, and Just Games until that is published. An open Global Shaders list follows a change within half a second (Android checks every 500 ms in `shaderMetaTick`).
- **For a built-in type** the rows are unchanged, and there is no Apply To row in v1 (9.8, question Q14).
- **When the Apply To row shows:** for every custom type, on both builds, as Android shows it. Android resolves the target without shaderc (8.2), so the row no longer waits for `.shader_target` (the first draft hid it until shaderc ran).

### 9.3 The Apply To row (the target)

- **The label is "Apply To".** The owner named Just Games and Whole Screen; the row's name is this design's choice, kept by Android.
- **The options, in this order:** **Preset's Choice** (empty), **Just Games** (`surface`) and **Whole Screen** (`composition`), as Android's row has them (AP:58607-58608). Preset's Choice is the first draft's "no override", now a choice the user can see.
- **Where it is kept: one property,** `persist.gammaos.shader.custom.target` (6.3). It is not saved per preset: choosing a new preset clears it (`shaderSelectPreset`, AP:58720-58724), and so does Reset (9.5). So every preset starts at its own target. This replaces OA-74's per-preset target in the override file (Q15, answered by OA-79).
- **The chooser** is the side-panel option chooser the other option rows use (`QA_SHADER_OPT_MENU`, with the spec `persist.gammaos.shader.custom.target|:Preset's Choice,surface:Just Games,composition:Whole Screen|Apply To`). Since the target is a property, the `@target` pseudo-key of the first draft is not needed.
- **Its value** is the chosen option's label; Preset's Choice when the property is empty. The rows under it follow the resolved target (9.2).
- **A change** is written to the property and reaches the runner as 9.7 says. Nothing is written to the preset or its shaders.
- **Localisation.** Nano's translations are English-keyed JSON, one file per language in `nano/ps3xmb/i18n/` (21 files; `NanoI18n.h`), looked up with `trDyn`. Android added ten entries to each of the 21 files: the seven labels **"Apply To"**, **"Preset's Choice"**, **"Just Games"**, **"Whole Screen"**, **"Shape"**, **"As Shown"** and **"Sharpen Pixels"**, and the three rows' descriptions (Sharpen Pixels, Apply To and Shape; 9.2). Linux takes all ten with the shared Nano change. The status texts in section 10 reuse "Just Games" and "Whole Screen".

### 9.4 The value rows

- **One row per meta line,** in the meta's order: the order of the `#pragma parameter` lines, each owned by the first pass that declares it (4.4).
- **The label** is the parameter's description. **The value** is the current value with the meta's decimals: `ps3FormatNum` on the row, and `gs_format_value` (`%.*f`, `GSM:241-245`) in `.shader_params` (`gs_param_values_line`, `GSM:450-455`), with the same decimals, so the row and the file agree.
- **The slider** is today's (`openShaderParamSlider`, `PS3:11970-11981`). Its minimum, maximum and step come from the meta. A step at or below 0 becomes (max - min) / 100, then 0.01 if that is not above 0. The decimals are at least the step's size (0 from a step of 1, 1 from 0.1, 2 from 0.01, else 3), and as many more, up to 6, as the step, the range's ends and the initial value need to be written as themselves, so a step of 0.25 is saved as 0.25 (`gs_param_meta_parse`). The slider opens at the current value.
- **Live, as today.** Each step rewrites `.shader_params`, so the picture changes while the slider moves (`shaderApplyParamLive`, `PS3:11650-11660`). Cancel restores the value the slider opened with.
- **Saved on confirm.** Confirming writes the preset's override file (9.6). It is not written at every step, so a drag does not rewrite a second file each step on an SD card.
- **A saved value outside the meta's range** (the preset was edited since) is shown as saved, and the slider clamps it on its first move. The runner uses the value the file gives, unclamped, as today (`gs_param_values_next`, `GSM:460-490`).
- **More than 64 parameters** get paged rows *(unverified: whether Nano's menu pages long lists today)*.
- **Built-in rows** keep their `persist.gammaos.shader.<type>.*` keys, which are already saved per type.

### 9.5 Reset to Defaults

- **The two Reset rows do the same thing:** the one at the bottom of Parameters and the copy at the top level of Global Shaders (`PS3:11828-11833`). For a custom preset, Reset:
  1. deletes the preset's override file;
  2. empties `.shader_params`, so every value returns to the meta's `initial`, the preset's own value;
  3. clears `persist.gammaos.shader.custom.target` (Preset's Choice), as Android's `shaderResetActive` does (AP:58481-58488), and republishes `sys.thimsy.shader.bundle` with the preset's own target (9.7) if the choice had changed it.
- The rows then show the preset's own values and target.
- **Resolution Scale, Scanline Density and Shape** keep their values, as on Android.
- **For a built-in,** Reset is unchanged: each menu key goes back to the table default (`shaderResetActive`, `PS3:11682-11700`).

### 9.6 Saved per preset: the override file (was question Q8)

- **Where.** `GammaShader/.params/<name>.ovr`. `<name>` is the first 32 hex digits of the sha256 of the preset's canonical path: the same name the cache index uses (4.9), from the same shared function. The first draft named the file by a sha1; one hash is simpler.
- **The canonical path** is the `realpath` of the path in `persist.gammaos.shader.custom.preset`, after Android's `/sdcard` mapping (4.2) and, on Linux, the path links.
- **The format.** Text, one item per line, written by atomic rename:

  ```
  thimsy-overrides 1
  preset /data/media/0/GammaShader/crt/crt-geom.slangp
  param CURVATURE 0.50
  param SCANLINE_WEIGHT 2.0
  ```

  - `preset` is the canonical path. It is checked on read; a file whose path does not match (a copied file, or a hash collision) counts as no overrides.
  - There is no `target` line since OA-78: the target is `persist.gammaos.shader.custom.target` (9.3). A `target` line in an older file is an unknown line and is skipped.
  - `param` lines appear only for values that differ from the preset's own, compared as text at the meta's decimals, so float noise never writes a line.
  - Unknown lines are skipped, so a later version can add items. A file whose first line is not `thimsy-overrides 1` counts as no overrides.
  - When nothing is left to save, the file is deleted.
- **Never in the preset or shader files.** Nano writes only this file, `.shader_params` and the name of its preset beside it. shaderc never reads the override file (4.9).
- **It survives a cache rebuild.** It is outside the cache (`/data/misc/thimsy/shaders/` on Android, `/storage/.cache/thimsy/shaders/` on Linux; 4.9), so eviction, a new shaderc version or a deleted cache leave it alone. It is keyed by path, not contents, so it also survives an edit of the preset. A parameter the edited preset no longer declares is ignored, and dropped at the next write.
- **Moving or renaming the preset** gives it a new path, and so no overrides. That is accepted.
- **On picking a preset** (`shaderSelectPreset`, `PS3:12092-12110`). Today Nano unlinks `.shader_param_meta` and `.shader_params`, so one preset's values do not leak into another. Now Nano unlinks the meta and `.shader_target`, clears `persist.gammaos.shader.custom.target` (as Android does, AP:58720-58724), writes `.shader_params` from the new preset's `param` lines (empty when it has none), and then starts the compile. The runner adopts the bundle and its values together, and nothing leaks.
- **Android today (ad08f59)** still clears `.shader_params` on a new preset and keeps no override file, as before this design. Per-preset values reach Android with the shared Nano change (15).
- **At boot** with a custom preset on, the launch policy reads the override file before it publishes the bundle (4.10, 9.7).
- **Migration.** On the first start of this version, `.shader_params` holds the current preset's values. Nano writes them into that preset's override file once, so nothing the user set is lost. Whoever writes `.shader_params` names its preset beside it (`.shader_params.preset`), and the migration runs only when that name is absent or names the current preset: a preset changed by another route (the Settings tree's row, a restored backup) gets its own saved values or none, never the previous preset's.
- **One copy of the rules.** What is written when is shared code beside the launch policy (`nano/shade/ShadeCompile.h`, "A preset's saved values"): the policy, the menu's pick, a slider's confirm and Reset all call it, on both builds. On Android no launch policy runs, so Nano also looks at the preset at its start and with its half-second checks, and gives a preset changed by another route its own values (`presetAtStart`, `presetChanged`; CU-GROUP-W40-3).
- **Exposure on Android.** `GammaShader` is in shared storage, which any app with all-files access can write. The override file holds numbers; Nano reads it with the strict shared parser, and a bad file counts as no overrides. The values reach the runner through `.shader_params`, as today. So the file adds no new exposure.

### 9.7 How a change reaches the runner, without recompiling

**Both are run-time inputs, not compile inputs.** The values are uniforms (`bind ... param:<id>`, 5.3), and the target only changes what the runner binds to `Original` and the viewport, and the output size (3.4). Neither is in the cache key, and shaderc reads neither (4.9). So one bundle serves every value and both targets, and no change from this sub-menu runs shaderc.

| Change | Nano does | Linux | Android |
|---|---|---|---|
| **A value** | rewrites `.shader_params` at each slider step (atomic rename); writes the override file on confirm | the hook sees `.shader_params` change through inotify on `GammaShader/` (`GS:236`, `GS:275`) and sets the uniform at the next flip | the runner sees the new mtime (`RE:filters/GammaGLSLShaderChain.cpp`:1828-1864) and sets the uniform |
| **The target** | writes `persist.gammaos.shader.custom.target`, then republishes `sys.thimsy.shader.bundle` as `<new target>:<same key>` and `sys.gammaos.shader.custom.target_now` through the shared launch policy (4.10, 4.11) | the hook sees the `sys.*` key change through inotify on the store (`GS:275`). At the next flip it re-plans for the new target: the `SRC`/`CRTC` handling and the scanout buffer's size (7.2) | SurfaceFlinger reads the property each frame (8.2; as built today, `gammaCustomTarget()` reads `custom.target` itself, AP:221263). `gammaShaderMode()` flips between `Surface` and `Composition`, and the existing paths do the rest: for Surface, the game layer is marked through `thimsySurfaceFilterTarget` and the display is no longer forced to client composition (8.5); for Composition, the scratch post-pass turns on (`gammaCompositionShaderOn`, P:187018-187051) |

- **What a target change resets.** History, feedback, the pass targets and `FrameCount` start again, because `Original` and the viewport now mean something else. The values are kept. A change to Surface also starts the pixel-grid detection (7.3); a change to Composition stops it.
- **What it does not redo.** The bundle is not reloaded. On Android, `ThimsyBundleChain` keeps its linked programs per bundle key; only the per-output state is rebuilt for the new target (8.3). On Linux, the runner's programs stay linked; only the sizes are re-planned (5.6).
- **How fast.** A value shows within one frame of the slider step. An Apply To switch shows within two frames of the confirm. Check SL-1 measures the switch, and SL-7 both.
- **The design supports this.** The bundle does not depend on the target (4.9); the target travels with the key in one value (4.11); both runners already draw both targets (7.2, 8.3, 8.5). The additions are Nano republishing on a menu change, and each runner treating a new target with the same key as a re-plan, not a new bundle.

### 9.8 Built-in types (question Q14)

- **Today the type chooses the target.** On Android, CRT Simple, LCD3x, LCD and Blur Fill draw on the composition, and 4:3 and 8:7 Cropped on the surface (8.2).
- **Recommended: in v1, the Apply To row is for custom presets only.**
  - CRT Simple, LCD3x and LCD get the row when they become presets in SA3 (11). They are then bundles, and the row works as for any preset. Until then, Android's built-ins are SkSL engines that run only in the composition post-pass. Making them draw on a surface would need a second engine path that SA3 removes anyway.
  - Blur Fill never gets it: it fills the bars around the game, and the surface target has no bars.
  - The cropped types never get it: their target is part of their geometry (8.5 step 4; PLAN section 7), and Global Shaders shows them no Parameters row today. Since OA-78 they get a Sharpen Pixels row instead (9.2).
- This is question Q14.

### 9.9 The shared code (OA-73)

- **`nano/shade/GlobalShaderModel.h`,** header-only C11 that also compiles as C++, beside the existing meta and values parsers (`GSM:380-490`):
  - `gs_target` (`surface`, `composition`), with its parse and name functions, and `gs_target_options()`, the three Apply To options and their labels (Preset's Choice, Just Games, Whole Screen), like `gs_res_scale_options()` (`GSM:277`);
  - since OA-78, the parse rules and options of `custom.crop` (Shape), `crop.reconstruct` (Sharpen Pixels) and `crop.debug` (6.3), and `gs_shader_rows()`, the rows Global Shaders shows for a type and a resolved target (9.2);
  - `gs_target_resolve()`: the order of 3.6. It takes the menu value, the preset key and the pragma, each optional, and returns the target and its origin. shaderc calls it with no menu value. Nano calls it with the menu value and the bundle's own target in the slot its `target-from` names. One function, so the order is written once;
  - the `.shader_target` line's parser and formatter;
  - the override file's parser and formatter (values only), the rule for which lines are written, and its name from the path (the hash shared with the cache index).
- **`nano/shade/PixelGrid.h`** (OA-78): the detector and its planning maths, C11 (7.3.2). With it `ThimsyGridBorder.h`, the border ring's reader, and `BorderGrid.h`, which joins the two (CU-BORDER59-5).
- **`nano/shade/ShadeCompile.h`,** the launch policy (4.10): it publishes `<effective target>:<key>`, and the resolved target in `sys.gammaos.shader.custom.target_now`, after a compile, at boot, and when the menu changes the target.
- **shaderc** writes `.shader_target` with the model's formatter.
- **Shared Nano** (`NanoMenuPS3Menu.cpp`, compiled by both builds): `buildShaderSubmenu` with the Apply To, Shape and Sharpen Pixels rows (as Android has them), `buildShaderParamsSubmenu` with the value rows, the slider's confirm writing the override file, `shaderResetActive` and `shaderSelectPreset`. The only per-build step is the property write, Nano's `property_set`, which both builds already provide.

---

## 10. Status values

These extend the shared `gs_status` (`nano/shade/GlobalShaderModel.h`:340-375 on `step/w26-shaders`). Both builds use the same text and the same Nano wording.

| Value | Set by | Nano's Custom Shader row |
|---|---|---|
| `ok` | runner | the preset's name, and the effective target as "Just Games" or "Whole Screen", the Apply To row's own labels (9.3) |
| `ok`, surface target, no game running (new) | Nano, from the effective target while its home is shown (no game running) | the preset's name and "Applies when a game runs", the same on both builds, so a surface preset picked from the home does not look broken |
| `compiling` (new) | launcher, in `sys.thimsy.shader.compile` | "Preparing..." |
| `passes:<n>` or `passes:<n>/<max>` | runner (budget) | "Incompatible (too many passes)" |
| `parse_fail` | shaderc (preset, includes, pragma, a bad `thimsy_target` key value) | "Incompatible (invalid preset)", plus the first line of `.shader_error` |
| `compile_fail` | shaderc (glslang, SPIRV-Cross) or runner (driver link) | "Incompatible (unsupported)", plus the first line of `.shader_error` |
| `unsupported` (new) | runner: no variant for this context (4.7), no route for a Vulkan RenderEngine (4.8), an unknown bundle format | "Incompatible (this device)" |

**Which status Nano shows.** Nano shows the compile status while it is not `ok`, and the runner's status after that. With this change both builds publish a status for every custom type, which closes `GS:432` divergence 9 and that document's own question Q8 (`GS:454-456`; not this document's Q8).

---

## 11. The built-ins as presets

### 11.1 What changes

- **CRT Simple, LCD3x, LCD and Blur Fill** become `.slangp` presets with `#pragma thimsy_target composition`, shipped in the image:
  - Linux: `thimsy-shaders`, `/usr/share/thimsy/shaders/builtin/<type>/`;
  - Android: `/system/etc/thimsy/shaders/<type>/` *(unverified path)*.

  They are compiled into format-2 bundles **on the Linux host build** and the bundles are checked in under `nano/shade/builtin/`, so the device never compiles them and both images ship the same bytes. AOSP copies them into the image; it needs no host glslang or SPIRV-Cross (GammaOS's `libglslang_ra` and `libspirv_cross_ra` are `vendor_available` only, not `host_supported`; `GH external/glslang/Android.bp`, `external/spirv-cross/Android.bp`:17-19). A host test recompiles the presets with the pinned shaderc and fails if the result is not byte-identical to the checked-in bundles. The alternative, building shaderc's own libraries `host_supported` on AOSP (4.1) and compiling there, stays open if checking in generated files is unwanted.
- **Their parameters** stay the existing `persist.gammaos.shader.<type>.*` keys. Each preset carries `thimsy_builtin = "<type>"`, which shaderc writes as `builtin <type>`, and the runner binds the parameters from the shared model, as format 1 does (`SHADE:include/thimsy/shade_core.h`:201-203). So Nano's rows are unchanged. **`thimsy_builtin` is a proposal** beyond what was discussed: it is the open part of Q11, whose `thimsy_target` part OA-74 answered. shaderc accepts it only for presets under the image's built-in directory, so a user preset cannot claim a built-in's parameters.
- **4:3 and 8:7 Cropped** stay a geometry policy (`gammaCropProjection`, which Android replaced with `gammaCropScale` in 2b90598, before OA-78, and the layer's on-screen rectangle; PLAN section 7) plus one surface pass. The pass becomes a `.slang` sharp-bilinear preset with the default target. The projection is not something a preset can express, because it moves where the layer appears.
- **One engine.** Once proven (11.2), Android's SkSL built-ins (`GammaCrtSimple` and the rest) and Linux's format-1 bundles retire. Both builds then run the same bundles.
- **When.** Not in the first Linux build. Linux v1 keeps the format-1 built-ins W26 delivers, which already give every built-in on Linux (OA-70). Both builds convert together in SA3 (13), after 11.2's proof.
- **The Apply To row** comes to CRT Simple, LCD3x and LCD with that conversion, if Q14 is accepted (9.8).

### 11.2 How to prove they look the same

1. **On the host (automated, 12.4):** render each built-in on the same runner, once as its format-1 GLES port and once as its format-2 preset bundle. Use test images at 640x480, 720x720 and 1920x1080, each at the defaults and at both ends of every slider. Pass when no channel differs by more than 1/255 *(threshold unverified; set when first run)*. The format-1 ports are exact ports of the GammaOS SkSL (`GS:16-20`), so this proves the preset against the original maths.
2. **On the RG Cube:** a test-pattern image shown full screen. Capture the old SkSL built-in and the new bundle through the debug dump (12.5) and compare with the same threshold. Not `screencap`: whether it includes the global post-pass is *(unverified)*.
3. **Across builds:** the RG CubeXX on Linux against the RG Cube on Android (both 720x720, `GS:410`), photographed, as SH-3 does.

---

## 12. Testing

Each test is here because it catches a failure that matters, at a cost that pays (OA-73).

| # | Test | Where | Why it is effective |
|---|---|---|---|
| 12.1 | **Pragma and preset-key rules:** a table of about 40 cases. Each grammar line, case errors, comments, an unknown value, a missing value, a declaration in a shared line, in an include, in an `#ifdef`, two passes agreeing, two disagreeing, preset key alone, preset key against source (the key wins, with a warning), a bad key value, `#reference` override order, `.glslp`, and the default when absent | host. shaderc's preprocessing and pragma reader is a pure function over an in-memory map of path to text (file reading is a separate step), so the table feeds it files directly, with no mocks | pure logic with many edge cases; a wrong default or a missed contradiction would route a preset to the wrong path on every device |
| 12.2 | **Corpus compile:** shaderc over every `.slangp` of the slang shaders shipped with the RetroArch version in the image (OA-75: no separate copy), pinned to that version. The result per preset (ok, or the failure class, and whether every pass has an ES 1.00 variant) is compared with a committed expectation list. The ES 1.00 count is the coverage figure 4.7 asks for. The oracle for the list is librashader's preprocess and reflection run over the same commit: what it accepts, shaderc must accept too, or have a listed reason *(unverified: that librashader's CLI runs reflection standalone)* | host | real inputs at scale (about 1650 presets) catch include, `#reference`, wildcard, semantic and limit bugs that hand-written fixtures miss. A regression shows up as a diff |
| 12.3 | **Manifest round trip and fuzzing:** shaderc's writer against `ShadeBundle.h`'s parser for every item; a libFuzzer target over the parser. `make check` runs the round trip, the text written out, and the fuzz target over a few thousand damaged files, on GitHub too; the long fuzz run is by hand | host | the parser runs inside SurfaceFlinger and inside games on files from user storage, so a crash there is the worst failure. Fuzzing is cheap |
| 12.4 | **Pixel tests on llvmpipe** (EGL surfaceless, GLES 3): about 20 corpus presets chosen to cover each feature: history (motion blur), feedback, LUTs, aliases, `mipmap_input`, float, sRGB, `absolute` and `original` scales, `frame_count_mod`, `fragcoord`, `.glslp`, a composition-target preset, and a rotated input (a 90 degree transform). Each is run by the shared GL runner and planner (5.6), the code both builds run, on fixed input frames, including replayed runs that must not advance state (8.3), and compared with RetroArch 1.22.2's glcore output for the same frames on the same llvmpipe (headless RetroArch with `--max-frames` and a screenshot) *(unverified: that RetroArch's headless screenshot path works on llvmpipe; librashader's GL runtime is the second oracle)*. Plus the built-in equivalence in 11.2 | host | proves the bind table, the vertex contract, the y orientation and the filter and wrap rules against the reference implementation, the questions marked *unverified* in 4 and 5 |
| 12.5 | **Device checks with reference captures** (section 13). The runner's debug dump (`debug.thimsy.shader.dump`) writes the chain's output for frame N; it is compared with 12.4's llvmpipe output for the same bundle and input | devices | catches driver differences (precision, formats, border clamp) that no host test sees. Run once per family and GPU, not per change |
| 12.6 | **Target precedence table:** every combination of the menu (none, Just Games, Whole Screen), the preset key (none, surface, composition) and the pragma (none, surface, composition), 27 rows, each with the expected effective target and origin. Each row runs the file sources through shaderc's reader (as 12.1 does) and then `gs_target_resolve()` with the menu value, as Nano does | host | the order is the owner's rule (OA-74) and decides where every preset draws. A slip, such as the pragma beating the key, would be silent on every device. The table is the rule written down, and it is small |
| 12.7 | **Override file round trip:** format, then parse, gives the same values; an older file's `target` line is skipped; plus a missing file, a wrong first line, a `preset` path that does not match, unknown lines, a value equal to the preset's own (not written), an empty set (the file is deleted), an id the preset no longer declares, and the one-time migration from `.shader_params` | host, against `GlobalShaderModel.h` directly | the file is the only place the user's choices live; a parse slip loses them silently, and the file sits in storage other apps can write, so bad input must mean "no overrides", never a crash |
| 12.8 | **Host scenario for the Parameters sub-menu,** a new `nano/test/host/scenarios/global_shader_parameters.jsonl` beside `global_shaders.jsonl`. It boots with a custom preset on and a fixture bundle, meta and `.shader_target` (`surface default`) in place; opens Quick Menu > Global Shaders; sees Shape and no Resolution Scale; picks Whole Screen on Apply To, then expects `persist.gammaos.shader.custom.target` = `composition`, `sys.thimsy.shader.bundle` to go from `surface:<key>` to `composition:<key>` with the same key, `sys.thimsy.shader.compile` unchanged (no compile), Resolution Scale and Scanline Density in place of Shape, and the preset's bytes unchanged; opens Parameters, steps a slider and expects `.shader_params` and, on confirm, the override file; picks another preset and back, and expects the values to return and Apply To at Preset's Choice (the property empty, OA-78); then Whole Screen again and Reset to Defaults, and expects no override file, an empty `.shader_params`, the property empty and `surface:<key>` again | host (the scenario runner Nano's other scenarios use) | it drives the real shared menu code through its rows, and checks the promises OA-74 and OA-78 make: no file of the preset is written, the values are saved per preset, a new preset starts at its own target, the rows follow the target, and Reset returns to the preset's own. Written 2026-12-22 (CU-GROUP-W40-9), with the runner's `boot.shader_bundles` for the cached bundles. The host has no captures to read text from, so which rows a target shows is checked by where the keys land, not by their names |
| 12.9 | **Pixel grid (OA-78, 7.3.2):** Android's `ThimsyPixelGrid_test.cpp` cases and generator and its `tests/fixtures/pixel_grid` fixtures, moved to `nano/shade/tests/pixel_grid/`, run against the shared C11 detector; while Android keeps its C++ copy, both run on the same frames and must give the same locks. On Linux, the GLSL ES Passes A, B and C on llvmpipe against `dump_reference`'s output, and the cases of `gs_shader_rows()` (which rows show for each type and target). **The border ring:** Android's tests of the reader and of `ThimsyBorderGrid` on `nano/shade`'s C, in step with Android's C++ (`check-border`); frames with a ring, as `thimsy-border` draws them, through the line pass and Passes B and C on llvmpipe against the native pixels they came from (`grid_gl_test`); the worker's hand-over in the hook, with lost readbacks and a message over the ring (`check-shell`, the `grid_border` scenarios) | host | the detector decides every surface preset's input and Sharpen Pixels. Its rules are pure and have many edge cases (aliases, bars, bob, repeats), which synthetic frames reach and devices rarely do. The reference dump ties each build's GPU passes to one C reference |

**Not written,** because they would only restate code or mock the thing under test:
- unit tests of the GL runners against a mocked GL;
- golden bundle text produced by shaderc and compared with itself. The format-compatibility check between shaderc and `ShadeBundle.h` is 12.3's round trip; the built-in bundles' byte-identity test (11.1) checks a shipped artifact, not the code;
- tests of SurfaceFlinger's routing in isolation;
- a unit test of the Apply To chooser or the slider dialog alone: 12.8 drives them through the real menu.

**The Android runner** is covered by 12.3 (the shared parser), by 12.4, which runs the same shared runner and planner Android compiles (5.6), and by device checks for the adapter (import, transforms, per-output state, captures). If the build-window check in 5.6 forces a separate C++ runner on Android, 12.4 also runs that runner on llvmpipe through a host build of its GL code *(unverified that it builds outside AOSP; a plain GLES file should)*.

---

## 13. Phases

### Linux: the first build (OA-74)

These extend `GS:376-400`'s SH3 and replace its slang details.

**Surface is multi-pass from the start, on both builds.** The discussed phasing had single-pass surface first. With OA-74's surface default, every upstream preset without the pragma is a surface preset, and most are multi-pass, so a single-pass surface runner would leave most presets unusable (8.5, Q1). On Linux the surface target is the hook's existing path, so it costs nothing extra.

| Phase | Work | Done when |
|---|---|---|
| **SL1** | `nano/shaderc/` (preprocess, pragma, `#reference`, semantics, glslang and SPIRV-Cross built with exceptions, the ES 3.10 retry, LUT decode, cache and index, status, `.shader_target`); `nano/shade/ShadeBundle.h` format 2, moved from `manifest.c`; `gs_target_resolve()` in `GlobalShaderModel.h` (3.6); Buildroot recipes for glslang and SPIRV-Cross; tests 12.1 to 12.3 and 12.6 | the corpus list is committed and passes; the fuzzer has run for one hour clean. *Written 2026-12-08 (CU-SHADERC): the code, the Buildroot recipes and tests 12.1, 12.3 and 12.6, which run on GitHub. The tool's own tests (`check-tool`), the corpus list and the fuzzer's hour wait for the build window (TODO.md)* |
| **SL2** | the GL runner moved to `nano/shade/gl/` with format 2: bind table, bare preamble, `quad01`, the formats and their fallbacks, border wrap, `original` scale, the new limits; `nano/shade/ShadeChainPlan.h` (5.6); the hook's `SRC`/`CRTC` handling for both targets (7.2); the pixel grid for surface presets and Sharpen Pixels (7.3.2): `nano/shade/PixelGrid.h`, Passes A, B and C in GLSL ES, the non-blocking readback and the worker; tests 12.4 and 12.9 | the pixel tests pass on llvmpipe. *Written 2026-12-08, uncompiled: the pixel grid by W37-shade and CU-GRID; the rest by SHADE-CHAIN (CU-SHADE-CHAIN-1 to -14), with 12.4's rules on small presets in `runner_test` and the planner's in `core_test`. The corpus presets against RetroArch's own output and `gs_shader_rows()`'s cases of 12.9 wait (TODO.md)* |
| **SL3** | the shared launch policy `nano/shade/ShadeCompile.h` and the Linux `nanoplat` spawn through `thimsy-session` (sandbox, limits, properties); Nano: one Custom row, the target info, the new status values; **the menu** (9): the Apply To row (one property, cleared on a new preset), Shape, Sharpen Pixels and `gs_shader_rows()`, the value rows saved per preset, Reset, the override file and its migration, Android's ten localisation entries (seven labels, three row descriptions) in every language file; the override file in `GlobalShaderModel.h`; tests 12.7 and 12.8; `Cap::CustomShaders` true | the host scenario with a custom preset passes, and 12.8 passes; the overlay over a game shows the parameters, and Apply To switches a plane-scaled game between the targets without a compile |
| **SL4** | device checks (13, below) on the ARC, then each family with O6 | the checks pass, and the compatibility list is published |

**Order: the target before any custom preset runs.** Until the hook reads the effective target from `sys.thimsy.shader.bundle`'s `<target>:<key>` (4.11), it reads Apply To's Preset's Choice as surface (W37-shade-1). A preset that declares composition (the `thimsy_target` key or the pragma) would then run on the native pixels. So `thimsy-shaderc` and the session's runner (`global-shaders.md` SH3) and `Cap::CustomShaders` (SL3) land only with that reader, never before it. Nothing in the code checks this order; the owner accepted that (OA-82 Q3), so it is kept here, in `global-shaders.md`'s SH3 row and in TODO.md. *The reader is written (SHADE-CHAIN, 2026-12-08, uncompiled; CU-SHADE-CHAIN-9): the hook resolves Apply To, then the bundle's own target, then surface. SH3 and the Cap may land on any branch that has it.*

**The built-ins on Linux.** Linux v1 keeps W26's format-1 built-ins (CRT Simple, LCD3x, LCD, Blur Fill and the cropped types), which meet OA-70 on their own. They become presets with SA3, on both builds at once, after 11.2's proof.

### Android: AOSP windows

| Phase | Work | Window |
|---|---|---|
| **SA0** | per-device RenderEngine check: `getprop sys.gammaos.renderengine.active`, `sys.gammaos.renderengine.vk_ok`, `persist.gammaos.renderengine.backend`, `debug.renderengine.backend` on the RG Cube (Mali-G57), a T618 device, Helio G99, a Dimensity and a Snapdragon device, with each type set; any persisted `skiavk` counts as Vulkan (4.8) | no build needed; before SA1 |
| **SA1** | `thimsy-shaderc` as an AOSP `cc_binary` with its own glslang and SPIRV-Cross (4.1), run as the `thimsy_shaderc` init service in its memory cgroup (4.10); the shared launch policy with the Android `nanoplat` spawn; the property carries the effective target (8.2), and a target change on the same key re-plans without reloading (9.7); the Apply To row, already written in ad08f59 (OA-78), switches from SurfaceFlinger's own resolver to the bundle's target (8.2); `ThimsyBundleChain` around the shared runner (5.6) for composition (8.3), with per-output state, the frame rules and the capture rule; the **surface runner** (8.5, multi-pass, transforms undone, excluded from flattening); `custom-vk` stops forcing Vulkan; status for every custom type; **one pixel-grid detector** (Q16, answered by OA-79): `ThimsySurfaceScaler` includes `nano/shade/PixelGrid.h` in place of `ThimsyPixelGrid.cpp`, Android's fixtures and its 73 host tests run against the shared copy from `nano/shade/tests/pixel_grid/` (7.3.2), and the C++ copy retires | the first AOSP window after the first Linux build. Composition and surface ship together (question Q1) |
| **SA2** | Vulkan RenderEngine support by 4.8's route, **only if SA0 found a device that needs it** | the next window |
| **SA3** | built-ins as presets on both builds (11), after 11.2's proof; the old engines retire (8.6; the Vulkan chain only after SA0, and after SA2 where SA0 found a device) | the window after SA1 has shipped for one release |

### Device checks

These extend `GS:402-418`.

| Check | What | Pass |
|---|---|---|
| **SL-1** target routing | On the Cube: a pragma-less preset, the same preset with `#pragma thimsy_target composition`, the same preset with the preset key `thimsy_target = "composition"` over a `surface` pragma, and the pragma-less preset switched to Whole Screen and back on the Apply To row, each with the Quick Menu open. Then, with a history or feedback preset (motion blur) on each target: a screenshot, Nano's frozen frame, `screenrecord`, and the status bar animating over a paused game. Then the same on a portrait-native panel (a 1080x1920 Snapdragon device) | surface leaves the menu and status bar unshaded and does not force display client composition (`dumpsys SurfaceFlinger`); composition shades the whole screen. Captures show what the panel shows; `FrameCount`, history and feedback advance only with new game frames (a paused game's motion blur stays still); no target is resized each frame. On the portrait panel, scanlines run along the game's own rows on both targets. On Linux, a game that scales to the panel itself gives the native-pixel picture on surface and the finished frame on composition (OA-78). The key beats the pragma. An Apply To switch takes effect within two frames, with no `compiling` status and no change to the preset's files |
| **SL-2** features | 12.4's preset list, captured through the debug dump on the Cube (Mali-G57), the ARC (G52), an H700 (G31), a portrait-panel device (the ARC-D on Linux, the Snapdragon device on Android), and a GPU without `OES_texture_float_linear` if one exists among them (the fallbacks of 4.5.3) | within 12.4's tolerance of the llvmpipe output; the fallback notes appear in the status |
| **SL-3** both targets on a scaled plane | An SDL3 test game with a window smaller than the mode (Linux), first with a surface preset, then with a composition preset (a bezel or whole-screen curvature preset) | surface: the shader sees the `SRC` rectangle at its native size and fills the `CRTC` rectangle. Composition: the shader sees the picture scaled into the `CRTC` rectangle of a mode-sized image, and its output fills the whole mode, bars included |
| **SL-4** compile time | a 1-pass, a 6-pass and a 30-pass preset, cold and cached, on an A35 (RK3326), an A53 (H700) and the Cube | cold under 10 s for 6 passes on an A53 *(target guess)*; cached adoption without a dropped game frame |
| **SL-5** cost | see section 14 | within the targets |
| **SL-6** status | a broken preset, a contradictory pragma, a preset over the budget, an ES 3-only bundle in a GLES 2 game (Linux S2) | the right status and text on both builds |
| **SL-7** parameters and frames | change sliders and Apply To on preset A, switch to B and back, then reboot; clear the shader cache and pick A again; Reset to Defaults on A; on Android, also with a screenshot and a status-bar change between frames | A's values return after the switch, the reboot and the cache clear, and its target returns to the preset's own after the switch (OA-78) and stays as chosen across the reboot; Reset gives the preset's own values and target; a value change shows within one frame and an Apply To switch within two; `FrameCount` advances once per game frame |
| **SL-8** memory | shaderc on `crt-royale` on a 1 GB H700 device (Linux) and on the smallest-RAM Android device (the init service's memory cgroup) | shaderc starts under its limit (the allocator's start-up is not refused), stays within it or reports `out of memory`, and the game is unharmed |
| **SL-9** native pixels (OA-78) | A surface preset (a scanline preset) and 4:3 Cropped with Sharpen Pixels on: RetroArch with Genesis Plus GX (Sonic 2, 320x224) and Snes9x (256x224) at bilinear and at nearest, SeedlessDS, PPSSPP at 2x internal resolution, an SDL3 game on a scaled plane, on the Cube (Android) and on the ARC, an H700 and the ARC-D (Linux). With `crop.debug` on | each axis locks to the native size within a second of a still scene (`sys.gammaos.shader.crop.state`), scanlines fall one per native row, PPSSPP's high resolution stays unlocked, a game that lets the plane enlarge uses its own texels, and the ARC-D's rows run along the game's rows. GPU time for detection within 1 ms on a G31 at 640x480 *(target guess)*, and no added frame of latency. Off (a composition preset, or Sharpen Pixels off): no detection work at all |
| **SL-10** grids under 1.5, their cost and path S2 (nano-144 3ba12d96, CU-GRID) | ARMSX2 at native resolution (a 512x448 PS2 game), Dolphin at 1x (640x528 GameCube), SwanStation at 480i (368x480), a coarse 2D game (Sonic 2), smooth 3D (PPSSPP at 2x), each with 4:3 Cropped and Sharpen Pixels on, on the ARC-D (RK3566) and an H700 device; the same on path S2 (import disabled); against the same games with build 47's detector (`GRID_BASE_REV`) | the PS2, GameCube and 480-line grids lock (`crop.debug`); the GPU time of Passes A and B per frame no more than build 47's where build 47 locked the grid (Pass A's 20 rows only while a fine lock holds or a try is due); `make bench-grid`'s CPU table at or below build 47's per content type; S2 keeps three readbacks in flight without a stall |

---

## 14. Performance budgets per chip

These are targets *(guesses until SL-5 measures them)*, measured as `GS:328-347` measures. The built-in targets of `GS:332-340` stay. For custom presets the shader's GPU time per frame, at the panel's resolution, is:

| Family (GPU) | Output | 1-pass light (`zfast-crt`) | 4-pass medium (`crt-easymode-halation`) | heavy (`crt-royale`) |
|---|---|---|---|---|
| RK3326, H700 (Mali-G31 MP2) | 640x480 | 1.5 ms | 6 ms | refused by the budget, or too slow: listed |
| RK3566 (Mali-G52 2EE MP2) | 640x480 | 1.0 ms | 4 ms | listed |
| S922X (Mali-G52 MP6) | 854x480 | 0.7 ms | 3 ms | listed |
| RG Cube, Android (Mali-G57 MC2) | 720x720 | 1.0 ms | 4 ms | listed |
| Snapdragon (Adreno 650 and later) | 1080x1920 | 1.0 ms | 3 ms | listed |

- **Surface against composition.** On Android a surface preset costs the same chain over the game's rectangle, and saves the whole-display client composition. It should cost less than composition *(unverified)*.
- **Native pixels (OA-78).** A surface preset adds the pixel-grid detection (7.3.2): about one and a half full-screen passes of GPU work into tiny targets, plus a small Pass B, and runs the chain on the native image, which is far smaller than the panel (320x224 against 720x720), so most chains get cheaper. Detection runs only for a surface preset or Sharpen Pixels. SL-9 measures it.
- **Cost while waiting.** Compiling costs no GPU time. Linking costs at most one pass per frame (8.3).
- **Shader off:** zero, as `GS:345` requires.
- **A preset that misses its target** still runs. It is listed with its cost in the compatibility list (`TODO.md`:44), and Resolution Scale is the user's control.

---

## 15. Parity: Android against Linux

The last column lists **proposed** exceptions only. None is added to `FEATURE-GAPS.md` yet: each depends on an owner answer (Q2, Q12, Q13) or on SA0, and is added there, or dropped, when that is settled. `FEATURE-GAPS.md` row Q-15 still says "Not planned", although OA-70 put global shaders in Linux v1; that row's update belongs with OA-70's own follow-up, and it should then point at this design.

| Feature | Android | Linux | Proposed exception for `FEATURE-GAPS.md` |
|---|---|---|---|
| `.slangp` and `.glslp` presets, every preset feature | bundles | bundles | — |
| `#pragma thimsy_target`; surface by default | honoured | honoured. The targets differ for every game, as on Android: surface runs on the native pixels (7.3); composition on the finished frame, or on the whole mode with its bars for a plane-scaled game (7.2). What differs is only what else is on the screen: Linux has no status bar or other layers, and its menu is on its own plane under either target | — (no other layers on Linux is not a missing feature) |
| The preset key `thimsy_target`, and the order of precedence (3.6) | honoured, with the same shared `gs_target_resolve()` | honoured, with the same function | — |
| Apply To row (Preset's Choice / Just Games / Whole Screen), one property cleared on a new preset, never in the preset's files (OA-78, 9.3) | written (ad08f59), resolved by SurfaceFlinger until SA1 | from SL3 | — (the shape on both builds, OA-79 Q15) |
| Shape row on Just Games; Resolution Scale and Scanline Density only on Whole Screen (9.2) | written (ad08f59) | from SL3 | — |
| Sharpen Pixels for 4:3 and 8:7 Cropped, off by default | written (ad08f59) | from SL2 and SL3, with the crops' port (`global-shaders.md` 4.4 on `linux-next` follows, 7.3.2) | — |
| Apply To for the built-in types | no, in v1 (Q14) | no, in v1 (Q14) | — |
| Quick Menu under a composition preset | shaded (today) | unshaded | **proposed,** unless Q2 picks parity |
| Compiler | `thimsy-shaderc`, launched by the shared policy in Nano (an init service) | `thimsy-shaderc`, launched by the shared policy in Nano (through `thimsy-session`) | — |
| Vulkan RenderEngine devices (including a persisted `skiavk`) | by 4.8's route if SA0 finds a device | never needed | **proposed,** only if SA0 finds one |
| GLES 2 contexts | ES 1.00 bundles only; no known device | ES 1.00 bundles only, for games that fall back to path S2: almost no custom preset (4.7) | **proposed** for Linux path S2, until Q13's integer lowering |
| Border wrap | where the GPU has it | where the GPU has it | per GPU, in the compatibility list |
| History, feedback, LUTs, float and sRGB | real | real | — (closes `GS:427` divergence 4) |
| Pass limit | memory budget | memory budget | — (closes `GS:433` divergence 10) |
| Status for every custom type | yes | yes | — (closes `GS:432` divergence 9) |
| Parameter values saved per preset in the override file, with Reset to the preset's own (9.6) | yes, from the first Android build that carries the shared Nano change, SA1 at the latest (it works with the old engines too, which read `.shader_params`). Not yet: ad08f59 still clears the values on a new preset | yes, from SL3 | — |
| What a surface preset sees | the game's native pixels, rebuilt from the grid found in the game layer's buffer, upright; output at the picture's display size (OA-78; written, ad08f59) | the same, from the grid found in the frame the game presents (7.3.2) | none: the same rule on both builds (OA-78, which reverses OA-75 Q3's finished frame) |
| Custom shader on Nano's home | composition shades the home; a surface preset shows "Applies when a game runs" | the same (Q12) | — |
| Captures and recompositions | never advance the chain; captures show the last shaded output (8.3) | not applicable: no capture path through the chain | — |
| Mirror replay, protected layers | handled | not applicable | already listed (`GS:430`, divergence 7) |

---

## 16. Risks

| Risk | Effect | Mitigation |
|---|---|---|
| Existing Android custom presets change meaning: pragma-less now means surface | users' presets stop shading the menu and other layers; a preset that relies on the whole screen (a bezel) looks wrong | the owner chose this (OA-74); the fix needs no file edit: Whole Screen on Global Shaders' Apply To row (9.3). It lasts until another preset is chosen, so a preset that must always draw over the whole screen carries the preset key (3.3). The release notes say so; question Q1 |
| A user's override file is lost or misread | the user's parameter values silently return to the preset's own | one strict shared parser, the round-trip test (12.7), atomic writes, and a one-time migration from `.shader_params` (9.6) |
| SPIRV-Cross GLSL ES output differs from RetroArch's in ways the corpus compile does not show | wrong pictures that compile | the pixel tests against RetroArch (12.4) and the device dumps |
| The per-stage `TPV`/`TPF`/`TUV`/`TUF` renames or plain-uniform emission behave differently in the pinned SPIRV-Cross *(unverified)* | the bind table misses names; `compile_fail` | settled in SL1 and SL2 against the corpus and the pixel tests; the fallback is `flatten_buffer_block`, as RetroArch does, or a real UBO with `glBindBufferBase` |
| shaderc's own exception-enabled glslang and SPIRV-Cross differ in output from GammaOS's `_ra` builds | Android presets that worked in the old engines change | the same pinned sources (4.1); the old engines stay selectable for comparison for one release (8.6) |
| glslang on 1 GB devices runs out of memory on large presets | `compile_fail` | limits (4.10); a heavy preset can be compiled once on a bigger device and the cache copied *(later)* |
| SELinux on Android blocks the init service, its AID or domain, the memory cgroup option, or SurfaceFlinger's read of `/data/misc/thimsy` *(unverified)* | no bundles on Android | build-window items in SA1; the policy is Thimsy's own, in the patch |
| Integer-free presets are rare (4.7) | GLES 2 games on Linux path S2 get almost no custom preset | Q13 |
| How `frameworks/native` includes `nano/shade/ShadeBundle.h` *(unverified)* | a copy instead of shared code | the patch tooling generates the copy and a test checks it is byte-identical (OA-73: the stated reason) |
| Buildroot recipes for glslang and SPIRV-Cross take longer than expected | SL1 slips | they are standard CMake packages; the host build is the same code |
| Program link stalls on Mali | a dropped composition frame when adopting a chain | one pass per frame, program binaries cached, files read off the RenderEngine thread (8.3) |
| The surface runner's per-layer targets leak on layer churn | memory growth in SurfaceFlinger | freed on layer removal and preset change; budget-counted; an SL-1 soak |
| The pixel grid locks a wrong grid (a soft bilinear picture locks its alias `s / (s - 1)`, PGP section 15) or no grid on a GPU without float colour buffers | a surface preset's scanlines at the wrong pitch, or on the emulator's pixels | shared fixtures for each case found (12.9); `crop.debug` shows the lock; an unlocked axis falls back to the emulator's own pixels, never to nothing; SL-9 per GPU |
| The `SRC`/`CRTC` tracking in the hook breaks a game that the pass-through handled | a black or wrong picture | the refusal fallback re-issues the game's call (`GS:368`); SL-3 |

---

## 17. Questions for the owner, with recommendations

1. **Q1. Ship Android's composition and surface runners together?** With surface as the default, a bundle runner that only does composition would leave every pragma-less preset unshaded, because PLAN section 5 forbids falling back to composition.
   - *Recommended: ship both in one AOSP window (SA1), multi-pass surface included.* The alternative is a temporary rule "absent means composition on Android until the surface runner ships", which breaks OA-72 for a release.
2. **Q2. Should Android's composition target leave Nano's Quick Menu and button map unshaded, as Linux does?**
   - *Recommended: yes, for parity* (`GS:440-442` Q1). RenderEngine draws Nano's overlay layers after the post-pass. That is a small change in the same dispatch, and it makes "composition" mean "everything but Thimsy's own menus" on both builds.
3. **Q3. Native-size rendering. Answered by OA-75: not pursued. Reversed by OA-78 for pixel-grid detection.**
   - OA-75, the owner: "Shaders can only see the finished frame and that will have to do." No native-size rendering, fake modes, SwitchRes capture or hand-off to RetroArch's shaders, on either build. That part stands.
   - OA-78 (2026-12-06), the owner: "Turn off grid reconstruction by default (only necessary for shaders that require it)", and users' own global shaders run on the same grid reconstruction. So a surface preset runs on the game's native pixels, rebuilt from the detected grid (7.3). No FEATURE-GAPS exception is needed.
4. **Q4. glslang and SPIRV-Cross, or rslc?**
   - *Recommended: glslang and SPIRV-Cross for v1.* They are what GammaOS's tree and RetroArch 1.22.2 use. Revisit rslc when a RetroArch release ships it and its GLSL ES output is measured on the corpus. It would make shaderc C and drop two recipes.
5. **Q5. One Custom row.**
   - *Recommended:* Nano shows one "Custom Preset" row that stores `custom-gl`. `custom-vk` and `custom` stay accepted and run the same engine, and `custom-vk` no longer forces the Vulkan RenderEngine.
6. **Q6. Default wrap.**
   - *Recommended: border where the GPU has it,* as the slang spec and RetroArch's Vulkan driver do, which is what Android RetroArch users see today, *edge elsewhere,* with the difference listed per GPU.
7. **Q7. Shader packs. Answered by OA-75 (changed from the recommendation).**
   - The owner: "don't ship two copies of retroarch shaders, as retroarch already ships with shaders." Thimsy ships no `slang-shaders` or `glsl-shaders` pack of its own. The browser's RetroArch root (3.x's roots, P:47327-47340) and shaderc read the presets RetroArch installs on each build, from RetroArch's own shader folder (on Linux `/usr/share/retroarch/shaders`, installed by the `retroarch` package, DECISIONS.md CU-RA-PATCH-5). Only Thimsy's built-in presets (11.1) live in Thimsy's own folder.
   - The corpus test (12.2) pins the shaders of the RetroArch version the image ships, not a separate `slang-shaders` commit.
   - *To check per build (unverified):* where RetroArch's shaders are on disk (Linux package path; on Android whether the APK unpacks them on first start or only after the Online Updater), and what the browser shows when RetroArch or its shaders are missing (an empty RetroArch root with a hint, not an error).
8. **Q8. Saving parameters. Answered by OA-74.**
   - The owner's answer: values are saved per preset, with Reset to the preset's own values, and the target is saved the same way. *Changed by OA-78 for the target, confirmed by OA-79 (Q15):* the target is one property, cleared on a new preset (9.3). Folded into section 9 (9.4 to 9.6). Saving a user preset file (a `.slangp` with `#reference` and overrides) stays later; the override file is Nano's own and is never a preset.
9. **Q9. Content wildcards (`$CORE$`, `$GAME$`, `$CONTENT-DIR$`).**
   - *Recommended: not in v1.* A global shader has no single core or game while Nano's home shows. Revisit with per-app profiles (PLAN section 6).
10. **Q10. One set of property names on both builds** (`sys.thimsy.shader.bundle`, `sys.thimsy.shader.compile`).
    - *Recommended: yes.* Android needs a `property_contexts` entry for `sys.thimsy.` *(unverified whether one exists)*.
11. **Q11. A preset-level `thimsy_target` key. Answered by OA-74** for `thimsy_target`.
    - The owner's order of precedence names the key, after the menu and before the pragma (3.6). So the key exists, and it **wins** over the pragma, where the first draft made a disagreement an error (3.3). Folded into 2.1, 3.3 and 3.6.
    - **Still open: `thimsy_builtin`** (11.1), which only the shipped built-ins use. *Recommended: yes.* It lets a built-in preset bind its parameters from the existing `persist.gammaos.shader.<type>.*` keys, so Nano's rows stay as they are. shaderc accepts it only under the image's built-in directory. It is needed only at SA3.
12. **Q12. What does a surface preset do on Nano's home?** The home has no game surface.
    - *Recommended: nothing, with the status text "Applies when a game runs" (10), the same on both builds.* A composition preset shades the home's whole frame. The alternative, treating the home as its own surface, would shade Nano's menus, which a surface preset is meant to leave alone.
13. **Q13. Integer lowering for GLSL ES 1.00?** Almost every slang preset declares `uint` members, so almost none gets an ES 1.00 variant (4.7). That matters only in GLES 2 contexts: Linux games that fall back to path S2, and any Android device found running a GLES 2 RenderEngine or a Vulkan one (4.8).
    - *Recommended: not in the first build.* Add it later if the device checks find GLES 2 games on path S2 that users run with custom presets, or if SA0 finds a device that needs it. Until then the GLES 2 case is a proposed `FEATURE-GAPS.md` exception (15).
14. **Q14. Do the built-in types get the Apply To row?** OA-74 gives the row to "the shader that's turned on", and the built-ins are shaders too.
    - *Recommended: custom presets only in v1* (9.8). CRT Simple, LCD3x and LCD get the row when they become presets in SA3, because then they are bundles and the row works unchanged. Blur Fill never: it fills the bars, which the surface target has none of. The cropped types never: their target is part of their geometry. The alternative, a surface path for Android's SkSL built-ins now, is work that SA3 throws away.
    - A smaller point with it: the row's name, **Apply To**, is this design's choice; the owner named only the options.
15. **Q15. Apply To as Android built it, on both builds? Answered by OA-79: yes, as recommended.** OA-74 recorded the menu's target as "saved per preset", in the override file. Android built it as one property, `persist.gammaos.shader.custom.target`, cleared when a new preset is chosen and by Reset, with a third option, Preset's Choice, and the row in Global Shaders itself rather than in Parameters (9.2, 9.3).
    - *Recommended: adopt Android's shape on both builds* (OA-72), as this design now does. It is simpler (no target in a file, no `@target` pseudo-key), the row shows for every custom preset without waiting for shaderc, and Nano's menu code is shared, so one shape is the one both builds get.
    - What changes for the user: coming back to a preset brings back its parameter values (still saved per preset, 9.6) but not its Apply To choice; it starts at Preset's Choice. A preset that should always draw over the whole screen can carry `thimsy_target = "composition"` in a small `#reference` preset (3.3).
    - *The alternative:* keep OA-74's per-preset target on both builds, and change Android's row to save it in the override file. This needs the owner, because it reverses part of OA-74.
16. **Q16. One C11 copy of the pixel-grid detector? Answered by OA-79: yes, as recommended.** Android's `ThimsyPixelGrid` is C++17. Linux runs the detector inside the hook, which is C11 and must not bring in libstdc++ (I12).
    - *Recommended: port it once to C11 that also compiles as C++,* `nano/shade/PixelGrid.h`, as the other shared shader code is (7.3.2). Linux uses it from SL2. Android moves to it at its next AOSP window (SA1, 13), after the first Cube tests have settled the tuning; until then the C++ stays the reference and a host test requires both to give the same locks.
    - *The alternatives:* run the C++ detector out of the game's process, in a helper the hook sends its 23 KB profile to each frame (more moving parts, and no detection while the helper is down); or keep two copies, which OA-73 allows only with a stated reason.
17. **Q17. Native pixels for every surface preset, or only for presets that ask? Answered by OA-79: every surface preset, as recommended.** The owner: grid reconstruction is "only necessary for shaders that require it". Android reads that as every surface (Just Games) custom preset: Pass A and the tracker always run for one, whatever `crop.reconstruct` says (AP:223606), and a preset cannot opt out. A preset written for the picture at display size (one that draws its own pixel grid, or a bezel sized to the screen) then sees a smaller source than its author expected.
    - *Recommended: keep Android's rule on both builds,* as this design does (7.3). Surface presets are written for the game's own pixels, as in RetroArch, so native pixels are what they expect. A preset that wants the finished frame can use Whole Screen or the preset key (3.3).
    - *The alternative:* a `thimsy_native = "false"` preset key, or a `#pragma thimsy_native off`, read by shaderc into the bundle, so a surface preset can run on the emulator's own pixels at display size. It is small, but it is a second key users must learn.

---

## 18. Sources

**Decisions and plans.**
- `docs/linux/DECISIONS.md`:1440-1462 (OA-70 to OA-74), on `linux` at `68596c6`; OA-75 and OA-78 after them.
- `global_shader_extension_plan.md` sections 4, 5, 7 and 9 to 14.
- `TODO.md`:29-51.
- `multi_device_plan.md`:39-68.
- `docs/linux/overlay.md`:327-342.

**Thimsy's patch.** `patches/thimsy/0001-thimsy.patch`:
- 47327-47340: Nano's shader roots and types;
- 184313-184321: `LayerSettings`;
- 184372-184410: `GammaShaderMode`, `gammaShaderReplay`;
- 184505-184720: the dispatch and the GL chain's sync;
- 184813-185011: the Vulkan chain's sync and parameters;
- 185115-185240: `ThimsySurfaceScaler`;
- 186566-186577, 186872, 186905: snapshots, `OutputLayer`, `LayerFE`;
- 187018-187051: forced client composition;
- 187437-187576: the surface layer pick.

**The Android branch for OA-78** (`claude/global-shader-locking-fix-b24c3c`, commits `eea9ab5` and `ad08f59`; written, not built or run on a Cube). In its `patches/thimsy/0001-thimsy.patch` (`AP:`):
- 58461-58488: Nano's `shaderCustomTarget` and the Reset that clears Apply To;
- 58561-58640: `buildShaderSubmenu` with Sharpen Pixels, Apply To, Shape, Resolution Scale and Scanline Density;
- 58720-58724: `shaderSelectPreset` clearing Apply To;
- 221032-221297: `ThimsyShaderTarget.h` (`resolveTarget`, `gammaCustomTarget`, `target_now`);
- 223486-223636: the filters README, its property table, "Pixel-grid reconstruction" and "A custom preset on the game";
- 223638-225573: `ThimsyPixelGrid.cpp` and `.h`; 225574-227378: its 73 host tests;
- 227639-227672: `ThimsySurfaceScaler`'s settings (`crop.reconstruct` off by default; `auto` is on).

Also `pixel_grid_plan.md` (`PGP:`) sections 10, 11 and 15, and `tests/fixtures/pixel_grid/` with `tests/unit/test_thimsy_pixel_grid.py`.

**W26 (branch `step/w26-shaders`, `f28c533`).**
- `docs/linux/global-shaders.md`: sections 1, 3, 4, 5, 7, 10 to 15.
- `linux/src/libthimsy-shade/include/thimsy/shade_core.h`:188-276.
- `src/core/manifest.c`:288-321.
- `src/gl/runner.c`:168-263, 282-382, 680-752, 769-868.
- `linux/src/libthimsy-plane/src/shell/shade_pass.c`:65-80, 203-362, 553-726.
- `interpose.c`:193-443.
- `nano/shade/GlobalShaderModel.h`:35-121, 241-245, 277, 338-490.
- `nano/NanoMenuPS3Menu.cpp`: 1279-1281 (the `QA_SHADER_*` actions), 11577-11700 (loading, writing and resetting parameters), 11779-11869 (`buildShaderSubmenu`, `buildShaderParamsSubmenu`), 11911-11981 (the option chooser and the slider), 12092-12110 (`shaderSelectPreset`).
- `nano/NanoI18n.h` and `nano/ps3xmb/i18n/*.json` (21 English-keyed language files).
- `nano/test/host/scenarios/global_shaders.jsonl` (`expect_persist`, `expect_shader`).

**Nano on `linux`.** `nano/NanoMenuSettingsTree.cpp`:308-309 (the RenderEngine Backend row).

**GammaOS base, commit `0bc531e2d64698316f28cedc8992ffa0e44f1a76`.**
- `frameworks/native/libs/renderengine/skia/SkiaRenderEngine.cpp`, `SkiaGLRenderEngine.cpp`, `SkiaVkRenderEngine.cpp`.
- `skia/filters/GammaGLSLShaderChain.cpp`, `GammaVulkanShaderChain.cpp`, `GammaCustomShader.cpp`, `README.md`.
- `renderengine/Android.bp`.
- `services/surfaceflinger/SurfaceFlinger.cpp`, `CompositionEngine/src/planner/Planner.cpp` and `Flattener.cpp`, `common/FlagManager.cpp`, `surfaceflinger_flags.aconfig`.
- `external/glslang/Android.bp`, `external/spirv-cross/Android.bp`, `external/spirv-cross/spirv_cross_error_handling.hpp`, `external/spirv-cross/spirv_glsl.cpp`.

**RetroArch.** `https://raw.githubusercontent.com/libretro/RetroArch/v1.22.2/`:
- `gfx/drivers_shader/shader_gl3.cpp`, `slang_process.cpp`, `slang_reflection.cpp`, `glslang.cpp`, `glslang_util_cxx.cpp`, `shader_glsl.c`;
- `gfx/video_shader_parse.h`;
- `gfx/drivers/gl3.c`;
- `gfx/drivers_context/drm_ctx.c`;
- `qb/config.params.sh`, `qb/config.libs.sh`.

From `master`:
- `gfx/video_shader_parse.c`, `gfx/drivers_shader/glslang_util.c`, `slang_process.c`, `CHANGES.md`;
- `libretro-common/include/gfx/shaders/rslc.h`, `samples/gfx/rslc_corpus/census.md`.

**Slang.**
- `https://raw.githubusercontent.com/libretro/slang-shaders/master/README.md` and `stock.slang`.
- `https://docs.libretro.com/development/shader/slang-shaders/`.
- `https://docs.libretro.com/development/shader/glsl-shaders/`.

**Other hosts and specifications.**
- librashader: `https://raw.githubusercontent.com/SnowflakePowered/librashader/master/librashader-preprocess/src/pragma.rs`, `README.md`.
- SPIRV-Cross: `https://raw.githubusercontent.com/KhronosGroup/SPIRV-Cross/main/spirv_glsl.hpp`, `README.md`; the legacy-uint change at the fuchsia mirror cited in 4.7.
- Khronos: GLSL ES 1.00 and 3.00 specifications (`https://registry.khronos.org/OpenGL/specs/es/2.0/GLSL_ES_Specification_1.00.pdf`, `.../es/3.0/GLSL_ES_Specification_3.00.pdf`).

**Linux packages.**
- Buildroot 2026.08.2: `package/python-glslang/python-glslang.mk`, `package/spirv-tools/`, `package/sdl2/sdl2.mk`, `package/sdl3/sdl3.mk`; 404 for `package/glslang`, `package/spirv-cross` and `package/shaderc`.
- SDL `release-2.32.10` and `release-3.4.12`: `src/video/kmsdrm/SDL_kmsdrmvideo.c` and `SDL_kmsdrmopengles.c`.
- The fork: `linux/build.sh`:60-62, `linux/package/retroarch/retroarch.mk`.
