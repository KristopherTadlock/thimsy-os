// The browser controls' shared rules (NanoBrowserPad.h, CU-BROWSER-PADS): the layout of each kind of device, what
// the D-pad does in each, the speeds' rules, and the hint.

#include <gtest/gtest.h>

#include <string>

#include "NanoBrowserPad.h"

using namespace android::browserpad;
using android::dpadaxis::Sticks;

TEST(BrowserPad, TheLayoutOfEachDevice) {
    EXPECT_EQ(Layout::Two, layoutOf({true, true}));
    EXPECT_EQ(Layout::Left, layoutOf({true, false}));
    EXPECT_EQ(Layout::Right, layoutOf({false, true}));
    EXPECT_EQ(Layout::None, layoutOf({false, false}));
    // A device that does not say, and one that says it in words.
    EXPECT_EQ(Layout::Two, layoutOf(Sticks()));
    EXPECT_EQ(Layout::Two, layoutOf(android::dpadaxis::parseSticks("")));
    EXPECT_EQ(Layout::None, layoutOf(android::dpadaxis::parseSticks("none")));
}

TEST(BrowserPad, NamesReadBack) {
    for (Layout l : kLayouts) {
        Layout back = l == Layout::Two ? Layout::None : Layout::Two;
        EXPECT_TRUE(parse(name(l), &back));
        EXPECT_EQ(l, back);
    }
    Layout l = Layout::Left;
    EXPECT_FALSE(parse("", &l));
    EXPECT_FALSE(parse("both", &l));
    EXPECT_EQ(Layout::Left, l);
}

TEST(BrowserPad, CursorModeFromTheStartWhereAStickIsMissing) {
    for (Layout l : kLayouts) EXPECT_EQ(l != Layout::Two, startsInCursorMode(l)) << name(l);
}

TEST(BrowserPad, WhatTheDpadDoes) {
    for (Layout l : {Layout::Two, Layout::None}) {
        EXPECT_EQ(DpadUse::Arrows, dpadUse(l, false, false));
        EXPECT_EQ(DpadUse::Pointer, dpadUse(l, true, false));
        EXPECT_EQ(DpadUse::Scroll, dpadUse(l, false, true));
        EXPECT_EQ(DpadUse::Scroll, dpadUse(l, true, true));
    }
    for (Layout l : {Layout::Left, Layout::Right}) {
        EXPECT_EQ(DpadUse::Arrows, dpadUse(l, false, false));
        EXPECT_EQ(DpadUse::Scroll, dpadUse(l, true, false));
        EXPECT_EQ(DpadUse::Scroll, dpadUse(l, false, true));
        EXPECT_EQ(DpadUse::Arrows, dpadUse(l, true, true));
    }
}

TEST(BrowserPad, TriggersAndSticks) {
    for (Layout l : kLayouts) {
        EXPECT_EQ(l == Layout::None, triggersScroll(l)) << name(l);
        EXPECT_EQ(l == Layout::Left, leftStickPoints(l)) << name(l);
    }
}

TEST(BrowserPad, TheRampTakesASecond) {
    EXPECT_EQ(0.0, ramp(-5));
    EXPECT_EQ(0.0, ramp(0));
    EXPECT_EQ(0.5, ramp(500));
    EXPECT_EQ(1.0, ramp(1000));
    EXPECT_EQ(1.0, ramp(60000));
}

TEST(BrowserPad, WhenTheRampStartsAgain) {
    for (Layout l : kLayouts) {
        EXPECT_FALSE(rampRestarts(l, 1, 0, 1, 0)) << name(l);
        EXPECT_TRUE(rampRestarts(l, 0, 0, 1, 0)) << name(l);
        EXPECT_TRUE(rampRestarts(l, 1, 0, 0, 0)) << name(l);
        EXPECT_EQ(l == Layout::Two, rampRestarts(l, 1, 0, 1, 1)) << name(l);   // the thumb rolls on
        EXPECT_EQ(l == Layout::Two, rampRestarts(l, 1, 1, 0, 1)) << name(l);
    }
}

TEST(BrowserPad, AHeldDpadThatChangesItsUseStartsSlowly) {
    for (Layout l : kLayouts) {
        EXPECT_FALSE(useRestarts(l, DpadUse::Pointer, DpadUse::Pointer)) << name(l);
        EXPECT_EQ(l != Layout::Two, useRestarts(l, DpadUse::Scroll, DpadUse::Pointer)) << name(l);
        EXPECT_EQ(l != Layout::Two, useRestarts(l, DpadUse::Arrows, DpadUse::Scroll)) << name(l);
    }
}

TEST(BrowserPad, SelectAndXReloadsWhereAStickIsMissing) {
    for (Layout l : kLayouts) EXPECT_EQ(l != Layout::Two, selectReloads(l)) << name(l);
}

TEST(BrowserPad, ADiagonalIsNoFaster) {
    EXPECT_EQ(1.0, diagonal(Layout::Two, 1, 1));
    for (Layout l : {Layout::Left, Layout::Right, Layout::None}) {
        EXPECT_EQ(1.0, diagonal(l, 1, 0));
        EXPECT_EQ(1.0, diagonal(l, 0, -1));
        const double part = diagonal(l, 1, -1);
        EXPECT_NEAR(1.0, 2 * part * part, 0.001);
    }
}

TEST(BrowserPad, ATapScrollsOneStep) {
    for (Layout l : {Layout::Left, Layout::Right, Layout::None}) {
        EXPECT_TRUE(stepsAtOnce(l, 0, 1));
        EXPECT_TRUE(stepsAtOnce(l, 1, -1));
        EXPECT_FALSE(stepsAtOnce(l, 1, 1));
        EXPECT_FALSE(stepsAtOnce(l, 1, 0));
    }
    EXPECT_FALSE(stepsAtOnce(Layout::Two, 0, 1));
}

TEST(BrowserPad, TheHint) {
    Layout l = Layout::Two;
    EXPECT_FALSE(parseHint("two", &l));
    EXPECT_FALSE(parseHint("", &l));
    for (Layout want : {Layout::Left, Layout::Right, Layout::None}) {
        EXPECT_TRUE(parseHint(name(want), &l));
        EXPECT_EQ(want, l);
    }
    EXPECT_STREQ(hint(Layout::Left), hint(Layout::Right));
    EXPECT_NE(std::string(hint(Layout::Left)), hint(Layout::None));
}
