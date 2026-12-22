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

// nano/NanoCanvasTurn.h: a canvas Nano draws turned, the Linux overlay over a portrait panel
// (ORIENT, W40-D4a), and the panel's flip correction on it (drm_flip_h/_v).

#include "NanoCanvasTurn.h"

#include <gtest/gtest.h>

namespace ct = android::canvasturn;

namespace {

// drmBuildInstallMatrix's cases (NanoMenuDrm.cpp): the rotated cases, the 0-degree install's PRIME
// y-flip, and the panel's flips on top (applyPanelFlips, as drmBuildInstallMatrix composes them).
void install(int deg, float out[4], bool flipH = false, bool flipV = false) {
    switch (deg) {
        case 90:  out[0] = 0.0f;  out[1] = -1.0f; out[2] = 1.0f;  out[3] = 0.0f;  break;
        case 180: out[0] = -1.0f; out[1] = 0.0f;  out[2] = 0.0f;  out[3] = -1.0f; break;
        case 270: out[0] = 0.0f;  out[1] = 1.0f;  out[2] = -1.0f; out[3] = 0.0f;  break;
        default:  out[0] = 1.0f;  out[1] = -0.0f; out[2] = 0.0f;  out[3] = -1.0f; break;
    }
    ct::applyPanelFlips(out, flipH, flipV);
}

struct Ndc {
    float x, y;
};

// A column-major mat2 on a point, as the vertex shaders apply uRotation.
Ndc times(const float m[4], Ndc p) { return {m[0] * p.x + m[2] * p.y, m[1] * p.x + m[3] * p.y}; }

// The plane's copy into the menu buffer (OverlayPlaneEgl.cpp finish): upside down.
Ndc copied(Ndc p) { return {p.x, -p.y}; }

}  // namespace

TEST(CanvasTurn, Normalized) {
    EXPECT_EQ(ct::normalized(0), 0);
    EXPECT_EQ(ct::normalized(90), 90);
    EXPECT_EQ(ct::normalized(180), 180);
    EXPECT_EQ(ct::normalized(270), 270);
    EXPECT_EQ(ct::normalized(360), 0);
    EXPECT_EQ(ct::normalized(-90), 270);
    EXPECT_EQ(ct::normalized(45), 0);
    EXPECT_EQ(ct::normalized(450), 90);
}

TEST(CanvasTurn, LayoutSizeIsLandscapeOnAPortraitCanvas) {
    int w = 0, h = 0;
    ct::layoutSize(90, 480, 640, &w, &h);
    EXPECT_EQ(w, 640);
    EXPECT_EQ(h, 480);
    ct::layoutSize(270, 480, 640, &w, &h);
    EXPECT_EQ(w, 640);
    EXPECT_EQ(h, 480);
    ct::layoutSize(180, 640, 480, &w, &h);
    EXPECT_EQ(w, 640);
    EXPECT_EQ(h, 480);
    ct::layoutSize(0, 1920, 1080, &w, &h);  // a TV: never turned
    EXPECT_EQ(w, 1920);
    EXPECT_EQ(h, 1080);
    ct::layoutSize(33, 480, 640, &w, &h);  // not a turn
    EXPECT_EQ(w, 480);
    EXPECT_EQ(h, 640);
}

// The point of the matrix: after the plane's upside-down copy, every point lands in the menu buffer
// where the DRM-direct home puts it on the same panel, so the Quick Menu over a game on the panel
// faces the way the home does.
TEST(CanvasTurn, TheCopiedCanvasIsTheHomesPicture) {
    const Ndc points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {-0.5f, 0.75f}, {0.25f, -1.0f}};
    for (int deg : {0, 90, 180, 270}) {
        float home[4], canvas[4];
        install(deg, home);
        ct::canvasMatrix(home, canvas);
        for (const Ndc& p : points) {
            const Ndc a = times(home, p);
            const Ndc b = copied(times(canvas, p));
            EXPECT_FLOAT_EQ(a.x, b.x) << deg;
            EXPECT_FLOAT_EQ(a.y, b.y) << deg;
        }
    }
}

