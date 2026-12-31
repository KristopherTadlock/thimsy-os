// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Mouse Mode (core/MouseMode.h; DECISIONS.md CU-PADD-MOUSE-1 to 6): Nano's rows read with their
// defaults; off, every event passes; turning on lets the game go of all it holds; Android's controls (the
// bottom button clicks, the top one right-clicks, the right one is Back, the left one held is Boost, the
// left stick and the d-pad point, the right stick scrolls) and nothing else for the game; turning off lets
// the mouse and Back go and gives the game its axes; the combo; and in the Router, on the ARC's pad with a
// fake host: only with a launch in front, the device made and let go, Select + R1, Controller Bindings and
// padd's start, the hotkeys, the menu and the keyboard, controllers plugged in, the pad settings, and what
// the player is told of it.
#include "core/MouseMode.h"

#include <linux/input.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/Router.h"
#include "NanoPadTransform.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/padd_protocol.h"

using namespace padd;
namespace pp = thimsy::padd;

namespace {

constexpr int64_t kMs = 1000000;

std::string show(const OutEvent& e) {
    const char* dev = e.dev == Dev::Pad ? "pad" : e.dev == Dev::Keys ? "keys" : e.dev == Dev::Tap ? "tap" : "mouse";
    return std::string(dev) + " " + eventCodeName(e.type, e.code) + " " + std::to_string(e.value);
}
std::vector<std::string> show(const std::vector<OutEvent>& evs) {
    std::vector<std::string> out;
    for (const OutEvent& e : evs) out.push_back(show(e));
    return out;
}
using S = std::vector<std::string>;

Layout twoSticks() {
    Layout l;
    l.padKeys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_SELECT, BTN_START,
                 BTN_MODE, BTN_THUMBL, BTN_THUMBR};
    for (uint16_t a : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) l.padAbs[a] = AbsInfo{0, kStickMin, kStickMax, 16, 128, 0};
    for (uint16_t a : {ABS_HAT0X, ABS_HAT0Y}) l.padAbs[a] = AbsInfo{0, -1, 1, 0, 0, 0};
    for (uint16_t a : {ABS_Z, ABS_RZ}) l.padAbs[a] = AbsInfo{0, kTriggerMin, kTriggerMax, 0, 0, 0};
    l.msc = true;
    return l;
}

std::vector<OutEvent> batch(std::initializer_list<OutEvent> evs) {
    std::vector<OutEvent> v(evs);
    v.push_back(OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0});
    return v;
}
OutEvent key(uint16_t c, int v) { return OutEvent{Dev::Pad, EV_KEY, c, v}; }
OutEvent abs(uint16_t c, int v) { return OutEvent{Dev::Pad, EV_ABS, c, v}; }

S filtered(MouseMode& m, std::vector<OutEvent> evs, int64_t ms = 0) {
    m.filter(&evs, ms * kMs);
    return show(evs);
}

MouseMode on() {
    MouseMode m;
    m.configure(twoSticks());
    std::vector<OutEvent> out;
    m.setActive(true, 0, &out);
    return m;
}

// The REL_* totals of the steps from..to ms (every 16 ms).
std::map<uint16_t, int> steps(MouseMode& m, int64_t fromMs, int64_t toMs) {
    std::map<uint16_t, int> total;
    for (int64_t t = fromMs * kMs; t <= toMs * kMs; t += MouseMode::kTickNs) {
        std::vector<OutEvent> out;
        m.tick(t, &out);
        for (const OutEvent& e : out) {
            if (e.type == EV_REL) total[e.code] += e.value;
        }
    }
    return total;
}

}  // namespace

TEST(MouseMode, NanosRowsAndTheirDefaults) {
    std::map<std::string, std::string> store;
    auto get = [&](const std::string& k) { return store.count(k) ? store[k] : std::string(); };
    MouseConfig d = mouseConfigFrom(get);
    EXPECT_EQ(d.stickSpeed, 12);
    EXPECT_EQ(d.dpadSpeed, 6);
    EXPECT_EQ(d.boost, 20);
    EXPECT_EQ(d.scrollSpeed, 4);
    store[pp::kMouseStickSpeedKey] = "30";
    store[pp::kMouseDpadSpeedKey] = "2";
    store[pp::kMouseBoostKey] = "40";
    store[pp::kMouseScrollSpeedKey] = "x";  // not a number: the default
    MouseConfig c = mouseConfigFrom(get);
    EXPECT_EQ(c.stickSpeed, 30);
    EXPECT_EQ(c.dpadSpeed, 2);
    EXPECT_EQ(c.boost, 40);
    EXPECT_EQ(c.scrollSpeed, 4);
    EXPECT_TRUE(mouseWanted("1"));
    EXPECT_TRUE(mouseWanted("true"));
    EXPECT_FALSE(mouseWanted("0"));
    EXPECT_FALSE(mouseWanted(""));
}

TEST(MouseMode, OffEverythingPasses) {
    MouseMode m;
    m.configure(twoSticks());
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 1), abs(ABS_RX, 20000)})),
              (S{"pad BTN_SOUTH 1", "pad ABS_RX 20000", "pad SYN_REPORT 0"}));
    std::vector<OutEvent> out;
    m.tick(16 * kMs, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(m.nextDeadlineNs(), -1);
}

TEST(MouseMode, TurningOnLetsTheGameGo) {
    MouseMode m;
    m.configure(twoSticks());
    filtered(m, batch({key(BTN_SOUTH, 1), key(BTN_TR, 1), key(BTN_SELECT, 1), abs(ABS_X, 30000), abs(ABS_Z, 200)}));
    std::vector<OutEvent> out;
    m.setActive(true, 0, &out);
    EXPECT_EQ(show(out), (S{"pad BTN_SOUTH 0", "pad BTN_TR 0", "pad BTN_SELECT 0", "pad ABS_X 0", "pad ABS_Z 0",
                            "pad SYN_REPORT 0"}));
    // What was held across the switch does nothing, and its release is the game's no more.
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 0), key(BTN_TR, 0), key(BTN_SELECT, 0), abs(ABS_Z, 0)})), S{});
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 1)})), (S{"mouse BTN_LEFT 1", "mouse SYN_REPORT 0"}));
}

// gammapad's BTN_A, BTN_Y and BTN_B, by their positions.
TEST(MouseMode, TheBottomButtonClicksAndDrags) {
    MouseMode m = on();
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 1)})), (S{"mouse BTN_LEFT 1", "mouse SYN_REPORT 0"}));
    EXPECT_EQ(filtered(m, batch({abs(ABS_X, kStickMax)})), S{});  // moved with it held: a drag
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 0)})), (S{"mouse BTN_LEFT 0", "mouse SYN_REPORT 0"}));
}

TEST(MouseMode, TheTopButtonRightClicks) {
    MouseMode m = on();
    EXPECT_EQ(filtered(m, batch({key(BTN_NORTH, 1)})), (S{"mouse BTN_RIGHT 1", "mouse SYN_REPORT 0"}));
    EXPECT_EQ(filtered(m, batch({key(BTN_NORTH, 0)})), (S{"mouse BTN_RIGHT 0", "mouse SYN_REPORT 0"}));
}

TEST(MouseMode, TheRightButtonIsBack) {
    MouseMode m = on();
    EXPECT_EQ(filtered(m, batch({key(BTN_EAST, 1)})), (S{"keys KEY_BACK 1", "keys SYN_REPORT 0"}));
    EXPECT_EQ(filtered(m, batch({key(BTN_EAST, 0)})), (S{"keys KEY_BACK 0", "keys SYN_REPORT 0"}));
}

TEST(MouseMode, TheLeftButtonHeldIsBoostForTheStickAndTheDpad) {
    MouseMode m = on();
    EXPECT_EQ(filtered(m, batch({key(BTN_WEST, 1)})), S{});
    EXPECT_EQ(m.nextDeadlineNs(), -1);  // on its own it moves nothing
    filtered(m, batch({abs(ABS_X, kStickMax)}));
    EXPECT_EQ(steps(m, 0, 0)[REL_X], 24);  // Stick Speed 12, Boost 2x
    filtered(m, batch({key(BTN_WEST, 0)}));
    EXPECT_EQ(steps(m, 16, 16)[REL_X], 12);
    MouseMode d = on();
    filtered(d, batch({key(BTN_WEST, 1), abs(ABS_HAT0Y, 1)}));
    EXPECT_EQ(steps(d, 0, 0)[REL_Y], 12);  // D-Pad Speed 6
}

TEST(MouseMode, BoostLeavesTheWheelAlone) {
    MouseMode m = on();
    filtered(m, batch({key(BTN_WEST, 1), abs(ABS_RY, kStickMin)}));
    EXPECT_EQ(steps(m, 0, 1000)[REL_WHEEL], 25);  // as without it (TheRightStickScrolls)
}

TEST(MouseMode, BoostHeldAcrossTheSwitchWaitsForANewPress) {
    MouseMode m;
    m.configure(twoSticks());
    filtered(m, batch({key(BTN_WEST, 1)}));
    std::vector<OutEvent> out;
    m.setActive(true, 0, &out);
    filtered(m, batch({abs(ABS_HAT0X, 1)}));
    EXPECT_EQ(steps(m, 0, 0)[REL_X], 6);
    filtered(m, batch({key(BTN_WEST, 0)}));
    filtered(m, batch({key(BTN_WEST, 1)}));
    EXPECT_EQ(steps(m, 16, 16)[REL_X], 12);
}

TEST(MouseMode, NothingElseReachesTheGame) {
    MouseMode m = on();
    for (uint16_t k : {BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR}) {
        EXPECT_EQ(filtered(m, batch({key(k, 1)})), S{}) << k;
        EXPECT_EQ(filtered(m, batch({key(k, 0)})), S{}) << k;
    }
    for (uint16_t a : {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y}) {
        EXPECT_EQ(filtered(m, batch({abs(a, 1)})), S{}) << a;
        EXPECT_EQ(filtered(m, batch({abs(a, 0)})), S{}) << a;
    }
}

