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

// An xpad pad: triggers are ABS_Z/ABS_RZ only, no BTN_TL2/BTN_TR2 (parity-10).
SourceCaps xpadCaps(int32_t triggerMax = 255) {
    SourceCaps c;
    c.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR,
              BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR};
    AbsInfo stick;
    stick.min = -32768;
    stick.max = 32767;
    AbsInfo trigger;
    trigger.min = 0;
    trigger.max = triggerMax;
    c.abs[ABS_X] = stick;
    c.abs[ABS_Y] = stick;
    c.abs[ABS_Z] = trigger;
    c.abs[ABS_RX] = stick;
    c.abs[ABS_RY] = stick;
    c.abs[ABS_RZ] = trigger;
    return c;
}

TEST(Mirror, AxisOnlyTriggerSendsTheHookASyntheticKeyAndNoGameKey) {
    Mirror m(xpadCaps(), kTagXbox, android::bmap::PadCodes::XInput);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 127}}), (Strings{"pad ABS_RZ 127", "pad SYN_REPORT 0"}));
    EXPECT_TRUE(seen.empty());
    // Past half travel: one BTN_TR2 press to the hook, and the mirror emits no EV_KEY for it.
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 200}}), (Strings{"pad ABS_RZ 200", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}}));
    EXPECT_EQ(m.shown(EV_KEY, BTN_TR2), INT32_MIN);  // never declared
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 96}}), (Strings{"pad ABS_RZ 96", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen.size(), 1u);
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 95}}), (Strings{"pad ABS_RZ 95", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}, {BTN_TR2, false}}));
}

// The hook keeps the synthetic BTN_TR2 with no chord on (a Custom Button Action's rule on R2):
// the key has no slot, so the axis is what is held back, at rest until the key is let go below
// three eighths, as ButtonActions.h's rule keeps a button from the game while its actions act.
TEST(Mirror, AKeptSyntheticTriggerKeyHoldsItsAxisAtRest) {
    Mirror m(xpadCaps(), kTagXbox, android::bmap::PadCodes::XInput);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{BTN_TR2};
    });
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 127}}), (Strings{"pad ABS_RZ 127", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 200}}), (Strings{"pad ABS_RZ 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}}));
    EXPECT_EQ(m.withheld(), (std::set<uint16_t>{BTN_TR2}));
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 255}}), Strings{});
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 96}}), Strings{});
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 95}}), (Strings{"pad ABS_RZ 95", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}, {BTN_TR2, false}}));
    EXPECT_TRUE(m.withheld().empty());
    // The left trigger is not held back by the right's key.
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_Z, 60}}), (Strings{"pad ABS_Z 60", "pad SYN_REPORT 0"}));
}

// A pad with the key and the axis both: a kept BTN_TR2 holds ABS_RZ at rest with it.
TEST(Mirror, AKeptRealTriggerKeyHoldsItsAxisAtRest) {
    Mirror m(ds4(), kTagXbox);
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        std::set<uint16_t> keep;
        for (const KeyEdge& e : edges) {
            if (e.down && e.code == BTN_TR2) keep.insert(BTN_TR2);
        }
        return keep;
    });
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_TR2, 1}, {EV_ABS, ABS_RZ, 255}}), Strings{});
    EXPECT_EQ(m.shown(EV_ABS, ABS_RZ), 0);
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_TR2, 0}, {EV_ABS, ABS_RZ, 0}}), Strings{});
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 40}}), (Strings{"pad ABS_RZ 40", "pad SYN_REPORT 0"}));
}

