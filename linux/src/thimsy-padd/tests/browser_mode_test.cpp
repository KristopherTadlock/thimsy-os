// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Browser Mode (core/BrowserMode.h; CU-BROWSER): every row of browser.json, the chords, cursor
// mode, the low-memory silence, the hotkey combo's rules (gammapad's onButton), and a clean
// switch off.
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
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTCTRL, 1));
    evs = feed(m, batch({key(BTN_START, 0)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_L, 1));       // Start: Ctrl+L, on its release
}

TEST(BrowserMode, TabsAndChords) {
    BrowserMode m = on();
    auto evs = feed(m, batch({key(BTN_TR, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_TAB, 1));
    EXPECT_FALSE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTSHIFT, 1));
    evs = feed(m, batch({key(BTN_TR, 0), key(BTN_TL, 1)}));
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_LEFTSHIFT, 1));   // L1: Ctrl+Shift+Tab
    // Not the hotkey combo's (Start + Select by default): the stick clicks act on the press.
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

TEST(BrowserMode, StickClickComboNeverClosesOrOpensATab) {
    // gammapad's onButton: a stick click of the combo waits for its release, and is dropped when
    // the other one is pressed meanwhile; pressed together (either order) they are the chord.
    for (bool lFirst : {true, false}) {
        BrowserMode m = on();
        m.setCombo(stickCombo());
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

TEST(BrowserMode, StickClickComboTooLateForTheChordDropsBoth) {
    BrowserMode m = on();
    m.setCombo(stickCombo());
    feed(m, batch({key(BTN_THUMBL, 1)}), 0);
    auto evs = feed(m, batch({key(BTN_THUMBR, 1)}), 500);   // past hkcombo::kWindowMs
    EXPECT_FALSE(anyTab(evs));
    evs = feed(m, batch({key(BTN_THUMBR, 0)}), 600);
    EXPECT_FALSE(anyTab(evs));
    evs = feed(m, batch({key(BTN_THUMBL, 0)}), 700);
    EXPECT_FALSE(anyTab(evs));
    // Not a chord: the rest of the pad still drives the browser.
    evs = feed(m, batch({key(BTN_SOUTH, 1)}), 800);
    EXPECT_TRUE(has(evs, Dev::Keys, EV_KEY, KEY_ENTER, 1));
}

TEST(BrowserMode, StartSelectComboNeverOpensTheAddressBar) {
    BrowserMode m = on();   // the default combo, Start + Select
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

TEST(BrowserMode, OffPassesTheFaceTagWithItsButton) {
    // Off (no browser in front), every game gets the pad as Merger wrote it: a face button's
    // MSC_SERIAL tag stays right before the button (Router::emitPad runs this filter first).
    BrowserMode m;
    m.configure(layout(), true, false);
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
