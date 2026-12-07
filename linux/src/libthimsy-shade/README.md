# libthimsy-shade

The global shader runner for Thimsy OS on Linux (`docs/linux/global-shaders.md` 5.1). C11, MIT.

It runs a **bundle**: a folder with a `manifest` and each pass's GLSL, from the game's frame in panel
orientation, through targets in the picture's logical orientation, into the final target in panel
orientation. Every Android global shader type uses it: the built-ins (CRT Simple, LCD3x, LCD, Blur
Fill, 4:3 Cropped, 8:7 Cropped, shipped as bundles in `../thimsy-shaders/builtin/`) and the custom
engines (`.glslp` and `.slangp` presets, compiled to bundles by `thimsy-shaderc`, phase SH3).

| Part | Files | What |
|---|---|---|
| Core (pure, host-tested) | `src/core/`, `include/thimsy/shade_core.h`, and the shared model `nano/shade/GlobalShaderModel.h` (types, parameters and their parse rules, options, parameter files, status; Nano compiles it too) | the settings from the store (keys and values as on Android), the logical-space affines for the four rotations, Android's `gammaCropProjection` and the sharp bilinear kernel's inputs, the manifest, the pass graph, the parameter file, the status values |
| I/O | `src/io/`, `include/thimsy/shade_store.h` | reading a bundle folder, the store's files (shader keys only), `GammaShader/.shader_params` |
| GL shell | `src/gl/runner.c`, `include/thimsy/shade_gl.h` | compiling (GLSL ES 1.00, 3.00 or 3.10 from one source), targets, uniforms by name, history, feedback, LUTs, the rotation copy |
| Pixel grid | `src/core/grid.c`, `src/gl/grid_gl.c`, `include/thimsy/shade_grid.h`, and the shared detector `nano/shade/PixelGrid.h` and `PixelGrid.c` (Android moves to it at SA1) | which detection the settings ask for (Sharpen Pixels for 4:3 and 8:7 Cropped; every custom preset on Just Games), the plan of a frame's draw from the locks, Pass A with its readback that never waits, Pass B (the native image, upright for a preset) and the two Pass C draws (`slang-global-shaders.md` 7.3.2) |

Hosts: `libthimsy-plane` (inside each game, paths S1 and S2), and Nano's Linux display back end for
the home (phase SH4).

Tests: `make check` builds `tests/core_test.c`, which reads `tests/fixtures/`; the same fixtures are
checked against a Python reference by `linux/tests/test_global_shaders.py`, which runs today.
Builds are paused (OA-36): the C is written, not compiled.
