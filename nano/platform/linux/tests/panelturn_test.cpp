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

// What the value programs are given (PanelTurn.h) does to a picture, corner by corner. The first image
// for the RG ARC-D gave them device.json's clockwise 90 as it was, and every program that turned its own
// picture by it was upside down (the browser, Joey64, ScummVM as it was then, the rescue menu), while each layer's own
// tests passed: none of them put the launcher's value and a program's geometry together. This does.
//
// Points are 0..1 with y down. A program's map takes a point of the panel's buffer to the point of its
// picture shown there; the ones here are transcribed from the program named beside each.

#include <array>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "NanoTouchMount.h"
#include "PanelTurn.h"

namespace {

struct P {
    float x, y;
    bool operator==(const P& o) const { return x == o.x && y == o.y; }
};
std::ostream& operator<<(std::ostream& s, const P& p) { return s << "(" << p.x << ", " << p.y << ")"; }

// The four corners of the panel's buffer.
constexpr std::array<P, 4> kCorners = {{{0, 0}, {1, 0}, {0, 1}, {1, 1}}};

struct Panel {
    std::string name;
    int w = 0, h = 0, deviceTree = 0, session = 0;
    int topLeftX = 0, topLeftY = 0;   // where the picture's top-left corner is in the buffer, in pixels
};

std::vector<Panel> panels() {
    std::vector<Panel> out;
    std::ifstream f(PANELTURN_FIXTURE);
    for (std::string line; std::getline(f, line);) {
        std::istringstream in(line);
        std::string word, arrow;
        Panel p;
        if (in >> word && word == "panel" &&
            in >> p.name >> p.w >> p.h >> p.deviceTree >> arrow >> p.session >> p.topLeftX >> p.topLeftY)
            out.push_back(p);
    }
    return out;
}

// The picture's point an upright picture shows at a point of the buffer: the buffer is the picture
// turned clockwise by the device tree's rotation.
P upright(int deviceTree, P b) {
    switch (deviceTree) {
        case 90: return {b.y, 1 - b.x};
        case 180: return {1 - b.x, 1 - b.y};
        case 270: return {1 - b.y, b.x};
        default: return b;
    }
}

// Cog's page (platform/common/cog-gl-utils.c, the texture coordinates of each rotation; cog-start gives
// it the value / 90): the page's point at the buffer's top-left, top-right, bottom-left, bottom-right.
P cogPage(int session, P b) {
    static constexpr P kTable[4][4] = {{{0, 0}, {1, 0}, {0, 1}, {1, 1}},
                                       {{1, 0}, {1, 1}, {0, 0}, {0, 1}},
                                       {{1, 1}, {0, 1}, {1, 0}, {0, 0}},
                                       {{0, 1}, {0, 0}, {1, 1}, {1, 0}}};
    return kTable[session / 90][(b.y > 0 ? 2 : 0) + (b.x > 0 ? 1 : 0)];
}

// The other way round, for a program that moves its picture's corners in clip space (y up): the point of
// the picture whose corner lands on b.
template <typename Move>
P byMoving(Move move, P b) {
    for (const P& q : kCorners) {
        float x = q.x * 2 - 1, y = 1 - q.y * 2;
        move(&x, &y);
        if (P{(x + 1) / 2, (1 - y) / 2} == b) return q;
    }
    return {-1, -1};
}

// Cog's tab bar and pointer (gpl/patches/thimsy-cog 0004 and 0006, cog_gl_rotate_ndc's cases).
P cogStrip(int session, P b) {
    return byMoving([session](float* px, float* py) {
        const float x = *px, y = *py;
        if (session == 90) { *px = -y; *py = x; }
        if (session == 180) { *px = -x; *py = -y; }
        if (session == 270) { *px = y; *py = -x; }
    }, b);
}

// RetroArch when it turns itself (gl2's projection): a counter-clockwise turn of video_rotation quarters.
P retroarch(int session, P b) {
    return byMoving([session](float* px, float* py) {
        for (int i = 0; i < session / 90; i++) {
            const float x = *px;
            *px = -*py;
            *py = x;
        }
    }, b);
}

// Thimsy's SDL, the plane hook's copy, the rescue menu and a program's own clockwise setting (ScummVM's
// rotation_mode, which is kept off now) all take 360 - value as a clockwise turn from the picture to the buffer.
P clockwise(int session, P b) { return upright((360 - session) % 360, b); }

}  // namespace

TEST(PanelTurn, TheFixturesPanels) {
    const std::vector<Panel> all = panels();
    ASSERT_GE(all.size(), 2u);
    bool arc = false;
    for (const Panel& p : all) {
        arc = arc || (p.name == "arc-d" && p.deviceTree == 90 && p.session == 270);
        EXPECT_EQ(nanolinux::programRotation(p.deviceTree), p.session) << p.name;
        const P topLeft{p.topLeftX > 0 ? 1.0f : 0.0f, p.topLeftY > 0 ? 1.0f : 0.0f};
        EXPECT_EQ(upright(p.deviceTree, topLeft), (P{0, 0})) << p.name;
    }
    EXPECT_TRUE(arc);
}

