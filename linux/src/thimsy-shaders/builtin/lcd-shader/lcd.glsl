// SPDX-License-Identifier: MIT
// Thimsy OS global shader: LCD (lcd-shader), pass 0 of 1.
// Android source: frameworks/native/libs/renderengine/skia/filters/GammaLcdShader.cpp (GammaOS base;
//   only Thimsy's hunk is in patches/thimsy/0001-thimsy.patch: gPrevImage keeps the previous
//   frame's source for the response-time simulation).
// Port status: PROVISIONAL (global-shaders.md 0, phase SH0). The parameters are exact (Nano's
//   kLcdParams). Response time follows the hunk: the previous frame's SOURCE (OriginalHistory1, not
//   the previous output) is mixed into this one, so ghosting lasts one frame as on Android. The
//   subpixel, row and gap maths is written from the parameter names and replaced in SH0.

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
uniform sampler2D OriginalHistory1;
uniform mat3 uOriginalFromLogical; // with history on, Original is the logical copy: a plain scale
uniform float uResponseTime;       // lcd.response_time: how much of the last frame lingers
uniform float uScanStrength;       // lcd.scan_strength: darkening at each cell's row edge
uniform float uSubpixelStrength;   // lcd.subpixel_strength: RGB column separation
uniform float uGapStrength;        // lcd.gap_strength: darkness of the gap between cells
uniform float uGapPx;              // lcd.gap_px: the gap's width, as a fraction of a cell
TS_VARY vec2 vLogical;

// One LCD cell is 3 logical pixels wide and tall, so each subpixel column is a whole pixel on
// the panel (a guess until SH0).
const float kCellPx = 3.0;

void main() {
    vec2 uv = (uOriginalFromLogical * vec3(vLogical, 1.0)).xy;
    vec3 col = TS_TEX(Original, uv).rgb;
    if (uResponseTime > 0.0) col = mix(col, TS_TEX(OriginalHistory1, uv).rgb, uResponseTime);

    vec2 f = fract(vLogical / kCellPx);
    // Subpixels: each third of the cell passes mostly its own primary; the mask averages 1 over a
    // cell, so the picture keeps its brightness.
    float third = floor(f.x * 3.0);
    vec3 mask = vec3(third == 0.0 ? 1.0 : 0.0, third == 1.0 ? 1.0 : 0.0, third == 2.0 ? 1.0 : 0.0);
    col *= mix(vec3(1.0), mask * 2.25 + 0.25, uSubpixelStrength);
    // Rows: darker toward the cell's top and bottom.
    float row = abs(f.y - 0.5) * 2.0;
    col *= 1.0 - uScanStrength * row * row;
    // The gap around each cell.
    float g = uGapPx * 0.5;
    float in_gap = (f.x < g || f.x > 1.0 - g || f.y < g || f.y > 1.0 - g) ? 1.0 : 0.0;
    col *= 1.0 - uGapStrength * in_gap;
    TS_FRAG_COLOR = vec4(col, 1.0);
}
#endif