// The function button and a full trigger pull in one report (xpad sends buttons before the
// axes in each packet, so gammapad's chord is on when the axis comes): the hook takes the
// synthetic R2 as a chord press and keeps it, and the game never reads the pull, though the
// Router turns the gate's chord on only after this batch (the kept key claims the trigger for
// the chord then, so it is not let through as held from before).
TEST(Mirror, TheFunctionButtonAndATriggerInOneReport) {
    Mirror m(xpadCaps(), kTagXbox, android::bmap::PadCodes::XInput);
    std::vector<KeyEdge> seen;
    bool fn = false;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        std::set<uint16_t> keep;
        // As Chords::keys: function presses first, so a chord pressed in one report counts.
        for (const KeyEdge& e : edges) {
            if (e.code == BTN_MODE) fn = e.down;
        }
        for (const KeyEdge& e : edges) {
            if (e.down && (e.code == BTN_MODE || fn)) keep.insert(e.code);
        }
        return keep;
    });
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_MODE, 1}, {EV_ABS, ABS_RZ, 255}}), Strings{});
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}, {BTN_MODE, true}}));
    std::vector<OutEvent> out;
    m.setTriggerChord(true, &out);  // the Router, after the batch
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(m.shown(EV_ABS, ABS_RZ), 0);
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 200}}), Strings{});
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 0}}), Strings{});  // let go: the chord has it now
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 70}}), Strings{});
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_MODE, 0}}), Strings{});
    m.setTriggerChord(false, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_RZ 70", "pad SYN_REPORT 0"}));
}

// The same on a pad with the key and the axis both (a DualShock 4): its real BTN_TR2 can be
// let go while the axis is still past three eighths, and the chord, which claimed the trigger,
// keeps the rest of that pull from the game, as gammapad's chord on before the axis does.
TEST(Mirror, TheFunctionButtonAndARealTriggerInOneReport) {
    Mirror m(ds4(), kTagXbox);
    bool fn = false;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        std::set<uint16_t> keep;
        for (const KeyEdge& e : edges) {
            if (e.code == BTN_MODE) fn = e.down;
        }
        for (const KeyEdge& e : edges) {
            if (e.down && (e.code == BTN_MODE || fn)) keep.insert(e.code);
        }
        return keep;
    });
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_MODE, 1}, {EV_KEY, BTN_TR2, 1}, {EV_ABS, ABS_RZ, 255}}), Strings{});
    std::vector<OutEvent> out;
    m.setTriggerChord(true, &out);  // the Router, after the batch
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_TR2, 0}, {EV_ABS, ABS_RZ, 150}}), Strings{});
    EXPECT_TRUE(m.withheld().count(BTN_MODE));
    EXPECT_FALSE(m.withheld().count(BTN_TR2));
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 0}}), Strings{});
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_MODE, 0}}), Strings{});
    m.setTriggerChord(false, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 40}}), (Strings{"pad ABS_RZ 40", "pad SYN_REPORT 0"}));
}

TEST(Mirror, TriggerChordBlocksTheAxisAtItsRestValue) {
    Mirror m(xpadCaps(), kTagXbox, android::bmap::PadCodes::XInput);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    std::vector<OutEvent> out;
    m.setTriggerChord(true, &out);
    EXPECT_TRUE(out.empty());
    // Pulled during the chord: the hook hears BTN_TR2 (the hotkey fires), the game reads 0.
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 255}}), Strings{});
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}}));
    EXPECT_EQ(m.shown(EV_ABS, ABS_RZ), 0);
    m.setTriggerChord(false, &out);
    EXPECT_TRUE(out.empty());  // still pulled: its tail stays held back
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 0}}), Strings{});
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 200}}), (Strings{"pad ABS_RZ 200", "pad SYN_REPORT 0"}));
    // Held before the chord: the game's until let go, then the chord's.
    out.clear();
    m.setTriggerChord(true, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 255}}), (Strings{"pad ABS_RZ 255", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 0}}), (Strings{"pad ABS_RZ 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 255}}), Strings{});
    // A part-pulled trigger is taken by the chord and given back at its value.
    Mirror n(xpadCaps(), kTagXbox, android::bmap::PadCodes::XInput);
    EXPECT_EQ(feed(n, {{EV_ABS, ABS_Z, 76}}), (Strings{"pad ABS_Z 76", "pad SYN_REPORT 0"}));
    out.clear();
    n.setTriggerChord(true, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_Z 0", "pad SYN_REPORT 0"}));
    out.clear();
    n.setTriggerChord(false, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_Z 76", "pad SYN_REPORT 0"}));
}

TEST(Mirror, TriggerScaleUsesThePadsOwnRange) {
    // An Xbox One pad's triggers are 0..1023: half travel is 512 there, not 128.
    Mirror m(xpadCaps(1023), kTagXbox, android::bmap::PadCodes::XInput);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    feed(m, {{EV_ABS, ABS_RZ, 511}});
    EXPECT_TRUE(seen.empty());
    feed(m, {{EV_ABS, ABS_RZ, 512}});
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}}));
    feed(m, {{EV_ABS, ABS_RZ, 384}});  // three eighths of 1023, still held
    EXPECT_EQ(seen.size(), 1u);
    feed(m, {{EV_ABS, ABS_RZ, 300}});
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}, {BTN_TR2, false}}));
}

