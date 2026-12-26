// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Mouse Mode (core/MouseMode.h; DECISIONS.md CU-PADD-MOUSE-1 to 6): Nano's rows read with their
// defaults; off, every event passes; turning on lets the game go of what it takes; the clicks, the
// pointer from the right stick and the d-pad (Boost after 1 s), the wheel from the left stick, the
// left stick as the pointer on a pad with one stick; turning off lets the mouse go and gives the game
// its axes; the combo; and in the Router, on the ARC's pad with a fake host: only with a launch in
// front, the device made and let go, Select + R1, Controller Bindings and padd's start.
#include "core/MouseMode.h"

#include <linux/input.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/Router.h"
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
    l.padKeys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_SELECT, BTN_START};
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

MouseMode on(bool rightStick = true) {
    MouseMode m;
    m.configure(twoSticks(), rightStick);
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
    m.configure(twoSticks(), true);
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 1), abs(ABS_RX, 20000)})),
              (S{"pad BTN_SOUTH 1", "pad ABS_RX 20000", "pad SYN_REPORT 0"}));
    std::vector<OutEvent> out;
    m.tick(16 * kMs, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(m.nextDeadlineNs(), -1);
}

TEST(MouseMode, WhatItTakes) {
    MouseMode m;
    m.configure(twoSticks(), true);
    for (uint16_t k : {BTN_SOUTH, BTN_WEST, BTN_TL2, BTN_TR2}) EXPECT_TRUE(m.consumes(EV_KEY, k)) << k;
    for (uint16_t k : {BTN_EAST, BTN_NORTH, BTN_TL, BTN_TR, BTN_SELECT, BTN_START}) EXPECT_FALSE(m.consumes(EV_KEY, k)) << k;
    for (uint16_t a : {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y, ABS_Z, ABS_RZ}) EXPECT_TRUE(m.consumes(EV_ABS, a));
    EXPECT_FALSE(m.consumes(EV_KEY, BTN_DPAD_UP));  // this pad's d-pad is a hat
}

TEST(MouseMode, TurningOnLetsTheGameGo) {
    MouseMode m;
    m.configure(twoSticks(), true);
    filtered(m, batch({key(BTN_SOUTH, 1), abs(ABS_RX, 30000), abs(ABS_Z, 200)}));
    std::vector<OutEvent> out;
    m.setActive(true, 0, &out);
    EXPECT_EQ(show(out), (S{"pad BTN_SOUTH 0", "pad ABS_Z 0", "pad ABS_RX 0", "pad SYN_REPORT 0"}));
    // The bottom button held across the switch never clicks, and its release is the game's no more.
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 0)})), S{});
    // The trigger pulled across the switch clicks only after it is let go.
    EXPECT_EQ(filtered(m, batch({abs(ABS_Z, 255)})), S{});
    EXPECT_EQ(filtered(m, batch({abs(ABS_Z, 0)})), S{});
    EXPECT_EQ(filtered(m, batch({abs(ABS_Z, 255)})), (S{"mouse BTN_RIGHT 1", "mouse SYN_REPORT 0"}));
}

TEST(MouseMode, ClicksAndTheRestOfThePad) {
    MouseMode m = on();
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 1)})), (S{"mouse BTN_LEFT 1", "mouse SYN_REPORT 0"}));
    EXPECT_EQ(filtered(m, batch({key(BTN_TR2, 1)})), S{});  // the left button is already down
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 0)})), S{});
    EXPECT_EQ(filtered(m, batch({key(BTN_TR2, 0)})), (S{"mouse BTN_LEFT 0", "mouse SYN_REPORT 0"}));
    EXPECT_EQ(filtered(m, batch({key(BTN_WEST, 1)})), (S{"mouse BTN_RIGHT 1", "mouse SYN_REPORT 0"}));
    EXPECT_EQ(filtered(m, batch({key(BTN_WEST, 0)})), (S{"mouse BTN_RIGHT 0", "mouse SYN_REPORT 0"}));
    // R2 as an axis: past half travel, then under 40 %.
    EXPECT_EQ(filtered(m, batch({abs(ABS_RZ, 100)})), S{});
    EXPECT_EQ(filtered(m, batch({abs(ABS_RZ, 140)})), (S{"mouse BTN_LEFT 1", "mouse SYN_REPORT 0"}));
    EXPECT_EQ(filtered(m, batch({abs(ABS_RZ, 110)})), S{});
    EXPECT_EQ(filtered(m, batch({abs(ABS_RZ, 90)})), (S{"mouse BTN_LEFT 0", "mouse SYN_REPORT 0"}));
    // Every other button is the game's.
    EXPECT_EQ(filtered(m, batch({key(BTN_EAST, 1), key(BTN_START, 1)})),
              (S{"pad BTN_EAST 1", "pad BTN_START 1", "pad SYN_REPORT 0"}));
}

