// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// padd's dock wake (core/DockWake.h; DECISIONS.md CU-W40-D7-4, nano-144's gammapad DockWake): armed
// with the session's dock.idle under a launch and at the home, except while Nano's own sleep loop
// reads the buttons; a button or the d-pad asks the session's
// "wake" at most once per 2 s, a stick never; the game gets none of the waking press, not even its
// release after the wake, while a key held before the sleep is still let go; and in the Router, on
// the ARC's pad with a fake host, the request written and the merger kept out.
#include "core/DockWake.h"

#include <linux/input.h>

#include <algorithm>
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
using V = DockWake::Verdict;

TEST(DockWake, ArmedDockedAsleepExceptInNanosOwnSleepLoop) {
    EXPECT_TRUE(DockWake::armedFrom("1", true, false));    // a launch in front
    EXPECT_TRUE(DockWake::armedFrom("1", true, true));     // a launch, whatever Nano left set
    EXPECT_TRUE(DockWake::armedFrom("1", false, false));   // the home, a session sleep: padd wakes it
    EXPECT_FALSE(DockWake::armedFrom("1", false, true));   // the home in Nano's own loop: it reads them
    EXPECT_FALSE(DockWake::armedFrom("0", true, false));
    EXPECT_FALSE(DockWake::armedFrom("", false, false));
}

TEST(DockWake, DisarmedEverythingPasses) {
    DockWake w;
    EXPECT_EQ(w.event(0, EV_KEY, BTN_SOUTH, 1, 0), V::Pass);
    EXPECT_EQ(w.event(0, EV_KEY, BTN_SOUTH, 0, 1), V::Pass);
    EXPECT_EQ(w.event(0, EV_ABS, ABS_X, 500, 2), V::Pass);
}

TEST(DockWake, AButtonOrTheDpadWakesAtMostOncePerTwoSeconds) {
    DockWake w;
    w.setArmed(true);
    EXPECT_EQ(w.event(0, EV_KEY, BTN_SOUTH, 1, 1000), V::Wake);
    EXPECT_EQ(w.event(0, EV_KEY, BTN_SOUTH, 0, 1100), V::Drop);
    EXPECT_EQ(w.event(0, EV_ABS, ABS_HAT0X, -1, 2000), V::Drop);   // inside the gap
    EXPECT_EQ(w.event(0, EV_ABS, ABS_HAT0X, 0, 2100), V::Drop);
    EXPECT_EQ(w.event(5, EV_KEY, BTN_EAST, 1, 3000), V::Wake);     // another pad, after the gap
    EXPECT_EQ(w.event(5, EV_KEY, BTN_EAST, 0, 3100), V::Drop);
}

TEST(DockWake, AStickNeverWakesAndIsDropped) {
    DockWake w;
    w.setArmed(true);
    EXPECT_EQ(w.event(0, EV_ABS, ABS_X, 30000, 0), V::Drop);
    EXPECT_EQ(w.event(0, EV_ABS, ABS_RZ, 255, 0), V::Drop);
    EXPECT_EQ(w.event(0, EV_KEY, BTN_SOUTH, 2, 0), V::Drop);   // a repeat is not a press
    EXPECT_EQ(w.event(0, EV_SYN, SYN_REPORT, 0, 0), V::Pass);  // frames carry nothing by themselves
}

TEST(DockWake, AKeyHeldBeforeTheSleepIsStillLetGo) {
    DockWake w;
    w.setArmed(true);
    EXPECT_EQ(w.event(0, EV_KEY, BTN_TL, 0, 0), V::Pass);
    EXPECT_EQ(w.event(0, EV_ABS, ABS_HAT0Y, 0, 0), V::Pass);
    EXPECT_FALSE(w.pending());
}

TEST(DockWake, TheWakingPressNeverReachesTheGame) {
    DockWake w;
    w.setArmed(true);
    EXPECT_EQ(w.event(0, EV_KEY, BTN_START, 1, 0), V::Wake);
    EXPECT_EQ(w.event(0, EV_ABS, ABS_HAT0Y, 1, 10), V::Drop);
    EXPECT_TRUE(w.pending());
    w.setArmed(false);   // the device woke with both still held
    EXPECT_EQ(w.event(0, EV_KEY, BTN_START, 2, 100), V::Drop);   // its repeat
    EXPECT_EQ(w.event(0, EV_KEY, BTN_START, 0, 200), V::Drop);   // its release
    EXPECT_EQ(w.event(0, EV_KEY, BTN_START, 1, 300), V::Pass);   // a new press is the game's
    EXPECT_EQ(w.event(0, EV_KEY, BTN_START, 0, 400), V::Pass);
    EXPECT_EQ(w.event(0, EV_ABS, ABS_HAT0Y, -1, 500), V::Pass);  // pushed the other way: a new press
    EXPECT_FALSE(w.pending());
}