// RetroArch's own menu combo, in whatever order it is pressed.
TEST(MouseMode, L1R1StartAndSelectTogetherAreTheGames) {
    const std::vector<uint16_t> four = {BTN_TL, BTN_TR, BTN_START, BTN_SELECT};
    for (uint16_t last : four) {
        MouseMode m = on();
        S expected;
        for (uint16_t k : four) {
            if (k == last) continue;
            EXPECT_EQ(filtered(m, batch({key(k, 1)})), S{}) << k;
            expected.push_back(show(key(k, 1)));
        }
        expected.push_back(show(key(last, 1)));
        expected.push_back("pad SYN_REPORT 0");
        EXPECT_EQ(filtered(m, batch({key(last, 1)})), expected) << last;
        for (uint16_t k : four) {
            EXPECT_EQ(filtered(m, batch({key(k, 0)})), (S{show(key(k, 0)), "pad SYN_REPORT 0"})) << k;
        }
        EXPECT_EQ(filtered(m, batch({key(last, 1)})), S{}) << last;
    }
}

TEST(MouseMode, TurningOffWithTheFourHeldLeavesTheGameTheirReleases) {
    MouseMode m = on();
    filtered(m, batch({key(BTN_TL, 1), key(BTN_TR, 1), key(BTN_START, 1), key(BTN_SELECT, 1), key(BTN_THUMBL, 1)}));
    std::vector<OutEvent> out;
    m.setActive(false, 0, &out);
    EXPECT_EQ(show(out), S{});
    EXPECT_EQ(filtered(m, batch({key(BTN_TL, 0), key(BTN_THUMBL, 0)})), (S{"pad BTN_TL 0", "pad SYN_REPORT 0"}));
}

TEST(MouseMode, TheTriggersClickNoMore) {
    MouseMode m = on();
    for (uint16_t a : {ABS_Z, ABS_RZ}) {
        EXPECT_EQ(filtered(m, batch({abs(a, kTriggerMax)})), S{}) << a;
        EXPECT_EQ(filtered(m, batch({abs(a, kTriggerMin)})), S{}) << a;
    }
}

