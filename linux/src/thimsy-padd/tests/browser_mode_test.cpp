// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Browser Mode (core/BrowserMode.h; CU-BROWSER): every row of browser.json, the chords, cursor
// mode, the low-memory silence, the hotkey combo's rules (gammapad's onButton), a clean switch
// off, and the layouts for a device that lacks a stick (nano/NanoBrowserPad.h, CU-BROWSER-PADS).
#include "core/BrowserMode.h"

#include <linux/input.h>

#include <cmath>
#include <string>
#include <vector>

#include "NanoBrowserPad.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"

using namespace padd;
namespace bp = android::browserpad;

namespace {
Layout layout() {
    Layout l;
    l.padKeys = {BTN_SOUTH, BTN_EAST, BTN_WEST, BTN_NORTH, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2,
                 BTN_THUMBL, BTN_THUMBR, BTN_SELECT, BTN_START,
                 BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT};
    for (uint16_t a : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) l.padAbs[a] = AbsInfo{0, kStickMin, kStickMax, 16, 128, 0};
    for (uint16_t a : {ABS_HAT0X, ABS_HAT0Y}) l.padAbs[a] = AbsInfo{0, -1, 1, 0, 0, 0};
    for (uint16_t a : {ABS_Z, ABS_RZ}) l.padAbs[a] = AbsInfo{0, kTriggerMin, kTriggerMax, 0, 0, 0};
    return l;
}
BrowserMode on(bool low = false, bp::Layout own = bp::Layout::Two) {
    BrowserMode m;
    m.configure(layout(), own, low);
    m.setCombo(android::hkcombo::startSelect(), false);   // chosen: it is Off by default
    std::vector<OutEvent> out;
    m.setActive(true, 0, &out);
    return m;
}
std::vector<OutEvent> batch(std::initializer_list<OutEvent> evs) {
    std::vector<OutEvent> v(evs);
    v.push_back(OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0});
    return v;
}
OutEvent key(uint16_t c, int v) { return OutEvent{Dev::Pad, EV_KEY, c, v}; }
OutEvent absEv(uint16_t c, int v) { return OutEvent{Dev::Pad, EV_ABS, c, v}; }
bool has(const std::vector<OutEvent>& evs, Dev d, uint16_t type, uint16_t code, int value) {
    for (const OutEvent& e : evs)
        if (e.dev == d && e.type == type && e.code == code && e.value == value) return true;
    return false;
}
std::vector<OutEvent> feed(BrowserMode& m, std::vector<OutEvent> evs, int64_t ms = 0) {
    m.filter(&evs, ms * 1000000);
    return evs;
}
// The sum of an axis' steps over the ticks from FROM ms to TO ms, both ends included.
int sum(BrowserMode& m, uint16_t rel, int64_t from, int64_t to) {
    int n = 0;
    for (int64_t t = from; t <= to; t += 16) {
        std::vector<OutEvent> out;
        m.tick(t * 1000000, &out);
        for (const OutEvent& e : out)
            if (e.type == EV_REL && e.code == rel) n += e.value;
    }
    return n;
}
void cursorOn(BrowserMode& m) {
    feed(m, batch({key(BTN_SELECT, 1), key(BTN_SOUTH, 1)}));
    feed(m, batch({key(BTN_SOUTH, 0), key(BTN_SELECT, 0)}));
}
}  // namespace

TEST(BrowserMode, FaceButtonsAndAddress) {
    BrowserMode m = on();
    auto evs = feed(m, batch({key(BTN_SOUTH, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
    EXPECT_FALSE(has(evs, Dev::Pad, EV_KEY, BTN_SOUTH, 1));   // consumed
    evs = feed(m, batch({key(BTN_SOUTH, 0), key(BTN_EAST, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 0));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_BACK, 1));
    evs = feed(m, batch({key(BTN_EAST, 0), key(BTN_WEST, 1), key(BTN_NORTH, 1), key(BTN_START, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_R, 1));       // X: Ctrl+R
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTCTRL, 1));
    evs = feed(m, batch({key(BTN_START, 0)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_L, 1));       // Start: Ctrl+L, on its release
}

// Y and Select+Y (CU-BROWSER-SPEED-1 and 2): Cog's Ctrl+Shift+B and Ctrl+Shift+M, on a low-memory
// device too, and keys Thimsy Gamepad's keyboard has.
TEST(BrowserMode, AdsAndPages) {
    for (bool low : {false, true}) {
        BrowserMode m = on(low);
        auto evs = feed(m, batch({key(BTN_NORTH, 1)}));
        EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTCTRL, 1)) << low;
        EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTSHIFT, 1)) << low;
        EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_B, 1)) << low;
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_M, 1)) << low;
        EXPECT_FALSE(has(evs, Dev::Pad, EV_KEY, BTN_NORTH, 1)) << low;   // consumed
        feed(m, batch({key(BTN_NORTH, 0), key(BTN_SELECT, 1)}));
        evs = feed(m, batch({key(BTN_NORTH, 1)}));
        EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_M, 1)) << low;
        EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTSHIFT, 1)) << low;
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_B, 1)) << low;
    }
    for (uint16_t k : {KEY_B, KEY_M}) EXPECT_TRUE(BrowserMode::outputKeys().count(k)) << k;
}

