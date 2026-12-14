// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// An external pad's mirror (core/Mirror.h, docs/linux/controls.md 4.2 and 4.8): pass-through with
// the pad's own codes and ranges, ABXY Swap, the source tag, withholding, intercept, removal and
// resync.
#include "core/Mirror.h"
#include "core/PadClass.h"

#include <linux/input.h>

#include <memory>
#include <set>
#include <vector>

#include "gtest/gtest.h"
#include "padd_test_util.h"

using namespace padd;
using padd_test::Strings;

namespace {

// A DualShock 4's main node, as hid-playstation reports it.
SourceCaps ds4() {
    SourceCaps c;
    c.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2,
              BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR};
    AbsInfo stick;
    stick.min = 0;
    stick.max = 255;
    stick.flat = 15;
    AbsInfo trigger = stick;
    AbsInfo hat;
    hat.min = -1;
    hat.max = 1;
    c.abs[ABS_X] = stick;
    c.abs[ABS_Y] = stick;
    c.abs[ABS_Z] = trigger;
    c.abs[ABS_RX] = stick;
    c.abs[ABS_RY] = stick;
    c.abs[ABS_RZ] = trigger;
    c.abs[ABS_HAT0X] = hat;
    c.abs[ABS_HAT0Y] = hat;
    c.ff = {FF_RUMBLE};
    return c;
}

std::vector<std::string> feed(Mirror& m, const std::vector<padd_test::In>& evs) {
    std::vector<OutEvent> out;
    for (const padd_test::In& e : evs) {
        SourceEvent s;
        s.type = e.type;
        s.code = e.code;
        s.value = e.value;
        m.process(s, &out);
    }
    SourceEvent syn;
    syn.type = EV_SYN;
    syn.code = SYN_REPORT;
    m.process(syn, &out);
    return padd_test::fmt(out);
}

}  // namespace

TEST(Mirror, RestValues) {
    SourceCaps c = ds4();
    EXPECT_EQ(restValue(ABS_X, c.abs.at(ABS_X), c), 128);
    EXPECT_EQ(restValue(ABS_Z, c.abs.at(ABS_Z), c), 0);  // a trigger: the pad has ABS_RX
    EXPECT_EQ(restValue(ABS_HAT0X, c.abs.at(ABS_HAT0X), c), 0);
    AbsInfo wide;
    wide.min = -32768;
    wide.max = 32767;
    EXPECT_EQ(restValue(ABS_X, wide, c), 0);
    // A generic HID pad whose right stick is ABS_Z/ABS_RZ (no ABS_RX): centred, not a trigger.
    SourceCaps generic;
    generic.abs[ABS_X] = c.abs.at(ABS_X);
    generic.abs[ABS_Z] = c.abs.at(ABS_X);
    EXPECT_EQ(restValue(ABS_Z, generic.abs.at(ABS_Z), generic), 128);
    AbsInfo gas;
    gas.min = 0;
    gas.max = 1023;
    EXPECT_EQ(restValue(ABS_GAS, gas, generic), 0);
    AbsInfo odd;
    odd.min = -10;
    odd.max = 5;
    EXPECT_EQ(restValue(ABS_X, odd, generic), -2);  // floor((-10 + 5 + 1) / 2)
}

TEST(Mirror, PassesThePadsOwnCodesAndValues) {
    Mirror m(ds4(), kTagXbox);
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_SOUTH, 1}, {EV_ABS, ABS_X, 200}, {EV_MSC, MSC_SCAN, 9}}),
              (Strings{"pad MSC_SERIAL 2", "pad BTN_SOUTH 1", "pad ABS_X 200", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_SOUTH, 2}}), Strings{});  // autorepeat
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_TL2, 1}, {EV_ABS, ABS_Z, 255}, {EV_ABS, ABS_HAT0Y, -1}}),
              (Strings{"pad BTN_TL2 1", "pad ABS_Z 255", "pad ABS_HAT0Y -1", "pad SYN_REPORT 0"}));
    // Codes the pad does not have never reach its mirror.
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_C, 1}, {EV_ABS, ABS_THROTTLE, 3}}), Strings{});
    EXPECT_EQ(m.shown(EV_ABS, ABS_X), 200);
    EXPECT_EQ(m.shown(EV_KEY, BTN_C), INT32_MIN);
}