TEST(MouseMode, TheSourceTagGoesWithItsButton) {
    const OutEvent tag{Dev::Pad, EV_MSC, MSC_SERIAL, 1};
    MouseMode m = on();
    EXPECT_EQ(filtered(m, batch({tag, key(BTN_SOUTH, 1), tag, key(BTN_WEST, 1)})),
              (S{"mouse BTN_LEFT 1", "mouse SYN_REPORT 0"}));
    MouseMode off;
    off.configure(twoSticks());
    EXPECT_EQ(filtered(off, batch({tag, key(BTN_SOUTH, 1)})),
              (S{"pad MSC_SERIAL 1", "pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
}

// Volume and the hotkeys' and the keyboard's keys (Thimsy Keys), and the menu's tap.
TEST(MouseMode, OtherDevicesEventsPass) {
    MouseMode m = on();
    EXPECT_EQ(filtered(m, {OutEvent{Dev::Keys, EV_KEY, KEY_VOLUMEUP, 1}, OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0},
                           OutEvent{Dev::Tap, EV_KEY, BTN_SOUTH, 1}, OutEvent{Dev::Tap, EV_SYN, SYN_REPORT, 0}}),
              (S{"keys KEY_VOLUMEUP 1", "keys SYN_REPORT 0", "tap BTN_SOUTH 1", "tap SYN_REPORT 0"}));
}

// A device's own Back button is none of Mouse Mode's controls: the game still gets it.
TEST(MouseMode, TheDevicesOwnBackButtonStillReachesTheGame) {
    Layout l = twoSticks();
    l.padKeys.insert(KEY_BACK);
    MouseMode m;
    m.configure(l, KEY_BACK);
    std::vector<OutEvent> out;
    m.setActive(true, 0, &out);
    EXPECT_EQ(filtered(m, batch({key(KEY_BACK, 1)})), (S{"pad KEY_BACK 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(filtered(m, batch({key(KEY_BACK, 0)})), (S{"pad KEY_BACK 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(filtered(m, batch({key(BTN_EAST, 1)})), (S{"keys KEY_BACK 1", "keys SYN_REPORT 0"}));
}

TEST(MouseMode, TheLeftStickMovesThePointer) {
    MouseMode m = on();
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    EXPECT_EQ(filtered(m, batch({abs(ABS_X, kStickMax)}), 100), S{});
    EXPECT_EQ(m.nextDeadlineNs(), 100 * kMs);  // the first step at once
    std::vector<OutEvent> out;
    m.tick(100 * kMs, &out);
    EXPECT_EQ(show(out), (S{"mouse REL_X 12", "mouse SYN_REPORT 0"}));  // Stick Speed at full tilt
    EXPECT_EQ(m.nextDeadlineNs(), 100 * kMs + MouseMode::kTickNs);
    // Inside the dead zone it stops.
    filtered(m, batch({abs(ABS_X, 3000)}), 110);
    out.clear();
    m.tick(116 * kMs, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    // Half tilt is a quarter of the speed (the square of the tilt), and up is negative Y.
    filtered(m, batch({abs(ABS_X, 0), abs(ABS_Y, kStickMin / 2)}), 200);
    std::map<uint16_t, int> t = steps(m, 200, 200 + 15 * 16);
    EXPECT_EQ(t[REL_Y], -16 * 3);
    EXPECT_EQ(t.count(REL_X) + t.count(REL_WHEEL), 0u);
}

TEST(MouseMode, TheDpadKeepsOneSpeedHoweverLongItIsHeld) {
    MouseMode m = on();
    filtered(m, batch({abs(ABS_HAT0X, 1)}), 0);
    std::vector<OutEvent> out;
    m.tick(0, &out);
    EXPECT_EQ(show(out), (S{"mouse REL_X 6", "mouse SYN_REPORT 0"}));  // D-Pad Speed
    out.clear();
    m.tick(3000 * kMs, &out);
    EXPECT_EQ(show(out), (S{"mouse REL_X 6", "mouse SYN_REPORT 0"}));
    filtered(m, batch({abs(ABS_HAT0X, 0)}), 3010);
    out.clear();
    m.tick(3016 * kMs, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(m.nextDeadlineNs(), -1);
}

TEST(MouseMode, TheRightStickScrolls) {
    MouseMode m = on();
    filtered(m, batch({abs(ABS_RY, kStickMin)}), 0);  // up
    std::map<uint16_t, int> t = steps(m, 0, 1000);
    EXPECT_EQ(t.count(REL_X) + t.count(REL_Y), 0u);
    EXPECT_EQ(t[REL_WHEEL], 25);  // Scroll Speed 4: 0.4 of a notch in each of 63 steps
    MouseMode h = on();
    filtered(h, batch({abs(ABS_RX, kStickMax)}), 0);
    t = steps(h, 0, 48);
    EXPECT_EQ(t[REL_HWHEEL], 1);
    EXPECT_EQ(t.count(REL_X) + t.count(REL_Y), 0u);
}

// A small push past the dead zone shows at once. With the speed counted from a 20 % dead zone's edge, a stick
// at 21 % took 8 s to move the pointer one pixel and 20 s to turn the wheel one notch.
TEST(MouseMode, ASlightTiltIsNotLost) {
    MouseMode m = on();
    filtered(m, batch({abs(ABS_X, 4000), abs(ABS_RY, 5900)}), 0);  // inside both dead zones: at rest
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    filtered(m, batch({abs(ABS_X, 5000)}), 0);
    std::map<uint16_t, int> t = steps(m, 0, 48);
    EXPECT_EQ(t[REL_X], 1);
    EXPECT_EQ(t.count(REL_WHEEL), 0u);
    MouseMode w = on();
    filtered(w, batch({abs(ABS_RY, 6100)}), 0);
    t = steps(w, 0, 208);
    EXPECT_EQ(t[REL_WHEEL], -1);
    EXPECT_EQ(t.count(REL_X) + t.count(REL_Y), 0u);
}

// Browser Mode takes the pad's events before filter(), and as it stops drops the release of what was held: the
// next press is still a press.
TEST(MouseMode, APressAfterAReleaseItNeverSawIsNotLost) {
    MouseMode m = on();
    m.follow(batch({key(BTN_SOUTH, 1)}));
    std::vector<OutEvent> out;
    m.setActive(false, 0, &out);
    m.setActive(true, 0, &out);
    EXPECT_EQ(show(out), S{});
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 1)})), (S{"mouse BTN_LEFT 1", "mouse SYN_REPORT 0"}));
}

TEST(MouseMode, TurningOffLetsTheMouseGoAndGivesTheGameItsAxes) {
    MouseMode m = on();
    filtered(m, batch({key(BTN_SOUTH, 1), key(BTN_EAST, 1), abs(ABS_X, 20000)}));
    std::vector<OutEvent> out;
    m.setActive(false, 0, &out);
    EXPECT_EQ(show(out), (S{"mouse BTN_LEFT 0", "mouse SYN_REPORT 0", "keys KEY_BACK 0", "keys SYN_REPORT 0",
                            "pad ABS_X 20000", "pad SYN_REPORT 0"}));
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    // The game never saw the two buttons pressed: their releases are dropped, the next press is the game's.
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 0), key(BTN_EAST, 0)})), S{});
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 1)})), (S{"pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
}

TEST(MouseMode, TheComboHeldTwoSeconds) {
    MouseMode m;
    m.configure(twoSticks());
    m.comboKeys({{BTN_SELECT, true}, {BTN_TR, true}}, true, 0);
    EXPECT_EQ(m.nextDeadlineNs(), MouseMode::kComboNs);
    EXPECT_FALSE(m.takeToggle(1999 * kMs));
    EXPECT_TRUE(m.takeToggle(2000 * kMs));
    EXPECT_FALSE(m.takeToggle(3000 * kMs));  // once per hold
    m.comboKeys({{BTN_TR, false}}, true, 3100 * kMs);
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    // Not allowed (Controller Bindings off, or no game): nothing.
    m.comboKeys({{BTN_TR, true}}, false, 4000 * kMs);
    EXPECT_FALSE(m.takeToggle(7000 * kMs));
}

// Start + Select + R1 is Save State's, and with L1 RetroArch's own menu combo: no Mouse Mode for either,
// Start pressed before or after, nor by letting Start go.
TEST(MouseMode, StartHeldTooIsNoComboOfMouseModes) {
    MouseMode m;
    m.configure(twoSticks());
    m.comboKeys({{BTN_START, true}, {BTN_SELECT, true}}, true, 0);
    m.comboKeys({{BTN_TR, true}}, true, 100 * kMs);
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    EXPECT_FALSE(m.takeToggle(5000 * kMs));
    m.comboKeys({{BTN_START, false}}, true, 5100 * kMs);
    EXPECT_FALSE(m.takeToggle(9000 * kMs));
    m.comboKeys({{BTN_TR, false}}, true, 9100 * kMs);
    m.comboKeys({{BTN_TR, true}}, true, 9200 * kMs);
    EXPECT_EQ(m.nextDeadlineNs(), 11200 * kMs);
    m.comboKeys({{BTN_START, true}}, true, 10000 * kMs);
    EXPECT_FALSE(m.takeToggle(20000 * kMs));
    m.keysGone({BTN_START, BTN_TR});
    m.comboKeys({{BTN_TR, true}}, true, 21000 * kMs);
    EXPECT_TRUE(m.takeToggle(23000 * kMs));
}

// Another button's press or release neither starts the hold again nor ends it.
TEST(MouseMode, OtherButtonsLeaveTheComboAlone) {
    MouseMode m;
    m.configure(twoSticks());
    m.comboKeys({{BTN_SELECT, true}, {BTN_TR, true}}, false, 0);  // held before it was allowed
    m.comboKeys({{BTN_SOUTH, true}}, true, 100 * kMs);
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    EXPECT_FALSE(m.takeToggle(5000 * kMs));
    m.comboKeys({{BTN_SELECT, false}}, true, 5100 * kMs);
    m.comboKeys({{BTN_SELECT, true}}, true, 5200 * kMs);
    m.comboKeys({{BTN_SOUTH, false}}, true, 6000 * kMs);
    EXPECT_EQ(m.nextDeadlineNs(), 7200 * kMs);
    EXPECT_TRUE(m.takeToggle(7200 * kMs));
    m.comboKeys({{BTN_SOUTH, true}}, true, 7300 * kMs);
    EXPECT_FALSE(m.takeToggle(9900 * kMs));  // once per hold
}

// A pad that goes with a button of the combo held lets nobody finish it with the other button.
TEST(MouseMode, AComboKeyWhosePadWentIsNotHeld) {
    MouseMode m;
    m.configure(twoSticks());
    m.comboKeys({{BTN_SELECT, true}}, true, 0);
    m.keysGone({BTN_SELECT, BTN_SOUTH});
    m.comboKeys({{BTN_TR, true}}, true, 100 * kMs);
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    EXPECT_FALSE(m.takeToggle(9000 * kMs));
    m.comboKeys({{BTN_SELECT, true}}, true, 10000 * kMs);  // both held now
    m.keysGone({BTN_SOUTH});
    EXPECT_EQ(m.nextDeadlineNs(), 12000 * kMs);
    m.keysGone({BTN_SELECT, BTN_TR});
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    EXPECT_FALSE(m.takeToggle(20000 * kMs));
}

// ---- in the Router ----

namespace {

class Host : public RouterHost {
 public:
    std::map<std::string, std::string> store;
    std::vector<std::string> calls;
    void padEvents(const std::vector<OutEvent>& evs) override {
        for (const OutEvent& e : evs) calls.push_back(show(e));
    }
    void playerEvents(int, const std::vector<OutEvent>&) override {}
    std::string get(const std::string& key) override {
        auto it = store.find(key);
        return it == store.end() ? std::string() : it->second;
    }
    void set(const std::string& key, const std::string& value) override {
        store[key] = value;
        calls.push_back("set " + key + "=" + value);
    }
    void summonTap(int, int, int32_t) override {}
    bool createPlayer(int, const Layout&, std::string*) override { return false; }
    void destroyPlayer(int) override {}
    void mouseDevice(bool on) override { calls.push_back(on ? "mouse made" : "mouse gone"); }
    void chord(const ChordAction& a, int) override {
        if (a.kind == ChordAction::Kind::Summon) calls.push_back("summon " + std::to_string(a.summon));
        if (a.kind == ChordAction::Kind::Hotkey) calls.push_back("hotkey " + a.hotkey);
        if (a.kind == ChordAction::Kind::Quit) calls.push_back("quit");
        if (a.kind == ChordAction::Kind::GoHome) calls.push_back("go home");
    }
    // Whether the game got a press, or an axis off its rest, from Thimsy Gamepad.
    bool gameGotAnything() const {
        for (const std::string& x : calls) {
            if (x.compare(0, 4, "pad ") == 0 && x.compare(x.size() - 2, 2, " 0") != 0) return true;
        }
        return false;
    }
    bool has(const std::string& c) const {
        for (const std::string& x : calls) {
            if (x == c) return true;
        }
        return false;
    }
};

struct Arc {
    Host host;
    std::unique_ptr<Router> router;
    int buttons = -1, home = -1;

    explicit Arc(const std::string& active = "") {
        if (!active.empty()) host.store[pp::kMouseActiveKey] = active;
        host.store[pp::kOverlayPathKey] = "a";  // Nano's menu can be shown over the game
        PadSpec s;
        std::string err;
        EXPECT_TRUE(loadPadSpec(padd_test::linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &s, &err)) << err;
        router.reset(new Router(s, &host));
        const PadSpec& spec = router->spec();
        buttons = spec.sourceIndex("gpio-keys-control");
        home = spec.sourceIndex("adc-keys-home");
        std::vector<std::optional<SourceCaps>> caps(spec.sources.size());
        SourceCaps b;
        b.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_SELECT, BTN_START, BTN_TL, BTN_TR,
                  BTN_TL2, BTN_TR2, BTN_C, BTN_Z};
        caps[buttons] = b;
        SourceCaps h;
        h.keys = {BTN_BACK};
        caps[home] = h;
        router->begin(0);
        router->attachPad(caps);
        router->padReady("event9", 0);
    }
    void key(uint16_t code, int value, int64_t ms) { send(buttons, code, value, ms); }
    // The function button, labelled F: the Anbernic button.
    void fn(int value, int64_t ms) { send(home, BTN_BACK, value, ms); }
    // In a game with Mouse Mode on.
    void mouseOn() {
        set(pp::kStagePidKey, "4242", 1);
        set(pp::kMouseActiveKey, "1", 2);
        ASSERT_TRUE(router->mouse().active());
        host.calls.clear();
    }
    void send(int source, uint16_t code, int value, int64_t ms) {
        SourceEvent e;
        e.source = source;
        e.type = EV_KEY;
        e.code = code;
        e.value = value;
        router->padEvent(e, ms * kMs);
        SourceEvent syn;
        syn.source = source;
        syn.type = EV_SYN;
        syn.code = SYN_REPORT;
        router->padEvent(syn, ms * kMs);
    }
    void set(const std::string& k, const std::string& v, int64_t ms) {
        host.store[k] = v;
        router->applySettings(ms * kMs);
    }
};

}  // namespace

TEST(RouterMouseMode, PaddStartsWithItOff) {
    Arc a("1");
    EXPECT_EQ(a.host.store[pp::kMouseActiveKey], "0");
    Arc b;
    EXPECT_FALSE(b.host.has("set " + std::string(pp::kMouseActiveKey) + "=0"));  // nothing to clear
}

TEST(RouterMouseMode, OnlyWithALaunchInFront) {
    Arc a;
    a.set(pp::kMouseActiveKey, "1", 1);
    EXPECT_FALSE(a.router->mouse().active());  // the home: Nano reads the pad itself
    a.host.calls.clear();
    a.set(pp::kStagePidKey, "4242", 2);
    EXPECT_TRUE(a.router->mouse().active());
    EXPECT_TRUE(a.host.has("mouse made"));
    a.host.calls.clear();
    // The ARC's printed A is an Xbox pad's here: the left button.
    a.key(BTN_EAST, 1, 10);
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 1"));
    EXPECT_FALSE(a.host.has("pad BTN_SOUTH 1"));
    a.key(BTN_WEST, 1, 20);
    EXPECT_TRUE(a.host.has("mouse BTN_RIGHT 1"));
    EXPECT_FALSE(a.host.has("pad BTN_NORTH 1"));
    // Its d-pad keys move the pointer.
    a.key(BTN_DPAD_RIGHT, 1, 25);
    EXPECT_FALSE(a.host.has("pad BTN_DPAD_RIGHT 1"));
    EXPECT_EQ(a.router->nextDeadlineNs(), 25 * kMs);
    a.router->tick(25 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 6"));
    a.key(BTN_DPAD_RIGHT, 0, 26);
    // The game ends: off, the mouse let go, then its device.
    a.host.calls.clear();
    a.set(pp::kStagePidKey, "", 30);
    EXPECT_FALSE(a.router->mouse().active());
    EXPECT_EQ(a.host.calls.front(), "mouse BTN_LEFT 0");
    EXPECT_TRUE(a.host.has("mouse gone"));
}

TEST(RouterMouseMode, SelectAndR1HeldToggleIt) {
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.key(BTN_SELECT, 1, 100);
    a.key(BTN_TR, 1, 100);
    EXPECT_EQ(a.router->nextDeadlineNs(), 2100 * kMs);
    a.router->tick(2100 * kMs);
    EXPECT_EQ(a.host.store[pp::kMouseActiveKey], "1");
    EXPECT_TRUE(a.router->mouse().active());
    a.key(BTN_TR, 0, 2200);
    a.key(BTN_SELECT, 0, 2200);
    a.key(BTN_SELECT, 1, 3000);
    a.key(BTN_TR, 1, 3000);
    a.router->tick(5000 * kMs);
    EXPECT_EQ(a.host.store[pp::kMouseActiveKey], "0");
    EXPECT_FALSE(a.router->mouse().active());
}

TEST(RouterMouseMode, ControllerBindingsOffTurnsItOff) {
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kMouseActiveKey, "1", 2);
    ASSERT_TRUE(a.router->mouse().active());
    a.set(pp::kBindingsKey, "0", 3);
    EXPECT_FALSE(a.router->mouse().active());
    EXPECT_EQ(a.host.store[pp::kMouseActiveKey], "0");
    // The tile can still turn it on; it waits for Bindings, and the combo does nothing meanwhile.
    a.set(pp::kMouseActiveKey, "1", 4);
    EXPECT_FALSE(a.router->mouse().active());
    a.set(pp::kBindingsKey, "1", 5);
    EXPECT_TRUE(a.router->mouse().active());
}