TEST(BrowserMode, TabsAndChords) {
    BrowserMode m = on();
    auto evs = feed(m, batch({key(BTN_TR, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_TAB, 1));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTSHIFT, 1));
    evs = feed(m, batch({key(BTN_TR, 0), key(BTN_TL, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTSHIFT, 1));   // L1: Ctrl+Shift+Tab
    // Not the hotkey combo's (Start + Select here): the stick clicks act on the press.
    evs = feed(m, batch({key(BTN_TL, 0), key(BTN_THUMBL, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_W, 1));           // L3: Ctrl+W
    evs = feed(m, batch({key(BTN_THUMBL, 0), key(BTN_THUMBR, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_T, 1));           // R3: Ctrl+T
    evs = feed(m, batch({key(BTN_THUMBR, 0)}));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_T, 1));
    // Select+L1/R1, and Select held shows the tab bar (F13).
    evs = feed(m, batch({key(BTN_SELECT, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_F13, 1));
    evs = feed(m, batch({key(BTN_TL, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_W, 1));
    evs = feed(m, batch({key(BTN_TL, 0), key(BTN_TR, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_T, 1));
    evs = feed(m, batch({key(BTN_TR, 0), key(BTN_SELECT, 0)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_F13, 0));
}

namespace {
android::hkcombo::Combo stickCombo() {
    return android::hkcombo::resolve("BUTTON_THUMBL+BUTTON_THUMBR", "", /*stickClicks=*/true);
}
bool anyTab(const std::vector<OutEvent>& evs) {
    return has(evs, Dev::Keys, EV_KEY, KEY_W, 1) || has(evs, Dev::Keys, EV_KEY, KEY_T, 1);
}
}  // namespace

// No combo chosen (the default): L3 and R3 act as they are pressed, also held together.
TEST(BrowserMode, WithNoComboTheStickClicksActAtOnce) {
    BrowserMode m = on();
    m.setCombo(android::hkcombo::resolve("", "", true), false);
    EXPECT_TRUE(has(feed(m, batch({key(BTN_THUMBL, 1)})), Dev::Keys, EV_KEY, KEY_W, 1));
    EXPECT_TRUE(has(feed(m, batch({key(BTN_THUMBR, 1)})), Dev::Keys, EV_KEY, KEY_T, 1));
    EXPECT_TRUE(has(feed(m, batch({key(BTN_SOUTH, 1)})), Dev::Keys, EV_KEY, KEY_ENTER, 1));   // no chord
    EXPECT_FALSE(anyTab(feed(m, batch({key(BTN_THUMBL, 0), key(BTN_THUMBR, 0)}))));
}

// Start too (CU-COMBO-DEFAULT-4): only where it is one of a combo's two does its Ctrl+L wait.
TEST(BrowserMode, StartInNoComboOpensTheAddressBarAtThePress) {
    for (const bool sticks : {false, true}) {   // nothing chosen, and L3 + R3 alone
        BrowserMode m = on();
        m.setCombo(sticks ? stickCombo() : android::hkcombo::resolve("", "", true), false);
        EXPECT_TRUE(has(feed(m, batch({key(BTN_START, 1)})), Dev::Keys, EV_KEY, KEY_L, 1)) << sticks;
        EXPECT_FALSE(has(feed(m, batch({key(BTN_START, 0)})), Dev::Keys, EV_KEY, KEY_L, 1)) << sticks;
        // With Select held it is no chord: Select stays the tab bar's.
        feed(m, batch({key(BTN_SELECT, 1)}));
        auto evs = feed(m, batch({key(BTN_START, 1)}));
        EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_L, 1)) << sticks;
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_F13, 0)) << sticks;
        feed(m, batch({key(BTN_START, 0), key(BTN_SELECT, 0)}));
    }
    BrowserMode m = on();   // beside L3 + R3, for a controller without stick clicks: on the release
    m.setCombo(stickCombo(), true);
    EXPECT_FALSE(has(feed(m, batch({key(BTN_START, 1)})), Dev::Keys, EV_KEY, KEY_L, 1));
    EXPECT_TRUE(has(feed(m, batch({key(BTN_START, 0)})), Dev::Keys, EV_KEY, KEY_L, 1));
}

TEST(BrowserMode, StickClickComboNeverClosesOrOpensATab) {
    // gammapad's onButton: a stick click of the combo waits for its release, and is dropped when
    // the other one is pressed meanwhile; pressed together (either order) they are the chord.
    for (bool lFirst : {true, false}) {
        BrowserMode m = on();
        m.setCombo(stickCombo(), false);
        const uint16_t first = lFirst ? BTN_THUMBL : BTN_THUMBR;
        const uint16_t second = lFirst ? BTN_THUMBR : BTN_THUMBL;
        auto evs = feed(m, batch({key(first, 1)}), 0);
        EXPECT_FALSE(anyTab(evs)) << lFirst;
        evs = feed(m, batch({key(second, 1)}), 50);
        EXPECT_FALSE(anyTab(evs)) << lFirst;
        evs = feed(m, batch({key(first, 0)}), 900);
        EXPECT_FALSE(anyTab(evs)) << lFirst;
        evs = feed(m, batch({key(second, 0)}), 950);
        EXPECT_FALSE(anyTab(evs)) << lFirst;
        // After the chord, one alone acts on its release.
        evs = feed(m, batch({key(BTN_THUMBL, 1)}), 1000);
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_W, 1));
        evs = feed(m, batch({key(BTN_THUMBL, 0)}), 1100);
        EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_W, 1));
    }
}

TEST(BrowserMode, NoTimeDecidesWhetherTheStickClicksAreTheCombo) {
    BrowserMode m = on();
    m.setCombo(stickCombo(), false);
    feed(m, batch({key(BTN_THUMBL, 1)}), 0);
    auto evs = feed(m, batch({key(BTN_THUMBR, 1)}), 500);   // long after the first
    EXPECT_FALSE(anyTab(evs));
    // The chord: the hotkey layer has the rest of the pad.
    evs = feed(m, batch({key(BTN_SOUTH, 1)}), 550);
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
    feed(m, batch({key(BTN_SOUTH, 0)}), 560);
    evs = feed(m, batch({key(BTN_THUMBR, 0)}), 600);
    EXPECT_FALSE(anyTab(evs));
    evs = feed(m, batch({key(BTN_THUMBL, 0)}), 700);
    EXPECT_FALSE(anyTab(evs));
    // Over: the pad drives the browser again.
    evs = feed(m, batch({key(BTN_SOUTH, 1)}), 800);
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
}

TEST(BrowserMode, AStickClickAgainWhileTheOtherIsHeldClosesNoTab) {
    // One of the two is clicked again while the other stays down: still the chord, however late.
    for (const uint16_t again : {uint16_t(BTN_THUMBL), uint16_t(BTN_THUMBR)}) {
        const uint16_t other = again == BTN_THUMBL ? BTN_THUMBR : BTN_THUMBL;
        BrowserMode m = on();
        m.setCombo(stickCombo(), false);
        feed(m, batch({key(again, 1)}), 0);
        feed(m, batch({key(other, 1)}), 500);
        EXPECT_FALSE(anyTab(feed(m, batch({key(again, 0)}), 560)));
        EXPECT_FALSE(anyTab(feed(m, batch({key(again, 1)}), 620)));
        auto evs = feed(m, batch({key(BTN_SOUTH, 1)}), 650);
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1)) << again;
        feed(m, batch({key(BTN_SOUTH, 0)}), 660);
        EXPECT_FALSE(anyTab(feed(m, batch({key(again, 0)}), 700)));
        EXPECT_FALSE(anyTab(feed(m, batch({key(other, 0)}), 750)));
        BrowserMode n = on();
        n.setCombo(stickCombo(), false);
        feed(n, batch({key(again, 1)}), 0);
        feed(n, batch({key(other, 1)}), 500);
        EXPECT_FALSE(anyTab(feed(n, batch({key(again, 0)}), 600)));
        EXPECT_FALSE(anyTab(feed(n, batch({key(again, 1)}), 900)));
        evs = feed(n, batch({key(BTN_SOUTH, 1)}), 950);
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1)) << again;
        feed(n, batch({key(BTN_SOUTH, 0)}), 960);
        EXPECT_FALSE(anyTab(feed(n, batch({key(again, 0)}), 1000)));
        EXPECT_FALSE(anyTab(feed(n, batch({key(other, 0)}), 1100)));
        // Both up: one alone acts again.
        feed(n, batch({key(again, 1)}), 1200);
        EXPECT_TRUE(anyTab(feed(n, batch({key(again, 0)}), 1300)));
    }
}

