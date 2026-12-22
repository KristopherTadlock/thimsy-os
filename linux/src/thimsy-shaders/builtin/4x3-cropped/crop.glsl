// SPDX-License-Identifier: MIT
// Thimsy OS global shader: 4:3 Cropped (4x3-cropped), pass 0 of 1: the fallback only.
// Android source: include/renderengine/ThimsySurfaceFilter.h (gammaCropScale) and
//   skia/filters/ThimsySurfaceScaler.cpp, the Thimsy patch series (patches/thimsy/series).
// Port status: exact for Android's Sharpen Pixels off (plain bilinear), and the fallback only. The
//   hook draws 4:3 and 8:7 Cropped through the pixel grid's Pass C on every path (S1, S2 and GLES 2;
//   libthimsy-shade's grid_gl.c, CU-GRID-1 and CU-GRID-2): plain bilinear at gammaCropScale's size
//   with Sharpen Pixels off, as Android. This bundle runs only where that pass's program cannot be
//   built: the old format-1 sharp bilinear kernel is retired (Android's off is plain bilinear, OA-78). Its geometry is
//   the runner's projection (ts_crop_uniforms_make), which is gammaCropScale's on 720x720 and 1080p
//   outputs; on a 640x480 output it zooms 1.25 times where gammaCropScale zooms 10/9 (CU-GRID-3).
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
uniform vec4 uTexClamp;       // the game area in texels, inset by half a texel
TS_VARY vec2 vLogical;

void main() {
    vec2 p = vLogical;
    // Black around the projection (SkiaRenderEngine draws the display clip black first).
    if (p.x < uDst.x || p.y < uDst.y || p.x >= uDst.z || p.y >= uDst.w) {
        TS_FRAG_COLOR = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    // Plain bilinear, as Android draws the crop with Sharpen Pixels off.
    vec2 t = clamp((uDisplayToTexel * vec3(p, 1.0)).xy, uTexClamp.xy, uTexClamp.zw);
    TS_FRAG_COLOR = vec4(TS_TEX(Original, (uOriginalFromLogical * vec3(t, 1.0)).xy).rgb, 1.0);
}
#endif