// The session's banner (CU-ARCD-PAD-MENUS-5): what each case wrote to kMouseSaidKey, in order, without the
// empty values that say nothing. Never as a request.
std::vector<std::string> told(const Host& h) {
    const std::string start = std::string("set ") + pp::kMouseSaidKey + "=";
    std::vector<std::string> out;
    for (const std::string& c : h.calls) {
        EXPECT_EQ(c.find(std::string("set ") + pp::kPaddRequestKey), std::string::npos) << c;
        if (c.size() > start.size() && c.compare(0, start.size(), start) == 0) out.push_back(c.substr(start.size()));
    }
    return out;
}

TEST(RouterMouseMode, TheComboSaysOnAndOff) {
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    EXPECT_TRUE(told(a.host).empty());
    for (int64_t at : {10, 5000}) {
        a.key(BTN_SELECT, 1, at);
        a.key(BTN_TR, 1, at + 10);
        a.router->tick((at + 2100) * kMs);
        a.key(BTN_TR, 0, at + 2200);
        a.key(BTN_SELECT, 0, at + 2210);
    }
    EXPECT_EQ(told(a.host), (std::vector<std::string>{"on", "off"}));
}

TEST(RouterMouseMode, TheRowIsSaidOnceTheMenuHasClosed) {
    // The Quick Menu has the pad: Nano draws no banner over it, so it is asked for when the menu goes.
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.router->tapConnected(7, 2 * kMs);
    ASSERT_TRUE(a.router->tapRequest(7, "intercept on", 3 * kMs));
    a.set(pp::kMouseActiveKey, "1", 4);
    EXPECT_TRUE(told(a.host).empty());
    a.router->tapRequest(7, "intercept off", 5 * kMs);
    EXPECT_EQ(told(a.host), std::vector<std::string>{"on"});
    // On and off again in one visit to the menu: nothing changed, nothing is said.
    a.router->tapRequest(7, "intercept on", 6 * kMs);
    a.set(pp::kMouseActiveKey, "0", 7);
    a.set(pp::kMouseActiveKey, "1", 8);
    a.router->tapRequest(7, "intercept off", 9 * kMs);
    EXPECT_EQ(told(a.host), std::vector<std::string>{"on"});
}

TEST(RouterMouseMode, TheEndOfTheGameIsNotAnnounced) {
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kMouseActiveKey, "1", 2);
    a.set(pp::kStagePidKey, "", 3);
    EXPECT_FALSE(a.router->mouse().active());
    EXPECT_EQ(a.host.store[pp::kMouseSaidKey], "");   // else the next "on" is no change, and is not heard
    a.set(pp::kMouseActiveKey, "0", 4);   // the home's own guard
    a.set(pp::kStagePidKey, "4343", 5);
    EXPECT_EQ(told(a.host), std::vector<std::string>{"on"});
    a.set(pp::kMouseActiveKey, "1", 6);   // the next game's own
    EXPECT_EQ(told(a.host), (std::vector<std::string>{"on", "on"}));
}

TEST(RouterMouseMode, BindingsOffAndTheBrowserSayNothing) {
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kMouseActiveKey, "1", 2);
    a.set(pp::kBindingsKey, "0", 3);   // that row's own text says that Mouse Mode stops
    a.set(pp::kBindingsKey, "1", 4);
    EXPECT_EQ(told(a.host), std::vector<std::string>{"on"});
    EXPECT_EQ(a.host.store[pp::kMouseSaidKey], "");
    a.set(pp::kMouseActiveKey, "1", 5);
    EXPECT_EQ(told(a.host), (std::vector<std::string>{"on", "on"}));
    Arc b;
    b.set(pp::kStagePidKey, "4242", 1);
    b.set(pp::kMouseActiveKey, "1", 2);
    b.set(pp::kGameBrowserKey, "1", 3);
    b.set(pp::kGameBrowserKey, "0", 4);
    EXPECT_EQ(told(b.host), std::vector<std::string>{"on"});
}

TEST(RouterMouseMode, NothingIsSaidWhenNothingChanges) {
    Arc a;
    a.set(pp::kMouseActiveKey, "1", 1);   // the tile at the home: it turns on in games only
    a.set(pp::kMouseActiveKey, "0", 2);
    a.set(pp::kStagePidKey, "4242", 3);
    a.set(pp::kMouseActiveKey, "0", 4);   // off already
    EXPECT_TRUE(told(a.host).empty());
    a.set(pp::kMouseActiveKey, "1", 5);
    a.set(pp::kMouseActiveKey, "1", 6);
    a.set(pp::kMouseStickSpeedKey, "20", 7);
    // The Quick Menu opened and closed over the game.
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 10 * kMs));
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOff, 20 * kMs));
    EXPECT_TRUE(a.router->mouse().active());
    EXPECT_EQ(told(a.host), std::vector<std::string>{"on"});
}

TEST(RouterMouseMode, TheBrowserKeepsTheSharedDeviceWhenMouseModeStepsAside) {
    // Mouse Mode on, then the browser comes to the front: Browser Mode takes over the one Thimsy
    // Virtual Mouse, and Mouse Mode turning off must not take the device away from it (CU-BROWSER).
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kMouseActiveKey, "1", 2);
    ASSERT_TRUE(a.router->mouse().active());
    a.host.calls.clear();
    a.set(pp::kGameBrowserKey, "1", 3);
    EXPECT_TRUE(a.router->browser().active());
    EXPECT_FALSE(a.router->mouse().active());
    EXPECT_FALSE(a.host.has("mouse gone"));
    std::string last;
    for (const std::string& c : a.host.calls) {
        if (c == "mouse made" || c == "mouse gone") last = c;
    }
    EXPECT_NE(last, "mouse gone");
    // Browser Mode's pointer still goes out: the d-pad moves it from the start on the ARC, which has no stick.
    a.host.calls.clear();
    ASSERT_TRUE(a.router->browser().cursorMode());
    EXPECT_EQ(a.host.store[pp::kPaddRequestKey], "");   // nothing was switched: no banner
    a.key(BTN_DPAD_RIGHT, 1, 20);
    a.router->tick(20 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 2"));   // the slow start of the d-pad's pointer
    a.key(BTN_DPAD_RIGHT, 0, 21);
    // The browser closes: Browser Mode off, then Mouse Mode (still wanted) back on the same device.
    a.host.calls.clear();
    a.set(pp::kGameBrowserKey, "0", 30);
    EXPECT_FALSE(a.router->browser().active());
    EXPECT_TRUE(a.router->mouse().active());
}

TEST(RouterMouseMode, CursorModeOutlivesTheMenuOverTheBrowser) {
    // The Quick Menu, the keyboard or another game takes the pad (the intercept, or the browser not in
    // front): Browser Mode steps aside and comes back with cursor mode as it was left, as gammapad's.
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kGameBrowserKey, "1", 2);
    a.key(BTN_SELECT, 1, 10);
    a.key(BTN_SOUTH, 1, 11);   // the ARC's bottom button
    a.key(BTN_SOUTH, 0, 12);
    a.key(BTN_SELECT, 0, 13);
    ASSERT_FALSE(a.router->browser().cursorMode());   // on from the start on the ARC
    EXPECT_EQ(a.host.store[pp::kPaddRequestKey], "1:browser-cursor:off");   // the session's banner
    a.host.store[pp::kPaddRequestKey] = "";
    a.set(pp::kGameBrowserKey, "0", 20);
    EXPECT_FALSE(a.router->browser().active());
    a.set(pp::kGameBrowserKey, "1", 30);
    EXPECT_TRUE(a.router->browser().active());
    EXPECT_FALSE(a.router->browser().cursorMode());
    EXPECT_EQ(a.host.store[pp::kPaddRequestKey], "");   // nothing was switched: no banner
    // Another launch of a browser begins in it again.
    a.set(pp::kStagePidKey, "4343", 40);
    EXPECT_TRUE(a.router->browser().cursorMode());
    EXPECT_EQ(a.host.store[pp::kPaddRequestKey], "");
}

