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
| GL shell | `src/gl/runner.c` (Linux's adapter), the shared runner `nano/shade/gl/ShadeGlRunner.c` it compiles in and the shared planner `nano/shade/ShadeChainPlan.h` (both Apache-2.0 OR MIT; SHADE-CHAIN), `include/thimsy/shade_gl.h` | bundle formats 1 and 2: compiling (GLSL ES 1.00, 3.00 or 3.10), format 1's uniforms by name and format 2's bind table, the 0..1 quad, targets and their format fallbacks, history, feedback, LUTs, the rotation, a plane's source rectangle and a composition canvas, the test overlay |
| Pixel grid | `src/core/grid.c`, `src/gl/grid_gl.c`, `include/thimsy/shade_grid.h`, and in `nano/shade`: the detector `PixelGrid.{h,c}`, the border ring's reader `ThimsyGridBorder.{h,c}` (Android's file, byte for byte) and `BorderGrid.{h,c}`, which joins the two (a port of Android's `ThimsyBorderGrid`; Android moves to these at SA1) | which detection the settings ask for (Sharpen Pixels for 4:3 and 8:7 Cropped; every custom preset on Just Games), the plan of a frame's draw from the locks, the line pass (a few rows and columns, for the ring's reader; while a ring gives the grid it runs instead of Pass A) and Pass A, each with a readback that never waits, Pass B (the native image, upright for a preset) and the two Pass C draws (`slang-global-shaders.md` 7.3.2) |

Hosts: `libthimsy-plane` (inside each game, paths S1 and S2), and Nano's Linux display back end for
the home (phase SH4).

Tests: `make check` builds `tests/core_test.c`, which reads `tests/fixtures/`; the same fixtures are
checked against a Python reference by `linux/tests/test_global_shaders.py`, which runs today. `make
check` also runs `pixel_grid_parity` (the shared detector against Android's C++), `check-border`
(Android's tests of the border ring's reader on the copy in `nano/shade/ThimsyGridBorder.c`, and its
tests of `ThimsyBorderGrid` with `nano/shade/BorderGrid.c` run beside it, equal after every step;
`DECISIONS.md` CU-BORDER59-2, -4, -5) and
`android_crop_test` (Android's `gammaCropScale` against `tests/fixtures/crop_scale_cases.txt`);
`make check-gl` runs the runner's GL tests and `grid_gl_test` (the pixel grid's passes on llvmpipe
against `dump_reference.cpp`, the crops and a preset's place on straight, turned and S2 buffers
against the rule itself, and frames with a border ring, drawn by `tests/border_frame.h`, from the line
pass to the picture on the screen, against the native pixels they were made of); `make bench-grid`
times build 47's detector against today's, and
`make bench-grid-gl` the grid's GPU passes on llvmpipe (build 47's four Pass A rows and two-tap Pass
B against the raw lines and the tap tables).

The pixel grid runs on path S1 in the hook's own context and on path S2 in the game's context
(`DECISIONS.md` CU-GRID-1); on GLES 2 it is Pass C alone, with no detection (CU-GRID-2). Pass A reads
the raw lines for grids under 1.5 texels per pixel only while the tracker asks, and Pass B reads tap
tables for them (nano-144 3ba12d96). A border ring is read in both paths, and never on GLES 2
(CU-BORDER59-6).
GitHub compiles the core and runs `make check` with every pull request into linux-next
(`tests/run.sh cxx`) and `make check-gl` (a step of its own in `host-tests.yml`).
