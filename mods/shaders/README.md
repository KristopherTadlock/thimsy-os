# Thimsy's shaders for the emulators

## The border shader (`thimsy-border`, the default)

Sharp bilinear in one pass, with the picture's outermost screen pixel on each side drawn almost black and
carrying the picture's place and resolution (format 5), which the pixel grid reads
(`docs/linux/DECISIONS.md` CU-BORDER-DEFAULT; the format is in the shader's own header). `gen_shaders.py`
writes it for every emulator from one encoder. Change the generator and run it, never its output;
`tests/unit/test_border_shader.py` holds the two together.

| Files | Used by |
|---|---|
| `thimsy/thimsy-border.slangp`, `thimsy/shaders/thimsy-border.slang` | RetroArch (Vulkan, glcore) |
| `thimsy/thimsy-border.glslp`, `thimsy/shaders/thimsy-border.glsl` | RetroArch (gl), YabaSanshiro 2 |
| `ppsspp/thimsy_border.{ini,fsh,vsh}` | PPSSPP on Linux |

License: the project's own (Apache 2.0). The sharp bilinear step follows sharp-bilinear-simple below.

## sharp-bilinear-simple (owner54-6, the default before)

Still installed: a preset of the user's may name it, and it is the picture without the ring.

- `sharp-bilinear-simple.glslp`, `shaders/sharp-bilinear-simple.glsl`: libretro glsl-shaders
  `interpolation/` at 69d34290a8bb300764b7fcf4171c820874c6e09a, unchanged.
- `sharp-bilinear-simple.slangp`, `shaders/sharp-bilinear-simple.slang`: libretro slang-shaders
  `pixel-art-scaling/` at 3f4b8a3570d77de3f954effe053f62e855350885, unchanged.

Author: rsn8887 (based on TheMaister). License: public domain (stated in each shader file).

## Where they go

- Android (`mods/54-shaders.sh`): `thimsy/` in `/system/etc/nano_shaders`, which Nano copies into
  `/storage/emulated/0/GammaShader` (files that are not there only).
- Linux: `thimsy/` in RetroArch's shader folders (`linux/package/retroarch`), `ppsspp/` in PPSSPP's assets
  (`linux/package/ppsspp`).

The provisioning rules in `mods/hotkeys/*.json` and `mods/hotkeys/linux/*.json` select it once in each app
(HOTKEYS.md, Provisioning).