TEST(DockWake, APadThatGoesIsForgotten) {
    DockWake w;
    w.setArmed(true);
    EXPECT_EQ(w.event(3, EV_KEY, BTN_SOUTH, 1, 0), V::Wake);
    w.padGone(3);
    EXPECT_FALSE(w.pending());
    w.setArmed(false);
    EXPECT_EQ(w.event(3, EV_KEY, BTN_SOUTH, 0, 10), V::Pass);
}

namespace {

constexpr int64_t kMs = 1000000;

class Host : public RouterHost {
 public:
    std::map<std::string, std::string> store;
    std::vector<std::string> calls;
    int padEventCalls = 0;

    void padEvents(const std::vector<OutEvent>& evs) override {
        ++padEventCalls;
        for (const OutEvent& e : evs) calls.push_back(padd_test::fmt(e));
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
    // How often padd asked the session for verb: its line is the last of what is written.
    int requests(const std::string& verb) const {
        const std::string start = std::string("set ") + pp::kPaddRequestKey + "=";
        return static_cast<int>(std::count_if(calls.begin(), calls.end(), [&](const std::string& c) {
            return c.compare(0, start.size(), start) == 0 && c.substr(c.rfind(':') + 1) == verb;
        }));
    }
};

struct Arc {
    Host host;
    std::unique_ptr<Router> router;
    int buttons = -1;

