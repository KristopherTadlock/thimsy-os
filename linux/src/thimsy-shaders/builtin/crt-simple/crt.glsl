// SPDX-License-Identifier: Apache-2.0
// Thimsy OS global shader: CRT Simple (crt-simple), pass 0 of 1.
// Android source: GammaOS base renderengine, frameworks/native/libs/renderengine/skia/filters/
//   GammaCrtSimple.cpp (kSkSL, makeHalfResNearest and GammaCrtSimple::apply's uniform set-up), and
//   SkiaRenderEngine.cpp (defaultScanAngleDeg), at
//   https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14/blob/0bc531e2d64698316f28cedc8992ffa0e44f1a76/frameworks/native/libs/renderengine/skia/filters/GammaCrtSimple.cpp
//   (commit 0bc531e2d64698316f28cedc8992ffa0e44f1a76, the base Thimsy's patch is built on; blob
//   53488698). GammaOSNextDistribution-14 is AOSP's frameworks/native, Apache License 2.0; the file
//   carries no header of its own. Thimsy's patch does not change it.
// Port status: EXACT. main() is the SkSL line for line in GLSL ES (half4 is vec4; src.eval(q) is
//   src_at(q)). The values apply() computes on the CPU are computed here from the same uniforms:
//   the period, the scanline darkness, the angle's cosine and sine, the blur radius and the fast
//   mode. Every read is nearest, as Android's; half_res samples a nearest half-size copy with
//   Skia's local matrix of 2, which src_at reproduces without the copy. The triad mask, which
//   apply() always turns off (triad_px = 0), and scan_phase, which it always sets to 0, are left out.
//
// Coordinates: as Android's filters, this runs in the framebuffer's own (panel) pixels, row 0 at the
// top, pixel centres at +0.5: vPanel is Skia's p. The scanline coordinate is turned by
// uScanAngleDeg, Android's defaultScanAngleDeg, so the lines stay horizontal to the user on a panel
// that is turned a quarter.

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
uniform vec2 uPanelSize;       // fb_size
uniform float uScanAngleDeg;   // defaultScanAngleDeg
uniform float uScanPx;         // crt-simple.scan_px
uniform float uScanStrength;   // crt-simple.scan_strength
uniform float uCurv;           // crt-simple.curv
uniform float uVignette;       // crt-simple.vignette
uniform float uEdgeSoftPx;     // crt-simple.edge_soft_px
uniform float uBlurIntensity;  // crt-simple.blur_intensity
uniform float uHalfRes;        // crt-simple.half_res
uniform float uFast;           // shader.fast
TS_VARY vec2 vPanel;

// src.eval(q): the frame's texel under q, nearest. With half_res, the half-size copy's texel under
// q * 0.5 (clamped, as the image shader's clamp tiling), which makeHalfResNearest filled from the
// frame's texel under that copy texel's centre.
vec4 src_at(vec2 q) {
    if (uHalfRes > 0.5) {
        vec2 half_size = max(vec2(1.0), floor(uPanelSize * 0.5));
        vec2 h = clamp(floor(q * 0.5), vec2(0.0), half_size - 1.0);
        q = floor((h + 0.5) * uPanelSize / half_size) + 0.5;
    }
    return TS_TEX(Original, (uOriginalFromPanel * vec3(q, 1.0)).xy);
}

vec4 sample_base(vec2 q, float blur_r) {
    float r = blur_r;
    if (r <= 0.01) {
        return src_at(q);
    }

    vec2 offX = vec2(r, 0.0);
    vec2 offY = vec2(0.0, r);

    // 9-tap kernel: center, 4 cardinals (weight 2), 4 diagonals (weight 1)
    vec4 c0 = src_at(q);

    vec4 c1 = src_at(q + offX);
    vec4 c2 = src_at(q - offX);
    vec4 c3 = src_at(q + offY);
    vec4 c4 = src_at(q - offY);

    vec4 c5 = src_at(q + offX + offY);
    vec4 c6 = src_at(q + offX - offY);
    vec4 c7 = src_at(q - offX + offY);
    vec4 c8 = src_at(q - offX - offY);

    // Total weight = 4 (center) + 4*2 (cardinals) + 4*1 (diagonals) = 20
    return (c0 * 4.0 + (c1 + c2 + c3 + c4) * 2.0 + (c5 + c6 + c7 + c8)) * (1.0 / 20.0);
}

float edge_mask(vec2 q, vec2 wh, float edge_soft_px) {
    if (edge_soft_px <= 0.0) return 1.0;
    vec2 d = min(q, wh - q);
    float distEdge = min(d.x, d.y);
    return clamp(distEdge / max(1e-3, edge_soft_px), 0.0, 1.0);
}

void main() {
    // GammaCrtSimple::apply's CPU side. The fast mode strips the cosmetics.
    float curv = uCurv;
    float vignette = uVignette;
    float edge_soft_px = uEdgeSoftPx;
    float blur_intensity = uBlurIntensity;
    if (uFast > 0.5) {
        curv = 0.0;
        vignette = 0.0;
        edge_soft_px = 0.0;
        blur_intensity = 0.0;
    }
    float ang = uScanAngleDeg * (3.14159265358979 / 180.0);
    float scan_ca = cos(ang);
    float scan_sa = sin(ang);
    float inv_period = 1.0 / max(1.0, uScanPx);
    float scan_dark = 1.0 - uScanStrength;
    float blur_r = 0.0;
    if (blur_intensity > 0.0) {
        float minDim = min(uPanelSize.x, uPanelSize.y);
        float baseRadius = max(1.0, minDim / 480.0);
        blur_r = blur_intensity * 3.0 * baseRadius;
    }

    // The SkSL's main(p).
    vec2 p = vPanel;
    vec2 wh = uPanelSize;
    vec2 invWh = 1.0 / wh;
    float aspect = wh.x * invWh.y;
    float invAspect = wh.y * invWh.x;

    // Centered UV and r^2 (reused for warp and vignette).
    vec2 uv = p * invWh * 2.0 - 1.0;
    vec2 uvA = uv;
    uvA.x *= aspect;
    float r2 = dot(uvA, uvA);

    // Warp in-place (keeps scanlines stable since scanlines are based on p).
    vec2 q = p;
    if (abs(curv) > 1e-4) {
        float k = 1.0 + curv * r2;
        vec2 u = uvA * k;
        u.x *= invAspect;
        q = (u * 0.5 + 0.5) * wh;
    }

    // Oriented scanline coordinate
    vec2 pp = p - 0.5 * wh;
    float coord = dot(pp, vec2(-scan_sa, scan_ca)) + 0.5 * wh.y;

    float t = fract(coord * inv_period);
    float band = step(0.5, t); // 0 or 1
    float scanMul = mix(scan_dark, 1.0, band);

    vec4 base = sample_base(q, blur_r);
    base.rgb *= scanMul;

    // Mild vignette (optional).
    if (vignette > 0.0) {
        float r2v = dot(uv, uv);
        float vig = 1.0 - vignette * smoothstep(0.6, 1.0, r2v);
        base.rgb *= vig;
    }

    // Soft edges (optional).
    base.rgb *= edge_mask(q, wh, edge_soft_px);
    TS_FRAG_COLOR = base;
}
#endif
