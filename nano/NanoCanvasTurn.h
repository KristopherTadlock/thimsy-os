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
// DRM-direct home draws its panel (installMatrix, turnedFirst), the panel's flip correction included
// (persist.gammaos.nano.drm_flip_h/_v, read by the home's splash and by the overlay's startScanout).
// The arithmetic is here, shared by the render paths (NanoMenuDrm.cpp, NanoMenuShaders.cpp, the
// host's DrmHost.cpp, Linux's SecondScreen.cpp) and the tests.

#pragma once

#include <string>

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

// A turn's rotation matrix (column-major mat2), what every matrix below starts from: 90 maps NDC
// (x, y) to (y, -x).
inline void rotationMatrix(int deg, float out[4]) {
    switch (normalized(deg)) {
    case 90:  out[0] =  0.0f; out[1] = -1.0f; out[2] =  1.0f; out[3] =  0.0f; break;
    case 180: out[0] = -1.0f; out[1] =  0.0f; out[2] =  0.0f; out[3] = -1.0f; break;
    case 270: out[0] =  0.0f; out[1] =  1.0f; out[2] = -1.0f; out[3] =  0.0f; break;
    default:  out[0] =  1.0f; out[1] =  0.0f; out[2] =  0.0f; out[3] =  1.0f; break;
    }
}

// The panel's flip correction on a column-major mat2, composed on the left as initShaders and
// drmBuildInstallMatrix do: flip_h mirrors left and right (row 0 negated), flip_v top and bottom
// (row 1 negated).
inline void applyPanelFlips(float m[4], bool flipH, bool flipV) {
    if (flipH) { m[0] = -m[0]; m[2] = -m[2]; }
    if (flipV) { m[1] = -m[1]; m[3] = -m[3]; }
}

// The DRM-direct home's logical-to-panel matrix for a picture turned by deg on a panel installed at
// installDeg (drmBuildInstallMatrix). The PRIME scanout y-flip is a property of the panel's
// physical install, not of the turn: a panel installed at 0 and drawn at 0 takes it. A rotated
// panel turned to an effective 0 by a user's Display Rotation must not, or that one orientation comes
// out mirrored while every other one is right.
inline void installMatrix(int deg, int installDeg, bool flipH, bool flipV, float out[4]) {
    rotationMatrix(deg, out);
    if (normalized(deg) == 0 && normalized(installDeg) == 0) { out[1] = -out[1]; out[3] = -out[3]; }
    applyPanelFlips(out, flipH, flipV);
}