    Arc() {
        PadSpec s;
        std::string err;
        EXPECT_TRUE(loadPadSpec(padd_test::linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &s, &err)) << err;
        router.reset(new Router(s, &host));
        const PadSpec& spec = router->spec();
        buttons = spec.sourceIndex("gpio-keys-control");
        std::vector<std::optional<SourceCaps>> caps(spec.sources.size());
        SourceCaps b;
        b.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_SELECT, BTN_START};
        caps[buttons] = b;
        router->begin(0);
        router->attachPad(caps);
        router->padReady("event9", 0);
        host.calls.clear();
        host.padEventCalls = 0;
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

TEST(RouterDockWake, UnderAGameAButtonAsksTheSessionToWake) {
    Arc a;
    a.set(pp::kGamePidKey, "4242", 1);
    a.set(pp::kPowerStateKey, "sleeping", 2);
    a.set(pp::kDockIdleKey, "1", 3);
    a.host.calls.clear();
    a.host.padEventCalls = 0;
    a.key(BTN_SOUTH, 1, 10);
    a.key(BTN_SOUTH, 0, 20);
    EXPECT_EQ(a.host.requests(pp::kDockWakeVerb), 1);
    EXPECT_EQ(a.host.padEventCalls, 0);   // the game got nothing
    a.key(BTN_EAST, 1, 1000);             // inside the 2 s
    EXPECT_EQ(a.host.requests(pp::kDockWakeVerb), 1);
    a.key(BTN_EAST, 0, 1100);
    // The session wakes: dock.idle goes "0" and the buttons are the game's again.
    a.set(pp::kDockIdleKey, "0", 1200);
    a.set(pp::kPowerStateKey, "awake", 1200);
    a.key(BTN_SOUTH, 1, 1300);
    EXPECT_GT(a.host.padEventCalls, 0);
}

// A session sleep at the home (the Power key): Nano is awake behind the blanked screen, its
// screenoff key "0", and no loop of its reads a button as a wake -- padd asks the session, and
// the waking press does not reach Nano's menu either.
TEST(RouterDockWake, AtTheHomeASessionSleepWakesOnAButton) {
    Arc a;
    a.set(pp::kPowerStateKey, "sleeping", 2);
    a.set(pp::kNanoScreenOffKey, "0", 2);
    a.set(pp::kDockIdleKey, "1", 3);
    a.host.calls.clear();
    a.host.padEventCalls = 0;
    a.key(BTN_SOUTH, 1, 10);
    a.key(BTN_SOUTH, 0, 20);
    EXPECT_EQ(a.host.requests(pp::kDockWakeVerb), 1);
    EXPECT_EQ(a.host.padEventCalls, 0);
}

// Nano's own sleep loop at the home (its idle timeout: screenoff "1" before it asked the session
// to sleep) reads the buttons itself; a press padd swallowed would never reach it.
TEST(RouterDockWake, AtTheHomeNanosOwnSleepLoopReadsTheButtonsItself) {
    Arc a;
    a.set(pp::kPowerStateKey, "sleeping", 2);
    a.set(pp::kNanoScreenOffKey, "1", 2);
    a.set(pp::kDockIdleKey, "1", 3);
    a.host.calls.clear();
    a.host.padEventCalls = 0;
    a.key(BTN_SOUTH, 1, 10);
    EXPECT_EQ(a.host.requests(pp::kDockWakeVerb), 0);
    EXPECT_GT(a.host.padEventCalls, 0);   // Nano's sleep loop gets the press through the pad
}

// A sleep without a suspend (power.mem_sleep "none") over a game, no dock: buttons pressed in a bag
// neither wake the device nor wait in the frozen game's queue.
TEST(RouterAsleep, PressesOverAFrozenGameGoNowhere) {
    Arc a;
    a.set(pp::kGamePidKey, "4242", 1);
    a.key(BTN_EAST, 1, 2);   // held as the screen goes off
    a.set(pp::kPowerStateKey, "sleeping", 3);
    a.host.calls.clear();
    a.host.padEventCalls = 0;
    a.key(BTN_SOUTH, 1, 10);
    a.key(BTN_SOUTH, 0, 20);
    EXPECT_EQ(a.host.padEventCalls, 0);
    EXPECT_EQ(a.host.requests(pp::kDockWakeVerb), 0);
    a.key(BTN_EAST, 0, 30);
    EXPECT_GT(a.host.padEventCalls, 0);   // its release arrives: nothing stays held
    // The wake shows the game and lets it run, and starts Wi-Fi before it says "awake": a press counts.
    a.set(pp::kGameWokenKey, "1", 40);
    a.host.padEventCalls = 0;
    a.key(BTN_SOUTH, 1, 50);
    EXPECT_GT(a.host.padEventCalls, 0);
    a.key(BTN_SOUTH, 0, 60);
    a.set(pp::kPowerStateKey, "awake", 70);
    a.host.padEventCalls = 0;
    a.key(BTN_SOUTH, 1, 80);
    EXPECT_GT(a.host.padEventCalls, 0);
    a.key(BTN_SOUTH, 0, 90);
    // The next sleep, as the session writes it: the last wake counts for nothing.
    a.set(pp::kGameWokenKey, "0", 100);
    a.set(pp::kPowerStateKey, "sleeping", 100);
    a.host.padEventCalls = 0;
    a.key(BTN_SOUTH, 1, 110);
    EXPECT_EQ(a.host.padEventCalls, 0);
}

// Nano died in its own sleep loop: the session puts screenoff back to "0" when Nano is gone
// (CU-GROUP-W40-1), while the docked doze goes on. No loop reads the buttons then, so padd wakes.
TEST(RouterDockWake, WhenNanoDiesInItsSleepLoopPaddWakes) {
    Arc a;
    a.set(pp::kPowerStateKey, "sleeping", 2);
    a.set(pp::kNanoScreenOffKey, "1", 2);
    a.set(pp::kDockIdleKey, "1", 3);
    a.set(pp::kNanoScreenOffKey, "0", 50);
    a.host.calls.clear();
    a.host.padEventCalls = 0;
    a.key(BTN_SOUTH, 1, 100);
    a.key(BTN_SOUTH, 0, 110);
    EXPECT_EQ(a.host.requests(pp::kDockWakeVerb), 1);
    EXPECT_EQ(a.host.padEventCalls, 0);
}

// The button that woke the device, read again as held (its events were lost, or its node came back): the
// game has it down then, so its release must reach the game too.
TEST(RouterDockWake, AWakingButtonReadAgainIsLetGo) {
    Arc a;
    a.set(pp::kGamePidKey, "4242", 1);
    a.set(pp::kDockIdleKey, "1", 3);
    a.key(BTN_NORTH, 1, 10);
    ASSERT_EQ(a.host.requests(pp::kDockWakeVerb), 1);
    a.set(pp::kDockIdleKey, "0", 20);
    a.host.calls.clear();
    a.router->syncSource(a.buttons, {BTN_NORTH}, {}, 30 * kMs);
    a.key(BTN_NORTH, 0, 40);
    EXPECT_EQ(std::count(a.host.calls.begin(), a.host.calls.end(), "pad BTN_NORTH 1"), 1);
    EXPECT_EQ(std::count(a.host.calls.begin(), a.host.calls.end(), "pad BTN_NORTH 0"), 1);
}
