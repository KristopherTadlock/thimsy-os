// SPDX-License-Identifier: MIT
// Thimsy OS global shader: Blur Fill (blur-fill), pass 3 of 7: the picture's rectangle, held until a new one is stable.
// Android source: GammaOS base renderengine, the Blur Fill filter under
//   frameworks/native/libs/renderengine/skia/filters/ (driven from SkiaRenderEngine.cpp's global
//   post-process; labelled experimental in ShaderControl, patches/thimsy/0001-thimsy.patch).
// Port status: PROVISIONAL (global-shaders.md 0 and 4.5, phase SH0). The parameters are exact
//   (Nano's kBlurParams and blurfill.orientation); the chain is the Linux design of 4.5, on the GPU
//   with no readback, and is replaced or confirmed from the base code in SH0.
// Step 1 of 4.5. Three texels: 0 the rectangle in use, 1 the latest candidate, 2 how many frames
// in a row the candidate has held (/255). Rectangles are normalized x0, y0, x1, y1. The candidate
// replaces the rectangle in use after shader.bp_grace_frames frames (a guess at that key's meaning,
// SH0), so a dark scene does not flicker into bars. A frame with nothing above the threshold
// changes nothing.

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
uniform sampler2D PassOutput1;
uniform sampler2D PassOutput2;
uniform sampler2D PassFeedback3;
uniform vec4 PassOutputSize1;
uniform vec4 PassOutputSize2;
uniform float uLumaThreshold; // blurfill.luma_threshold
uniform float uGraceFrames;   // shader.bp_grace_frames
TS_VARY vec2 vLogical;

void main() {
    float h = PassOutputSize1.y;
    float w = PassOutputSize2.x;
    float y0 = -1.0;
    float y1 = -1.0;
    float x0 = -1.0;
    float x1 = -1.0;
    for (int i = 0; i < 512; i++) {
        if (float(i) >= h) break;
        if (TS_TEX(PassOutput1, vec2(0.5, (float(i) + 0.5) / h)).r > uLumaThreshold) {
            if (y0 < 0.0) y0 = float(i);
            y1 = float(i);
        }
    }
    for (int i = 0; i < 512; i++) {
        if (float(i) >= w) break;
        if (TS_TEX(PassOutput2, vec2((float(i) + 0.5) / w, 0.5)).r > uLumaThreshold) {
            if (x0 < 0.0) x0 = float(i);
            x1 = float(i);
        }
    }
    // Not "active": GLSL ES 3.00 reserves that word (3.6), and every target context is GLES 3.
    vec4 inUse = TS_TEX(PassFeedback3, vec2(1.0 / 6.0, 0.5));
    vec4 prev = TS_TEX(PassFeedback3, vec2(0.5, 0.5));
    float count = floor(TS_TEX(PassFeedback3, vec2(5.0 / 6.0, 0.5)).r * 255.0 + 0.5);
    bool inUseOk = inUse.z > inUse.x && inUse.w > inUse.y;
    vec4 cand = vec4(x0 / w, y0 / h, (x1 + 1.0) / w, (y1 + 1.0) / h);
    if (y0 < 0.0 || x0 < 0.0) cand = inUseOk ? inUse : vec4(0.0, 0.0, 1.0, 1.0);
    vec4 d = abs(cand - prev);
    float tol = 0.5 / max(min(w, h), 1.0);
    bool same = d.x <= tol && d.y <= tol && d.z <= tol && d.w <= tol;
    count = same ? min(count + 1.0, 255.0) : 0.0;
    if (!inUseOk || count >= uGraceFrames) inUse = cand;
    float px = floor(gl_FragCoord.x);
    if (px < 0.5) TS_FRAG_COLOR = inUse;
    else if (px < 1.5) TS_FRAG_COLOR = cand;
    else TS_FRAG_COLOR = vec4(count / 255.0, 0.0, 0.0, 1.0);
}
#endif