TEST(BrowserMode, SelectHeldIntoTheStickClickComboIsNoModifierAfterIt) {
    BrowserMode m = on();
    m.setCombo(stickCombo(), false);
    feed(m, batch({key(BTN_SELECT, 1)}), 0);
    feed(m, batch({key(BTN_THUMBL, 1)}), 100);
    auto evs = feed(m, batch({key(BTN_THUMBR, 1)}), 150);
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_F13, 0));   // the tab bar goes
    feed(m, batch({key(BTN_THUMBL, 0), key(BTN_THUMBR, 0)}), 400);
    // With the tab bar gone, L1 is the previous tab and not Select + L1, which closes this one.
    evs = feed(m, batch({key(BTN_TL, 1)}), 500);
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_TAB, 1));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_W, 1));
    feed(m, batch({key(BTN_TL, 0), key(BTN_SELECT, 0)}), 600);
    // Pressed again it is Select.
    evs = feed(m, batch({key(BTN_SELECT, 1)}), 700);
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_F13, 1));
    evs = feed(m, batch({key(BTN_TL, 1)}), 800);
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_W, 1));
}

TEST(BrowserMode, StartSelectComboNeverOpensTheAddressBar) {
    BrowserMode m = on();   // Start + Select chosen
    // Start alone: Ctrl+L on its release, not its press.
    auto evs = feed(m, batch({key(BTN_START, 1)}));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_L, 1));
    evs = feed(m, batch({key(BTN_START, 0)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_L, 1));
    // Start + Select (either order): the chord, no Ctrl+L, the tab bar let go, and nothing pressed
    // meanwhile (a hotkey button) reaches the browser.
    for (bool startFirst : {true, false}) {
        evs = feed(m, batch({key(startFirst ? BTN_START : BTN_SELECT, 1)}));
        evs = feed(m, batch({key(startFirst ? BTN_SELECT : BTN_START, 1)}));
        if (!startFirst) {
            EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_F13, 0));   // the tab bar let go
        }
        evs = feed(m, batch({key(BTN_SOUTH, 1), key(BTN_TR, 1)}));
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_TAB, 1));
        evs = feed(m, batch({key(BTN_SOUTH, 0), key(BTN_TR, 0), key(BTN_START, 0)}));
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_L, 1)) << startFirst;
        evs = feed(m, batch({key(BTN_SELECT, 0)}));
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_L, 1)) << startFirst;
        // Both up: the browser's again.
        evs = feed(m, batch({key(BTN_SOUTH, 1)}));
        EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1)) << startFirst;
        feed(m, batch({key(BTN_SOUTH, 0)}));
    }
}