// The home's matrix with the Screen Orientation turn (W40-D4b): the logical picture is turned by deg
// first, then mapped to the panel by `panel`, the home's own matrix (install, PRIME Y-flip and the
// user flips, as each device has it). out = panel * R(deg); out may be panel.
inline void turnedFirst(const float panel[4], int deg, float out[4]) {
    float r[4];
    rotationMatrix(deg, r);
    const float m[4] = { panel[0], panel[1], panel[2], panel[3] };
    out[0] = m[0] * r[0] + m[2] * r[1];
    out[1] = m[1] * r[0] + m[3] * r[1];
    out[2] = m[0] * r[2] + m[2] * r[3];
    out[3] = m[1] * r[2] + m[3] * r[3];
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

// Whether a canvas takes a matrix at all: the panel's turn, the Screen Orientation row's (even where
// the two add up to none: the home draws that with a matrix too), or a panel flip alone (the home forces
// its matrix path for a flip at a 0-degree install). With none of them it keeps the identity it has
// always drawn with, and no matrix path (sDrmGlRotation).
inline bool takesCanvasMatrix(int panelDeg, int homeTurnDeg, bool flipH, bool flipV) {
    return normalized(panelDeg) != 0 || normalized(homeTurnDeg) != 0 || flipH || flipV;
}

// The matrix of a canvas over a panel turned by panelDeg, the Screen Orientation row turning Nano by
// homeTurnDeg on top (CU-GROUP-W40-7): the home's own order, the turn first and then the panel's
// install matrix with its flips, so the picture is the home's at every pair of turns. One matrix for the
// two turns added up is not that: a flip mirrors the panel's axes, not the turned picture's, and
// 90 + 270 is not a panel installed at 0. False, and out left alone, when it takes none.
inline bool canvasMatrixFor(int panelDeg, int homeTurnDeg, bool flipH, bool flipV, float out[4]) {
    if (!takesCanvasMatrix(panelDeg, homeTurnDeg, flipH, flipV)) return false;
    float home[4];
    installMatrix(panelDeg, panelDeg, flipH, flipV, home);
    turnedFirst(home, homeTurnDeg, home);
    canvasMatrix(home, out);
    return true;
}

// A panel flip key's value (persist.gammaos.nano.drm_flip_h/_v): on when it starts with 1, t, T, y
// or Y, as drmEarlySplash has always read it; anything else (unset included) is off.
inline bool panelFlipOn(const std::string& value) {
    return !value.empty() && (value[0] == '1' || value[0] == 't' || value[0] == 'T' ||
                              value[0] == 'y' || value[0] == 'Y');
}

// The fragment-space turn the full-screen effects sample with on a turned canvas (NanoMenuEffects.cpp):
// 90 and 270 swap X and Y, as on the DRM-direct home.
inline bool swapsAxes(int deg) {
    const int d = normalized(deg);
    return d == 90 || d == 270;
}

// The other half of that fragment-space turn (NanoMenuEffects.cpp): coordSwap alone samples a
// quarter turn the other way, so a 90-degree turn needs the half turn (both axis flips) on top of
// the swap, and a 180-degree turn is the half turn alone; 0 and 270 need neither. This is the
// force-SurfaceFlinger branch's table, device-verified there.
inline bool effectHalfTurn(int deg) {
    const int d = normalized(deg);
    return d == 90 || d == 180;
}

// The half turn a turned DRM-direct home adds (CU-W40-D4-5), on top of the swap, which already
// follows the content turn (install + home turn). With no home turn there is none: the install
// angle's fragment turn stays nano-144's, swap alone, PRIME and user flips XORed in as before.
// A home turn must leave the sampling at each logical point what the unturned home gave it, and
// the panel matrix the home turn is composed with (turnedFirst) reverses the turn's sense
// whenever it is a reflection or the swap already transposes the axes: a quarter-turned install
// (the swap), an odd number of user panel flips, and the PRIME Y-flip, which the matrix carries
// only at a 0-degree install (drmBuildInstallMatrix; at a turned install it is in the shader's
// uYFlip alone, the same at every home turn, so it cancels). Each of those reverses which
// quarter turn of the home needs the half turn; a half-turned home always does. So on a
// landscape panel on the zero-copy path (install 0, PRIME flip) the half turn is at home turns
// 180 and 270, not the force-SurfaceFlinger table's 90 and 180.
inline bool effectHalfTurnForHomeTurn(int installDeg, int homeTurnDeg, bool primeYFlip,
                                      bool flipH, bool flipV) {
    const int install = normalized(installDeg);
    const int home = normalized(homeTurnDeg);
    if (home == 0) return false;
    const bool reversed = swapsAxes(install) ^ flipH ^ flipV ^ (primeYFlip && install == 0);
    return effectHalfTurn(reversed ? -home : home);
}

// The same for a canvas (canvasMatrixFor; CU-GROUP-W40-7). Its matrix is the home's with the scanout
// y-flip taken out of the 0-degree install's and so put into every other's (canvasMatrix), and no
// uYFlip goes with it: here a turned panel is what reverses the sense.
inline bool effectHalfTurnForCanvas(int panelDeg, int homeTurnDeg, bool flipH, bool flipV) {
    const int panel = normalized(panelDeg);
    const int home = normalized(homeTurnDeg);
    if (home == 0) return false;
    const bool reversed = swapsAxes(panel) ^ flipH ^ flipV ^ (panel != 0);
    return effectHalfTurn(reversed ? -home : home);
}

// The full-screen effects' whole fragment-space sampling, read from the matrix the picture is drawn with
// (a signed permutation of the axes): the shader samples (x, y), or (y, 1 - x) with the swap, and then
// mirrors each axis. It gives every logical point the same colour whatever the panel's install, the
// Screen Orientation turn and the flips are, where the tables above leave a turned install as nano-144
// has it. A platform that sets sDrmSampleByMatrix uses this one (Linux, CU-ARCD-1).
struct EffectSampling { bool swap, xFlip, yFlip; };
inline EffectSampling effectSamplingFor(const float m[4]) {
    if (m[0] == 0.0f && m[3] == 0.0f) return EffectSampling{true, m[1] < 0.0f, m[2] > 0.0f};
    return EffectSampling{false, m[0] < 0.0f, m[3] < 0.0f};
}

// The home's Screen Orientation row (persist.gammaos.nano.orientation; ORIENT W40-D4b, D-6a) as the
// turn added to the panel's own: the turns Android's WindowManager gives a display whose natural
// orientation is landscape (DisplayRotation: landscape 0, seascape 180, portrait 270, upside-down
// portrait 90; ui::Rotation, the same sense as the install rotation). "auto" and anything else is
// landscape: a platform that turns the home by its accelerometer does it elsewhere.
inline int homeTurnFor(const std::string& token) {
    if (token == "rev_landscape") return 180;
    if (token == "portrait") return 270;
    if (token == "rev_portrait") return 90;
    return 0;
}

// The turn the home draws with: the panel's install rotation and the user's turn on top.
inline int contentTurn(int installDeg, int homeTurnDeg) {
    return normalized(normalized(installDeg) + normalized(homeTurnDeg));
}

// The video port of the one panel the DRM-direct home half-turns for its mount (drmSetupZeroCopy;
// NanoMenuDrm.h sDrmPanelMountTurnHook). The firmware's is always port 1 (turnOf null: it reads
// persist.gsf.rot.1). A platform that names the mount turns itself may name another port: the lowest of
// ports 0 to 3 its hook gives a turn for, port 1 when it gives none. *named, when given, takes how
// many ports it names (with more than one, only that lowest port's turn is drawn).
inline int mountTurnedPort(int (*turnOf)(int port), int* named = nullptr) {
    int port = 1, count = 0;
    if (turnOf) {
        for (int p = 3; p >= 0; p--) {
            if (turnOf(p) != 0) {
                port = p;
                count++;
            }
        }
    }
    if (named) *named = count;
    return port;
}

}  // namespace canvasturn
}  // namespace android
