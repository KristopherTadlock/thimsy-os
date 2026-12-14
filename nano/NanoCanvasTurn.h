/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// A canvas Nano draws turned (ORIENT, W40-D4a; DECISIONS.md CU-W40-D4-1): a layer whose pixels reach
// the screen at a quarter turn, as the Linux overlay's do (the plane hook shows its buffers at the
// game's mode, the panel's own, so a 480x640 portrait panel gets a 480x640 canvas). Nano lays the
// Quick Menu out on the turned size, landscape, and draws it turned into the canvas, as the
// DRM-direct home draws its panel (drmBuildInstallMatrix). The arithmetic is here, shared by the
// render paths (NanoMenuDrm.cpp, the host's DrmHost.cpp) and the tests.

#pragma once

namespace android {
namespace canvasturn {

// A turn in degrees as 0, 90, 180 or 270; anything else is no turn.
inline int normalized(int deg) {
    const int d = ((deg % 360) + 360) % 360;
    return (d % 90) == 0 ? d : 0;
}

// The layout's size on a canvas turned by deg: 90 and 270 swap the sides.
inline void layoutSize(int deg, int canvasW, int canvasH, int* w, int* h) {
    const int d = normalized(deg);
    const bool swap = d == 90 || d == 270;
    *w = swap ? canvasH : canvasW;
    *h = swap ? canvasW : canvasH;
}

// The matrix a turned canvas is drawn with, from the DRM-direct home's install matrix for the same
// turn (column-major mat2, drmBuildInstallMatrix): that matrix writes a frame the scanout reads top
// row first, so it holds a y-flip, where a canvas shows upright as a GL frame does (the Linux plane
// copies it into the menu buffer upside down, OverlayPlaneEgl.cpp finish). So the same matrix less that flip:
// row 1 negated. The picture on the panel is then the home's.
inline void canvasMatrix(const float install[4], float out[4]) {
    out[0] = install[0];
    out[1] = -install[1];
    out[2] = install[2];
    out[3] = -install[3];
}

// The fragment-space turn the full-screen effects sample with on a turned canvas (NanoMenuEffects.cpp):
// 90 and 270 swap X and Y, as on the DRM-direct home.
inline bool swapsAxes(int deg) {
    const int d = normalized(deg);
    return d == 90 || d == 270;
}

}  // namespace canvasturn
}  // namespace android