namespace {

// A pad with a stick, merged into Thimsy Gamepad (Merge Controllers is on by default).
void plug(Arc* a, const std::vector<uint16_t>& axes = {ABS_X, ABS_Y}) {
    NodeInfo n;
    n.name = "Pad";
    n.bus = BUS_USB;
    n.vendor = 0x1234;
    n.product = 1;
    SourceCaps c;
    c.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_SELECT, BTN_START};
    for (uint16_t axis : axes) c.abs[axis] = AbsInfo{0, kStickMin, kStickMax, 0, 0, 0};
    a->router->padArrived(0, n, c, 0);
    ASSERT_EQ(a->router->playerOf(0), Players::kBuiltIn);
}
void send(Arc* a, uint16_t type, uint16_t code, int value, int64_t ms) {
    SourceEvent e;
    e.type = type;
    e.code = code;
    e.value = value;
    a->router->externalEvent(0, e, ms * kMs);
    SourceEvent syn;
    syn.type = EV_SYN;
    syn.code = SYN_REPORT;
    a->router->externalEvent(0, syn, ms * kMs);
}
// Where Thimsy Gamepad's left stick was last put, left to right.
std::string stickX(const Host& h) {
    const std::string head = "pad ABS_X ";
    std::string v = "0";
    for (const std::string& c : h.calls) {
        if (c.compare(0, head.size(), head) == 0) v = c.substr(head.size());
    }
    return v;
}

}  // namespace

// Browser Mode and Mouse Mode hand the pad to each other: whichever way it goes, a stick the player holds
// is the new mode's alone, and Thimsy Gamepad's stays centred.
TEST(RouterMouseMode, AStickHeldAsTheBrowserTakesOverDoesNotStayPushed) {
    Arc a;
    plug(&a);
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kMouseActiveKey, "1", 2);
    send(&a, EV_ABS, ABS_X, kStickMax, 10);
    ASSERT_EQ(stickX(a.host), "0");   // Mouse Mode's
    a.set(pp::kGameBrowserKey, "1", 20);
    ASSERT_TRUE(a.router->browser().active());
    ASSERT_FALSE(a.router->mouse().active());
    EXPECT_EQ(stickX(a.host), "0");
    send(&a, EV_ABS, ABS_X, 0, 30);
    EXPECT_EQ(stickX(a.host), "0");
}

TEST(RouterMouseMode, AStickPushedInTheBrowserIsMouseModesWhenItCloses) {
    Arc a;
    plug(&a);
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kMouseActiveKey, "1", 2);
    a.set(pp::kGameBrowserKey, "1", 3);
    ASSERT_TRUE(a.router->browser().active());
    send(&a, EV_ABS, ABS_X, kStickMax, 10);
    a.set(pp::kGameBrowserKey, "0", 20);
    ASSERT_TRUE(a.router->mouse().active());
    EXPECT_EQ(stickX(a.host), "0");
    EXPECT_EQ(a.router->mouse().nextDeadlineNs(), 20 * kMs);   // and Mouse Mode acts on it at once
}

