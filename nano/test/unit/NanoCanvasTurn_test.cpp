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
// (ORIENT, W40-D4a).

#include "NanoCanvasTurn.h"

#include <gtest/gtest.h>

namespace ct = android::canvasturn;

namespace {

// drmBuildInstallMatrix's cases with no user flips (NanoMenuDrm.cpp): the rotated cases, and the
// 0-degree install's PRIME y-flip.
void install(int deg, float out[4]) {
    switch (deg) {
        case 90:  out[0] = 0.0f;  out[1] = -1.0f; out[2] = 1.0f;  out[3] = 0.0f;  break;
        case 180: out[0] = -1.0f; out[1] = 0.0f;  out[2] = 0.0f;  out[3] = -1.0f; break;
        case 270: out[0] = 0.0f;  out[1] = 1.0f;  out[2] = -1.0f; out[3] = 0.0f;  break;
        default:  out[0] = 1.0f;  out[1] = -0.0f; out[2] = 0.0f;  out[3] = -1.0f; break;
    }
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
