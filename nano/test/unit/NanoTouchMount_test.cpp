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

// nano/NanoTouchMount.h: the touchscreen's mounting against the picture (W40-C10).

#include "NanoTouchMount.h"

#include <gtest/gtest.h>

using nanotouch::DigitizerMount;

namespace {

struct Pt {
    float x, y;
};

Pt turned(int q, Pt p) {
    nanotouch::turnBack(q, p.x, p.y);
    return p;
}

Pt applied(const DigitizerMount& m, int deg, Pt p) {
    nanotouch::apply(m, deg, p.x, p.y);
    return p;
}

void expectPt(Pt got, float x, float y) {
    EXPECT_FLOAT_EQ(got.x, x);
    EXPECT_FLOAT_EQ(got.y, y);
}

}  // namespace

// nano-144's table, on a point near the digitizer's top-left corner (0.1, 0.2).
TEST(TouchMount, TurnBackIsNano144sTable) {
    expectPt(turned(0, {0.1f, 0.2f}), 0.1f, 0.2f);
    expectPt(turned(1, {0.1f, 0.2f}), 0.2f, 0.9f);
    expectPt(turned(2, {0.1f, 0.2f}), 0.9f, 0.8f);
    expectPt(turned(3, {0.1f, 0.2f}), 0.8f, 0.1f);
    expectPt(turned(4, {0.1f, 0.2f}), 0.1f, 0.2f);   // modulo 4
    expectPt(turned(-1, {0.1f, 0.2f}), 0.8f, 0.1f);  // -1 is 3
}

TEST(TouchMount, TurnsComposeAndUndo) {
    // Two quarter turns are a half turn; a quarter and three quarters are none.
    expectPt(turned(1, turned(1, {0.1f, 0.2f})), 0.9f, 0.8f);
    expectPt(turned(3, turned(1, {0.1f, 0.2f})), 0.1f, 0.2f);
}

// The Air X's ORIENTATION_270 is swap + flipx (touchMapRaw's own comment): the calibration and the
// table agree.
TEST(TouchMount, ThreeQuartersIsSwapThenMirrorX) {
    Pt p{0.1f, 0.2f};
    nanotouch::calibrate(true, true, false, p.x, p.y);
    expectPt(p, 0.8f, 0.1f);
    expectPt(turned(3, {0.1f, 0.2f}), p.x, p.y);
}

TEST(TouchMount, CalibrateSwapsThenMirrors) {
    Pt p{0.1f, 0.2f};
    nanotouch::calibrate(false, false, true, p.x, p.y);
    expectPt(p, 0.1f, 0.8f);
    p = {0.1f, 0.2f};
    nanotouch::calibrate(true, false, false, p.x, p.y);
    expectPt(p, 0.2f, 0.1f);
}

TEST(TouchMount, DegreesAsQuarterTurns) {
    EXPECT_EQ(nanotouch::quarterTurnsOf(0), 0);
    EXPECT_EQ(nanotouch::quarterTurnsOf(90), 1);
    EXPECT_EQ(nanotouch::quarterTurnsOf(180), 2);
    EXPECT_EQ(nanotouch::quarterTurnsOf(270), 3);
    EXPECT_EQ(nanotouch::quarterTurnsOf(360), 0);
    EXPECT_EQ(nanotouch::quarterTurnsOf(-90), 3);
    EXPECT_EQ(nanotouch::quarterTurnsOf(45), 0);  // not a quarter turn: none
}

TEST(TouchMount, AnUnknownMountChangesNothing) {
    DigitizerMount m;
    m.turnWithPanel = true;
    m.swap = true;  // ignored while not known
    expectPt(applied(m, 90, {0.1f, 0.2f}), 0.1f, 0.2f);
}

TEST(TouchMount, ATurningMountFollowsThePanelRotation) {
    DigitizerMount m;
    m.known = true;
    m.turnWithPanel = true;
    expectPt(applied(m, 0, {0.1f, 0.2f}), 0.1f, 0.2f);
    expectPt(applied(m, 90, {0.1f, 0.2f}), 0.2f, 0.9f);
    expectPt(applied(m, 270, {0.1f, 0.2f}), 0.8f, 0.1f);
}

TEST(TouchMount, ACalibratedMountIgnoresThePanelRotation) {
    DigitizerMount m;
    m.known = true;
    m.flipX = true;
    expectPt(applied(m, 90, {0.1f, 0.2f}), 0.9f, 0.2f);
}

TEST(TouchMount, FlagText) {
    for (const char* t : {"true", "TRUE", "True", "1", "yes", "on", "ON"}) EXPECT_TRUE(nanotouch::flagText(t)) << t;
    for (const char* f : {"", "false", "0", "no", "off", "2", "truthy"}) EXPECT_FALSE(nanotouch::flagText(f)) << f;
}

TEST(TouchMount, NoTouchscreenIsNoMount) {
    EXPECT_FALSE(nanotouch::mountFromDevice("", "", "", "").known);
    EXPECT_FALSE(nanotouch::mountFromDevice("0", "true", "", "").known);
}

TEST(TouchMount, WithoutFlagsTheTouchscreenTurnsWithThePanel) {
    const DigitizerMount m = nanotouch::mountFromDevice("1", "", "", "");
    EXPECT_TRUE(m.known);
    EXPECT_TRUE(m.turnWithPanel);
    EXPECT_FALSE(m.swap || m.flipX || m.flipY);
}

TEST(TouchMount, AnyWrittenFlagIsTheWholeCalibration) {
    DigitizerMount m = nanotouch::mountFromDevice("1", "true", "", "true");
    EXPECT_TRUE(m.known);
    EXPECT_FALSE(m.turnWithPanel);
    EXPECT_TRUE(m.swap);
    EXPECT_FALSE(m.flipX);
    EXPECT_TRUE(m.flipY);
    // All three written false: the digitizer already matches the picture, with no turn.
    m = nanotouch::mountFromDevice("1", "false", "false", "false");
    EXPECT_TRUE(m.known);
    EXPECT_FALSE(m.turnWithPanel);
    EXPECT_FALSE(m.swap || m.flipX || m.flipY);
}