TEST(PanelTurn, NothingButAQuarterTurnTurns) {
    for (int deg : {0, 45, -90, 360, 450}) EXPECT_EQ(nanolinux::programRotation(deg), 0) << deg;
    EXPECT_EQ(nanolinux::programRotation(180), 180);
}

TEST(PanelTurn, EveryProgramsFourCornersAreUpright) {
    for (int deviceTree : {0, 90, 180, 270}) {
        const int session = nanolinux::programRotation(deviceTree);
        for (const P& b : kCorners) {
            const P want = upright(deviceTree, b);
            EXPECT_EQ(cogPage(session, b), want) << "Cog's page, " << deviceTree << " at " << b;
            EXPECT_EQ(cogStrip(session, b), want) << "Cog's tab bar, " << deviceTree << " at " << b;
            EXPECT_EQ(retroarch(session, b), want) << "RetroArch, " << deviceTree << " at " << b;
            EXPECT_EQ(clockwise(session, b), want) << "clockwise programs, " << deviceTree << " at " << b;
        }
    }
}

// What the first image did: the device tree's value handed on as it was is upside down at 90 and 270, on
// every corner and in every program, and right at 0 and 180.
TEST(PanelTurn, TheUnturnedValueWasUpsideDown) {
    for (int deviceTree : {90, 270})
        for (const P& b : kCorners) {
            const P is = cogPage(deviceTree, b), want = upright(deviceTree, b);
            EXPECT_EQ(is, (P{1 - want.x, 1 - want.y})) << deviceTree << " at " << b;
            EXPECT_EQ(retroarch(deviceTree, b), is);
            EXPECT_EQ(clockwise(deviceTree, b), is);
        }
}

// The ARC-D's touchscreen (gpl/board/rk3566/linux/patches 0104, CU-APPS-TURN-3): the chip counts along the
// panel's long side from the picture's left and along its short side from the picture's bottom. The kernel
// reports it in the picture's own frame, so a program that knows nothing of the turn hits what it shows.
TEST(PanelTurn, TheArcDsTouchscreenReportsThePicture) {
    const auto chip = [](P picture) { return P{picture.x, 1 - picture.y}; };
    const auto kernel = [](P c) { return P{c.x, 1 - c.y}; };         // touchscreen-inverted-y
    const auto imported = [](P c) { return P{c.y, c.x}; };           // touchscreen-swapped-x-y, before
    // device.json's touch block: the axes are the picture's.
    const nanotouch::DigitizerMount mount = nanotouch::mountFromDevice("true", "false", "false", "false");
    const nanotouch::DigitizerMount before = nanotouch::mountFromDevice("true", "", "", "");
    for (const P& finger : kCorners) {
        const P now = kernel(chip(finger));
        EXPECT_EQ(now, finger);
        float x = now.x, y = now.y;
        nanotouch::apply(mount, 90, 0, x, y);
        EXPECT_EQ((P{x, y}), finger) << "Nano";
        // Nano was right before too; programs were not, on any corner but none or one of four.
        const P was = imported(chip(finger));
        x = was.x;
        y = was.y;
        nanotouch::apply(before, 90, 0, x, y);
        EXPECT_EQ((P{x, y}), finger) << "Nano before";
    }
    EXPECT_EQ(imported(chip(P{0, 0})), (P{1, 0}));   // a tap at the picture's top left hit its top right
}

// A program that turns the touch with its own picture expects the panel's axes (ScummVM's
// convertWindowToVirtual at rotation_mode 90, Joey64's TouchDecoder at 270: both take the panel's point to
// the picture's, as upright() does). The kernel reports the picture's, so its own turn must be off and
// Thimsy's SDL turn the window (CU-APPS-TURN-5): then the touch is passed on as it comes.
TEST(PanelTurn, AProgramsOwnTouchTurnIsASecondOne) {
    const auto scummvm = [](P w) { return P{w.y, 1 - w.x}; };   // kRotation90: virtualX = y, virtualY = H-1-x
    const auto joey64 = [](P t) { return P{t.y, 1 - t.x}; };    // logical(), 270: (v, 1 - u)
    int hits = 0;
    for (const P& finger : kCorners) {
        const P reported = finger;   // TheArcDsTouchscreenReportsThePicture
        EXPECT_EQ(scummvm(reported), upright(90, reported));
        EXPECT_EQ(joey64(reported), upright(90, reported));
        hits += upright(90, reported) == finger;
    }
    EXPECT_EQ(hits, 0);
}
