# thimsy-shaderc

One RetroArch preset (`.slangp`, or a legacy `.glslp`) to one cached bundle of GLSL ES that the global-shader runners draw: Linux's `libthimsy-shade` in the overlay hook, and Android's bundle runner from phase SA1. The design is [`docs/linux/slang-global-shaders.md`](../../docs/linux/slang-global-shaders.md), section 4 (the compiler) and 5 (the bundle); this folder is its phase SL1. GitHub runs its tests that need no glslang (`make check`) with every pull request into linux-next; the tool's own tests, the corpus and the hour of fuzzing are by hand and still to be done.

Licensed Apache-2.0 OR MIT (`../LICENSE` and `LICENSE.MIT`), like `nano/shade/`, so the MIT programs may use what is shared (I5). It links glslang (BSD-3-Clause and others) and SPIRV-Cross (Apache-2.0), and compiles `nano/stb_image.h` (public domain or MIT).

## What it does

```
thimsy-shaderc --preset <path> --cache <dir> --meta <GammaShader>/.shader_param_meta
               [--status <file>] [--root <dir>]... [--builtin-dir <dir>] [--panel <w>x<h>]
               [--max-mem <MB>] [--sksl] [--spirv] [--dry-run] [--version]
```

1. Reads the preset and the files it references (`#reference`, `Preset.cpp`), only under the allowed roots (`--root`, default the preset browser's three folders, plus the preset's own folder).
2. Runs the text pass over each pass (`Preprocess.cpp`): includes with numeric `#line`, `#pragma stage`, `name`, `format`, `parameter`, `include_optional` and `thimsy_target`.
3. Decides the preset's own target with `gs_target_resolve()` (`nano/shade/GlobalShaderModel.h`; key, then pragma, then surface) and writes `.shader_param_meta` and `.shader_target` before compiling anything.
4. Hashes every file read into the cache key. A published key is only re-stamped (its `deps` rewritten), unless the bundle is damaged.
5. Compiles each `.slang` pass with glslang to SPIR-V, checks slang's rules and semantics with SPIRV-Cross's reflection, and emits GLSL ES 3.00 (retried at 3.10 when SPIRV-Cross asks for it) and 1.00 where reflection allows (`BackendSlang.cpp`). A `.glsl` pass keeps its text and its uniforms are read from the declarations (`Legacy.cpp`).
6. Decodes the LUTs to raw RGBA8 (`Image.cpp`), writes the format-2 manifest with `nano/shade/ShadeBundle.h`'s writer, reads it back with its parser, and publishes the bundle with a list of its files by one rename (`Cache.cpp`), then the index and the eviction (eight kept).
7. Writes the status file: `ok`, `parse_fail` or `compile_fail`, then up to 4 KB of `<file>:<line>: message` lines; warnings start `warning:`.

Exit status: 0 ok, 1 parse_fail, 2 compile_fail, 64 usage. Who starts it, as which user and with which limits is the launch policy's (`nano/shade/ShadeCompile.h` and the session's request, package SHADER-CUSTOM).

## Files

| File | What |
|---|---|
| `Diag.h` | parse_fail and compile_fail as one exception class; warnings |
| `SourceFs.*` | the disk or in-memory files, the allowed roots, the record of files read and of paths looked for in vain |
| `Preset.*` | RetroArch's config syntax, `#reference`, wildcards, per-pass keys, textures |
| `Preprocess.*` | the text pass, the stage split, `#pragma thimsy_target`, glslang's log mapped to file names |
| `Frontend.*` | the whole front end: passes, aliases, formats, parameters, the target, `thimsy_builtin`; the meta text |
| `Semantics.*` | slang and legacy names to bind kinds, and the type rules |
| `Backend.h`, `BackendSlang.cpp`, `Legacy.cpp` | a pass to its variants and bind lines |
| `Image.*` | LUTs to RGBA8 |
| `Cache.*` | the key, the publish, the index, deps, stamps and eviction |
| `Compiler.*` | one preset to one bundle; the status text |
| `Platform.h`, `PlatformLinux.cpp`, `PlatformAndroid.cpp` | what differs between the builds, cut at link time (no `#ifdef`): the preset from the property, Android's storage aliases, `--max-mem`. Android's file is compiled only by its `cc_binary` (SA1) |
| `main.cpp` | the command line |

## Build and test

- Linux image: `linux/package/thimsy-shaderc` (CMake), with `linux/package/glslang` and `linux/package/spirv-cross`; selected by `linux/configs/fragments/features/shaderc.fragment`.
- Host: `nice -n 19 make -C nano/shaderc -j1 check` runs tests 12.1, 12.3, 12.6 and 12.7 and the cache's (no glslang needed); `check-tool` runs the tool end to end and `check-corpus CORPUS=...` test 12.2 with the host's glslang and SPIRV-Cross; `fuzz` builds the libFuzzer target for a long run (`check` runs the same function over a few thousand damaged files). CMake: `-DTHIMSY_SHADERC_BUILD_TESTS=ON`. The tests are in `nano/test/unit/shaderc/`.