TEST(RouterMouseMode, AControllersSticksAreAndroidsInTheBrowserOnAHandheldWithNone) {
    // The ARC has no sticks: a controller plugged into it has the right one for the cursor and the left
    // one for the wheel.
    Arc a;
    plug(&a, {ABS_X, ABS_Y, ABS_RX, ABS_RY});
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kGameBrowserKey, "1", 2);
    ASSERT_TRUE(a.router->browser().active());
    send(&a, EV_ABS, ABS_RX, kStickMax, 10);
    a.router->tick(10 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 12"));
    send(&a, EV_ABS, ABS_RX, 0, 20);
    a.host.calls.clear();
    send(&a, EV_ABS, ABS_Y, kStickMax, 30);
    for (int64_t ms : {30, 46, 62}) a.router->tick(ms * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_WHEEL -1"));
    EXPECT_FALSE(a.host.has("mouse REL_Y 12"));
}

TEST(RouterMouseMode, AControllersSticksPointAndScrollOnAHandheldWithNone) {
    // In Mouse Mode the other way round, as gammapad's: the left stick points, at the speed of its row, and
    // the right one scrolls and moves no pointer. The controller's other buttons do nothing.
    Arc a;
    plug(&a, {ABS_X, ABS_Y, ABS_RX, ABS_RY});
    a.set(pp::kMouseStickSpeedKey, "30", 1);
    a.mouseOn();
    send(&a, EV_ABS, ABS_X, kStickMax, 10);
    a.router->tick(10 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 30"));
    send(&a, EV_ABS, ABS_X, 0, 20);
    a.router->tick(26 * kMs);
    a.host.calls.clear();
    send(&a, EV_ABS, ABS_RY, kStickMax, 30);
    // Scroll Speed 4: a notch about every third step.
    for (int step = 0; step <= 3; ++step) a.router->tick((30 + 16 * step) * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_WHEEL -1"));
    for (const std::string& c : a.host.calls) EXPECT_NE(c.compare(0, 11, "mouse REL_Y"), 0) << c;
    send(&a, EV_ABS, ABS_RY, 0, 90);
    a.host.calls.clear();
    for (uint16_t k : {BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_START}) {
        send(&a, EV_KEY, k, 1, 100);
        send(&a, EV_KEY, k, 0, 110);
    }
    EXPECT_FALSE(a.host.gameGotAnything());
    EXPECT_FALSE(a.host.has("mouse BTN_LEFT 1"));
    EXPECT_FALSE(a.host.has("mouse BTN_RIGHT 1"));
    send(&a, EV_KEY, BTN_SOUTH, 1, 120);
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 1"));
}

TEST(RouterMouseMode, AControllerWithOneStickPointsWithItAndDoesNotScroll) {
    Arc a;
    plug(&a);  // ABS_X and ABS_Y only
    a.mouseOn();
    send(&a, EV_ABS, ABS_Y, kStickMax, 10);
    for (int step = 0; step <= 3; ++step) a.router->tick((10 + 16 * step) * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_Y 12"));
    for (const std::string& c : a.host.calls) EXPECT_EQ(c.find("WHEEL"), std::string::npos) << c;
}

TEST(RouterMouseMode, AControllerThatGoesLetsTheMouseGo) {
    Arc a;
    plug(&a);
    a.mouseOn();
    send(&a, EV_KEY, BTN_SOUTH, 1, 10);
    send(&a, EV_KEY, BTN_EAST, 1, 11);
    send(&a, EV_ABS, ABS_X, kStickMax, 12);
    a.host.calls.clear();
    a.router->padLeft(0, 20 * kMs);
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 0"));
    EXPECT_TRUE(a.host.has("keys KEY_BACK 0"));
    a.router->tick(28 * kMs);
    EXPECT_EQ(a.router->mouse().nextDeadlineNs(), -1);
}

// The RG ARC on its own: no sticks, six face buttons. The d-pad points, and as on Android nothing scrolls.
TEST(RouterMouseMode, TheArcsButtonsAsPrinted) {
    Arc a;
    a.mouseOn();
    const struct { uint16_t raw; const char* does; } buttons[] = {
        {BTN_EAST, "mouse BTN_LEFT "},    // A, the right one
        {BTN_SOUTH, "keys KEY_BACK "},    // B, the bottom one
        {BTN_WEST, "mouse BTN_RIGHT "},   // Y, the left one
    };
    int64_t ms = 10;
    for (const auto& b : buttons) {
        a.key(b.raw, 1, ms++);
        EXPECT_TRUE(a.host.has(std::string(b.does) + "1")) << b.does;
        a.key(b.raw, 0, ms++);
        EXPECT_TRUE(a.host.has(std::string(b.does) + "0")) << b.does;
    }
    // X, the top one: Boost.
    a.key(BTN_NORTH, 1, 100);
    a.key(BTN_DPAD_DOWN, 1, 100);
    a.router->tick(100 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_Y 12"));
    a.key(BTN_DPAD_DOWN, 0, 101);
    a.key(BTN_NORTH, 0, 101);
    EXPECT_FALSE(a.host.gameGotAnything());
}

TEST(RouterMouseMode, TheArcsOtherButtonsAreNotTheGames) {
    Arc a;
    a.mouseOn();
    for (uint16_t k : {BTN_C, BTN_Z, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_SELECT, BTN_START}) {
        a.key(k, 1, 10);
        a.key(k, 0, 20);
    }
    EXPECT_FALSE(a.host.gameGotAnything());
    for (const std::string& c : a.host.calls) EXPECT_NE(c.compare(0, 6, "mouse "), 0) << c;
}

TEST(RouterMouseMode, TheArcsDpadPointsEveryWayAndNothingScrolls) {
    Arc a;
    a.mouseOn();
    int64_t ms = 10;
    const struct { uint16_t key; const char* moves; } dpad[] = {{BTN_DPAD_UP, "mouse REL_Y -6"},
                                                               {BTN_DPAD_DOWN, "mouse REL_Y 6"},
                                                               {BTN_DPAD_LEFT, "mouse REL_X -6"},
                                                               {BTN_DPAD_RIGHT, "mouse REL_X 6"}};
    for (const auto& d : dpad) {
        a.key(d.key, 1, ms);
        a.router->tick(ms * kMs);
        EXPECT_TRUE(a.host.has(d.moves)) << d.moves;
        a.key(d.key, 0, ms + 1);
        a.router->tick((ms + 16) * kMs);
        ms += 100;
    }
    for (const std::string& c : a.host.calls) EXPECT_EQ(c.find("WHEEL"), std::string::npos) << c;
    EXPECT_FALSE(a.host.gameGotAnything());
}

// Over RetroArch Mouse Mode's buttons are the same as over any program, and RetroArch has its own again after it
// (CU-ARCD-LABELS-2). One held across the switch clicks and presses nothing.
TEST(RouterMouseMode, TheArcsButtonsAreTheSameOverRetroArch) {
    Arc a;
    a.set(pp::kGameKindKey, "retroarch", 1);
    a.set(pp::kStagePidKey, "4242", 1);
    a.key(BTN_EAST, 1, 5);
    EXPECT_TRUE(a.host.has("pad BTN_EAST 1"));
    a.host.calls.clear();
    a.set(pp::kMouseActiveKey, "1", 10);
    EXPECT_TRUE(a.host.has("pad BTN_EAST 0"));
    a.key(BTN_EAST, 0, 11);
    EXPECT_FALSE(a.host.has("mouse BTN_LEFT 1"));
    a.key(BTN_EAST, 1, 12);  // A
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 1"));
    a.set(pp::kMouseActiveKey, "0", 20);
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 0"));
    a.host.calls.clear();
    a.key(BTN_EAST, 0, 21);
    EXPECT_FALSE(a.host.gameGotAnything());
    a.key(BTN_EAST, 1, 22);
    EXPECT_TRUE(a.host.has("pad BTN_EAST 1"));
}

// Joey64 has the ARC's X and Y as they come (xyCrossed); Mouse Mode over it has its own four all the same.
TEST(RouterMouseMode, TheArcsButtonsAreTheSameOverJoey64) {
    Arc a;
    a.set(pp::kGameDefinitionKey, "joey64", 1);
    a.set(pp::kGameKindKey, "standalone", 1);
    a.set(pp::kStagePidKey, "4242", 1);
    a.key(BTN_NORTH, 1, 5);  // X
    EXPECT_TRUE(a.host.has("pad BTN_NORTH 1"));
    a.key(BTN_NORTH, 0, 6);
    a.set(pp::kMouseActiveKey, "1", 10);
    a.key(BTN_WEST, 1, 11);  // Y
    EXPECT_TRUE(a.host.has("mouse BTN_RIGHT 1"));
    a.key(BTN_WEST, 0, 12);
    a.set(pp::kMouseActiveKey, "0", 20);
    a.host.calls.clear();
    a.key(BTN_NORTH, 1, 21);
    EXPECT_TRUE(a.host.has("pad BTN_NORTH 1"));
}

// The browser on the ARC: A clicks and with Select turns cursor mode off, B is Back, X the right click; without
// cursor mode A is Enter and X refreshes.
TEST(RouterMouseMode, TheArcsButtonsInTheBrowserAreAsPrinted) {
    Arc a;
    a.set(pp::kGameBrowserKey, "1", 1);
    a.set(pp::kGameKindKey, "app", 1);
    a.set(pp::kStagePidKey, "4242", 1);
    ASSERT_TRUE(a.router->browser().active());
    a.host.calls.clear();
    a.key(BTN_EAST, 1, 6);
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 1"));
    a.key(BTN_EAST, 0, 7);
    a.key(BTN_NORTH, 1, 8);
    EXPECT_TRUE(a.host.has("mouse BTN_RIGHT 1"));
    a.key(BTN_NORTH, 0, 9);
    a.key(BTN_SELECT, 1, 9);
    a.key(BTN_EAST, 1, 9);
    a.key(BTN_EAST, 0, 9);
    a.key(BTN_SELECT, 0, 9);
    EXPECT_FALSE(a.router->browser().cursorMode());
    a.key(BTN_EAST, 1, 10);
    EXPECT_TRUE(a.host.has("keys KEY_ENTER 1"));
    a.key(BTN_EAST, 0, 11);
    a.key(BTN_SOUTH, 1, 12);
    EXPECT_TRUE(a.host.has("keys KEY_BACK 1"));
    a.key(BTN_SOUTH, 0, 13);
    a.key(BTN_WEST, 1, 14);  // Y: nothing in Cog
    a.key(BTN_WEST, 0, 15);
    EXPECT_FALSE(a.host.has("keys KEY_R 1"));
    a.key(BTN_NORTH, 1, 16);
    EXPECT_TRUE(a.host.has("keys KEY_R 1"));
    a.key(BTN_NORTH, 0, 17);
    a.key(BTN_SELECT, 1, 20);
    a.key(BTN_EAST, 1, 21);
    EXPECT_TRUE(a.router->browser().cursorMode());
}

// ABXY Swap trades the buttons of each pair, as on Android.
TEST(RouterMouseMode, AbxySwapMovesTheControls) {
    Arc a;
    a.set(pp::kSwapKey, "1", 1);
    a.mouseOn();
    a.key(BTN_EAST, 1, 10);  // A
    EXPECT_TRUE(a.host.has("keys KEY_BACK 1"));
    EXPECT_FALSE(a.host.has("mouse BTN_LEFT 1"));
    a.key(BTN_SOUTH, 1, 11);  // B
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 1"));
    a.key(BTN_NORTH, 1, 12);  // X
    EXPECT_TRUE(a.host.has("mouse BTN_RIGHT 1"));
}

// ---- what still works while it is on ----

TEST(RouterMouseMode, TheAnbernicButtonStillOpensTheQuickMenu) {
    Arc a;
    a.mouseOn();
    a.fn(1, 100);
    a.fn(0, 200);
    EXPECT_TRUE(a.host.has("summon 1"));
    EXPECT_FALSE(a.host.gameGotAnything());
}

TEST(RouterMouseMode, TheAnbernicButtonsHotkeysStillWork) {
    Arc a;
    a.mouseOn();
    a.fn(1, 100);
    a.key(BTN_TR, 1, 200);  // R1: Save State
    a.key(BTN_TR, 0, 300);
    a.fn(0, 400);
    EXPECT_TRUE(a.host.has("hotkey save_state"));
    EXPECT_FALSE(a.host.gameGotAnything());
}

TEST(RouterMouseMode, TheHotkeyCombosHotkeysStillWork) {
    Arc a;
    a.set(android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR", 0);
    a.mouseOn();
    a.key(BTN_Z, 1, 100);
    a.key(BTN_C, 1, 110);
    a.key(BTN_TL, 1, 200);  // L1: Load State
    a.key(BTN_TL, 0, 300);
    EXPECT_TRUE(a.host.has("hotkey load_state"));
    EXPECT_FALSE(a.host.gameGotAnything());
}

TEST(RouterMouseMode, TheHotkeyComboHeldStillQuits) {
    Arc a;
    a.set(android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR", 0);
    a.mouseOn();
    a.key(BTN_Z, 1, 100);
    a.key(BTN_C, 1, 100);
    a.router->tick(3100 * kMs);
    EXPECT_TRUE(a.host.has("quit"));
}

// A device with a Back button of its own (the ARCs have none): let go it is the game's Back, held 3 s it goes to
// Nano's menu, as with Mouse Mode off.
TEST(RouterMouseMode, ADevicesOwnBackButtonStillGoesBackAndHome) {
    PadSpec s;
    std::string err;
    ASSERT_TRUE(padd_test::parseSpec(
        R"({"pad": {"producer": "padd",
            "sources": [{"id": "p", "role": "buttons", "match": {"name": "p"}}],
            "buttons": [{"source": "p", "code": "BTN_SOUTH", "to": "BTN_SOUTH"},
                        {"source": "p", "code": "BTN_MODE", "to": "BTN_MODE"},
                        {"source": "p", "code": "KEY_BACK", "to": "KEY_BACK"}],
            "sticks": [],
            "hotkey": {"button": "BTN_MODE", "back": "KEY_BACK"}}})",
        &s, &err)) << err;
    Host host;
    Router router(s, &host);
    SourceCaps c;
    c.keys = {BTN_SOUTH, BTN_MODE, KEY_BACK};
    std::vector<std::optional<SourceCaps>> caps(1);
    caps[0] = c;
    router.begin(0);
    router.attachPad(caps);
    router.padReady("event9", 0);
    host.store[pp::kStagePidKey] = "4242";
    host.store[pp::kMouseActiveKey] = "1";
    router.applySettings(1 * kMs);
    ASSERT_TRUE(router.mouse().active());
    const auto back = [&router](int value, int64_t ms) {
        SourceEvent e;
        e.source = 0;
        e.type = EV_KEY;
        e.code = KEY_BACK;
        e.value = value;
        router.padEvent(e, ms * kMs);
        SourceEvent syn;
        syn.source = 0;
        syn.type = EV_SYN;
        syn.code = SYN_REPORT;
        router.padEvent(syn, ms * kMs);
    };
    back(1, 100);
    back(0, 200);
    EXPECT_TRUE(host.has("pad KEY_BACK 1"));
    EXPECT_TRUE(host.has("pad KEY_BACK 0"));
    EXPECT_FALSE(host.has("go home"));
    back(1, 1000);
    for (int64_t ms = 1000; ms <= 4000; ms += 100) router.tick(ms * kMs);
    EXPECT_TRUE(host.has("go home"));
}

// The menu takes the pad: what the mouse held is let go, the menu gets the buttons as they are and moves no
// pointer, and a button held as it closes does not click.
TEST(RouterMouseMode, TheQuickMenuHasThePadToItself) {
    Arc a;
    a.mouseOn();
    a.key(BTN_EAST, 1, 10);
    ASSERT_TRUE(a.host.has("mouse BTN_LEFT 1"));
    a.key(BTN_DPAD_RIGHT, 1, 11);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 20 * kMs));
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 0"));
    a.router->tick(27 * kMs);
    EXPECT_EQ(a.router->mouse().nextDeadlineNs(), -1);
    a.key(BTN_EAST, 0, 30);
    a.key(BTN_DPAD_RIGHT, 0, 31);
    a.host.calls.clear();
    a.key(BTN_EAST, 1, 40);
    a.key(BTN_DPAD_DOWN, 1, 41);
    EXPECT_TRUE(a.host.has("tap BTN_EAST 1"));
    EXPECT_TRUE(a.host.has("tap ABS_HAT0Y 1"));
    EXPECT_EQ(a.router->mouse().nextDeadlineNs(), -1);
    a.key(BTN_DPAD_DOWN, 0, 42);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOff, 50 * kMs));
    ASSERT_TRUE(a.router->mouse().active());
    a.key(BTN_EAST, 0, 60);
    EXPECT_FALSE(a.host.has("mouse BTN_LEFT 1"));
    EXPECT_FALSE(a.host.gameGotAnything());
    a.key(BTN_EAST, 1, 70);
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 1"));
}

