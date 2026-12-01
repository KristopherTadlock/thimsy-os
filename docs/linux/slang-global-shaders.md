# RetroArch slang presets as global shaders, on Android and Linux

Date: 2026-11-30. Status: **design only. Linux v1, tackled at the first Linux build (OA-74); not implemented, and no code is written for it** (OA-36: code is written now and compiled at the build window, but OA-74 asks for the design alone). Nothing here has been built or run. A claim not checked against a cited source is marked *(unverified)*.

**Citation keys.**
- `P:N` is line N of `patches/thimsy/0001-thimsy.patch` on `linux` at `e431ccd`.
- `RE:` is GammaOS's base renderengine at `https://raw.githubusercontent.com/TheGammaSqueeze/GammaOSNextDistribution-14/0bc531e2d64698316f28cedc8992ffa0e44f1a76/frameworks/native/libs/renderengine/skia/` (`filters/` for the `Gamma*` engines). `SF:` is `frameworks/native/services/surfaceflinger/` at the same commit.
- `GS:` is `docs/linux/global-shaders.md` and `SHADE:` is `linux/src/libthimsy-shade/`, both on branch `step/w26-shaders` at `f28c533`. They are not on `linux` yet; this document's references to them hold once W26 merges.
- `PLAN:` is `global_shader_extension_plan.md`. `RA:` is RetroArch at tag `v1.22.2` (`https://raw.githubusercontent.com/libretro/RetroArch/v1.22.2/`). `SLANG:` is `https://raw.githubusercontent.com/libretro/slang-shaders/master/README.md`.

---

## 0. The requirement and the rules it sits under

- **OA-74** (`DECISIONS.md`:1453-1458). The owner: "Create a design document for supporting RetroArch slang filters in Android and Linux with the Pragma directive that we discussed. Add it to the to-do list. Note that this is for the V1 Linux build. Let's go ahead and tackle it on the first build, but don't implement it." The shape agreed, as recorded there:
  - one preset format, RetroArch `.slangp`, with `.glslp` still read;
  - one shared compiler, `thimsy-shaderc`, which goes through SPIR-V internally and writes GLSL ES, so no device needs Vulkan, and caches a **bundle**;
  - thin runners: Linux's `libthimsy-shade` in the hook, and Android's GLES chain reading the same bundles, with SkSL output only where an Android device's SurfaceFlinger draws with Vulkan;
  - `#pragma thimsy_target surface|composition`, read by the compiler, recorded in the bundle and honoured on both builds.
- **OA-74, the default and the name.** A preset with **no pragma draws on the game's surface**; `#pragma thimsy_target composition` is needed to draw over the whole screen. This reverses PLAN section 4 rule 4 on both builds. The pragma is `thimsy_target`. No code reads a `gammaos_target` pragma today, so no old name is kept as an alias.
- **OA-74, the paths.** Android already has both paths: `GammaShaderMode` Off/Surface/Composition (P:184372-184402) and the per-layer `ThimsySurfaceFilter`. Today the shader type picks the path (4:3 and 8:7 Cropped draw on the surface, every other type on the composition). The pragma generalises that choice from per-type to per-preset.
- **OA-70:** every global shader and every global-shader feature is in Linux v1.
- **OA-72:** same behaviour on both builds. An exception is allowed only where a platform truly cannot do it, and it is recorded in `FEATURE-GAPS.md`.
- **OA-73:** shared code through `nano/` and `nanoplat`. Tests only where they are effective.
- **OA-69 Q12:** no compositor in the Linux frame path, and no per-frame GPU work unless a feature the user turned on needs it.

> **A note on the task text.** The workflow's task text gave the default as `composition` and the name as `gammaos_target`. Both are superseded by OA-74's later entries (`bbc53e5`, `3da4bab`). This document follows OA-74: the default is **surface** and the name is **`thimsy_target`**.

---

## 1. Goals and non-goals

### Goals

1. **Any RetroArch slang preset runs as a global shader on both builds**, with every preset feature RetroArch 1.22.2 has for GL: scale types, filters, wrap modes, mipmaps, float, sRGB and the `#pragma format` targets, aliases, `frame_count_mod`, LUTs, `OriginalHistory#`, `PassOutput#`, `PassFeedback#`, `#pragma parameter`, `#reference` and parameter overrides.
2. **One compiler and one bundle format**, in shared code. Their output is byte-identical on both builds for the same inputs and versions.
3. **Thin runners.** A runner binds what the bundle tells it to bind. It never parses a preset, never reflects a shader and never compiles from slang.
4. **The pragma chooses the target per preset.** `surface` is the default. The choice is known before composition strategy is selected (PLAN section 5).
5. **The same parameter UI in Nano on both builds,** with values saved per preset.
6. **No CPU sync, readback or Vulkan requirement** in any runner's frame path.
7. **The built-in types become presets later,** with proof that they look the same.

### Non-goals

- `.cgp` (Cg) presets. They are refused with `parse_fail`, reason "Cg presets are not supported".
- HDR and sensor semantics from RetroArch's unreleased master (`HDRMode`, `PaperWhiteNits`, `Gyroscope` and the rest; section 4.6). They are bound as 0, and a preset that reads them still runs.
- Subframes: `TotalSubFrames` and `CurrentSubFrame` are always 1.
- Running a global surface preset and a global composition preset at the same time. PLAN section 5 keeps separate slots for later.
- Per-app profiles, touch remapping through the projection, and the plan's 800x600 projection for custom presets (PLAN sections 6, 7 and 11). They stay with the cropped built-ins, and later work.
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
- **`thimsy_target`**, Thimsy's own key (section 3.3).

**Parameter values.** Every `#pragma parameter` id is looked up as a preset key, which is how current RetroArch reads them (`video_shader_load_current_parameter_values`). An old `parameters = "a;b"` list line is accepted and changes nothing.

**`#reference`.**
- References are followed to depth 16, as RetroArch's `SHADER_MAX_REFERENCE_DEPTH` allows; the depth limit also guards against cycles.
- Only the root file may define `shaders`.
- Override files apply in post-order, so the file the user picked wins.
- A relative path resolves against the directory of the file that holds the `#reference` line.

**Wildcards (`$...$`)** follow RetroArch's rule: a path is replaced only when it contains `$`, and the replaced path is used only if it exists. v1 substitutes:

| Wildcard | Value in v1 |
|---|---|
| `$PRESET-DIR$` | the preset's directory |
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

1. **Metadata, read by the compiler only.** `thimsy-shaderc` reads the pragma in the same text pass that resolves `#include` and `#pragma include_optional`. That pass runs before the source is split by `#pragma stage`, so a declaration on a shared line counts for both stages. Runners never see the pragma: they read the bundle's `target` line (5.2).
2. **Stripped, with the line kept.** The line is replaced by spaces up to its newline before the source reaches glslang or the GLSL ES emitter, so compiler line numbers stay right. RetroArch's legacy GLSL backend does the same with `#pragma parameter` (`gl_glsl_strip_parameter_pragmas`, `RA: gfx/drivers_shader/shader_glsl.c`).
3. **Stored as one value per preset:** `surface` or `composition`, with where it came from (`pragma`, `preset` or `default`).
4. **Absent everywhere means `surface`** (OA-74; this reverses the plan's rule 4).
5. **Unknown values and contradictions are load errors** (`parse_fail`) with a clear reason.
6. **One target per preset.** Every declaration in every pass, and in every file those passes include, must give the same value. A pass without one inherits it. If two passes disagree, the result is `parse_fail` with the reason `thimsy_target: <file>:<line> says composition, <file>:<line> says surface`.
7. **Conditionals are not evaluated.** Includes and pragmas inside `#if`/`#ifdef` are still processed, as RetroArch's include pass does (`https://docs.libretro.com/development/shader/slang-shaders/`). So a declaration inside a conditional still counts. Preset authors are told not to put one there.
8. **Read once per compile and cached in the bundle.** A change to any source file changes the cache key (6.6), so the target is never stale.
9. **The same rules apply to `.glslp`.** The pragma is read from each `.glsl` file the same way.

### 3.3 The preset key

`thimsy_target = "surface"` or `thimsy_target = "composition"` may appear in a `.slangp` or `.glslp` file, with the quotes optional as in RetroArch's config syntax.

- **In a `#reference` chain,** the outermost file's value is the preset's value, as with a parameter override.
- **If the preset key and the source both declare a target,** they must agree. Otherwise the result is `parse_fail`. A shader that says it needs the whole screen cannot be overridden into a surface shader by a preset.
- **Why the key exists.** It lets a user run a pragma-less upstream preset over the whole screen without editing its sources. The user writes a small preset with `#reference "crt-geom.slangp"` and `thimsy_target = "composition"`. This is the main way to get composition for presets from `libretro/slang-shaders`, since none of them carry the pragma.

### 3.4 What the two values mean

| | `surface` (the default) | `composition` |
|---|---|---|
| **Input (`Original`)** | the game's submitted image at the size it submitted (on Linux, the plane's source rectangle; 7.2) | the image the user sees of the game: on Android the composed display, on Linux the game's whole frame as the display shows it |
| **Output (`viewport`, `FinalViewportSize`)** | the rectangle where that image appears on the screen | the whole output (Android: the display's output surface; Linux: the game's frame on its plane) |
| **Nano's Quick Menu and button map** | not shaded, on both builds | Android: shaded today (question Q2); Linux: not shaded, because the menu is on its own plane |
| **Other Android layers (status bar, toasts, other apps)** | not shaded | shaded |
| **Android composition cost** | forces client composition for the game's layer only (P:186872) | forces client composition of the whole display (`gammaCompositionShaderOn`, P:187018-187051) |