// The flip keys as drmEarlySplash reads them (drmReadFlipProps): 1, t, T, y, Y on; the rest off.
TEST(CanvasTurn, PanelFlipOnReadsTheKeysAsTheSplashDoes) {
    EXPECT_TRUE(ct::panelFlipOn("1"));
    EXPECT_TRUE(ct::panelFlipOn("true"));
    EXPECT_TRUE(ct::panelFlipOn("T"));
    EXPECT_TRUE(ct::panelFlipOn("yes"));
    EXPECT_TRUE(ct::panelFlipOn("Y"));
    EXPECT_FALSE(ct::panelFlipOn("0"));
    EXPECT_FALSE(ct::panelFlipOn(""));
    EXPECT_FALSE(ct::panelFlipOn("false"));
    EXPECT_FALSE(ct::panelFlipOn("on"));
}

// A flip mirrors its row of the matrix (initShaders' and drmBuildInstallMatrix's composition).
TEST(CanvasTurn, ApplyPanelFlipsMirrorsEachRow) {
    float m[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    ct::applyPanelFlips(m, false, false);
    EXPECT_FLOAT_EQ(m[0], 1.0f);
    EXPECT_FLOAT_EQ(m[3], 4.0f);
    ct::applyPanelFlips(m, true, false);
    EXPECT_FLOAT_EQ(m[0], -1.0f);
    EXPECT_FLOAT_EQ(m[1], 2.0f);
    EXPECT_FLOAT_EQ(m[2], -3.0f);
    EXPECT_FLOAT_EQ(m[3], 4.0f);
    ct::applyPanelFlips(m, false, true);
    EXPECT_FLOAT_EQ(m[0], -1.0f);
    EXPECT_FLOAT_EQ(m[1], -2.0f);
    EXPECT_FLOAT_EQ(m[2], -3.0f);
    EXPECT_FLOAT_EQ(m[3], -4.0f);
}

// With a flip set, the copied canvas is still the home's picture point for point, at every turn:
// the overlay over a game faces and mirrors the way the home does.
TEST(CanvasTurn, TheCopiedCanvasIsTheHomesPictureWithFlips) {
    const Ndc points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {-0.5f, 0.75f}, {0.25f, -1.0f}};
    for (int deg : {0, 90, 180, 270}) {
        for (bool flipH : {false, true}) {
            for (bool flipV : {false, true}) {
                float home[4], canvas[4];
                install(deg, home, flipH, flipV);
                ct::canvasMatrix(home, canvas);
                for (const Ndc& p : points) {
                    const Ndc a = times(home, p);
                    const Ndc b = copied(times(canvas, p));
                    EXPECT_FLOAT_EQ(a.x, b.x) << deg << " h=" << flipH << " v=" << flipV;
                    EXPECT_FLOAT_EQ(a.y, b.y) << deg << " h=" << flipH << " v=" << flipV;
                }
            }
        }
    }
}

// nanoSetCanvasTurn leaves the identity only with neither a turn nor a flip.
TEST(CanvasTurn, AFlipAloneTakesTheMatrix) {
    EXPECT_FALSE(ct::takesCanvasMatrix(0, false, false));
    EXPECT_FALSE(ct::takesCanvasMatrix(360, false, false));
    EXPECT_FALSE(ct::takesCanvasMatrix(45, false, false));   // not a turn
    EXPECT_TRUE(ct::takesCanvasMatrix(0, true, false));
    EXPECT_TRUE(ct::takesCanvasMatrix(0, false, true));
    EXPECT_TRUE(ct::takesCanvasMatrix(90, false, false));
    EXPECT_TRUE(ct::takesCanvasMatrix(180, false, false));
    EXPECT_TRUE(ct::takesCanvasMatrix(270, true, true));
}