// L3 + R3 is the combo, and Start + Select one beside it for a controller without stick clicks.
TEST(BrowserMode, StartSelectBesideTheStickClicksIsAChordToo) {
    BrowserMode m = on();
    m.setCombo(stickCombo(), true);
    auto evs = feed(m, batch({key(BTN_START, 1)}));
    evs = feed(m, batch({key(BTN_SELECT, 1)}));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_F13, 1));   // no tab bar
    evs = feed(m, batch({key(BTN_TR, 1), key(BTN_SOUTH, 1)}));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_T, 1));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
    EXPECT_FALSE(m.cursorMode());
    evs = feed(m, batch({key(BTN_TR, 0), key(BTN_SOUTH, 0), key(BTN_START, 0), key(BTN_SELECT, 0)}));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_L, 1));   // nor the address bar
    // The stick clicks are the chord as well, and each pair ends with its own two.
    feed(m, batch({key(BTN_THUMBL, 1), key(BTN_THUMBR, 1)}));
    evs = feed(m, batch({key(BTN_THUMBL, 0), key(BTN_THUMBR, 0)}));
    EXPECT_FALSE(anyTab(evs));
    evs = feed(m, batch({key(BTN_SOUTH, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
    feed(m, batch({key(BTN_SOUTH, 0)}));
    // The controller has gone: Start and Select are the browser's again.
    m.setCombo(stickCombo(), false);
    evs = feed(m, batch({key(BTN_START, 1), key(BTN_SELECT, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_L, 1));
}

TEST(BrowserMode, LowMemoryTabOutputsSilent) {
    BrowserMode m = on(true);
    for (uint16_t c : {BTN_TL, BTN_TR, BTN_THUMBL}) {
        auto evs = feed(m, batch({key(c, 1)}));
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_TAB, 1)) << c;
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_W, 1)) << c;
        feed(m, batch({key(c, 0)}));
    }
    auto evs = feed(m, batch({key(BTN_THUMBR, 1)}));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_T, 1));
    evs = feed(m, batch({key(BTN_THUMBR, 0)}));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_T, 1));
    evs = feed(m, batch({key(BTN_SOUTH, 1)}));   // the rest still works
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
}