TEST(RouterMouseMode, TheOnScreenKeyboardsKeysReachTheGame) {
    Arc a;
    a.mouseOn();
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 10 * kMs));
    ASSERT_TRUE(a.router->tapRequest(7, std::string(pp::kTapKeyRequest) + std::to_string(KEY_ESC), 20 * kMs));
    EXPECT_TRUE(a.host.has("keys KEY_ESC 1"));
}

// Custom Button Actions: a gamepad button one taps goes past Mouse Mode to the game, as gammapad's executeAction
// writes it.
namespace {

// L1's action taps a gamepad button (its code in the rules' space).
void l1Taps(Arc* a, const std::string& button) {
    a->host.store["persist.gammaos.gamepad.act_count"] = "1";
    a->host.store["persist.gammaos.gamepad.act0_code"] = "310";
    a->host.store["persist.gammaos.gamepad.act0_s"] = "key=" + button;
}

// The events on Thimsy Gamepad, its reports' ends left out.
std::vector<std::string> onPad(const Host& host) {
    std::vector<std::string> out;
    for (const std::string& c : host.calls) {
        if (c.compare(0, 4, "pad ") == 0 && c.find("SYN_REPORT") == std::string::npos) out.push_back(c);
    }
    return out;
}

}  // namespace

TEST(RouterMouseMode, AButtonAnActionTapsReachesTheGame) {
    Arc a;
    l1Taps(&a, "315");  // Start
    a.mouseOn();
    a.key(BTN_TL, 1, 100);
    EXPECT_EQ(onPad(a.host), std::vector<std::string>{"pad BTN_START 1"});
    a.key(BTN_TL, 0, 120);
    a.router->tick(199 * kMs);
    EXPECT_EQ(onPad(a.host), std::vector<std::string>{"pad BTN_START 1"});
    a.router->tick(200 * kMs);
    EXPECT_EQ(onPad(a.host), (std::vector<std::string>{"pad BTN_START 1", "pad BTN_START 0"}));
}

TEST(RouterMouseMode, ATappedFaceButtonIsNoClickBackOrBoost) {
    const struct { const char* rule; const char* pad; } buttons[] = {
        {"304", "pad BTN_SOUTH "}, {"305", "pad BTN_EAST "}, {"307", "pad BTN_WEST "}, {"308", "pad BTN_NORTH "}};
    for (const auto& b : buttons) {
        Arc a;
        l1Taps(&a, b.rule);
        a.mouseOn();
        a.key(BTN_TL, 1, 100);
        a.key(BTN_DPAD_RIGHT, 1, 110);
        a.router->tick(110 * kMs);
        EXPECT_TRUE(a.host.has("mouse REL_X 6")) << b.rule;  // no Boost
        a.key(BTN_DPAD_RIGHT, 0, 120);
        a.key(BTN_TL, 0, 120);
        a.router->tick(200 * kMs);
        EXPECT_EQ(onPad(a.host), (std::vector<std::string>{std::string(b.pad) + "1", std::string(b.pad) + "0"}));
        for (const char* c : {"mouse BTN_LEFT 1", "mouse BTN_RIGHT 1", "keys KEY_BACK 1"}) {
            EXPECT_FALSE(a.host.has(c)) << b.rule << " " << c;
        }
    }
}

// A held as a click while an action taps it: the tap's release goes out (the player's never will),
// and the click is held on.
TEST(RouterMouseMode, ATapOfAButtonHeldAsAClickEnds) {
    Arc a;
    l1Taps(&a, "304");
    a.mouseOn();
    a.key(BTN_EAST, 1, 50);  // printed A
    a.key(BTN_TL, 1, 100);
    a.router->tick(200 * kMs);
    EXPECT_EQ(onPad(a.host), (std::vector<std::string>{"pad BTN_SOUTH 1", "pad BTN_SOUTH 0"}));
    EXPECT_FALSE(a.host.has("mouse BTN_LEFT 0"));
    a.key(BTN_EAST, 0, 300);
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 0"));
}

// Mouse Mode turned off or on during a tap ends it there, so the button stays down on neither side.
TEST(RouterMouseMode, ATapEndsAsTheModeSwitches) {
    Arc a;
    l1Taps(&a, "304");
    a.mouseOn();
    a.key(BTN_EAST, 1, 50);  // printed A, held across the switch: its release is not the game's
    a.key(BTN_TL, 1, 100);
    a.set(pp::kMouseActiveKey, "0", 150);
    ASSERT_FALSE(a.router->mouse().active());
    const std::vector<std::string> tap = {"pad BTN_SOUTH 1", "pad BTN_SOUTH 0"};
    EXPECT_EQ(onPad(a.host), tap);
    a.key(BTN_EAST, 0, 160);
    a.key(BTN_TL, 0, 160);
    a.router->tick(300 * kMs);
    EXPECT_EQ(onPad(a.host), tap);

    a.host.calls.clear();
    a.key(BTN_TL, 1, 400);  // in the game now
    a.set(pp::kMouseActiveKey, "1", 450);
    ASSERT_TRUE(a.router->mouse().active());
    a.router->tick(600 * kMs);
    EXPECT_EQ(onPad(a.host), tap);
    EXPECT_FALSE(a.host.has("mouse BTN_LEFT 1"));
}

// Off with Select + R1: both were kept from the game, and so are their releases.
TEST(RouterMouseMode, TheComboThatTurnsItOffNeverReachesTheGame) {
    Arc a;
    a.mouseOn();
    a.key(BTN_SELECT, 1, 100);
    a.key(BTN_TR, 1, 100);
    a.router->tick(2100 * kMs);
    ASSERT_FALSE(a.router->mouse().active());
    a.key(BTN_TR, 0, 2200);
    a.key(BTN_SELECT, 0, 2200);
    for (const std::string& c : a.host.calls) EXPECT_NE(c.compare(0, 4, "pad "), 0) << c;
    a.key(BTN_TR, 1, 2300);
    EXPECT_TRUE(a.host.has("pad BTN_TR 1"));
}

// ---- the pad settings that wait for it, as in gammapad's InputTransformer ----