// A flip with no turn (a landscape panel that scans out mirrored): the canvas matrix is the mirror
// itself, so nanoSetCanvasTurn takes it instead of leaving the identity.
TEST(CanvasTurn, AFlipWithNoTurnIsTheMirror) {
    float home[4], canvas[4];
    install(0, home, true, false);
    ct::canvasMatrix(home, canvas);
    EXPECT_FLOAT_EQ(canvas[0], -1.0f);
    EXPECT_FLOAT_EQ(canvas[1], 0.0f);
    EXPECT_FLOAT_EQ(canvas[2], 0.0f);
    EXPECT_FLOAT_EQ(canvas[3], 1.0f);
    install(0, home, false, true);
    ct::canvasMatrix(home, canvas);
    EXPECT_FLOAT_EQ(canvas[0], 1.0f);
    EXPECT_FLOAT_EQ(canvas[1], 0.0f);
    EXPECT_FLOAT_EQ(canvas[2], 0.0f);
    EXPECT_FLOAT_EQ(canvas[3], -1.0f);
}

// At no turn the canvas matrix is the identity the overlay has always drawn with.
TEST(CanvasTurn, NoTurnIsTheIdentity) {
    float home[4], canvas[4];
    install(0, home);
    ct::canvasMatrix(home, canvas);
    EXPECT_FLOAT_EQ(canvas[0], 1.0f);
    EXPECT_FLOAT_EQ(canvas[1], 0.0f);
    EXPECT_FLOAT_EQ(canvas[2], 0.0f);
    EXPECT_FLOAT_EQ(canvas[3], 1.0f);
}

TEST(CanvasTurn, SwapsAxes) {
    EXPECT_FALSE(ct::swapsAxes(0));
    EXPECT_TRUE(ct::swapsAxes(90));
    EXPECT_FALSE(ct::swapsAxes(180));
    EXPECT_TRUE(ct::swapsAxes(270));
}

