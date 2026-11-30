// SPDX-License-Identifier: MIT
// Thimsy OS global shader: Blur Fill (blur-fill), pass 6 of 7: the picture, with the bars filled.
// Android source: GammaOS base renderengine, the Blur Fill filter under
//   frameworks/native/libs/renderengine/skia/filters/ (driven from SkiaRenderEngine.cpp's global
//   post-process; labelled experimental in ShaderControl, patches/thimsy/0001-thimsy.patch).
// Port status: PROVISIONAL (global-shaders.md 0 and 4.5, phase SH0). The parameters are exact
//   (Nano's kBlurParams and blurfill.orientation); the chain is the Linux design of 4.5, on the GPU
//   with no readback, and is replaced or confirmed from the base code in SH0.

// Step 4 of 4.5. Inside the rectangle the picture is untouched. In a filled bar, the blurred band
// (edge_px wide, inside the picture's edge) is stretched outward to the screen's edge, blended into
// the picture's edge column over feather_px, and mixed over what the game drew there by strength.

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
uniform sampler2D PassOutput5;
uniform vec2 uLogicalSize;
uniform float uEdgePx;      // blurfill.edge_px
uniform float uFeatherPx;   // blurfill.feather_px
uniform float uStrength;    // blurfill.strength
uniform float uOrientation; // blurfill.orientation
TS_VARY vec2 vLogical;

// The picture's rectangle in use (pass 3's texel 0), normalized x0, y0, x1, y1.
vec4 picture_rect() {
    return TS_TEX(PassOutput3, vec2(1.0 / 6.0, 0.5));
}

// As in blur_h.glsl.
float bars_mode(vec4 r, float orientation) {
    if (!(r.z > r.x && r.w > r.y)) return 0.0;
    float side = r.x + (1.0 - r.z);
    float top = r.y + (1.0 - r.w);
    if (orientation > 1.5) return side > 0.01 ? 1.0 : 0.0;
    if (orientation > 0.5) return top > 0.01 ? 2.0 : 0.0;
    if (side <= 0.01 && top <= 0.01) return 0.0;
    return side >= top ? 1.0 : 2.0;
}

vec3 src(vec2 l) {
    return TS_TEX(Original, (uOriginalFromLogical * vec3(l, 1.0)).xy).rgb;
}

void main() {
    vec2 size = uLogicalSize;
    vec2 l = vLogical;
    vec4 r = picture_rect();
    float mode = bars_mode(r, uOrientation);
    vec4 R = r * size.xyxy;
    vec3 pic = src(l);
    bool in_x = l.x >= R.x && l.x < R.z;
    bool in_y = l.y >= R.y && l.y < R.w;
    // Outside the bars this mode fills (or with no bars): the frame as the game drew it.
    if (mode == 0.0 || (mode == 1.0 && in_x) || (mode == 2.0 && in_y)) {
        TS_FRAG_COLOR = vec4(pic, 1.0);
        return;
    }
    vec2 at;
    vec2 edge_at;
    float dist;
    if (mode == 1.0) {
        float y = clamp(l.y, R.y + 0.5, R.w - 0.5);
        if (l.x < R.x) {
            float t = (R.x - l.x) / max(R.x, 1.0);
            at = vec2(min(R.x + t * uEdgePx, R.z - 0.5), y);
            edge_at = vec2(R.x + 0.5, y);
            dist = R.x - l.x;
        } else {
            float t = (l.x - R.z) / max(size.x - R.z, 1.0);
            at = vec2(max(R.z - t * uEdgePx, R.x + 0.5), y);
            edge_at = vec2(R.z - 0.5, y);
            dist = l.x - R.z;
        }
    } else {
        float x = clamp(l.x, R.x + 0.5, R.z - 0.5);
        if (l.y < R.y) {
            float t = (R.y - l.y) / max(R.y, 1.0);
            at = vec2(x, min(R.y + t * uEdgePx, R.w - 0.5));
            edge_at = vec2(x, R.y + 0.5);
            dist = R.y - l.y;
        } else {
            float t = (l.y - R.w) / max(size.y - R.w, 1.0);
            at = vec2(x, max(R.w - t * uEdgePx, R.y + 0.5));
            edge_at = vec2(x, R.w - 0.5);
            dist = l.y - R.w;
        }
    }
    vec3 blurred = TS_TEX(PassOutput5, at / size).rgb;
    float k = uFeatherPx > 0.0 ? smoothstep(0.0, 1.0, dist / uFeatherPx) : 1.0;
    vec3 fill = mix(src(edge_at), blurred, k);
    TS_FRAG_COLOR = vec4(mix(pic, fill, uStrength), 1.0);
}
#endif
