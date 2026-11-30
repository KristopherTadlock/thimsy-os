# thimsy-shaders

The built-in global shaders as data bundles (`docs/linux/global-shaders.md` 5.1, 5.2), installed
to `/usr/share/thimsy/shaders/builtin/<type>/` and run by `libthimsy-shade`. One folder per type,
named as `persist.gammaos.shader.type` names it:

| Folder | Android type | Passes | Port status |
|---|---|---|---|
| `crt-simple/` | CRT Simple (the default) | 1 | provisional: parameters exact, maths from SH0 |
| `lcd3x/` | LCD3x | 1 | provisional |
| `lcd-shader/` | LCD (`lcd`, `lcd_shader`, `lcdshader`) | 1, with last frame's source (response time) | provisional |
| `blur-fill/` | Blur Fill (`blurfill`, `blur_fill`) | 7: find the picture on the GPU, blur the edge band, fill the bars | provisional |
| `4x3-cropped/` | 4:3 Cropped | 1 | exact: Android's sharp bilinear kernel and `gammaCropProjection` |
| `8x7-cropped/` | 8:7 Cropped | 1 | exact |

Each pass file starts with a header naming its Android source and its port status. The bodies of
CRT Simple, LCD3x, LCD and Blur Fill live in GammaOS's base renderengine, which is in no
Windows-side tree (`global-shaders.md` 0); phase SH0 copies them in and these files are then written
line for line from them. Every slider's key, range and default is already exact: they are Nano's
tables, and `linux/tests/test_global_shaders.py` fails if a manifest disagrees with them.

The sources are GLSL ES written once for both 1.00 and 3.00, with the runner's portable names
(`TS_ATTR`, `TS_VARY`, `TS_TEX`, `TS_FRAG_COLOR`; see `libthimsy-shade/include/thimsy/shade_gl.h`).
MIT, Thimsy's own; a body copied from the base code in SH0 keeps its own licence header.
