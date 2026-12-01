// SPDX-License-Identifier: Apache-2.0
// Thimsy OS global shader: LCD (lcd-shader), pass 0 of 1.
// Android source: GammaOS base renderengine, frameworks/native/libs/renderengine/skia/filters/
//   GammaLcdShader.cpp (kSkSL_Prev and kSkSL_NoPrev, makeHalfResNearest and GammaLcdShader::apply)
//   and GammaLcdShader.h, at
//   https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14/blob/0bc531e2d64698316f28cedc8992ffa0e44f1a76/frameworks/native/libs/renderengine/skia/filters/GammaLcdShader.cpp
//   (commit 0bc531e2d64698316f28cedc8992ffa0e44f1a76; blob 76ca1d7f). Apache License 2.0 (AOSP's
//   frameworks/native; the file carries no header of its own). Thimsy's patch changes only when
//   apply() stores its previous frame (not on a mirror replay), which no Linux path has.
// Port status: EXACT. main() is kSkSL_Prev line for line in GLSL ES, which is kSkSL_NoPrev when
//   response_time is 0. apply() stores this frame as gPrevImage before it reads gPrevImage, so the
//   "previous" frame it blends is always this frame, and response_time changes nothing on Android;
//   c1 is therefore this frame here too (global-shaders.md 5.2 asks the owner whether to fix both).
//   lcd.reset_history only empties that store, so it changes nothing either and is not read. Every
//   read is nearest; half_res as in GammaCrtSimple (src_at).
//
// Coordinates: the framebuffer's own (panel) pixels, pixel centres at +0.5, as Android's filter: the
// scanlines are every other panel row and the stripes one panel column each. fract(p) is always 0.5
// at a pixel centre and gap_px is held to 0.45, so the gap term is always 1, on Android and here.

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
uniform float uResponseTime;      // lcd.response_time, 0..0.78
uniform float uScanStrength;      // lcd.scan_strength, 0..1
uniform float uSubpixelStrength;  // lcd.subpixel_strength, 0..1
uniform float uGapStrength;       // lcd.gap_strength, 0..1
uniform float uGapPx;             // lcd.gap_px, 0..0.45 (fraction of a pixel)
uniform float uScanPhase;         // lcd.scan_phase, 0 or 1
uniform float uHalfRes;           // lcd.half_res
TS_VARY vec2 vPanel;

vec4 src_at(vec2 q) {
    if (uHalfRes > 0.5) {
        vec2 half_size = max(vec2(1.0), floor(uPanelSize * 0.5));
        vec2 h = clamp(floor(q * 0.5), vec2(0.0), half_size - 1.0);
        q = floor((h + 0.5) * uPanelSize / half_size) + 0.5;
    }
    return TS_TEX(Original, (uOriginalFromPanel * vec3(q, 1.0)).xy);
}

float scan_mul(float y) {
    float s = clamp(uScanStrength, 0.0, 1.0);
    float odd = mod(floor(y) + uScanPhase, 2.0);
    return 1.0 - s * odd;
}

float gap_mul(vec2 p) {
    float g = clamp(uGapPx, 0.0, 0.45);
    float fx = fract(p.x);
    float fy = fract(p.y);
    float inside = step(g, fx) * step(fx, 1.0 - g) * step(g, fy) * step(fy, 1.0 - g);
    return mix(1.0 - clamp(uGapStrength, 0.0, 1.0), 1.0, inside);
}

vec3 stripe_mul(float x) {
    float t = mod(floor(x), 3.0);
    float m0 = 1.0 - step(0.5, t);
    float m1 = step(0.5, t) * (1.0 - step(1.5, t));
    float m2 = step(1.5, t);
    float off = 1.0 - clamp(uSubpixelStrength, 0.0, 1.0);
    vec3 w = vec3(off);
    w += (1.0 - off) * vec3(m0, m1, m2);
    return w;
}

void main() {
    vec2 p = vPanel;
    vec4 c0 = src_at(p);
    // response_time: 0 = no ghosting; higher values retain more of previous frame
    float rt = clamp(uResponseTime, 0.0, 0.78);
    vec4 c1 = c0; // prev.eval(p): gPrevImage, which apply() has just set to this frame
    vec3 c = mix(c0.rgb, c1.rgb, rt);
    float mul = scan_mul(p.y) * gap_mul(p);
    vec3 rgb = c * mul * stripe_mul(p.x);
    TS_FRAG_COLOR = vec4(rgb, c0.a);
}
#endif
