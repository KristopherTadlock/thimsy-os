// SPDX-License-Identifier: Apache-2.0
// Thimsy OS global shader: Blur Fill (blur-fill), pass 1 of 4.
// Android source: GammaOS base renderengine, frameworks/native/libs/renderengine/skia/filters/
//   GammaBlurFill.cpp (GammaBlurFill::apply: SkImageFilters::Blur(sigma * blur_scale,
//   sigma * blur_scale, SkTileMode::kClamp) over the blur buffer, sigma in the buffer's pixels), at
//   https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14/blob/0bc531e2d64698316f28cedc8992ffa0e44f1a76/frameworks/native/libs/renderengine/skia/filters/GammaBlurFill.cpp
//   (commit 0bc531e2d64698316f28cedc8992ffa0e44f1a76; blob 4f89d06d). Apache License 2.0.
// Port status: EXACT in what it computes: a Gaussian of that sigma, the edges clamped, as two 1-D
//   passes (this one along x). Skia's own GPU blur reaches the same Gaussian by its own internal
//   route (it rescales for large sigmas); that route is Skia's, not GammaOS's, and is not copied.
//   The kernel reaches 3 sigma, as Skia's does, with up to 32 bilinear taps a side, each covering
//   two texels; past 64 texels the taps spread evenly over the 3 sigma.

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
uniform sampler2D Source;
uniform vec4 SourceSize;
uniform vec2 uLogicalSize;
uniform float uSigma;       // blurfill.sigma
uniform float uBlurScale;   // blurfill.blur_scale
TS_VARY vec2 vLogical;

float gauss(float x, float s) { return exp(-0.5 * x * x / (s * s)); }

void main() {
    vec2 uv = vLogical / uLogicalSize;
    vec2 texel = vec2(SourceSize.z, 0.0);
    float s = max(uSigma * uBlurScale, 0.0001);
    float radius = ceil(3.0 * s);
    float stride = max(1.0, radius / 64.0);
    vec4 acc = TS_TEX(Source, uv);
    float wsum = 1.0;
    for (int j = 0; j < 32; j++) {
        float x1 = (2.0 * float(j) + 1.0) * stride;
        if (x1 > radius) break;
        float x2 = x1 + stride;
        float w1 = gauss(x1, s);
        float w2 = x2 <= radius ? gauss(x2, s) : 0.0;
        float w = w1 + w2;
        float o = (x1 * w1 + x2 * w2) / w;
        acc += w * (TS_TEX(Source, uv + texel * o) + TS_TEX(Source, uv - texel * o));
        wsum += 2.0 * w;
    }
    TS_FRAG_COLOR = acc / wsum;
}
#endif
