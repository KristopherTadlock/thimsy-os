// SPDX-License-Identifier: Apache-2.0
// Thimsy OS global shader: Blur Fill (blur-fill), pass 3 of 4.
// Android source: GammaOS base renderengine, frameworks/native/libs/renderengine/skia/filters/
//   GammaBlurFill.cpp (kSkSL, the one composite pass, and GammaBlurFill::apply's uniform set-up)
//   and GammaBlurFill.h, at
//   https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14/blob/0bc531e2d64698316f28cedc8992ffa0e44f1a76/frameworks/native/libs/renderengine/skia/filters/GammaBlurFill.cpp
//   (commit 0bc531e2d64698316f28cedc8992ffa0e44f1a76; blob 4f89d06d). Apache License 2.0 (AOSP's
//   frameworks/native; the file carries no header of its own).
// Port status: EXACT. main() is the SkSL line for line in GLSL ES. Two guards keep GLSL defined where
//   the SkSL relies on its own lowering: smoothstep with equal edges (feather_px at least edge_px) is
//   the step it tends to, and the sampling clamp is written as max then min, so an edge band wider
//   than half the screen pins to the far edge as SkSL's clamp does. Blur Fill fills fixed bands
//   along the screen's edges, where the pixels are dark: it detects nothing and holds nothing.
//   Both reads are bilinear, as Android's.
//
// Coordinates: the framebuffer's own (panel) pixels, pixel centres at +0.5, as Android's filter, so
// orientation 1 (vertical) fills the panel's left and right bands. The blur buffer is in the
// picture's orientation and is sampled through uLogicalFromPanel.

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
uniform sampler2D PassOutput2;   // the blurred buffer
uniform mat3 uOriginalFromPanel;
uniform mat3 uLogicalFromPanel;
uniform vec2 uLogicalSize;
uniform vec2 uPanelSize;         // wh
uniform float uEdgePx;           // blurfill.edge_px: width of the border band in px
uniform float uFeatherPx;        // blurfill.feather_px: inner soft transition in px
uniform float uStrength;         // blurfill.strength: 0..1 overall intensity
uniform float uOrientation;      // blurfill.orientation: 0 auto, 1 vertical, 2 horizontal
uniform float uLumaThreshold;    // blurfill.luma_threshold: <= threshold considered "border black"
TS_VARY vec2 vPanel;

float ramp(float e0, float e1, float x) {
    if (e1 <= e0) return step(e0, x);
    return smoothstep(e0, e1, x);
}

void main() {
    vec2 p = vPanel;
    vec2 wh = uPanelSize;
    float edge_px = uEdgePx;
    vec4 c = TS_TEX(Original, (uOriginalFromPanel * vec3(p, 1.0)).xy);

    // Luma of the current pixel.
    float y = dot(c.rgb, vec3(0.2126, 0.7152, 0.0722));

    // Distances to each edge.
    float dl = p.x;
    float dr = wh.x - 1.0 - p.x;
    float dt = p.y;
    float db = wh.y - 1.0 - p.y;

    float band = max(edge_px, 0.0);
    float feather = clamp(uFeatherPx, 0.0, band);

    float edgeStart = feather;  // full strength from edge to 'feather'
    float edgeEnd   = band;     // fade to 0 between feather..band

    float maskLeft  = 0.0;
    float maskRight = 0.0;
    float maskTop   = 0.0;
    float maskBottom= 0.0;

    if (band > 0.0) {
        // 1.0 from [0, edgeStart], then smooth falloff to 0 at edgeEnd.
        maskLeft   = 1.0 - ramp(edgeStart, edgeEnd, dl);
        maskRight  = 1.0 - ramp(edgeStart, edgeEnd, dr);
        maskTop    = 1.0 - ramp(edgeStart, edgeEnd, dt);
        maskBottom = 1.0 - ramp(edgeStart, edgeEnd, db);
    }

    // Combine sides into vertical vs horizontal bands.
    float borderX = max(maskLeft, maskRight);   // left/right band
    float borderY = max(maskTop, maskBottom);   // top/bottom band

    float borderMask;
    float useVertical;

    if (uOrientation == 1.0) {
        // Force pillarbox: left/right only.
        borderMask = borderX;
        useVertical = 1.0;
    } else if (uOrientation == 2.0) {
        // Force letterbox: top/bottom only.
        borderMask = borderY;
        useVertical = 0.0;
    } else {
        // Auto: pick whichever band is stronger for this pixel.
        if (borderX >= borderY) {
            borderMask = borderX;
            useVertical = 1.0;
        } else {
            borderMask = borderY;
            useVertical = 0.0;
        }
    }

    // Dark-only gating: only treat genuinely dark pixels as borders.
    // Use a small ramp above luma_threshold to avoid harsh steps.
    float dark = 1.0 - smoothstep(uLumaThreshold,
                                  uLumaThreshold + 0.05, // 5% luma ramp
                                  y);

    float border = borderMask * dark * uStrength;
    if (border <= 0.0) {
        TS_FRAG_COLOR = c;
        return;
    }

    // Clamp sampling direction so we only pull from the interior, never from
    // outside the content; this avoids "triangles" and gaps.
    vec2 q = p;
    if (useVertical > 0.5) {
        // Pillarbox: clamp along X into content region.
        q.x = min(max(q.x, edge_px), wh.x - 1.0 - edge_px);
    } else {
        // Letterbox: clamp along Y into content region.
        q.y = min(max(q.y, edge_px), wh.y - 1.0 - edge_px);
    }

    // Map to the downscaled blur buffer: blur.eval(q * blur_wh / wh) is the buffer at q's place.
    vec2 lq = (uLogicalFromPanel * vec3(q, 1.0)).xy;
    vec4 cb = TS_TEX(PassOutput2, lq / uLogicalSize);
    TS_FRAG_COLOR = mix(c, cb, border);
}
#endif