### 3.5 Compatibility with other hosts

- **RetroArch.** A `.slang` file carrying the pragma still runs in stock RetroArch. Its `glslang_build_stage_source` drops only `#pragma stage`, `name` and `format`, and passes any other pragma to glslang (`https://raw.githubusercontent.com/libretro/RetroArch/master/gfx/drivers_shader/glslang_util.c`).
- **GLSL.** The GLSL ES 3.00 specification (section 3.4) says an unrecognised pragma is ignored, and only the `STDGL` prefix is reserved.
- **librashader** skips any pragma it does not know (`https://raw.githubusercontent.com/SnowflakePowered/librashader/master/librashader-preprocess/src/pragma.rs`).
- **The preset key.** RetroArch ignores preset keys it does not know *(unverified: whether it logs a warning)*.
- **Not checked:** whether glslang warns about the pragma *(unverified)*. Thimsy strips it before glslang sees it, so it does not matter here.
- **Name clashes.** No other host was found using a `thimsy_target` pragma.

---

## 4. The compiler: `thimsy-shaderc`

### 4.1 What it is and where its source lives

- **What it is:** a command-line program, C++17, licensed MIT, that turns one preset into one bundle. glslang and SPIRV-Cross are in C++, so this is the I12 split `GS:463` already records.
- **Where its source lives:** `nano/shaderc/`, shared between the builds (OA-73). It is built as:
  - **Linux:** a Buildroot package in the BR2_EXTERNAL tree, installed as `/usr/bin/thimsy-shaderc`.
  - **Android:** an AOSP `cc_binary` named `thimsy-shaderc`, installed as `/system/bin/thimsy-shaderc`. It links GammaOS's `libglslang_ra` and `libspirv_cross_ra`. Both are `vendor_available` static libraries in the GammaOS tree "from RetroArch deps" (`GH external/glslang/Android.bp:1-111`, `external/spirv-cross/Android.bp:1-53`), and `librenderengine` already links them (`GH frameworks/native/libs/renderengine/Android.bp:46-54, 117-120`). How an AOSP module reaches the shared `nano/` sources is the same question Nano's own AOSP build already answers *(unverified for a `cc_binary` outside Nano's module; a build-window check)*.
- **Why not inside SurfaceFlinger** (the opposite of today's Vulkan chain, which compiles there on the composition frame, `RE:filters/GammaVulkanShaderChain.cpp:1474-1501`):
  - `librenderengine` builds SPIRV-Cross with `SPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS`, so any SPIRV-Cross error on a bad preset calls `abort()` and kills SurfaceFlinger (`GH external/spirv-cross/spirv_cross_error_handling.hpp:42-60`; `renderengine/Android.bp:137`).
  - A compile also stalls composition.
  - In a separate process, a crash or a hang only fails that bundle.
- **The same versions on both builds.** The Linux recipes pin glslang and SPIRV-Cross to the commits GammaOS's `external/` carries, so both builds emit the same GLSL *(unverified: those commits are not recorded in GammaOS's Android.bp; read at the build window)*.
- **Buildroot needs two new recipes.** Buildroot 2026.08.2 (the fork's pin, `linux/build.sh:60-62`) has no target `glslang`, `spirv-cross` or `shaderc` package; neither does master. It has `spirv-tools` and a host-only `python-glslang` (`https://raw.githubusercontent.com/buildroot/buildroot/2026.08.2/package/python-glslang/python-glslang.mk`). So two recipes are needed:
  - `glslang`: target CMake, built like `python-glslang` but with the optimizer off (`ENABLE_OPT=OFF`), so `spirv-tools` is not needed *(unverified option name for the pinned glslang)*;
  - `spirv-cross`: static, without its command-line tool.

  These correct `GS:388`'s guess that Buildroot has glslang.
- **The rejected alternative, rslc.** RetroArch master has `rslc`, a C89 slang compiler with an MIT-style licence that emits GLSL ES directly. Its corpus census compiles 1631 of 1653 presets to SPIR-V (`https://raw.githubusercontent.com/libretro/RetroArch/master/samples/gfx/rslc_corpus/census.md`). It is in no RetroArch release (v1.22.2 lacks it), and its GLSL ES coverage is not reported. Question Q4 asks whether to revisit it.

### 4.2 Invocation and inputs

```
thimsy-shaderc --preset <path> --cache <dir> --meta <GammaShader>/.shader_param_meta
               [--sksl] [--panel <w>x<h>] [--max-mem <MB>] [--status <file>]
```

- **The preset:** the path in `persist.gammaos.shader.custom.preset`, unchanged on both builds. Android maps `/sdcard/` and `/storage/emulated/0/` to `/data/media/0/` (`RE:filters/GammaGLSLShaderChain.cpp:89-100`). Linux resolves Android paths through the path links (`GS:239`).
- **`--sksl`:** also emit SkSL (4.8). Only Android passes it, and only when that device needs it.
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
| `#pragma name <id>`, `#pragma alias <id>` (synonym) | `.slang`, at most one per file | The pass alias. A preset's `aliasN` wins *(unverified: RetroArch's precedence)* |
| `#pragma format <VK format>` | `.slang`, at most one per file | The pass's target format (4.5.3). Absent means `R8G8B8A8_UNORM` |
| `#pragma parameter ID "desc" initial min max [step]` | both formats | One parameter. A duplicate is allowed only if it is identical; the first pass that declares a parameter owns it; the limit is 1024, as in RetroArch since 1.9.7 (`RA: CHANGES.md`). Written to `.shader_param_meta` (9.1) |
| `#pragma include_optional "file"` | `.slang` | An `#include` that may be missing (RetroArch 1.20.0) |
| `#pragma thimsy_target surface\|composition` | both formats | Section 3. Stripped |
| Any other pragma | both formats | Passed to the compiler unchanged, as RetroArch does |

`stage`, `name`, `format` and `parameter` lines are removed from each stage's text, as RetroArch removes them.

### 4.5 Slang to GLSL ES

#### 4.5.1 Per pass

1. **glslang compiles each stage to SPIR-V,** with Vulkan rules and `EShMsgSpvRules | EShMsgVulkanRules`, as RetroArch's slang path does *(unverified: the exact message flags in `RA: gfx/drivers_shader/glslang_util.cpp`)*. After `#version`, shaderc defines `_HAS_ORIGINALASPECT_UNIFORMS` and `_HAS_FRAMETIME_UNIFORMS`, as RetroArch 1.22.2 does. It also enables `GL_GOOGLE_cpp_style_line_directive`.
2. **SPIRV-Cross reflects the SPIR-V, and every resource is checked against slang's rules** (`SLANG:`):
   - at most one UBO and one push-constant block, the push block at most 128 bytes;
   - all resources in set 0;
   - `sampler2D` in the fragment stage only;
   - no SSBOs, images or atomics.

   Every UBO or push member and every sampler must map to a known semantic (4.5.2) or to a parameter. Otherwise the result is `compile_fail`, reason `<pass>: unknown uniform <name>`, as RetroArch rejects it. Member types must match their semantic: `MVP` a `mat4`, the counters `uint`, `FrameDirection` an `int`, sizes `vec4`, and no arrays (`validate_shape_for_semantic`, `RA: gfx/drivers_shader/slang_process.cpp`).
3. **SPIRV-Cross emits GLSL ES** (`CompilerGLSL`), with the settings RetroArch's GL core driver uses on GLES 3 (`RA: gfx/drivers_shader/shader_gl3.cpp`:142-246, 317-334):
   - `es = true` and `version` 300 (or 310, or 100; 4.7);
   - default float and int precision `highp` in both stages;
   - `enable_420pack_extension = false`, so binding layouts are stripped.

   On top of RetroArch's settings, shaderc sets `emit_uniform_buffer_as_plain_uniforms = true` and leaves `emit_push_constant_as_uniform_buffer = false`. Every member then becomes a plain uniform the runner sets with `glUniform*`. This matches what `libthimsy-shade` does today (`SHADE:src/gl/runner.c`:282-382, 685-706) and avoids UBO buffers.
4. **Stable names.** SPIRV-Cross is told the names to emit *(unverified: these renames reproduce what RetroArch does, not checked line for line against SPIRV-Cross's output)*:
   - The push block's instance is renamed `TP` and the UBO's `TU`. The plain uniforms are then `TP.<member>` and `TU.<member>` as the driver reports them, and the bind table (5.3) names them exactly, so runners never guess.
   - Vertex inputs are renamed by location: `Position` at 0 and `TexCoord` at 1, the names the runner binds.
   - Varyings are renamed `TV<location>` in both stages. GLSL ES 3.00 links varyings by name, and the two stages are compiled separately; RetroArch renames them to `RARCH_VARYING_<location>` for the same reason.
5. **The two stages are merged into one file per variant,** `pass<i>.es300.glsl`:
   - each stage's `#version` line is removed;
   - the vertex text is wrapped in `#if defined(VERTEX)` and the fragment text in `#elif defined(FRAGMENT)`.

   That is the runner's existing source contract: it prepends `#version`, the stage define and precision (`SHADE:src/gl/runner.c`:168-190, 204-263). The runner's compatibility macros (`TS_ATTR` and the rest) are not used by SPIRV-Cross output, and they do no harm.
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
| `OriginalFPS` | float | `original-fps` | The game's measured present rate, a 1 s average, with 60 until measured *(unverified that games' rates measure stably)* |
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
- **`mipmap_inputN`:** the runner calls `glGenerateMipmap` on the pass's input and samples it with the mipmap minification filter.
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

  A float or sRGB target the driver cannot render falls back to RGBA8 with a status note, as `GS:366` plans. An integer target it cannot render is `compile_fail`.

#### 4.5.4 LUTs

- shaderc decodes each LUT (PNG, plus the other formats RetroArch's image loader reads that `stb_image` also reads) to raw RGBA8 in the bundle, so neither runner needs an image decoder (`GS:196`).
- `stb_image.h` (MIT or public domain) is vendored once in `nano/third_party/`, so decoding is identical on both builds *(an assumption: the corpus's LUTs are PNG)*.
- The image is stored top row first. The runner uploads it so that `texture(lut, uv)` matches RetroArch *(unverified: the row order RetroArch's glcore uploads; checked by the LUT preset in the pixel tests)*.
- `_linear`, `_mipmap` and `_wrap_mode` are recorded per LUT.

### 4.6 What a preset can use that a runner may not have

| Feature | Handling |
|---|---|
| A uniform name that maps to no semantic | `compile_fail`, as RetroArch |
| HDR and sensor semantics from master | bound to 0 (`zero`) |
| More than 64 passes | `parse_fail` *(unverified: RetroArch's `GFX_MAX_SHADERS`; today's Vulkan chain allows 64, `RE:filters/GammaVulkanShaderChain.cpp:121-250`)* |
| More than 64 LUTs | `parse_fail` *(unverified: `GFX_MAX_TEXTURES`)* |
| `OriginalHistory` deeper than 32 | `parse_fail`. No preset in the corpus is known to go deeper *(unverified)* |
| A chain bigger than the device's memory budget | the runner refuses it with `passes:<n>` (7.6) |

These limits replace the format-1 limits (32 passes, 128 parameters, 16 LUTs, history 16; `SHADE:include/thimsy/shade_core.h`:215-218).

### 4.7 GLSL ES 1.00 or 3.00, and per-GPU selection

- **3.00 always.** shaderc emits ES 3.00 for every `.slang` pass. If SPIRV-Cross needs 3.10 (an ES 3.1 built-in), it emits 3.10 instead and the pass is marked `es310`.
- **1.00 when it can.** shaderc then tries ES 1.00 for the same pass. SPIRV-Cross refuses unsigned integers on legacy targets (`https://fuchsia.googlesource.com/third_party/spirv-cross/+/3a8335eee078e3a5c06db8603c89f4f121ec5cfa%5E1..3a8335eee078e3a5c06db8603c89f4f121ec5cfa/`). slang requires `uint` for `FrameCount`, `Rotation`, `FrameTimeDelta` and the subframe counters. ES 1.00 also lacks `textureSize`, `texelFetch`, bit operations and integer targets. So the 1.00 variant is emitted only when SPIRV-Cross accepts the pass. No integer-lowering pass is written in v1.
- **The bundle's `needs` line** is the lowest version every pass has a variant for: `es100` only when every pass has a 1.00 variant.
- **Per GPU, at load.** Each runner picks the highest variant its context supports: 3.10 if the context is ES 3.1 or later, else 3.00, else 1.00. If none fits, the status is `unsupported`, reason `needs GLES 3.0`. Who can run what:

| Context | GPUs | Bundles it runs |
|---|---|---|
| ES 3 | every Thimsy device known today: Mali-G57 (RG Cube), Mali-G52 (RK3566, S922X), Mali-G31 (RK3326, H700) on Panfrost, Adreno on Freedreno, the Android devices' Mali and Adreno GPUs (`multi_device_plan.md`:39-68). Panfrost's GLES 3.1 on Bifrost is *(unverified for the shipped Mesa)* | every bundle |
| ES 2 | Linux path S2 inside a GLES 2 game (`GS:107-115`); an Android device whose RenderEngine falls back to an ES2 context (`RE:SkiaGLRenderEngine.cpp`:217-253). No such device is known *(unverified)* | bundles marked `es100` only |

- **`.glslp` sources** get the version they ask for: `#version 100`, or `300 es` for 130 to 329, as RetroArch's legacy GLES path maps them (`RA: gfx/drivers_shader/shader_glsl.c`).

### 4.8 SkSL output, and when it is needed

- **When it is needed.** Android's GLES chain works only when Skia's RenderEngine runs on GL. On Vulkan it cannot get a GL texture and falls back to a plain blit (`RE:filters/GammaGLSLShaderChain.cpp`:1653-1657). A device needs SkSL only if its RenderEngine draws with Vulkan for a reason other than `custom-vk`. SurfaceFlinger chooses the backend once, at start (`SF:SurfaceFlinger.cpp`:930-1005), from:
  - `debug.renderengine.backend`;
  - then `persist.gammaos.renderengine.backend`;
  - then `custom-vk` (which forces Vulkan);
  - then the read-only `vulkan_renderengine` flag.
- **No Thimsy device is known to need it.** Thimsy's patch sets none of these per device (a grep of P finds no `renderengine.backend`). Section 8.4 stops `custom-vk` from forcing Vulkan, so the expected answer is: none.
- **The per-device check (phase SA0, section 13)** reads two properties SurfaceFlinger already publishes: `sys.gammaos.renderengine.active` (`vk` or `gl`) and `sys.gammaos.renderengine.vk_ok` (P:184626-184643).
- **What shaderc emits with `--sksl`** (Nano passes it only when `active` is `vk`):
  - Per pass, the ES 1.00 variant rewritten into an SkSL runtime-effect shader: `half4 main(float2 coord)`, `texture2D(s, uv)` becomes `s.eval(uv * <s>Size.xy)`, the varyings are computed from `coord`, and the uniforms are declared as `uniform`.
  - SkSL runtime effects follow GLSL ES 1.00's rules (constant loop bounds, no `uint`) *(unverified for the Skia in this AOSP tree)*. So only passes that have an ES 1.00 variant get SkSL, and the bundle's `sksl` lines list them.
  - A chain with any pass lacking SkSL is `unsupported` on such a device.
- **SkSL is not built until a device needs it.** If the check finds none, `--sksl` and the SkSL runner are not built, and `GammaCustomShader` (the text-rewriting SkSL engine) is retired with the other old engines (8.6).

### 4.9 Writing the bundle, and the cache

**Writing.**
- shaderc writes the bundle into `<cache>/<key>.tmp-<pid>/`, then renames it to `<cache>/<key>/`. The rename makes the bundle appear atomically; a runner never sees a partial bundle.
- shaderc writes `.shader_param_meta` **first**, before compiling anything, as `GS:236` plans. So the parameter list shows even while a long compile runs.

**The key.** The cache directory name is `sha256(shaderc version, bundle format number, flags, the canonical path and contents of every file read)`, in hex.

**Reuse without hashing.** Hashing every file on each check is slow on SD cards. So a bundle also carries `deps`, one line per file read: path, size, and mtime in nanoseconds. The launcher (6.6) reuses a bundle when every `deps` line still matches. On any change it reruns shaderc, which hashes the contents. The bundle's directory name is the content key, so two presets with the same content share one bundle.

**What is not in the key.** Parameter values (they apply live as uniforms), the panel and the GPU (the bundle carries every variant).

**Where the cache lives.**
- Linux: `/storage/.cache/thimsy/shaders/` (`GS:237`'s path; *unverified as final*).
- Android: `/data/media/0/GammaShader/.cache/`. SurfaceFlinger already reads and writes `GammaShader` (it writes `.shader_param_meta` there, `RE:filters/GammaGLSLShaderChain.cpp`:1579-1605). *(Unverified: the exact SELinux rules for SurfaceFlinger reading a subfolder Nano created; a build-window check, with `/data/misc/thimsy/shaders` as the fallback.)*

**Eviction.** The eight most recently used bundles are kept (`GS:237`'s guess). Use is stamped in an `atime` file, because SD cards are mounted `noatime` *(unverified)*. Built-in bundles live in the image and are never evicted.

### 4.10 Where it runs, sandboxing and memory

| | Linux | Android |
|---|---|---|
| **Launched by** | `thimsy-session`, when a custom type is on and no fresh bundle exists (`GS:238`) | Nano (which runs as root, `SF:SurfaceFlinger.cpp`:9059-9063), at the same moments: preset picked, custom type enabled, boot with one already set, and a `deps` mismatch found on enable |
| **Runs as** | user `nano` | Nano forks and execs it, then drops to `media_rw` (uid 1023) with no capabilities *(unverified: that Nano's SELinux domain allows the exec and the uid change; a dedicated init service with its own domain is the fallback)* |
| **Memory** | its own cgroup with `memory.max` at 256 MB on devices with more than 1.5 GiB of RAM and 128 MB at or below *(guesses; measured in check SL-8)* | `RLIMIT_AS` at the same figures |
| **Time** | 60 s of wall time, then killed | the same |
| **Priority** | `nice 10`; `SCHED_IDLE` while a game runs | `nice 10` |
| **Output limit** | 64 MB per bundle (LUTs dominate) | the same |
| **Files** | reads only the allowed roots (4.3); writes only the cache directory and the meta file | the same |

The game, the runner and SurfaceFlinger never wait for shaderc. The runner keeps the previous chain, or none, until the bundle is published (`GS:428`, divergence 5).

### 4.11 Error reporting

shaderc writes a status file (`--status`). Its first line is one of `ok`, `parse_fail` or `compile_fail`. Up to 4 KB of `<file>:<line>: <message>` lines follow, with paths relative to the preset's directory. On Android a SPIRV-Cross abort prints its message before `abort()`, so the launcher captures stderr too. A process killed by its limits becomes `compile_fail` with the reason `out of memory` or `timed out`.

The launcher then publishes:

| Property (both builds; question Q10) | Value |
|---|---|
| `sys.thimsy.shader.bundle` | the bundle's path, or empty on failure. Already planned for Linux (`GS:238`); new on Android, where SurfaceFlinger reads it (8.2) |
| `sys.thimsy.shader.compile` | `compiling`, `ok`, `parse_fail` or `compile_fail` |
| `GammaShader/.shader_error` | the status file's message lines, which Nano shows (10) |

The runners keep publishing their own result (`ok`, `passes:<n>[/<max>]`, `compile_fail` for a driver link error, `unsupported`): `sys.gammaos.shader.status` on Android (`RE:filters/GammaGLSLShaderChain.cpp`:50-56), and the hook's status on Linux (`GS:357-375`).

---

## 5. The bundle format (format 2)

### 5.1 Layout

```
<key>/
  manifest              the items below, one per line
  deps                  path size mtime_ns, one line per file read
  pass0.es300.glsl      one file per pass and variant, both stages behind VERTEX / FRAGMENT
  pass0.es100.glsl      only when that variant compiled
  pass0.sksl            only with --sksl
  lut-<name>.rgba       raw RGBA8, top row first
  param_meta            a copy of the .shader_param_meta written for this preset
```

### 5.2 Manifest items

Format 2 extends the format-1 manifest that `libthimsy-shade` already parses (`SHADE:include/thimsy/shade_core.h`:188-212).

| Item | Meaning |
|---|---|
| `thimsy-bundle 2` | **The first line.** A manifest without it is format 1, which is today's built-in bundles. A runner that does not know the number refuses the bundle with `unsupported`, reason `bundle format <n>`, not `parse_fail` |
| `target surface\|composition` | Required in format 2 (section 3) |
| `target-from pragma\|preset\|default` | For Nano's info row and for diagnostics |
| `needs es100\|es300\|es310` | As in format 1 (4.7) |
| `geometry quad01` | The slang vertex contract (5.4). Format-1 bundles keep the runner's big triangle |
| `pass <i> <stem> scale=<x>,<y> filter=linear\|nearest\|unspec wrap=border\|edge\|repeat\|mirror mipmap=0\|1 format=<fmt> [alias=<name>] [mod=<n>] [final-logical] variants=<es100,es300,es310,sksl>` | Format 1's pass line with: `filter=unspec`; `wrap=edge` (format 1's `clamp`, which is still read); the `original` scale type; the formats in 4.5.3 (`rgba8`, `srgb8`, `rgba16f`, `rgba32f`, `rgb10a2`, `r8`, `rg8`, `r16f`, `rg16f`, `r32f`, `rg32f` and the integer formats); and `variants` |
| `bind <pass> <glsl-name> <kind>[:<index or name>] [vec2]` | The bind table (5.3) |
| `param <id> file:<id> <default> <min> <max> <step>` | Format 1's line. `<default>` is the preset's override if it has one, else the pragma's initial value. The description goes in `param_meta` |
| `builtin <type>` | As in format 1: parameters bound from the shared model by type. Built-in presets use it (11) |
| `lut <name> <file> <w> <h> <filter> <wrap> <mipmap>` | As in format 1 |
| `history <depth>` | The highest `OriginalHistory#` read |
| `feedback <pass>` | One line per pass whose feedback is read |
| `fragcoord-last` | As in format 1 |
| `source <path>` | The preset, for status texts |
| `compiler <shaderc version> glslang=<ver> spirv-cross=<ver>` | Diagnostics |

Within a format the parser stays strict: an unknown item is refused (`SHADE:src/core/manifest.c`:288-321), so a mistake in shaderc shows up at once rather than being ignored. A new item means a new format number. shaderc and both runners ship in the same image, and the cache key includes the format number, so a newer shaderc never leaves an old runner a bundle it cannot read.

### 5.3 The bind table

Format 1 binds by plain uniform names that the runner knows (`SHADE:src/gl/runner.c`:282-382). Format 2 lists every active uniform and sampler of every pass, with the name the driver will report and what to put in it. For example:

```
bind 0 TP.SourceSize source-size
bind 0 TU.MVP mvp
bind 0 Source source
bind 2 TP.PassOutputSize1 pass-output-size:1
bind 2 crt_glow pass-output:1
bind 3 TP.BLOOM_STRENGTH param:BLOOM_STRENGTH
bind 3 shadowMask lut:shadowMask
```

- **Why.** Only shaderc has the reflection, so semantics are resolved once, in shared code. The two runners (C11 in the hook, C++ in SurfaceFlinger) then need no slang knowledge and cannot disagree about a name. This is the "thin runner" OA-74 asks for.
- **A name the driver does not report** (optimised out) is skipped silently.
- **A name the driver reports that is not in the table** is a driver or shaderc mismatch. It gets `compile_fail`, reason `unbound uniform <name>`.

### 5.4 The vertex contract (`geometry quad01`)

- slang vertex shaders compute `gl_Position = MVP * Position`, with `Position` in 0..1 and `TexCoord` in 0..1 *(unverified: the exact quad and matrix RetroArch's glcore passes use; read from `RA: gfx/drivers/gl3.c` at the build window)*.
- Some presets also read `Position` directly. The format-1 runner draws one clip-space triangle with an identity `MVP` (`SHADE:src/gl/runner.c`:688-691, 727). That is fine for the built-ins but wrong for such presets.
- So a format-2 bundle declares `geometry quad01`. The runner then draws a 4-vertex strip with `Position = (x, y, 0, 1)` and `TexCoord = (x, y)` for x, y in {0, 1}, and binds `MVP` to the orthographic matrix that maps 0..1 to -1..1.
- The texture origin follows RetroArch's GL convention *(unverified: the y-flip of intermediate targets; settled by the pixel tests, 12.4)*.

### 5.5 One shared parser (OA-73)

- **Where it goes.** The format-1 parser lives only in `linux/src/libthimsy-shade/src/core/manifest.c`. It moves to `nano/shade/ShadeBundle.h`: header-only C11 that also compiles as C++, licensed Apache-2.0 OR MIT, like `nano/shade/GlobalShaderModel.h` (`GS:193`). It is extended to format 2.
- **Who includes it:**
  - `libthimsy-shade` (the Linux hook and Nano's home);
  - Android's `librenderengine` (the GLES bundle runner and the target read in 8.2);
  - Nano on both builds (the info row);
  - shaderc's writer, which uses its item tables so writer and parser cannot drift.
- **Not checked:** how `frameworks/native` includes a file from `nano/` *(unverified; the same mechanism as Thimsy's other patch-carried files, settled at the build window)*.

---

## 6. Parameters, keys and properties shared with Nano

### 6.1 Keys (unchanged)

These are the same keys on both builds, as `GS:241-283` lists:
- `persist.gammaos.shader.enable`, `.type` and `.custom.preset`;
- `.custom.res_scale` and `.custom.scanline_density`, applied as the GL chain does (`GS:233-234`). The runner does the downscale and the effect height, not the bundle.

### 6.2 The type values

| Stored value | Today (Android) | With bundles (both builds) |
|---|---|---|
| `custom-gl` | GLES `.glslp` chain | the bundle runner |
| `custom-vk` | Vulkan `.slangp` chain; forces the Vulkan RenderEngine (`SF:SurfaceFlinger.cpp`:930-980) | the bundle runner. **It no longer forces Vulkan,** so no SurfaceFlinger restart is needed |
| `custom` | SkSL engine (offered by ShaderControl, not by Nano; P:47327-47340) | the bundle runner |

All three are one engine. Nano shows one row (question Q5).

### 6.3 New properties

Section 4.11 lists them: `sys.thimsy.shader.bundle`, `sys.thimsy.shader.compile` and `GammaShader/.shader_error`.

---

## 7. The Linux runner

### 7.1 Where it runs

`libthimsy-shade` in the overlay hook `libthimsy-plane`, path S1 (`GS:80-95`):
1. The hook imports the game's framebuffer as an EGLImage.
2. It runs the chain in its own GLES context.
3. The result goes into one of three scanout buffers.
4. The hook substitutes that buffer's fb id in the game's flip (`SHADE:` and `libthimsy-plane/src/shell/shade_pass.c`:203-362, 553-726).

Nano's home uses the same runner (`GS:129-131`). Format 2 adds to the runner:
- the bind table;
- `geometry quad01`;
- the `original` scale type;
- the extra formats;
- border wrap;
- the new limits.

History and feedback are already in the format-1 runner's design (`GS:194-198`).

### 7.2 Composition and surface on Linux

**What the hook sees today.**
- The hook tracks only `FB_ID` and `rotation` in atomic requests (`libthimsy-plane/src/shell/interpose.c`:276-307, 346-443).
- It shades the whole submitted buffer at buffer size and puts the result back in the same plane. If the game asked the plane to scale, the plane then scales the shaded image.
- So the hook already gives **surface** semantics. It cannot give composition for a plane-scaled game, and it ignores a source rectangle smaller than the buffer.

**How games present** (from their source at Thimsy's pinned versions):

| Game presents | Examples | `surface` | `composition` |
|---|---|---|---|
| A mode-sized buffer, no plane scaling, picture and bars drawn by the game | RetroArch 1.22.2 `drm_ctx` (mode-sized GBM surface, `drmModeSetCrtc` and `drmModePageFlip`, no plane API; `RA: gfx/drivers_context/drm_ctx.c`:527-545, 829-913); SDL2 2.32.10 KMSDRM (`SDL_kmsdrmvideo.c`:1150-1169) | `Original` = the whole frame, viewport = the whole frame | **the same image.** This is Android's RetroArch window case (`GS:158-172`) |
| A mode-sized buffer of which only the top-left `SRC` rectangle is used, scaled by the plane to `CRTC` | SDL3 3.4.12 atomic with a window smaller than the mode (`SDL_kmsdrmvideo.c`:1736-1752) | `Original` = the `SRC` rectangle at its size; viewport = the `CRTC` rectangle's size; the hook writes a `CRTC`-sized scanout buffer and commits `SRC` = that whole buffer, so the shader does the scaling | the same as surface, because the game's plane is the whole picture the user sees of the game; bars outside `CRTC` are black on the CRTC |
| A buffer smaller than the mode, plane-scaled | Thimsy's own SDL3 or RetroArch with native-size rendering (7.3), any game using `drmModeSetPlane` | as above | as above |

- **The hook change this needs.** It tracks `SRC_X/Y/W/H` and `CRTC_X/Y/W/H` on the primary plane in atomic commits (and `drmModeSetPlane`, which is not interposed today). It allocates its scanout buffer at the `CRTC` size, not the buffer size, and rewrites `SRC` to cover it.
- **Families whose primary plane cannot scale.** S922X's OSD1 must fill the CRTC and cannot downscale (`overlay.md`:327-342). There a game cannot present a smaller rectangle at all, so nothing changes.
- **On Linux the two targets differ only in what sits around the game.** On Android that is the menu, other layers and the status bar. On Linux the menu is on its own plane either way, and no other layers exist. So **on Linux the two targets give the same image for every game**, and the pragma's visible effect is on Android. The bundle still records the target, and the Linux runner reads it:
  - for the status row;
  - so that a future native-size path (7.3) or a second slot (PLAN section 5) behaves as specified;
  - so that a composition preset over Nano's home shades Nano's whole frame, while a surface preset there does nothing *(a decision, question Q3: the home has no game surface)*.

### 7.3 Native-size rendering (optional, not in the first build)

- **Why it would matter.** On Android a standalone emulator's surface may be smaller than the screen *(unverified per emulator)*, so a surface preset sees the game's native picture. On Linux, RetroArch and SDL2 games always present at the mode size, so a surface preset sees an already-scaled picture.
- **How it would work.** Thimsy's SDL3 and a patched RetroArch `drm_ctx` would allocate the GBM surface at the render size and present it with an atomic commit: `SRC` = the render size, `CRTC` = the aspect-fit rectangle. A surface preset would then get the game's native picture, as on Android.
- **Costs and limits:**
  - RetroArch's own menu and OSD would render at that size;
  - it needs plane scaling (not S922X);
  - it changes two packages Thimsy otherwise carries unpatched.
- Question Q3 recommends leaving it out of the first build and offering it later as a per-app option.

### 7.4 Rotation

Unchanged from `GS:145-155`:
- The chain runs in the picture's logical orientation, with `Rotation` 0.
- On a portrait panel, the runner adds one derotation pass for `Original` and history when a chain samples them by `TexCoord`.
- The last pass draws rotated into the scanout buffer, unless it is `fragcoord-last`, which renders logical and is then copied.
- The surface target's `SRC` and `CRTC` rectangles are converted to logical space before sizing.

### 7.5 Frames and timing

- The chain runs once per game present. `FrameCount`, history and feedback advance per present, as on Android, where a game alone recomposes at its own rate (`GS:426`, divergence 3).
- `OriginalFPS` and `FrameTimeDelta` come from the hook's clock at each present.

### 7.6 Budget

The format-1 budget stays (`SHADE:` and `libthimsy-plane/src/shell/shade_pass.c`:65-80): a custom chain's targets may total 32 MB of RGBA8 on devices with at most 1.5 GiB of RAM, and 128 MB above that *(guesses until SH-10)*.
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
- **for a custom type:** the bundle's `target`. If no bundle is published yet, the mode is **Off**, never a guess, so a surface preset is never drawn over the composition (PLAN section 5);
- **Composition** for the other built-ins, until they are presets (11).

**Where SurfaceFlinger gets the target.** It reads `sys.thimsy.shader.bundle` on a property change. Today it already re-reads its shader properties every frame (`gammaShaderMode` calls `GetProperty`), so a cached generation check is cheaper. It parses only the manifest's first three lines through `ShadeBundle.h` and caches the target with the bundle path. A target change, like a type change, requests a new composition and invalidates the cached composition requests (PLAN sections 5 and 11). `LayerSettings` equality (P:184313-184321) gains the bundle generation and the parameter generation.

### 8.3 Composition target: the GLES chain reads bundles

`GammaGLSLShaderChain` becomes `ThimsyBundleChain` (GL). These change:
- **Loading:** it reads the bundle through `ShadeBundle.h`, not the `.glslp`. It drops its own preset parser and its `#pragma parameter` `sscanf` (`RE:filters/GammaGLSLShaderChain.cpp`:149-302, 583-624).
- **Binding:** by the bind table, with vec4 sizes and slang names, in place of the legacy `Texture`, `PassNTexture` and vec2 sizes (`RE:filters/GammaGLSLShaderChain.cpp`:1145-1331).
- **New:** history (a ring of copies of `Original`, filled at the end of each frame) and feedback (each pass keeps two targets and swaps them each frame), as RetroArch's GL core does (`RA: gfx/drivers_shader/shader_gl3.cpp`). Neither advances on the mirror replay.
- **New:** sRGB and the other target formats, per-pass and per-LUT wrap (it always clamps to edge today), `mipmap_input`, `geometry quad01`, the `original` scale type.
- **The pass limit** of 8 goes, replaced by the memory budget (7.6), with the same figures, from `/proc/meminfo`.
- **Kept:** the import path, the OES copy, orientation, `res_scale` and `scanline_density`, alpha forced to 1, `BorrowTextureFrom`, the skip below 480x320, and the wait for `sys.boot_completed`.
- **Program linking** happens when a new bundle is adopted. The old chain keeps drawing until every pass of the new one is linked, linking at most one pass per frame, so no composition frame stalls on a whole chain *(unverified: driver link times on Mali-G57)*. A shared EGL context on a loader thread would remove even that, but RenderEngine's threading makes it a later option.
- **`sys.gammaos.shader.status`** keeps its values (section 10).

### 8.4 Removing CPU syncs and readbacks

Most are gone already; the rest go with the engines that hold them:

| Where | Today | With bundles |
|---|---|---|
| GLES chain | `flushAndSubmit(GrSyncCpu::kYes)` removed by Thimsy; only `FlushAndSubmit(srcSurface)` is left (P:184712-184720) | kept as is, with no CPU wait |
| Vulkan chain | it waits for the previous frame's fence (pipelined by Thimsy, P:184813-184911); compile, pipeline creation and LUT upload with `vkQueueWaitIdle` run synchronously inside `apply()` (`RE:filters/GammaVulkanShaderChain.cpp`:1454-1666) | the engine is retired (8.6): `custom-vk` runs on the GLES bundle runner, and the RenderEngine stays on GL |
| SkSL engine | recompiles when a parameter changes (parameters are inlined as constants) | retired; SkSL bundles (4.8) take parameters as uniforms |
| Readbacks | none in the GL chain | none. A debug dump for device checks (12.5) reads back only while `debug.thimsy.shader.dump` is set |

### 8.5 Surface target: built from the 4:3 crop path

1. **Marking.** `thimsySurfaceFilterTarget` is gated on `gammaShaderMode() == Surface`, not on `gammaSurfaceCrop()`. The rest stays the same: the launched app from `sys.gammaos.nano.launch_app`, the exclusion list, and the layer pick (the SurfaceView first, the window for RetroArch, opaque, then largest; secure and protected layers skipped).
2. **Drawing a custom surface preset.** For the marked layer, RenderEngine runs `ThimsyBundleChain` with:
   - `Original` = the layer's buffer image at its buffer size, cropped by the layer's source crop *(unverified: whether `texMatrix` carries a crop for SurfaceViews; checked on the Cube)*;
   - viewport = the layer's display frame on this output.

   The chain renders into a per-layer offscreen target. The layer is then drawn from that image with an identity mapping over its display frame, in place of the buffer's image shader (`RE:SkiaRenderEngine.cpp`:994-1055).
3. **The per-layer targets** are kept per layer id and output. They are resized when the buffer size or display frame changes, and freed when the layer leaves the output or the preset changes. They count against the budget (7.6).
4. **The cropped built-ins** keep `ThimsySurfaceScaler` and `gammaCropProjection` until they are presets (11).
5. **No global scratch surface or post-pass** while only a surface preset is on (PLAN section 5). The display is not forced to client composition (`gammaCompositionShaderOn` is false).
6. **Protected and secure layers** are drawn unshaded, as today.
7. **Mirror replay** draws the same shaded result without advancing the chain.

**Multi-pass from the start.** The discussed phasing had single-pass surface first. But with OA-74's default, every upstream preset without the pragma is a surface preset, and most are multi-pass. So Android's surface runner must run multi-pass chains in the first Android window, or every existing custom preset stops working there (question Q1). On the GL backend the per-layer path above is the same chain with a different input and output, so it costs no more design.

### 8.6 What retires

The bundle runner replaces three engines once it has run for one release beside them:
- `GammaVulkanShaderChain`, whose history and feedback are reflected but never filled, contrary to `TODO.md`:36 (`RE:filters/GammaVulkanShaderChain.cpp`:731-744, 1396-1427, 1808-1846);
- `GammaCustomShader` (SkSL), which fakes history and feedback;
- the `.glslp` parser in `GammaGLSLShaderChain`.

The `custom-vk` path in `chooseRenderEngineType` stops forcing Vulkan. "One release beside them" means a debug property (`debug.thimsy.shader.legacy_engine`) still selects the old engine for comparison captures.

---

## 9. The parameters UI, shared with Nano

### 9.1 Files (the contract is unchanged)

- **`.shader_param_meta`:** lines of `id|desc|initial|min|max|step`, written by shaderc first (4.9), as `GS:236` plans. On Android it was SurfaceFlinger's job until now (`RE:filters/GammaGLSLShaderChain.cpp`:1579-1605). The GL chain forced `overscale`'s minimum to -3; that special case is dropped, because the bundle carries the preset's own range *(a small Android behaviour change)*.
- **`.shader_params`:** lines of `id=value`, written by Nano by atomic rename and read by the runner:
  - Linux: by inotify on the directory (`GS:236`);
  - Android: by mtime, as the GL chain does today (`RE:filters/GammaGLSLShaderChain.cpp`:1828-1864).

  Values apply live as uniforms on both builds. The runner no longer truncates `.shader_params` on a new preset; Nano owns the file (9.2).

### 9.2 Saved per preset (the to-do in `TODO.md`)

- **Where values are saved.** Nano keeps each preset's values in `GammaShader/.params/<sha1 of the preset's canonical path>.params`, in the same `id=value` form. Only values that differ from the default are written.
- **On picking a preset,** Nano writes that preset's saved values (or none) into `.shader_params` before it launches the compile. So the runner adopts the bundle and the values together.
- **Reset to Defaults** deletes the preset's file and empties `.shader_params`.
- **The code is shared.** These rules go in `nano/shade/GlobalShaderModel.h` beside the existing meta and params parsers (`GS:193`), so both builds run the same code.

### 9.3 Sliders

The Parameters menu (`GS:288`, `GS:322`) shows one slider per meta line: the description, the value, and the range and step from the meta. It is unchanged, except that:
- values persist per preset;
- a preset with more than 64 parameters gets paged rows *(unverified: whether Nano's menu pages long lists today)*.

---

## 10. Status values

These extend the shared `gs_status` (`nano/shade/GlobalShaderModel.h`:340-375 on `step/w26-shaders`). Both builds use the same text and the same Nano wording.

| Value | Set by | Nano's Custom Shader row |
|---|---|---|
| `ok` | runner | the preset's name, and the target as "on the game" or "on the whole screen" |
| `compiling` (new) | launcher, in `sys.thimsy.shader.compile` | "Preparing..." |
| `passes:<n>` or `passes:<n>/<max>` | runner (budget) | "Incompatible (too many passes)" |
| `parse_fail` | shaderc (preset, includes, pragma) | "Incompatible (invalid preset)", plus the first line of `.shader_error` |
| `compile_fail` | shaderc (glslang, SPIRV-Cross) or runner (driver link) | "Incompatible (unsupported)", plus the first line of `.shader_error` |
| `unsupported` (new) | runner: no variant for this context (4.7), no SkSL on a Vulkan RenderEngine (4.8), an unknown bundle format | "Incompatible (this device)" |

**Which status Nano shows.** Nano shows the compile status while it is not `ok`, and the runner's status after that. With this change both builds publish a status for every custom type, which closes `GS:432` divergence 9 and question Q8 there (`GS:454-456`).

---

## 11. The built-ins as presets

### 11.1 What changes

- **CRT Simple, LCD3x, LCD and Blur Fill** become `.slangp` presets with `#pragma thimsy_target composition`, shipped in the image:
  - Linux: `thimsy-shaders`, `/usr/share/thimsy/shaders/builtin/<type>/`;
  - Android: `/system/etc/thimsy/shaders/<type>/` *(unverified path)*.

  They are compiled at image build time by host shaderc into format-2 bundles, so the device never compiles them.
- **Their parameters** stay the existing `persist.gammaos.shader.<type>.*` keys. Each preset carries `thimsy_builtin = "<type>"`, which shaderc writes as `builtin <type>`, and the runner binds the parameters from the shared model, as format 1 does (`SHADE:include/thimsy/shade_core.h`:201-203). So Nano's rows are unchanged.
- **4:3 and 8:7 Cropped** stay a geometry policy (`gammaCropProjection` and the layer's on-screen rectangle; PLAN section 7) plus one surface pass. The pass becomes a `.slang` sharp-bilinear preset with the default target. The projection is not something a preset can express, because it moves where the layer appears.
- **One engine.** Once proven (11.2), Android's SkSL built-ins (`GammaCrtSimple` and the rest) and Linux's format-1 bundles retire. Both builds then run the same bundles.

### 11.2 How to prove they look the same

1. **On the host (automated, 12.4):** render each built-in on the same runner, once as its format-1 GLES port and once as its format-2 preset bundle. Use test images at 640x480, 720x720 and 1920x1080, each at the defaults and at both ends of every slider. Pass when no channel differs by more than 1/255 *(threshold unverified; set when first run)*. The format-1 ports are exact ports of the GammaOS SkSL (`GS:16-20`), so this proves the preset against the original maths.
2. **On the RG Cube:** a test-pattern image shown full screen. Capture the old SkSL built-in and the new bundle through the debug dump (12.5) and compare with the same threshold. Not `screencap`: whether it includes the global post-pass is *(unverified)*.
3. **Across builds:** the RG CubeXX on Linux against the RG Cube on Android (both 720x720, `GS:410`), photographed, as SH-3 does.

---

## 12. Testing

Each test is here because it catches a failure that matters, at a cost that pays (OA-73).

| # | Test | Where | Why it is effective |
|---|---|---|---|
| 12.1 | **Pragma and preset-key rules:** a table of about 40 cases. Each grammar line, case errors, comments, an unknown value, a missing value, a declaration in a shared line, in an include, in an `#ifdef`, two passes agreeing, two disagreeing, preset key alone, preset key against source, `#reference` override order, `.glslp`, and the default when absent | host, shaderc's preprocessing as a library | pure logic with many edge cases; a wrong default or a missed contradiction would route a preset to the wrong path on every device |
| 12.2 | **Corpus compile:** shaderc over every `.slangp` of `libretro/slang-shaders` at a pinned commit. The result per preset (ok, or the failure class) is compared with a committed expectation list. The oracle for the list is librashader's preprocess and reflection run over the same commit: what it accepts, shaderc must accept too, or have a listed reason *(unverified: that librashader's CLI runs reflection standalone)* | host | real inputs at scale (about 1650 presets) catch include, `#reference`, wildcard, semantic and limit bugs that hand-written fixtures miss. A regression shows up as a diff |
| 12.3 | **Manifest round trip and fuzzing:** shaderc's writer against `ShadeBundle.h`'s parser for every item; a libFuzzer target over the parser | host | the parser runs inside SurfaceFlinger and inside games on files from user storage, so a crash there is the worst failure. Fuzzing is cheap |
| 12.4 | **Pixel tests on llvmpipe** (EGL surfaceless, GLES 3): about 20 corpus presets chosen to cover each feature: history (motion blur), feedback, LUTs, aliases, `mipmap_input`, float, sRGB, `absolute` and `original` scales, `frame_count_mod`, `fragcoord`, `.glslp`, and a composition-target preset. Each is run by `libthimsy-shade` on fixed input frames and compared with RetroArch 1.22.2's glcore output for the same frames on the same llvmpipe (headless RetroArch with `--max-frames` and a screenshot) *(unverified: that RetroArch's headless screenshot path works on llvmpipe; librashader's GL runtime is the second oracle)*. Plus the built-in equivalence in 11.2 | host | proves the bind table, the vertex contract, the y orientation and the filter and wrap rules against the reference implementation, the questions marked *unverified* in 4 and 5 |
| 12.5 | **Device checks with reference captures** (section 13). The runner's debug dump (`debug.thimsy.shader.dump`) writes the chain's output for frame N; it is compared with 12.4's llvmpipe output for the same bundle and input | devices | catches driver differences (precision, formats, border clamp) that no host test sees. Run once per family and GPU, not per change |

**Not written,** because they would only restate code or mock the thing under test:
- unit tests of the GL runners against a mocked GL;
- golden bundle text produced by the same shaderc with no oracle, beyond a handful kept as change detectors;
- tests of SurfaceFlinger's routing in isolation.

The Android runner is covered by 12.3 (the shared parser), by 12.4 for the shared semantics, and by device checks.

---

## 13. Phases

### Linux: the first build (OA-74)

These extend `GS:376-400`'s SH3 and replace its slang details.

| Phase | Work | Done when |
|---|---|---|
| **SL1** | `nano/shaderc/` (preprocess, pragma, `#reference`, semantics, glslang and SPIRV-Cross, LUT decode, cache, status); `nano/shade/ShadeBundle.h` format 2, moved from `manifest.c`; Buildroot recipes for glslang and SPIRV-Cross; tests 12.1 to 12.3 | the corpus list is committed and passes; the fuzzer has run for one hour clean |
| **SL2** | `libthimsy-shade` format 2: bind table, `quad01`, the formats, border wrap, `original` scale, the new limits; the hook's `SRC`/`CRTC` handling for surface (7.2); test 12.4 | the pixel tests pass on llvmpipe |
| **SL3** | `thimsy-session` launches shaderc (sandbox, limits, properties); Nano: one Custom row, the target info, per-preset parameters, the new status values; `Cap::CustomShaders` true | the host scenario with a custom preset passes; the overlay over a game shows the parameters |
| **SL4** | device checks (13, below) on the ARC, then each family with O6 | the checks pass, and the compatibility list is published |

### Android: AOSP windows

| Phase | Work | Window |
|---|---|---|
| **SA0** | per-device RenderEngine check: `getprop sys.gammaos.renderengine.active`, `sys.gammaos.renderengine.vk_ok`, `debug.renderengine.backend` on the RG Cube (Mali-G57), a T618 device, Helio G99, a Dimensity and a Snapdragon device, with each type set | no build needed; before SA1 |
| **SA1** | `thimsy-shaderc` as an AOSP `cc_binary`; Nano launches it and publishes the bundle; SurfaceFlinger reads the target (8.2); `ThimsyBundleChain` for composition (8.3); the **surface runner** (8.5, multi-pass); `custom-vk` stops forcing Vulkan; status for every custom type | the first AOSP window after the first Linux build. Composition and surface ship together (question Q1) |
| **SA2** | SkSL output and runner, **only if SA0 found a device that needs it** | the next window |
| **SA3** | built-ins as presets on both builds (11), after 11.2's proof; the old engines retire (8.6) | the window after SA1 has shipped for one release |

### Device checks

These extend `GS:402-418`.

| Check | What | Pass |
|---|---|---|
| **SL-1** target routing | On the Cube: a pragma-less preset, the same preset with `#pragma thimsy_target composition`, and with the preset key, each with the Quick Menu open | surface leaves the menu and status bar unshaded and does not force display client composition (`dumpsys SurfaceFlinger`); composition shades the whole screen. On Linux both give the same game image |
| **SL-2** features | 12.4's preset list, captured through the debug dump on the Cube (Mali-G57), the ARC (G52), an H700 (G31) | within 12.4's tolerance of the llvmpipe output |
| **SL-3** surface on a scaled plane | An SDL3 test game with a window smaller than the mode (Linux) | the shader sees the `SRC` rectangle at its size and fills the `CRTC` rectangle |
| **SL-4** compile time | a 1-pass, a 6-pass and a 30-pass preset, cold and cached, on an A35 (RK3326), an A53 (H700) and the Cube | cold under 10 s for 6 passes on an A53 *(target guess)*; cached adoption without a dropped game frame |
| **SL-5** cost | see section 14 | within the targets |
| **SL-6** status | a broken preset, a contradictory pragma, a preset over the budget, an ES 3-only bundle in a GLES 2 game (Linux S2) | the right status and text on both builds |
| **SL-7** parameters | change sliders on preset A, switch to B and back | A's values return; the change shows within one frame |
| **SL-8** memory | shaderc on `crt-royale` on a 1 GB H700 device | within its limit, or `out of memory` reported, and the game unharmed |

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
- **Cost while waiting.** Compiling costs no GPU time. Linking costs at most one pass per frame (8.3).
- **Shader off:** zero, as `GS:345` requires.
- **A preset that misses its target** still runs. It is listed with its cost in the compatibility list (`TODO.md`:44), and Resolution Scale is the user's control.

---

## 15. Parity: Android against Linux

| Feature | Android | Linux | Exception for `FEATURE-GAPS.md` |
|---|---|---|---|
| `.slangp` and `.glslp` presets, every preset feature | bundles | bundles | — |
| `#pragma thimsy_target` and the preset key; surface by default | honoured | honoured, but both targets give the same game image (7.2) | **yes:** the pragma's visible difference exists only on Android, because Linux has no other layers and the menu is on its own plane |
| Quick Menu under a composition preset | shaded (today) | unshaded | **yes,** unless question Q2 picks parity |
| Compiler | `thimsy-shaderc`, run by Nano | `thimsy-shaderc`, run by `thimsy-session` | — |
| Vulkan RenderEngine devices | SkSL output if any exist (4.8) | never needed | yes, if SA0 finds one |
| GLES 2 contexts | ES 1.00 bundles only | the same (path S2) | — |
| Border wrap | where the GPU has it | where the GPU has it | per GPU, in the compatibility list |
| History, feedback, LUTs, float and sRGB | real | real | — (closes `GS:427` divergence 4) |
| Pass limit | memory budget | memory budget | — (closes `GS:433` divergence 10) |
| Status for every custom type | yes | yes | — (closes `GS:432` divergence 9) |
| Parameters saved per preset | yes | yes | — |
| Native-size rendering | the emulator's own surface size | not in the first build (7.3) | **yes,** until question Q3's option ships |
| Custom shader on Nano's home | composition shades the home; surface has no game layer | the same (question Q3) | — |
| Mirror replay, protected layers | handled | not applicable | already listed (`GS:430`, divergence 7) |

---

## 16. Risks

| Risk | Effect | Mitigation |
|---|---|---|
| Existing Android custom presets change meaning: pragma-less now means surface | users' presets stop shading the menu and other layers; a preset that relies on the whole screen (a bezel) looks wrong | the owner chose this (OA-74); the preset key (3.3) is a one-line fix; the release notes say so; question Q1 |
| SPIRV-Cross GLSL ES output differs from RetroArch's in ways the corpus compile does not show | wrong pictures that compile | the pixel tests against RetroArch (12.4) and the device dumps |
| The `TP.`/`TU.` renames or plain-uniform emission behave differently in the pinned SPIRV-Cross *(unverified)* | the bind table misses names; `compile_fail` | settled in SL1 against the corpus; the fallback is a real UBO with `glBindBufferBase`, as RetroArch does |
| glslang on 1 GB devices runs out of memory on large presets | `compile_fail` | limits (4.10); a heavy preset can be compiled once on a bigger device and the cache copied *(later)* |
| SELinux on Android blocks the exec, the uid drop or SurfaceFlinger's read of the cache *(unverified)* | no bundles on Android | an init service with its own domain, and `/data/misc/thimsy` |
| How `frameworks/native` includes `nano/shade/ShadeBundle.h` *(unverified)* | a copy instead of shared code | the patch tooling generates the copy and a test checks it is byte-identical (OA-73: the stated reason) |
| Buildroot recipes for glslang and SPIRV-Cross take longer than expected | SL1 slips | they are standard CMake packages; the host build is the same code |
| Program link stalls on Mali | a dropped composition frame when adopting a chain | one pass per frame (8.3) |
| The surface runner's per-layer targets leak on layer churn | memory growth in SurfaceFlinger | freed on layer removal and preset change; budget-counted; an SL-1 soak |
| The `SRC`/`CRTC` tracking in the hook breaks a game that the pass-through handled | a black or wrong picture | the refusal fallback re-issues the game's call (`GS:368`); SL-3 |

---

## 17. Questions for the owner, with recommendations

1. **Q1. Ship Android's composition and surface runners together?** With surface as the default, a bundle runner that only does composition would leave every pragma-less preset unshaded, because PLAN section 5 forbids falling back to composition.
   - *Recommended: ship both in one AOSP window (SA1), multi-pass surface included.* The alternative is a temporary rule "absent means composition on Android until the surface runner ships", which breaks OA-72 for a release.
2. **Q2. Should Android's composition target leave Nano's Quick Menu and button map unshaded, as Linux does?**
   - *Recommended: yes, for parity* (`GS:440-442` Q1). RenderEngine draws Nano's overlay layers after the post-pass. That is a small change in the same dispatch, and it makes "composition" mean "everything but Thimsy's own menus" on both builds.
3. **Q3. Native-size rendering on Linux, and custom presets on the home.**
   - *Recommended: not in the first build. Later, a per-app option in Thimsy's SDL3 and RetroArch's `drm_ctx`* (7.3).
   - *On the home:* a composition preset shades Nano's frame and a surface preset does nothing, as on Android, where the home has no emulator surface.
4. **Q4. glslang and SPIRV-Cross, or rslc?**
   - *Recommended: glslang and SPIRV-Cross for v1.* They are what GammaOS's tree and RetroArch 1.22.2 use. Revisit rslc when a RetroArch release ships it and its GLSL ES output is measured on the corpus. It would make shaderc C and drop two recipes.
5. **Q5. One Custom row.**
   - *Recommended:* Nano shows one "Custom Preset" row that stores `custom-gl`. `custom-vk` and `custom` stay accepted and run the same engine, and `custom-vk` no longer forces the Vulkan RenderEngine.
6. **Q6. Default wrap.**
   - *Recommended: border where the GPU has it,* as the slang spec and RetroArch's Vulkan driver do, which is what Android RetroArch users see today, *edge elsewhere,* with the difference listed per GPU.
7. **Q7. Shader packs** are `GS:446-447` Q4: ship `slang-shaders` (and `glsl-shaders`) in the image data.
   - *Recommended as there,* sized first. The corpus commit pinned for 12.2 is the one shipped.
8. **Q8. Saving parameters.**
   - *Recommended: automatically per preset* (9.2), with Reset to Defaults per preset. Saving a user preset file (a `.slangp` with `#reference` and overrides) is later.
9. **Q9. Content wildcards (`$CORE$`, `$GAME$`, `$CONTENT-DIR$`).**
   - *Recommended: not in v1.* A global shader has no single core or game while Nano's home shows. Revisit with per-app profiles (PLAN section 6).
10. **Q10. One set of property names on both builds** (`sys.thimsy.shader.bundle`, `sys.thimsy.shader.compile`).
    - *Recommended: yes.* Android needs a `property_contexts` entry for `sys.thimsy.` *(unverified whether one exists)*.

---

## 18. Sources

**Decisions and plans.**
- `docs/linux/DECISIONS.md`:1440-1458 (OA-70 to OA-74), on `linux` at `e431ccd`.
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

**W26 (branch `step/w26-shaders`, `f28c533`).**
- `docs/linux/global-shaders.md`: sections 1, 3, 4, 5, 7, 10 to 15.
- `linux/src/libthimsy-shade/include/thimsy/shade_core.h`:188-276.
- `src/core/manifest.c`:288-321.
- `src/gl/runner.c`:168-263, 282-382, 680-752, 769-868.
- `linux/src/libthimsy-plane/src/shell/shade_pass.c`:65-80, 203-362, 553-726.
- `interpose.c`:193-443.
- `nano/shade/GlobalShaderModel.h`:35-121, 338-460.

**GammaOS base, commit `0bc531e2d64698316f28cedc8992ffa0e44f1a76`.**
- `frameworks/native/libs/renderengine/skia/SkiaRenderEngine.cpp`, `SkiaGLRenderEngine.cpp`, `SkiaVkRenderEngine.cpp`.
- `skia/filters/GammaGLSLShaderChain.cpp`, `GammaVulkanShaderChain.cpp`, `GammaCustomShader.cpp`, `README.md`.
- `renderengine/Android.bp`.
- `services/surfaceflinger/SurfaceFlinger.cpp`, `CompositionEngine/src/planner/Planner.cpp`, `common/FlagManager.cpp`, `surfaceflinger_flags.aconfig`.
- `external/glslang/Android.bp`, `external/spirv-cross/Android.bp`, `external/spirv-cross/spirv_cross_error_handling.hpp`.

**RetroArch.** `https://raw.githubusercontent.com/libretro/RetroArch/v1.22.2/`:
- `gfx/drivers_shader/shader_gl3.cpp`, `slang_process.cpp`, `shader_glsl.c`;
- `gfx/drivers/gl3.c`;
- `gfx/drivers_context/drm_ctx.c`;
- `qb/config.params.sh`, `qb/config.libs.sh`.

From `master`:
- `gfx/video_shader_parse.c`, `gfx/drivers_shader/glslang_util.c`, `slang_process.c`, `CHANGES.md`;
- `libretro-common/include/gfx/shaders/rslc.h`, `samples/gfx/rslc_corpus/census.md`.

**Slang.**
- `https://raw.githubusercontent.com/libretro/slang-shaders/master/README.md`.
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
