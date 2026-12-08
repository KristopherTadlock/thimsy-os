# thimsy-shaders

The built-in global shaders as data bundles (`docs/linux/global-shaders.md` 5.1, 5.2), installed
to `/usr/share/thimsy/shaders/builtin/<type>/` and run by `libthimsy-shade`. One folder per type,
named as `persist.gammaos.shader.type` names it:

| Folder | Android type | Passes | Port status |
|---|---|---|---|
| `crt-simple/` | CRT Simple (the default) | 1 | exact: GammaOS's `GammaCrtSimple` |
| `lcd3x/` | LCD3x | 1 | exact: GammaOS's `GammaLcd3x` (adapted by GammaOS from RetroArch's public-domain lcd3x) |
| `lcd-shader/` | LCD (`lcd_shader`, `lcdshader`) | 1 | exact: GammaOS's `GammaLcdShader` |
| `blur-fill/` | Blur Fill (`blurfill`, `blur_fill`) | 4: the blur buffer, a two-pass Gaussian, the edge-band composite | exact: GammaOS's `GammaBlurFill` |
| `4x3-cropped/` | 4:3 Cropped | 1 | the fallback only: the hook draws the crop through the pixel grid's Pass C at `gammaCropScale` (`DECISIONS.md` CU-GRID-3); this bundle is plain bilinear, Android's Sharpen Pixels off, at the old projection's sizes |
| `8x7-cropped/` | 8:7 Cropped | 1 | the same |

Each pass file starts with a header naming its Android source and its port status. The four GammaOS
ports come from the base renderengine's filters at
<https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14/tree/0bc531e2d64698316f28cedc8992ffa0e44f1a76/frameworks/native/libs/renderengine/skia/filters>
(the commit Thimsy's patch is built on), line for line, and keep that code's licence: Apache-2.0
(`global-shaders.md` 0, question Q7). They compute in the framebuffer's own pixels, as Android does.
The crop kernels are Thimsy's own (MIT).

A built-in manifest names its type (`builtin <type>`); the runner binds that type's parameters,
switches and options from the shared model (`nano/shade/GlobalShaderParams.inc` and
`GlobalShaderModel.h`, which Nano compiles too), so no manifest lists them and each key is read as
its Android filter reads it.

The sources are GLSL ES written once for both 1.00 and 3.00, with the runner's portable names
(`TS_ATTR`, `TS_VARY`, `TS_TEX`, `TS_FRAG_COLOR`; see `libthimsy-shade/include/thimsy/shade_gl.h`).
`libthimsy-shade`'s `make check-gl` compiles every pass at both versions on llvmpipe and runs them.