TEST(Mirror, ATriggerWithItsOwnKeyGetsNoSyntheticEdgeButIsBlocked) {
    Mirror m(ds4(), kTagXbox);  // BTN_TR2 and ABS_RZ both
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    std::vector<OutEvent> out;
    m.setTriggerChord(true, &out);
    // The pad's own key edge is the hook's; the axis still reads 0 for the game.
    EXPECT_EQ(feed(m, {{EV_KEY, BTN_TR2, 1}, {EV_ABS, ABS_RZ, 255}}),
              (Strings{"pad BTN_TR2 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}}));
    EXPECT_EQ(m.shown(EV_ABS, ABS_RZ), 0);
}

TEST(Mirror, DropReleasesTheSyntheticTriggerKey) {
    Mirror m(xpadCaps(), kTagXbox, android::bmap::PadCodes::XInput);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    feed(m, {{EV_ABS, ABS_RZ, 255}});
    std::vector<OutEvent> out;
    m.drop(&out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_RZ 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}, {BTN_TR2, false}}));
}

TEST(Mirror, AnAdoptedTriggerIsHeldFromBefore) {
    Mirror m(xpadCaps(), kTagXbox, android::bmap::PadCodes::XInput);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    std::vector<OutEvent> out;
    m.setTriggerChord(true, &out);  // a chord is already on when the pad arrives here
    m.sync({}, {{ABS_RZ, 200}}, &out, /*adopt=*/true);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_RZ 200", "pad SYN_REPORT 0"}));
    EXPECT_TRUE(seen.empty());
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 0}}), (Strings{"pad ABS_RZ 0", "pad SYN_REPORT 0"}));
    EXPECT_TRUE(seen.empty());
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_RZ, 200}}), Strings{});  // pulled afresh: the chord's
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}}));
}

// A pad with both ABS_Z and ABS_BRAKE for the left trigger: either axis fires the synthetic
// key, and both are held back in a chord.
TEST(Mirror, BothTriggerAxesOfASideFeedTheGate) {
    SourceCaps c = xpadCaps();
    AbsInfo brake;
    brake.min = 0;
    brake.max = 255;
    c.abs[ABS_BRAKE] = brake;
    Mirror m(c, kTagXbox, android::bmap::PadCodes::XInput);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    std::vector<OutEvent> out;
    m.setTriggerChord(true, &out);
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_BRAKE, 255}}), Strings{});
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TL2, true}}));
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_Z, 255}}), Strings{});
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_BRAKE, 0}}), Strings{});  // ABS_Z still holds it
    EXPECT_EQ(seen.size(), 1u);
    EXPECT_EQ(feed(m, {{EV_ABS, ABS_Z, 0}}), Strings{});
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TL2, true}, {BTN_TL2, false}}));
}