TEST(Mirror, NoTagWhenZero) {
    Mirror m(ds4(), 0);
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_EAST, 1}}), (Strings{"pad BTN_EAST 1", "pad SYN_REPORT 0"}));
}

TEST(Mirror, SwapExchangesThePairs) {
    Mirror m(ds4(), kTagXbox);
    std::vector<OutEvent> out;
    m.setSwap(true, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_EAST 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_WEST, 1}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_NORTH 1", "pad SYN_REPORT 0"}));
    // Swap off while both are held: each is let go on the code it was pressed on, in one batch.
    out.clear();
    m.setSwap(false, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad MSC_SERIAL 2", "pad BTN_SOUTH 1", "pad MSC_SERIAL 2", "pad BTN_EAST 0",
                                            "pad MSC_SERIAL 2", "pad BTN_NORTH 0", "pad MSC_SERIAL 2", "pad BTN_WEST 1",
                                            "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_SOUTH, 0}, {EV_KEY, BTN_WEST, 0}}),
              (Strings{"pad MSC_SERIAL 2", "pad BTN_SOUTH 0", "pad MSC_SERIAL 2", "pad BTN_WEST 0", "pad SYN_REPORT 0"}));
}

TEST(Mirror, InterceptReleasesAndCentres) {
    Mirror m(ds4(), kTagXbox);
    feed(m, {{EV_KEY, BTN_SOUTH, 1}, {EV_ABS, ABS_X, 0}, {EV_ABS, ABS_RZ, 255}});
    std::vector<OutEvent> out;
    m.setIntercept(true, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad MSC_SERIAL 2", "pad BTN_SOUTH 0", "pad ABS_X 128", "pad ABS_RZ 0",
                                            "pad SYN_REPORT 0", "tap ABS_X 0", "tap ABS_RZ 255", "tap SYN_REPORT 0"}));
    // The held button stays suppressed for the menu; new presses go to the tap only.
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_EAST, 1}}), (Strings{"tap MSC_SERIAL 2", "tap BTN_EAST 1", "tap SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_SOUTH, 0}}), Strings{});
    out.clear();
    m.setIntercept(false, &out);
    // The game gets the axes where they are now and not the button still held from the menu.
    EXPECT_EQ(padd_test::fmt(out), (Strings{"tap MSC_SERIAL 2", "tap BTN_EAST 0", "tap ABS_X 128", "tap ABS_RZ 0",
                                            "tap SYN_REPORT 0", "pad ABS_X 0", "pad ABS_RZ 255", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_EAST, 0}}), Strings{});
}

TEST(Mirror, DropReleasesEverything) {
    Mirror m(ds4(), kTagXbox);
    feed(m, {{EV_KEY, BTN_TL, 1}, {EV_ABS, ABS_Y, 255}, {EV_ABS, ABS_HAT0X, 1}});
    std::vector<OutEvent> out;
    m.drop(&out);
    EXPECT_EQ(padd_test::fmt(out),
              (Strings{"pad BTN_TL 0", "pad ABS_Y 128", "pad ABS_HAT0X 0", "pad SYN_REPORT 0"}));
}

TEST(Mirror, SynDroppedWaitsForASync) {
    Mirror m(ds4(), kTagXbox);
    feed(m, {{EV_KEY, BTN_TL, 1}});
    std::vector<OutEvent> out;
    SourceEvent e;
    e.type = EV_SYN;
    e.code = SYN_DROPPED;
    m.process(e, &out);
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_TR, 1}}), Strings{});
    EXPECT_TRUE(m.needsSync());
    out.clear();
    m.sync({BTN_TR, BTN_C}, {{ABS_X, 10}}, &out);
    EXPECT_FALSE(m.needsSync());
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_TL 0", "pad BTN_TR 1", "pad ABS_X 10", "pad SYN_REPORT 0"}));
}

