// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The two-finger tap over a game (W40-D3d; docs/linux/DECISIONS.md CU-W40-D3-7): nano-144's rule as
// nano/NanoTwoFingerTap.h shares it (PhoneWindowManager's NanoTwoFingerTap: the second finger within
// 250 ms, no third, no finger past the slop, the last up within 400 ms of the second landing), and
// padd's decoding of a Type-B multitouch panel into it (core/TouchTap.h). Router::twoFingerTap's
// conditions are in router_lease_test.cpp.
#include "core/TouchTap.h"

#include <linux/input.h>

#include <vector>

#include "NanoTwoFingerTap.h"
#include "gtest/gtest.h"
#include "thimsy/padd_protocol.h"

using namespace padd;
namespace tf = android::twofinger;

namespace {

// ---- the shared rule ----

TEST(TwoFingerRule, TheNumbersAreNano144s) {
    EXPECT_EQ(tf::kSecondDownMs, 250);
    EXPECT_EQ(tf::kLiftMs, 400);
    EXPECT_STREQ(tf::kProp, "persist.gammaos.nano.two_finger_quickmenu");
    // ViewConfiguration's touch slop, 8 dp, twice: 16 dp, a tenth of an inch.
    EXPECT_NEAR(tf::kSlopMm, 2.54, 1e-9);
    EXPECT_NEAR(tf::slopUnits(0, 4095, 10), 25.4, 1e-9);     // resolution: 10 units per mm
    EXPECT_NEAR(tf::slopUnits(0, 1280, 0), 51.2, 1e-9);      // none: a 25th of the axis
    EXPECT_EQ(tf::slopUnits(0, 10, 0), 1.0);                 // at least one unit
}

TEST(TwoFingerRule, TheSwitchReadsAsAndroidsGetBoolean) {
    for (const char* on : {"1", "y", "yes", "on", "true"}) EXPECT_TRUE(tf::enabled(on)) << on;
    for (const char* off : {"", "0", "n", "no", "off", "false", "TRUE", "2"}) EXPECT_FALSE(tf::enabled(off)) << off;
}

TEST(TwoFingerRule, OnlyOverAGameWithTheMenuHiddenAndAbleToReachIt) {
    EXPECT_TRUE(tf::summons(true, true, false, true));
    EXPECT_FALSE(tf::summons(false, true, false, true));   // off (the default)
    EXPECT_FALSE(tf::summons(true, false, false, true));   // no game
    EXPECT_FALSE(tf::summons(true, true, true, true));     // the menu shown
    EXPECT_FALSE(tf::summons(true, true, false, false));   // no Nano menu over the game
}

TEST(TwoFingerRule, TwoFingersTogetherAndUpTogetherAreATap) {
    tf::Tap t(10, 10);
    t.down(1, 100, 100, 0, 1);
    t.down(2, 300, 100, 100, 2);
    EXPECT_FALSE(t.up(1, 300, 1));
    EXPECT_TRUE(t.up(2, 350, 0));
    // Again, in the other lift order and with a small move.
    t.down(3, 100, 100, 1000, 1);
    t.down(4, 300, 100, 1000, 2);
    t.move(3, 108, 95);
    EXPECT_FALSE(t.up(4, 1100, 1));
    EXPECT_TRUE(t.up(3, 1100, 0));
}

TEST(TwoFingerRule, WhatSpoilsIt) {
    tf::Tap t(10, 10);
    // The second finger too late.
    t.down(1, 0, 0, 0, 1);
    t.down(2, 50, 0, 251, 2);
    t.up(2, 300, 1);
    EXPECT_FALSE(t.up(1, 300, 0));
    // A third finger.
    t.down(1, 0, 0, 1000, 1);
    t.down(2, 50, 0, 1010, 2);
    t.down(3, 90, 0, 1020, 3);
    t.up(3, 1050, 2);
    t.up(2, 1050, 1);
    EXPECT_FALSE(t.up(1, 1050, 0));
    // A finger moved past the slop.
    t.down(1, 0, 0, 2000, 1);
    t.down(2, 50, 0, 2010, 2);
    t.move(2, 50, 11);
    t.up(2, 2050, 1);
    EXPECT_FALSE(t.up(1, 2050, 0));
    // The last up too late: 400 ms after the second landed.
    t.down(1, 0, 0, 3000, 1);
    t.down(2, 50, 0, 3010, 2);
    t.up(2, 3200, 1);
    EXPECT_FALSE(t.up(1, 3410, 0));
    // One finger is no tap.
    t.down(1, 0, 0, 4000, 1);
    EXPECT_FALSE(t.up(1, 4050, 0));
    // Lost events (ACTION_CANCEL).
    t.down(1, 0, 0, 5000, 1);
    t.down(2, 50, 0, 5010, 2);
    t.cancel();
    EXPECT_FALSE(t.up(1, 5050, 0));
    // And a clean tap after all of that.
    t.down(1, 0, 0, 6000, 1);
    t.down(2, 50, 0, 6000, 2);
    t.up(1, 6100, 1);
    EXPECT_TRUE(t.up(2, 6100, 0));
}

// ---- padd's decoding ----

SourceCaps panel(int32_t resolution = 0) {
    SourceCaps c;
    AbsInfo x;
    x.max = 1279;
    x.resolution = resolution;
    AbsInfo y;
    y.max = 719;
    y.resolution = resolution;
    c.abs[ABS_MT_POSITION_X] = x;
    c.abs[ABS_MT_POSITION_Y] = y;
    AbsInfo slot;
    slot.max = 9;
    c.abs[ABS_MT_SLOT] = slot;
    c.props = {INPUT_PROP_DIRECT};
    return c;
}

struct Panel {
    TouchTap tap;
    explicit Panel(const SourceCaps& caps = panel()) : tap(caps) {}
    std::vector<SourceEvent> frame;
    void abs(uint16_t code, int32_t v) { frame.push_back(SourceEvent{0, EV_ABS, code, v, 0}); }
    void land(int slot, int id, int32_t x, int32_t y) {
        abs(ABS_MT_SLOT, slot);
        abs(ABS_MT_TRACKING_ID, id);
        abs(ABS_MT_POSITION_X, x);
        abs(ABS_MT_POSITION_Y, y);
    }
    void lift(int slot) {
        abs(ABS_MT_SLOT, slot);
        abs(ABS_MT_TRACKING_ID, -1);
    }
    void to(int slot, int32_t x, int32_t y) {
        abs(ABS_MT_SLOT, slot);
        abs(ABS_MT_POSITION_X, x);
        abs(ABS_MT_POSITION_Y, y);
    }
    // The frame's events then its SYN_REPORT at ms; true when the report ended a tap.
    bool syn(int64_t ms, uint16_t code = SYN_REPORT) {
        bool tapped = false;
        frame.push_back(SourceEvent{0, EV_SYN, code, 0, ms * 1000000});
        for (SourceEvent& e : frame) {
            e.timeNs = ms * 1000000;
            tapped = tap.event(e) || tapped;
        }
        frame.clear();
        return tapped;
    }
};

TEST(TouchTap, ATwoFingerTapOnTheGamesPanel) {
    Panel p;
    p.land(0, 40, 200, 300);
    EXPECT_FALSE(p.syn(0));
    p.land(1, 41, 700, 320);
    EXPECT_FALSE(p.syn(60));
    EXPECT_EQ(p.tap.contacts(), 2);
    p.to(0, 210, 305);  // a wobble within the slop (51 units)
    EXPECT_FALSE(p.syn(100));
    p.lift(0);
    p.lift(1);
    EXPECT_TRUE(p.syn(180));  // both up in one frame
    EXPECT_EQ(p.tap.contacts(), 0);
}

TEST(TouchTap, BothLandingInOneFrameAndLiftingOneByOne) {
    Panel p;
    p.land(0, 1, 200, 300);
    p.land(1, 2, 700, 300);
    EXPECT_FALSE(p.syn(0));
    p.lift(1);
    EXPECT_FALSE(p.syn(100));
    p.lift(0);
    EXPECT_TRUE(p.syn(120));
}

TEST(TouchTap, AGamesSwipeOrHoldIsNoTap) {
    Panel p;
    p.land(0, 1, 200, 300);
    p.land(1, 2, 700, 300);
    p.syn(0);
    p.to(1, 760, 300);  // 60 units: past a 25th of 1280
    p.syn(50);
    p.lift(0);
    p.lift(1);
    EXPECT_FALSE(p.syn(100));
    // Held: up 400 ms after the second landed.
    p.land(0, 3, 200, 300);
    p.land(1, 4, 700, 300);
    p.syn(1000);
    p.lift(0);
    p.lift(1);
    EXPECT_FALSE(p.syn(1400));
}

TEST(TouchTap, ThePanelsResolutionSetsTheSlop) {
    // 20 units per mm: the slop is 50.8 units, so 52 is past it and 50 is not.
    Panel moved(panel(20));
    moved.land(0, 1, 2000, 3000);
    moved.land(1, 2, 7000, 3000);
    moved.syn(0);
    moved.to(0, 2052, 3000);
    moved.syn(10);
    moved.lift(0);
    moved.lift(1);
    EXPECT_FALSE(moved.syn(50));
    Panel still(panel(20));
    still.land(0, 1, 2000, 3000);
    still.land(1, 2, 7000, 3000);
    still.syn(0);
    still.to(0, 2050, 3000);
    still.syn(10);
    still.lift(0);
    still.lift(1);
    EXPECT_TRUE(still.syn(50));
}

TEST(TouchTap, ADroppedReportSpoilsTheGestureAndTheNextOneWorks) {
    Panel p;
    p.land(0, 1, 200, 300);
    p.land(1, 2, 700, 300);
    p.syn(0);
    p.syn(20, SYN_DROPPED);
    p.lift(0);
    p.lift(1);
    EXPECT_FALSE(p.syn(60));
    EXPECT_EQ(p.tap.contacts(), 0);
    p.land(0, 3, 200, 300);
    p.land(1, 4, 700, 300);
    p.syn(1000);
    p.lift(0);
    p.lift(1);
    EXPECT_TRUE(p.syn(1050));
}

TEST(TouchTap, ASlotReusedWithinAFrameIsALiftAndALanding) {
    // Slot 0's contact lifts and a new one lands in it before the report: the first tap's last
    // lift with a third contact landing, so no tap, and the new contact is down.
    Panel p;
    p.land(0, 1, 200, 300);
    p.land(1, 2, 700, 300);
    p.syn(0);
    p.lift(1);
    p.syn(50);
    p.land(0, 9, 400, 400);  // id 1 replaced by id 9
    EXPECT_TRUE(p.syn(80));  // id 1's lift ended the tap first (Android: ACTION_UP, then ACTION_DOWN)
    EXPECT_EQ(p.tap.contacts(), 1);
}

TEST(TouchTap, WhichNodesAreTouchscreens) {
    NodeClassInput n;
    n.name = "goodix-ts";
    n.bus = BUS_I2C;
    n.ev = {EV_SYN, EV_KEY, EV_ABS};
    n.keys = {BTN_TOUCH};
    n.abs = {ABS_X, ABS_Y, ABS_MT_SLOT, ABS_MT_TRACKING_ID, ABS_MT_POSITION_X, ABS_MT_POSITION_Y};
    n.props = {INPUT_PROP_DIRECT};
    EXPECT_TRUE(isTouchscreenNode(n));
    NodeClassInput pointer = n;  // a touchpad
    pointer.props = {INPUT_PROP_POINTER};
    EXPECT_FALSE(isTouchscreenNode(pointer));
    NodeClassInput typeA = n;  // no slots: Type A, not read
    typeA.abs.erase(ABS_MT_SLOT);
    EXPECT_FALSE(isTouchscreenNode(typeA));
    NodeClassInput uinput = n;
    uinput.isVirtual = true;
    EXPECT_FALSE(isTouchscreenNode(uinput));
    NodeClassInput own = n;
    own.phys = std::string(thimsy::padd::kPhysPrefix) + "touch";
    EXPECT_FALSE(isTouchscreenNode(own));
    NodeClassInput pad = n;  // a pad with a touch panel (a DualShock 4's is a pointer anyway)
    pad.keys.insert(BTN_SOUTH);
    EXPECT_FALSE(isTouchscreenNode(pad));
}

}  // namespace
