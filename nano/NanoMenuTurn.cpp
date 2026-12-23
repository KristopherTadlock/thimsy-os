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

// The turn of what Nano draws into: the panel's own, the Screen Orientation row's, the panel's flips and the
// matrix and viewport they make. Every build has it. It was part of NanoMenuDrm.cpp, and the host had a copy;
// AL-05 moved it here without changing it, as the Android app has the turn but not the display code.
#define LOG_TAG "GammaOSNano"

#include "NanoCanvasTurn.h"
#include "NanoMenuDrm.h"

namespace android {

int sDrmRotationDeg = 0;
int sDrmHomeTurnDeg = 0;   // the Screen Orientation row's turn of the home (NanoMenuDrm.h; ORIENT W40-D4b)
int drmContentTurnDeg() { return android::canvasturn::contentTurn(sDrmRotationDeg, sDrmHomeTurnDeg); }
bool sDrmGlRotation = false;
bool sDrmYFlipForPrime = false;
bool sDrmFlipH = false;
bool sDrmFlipV = false;
float sDrmRotMat[4] = {1.0f, 0.0f, 0.0f, 1.0f}; // identity

// Reproduce the logical->panel "install" matrix that NanoMenu::initShaders()
// computes from the DRM orientation + flip props, for callers that draw
// DRM-direct but never construct a NanoMenu (the drastic single-panel
// composite). The arithmetic is canvasturn::installMatrix: the rotated cases bake the GL y-up
// correction into the matrix, the 0-degree case applies the same PRIME Y-flip that
// drmSetupZeroCopy does, and the user flips negate row 0 (H) / row 1 (V).
void drmBuildInstallMatrix(float out[4], int degrees) {
    // degrees < 0 means "use the panel install orientation". A caller can pass
    // an effective rotation (install + a user Display Rotation) so the whole
    // single-panel output can be turned for portrait play.
    android::canvasturn::installMatrix((degrees < 0) ? sDrmRotationDeg : degrees, sDrmRotationDeg,
                                       sDrmFlipH, sDrmFlipV, out);
}

// GammaOS hardware rotation key (force-SF home): nano's own SurfaceFlinger layer is NOT turned
// by the WMS display rotation (WMS rotates app windows, not nano's raw layer), and on a square
// panel the logical size never changes so overlayUpdateSurfaceSize's re-land path doesn't run.
// So rotate nano's OWN rendering to follow the logical display rotation. touchMapRaw already
// un-rotates touch by the same mOverlayRotation, so render + touch stay in lockstep. rot is the
// ui::Rotation from the display state: 0..3 = 0/90/180/270. Pure rotation - no PRIME Y-flip (the
// SF window path is not the AHB scanout path). Only meaningful when nano is NOT DRM-direct.
void nanoSetOverlayRenderRotation(int rot) {
    if (sDrmActive) return;   // DRM-direct home bakes rotation into the install matrix already
    android::canvasturn::rotationMatrix((rot & 3) * 90, sDrmRotMat);
    sDrmGlRotation = (rot & 3) != 0;
}

// A canvas Nano draws turned (NanoCanvasTurn.h, ORIENT W40-D4a).
static int sCanvasPanelDeg = 0;      // the panel's rotation
static int sCanvasHomeTurnDeg = 0;   // the Screen Orientation row's turn, as sDrmHomeTurnDeg is the home's
static int sCanvasW = 0;             // 0: no canvas of Nano's own
static int sCanvasH = 0;

void nanoSetCanvasTurn(int panelDeg, int homeTurnDeg, int canvasW, int canvasH) {
    if (sDrmActive) return;   // the DRM-direct home turns by its install matrix already
    sCanvasPanelDeg = android::canvasturn::normalized(panelDeg);
    sCanvasHomeTurnDeg = android::canvasturn::normalized(homeTurnDeg);
    sCanvasW = canvasW;
    sCanvasH = canvasH;
    // The scissors key off sDrmGlRotation too, so a flip alone sets it as a turn does.
    if (android::canvasturn::canvasMatrixFor(sCanvasPanelDeg, sCanvasHomeTurnDeg, sDrmFlipH, sDrmFlipV,
                                             sDrmRotMat))
        sDrmGlRotation = true;
}

bool nanoCanvasOwn() { return !sDrmActive && sCanvasW > 0; }

int nanoTargetTurnDeg() {
    return sDrmActive ? drmContentTurnDeg()
                      : android::canvasturn::contentTurn(sCanvasPanelDeg, sCanvasHomeTurnDeg);
}

int nanoTargetHomeTurnDeg() { return sDrmActive ? sDrmHomeTurnDeg : sCanvasHomeTurnDeg; }

bool nanoTargetEffectHalfTurn() {
    return sDrmActive ? android::canvasturn::effectHalfTurnForHomeTurn(
                                sDrmRotationDeg, sDrmHomeTurnDeg, sDrmYFlipForPrime, sDrmFlipH, sDrmFlipV)
                      : android::canvasturn::effectHalfTurnForCanvas(sCanvasPanelDeg, sCanvasHomeTurnDeg,
                                                                     sDrmFlipH, sDrmFlipV);
}

static bool canvasTurned() { return sCanvasPanelDeg != 0 || sCanvasHomeTurnDeg != 0; }

bool nanoTargetTurned() { return (sDrmActive && sDrmGlRotation) || canvasTurned(); }

void nanoTargetViewport(int logicalW, int logicalH) {
    if (sDrmGlRotation && sDrmZeroCopy) {
        glViewport(0, 0, sAhbTarget.w, sAhbTarget.h);
    } else if (canvasTurned() && sCanvasW > 0 && sCanvasH > 0) {
        glViewport(0, 0, sCanvasW, sCanvasH);
    } else {
        glViewport(0, 0, logicalW, logicalH);
    }
}

}  // namespace android