TEST(Mirror, TheHookWithholdsAPressAndItsRelease) {
    Mirror m(ds4(), kTagXbox);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        std::set<uint16_t> keep;
        for (const KeyEdge& e : edges) {
            if (e.down && e.code == BTN_MODE) keep.insert(BTN_MODE);
        }
        return keep;
    });
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_MODE, 1}, {EV_KEY, BTN_TL, 1}}), (Strings{"pad BTN_TL 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(m.withheld(), std::set<uint16_t>{BTN_MODE});
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_MODE, 0}}), Strings{});
    EXPECT_TRUE(m.withheld().empty());
    // Edges are the pad's codes before the swap.
    std::vector<OutEvent> out;
    m.setSwap(true, &out);
    feed(m, {{EV_KEY, BTN_SOUTH, 1}});
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TL, true}, {BTN_MODE, true}, {BTN_MODE, false}, {BTN_SOUTH, true}}));
}

// OA-76 Q10: ABXY Swap by position in each pad's own codes (nano/NanoPadStandard.h's families). An
// Xbox One S pad on its first Bluetooth firmware (045e:02e0) sends X (the left button) as 306, Y (the
// top) as 307 and LB as 308: its 306 and 307 swap, and its LB is no face button, passed untagged.
TEST(Mirror, SwapByPositionInThePadsOwnCodes) {
    SourceCaps legacy;
    legacy.keys = {KEY_MENU, BTN_SOUTH, BTN_EAST, BTN_C, BTN_NORTH, BTN_WEST, BTN_Z, BTN_TL, BTN_TR};
    Mirror m(legacy, kTagXbox, android::bmap::PadCodes::XboxBtLegacy);
    EXPECT_EQ(m.codes(), android::bmap::PadCodes::XboxBtLegacy);
    std::vector<OutEvent> out;
    m.setSwap(true, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_WEST, 1}}), (Strings{"pad BTN_WEST 1", "pad SYN_REPORT 0"}));  // its LB
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_WEST, 0}}), (Strings{"pad BTN_WEST 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_C, 1}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_NORTH 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_C, 0}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_NORTH 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_EAST 1", "pad SYN_REPORT 0"}));
    // Swap off with A held: let go on the swapped code and pressed on its own, in one batch.
    out.clear();
    m.setSwap(false, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad MSC_SERIAL 2", "pad BTN_SOUTH 1", "pad MSC_SERIAL 2", "pad BTN_EAST 0",
                                            "pad SYN_REPORT 0"}));
    // An xpad pad (XInput: X is 307, Y 308) swaps the same codes as a gamepad.rst pad.
    Mirror x(ds4(), kTagXbox, android::bmap::PadCodes::XInput);
    x.setSwap(true, &out);
    EXPECT_EQ(feed(x, {{EV_KEY, BTN_NORTH, 1}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_WEST 1", "pad SYN_REPORT 0"}));
}

// The mirror's first sync adopts the pad (core/Router.h: a pad unmerged, reassigned, or the Merge
// Controllers row pressed on it): a button held then is no press on the mirror, nor to the hotkey
// layer, until it is let go and pressed again. Its stick goes on where it is.
TEST(Mirror, KeysHeldWhenThePadIsAdoptedAreNoPress) {
    Mirror m(ds4(), kTagXbox);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    std::vector<OutEvent> out;
    m.sync({BTN_SOUTH, BTN_MODE}, {{ABS_X, 200}}, &out, /*adopt=*/true);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_X 200", "pad SYN_REPORT 0"}));
    EXPECT_TRUE(seen.empty());
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_SOUTH, 0}, {EV_KEY, BTN_MODE, 0}}), Strings{});
    EXPECT_TRUE(seen.empty());
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_SOUTH, true}}));
    // Intercept turned on and off with an adopted key still held: still nothing when it goes.
    Mirror n(ds4(), kTagXbox);
    out.clear();
    n.sync({BTN_TL}, {}, &out, /*adopt=*/true);
    n.setIntercept(true, &out);
    n.setIntercept(false, &out);
    EXPECT_EQ(padd_test::fmt(out), Strings{});
    EXPECT_EQ(feed(n, {{EV_KEY, BTN_TL, 0}}), Strings{});
}
