// SPDX-License-Identifier: MIT
// Thimsy OS global shader: Blur Fill (blur-fill), pass 0 of 7: the frame's luminance at 1/8 size.
// Android source: GammaOS base renderengine, the Blur Fill filter under
//   frameworks/native/libs/renderengine/skia/filters/ (driven from SkiaRenderEngine.cpp's global
//   post-process; labelled experimental in ShaderControl, patches/thimsy/0001-thimsy.patch).
// Port status: PROVISIONAL (global-shaders.md 0 and 4.5, phase SH0). The parameters are exact
//   (Nano's kBlurParams and blurfill.orientation); the chain is the Linux design of 4.5, on the GPU
//   with no readback, and is replaced or confirmed from the base code in SH0.
// Step 1 of 4.5 (find the picture): a 4-tap box average of the frame, as luminance.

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
TS_VARY vec2 vLogical;

vec3 src(vec2 l) {
    return TS_TEX(Original, (uOriginalFromLogical * vec3(l, 1.0)).xy).rgb;
}

void main() {
    vec2 l = vLogical;
    vec3 c = 0.25 * (src(l + vec2(-2.0, -2.0)) + src(l + vec2(2.0, -2.0)) + src(l + vec2(-2.0, 2.0)) +
                     src(l + vec2(2.0, 2.0)));
    float y = dot(c, vec3(0.299, 0.587, 0.114));
    TS_FRAG_COLOR = vec4(y, y, y, 1.0);
}
#endif
