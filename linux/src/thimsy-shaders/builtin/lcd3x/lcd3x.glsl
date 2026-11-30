// SPDX-License-Identifier: MIT
// Thimsy OS global shader: LCD3x (lcd3x), pass 0 of 1.
// Android source: GammaOS base renderengine, the LCD3x filter under
//   frameworks/native/libs/renderengine/skia/filters/ (driven from SkiaRenderEngine.cpp's global
//   post-process). Not in any Windows-side tree.
// Port status: PROVISIONAL (global-shaders.md 0, phase SH0). The parameters are exact (Nano's
//   kLcd3xParams). The maths is Thimsy's own: a grid of RGB subpixel columns and dark rows, each
//   brightened toward flat by its brighten_* value, the way the classic LCD3x idea works. Android's
//   body may derive from a GPL shader; SH0 reads its header before its maths replaces this.

#if defined(VERTEX)
TS_ATTR vec2 aPosition;
uniform mat3 uTargetToLogical;
uniform vec2 uTargetSize;
TS_VARY vec2 vLogical;

void main() {
    vec2 px = (aPosition * 0.5 + 0.5) * uTargetSize;
    vLogical = (uTargetToLogical * vec3(px, 1.0)).xy;
    gl_Position = vec4(aPosition, 0.0, 1.0);
}

#elif defined(FRAGMENT)
uniform sampler2D Original;
uniform mat3 uOriginalFromLogical;
uniform float uBrightenScan; // lcd3x.brighten_scanlines: higher is a fainter row gap
uniform float uBrightenLcd;  // lcd3x.brighten_lcd: higher is fainter subpixel columns
uniform float uGridPxX;      // lcd3x.grid_px_x: one RGB cell's width, logical pixels
uniform float uGridPxY;      // lcd3x.grid_px_y: one cell's height, logical pixels
TS_VARY vec2 vLogical;

void main() {
    vec3 col = TS_TEX(Original, (uOriginalFromLogical * vec3(vLogical, 1.0)).xy).rgb;
    vec2 cell = vec2(max(uGridPxX, 1.0), max(uGridPxY, 1.0));
    vec2 angle = vLogical / cell * 6.28318531;
    // Red, green and blue peak a third of a cell apart along logical x.
    vec3 offsets = 3.14159265 * vec3(0.5, 0.5 - 2.0 / 3.0, 0.5 - 4.0 / 3.0);
    float yfactor = (uBrightenScan + sin(angle.y)) / (uBrightenScan + 1.0);
    vec3 xfactors = (uBrightenLcd + sin(angle.x + offsets)) / (uBrightenLcd + 1.0);
    TS_FRAG_COLOR = vec4(col * yfactor * xfactors, 1.0);
}
#endif