TEST(BrowserMode, DpadArrowsCursorAndScroll) {
    BrowserMode m = on();
    auto evs = feed(m, batch({absEv(ABS_HAT0Y, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_DOWN, 1));
    evs = feed(m, batch({absEv(ABS_HAT0Y, 0)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_DOWN, 0));
    // Select+A: cursor mode; A clicks, d-pad moves, X right-clicks.
    feed(m, batch({key(BTN_SELECT, 1), key(BTN_SOUTH, 1)}));
    EXPECT_TRUE(m.cursorMode());
    feed(m, batch({key(BTN_SOUTH, 0), key(BTN_SELECT, 0)}));
    evs = feed(m, batch({key(BTN_SOUTH, 1), key(BTN_WEST, 1)}));
    EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, BTN_LEFT, 1));
    EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, BTN_RIGHT, 1));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
    feed(m, batch({key(BTN_SOUTH, 0), key(BTN_WEST, 0), absEv(ABS_HAT0X, 1)}), 16);
    std::vector<OutEvent> out;
    m.tick(32 * 1000000, &out);
    EXPECT_TRUE(has(out, Dev::Mouse, EV_REL, REL_X, 2));   // its slow start
    feed(m, batch({absEv(ABS_HAT0X, 0)}), 48);
    // Select+d-pad scrolls.
    feed(m, batch({key(BTN_SELECT, 1), absEv(ABS_HAT0Y, 1)}), 64);
    bool wheel = false;
    for (int64_t t = 80; t <= 2000 && !wheel; t += 16) {
        out.clear();
        m.tick(t * 1000000, &out);
        wheel = has(out, Dev::Mouse, EV_REL, REL_WHEEL, -1);
    }
    EXPECT_TRUE(wheel);
}

TEST(BrowserMode, SticksAndTriggers) {
    BrowserMode m = on();
    auto evs = feed(m, batch({key(BTN_TR2, 1), key(BTN_TL2, 1)}));
    EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, BTN_LEFT, 1));
    EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, BTN_RIGHT, 1));
    feed(m, batch({key(BTN_TR2, 0), key(BTN_TL2, 0), absEv(ABS_RX, kStickMax)}), 16);
    std::vector<OutEvent> out;
    m.tick(32 * 1000000, &out);
    bool moved = false;
    for (const OutEvent& e : out) moved = moved || (e.type == EV_REL && e.code == REL_X && e.value > 0);
    EXPECT_TRUE(moved);
    feed(m, batch({absEv(ABS_RX, 0), absEv(ABS_Y, kStickMax)}), 48);
    bool wheel = false;
    for (int64_t t = 64; t <= 2000 && !wheel; t += 16) {
        out.clear();
        m.tick(t * 1000000, &out);
        wheel = has(out, Dev::Mouse, EV_REL, REL_WHEEL, -1);
    }
    EXPECT_TRUE(wheel);   // left stick down scrolls down (wheel -1)
}