// The full-screen effects' half turn (CU-W40-D4-5). effectHalfTurn is the force-SurfaceFlinger
// branch's table (its q == 1 and q == 2). On the DRM-direct home the half turn is
// effectHalfTurnForHomeTurn's, and what it has to do is narrower than inverting the content
// turn: with no home turn the install angle's sampling is nano-144's own (swap alone, the PRIME
// and user flips XORed in), so a home turn must give every logical point the sampling the
// unturned home gave it. Modelled as renderEffect and the shader actually compose it: the panel
// matrix initShaders builds (the install rotation, the PRIME Y-flip only at a 0-degree install,
// the user flips negating its rows), turnedFirst with the home turn, gl_FragCoord of the vertex
// that matrix puts a logical point at, then the shader's swap by the content turn and its flips
// (uXFlip = flipH ^ half, uYFlip = prime ^ flipV ^ half).
TEST(CanvasTurn, EffectHalfTurnIsTheOtherHalfOfTheFragmentTurn) {
    EXPECT_FALSE(ct::effectHalfTurn(0));
    EXPECT_TRUE(ct::effectHalfTurn(90));
    EXPECT_TRUE(ct::effectHalfTurn(180));
    EXPECT_FALSE(ct::effectHalfTurn(270));
    EXPECT_FALSE(ct::effectHalfTurn(360));
    EXPECT_FALSE(ct::effectHalfTurn(-90));   // 270
    EXPECT_TRUE(ct::effectHalfTurn(-180));   // 180
    EXPECT_FALSE(ct::effectHalfTurn(45));    // not a turn
    // A landscape panel on the zero-copy path: the PRIME Y-flip in the matrix and in uYFlip
    // reverses the home turn's sense, so the half turn is at 180 and 270, not 90 and 180.
    EXPECT_FALSE(ct::effectHalfTurnForHomeTurn(0, 90, true, false, false));
    EXPECT_TRUE(ct::effectHalfTurnForHomeTurn(0, 180, true, false, false));
    EXPECT_TRUE(ct::effectHalfTurnForHomeTurn(0, 270, true, false, false));
    // The same panel with no PRIME ring keeps the force-SurfaceFlinger table.
    EXPECT_TRUE(ct::effectHalfTurnForHomeTurn(0, 90, false, false, false));
    EXPECT_FALSE(ct::effectHalfTurnForHomeTurn(0, 270, false, false, false));
    // No home turn is never a half turn, whatever the panel: nano-144's sampling stands.
    for (int install : {0, 90, 180, 270})
        for (bool prime : {false, true})
            EXPECT_FALSE(ct::effectHalfTurnForHomeTurn(install, 0, prime, true, false));

    auto panel = [](int installDeg, bool prime, bool flipH, bool flipV, float out[4]) {
        if (installDeg == 0 && prime) {
            out[0] = 1.0f; out[1] = 0.0f; out[2] = 0.0f; out[3] = -1.0f;   // the PRIME Y-flip
        } else {
            ct::rotationMatrix(installDeg, out);
        }
        ct::applyPanelFlips(out, flipH, flipV);   // as initShaders and drmBuildInstallMatrix
    };
    // The shader's sampling (NanoMenuShaders.cpp) of the fragment a logical point lands on.
    auto sample = [](const float m[4], int contentDeg, bool xFlip, bool yFlip, Ndc p) {
        const Ndc t = times(m, p);   // window NDC; gl_FragCoord normalized is (t + 1) / 2
        const float u = (t.x + 1.0f) / 2.0f, v = (t.y + 1.0f) / 2.0f;
        float x = ct::swapsAxes(contentDeg) ? v : u;
        float y = ct::swapsAxes(contentDeg) ? 1.0f - u : v;
        if (xFlip) x = 1.0f - x;
        if (yFlip) y = 1.0f - y;
        return Ndc{x, y};
    };
    for (int install : {0, 90, 180, 270}) {
        for (bool prime : {false, true}) {
            for (bool flipH : {false, true}) {
                for (bool flipV : {false, true}) {
                    float base[4];
                    panel(install, prime, flipH, flipV, base);
                    for (int home : {0, 90, 180, 270}) {
                        float m[4];
                        ct::turnedFirst(base, home, m);
                        const bool half = ct::effectHalfTurnForHomeTurn(install, home, prime,
                                                                        flipH, flipV);
                        for (const Ndc& p : {Ndc{-0.8f, -0.6f}, Ndc{0.25f, 0.75f}, Ndc{1.0f, 0.0f}}) {
                            const Ndc want = sample(base, install, flipH, prime ^ flipV, p);
                            const Ndc got = sample(m, ct::contentTurn(install, home),
                                                   flipH ^ half, prime ^ flipV ^ half, p);
                            EXPECT_FLOAT_EQ(got.x, want.x)
                                    << install << "+" << home << " prime " << prime
                                    << " flips " << flipH << flipV;
                            EXPECT_FLOAT_EQ(got.y, want.y)
                                    << install << "+" << home << " prime " << prime
                                    << " flips " << flipH << flipV;
                        }
                    }
                }
            }
        }
    }
}

// ORIENT (W40-D4b): the Screen Orientation row's turn, as WindowManager turns a landscape display.
TEST(CanvasTurn, HomeTurnForTheScreenOrientation) {
    EXPECT_EQ(ct::homeTurnFor("landscape"), 0);
    EXPECT_EQ(ct::homeTurnFor("rev_landscape"), 180);
    EXPECT_EQ(ct::homeTurnFor("portrait"), 270);
    EXPECT_EQ(ct::homeTurnFor("rev_portrait"), 90);
    EXPECT_EQ(ct::homeTurnFor("auto"), 0);   // turned by an accelerometer elsewhere, if at all
    EXPECT_EQ(ct::homeTurnFor(""), 0);
    EXPECT_EQ(ct::homeTurnFor("sideways"), 0);
}

