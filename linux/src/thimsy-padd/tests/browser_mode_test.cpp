// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Browser Mode (core/BrowserMode.h; CU-BROWSER): every row of browser.json, the chords, cursor
// mode, the low-memory silence, and a clean switch off.
#include "core/BrowserMode.h"

#include <linux/input.h>

#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "padd_test_util.h"

using namespace padd;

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
BrowserMode on(bool low = false) {
    BrowserMode m;
    m.configure(layout(), true, low);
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
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_L, 1));       // Start: Ctrl+L
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTCTRL, 1));
}

TEST(BrowserMode, TabsAndChords) {
    BrowserMode m = on();
    auto evs = feed(m, batch({key(BTN_TR, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_TAB, 1));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTSHIFT, 1));
    evs = feed(m, batch({key(BTN_TR, 0), key(BTN_TL, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTSHIFT, 1));   // L1: Ctrl+Shift+Tab
    evs = feed(m, batch({key(BTN_TL, 0), key(BTN_THUMBL, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_W, 1));           // L3: Ctrl+W
    evs = feed(m, batch({key(BTN_THUMBL, 0), key(BTN_THUMBR, 1)}));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_T, 1));          // R3 acts on release
    evs = feed(m, batch({key(BTN_THUMBR, 0)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_T, 1));
    // L3+R3 together is the hotkey combo: no new tab on R3's release.
    feed(m, batch({key(BTN_THUMBR, 1), key(BTN_THUMBL, 1)}));
    evs = feed(m, batch({key(BTN_THUMBL, 0), key(BTN_THUMBR, 0)}));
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

TEST(BrowserMode, LowMemoryTabOutputsSilent) {
    BrowserMode m = on(true);
    for (uint16_t c : {BTN_TL, BTN_TR, BTN_THUMBL}) {
        auto evs = feed(m, batch({key(c, 1)}));
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_TAB, 1)) << c;
        EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_W, 1)) << c;
        feed(m, batch({key(c, 0)}));
    }
    feed(m, batch({key(BTN_THUMBR, 1)}));
    auto evs = feed(m, batch({key(BTN_THUMBR, 0)}));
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
    EXPECT_TRUE(has(out, Dev::Mouse, EV_REL, REL_X, 6));   // dpadSpeed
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