TEST(BrowserMode, OffPassesTheFaceTagWithItsButton) {
    // Off (no browser in front), every game gets the pad as Merger wrote it: a face button's
    // MSC_SERIAL tag stays right before the button (Router::emitPad runs this filter first).
    BrowserMode m;
    m.configure(layout(), bp::Layout::Two, false);
    const OutEvent tag{Dev::Pad, EV_MSC, MSC_SERIAL, 1};
    auto evs = feed(m, batch({tag, key(BTN_SOUTH, 1)}));
    ASSERT_EQ(evs.size(), 3u);
    EXPECT_EQ(evs[0], tag);
    EXPECT_EQ(evs[1], key(BTN_SOUTH, 1));
    evs = feed(m, batch({tag, key(BTN_SOUTH, 0), tag, key(BTN_EAST, 1)}));
    ASSERT_EQ(evs.size(), 5u);
    EXPECT_EQ(evs[0], tag);
    EXPECT_EQ(evs[1], key(BTN_SOUTH, 0));
    EXPECT_EQ(evs[2], tag);
    EXPECT_EQ(evs[3], key(BTN_EAST, 1));
    // On, a consumed button's tag goes with it.
    std::vector<OutEvent> out;
    m.setActive(true, 0, &out);
    feed(m, batch({tag, key(BTN_EAST, 0)}));
    evs = feed(m, batch({tag, key(BTN_SOUTH, 1)}));
    EXPECT_FALSE(has(evs, Dev::Pad, EV_MSC, MSC_SERIAL, 1));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
}

TEST(BrowserMode, SwitchOffReleasesAndSuppresses) {
    BrowserMode m = on();
    feed(m, batch({key(BTN_SOUTH, 1), key(BTN_TR2, 1)}));
    std::vector<OutEvent> out;
    m.setActive(false, 0, &out);
    EXPECT_TRUE(has(out, Dev::Keys, EV_KEY, KEY_ENTER, 0));
    EXPECT_TRUE(has(out, Dev::Mouse, EV_KEY, BTN_LEFT, 0));
    // Held across the switch: the release passes to the pad, a re-press while still held does not
    // reach the browser when it comes back.
    auto evs = feed(m, batch({key(BTN_SOUTH, 0)}));
    EXPECT_TRUE(has(evs, Dev::Pad, EV_KEY, BTN_SOUTH, 0));
    feed(m, batch({key(BTN_TR2, 0)}));
    // Off: everything passes.
    evs = feed(m, batch({key(BTN_SOUTH, 1)}));
    EXPECT_TRUE(has(evs, Dev::Pad, EV_KEY, BTN_SOUTH, 1));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
}

// ---- gammapad's speeds and dead zones (its BrowserMode.cpp) ----

TEST(BrowserMode, TheCursorIsTwelvePixelsATickOnASquareCurve) {
    BrowserMode m = on();
    feed(m, batch({absEv(ABS_RX, kStickMax)}), 0);
    EXPECT_EQ(sum(m, REL_X, 0, 9 * 16), 120);   // 10 ticks
    feed(m, batch({absEv(ABS_RX, kStickMax / 2)}), 160);
    EXPECT_NEAR(sum(m, REL_X, 160, 160 + 39 * 16), 120, 1);   // half over: a quarter of the speed
}

TEST(BrowserMode, TheDeadZonesAreRoundForTheCursorAndPerAxisForTheWheel) {
    BrowserMode m = on();
    feed(m, batch({absEv(ABS_RX, 4096)}), 0);
    EXPECT_EQ(m.nextDeadlineNs(), -1);   // at the edge: no step due, so padd does not wake for it
    feed(m, batch({absEv(ABS_RY, 4096)}), 0);   // together beyond it, though neither is alone
    EXPECT_EQ(m.nextDeadlineNs(), 0);
    feed(m, batch({absEv(ABS_RX, 0), absEv(ABS_RY, 0)}), 16);
    sum(m, REL_X, 16, 32);
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    feed(m, batch({absEv(ABS_X, 6000), absEv(ABS_Y, 6000)}), 48);
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    feed(m, batch({absEv(ABS_Y, 20000)}), 48);
    EXPECT_EQ(m.nextDeadlineNs(), 48 * 1000000);
    EXPECT_EQ(sum(m, REL_HWHEEL, 48, 48 + 200 * 16), 0);   // X alone is inside its own dead zone
}