TEST(MouseMode, TheSourceTagGoesWithItsButton) {
    MouseMode m = on();
    const OutEvent tag{Dev::Pad, EV_MSC, MSC_SERIAL, 1};
    EXPECT_EQ(filtered(m, batch({tag, key(BTN_SOUTH, 1), tag, key(BTN_EAST, 1)})),
              (S{"pad MSC_SERIAL 1", "pad BTN_EAST 1", "pad SYN_REPORT 0", "mouse BTN_LEFT 1", "mouse SYN_REPORT 0"}));
    // Other devices' events pass whatever they are.
    EXPECT_EQ(filtered(m, {OutEvent{Dev::Keys, EV_KEY, KEY_F1, 1}, OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0}}),
              (S{"keys KEY_F1 1", "keys SYN_REPORT 0"}));
}

TEST(MouseMode, TheRightStickMovesThePointer) {
    MouseMode m = on();
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    EXPECT_EQ(filtered(m, batch({abs(ABS_RX, kStickMax)}), 100), S{});
    EXPECT_EQ(m.nextDeadlineNs(), 100 * kMs);  // the first step at once
    std::vector<OutEvent> out;
    m.tick(100 * kMs, &out);
    EXPECT_EQ(show(out), (S{"mouse REL_X 12", "mouse SYN_REPORT 0"}));  // Stick Speed at full tilt
    EXPECT_EQ(m.nextDeadlineNs(), 100 * kMs + MouseMode::kTickNs);
    // Inside the dead zone it stops.
    filtered(m, batch({abs(ABS_RX, 3000)}), 110);
    out.clear();
    m.tick(116 * kMs, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    // Half tilt is a quarter of the speed (the square of the tilt), and up is negative Y.
    filtered(m, batch({abs(ABS_RX, 0), abs(ABS_RY, kStickMin / 2)}), 200);
    std::map<uint16_t, int> t = steps(m, 200, 200 + 15 * 16);
    EXPECT_EQ(t[REL_Y], -16 * 3);
    EXPECT_EQ(t.count(REL_X), 0u);
}

TEST(MouseMode, TheDpadSpeedsUpToBoost) {
    MouseMode m = on();
    filtered(m, batch({abs(ABS_HAT0X, 1)}), 0);
    std::vector<OutEvent> out;
    m.tick(0, &out);
    EXPECT_EQ(show(out), (S{"mouse REL_X 6", "mouse SYN_REPORT 0"}));  // D-Pad Speed
    out.clear();
    m.tick(1000 * kMs, &out);  // held 1 s: Boost 2x
    EXPECT_EQ(show(out), (S{"mouse REL_X 12", "mouse SYN_REPORT 0"}));
    filtered(m, batch({abs(ABS_HAT0X, 0)}), 1010);
    out.clear();
    m.tick(1016 * kMs, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(m.nextDeadlineNs(), -1);
}

TEST(MouseMode, TheLeftStickScrolls) {
    MouseMode m = on();
    filtered(m, batch({abs(ABS_Y, kStickMin)}), 0);  // up
    std::map<uint16_t, int> t = steps(m, 0, 1000);
    EXPECT_EQ(t.count(REL_X) + t.count(REL_Y), 0u);
    EXPECT_EQ(t[REL_WHEEL], 25);  // Scroll Speed 4: 0.4 of a notch in each of 63 steps
}

// A small push past the dead zone shows at once. With the speed counted from a 20 % dead zone's edge, a stick
// at 21 % took 8 s to move the pointer one pixel and 20 s to turn the wheel one notch.
TEST(MouseMode, ASlightTiltIsNotLost) {
    MouseMode m = on();
    filtered(m, batch({abs(ABS_RX, 4000), abs(ABS_Y, 5900)}), 0);  // inside both dead zones: at rest
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    filtered(m, batch({abs(ABS_RX, 5000)}), 0);
    std::map<uint16_t, int> t = steps(m, 0, 48);
    EXPECT_EQ(t[REL_X], 1);
    EXPECT_EQ(t.count(REL_WHEEL), 0u);
    MouseMode w = on();
    filtered(w, batch({abs(ABS_Y, 6100)}), 0);
    t = steps(w, 0, 208);
    EXPECT_EQ(t[REL_WHEEL], -1);
    EXPECT_EQ(t.count(REL_X) + t.count(REL_Y), 0u);
}

TEST(MouseMode, OneStickIsThePointer) {
    MouseMode m = on(/*rightStick=*/false);
    filtered(m, batch({abs(ABS_X, kStickMax)}), 0);
    std::map<uint16_t, int> t = steps(m, 0, 0);
    EXPECT_EQ(t[REL_X], 12);
    EXPECT_EQ(t.count(REL_WHEEL), 0u);
}

TEST(MouseMode, TurningOffLetsTheMouseGoAndGivesTheGameItsAxes) {
    MouseMode m = on();
    filtered(m, batch({key(BTN_SOUTH, 1), abs(ABS_X, 20000)}));
    std::vector<OutEvent> out;
    m.setActive(false, 0, &out);
    EXPECT_EQ(show(out), (S{"mouse BTN_LEFT 0", "mouse SYN_REPORT 0", "pad ABS_X 20000", "pad SYN_REPORT 0"}));
    EXPECT_EQ(m.nextDeadlineNs(), -1);
    // The game never saw the bottom button pressed: its release is dropped, the next press is the game's.
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 0)})), S{});
    EXPECT_EQ(filtered(m, batch({key(BTN_SOUTH, 1)})), (S{"pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
}

TEST(MouseMode, TheComboHeldTwoSeconds) {
    MouseMode m;
    m.configure(twoSticks(), true);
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

// Another button's press or release neither starts the hold again nor ends it.
TEST(MouseMode, OtherButtonsLeaveTheComboAlone) {
    MouseMode m;
    m.configure(twoSticks(), true);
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
    m.configure(twoSticks(), true);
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
    int buttons = -1;

    explicit Arc(const std::string& active = "") {
        if (!active.empty()) host.store[pp::kMouseActiveKey] = active;
        PadSpec s;
        std::string err;
        EXPECT_TRUE(loadPadSpec(padd_test::linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &s, &err)) << err;
        router.reset(new Router(s, &host));
        const PadSpec& spec = router->spec();
        buttons = spec.sourceIndex("gpio-keys-control");
        std::vector<std::optional<SourceCaps>> caps(spec.sources.size());
        SourceCaps b;
        b.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_SELECT, BTN_START, BTN_TL, BTN_TR};
        caps[buttons] = b;
        router->begin(0);
        router->attachPad(caps);
        router->padReady("event9", 0);
    }
    void key(uint16_t code, int value, int64_t ms) {
        SourceEvent e;
        e.source = buttons;
        e.type = EV_KEY;
        e.code = code;
        e.value = value;
        router->padEvent(e, ms * kMs);
        SourceEvent syn;
        syn.source = buttons;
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
    // The ARC's bottom button (labelled B, BTN_EAST on its driver) is Thimsy Gamepad's BTN_SOUTH by
    // position: the left button.
    a.key(BTN_EAST, 1, 10);
    EXPECT_TRUE(a.host.has("mouse BTN_LEFT 1"));
    EXPECT_FALSE(a.host.has("pad BTN_SOUTH 1"));
    a.key(BTN_NORTH, 1, 20);
    EXPECT_TRUE(a.host.has("pad BTN_NORTH 1"));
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
    // Browser Mode's pointer still goes out: Select+A turns cursor mode on, the d-pad moves it.
    a.host.calls.clear();
    a.key(BTN_SELECT, 1, 10);
    a.key(BTN_EAST, 1, 11);   // the ARC's bottom button: BTN_SOUTH by position
    a.key(BTN_EAST, 0, 12);
    a.key(BTN_SELECT, 0, 13);
    ASSERT_TRUE(a.router->browser().cursorMode());
    EXPECT_EQ(a.host.store[pp::kSessionRequestKey], "browser-cursor:on");   // the session's banner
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
    // front): Browser Mode steps aside and comes back in cursor mode, as gammapad's.
    Arc a;
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kGameBrowserKey, "1", 2);
    a.key(BTN_SELECT, 1, 10);
    a.key(BTN_EAST, 1, 11);   // the ARC's bottom button
    a.key(BTN_EAST, 0, 12);
    a.key(BTN_SELECT, 0, 13);
    ASSERT_TRUE(a.router->browser().cursorMode());
    a.host.store[pp::kSessionRequestKey] = "";
    a.set(pp::kGameBrowserKey, "0", 20);
    EXPECT_FALSE(a.router->browser().active());
    a.set(pp::kGameBrowserKey, "1", 30);
    EXPECT_TRUE(a.router->browser().active());
    EXPECT_TRUE(a.router->browser().cursorMode());
    EXPECT_EQ(a.host.store[pp::kSessionRequestKey], "");   // nothing was switched: no banner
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
    c.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START};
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
    // The same in Mouse Mode, at the speed of its row: the left stick scrolls and moves no pointer.
    Arc a;
    plug(&a, {ABS_X, ABS_Y, ABS_RX, ABS_RY});
    a.set(pp::kStagePidKey, "4242", 1);
    a.set(pp::kMouseStickSpeedKey, "30", 2);
    a.set(pp::kMouseActiveKey, "1", 3);
    ASSERT_TRUE(a.router->mouse().active());
    send(&a, EV_ABS, ABS_RX, kStickMax, 10);
    a.router->tick(10 * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_X 30"));
    send(&a, EV_ABS, ABS_RX, 0, 20);
    a.host.calls.clear();
    send(&a, EV_ABS, ABS_Y, kStickMax, 30);
    // Scroll Speed 4: a notch about every third step.
    for (int step = 0; step <= 3; ++step) a.router->tick((30 + 16 * step) * kMs);
    EXPECT_TRUE(a.host.has("mouse REL_WHEEL -1"));
    for (const std::string& c : a.host.calls) EXPECT_NE(c.compare(0, 11, "mouse REL_Y"), 0) << c;
}

TEST(RouterMouseMode, WithDpadToAnalogTheArcsDpadStillMovesThePointer) {
    // The ARC's d-pad plays the left stick for games. In Mouse Mode that stick is the wheel, and nothing on
    // the handheld would move the pointer.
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
    a.key(BTN_DPAD_RIGHT, 1, 10);   // the arrows, from link to link
    EXPECT_TRUE(a.host.has("keys KEY_RIGHT 1"));
    a.key(BTN_DPAD_RIGHT, 0, 11);
    a.key(BTN_SELECT, 1, 20);
    a.key(BTN_EAST, 1, 21);   // the ARC's bottom button: cursor mode
    a.key(BTN_EAST, 0, 22);
    a.key(BTN_SELECT, 0, 23);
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
    a.key(BTN_EAST, 1, 11);   // the ARC's bottom button: a click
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
    a.key(BTN_EAST, 1, 2900);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOff, 3000 * kMs));
    a.key(BTN_EAST, 0, 3100);
    a.key(BTN_SOUTH, 1, 3200);
    a.key(BTN_SOUTH, 0, 3300);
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
