// SPDX-License-Identifier: MIT
// Thimsy OS global shader: Blur Fill (blur-fill), pass 4 of 7: the edge band blurred along x.
// Android source: GammaOS base renderengine, the Blur Fill filter under
//   frameworks/native/libs/renderengine/skia/filters/ (driven from SkiaRenderEngine.cpp's global
//   post-process; labelled experimental in ShaderControl, patches/thimsy/0001-thimsy.patch).
// Port status: PROVISIONAL (global-shaders.md 0 and 4.5, phase SH0). The parameters are exact
//   (Nano's kBlurParams and blurfill.orientation); the chain is the Linux design of 4.5, on the GPU
//   with no readback, and is replaced or confirmed from the base code in SH0.

// Step 3 of 4.5. At blurfill.res_scale of the output. Only the band inside the picture that the
// fill reads (edge_px plus the blur's reach) is computed; every other texel is written black, so a
// picture that fills the frame costs only the detection passes. Taps stay inside the picture, so
// no bar black bleeds into the band.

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
uniform sampler2D PassOutput3;
uniform vec2 uLogicalSize;
uniform float uSigma;       // blurfill.sigma, logical pixels
uniform float uBlurScale;   // blurfill.blur_scale
uniform float uEdgePx;      // blurfill.edge_px
uniform float uOrientation; // blurfill.orientation: 0 auto, 1 vertical, 2 horizontal
TS_VARY vec2 vLogical;

// The picture's rectangle in use (pass 3's texel 0), normalized x0, y0, x1, y1.
vec4 picture_rect() {
    return TS_TEX(PassOutput3, vec2(1.0 / 6.0, 0.5));
}

// Which bars are filled: 0 none, 1 the bars at the sides, 2 the bars above and below.
// Orientation auto fills the larger pair; vertical, above and below; horizontal, the sides.
float bars_mode(vec4 r, float orientation) {
    if (!(r.z > r.x && r.w > r.y)) return 0.0;
    float side = r.x + (1.0 - r.z);
    float top = r.y + (1.0 - r.w);
    if (orientation > 1.5) return side > 0.01 ? 1.0 : 0.0;
    if (orientation > 0.5) return top > 0.01 ? 2.0 : 0.0;
    if (side <= 0.01 && top <= 0.01) return 0.0;
    return side >= top ? 1.0 : 2.0;
}

vec3 src(vec2 l, vec4 R) {
    vec2 c = clamp(l, R.xy + 0.5, R.zw - 0.5);
    return TS_TEX(Original, (uOriginalFromLogical * vec3(c, 1.0)).xy).rgb;
}

void main() {
    vec4 r = picture_rect();
    float mode = bars_mode(r, uOrientation);
    vec4 R = r * uLogicalSize.xyxy;
    float sigma = max(uSigma * uBlurScale, 0.1);
    float reach = uEdgePx + 3.0 * sigma;
    vec2 l = vLogical;
    bool need = false;
    if (mode == 1.0) need = l.x < R.x + reach || l.x > R.z - reach;
    if (mode == 2.0) need = l.y < R.y + reach || l.y > R.w - reach;
    if (!need) {
        TS_FRAG_COLOR = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    float tap = max(1.0, sigma / 8.0);
    vec3 sum = src(l, R);
    float wsum = 1.0;
    for (int i = 1; i <= 24; i++) {
        float x = float(i) * tap;
        if (x > 3.0 * sigma) break;
        float wt = exp(-0.5 * x * x / (sigma * sigma));
        sum += wt * (src(l + vec2(x, 0.0), R) + src(l - vec2(x, 0.0), R));
        wsum += 2.0 * wt;
    }
    TS_FRAG_COLOR = vec4(sum / wsum, 1.0);
}
#endif
