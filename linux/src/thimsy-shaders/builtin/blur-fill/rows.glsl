// SPDX-License-Identifier: MIT
// Thimsy OS global shader: Blur Fill (blur-fill), pass 1 of 7: each row's brightest luminance.
// Android source: GammaOS base renderengine, the Blur Fill filter under
//   frameworks/native/libs/renderengine/skia/filters/ (driven from SkiaRenderEngine.cpp's global
//   post-process; labelled experimental in ShaderControl, patches/thimsy/0001-thimsy.patch).
// Port status: PROVISIONAL (global-shaders.md 0 and 4.5, phase SH0). The parameters are exact
//   (Nano's kBlurParams and blurfill.orientation); the chain is the Linux design of 4.5, on the GPU
//   with no readback, and is replaced or confirmed from the base code in SH0.
// Step 1 of 4.5: a 1-texel-wide column; texel y holds the maximum of pass 0's row y.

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
uniform sampler2D PassOutput0;
uniform vec4 PassOutputSize0;
uniform vec2 uLogicalSize;
TS_VARY vec2 vLogical;

void main() {
    float v = vLogical.y / uLogicalSize.y;
    float w = PassOutputSize0.x;
    float m = 0.0;
    for (int i = 0; i < 512; i++) {
        if (float(i) >= w) break;
        m = max(m, TS_TEX(PassOutput0, vec2((float(i) + 0.5) / w, v)).r);
    }
    TS_FRAG_COLOR = vec4(m, m, m, 1.0);
}
#endif
