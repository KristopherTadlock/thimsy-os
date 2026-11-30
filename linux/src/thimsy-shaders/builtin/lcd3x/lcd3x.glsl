// SPDX-License-Identifier: Apache-2.0
// Thimsy OS global shader: LCD3x (lcd3x), pass 0 of 1.
// Android source: GammaOS base renderengine, frameworks/native/libs/renderengine/skia/filters/
//   GammaLcd3x.cpp (kSkSL, makeHalfResNearest and GammaLcd3x::apply's uniform set-up), at
//   https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14/blob/0bc531e2d64698316f28cedc8992ffa0e44f1a76/frameworks/native/libs/renderengine/skia/filters/GammaLcd3x.cpp
//   (commit 0bc531e2d64698316f28cedc8992ffa0e44f1a76; blob a4cc9096). Apache License 2.0 (AOSP's
//   frameworks/native; the file carries no header of its own). GammaOS adapted it from RetroArch's
//   lcd3x, https://github.com/libretro/glsl-shaders/blob/374d7c7d0364baa8535ba1067b3cfea59b86208e/handheld/shaders/lcd3x.glsl
//   ("Author: Gigaherz / License: Public domain").
// Port status: EXACT. main() is the SkSL line for line in GLSL ES. Its colour columns are GammaOS's
//   (cos, -cos, cos), not upstream's three 2*pi/3 offsets. Every read is nearest; half_res as in
//   GammaCrtSimple (src_at). GammaLcd3x::apply clamps each value to at least 1; the shared model's
//   parse does that before the value arrives.
//
// Coordinates: the framebuffer's own (panel) pixels, pixel centres at +0.5, as Android's filter:
// the grid follows the panel, not the picture (Android passes no angle to this filter).

#if defined(VERTEX)
TS_ATTR vec2 aPosition;
uniform mat3 uTargetToLogical;
uniform mat3 uLogicalToPanel;
uniform vec2 uTargetSize;
TS_VARY vec2 vPanel;

void main() {
    vec2 px = (aPosition * 0.5 + 0.5) * uTargetSize;
    vec2 l = (uTargetToLogical * vec3(px, 1.0)).xy;
    vPanel = (uLogicalToPanel * vec3(l, 1.0)).xy;
    gl_Position = vec4(aPosition, 0.0, 1.0);
}

#elif defined(FRAGMENT)
uniform sampler2D Original;
uniform mat3 uOriginalFromPanel;
uniform vec2 uPanelSize;
uniform float uBrightenScan;  // lcd3x.brighten_scanlines (>= 1)
uniform float uBrightenLcd;   // lcd3x.brighten_lcd (>= 1)
uniform float uGridPxX;       // lcd3x.grid_px_x
uniform float uGridPxY;       // lcd3x.grid_px_y
uniform float uHalfRes;       // lcd3x.half_res
TS_VARY vec2 vPanel;

const float TWO_PI = 6.283185307;

vec4 src_at(vec2 q) {
    if (uHalfRes > 0.5) {
        vec2 half_size = max(vec2(1.0), floor(uPanelSize * 0.5));
        vec2 h = clamp(floor(q * 0.5), vec2(0.0), half_size - 1.0);
        q = floor((h + 0.5) * uPanelSize / half_size) + 0.5;
    }
    return TS_TEX(Original, (uOriginalFromPanel * vec3(q, 1.0)).xy);
}

void main() {
    vec2 p = vPanel;
    float brighten_scanlines = uBrightenScan;
    float brighten_lcd = uBrightenLcd;
    vec2 grid_px = vec2(uGridPxX, uGridPxY);

    // Base color: src is either the real content or a constant-color mask for protected content.
    vec4 base = src_at(p);

    // Grid period in pixels. Higher grid_px => larger cells on screen.
    vec2 cell = max(grid_px, vec2(1.0, 1.0));
    vec2 omega = TWO_PI / cell;
    vec2 angle = p * omega;

    // Vertical scanline modulation.
    float invScanDen = 1.0 / (brighten_scanlines + 1.0);
    float y = (brighten_scanlines + sin(angle.y)) * invScanDen;

    // Horizontal RGB column modulation.
    // Offsets were {pi/2, 3pi/2, 5pi/2}, so:
    //   sin(x + pi/2)  =  cos(x)
    //   sin(x + 3pi/2) = -cos(x)
    //   sin(x + 5pi/2) =  cos(x)
    // This reduces 3 trig evaluations down to 1.
    float invLcdDen = 1.0 / (brighten_lcd + 1.0);
    float cx = cos(angle.x);
    vec3 x = (brighten_lcd + vec3(cx, -cx, cx)) * invLcdDen;

    vec3 outRgb = base.rgb * y * x;
    TS_FRAG_COLOR = vec4(outRgb, base.a);
}
#endif