TEST(RouterMouseMode, GlobalSensitivityLeavesThePointerAlone) {
    Arc a;
    plug(&a);
    a.set(android::padxform::kSensitivityKey, "-3", 1);  // the sticks at half
    a.mouseOn();
    send(&a, EV_ABS, ABS_X, kStickMax, 10);
    a.router->tick(10 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 12"));
}

TEST(RouterMouseMode, WithAnalogToDpadTheStickIsStillThePointer) {
    Arc a;
    plug(&a);
    a.set(android::padxform::kAnalogToDpadKey, "1", 1);
    a.mouseOn();
    send(&a, EV_ABS, ABS_X, kStickMax, 10);
    a.router->tick(10 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 12"));  // Stick Speed, not the d-pad's 6
    // Off with it still pushed: the game's d-pad again.
    a.set(pp::kMouseActiveKey, "0", 20);
    EXPECT_TRUE(a.host.has("pad ABS_HAT0X 1"));
    EXPECT_EQ(stickX(a.host), "0");
}

// The stick pushed right is the bottom button for games. In Mouse Mode it only points, and turning it off with
// the stick held neither clicks nor presses the button in the game.
TEST(RouterMouseMode, AxisToButtonDoesNotClick) {
    Arc a;
    plug(&a);
    a.set(android::padxform::kAxisButtonsKey, "0:304:50:40:h", 1);
    a.mouseOn();
    send(&a, EV_ABS, ABS_X, kStickMax, 10);
    a.router->tick(10 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 12"));
    a.set(pp::kMouseActiveKey, "0", 20);
    send(&a, EV_ABS, ABS_X, 0, 30);
    EXPECT_FALSE(a.host.has("mouse BTN_LEFT 1"));
    EXPECT_FALSE(a.host.gameGotAnything());
    send(&a, EV_ABS, ABS_X, kStickMax, 40);
    EXPECT_TRUE(a.host.has("pad BTN_SOUTH 1"));
}

TEST(RouterMouseMode, WithDpadToAnalogTheArcsDpadStillMovesThePointer) {
    // The ARC's d-pad plays the left stick for games. In Mouse Mode it is the d-pad, at its own speed.
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kDpadToAnalogKey, "1", 2);
    a.set(pp::kMouseActiveKey, "1", 3);
    ASSERT_TRUE(a.router->mouse().active());
    a.key(BTN_DPAD_RIGHT, 1, 20);
    a.router->tick(20 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 6"));   // D-Pad Speed
    // A settings change meanwhile leaves it so.
    a.host.calls.clear();
    a.set(pp::kMouseDpadSpeedKey, "10", 30);
    a.router->tick(36 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 10"));
    for (int64_t ms = 52; ms <= 520; ms += 16) a.router->tick(ms * kMs);
    for (const std::string& c : a.host.calls) EXPECT_EQ(c.find("WHEEL"), std::string::npos) << c;
    EXPECT_EQ(stickX(a.host), "0");
    // Off with the d-pad still held: it is the game's left stick again, and never its d-pad.
    a.host.calls.clear();
    a.set(pp::kMouseActiveKey, "0", 600);
    EXPECT_EQ(stickX(a.host), std::to_string(kStickMax));
    EXPECT_FALSE(a.host.has("pad ABS_HAT0X 1"));
    // And on again, still held: the game's stick is centred and the pointer moves.
    a.host.calls.clear();
    a.set(pp::kMouseActiveKey, "1", 700);
    EXPECT_EQ(stickX(a.host), "0");
    EXPECT_FALSE(a.host.has("pad ABS_HAT0X 1"));
    a.router->tick(700 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 10"));
    a.key(BTN_DPAD_RIGHT, 0, 710);
    a.set(pp::kMouseActiveKey, "0", 720);
    EXPECT_EQ(stickX(a.host), "0");
    a.key(BTN_DPAD_RIGHT, 1, 730);
    EXPECT_EQ(stickX(a.host), std::to_string(kStickMax));
}

TEST(RouterMouseMode, WithDpadToAnalogTheArcsDpadStillDrivesTheBrowser) {
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kDpadToAnalogKey, "1", 2);
    a.set(pp::kGameBrowserKey, "1", 3);
    ASSERT_TRUE(a.router->browser().active());
    const auto cursorKeys = [&](int64_t ms) {
        a.key(BTN_SELECT, 1, ms);
        a.key(BTN_SOUTH, 1, ms + 1);   // the ARC's bottom button
        a.key(BTN_SOUTH, 0, ms + 2);
        a.key(BTN_SELECT, 0, ms + 3);
    };
    cursorKeys(5);
    ASSERT_FALSE(a.router->browser().cursorMode());
    a.key(BTN_DPAD_RIGHT, 1, 10);   // the arrows, from link to link
    EXPECT_TRUE(a.host.has("keys KEY_RIGHT 1"));
    a.key(BTN_DPAD_RIGHT, 0, 11);
    cursorKeys(20);
    ASSERT_TRUE(a.router->browser().cursorMode());
    a.host.calls.clear();
    a.key(BTN_DPAD_RIGHT, 1, 30);
    for (int64_t ms : {30, 46, 62}) a.router->tick(ms * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 2"));
    EXPECT_FALSE(a.host.has("mouse REL_HWHEEL 1"));
    a.key(BTN_DPAD_RIGHT, 0, 70);
    // The browser closes into Mouse Mode, then into the game: the d-pad is the stick only there.
    a.host.store[pp::kMouseActiveKey] = "1";
    a.set(pp::kGameBrowserKey, "0", 80);
    ASSERT_TRUE(a.router->mouse().active());
    a.host.calls.clear();
    a.key(BTN_DPAD_RIGHT, 1, 90);
    a.router->tick(90 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 6"));
    a.key(BTN_DPAD_RIGHT, 0, 91);
    a.set(pp::kMouseActiveKey, "0", 100);
    a.key(BTN_DPAD_RIGHT, 1, 110);
    EXPECT_EQ(stickX(a.host), std::to_string(kStickMax));
}

TEST(RouterMouseMode, ADevicesOnlyStickIsThePointerInTheBrowserAndInMouseMode) {
    PadSpec s;
    std::string err;
    ASSERT_TRUE(padd_test::parseSpec(
        R"({"pad": {"producer": "padd",
            "sources": [{"id": "p", "role": "buttons+sticks", "match": {"name": "p"}}],
            "buttons": [{"source": "p", "code": "BTN_SOUTH", "to": "BTN_SOUTH"},
                        {"source": "p", "code": "BTN_MODE", "to": "BTN_MODE"}],
            "sticks": [{"source": "p", "x": {"code": "ABS_X", "to": "ABS_X"},
                        "y": {"code": "ABS_Y", "to": "ABS_Y"}}],
            "hotkey": {"button": "BTN_MODE"}}})",
        &s, &err)) << err;
    Host host;
    Router router(s, &host);
    SourceCaps c;
    c.keys = {BTN_SOUTH, BTN_MODE};
    for (uint16_t axis : {ABS_X, ABS_Y}) c.abs[axis] = AbsInfo{0, kStickMin, kStickMax, 0, 0, 0};
    std::vector<std::optional<SourceCaps>> caps(1);
    caps[0] = c;
    router.begin(0);
    router.attachPad(caps);
    router.padReady("event9", 0);
    host.store[pp::kStagePidKey] = "4242";
    host.store[pp::kGameBrowserKey] = "1";
    router.applySettings(1 * kMs);
    ASSERT_TRUE(router.browser().active());
    SourceEvent e;
    e.source = 0;
    e.type = EV_ABS;
    e.code = ABS_X;
    e.value = kStickMax;
    router.padEvent(e, 10 * kMs);
    SourceEvent syn;
    syn.source = 0;
    syn.type = EV_SYN;
    syn.code = SYN_REPORT;
    router.padEvent(syn, 10 * kMs);
    for (int64_t ms : {10, 26, 42}) router.tick(ms * kMs);
    EXPECT_TRUE(host.has("mouse REL_X 12"));
    EXPECT_FALSE(host.has("mouse REL_HWHEEL 1"));
    // Mouse Mode after the browser, the stick still pushed.
    host.calls.clear();
    host.store[pp::kGameBrowserKey] = "0";
    host.store[pp::kMouseActiveKey] = "1";
    router.applySettings(50 * kMs);
    ASSERT_TRUE(router.mouse().active());
    for (int64_t ms : {50, 66, 82}) router.tick(ms * kMs);
    EXPECT_TRUE(host.has("mouse REL_X 12"));
    EXPECT_FALSE(host.has("mouse REL_HWHEEL 1"));
}

TEST(RouterMouseMode, WhatWasLetGoInTheBrowserIsNotHeldAfterIt) {
    Arc a;
    plug(&a);
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kMouseActiveKey, "1", 2);
    send(&a, EV_ABS, ABS_X, kStickMax, 10);
    a.key(BTN_EAST, 1, 11);   // the ARC's A: a click
    ASSERT_TRUE(a.host.has("mouse BTN_LEFT 1"));
    a.set(pp::kGameBrowserKey, "1", 20);
    send(&a, EV_ABS, ABS_X, 0, 30);
    a.key(BTN_EAST, 0, 31);
    // The Quick Menu over the browser: Browser Mode steps aside, and no old push moves the pointer.
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 40 * kMs));
    ASSERT_FALSE(a.router->browser().active());
    ASSERT_TRUE(a.router->mouse().active());
    EXPECT_EQ(a.router->mouse().nextDeadlineNs(), -1);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOff, 50 * kMs));
    a.set(pp::kGameBrowserKey, "0", 60);
    ASSERT_TRUE(a.router->mouse().active());
    a.host.calls.clear();
    a.key(BTN_EAST, 1, 70);   // the first press after it clicks
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 1"));
}

TEST(RouterMouseMode, TheComboEndsWithThePadThatHeldIt) {
    Arc a;
    plug(&a);
    a.set(pp::kStagePidKey, "4242", 1);
    send(&a, EV_KEY, BTN_SELECT, 1, 100);
    send(&a, EV_KEY, BTN_TR, 1, 100);
    ASSERT_EQ(a.router->mouse().nextDeadlineNs(), 2100 * kMs);
    a.router->padLeft(0, 1000 * kMs);
    EXPECT_EQ(a.router->mouse().nextDeadlineNs(), -1);
    a.router->tick(2100 * kMs);
    EXPECT_NE(a.host.store[pp::kMouseActiveKey], "1");
    EXPECT_FALSE(a.router->mouse().active());
}

// Controller Bindings turned off during the hold writes the switch "0": the hold's end must not turn it on.
TEST(RouterMouseMode, ControllerBindingsOffDuringTheComboStaysOff) {
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kMouseActiveKey, "1", 2);
    a.key(BTN_SELECT, 1, 100);
    a.key(BTN_TR, 1, 100);
    a.set(pp::kBindingsKey, "0", 1000);
    ASSERT_EQ(a.host.store[pp::kMouseActiveKey], "0");
    a.router->tick(2100 * kMs);
    EXPECT_EQ(a.host.store[pp::kMouseActiveKey], "0");
    a.set(pp::kBindingsKey, "1", 3000);
    EXPECT_FALSE(a.router->mouse().active());
}

// In the Quick Menu, Select and R1 are the menu's: Mouse Mode turned on behind it, and the game had lost its
// sticks and buttons when the menu closed.
TEST(RouterMouseMode, TheComboDoesNothingInTheQuickMenu) {
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 50 * kMs));
    a.key(BTN_SELECT, 1, 100);
    a.key(BTN_TR, 1, 100);
    EXPECT_EQ(a.router->mouse().nextDeadlineNs(), -1);
    a.router->tick(2100 * kMs);
    EXPECT_NE(a.host.store[pp::kMouseActiveKey], "1");
    // Closed with both still held: nothing, also when the button that closed it is let go only now or another one
    // is pressed; pressed again, it works.
    a.key(BTN_SOUTH, 1, 2900);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOff, 3000 * kMs));
    a.key(BTN_SOUTH, 0, 3100);
    a.key(BTN_EAST, 1, 3200);
    a.key(BTN_EAST, 0, 3300);
    EXPECT_EQ(a.router->mouse().nextDeadlineNs(), -1);
    a.router->tick(6000 * kMs);
    EXPECT_NE(a.host.store[pp::kMouseActiveKey], "1");
    EXPECT_FALSE(a.router->mouse().active());
    a.key(BTN_TR, 0, 6100);
    a.key(BTN_TR, 1, 6200);
    a.router->tick(8200 * kMs);
    EXPECT_EQ(a.host.store[pp::kMouseActiveKey], "1");
    EXPECT_TRUE(a.router->mouse().active());
}

// The menu opened during the hold: the hold's end changes nothing, with Mouse Mode off or on.
TEST(RouterMouseMode, TheQuickMenuOpenedDuringTheComboEndsIt) {
    for (const bool on : {false, true}) {
        const std::string before = on ? "1" : "0";
        Arc a;
        a.set(pp::kStagePidKey, "4242", 1);
        a.set(pp::kMouseActiveKey, before, 2);
        a.key(BTN_SELECT, 1, 100);
        a.key(BTN_TR, 1, 100);
        ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 1000 * kMs));
        a.router->tick(2100 * kMs);
        ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOff, 3000 * kMs));
        a.router->tick(6000 * kMs);
        EXPECT_EQ(a.host.store[pp::kMouseActiveKey], before);
        EXPECT_EQ(a.router->mouse().active(), on);
    }
}
