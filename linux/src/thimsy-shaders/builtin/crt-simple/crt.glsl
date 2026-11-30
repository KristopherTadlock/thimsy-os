// SPDX-License-Identifier: MIT
// Thimsy OS global shader: CRT Simple (crt-simple), pass 0 of 1.
// Android source: GammaOS base renderengine, the global post-process in
//   frameworks/native/libs/renderengine/skia/SkiaRenderEngine.cpp (drawLayersInternal, base lines
//   about 1242-1397) and its CRT Simple filter under skia/filters/. Not in any Windows-side tree.
// Port status: PROVISIONAL (global-shaders.md 0, phase SH0). The parameters, ranges and defaults are
//   exact (Nano's kCrtParams, which mirror ShaderControl); the maths below is written from what the
//   parameters name and is replaced line for line from the base code in SH0.
//
// Everything is computed in logical space: scanlines are logical rows, so they stay horizontal to
// the user on a portrait panel; curvature and vignette are centred on the logical picture.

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
uniform vec2 uLogicalSize;
uniform float uScanPx;        // crt-simple.scan_px: scanline period, logical pixels
uniform float uScanStrength;  // crt-simple.scan_strength: darkening between lines
uniform float uCurv;          // crt-simple.curv: barrel curvature
uniform float uVignette;      // crt-simple.vignette: corner darkening
uniform float uEdgeSoftPx;    // crt-simple.edge_soft_px: fade at the curved edge, logical pixels
uniform float uBlurIntensity; // crt-simple.blur_intensity: horizontal softening, 0 is off
TS_VARY vec2 vLogical;

vec3 src(vec2 l) {
    return TS_TEX(Original, (uOriginalFromLogical * vec3(l, 1.0)).xy).rgb;
}

void main() {
    vec2 size = uLogicalSize;
    vec2 c = vLogical / size * 2.0 - 1.0;         // -1..1 across the picture
    float r2 = dot(c, c);
    vec2 warped = c * (1.0 + uCurv * r2);          // barrel distortion around the centre
    vec2 l = (warped * 0.5 + 0.5) * size;          // the logical pixel this fragment shows

    vec2 edge = min(l, size - l);                  // distance to the picture's edges
    float inside = min(edge.x, edge.y);
    if (inside <= 0.0) {
        TS_FRAG_COLOR = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec3 col = src(l);
    if (uBlurIntensity > 0.0) {
        float o = 0.5 + uBlurIntensity;            // up to 1.5 logical pixels each side
        vec3 soft = 0.25 * (src(l + vec2(o, 0.0)) + src(l - vec2(o, 0.0))) + 0.5 * col;
        col = mix(col, soft, uBlurIntensity);
    }

    // A scanline every uScanPx logical rows: brightest on the line, darkest between lines.
    float phase = fract(l.y / max(uScanPx, 1.0));
    float gap = 0.5 - 0.5 * cos(phase * 6.28318531);
    col *= 1.0 - uScanStrength * gap;

    // The tube's edge fades over uEdgeSoftPx; the corners darken by uVignette.
    float soft_edge = uEdgeSoftPx > 0.0 ? clamp(inside / uEdgeSoftPx, 0.0, 1.0) : 1.0;
    float vignette = clamp(1.0 - uVignette * r2 * 2.0, 0.0, 1.0);
    TS_FRAG_COLOR = vec4(col * soft_edge * vignette, 1.0);
}
#endif