TEST(CanvasTurn, ContentTurnAddsTheHomeTurnToTheInstall) {
    EXPECT_EQ(ct::contentTurn(0, 0), 0);
    EXPECT_EQ(ct::contentTurn(90, 0), 90);
    EXPECT_EQ(ct::contentTurn(0, 270), 270);
    EXPECT_EQ(ct::contentTurn(90, 270), 0);     // a portrait panel shown portrait: its own way up
    EXPECT_EQ(ct::contentTurn(270, 180), 90);
    EXPECT_EQ(ct::contentTurn(-90, 0), 270);
    EXPECT_EQ(ct::contentTurn(45, 90), 90);     // no turn that is not a quarter
}

// The rotation matrices are the install cases of initShaders and drmBuildInstallMatrix, less flips.
TEST(CanvasTurn, RotationMatrixIsTheInstallCases) {
    for (int deg : {90, 180, 270}) {
        float r[4], home[4];
        ct::rotationMatrix(deg, r);
        install(deg, home);   // a rotated install carries no PRIME flip
        for (int i = 0; i < 4; i++) EXPECT_FLOAT_EQ(r[i], home[i]) << deg << " " << i;
    }
    float id[4];
    ct::rotationMatrix(0, id);
    EXPECT_FLOAT_EQ(id[0], 1.0f);
    EXPECT_FLOAT_EQ(id[1], 0.0f);
    EXPECT_FLOAT_EQ(id[2], 0.0f);
    EXPECT_FLOAT_EQ(id[3], 1.0f);
}

// The home turned by the row: the logical point is turned first, then mapped by the panel's own
// matrix, whatever that matrix holds (here the 0-degree install's PRIME flip and a rotated one).
TEST(CanvasTurn, TurnedFirstKeepsThePanelsOwnCorrection) {
    const Ndc points[] = {{1.0f, 0.0f}, {0.0f, 1.0f}, {0.5f, -0.25f}};
    for (int inst : {0, 90, 180, 270}) {
        for (int turn : {90, 180, 270}) {
            float panel[4], r[4], m[4];
            install(inst, panel);
            ct::rotationMatrix(turn, r);
            ct::turnedFirst(panel, turn, m);
            for (const Ndc& p : points) {
                const Ndc want = times(panel, times(r, p));
                const Ndc got = times(m, p);
                EXPECT_FLOAT_EQ(got.x, want.x) << inst << "+" << turn;
                EXPECT_FLOAT_EQ(got.y, want.y) << inst << "+" << turn;
            }
        }
    }
    // In place, as initShaders calls it.
    float m[4];
    install(90, m);
    ct::turnedFirst(m, 270, m);   // 90 + 270: the portrait panel's own way up, with no flip
    EXPECT_FLOAT_EQ(m[0], 1.0f);
    EXPECT_FLOAT_EQ(m[1], 0.0f);
    EXPECT_FLOAT_EQ(m[2], 0.0f);
    EXPECT_FLOAT_EQ(m[3], 1.0f);
}

TEST(CanvasTurn, OverlayTurnIsPanelPlusNanoSetting) {
    // Parity item 20 section 5: the Quick Menu over a game is at Nano's own Screen Orientation,
    // independent of the game's turn: panel rotation plus homeTurnFor(nanoSetting).
    EXPECT_EQ(ct::contentTurn(90, ct::homeTurnFor("landscape")), 90);
    EXPECT_EQ(ct::contentTurn(90, ct::homeTurnFor("portrait")), 0);
    EXPECT_EQ(ct::contentTurn(90, ct::homeTurnFor("rev_portrait")), 180);
    EXPECT_EQ(ct::contentTurn(90, ct::homeTurnFor("rev_landscape")), 270);
    EXPECT_EQ(ct::contentTurn(0, ct::homeTurnFor("portrait")), 270);
}
