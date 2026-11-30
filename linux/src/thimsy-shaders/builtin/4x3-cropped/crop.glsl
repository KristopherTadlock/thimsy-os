// SPDX-License-Identifier: MIT
// Thimsy OS global shader: 4:3 Cropped (4x3-cropped), pass 0 of 1.
// Android source: frameworks/native/libs/renderengine/skia/filters/ThimsySurfaceScaler.cpp (kSkSL,
//   the sharp bilinear kernel) and include/renderengine/ThimsySurfaceFilter.h (gammaCropProjection),
//   patches/thimsy/0001-thimsy.patch.
// Port status: exact. The kernel is the SkSL line for line; the projection and its uniforms are
//   computed on the CPU by ts_crop_uniforms_make (libthimsy-shade/src/core/geometry.c), the port of
//   ThimsySurfaceScaler::make with the picture being the whole logical frame (global-shaders.md 4.3).
//
// Coordinates: vLogical is the output pixel in logical display pixels (the picture's orientation);
// uDisplayToTexel maps it to picture texels, which are logical pixels of the game's frame; the game
// texture is sampled through uOriginalFromLogical, which carries the panel's rotation.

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
uniform vec4 uDst;            // the visible projection on the display: x0, y0, x1, y1
uniform mat3 uDisplayToTexel; // display pixels to picture texels
uniform vec2 uScale;          // display pixels per texel, at least 1
uniform vec4 uTexClamp;       // the game area in texels, inset by half a texel
TS_VARY vec2 vLogical;

void main() {
    vec2 p = vLogical;
    // Black around the projection (SkiaRenderEngine draws the display clip black first).
    if (p.x < uDst.x || p.y < uDst.y || p.x >= uDst.z || p.y >= uDst.w) {
        TS_FRAG_COLOR = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    // Sharp bilinear: texel centres sit on integers in c. Each texel is held flat and neighbours
    // are blended only across the one display pixel that straddles their shared edge. At scale 1
    // this is plain bilinear, which is also the minification policy.
    vec2 c = (uDisplayToTexel * vec3(p, 1.0)).xy - 0.5;
    vec2 i = floor(c);
    vec2 f = clamp((c - i - 0.5) * uScale + 0.5, 0.0, 1.0);
    vec2 t = clamp(i + f + 0.5, uTexClamp.xy, uTexClamp.zw);
    TS_FRAG_COLOR = vec4(TS_TEX(Original, (uOriginalFromLogical * vec3(t, 1.0)).xy).rgb, 1.0);
}
#endif
