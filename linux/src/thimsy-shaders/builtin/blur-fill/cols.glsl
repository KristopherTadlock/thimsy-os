// SPDX-License-Identifier: MIT
// Thimsy OS global shader: Blur Fill (blur-fill), pass 2 of 7: each column's brightest luminance.
// Android source: GammaOS base renderengine, the Blur Fill filter under
//   frameworks/native/libs/renderengine/skia/filters/ (driven from SkiaRenderEngine.cpp's global
//   post-process; labelled experimental in ShaderControl, patches/thimsy/0001-thimsy.patch).
// Port status: PROVISIONAL (global-shaders.md 0 and 4.5, phase SH0). The parameters are exact
//   (Nano's kBlurParams and blurfill.orientation); the chain is the Linux design of 4.5, on the GPU
//   with no readback, and is replaced or confirmed from the base code in SH0.
// Step 1 of 4.5: a 1-texel-tall row; texel x holds the maximum of pass 0's column x.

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
    float u = vLogical.x / uLogicalSize.x;
    float h = PassOutputSize0.y;
    float m = 0.0;
    for (int i = 0; i < 512; i++) {
        if (float(i) >= h) break;
        m = max(m, TS_TEX(PassOutput0, vec2(u, (float(i) + 0.5) / h)).r);
    }
    TS_FRAG_COLOR = vec4(m, m, m, 1.0);
}
#endif
