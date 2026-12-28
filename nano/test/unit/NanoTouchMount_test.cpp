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

// deg: the turn the picture is drawn with; homeDeg: the Screen Orientation row's part of it.
Pt applied(const DigitizerMount& m, int deg, Pt p, int homeDeg = 0) {
    nanotouch::apply(m, deg, homeDeg, p.x, p.y);
    return p;
}

void expectPt(Pt got, float x, float y) {
    EXPECT_FLOAT_EQ(got.x, x);
    EXPECT_FLOAT_EQ(got.y, y);
}

}  // namespace

// The same place on a 720x480 built-in screen and on a USB monitor that counts to 4095.
TEST(TouchMount, EachTouchscreenIsPlacedInItsOwnRange) {
    const nanotouch::TouchRange builtIn{0, 720, 0, 480}, monitor{0, 4095, 0, 4095};
    Pt p{};
    ASSERT_TRUE(builtIn.place(180, 240, p.x, p.y));
    expectPt(p, 0.25f, 0.5f);
    ASSERT_TRUE(monitor.place(4095, 0, p.x, p.y));
    expectPt(p, 1.0f, 0.0f);
    const nanotouch::TouchRange fromMinus{-100, 100, 50, 150};   // a range need not start at 0
    ASSERT_TRUE(fromMinus.place(0, 75, p.x, p.y));
    expectPt(p, 0.5f, 0.25f);
}

TEST(TouchMount, NoRangeOrNoContactHasNoPlace) {
    Pt p{0.3f, 0.4f};
    EXPECT_FALSE(nanotouch::TouchRange{}.place(10, 10, p.x, p.y));
    EXPECT_FALSE((nanotouch::TouchRange{0, 720, 0, 0}).place(10, 10, p.x, p.y));   // one axis unread
    EXPECT_FALSE((nanotouch::TouchRange{0, 720, 0, 480}).place(-1, 10, p.x, p.y));
    expectPt(p, 0.3f, 0.4f);
}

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

// Review fix for #26: Display > Screen Orientation turns the home on the panel (Linux), and the touch
// follows it whichever way the mounting is given. A mounting by flags stands in for the panel's own
// rotation only, so with flags that describe a panel turned by i quarters it lands where the turning
// mounting does on such a panel, for every home turn. Before the fix the flags ignored the home's turn.
TEST(TouchMount, ACalibratedMountStillFollowsTheHomesTurn) {
    DigitizerMount flags[4];
    for (DigitizerMount& m : flags) m.known = true;
    flags[1].swap = true;  flags[1].flipY = true;    // turnBack(1): (x, y) -> (y, 1 - x)
    flags[2].flipX = true; flags[2].flipY = true;    // turnBack(2)
    flags[3].swap = true;  flags[3].flipX = true;    // turnBack(3): (x, y) -> (1 - y, x)
    DigitizerMount turning;
    turning.known = true;
    turning.turnWithPanel = true;
    for (int i = 0; i < 4; i++) {
        for (int h = 0; h < 4; h++) {
            const int content = ((i + h) % 4) * 90;
            const Pt want = applied(turning, content, {0.1f, 0.2f}, h * 90);
            const Pt got = applied(flags[i], content, {0.1f, 0.2f}, h * 90);
            EXPECT_FLOAT_EQ(got.x, want.x) << "install " << i * 90 << " home " << h * 90;
            EXPECT_FLOAT_EQ(got.y, want.y) << "install " << i * 90 << " home " << h * 90;
        }
    }
    // One case by hand: flipX on an unturned panel, the home turned 180: mirrored, then the half turn.
    DigitizerMount m;
    m.known = true;
    m.flipX = true;
    expectPt(applied(m, 180, {0.1f, 0.2f}, 180), 0.1f, 0.8f);
    // No home turn: the flags alone, whatever the panel's rotation (as before).
    expectPt(applied(m, 90, {0.1f, 0.2f}, 0), 0.9f, 0.2f);
    // A mounting that is not known still changes nothing (the firmware).
    expectPt(applied(DigitizerMount(), 180, {0.1f, 0.2f}, 180), 0.1f, 0.2f);
}

// The user's own osk_touch calibration under a turned home (CU-W40-D4-5): with any of its keys
// on it replaces the platform's mounting (touchMapRaw), and like a mounting given by flags it
// states the digitizer against the picture with no home turn, so the home's turn is turned back
// after it. Flags that describe a panel turned by i quarters then land where the turning
// mounting does on such a panel, for every home turn, as in ACalibratedMountStillFollowsTheHomesTurn.
TEST(TouchMount, TheUsersOskCalibrationStillFollowsTheHomesTurn) {
    auto osk = [](bool swap, bool flipX, bool flipY, int homeDeg, Pt p) {
        nanotouch::applyUserCalibration(swap, flipX, flipY, homeDeg, p.x, p.y);
        return p;
    };
    // The calibrations that are turnBack(i), as in the flags test above.
    const bool keys[4][3] = {{false, false, false},   // no key: not a calibration (below)
                             {true, false, true},     // turnBack(1)
                             {false, true, true},     // turnBack(2)
                             {true, true, false}};   // turnBack(3)
    DigitizerMount turning;
    turning.known = true;
    turning.turnWithPanel = true;
    for (int i = 1; i < 4; i++) {
        for (int h = 0; h < 4; h++) {
            const int content = ((i + h) % 4) * 90;
            const Pt want = applied(turning, content, {0.1f, 0.2f}, h * 90);
            const Pt got = osk(keys[i][0], keys[i][1], keys[i][2], h * 90, {0.1f, 0.2f});
            EXPECT_FLOAT_EQ(got.x, want.x) << "install " << i * 90 << " home " << h * 90;
            EXPECT_FLOAT_EQ(got.y, want.y) << "install " << i * 90 << " home " << h * 90;
        }
    }
    // One case by hand: flipX alone, the home turned 180: mirrored, then the half turn, as the
    // flags mounting of the same shape gives.
    expectPt(osk(false, true, false, 180, {0.1f, 0.2f}), 0.1f, 0.8f);
    // No home turn (the firmware, an unturned home or overlay): the keys alone,
    // nano-144's calibration unchanged.
    expectPt(osk(true, true, false, 0, {0.1f, 0.2f}), 0.8f, 0.1f);
    // No key on: nothing, whatever the home's turn, so a point the platform's mounting already
    // turned back is not turned again.
    expectPt(osk(false, false, false, 90, {0.1f, 0.2f}), 0.1f, 0.2f);
    expectPt(osk(false, false, false, 180, {0.1f, 0.2f}), 0.1f, 0.2f);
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
