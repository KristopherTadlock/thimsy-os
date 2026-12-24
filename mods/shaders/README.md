# Thimsy's shaders for the emulators (owner54-6)

`thimsy/` is installed in `/system/etc/nano_shaders` (`mods/54-shaders.sh`). Nano copies it into
`/storage/emulated/0/GammaShader` (files that are not there only), and the provisioning rules in
`mods/hotkeys/*.json` select it once in the apps that take RetroArch shaders (YabaSanshiro 2, RetroArch).

- `sharp-bilinear-simple.glslp`, `shaders/sharp-bilinear-simple.glsl`: libretro glsl-shaders
  `interpolation/` at 69d34290a8bb300764b7fcf4171c820874c6e09a, unchanged.
- `sharp-bilinear-simple.slangp`, `shaders/sharp-bilinear-simple.slang`: libretro slang-shaders
  `pixel-art-scaling/` at 3f4b8a3570d77de3f954effe053f62e855350885, unchanged.

Author: rsn8887 (based on TheMaister). License: public domain (stated in each shader file).
