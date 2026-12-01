// SPDX-License-Identifier: Apache-2.0
// Thimsy OS global shader: Blur Fill (blur-fill), pass 0 of 4.
// Android source: GammaOS base renderengine, frameworks/native/libs/renderengine/skia/filters/
//   GammaBlurFill.cpp (GammaBlurFill::apply: the blur surface of round(w * res_scale) by
//   round(h * res_scale), drawn from the frame with drawImageRect and kLinear sampling), at
//   https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14/blob/0bc531e2d64698316f28cedc8992ffa0e44f1a76/frameworks/native/libs/renderengine/skia/filters/GammaBlurFill.cpp
//   (commit 0bc531e2d64698316f28cedc8992ffa0e44f1a76; blob 4f89d06d). Apache License 2.0 (AOSP's
//   frameworks/native; the file carries no header of its own).
// Port status: EXACT. The whole frame is resampled bilinearly, unblurred, into the blur buffer,
//   whose size the manifest sets to the viewport times blurfill.res_scale (rounded, at least 1, as
//   apply() sizes it). The blur Android draws through SkImageFilters::Blur follows in passes 1 and 2.
//
// The buffer is in the picture's orientation: the blur is the same along both axes, so its result
// does not depend on the buffer's orientation, and the composite samples it through
// uLogicalFromPanel.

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

void main() {
    TS_FRAG_COLOR = TS_TEX(Original, (uOriginalFromLogical * vec3(vLogical, 1.0)).xy);
}
#endif