TEST(BrowserMode, WithOnlyALeftStickOfItsOwnAControllersRightStickIsTheCursorToo) {
    BrowserMode m;
    m.configure(layout(), bp::Layout::Left, false);
    std::vector<OutEvent> out;
    m.setActive(true, 0, &out);
    feed(m, batch({absEv(ABS_X, kStickMax)}), 0);
    EXPECT_EQ(sum(m, REL_X, 0, 9 * 16), 120);
    feed(m, batch({absEv(ABS_X, 0), absEv(ABS_RX, kStickMax)}), 160);
    EXPECT_EQ(sum(m, REL_X, 160, 160 + 9 * 16), 120);
    feed(m, batch({absEv(ABS_RX, 0)}), 320);
    sum(m, REL_X, 320, 320);
    EXPECT_EQ(m.nextDeadlineNs(), -1);
}

TEST(BrowserMode, TheWheelIsHalfAStepATickAndForgetsAPartStep) {
    BrowserMode m = on();
    feed(m, batch({absEv(ABS_Y, kStickMax)}), 0);
    EXPECT_EQ(sum(m, REL_WHEEL, 0, 19 * 16), -10);   // 20 ticks down
    EXPECT_EQ(sum(m, REL_WHEEL, 320, 320), 0);       // half a step waits
    feed(m, batch({absEv(ABS_Y, 0)}), 336);
    sum(m, REL_WHEEL, 336, 336);
    feed(m, batch({absEv(ABS_Y, kStickMax)}), 352);
    EXPECT_EQ(sum(m, REL_WHEEL, 352, 352), 0);       // and is not kept over the stop
    EXPECT_EQ(sum(m, REL_WHEEL, 368, 368), -1);
}

TEST(BrowserMode, TheDpadsPointerSpeedsUpOverASecond) {
    BrowserMode m = on();
    cursorOn(m);
    feed(m, batch({absEv(ABS_HAT0X, 1)}), 1000);
    EXPECT_EQ(sum(m, REL_X, 1000, 1000), 2);
    EXPECT_NEAR(sum(m, REL_X, 1016, 1500), 141, 1);     // 31 ticks, 2 to 7 pixels
    sum(m, REL_X, 1516, 1996);
    EXPECT_EQ(sum(m, REL_X, 2012, 2012 + 9 * 16), 120);   // full speed from a second on
    feed(m, batch({absEv(ABS_HAT0X, -1)}), 3000);          // another direction starts again
    EXPECT_NEAR(sum(m, REL_X, 3000, 3000), -2, 1);
}

TEST(BrowserMode, SelectAndDpadScrollEvenInCursorModeAndAddToTheStick) {
    BrowserMode m = on();
    cursorOn(m);
    feed(m, batch({key(BTN_SELECT, 1), absEv(ABS_HAT0Y, 1)}), 1000);
    EXPECT_EQ(sum(m, REL_Y, 1000, 3000), 0);   // Select has the d-pad: the pointer stays
    // From a second on 0.5 a tick; with the stick fully over it is 1.
    EXPECT_EQ(sum(m, REL_WHEEL, 3016, 3016 + 19 * 16), -10);
    feed(m, batch({absEv(ABS_Y, kStickMax)}), 3336);
    EXPECT_EQ(sum(m, REL_WHEEL, 3336, 3336 + 9 * 16), -10);
}

TEST(BrowserMode, ADpadHeldForArrowsAsksForNoSteps) {
    BrowserMode m = on();
    feed(m, batch({absEv(ABS_HAT0Y, 1)}), 0);
    EXPECT_EQ(m.nextDeadlineNs(), -1);
}

// ---- triggers around the hotkey combo ----

TEST(BrowserMode, ATriggerHeldThroughTheComboClicksOnTheNextPull) {
    for (const uint16_t code : {uint16_t(ABS_RZ), uint16_t(ABS_Z)}) {
        const uint16_t button = code == ABS_RZ ? BTN_LEFT : BTN_RIGHT;
        BrowserMode m = on();
        auto evs = feed(m, batch({absEv(code, kTriggerMax)}));
        EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, button, 1));
        feed(m, batch({key(BTN_START, 1)}));
        evs = feed(m, batch({key(BTN_SELECT, 1)}));
        EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, button, 0));   // the chord lets the click go
        // Let go while the combo is held, then the combo: the next pull clicks, once.
        feed(m, batch({absEv(code, 0)}));
        feed(m, batch({key(BTN_START, 0), key(BTN_SELECT, 0)}));
        evs = feed(m, batch({absEv(code, kTriggerMax)}));
        EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, button, 1));
        evs = feed(m, batch({absEv(code, 0)}));
        EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, button, 0));
        // Held past the combo's end: nothing until it has been let go.
        feed(m, batch({absEv(code, kTriggerMax)}));
        feed(m, batch({key(BTN_START, 1)}));
        feed(m, batch({key(BTN_SELECT, 1)}));
        feed(m, batch({key(BTN_START, 0), key(BTN_SELECT, 0)}));
        evs = feed(m, batch({absEv(code, kTriggerMax - 1)}));
        EXPECT_FALSE(has(evs, Dev::Mouse, EV_KEY, button, 1));
        feed(m, batch({absEv(code, 0)}));
        evs = feed(m, batch({absEv(code, kTriggerMax)}));
        EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, button, 1));
    }
}

TEST(BrowserMode, ATriggerPulledDuringTheComboIsTheHotkeyLayers) {
    for (const uint16_t code : {uint16_t(ABS_RZ), uint16_t(ABS_Z)}) {
        const uint16_t button = code == ABS_RZ ? BTN_LEFT : BTN_RIGHT;
        BrowserMode m = on();
        feed(m, batch({key(BTN_START, 1)}));
        feed(m, batch({key(BTN_SELECT, 1)}));
        auto evs = feed(m, batch({absEv(code, kTriggerMax)}));
        EXPECT_FALSE(has(evs, Dev::Mouse, EV_KEY, button, 1));
        feed(m, batch({key(BTN_START, 0), key(BTN_SELECT, 0)}));
        evs = feed(m, batch({absEv(code, kTriggerMax - 1)}));   // its tail
        EXPECT_FALSE(has(evs, Dev::Mouse, EV_KEY, button, 1));
        feed(m, batch({absEv(code, 0)}));
        evs = feed(m, batch({absEv(code, kTriggerMax)}));
        EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, button, 1));
    }
}

TEST(BrowserMode, ATriggerPressesAndLetsGoAtTheSharedPoints) {
    BrowserMode m = on();
    auto evs = feed(m, batch({absEv(ABS_RZ, kTriggerPress - 1)}));
    EXPECT_FALSE(has(evs, Dev::Mouse, EV_KEY, BTN_LEFT, 1));
    evs = feed(m, batch({absEv(ABS_RZ, kTriggerPress)}));
    EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, BTN_LEFT, 1));
    evs = feed(m, batch({absEv(ABS_RZ, kTriggerRelease)}));
    EXPECT_FALSE(has(evs, Dev::Mouse, EV_KEY, BTN_LEFT, 0));
    evs = feed(m, batch({absEv(ABS_RZ, kTriggerRelease - 1)}));
    EXPECT_TRUE(has(evs, Dev::Mouse, EV_KEY, BTN_LEFT, 0));
}

// ---- cursor mode over a switch ----

TEST(BrowserMode, CursorModeStaysOverASwitchAndIsToldOnce) {
    BrowserMode m = on();
    EXPECT_FALSE(m.takeCursorToggle());
    cursorOn(m);
    EXPECT_TRUE(m.takeCursorToggle());
    EXPECT_FALSE(m.takeCursorToggle());
    std::vector<OutEvent> out;
    m.setActive(false, 0, &out);
    m.setActive(true, 0, &out);
    EXPECT_TRUE(m.cursorMode());
    EXPECT_FALSE(m.takeCursorToggle());
    cursorOn(m);   // Select + A again: off
    EXPECT_FALSE(m.cursorMode());
    EXPECT_TRUE(m.takeCursorToggle());
}

TEST(BrowserMode, ADpadHeldAcrossTheSwitchMovesNothing) {
    BrowserMode m = on();
    cursorOn(m);
    std::vector<OutEvent> out;
    m.setActive(false, 0, &out);
    feed(m, batch({absEv(ABS_HAT0X, 1)}), 10);   // pressed in the menu, still held as it closes
    m.setActive(true, 20 * 1000000, &out);
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    EXPECT_EQ(sum(m, REL_X, 20, 200), 0);
    feed(m, batch({absEv(ABS_HAT0X, 0)}), 210);
    feed(m, batch({absEv(ABS_HAT0X, 1)}), 220);
    EXPECT_EQ(sum(m, REL_X, 220, 220), 2);
}
