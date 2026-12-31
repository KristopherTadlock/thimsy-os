// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Intercept as a lease held by tap connections (docs/linux/overlay.md section 8, guard 3; Q-5's padd
// half; DECISIONS.md CU-PADD-ROUTER) and the hotkey router's wiring in the daemon's Router
// (core/Router.h), on the ARC's pad with a fake host: a summon gives the lease to the connected tap
// clients before the summon record, a closed connection gives it back at once, the store key is only
// a mirror and changes nothing, held buttons are let go in one batch (Q4), the emergency drops every
// lease and resets the overlay, the overlay's key requests, and quit through the stage or the session.
#include "core/Router.h"

#include <linux/input.h>

#include <algorithm>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/padd_protocol.h"

using namespace padd;
namespace pp = thimsy::padd;

namespace {

constexpr int64_t kMs = 1000000;

class LeaseHost : public RouterHost {
 public:
    std::map<std::string, std::string> store;
    std::vector<std::string> calls;                  // in order: what the router asked of the daemon
    std::vector<std::vector<OutEvent>> padBatches;   // each padEvents call
    bool stageUp = true;                             // the stage's socket takes a verb
    int profileLoads = 0;
    bool lastSafeMode = false;
    HotkeyProfiles profiles;  // given to the router when haveProfiles is set
    bool haveProfiles = false;

    void padEvents(const std::vector<OutEvent>& evs) override {
        padBatches.push_back(evs);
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
    void summonTap(int player, int which, int32_t) override {
        calls.push_back("summon " + std::to_string(which) + " player " + std::to_string(player));
    }
    bool createPlayer(int, const Layout&, std::string*) override { return false; }
    void destroyPlayer(int) override {}
    void interceptChanged(bool on) override { calls.push_back(on ? "intercept on" : "intercept off"); }
    bool stage(const std::string& verb) override {
        calls.push_back("stage " + verb);
        return stageUp;
    }
    bool hotkeyProfiles(bool safeMode, HotkeyProfiles* out) override {
        ++profileLoads;
        lastSafeMode = safeMode;
        if (!haveProfiles) return false;  // the built-in fallback
        *out = profiles;
        return true;
    }

    bool called(const std::string& c) const { return std::find(calls.begin(), calls.end(), c) != calls.end(); }
    long at(const std::string& c) const {
        auto it = std::find(calls.begin(), calls.end(), c);
        return it == calls.end() ? -1 : static_cast<long>(it - calls.begin());
    }
};

PadSpec arcSpec() {
    PadSpec s;
    std::string err;
    EXPECT_TRUE(loadPadSpec(padd_test::linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &s, &err)) << err;
    return s;
}

// The ARC's pad standing: its buttons and its function button (adc-keys-home's BTN_BACK).
struct Arc {
    LeaseHost host;
    std::unique_ptr<Router> router;
    int buttons = -1, home = -1;

    using Store = std::map<std::string, std::string>;
    // Arc a({{key, value}, ...}): with the map alone, g++ 9 finds that ambiguous.
    explicit Arc(std::initializer_list<Store::value_type> store) : Arc(Store(store)) {}
    explicit Arc(const Store& store = {}) {
        host.store = store;
        router.reset(new Router(arcSpec(), &host));
        const PadSpec& spec = router->spec();
        buttons = spec.sourceIndex("gpio-keys-control");
        home = spec.sourceIndex("adc-keys-home");
        std::vector<std::optional<SourceCaps>> caps(spec.sources.size());
        SourceCaps b;
        b.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_SELECT, BTN_START};
        caps[buttons] = b;
        SourceCaps h;
        h.keys = {BTN_BACK};
        caps[home] = h;
        router->begin(0);
        router->attachPad(caps);
        router->padReady("event9", 0);
        host.calls.clear();
        host.padBatches.clear();
    }
    void key(int source, uint16_t code, int value, int64_t ms) {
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
    void fn(int value, int64_t ms) { key(home, BTN_BACK, value, ms); }
    void set(const std::string& k, const std::string& v, int64_t ms) {
        host.store[k] = v;
        router->applySettings(ms * kMs);
    }
};

// A profile with a held key (rewind: R) and a sequence (save_state: Page Up, Page Down, Page Up),
// run under a stage with Nano's menu over the game; the hotkeys are the function button with L2
// (rewind) and R1 (save state), the defaults.
void runWithProfile(Arc* a) {
    HotkeyProfile p;
    std::string err;
    EXPECT_TRUE(parseHotkeyProfile(R"({"id": "x", "actions": {
        "rewind": {"driver": "key_hold", "key": "R"},
        "save_state": {"driver": "key_sequence", "keys": ["PAGE_UP", "PAGE_DOWN", "PAGE_UP"], "gap_ms": 150}}})",
                                   &p, &err))
        << err;
    a->host.profiles.add(p);
    a->host.haveProfiles = true;
    a->host.store[pp::kGameDefinitionKey] = "x";
    a->set(pp::kStagePidKey, "100", 5);
    a->host.calls.clear();
}

}  // namespace

TEST(RouterLease, PaddStartsWithInterceptOffAndTheKeyIsOnlyAMirror) {
    // A "1" an earlier padd or Nano left: padd starts with intercept off (the daemon writes "0").
    Arc a({{pp::kInterceptKey, "1"}});
    EXPECT_FALSE(a.router->intercept());
    // Writing the key turns nothing on.
    a.set(pp::kInterceptKey, "1", 10);
    EXPECT_FALSE(a.router->intercept());
    EXPECT_FALSE(a.host.called("intercept on"));
}

TEST(RouterLease, ASummonGivesTheLeaseBeforeItsRecord) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    a.router->tapConnected(7, 0);
    EXPECT_FALSE(a.router->intercept());  // connecting is not asking
    a.fn(1, 100);
    a.fn(0, 200);  // a tap: summon 1
    EXPECT_TRUE(a.router->intercept());
    EXPECT_TRUE(a.router->leased(7));
    EXPECT_EQ(a.host.store[pp::kInterceptKey], "1");
    // Intercept on (the host first, then the mirror key) before the summon record.
    ASSERT_GE(a.host.at("intercept on"), 0);
    EXPECT_LT(a.host.at("intercept on"), a.host.at("set sys.thimsy.padd.intercept=1"));
    EXPECT_LT(a.host.at("set sys.thimsy.padd.intercept=1"), a.host.at("summon 1 player 1"));
    // The overlay closes: it gives its lease back, intercept goes off.
    EXPECT_TRUE(a.router->tapRequest(7, std::string(pp::kTapLeaseOff) + "\n", 300 * kMs));
    EXPECT_FALSE(a.router->intercept());
    EXPECT_EQ(a.host.store[pp::kInterceptKey], "0");
}

// Two clients at a summon each hold a lease of their own (CU-PADD-ROUTER-8): one giving its lease back
// leaves the other's menu its pad, and the other dying gives the pad to the game.
TEST(RouterLease, ASummonLeasesEveryClientAndTheLastOneOutFreesThePad) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    a.router->tapConnected(7, 0);
    a.router->tapConnected(8, 0);
    a.fn(1, 100);
    a.fn(0, 200);
    EXPECT_EQ(a.router->leases(), 2u);
    ASSERT_TRUE(a.router->tapRequest(8, pp::kTapLeaseOff, 300 * kMs));
    EXPECT_TRUE(a.router->intercept());
    a.router->tapGone(7, 400 * kMs);
    EXPECT_FALSE(a.router->intercept());
    EXPECT_EQ(a.host.store[pp::kInterceptKey], "0");
}

TEST(RouterLease, WithNoTapClientASummonLeavesThePadToTheGame) {
    // No overlay connected (it crashed): nothing could give the pad back, so intercept stays off.
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    a.fn(1, 100);
    a.fn(0, 200);
    EXPECT_TRUE(a.host.called("summon 1 player 1"));
    EXPECT_FALSE(a.router->intercept());
    EXPECT_FALSE(a.host.called("intercept on"));
}

// The function button pressed under the menu and still held when it closes makes no chord over the game: R1
// reaches the game and saves nothing.
TEST(RouterLease, AFunctionHoldFromUnderTheMenuLeavesTheGameItsButtons) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 10 * kMs));
    a.fn(1, 100);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOff, 200 * kMs));
    a.host.calls.clear();
    a.key(a.buttons, BTN_TR, 1, 300);
    a.key(a.buttons, BTN_TR, 0, 350);
    a.fn(0, 400);
    EXPECT_TRUE(a.host.called("pad BTN_TR 1"));
    EXPECT_TRUE(a.host.called("pad BTN_TR 0"));
    for (const std::string& c : a.host.calls) {
        EXPECT_NE(c.compare(0, 6, "stage "), 0) << c;    // no hotkey's verb
        EXPECT_NE(c.compare(0, 7, "summon "), 0) << c;   // nor a menu
    }
}

// The overlay (7) got the pad with the summon and is stuck, so the player presses the function button again,
// and thimsy-rescue (8) opens the CPU Quick Menu under that press. Its release must not close that menu; the
// next tap does.
TEST(RouterLease, AFunctionPressFromBeforeTheCpuMenuDoesNotCloseIt) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    a.router->tapConnected(7, 0);
    a.fn(1, 100);
    a.fn(0, 200);
    ASSERT_TRUE(a.router->leased(7));
    a.fn(1, 900);
    a.router->tapConnected(8, 1000 * kMs);
    ASSERT_TRUE(a.router->tapRequest(8, pp::kTapLeaseOn, 1000 * kMs));
    a.host.calls.clear();
    a.fn(0, 1100);
    EXPECT_FALSE(a.host.called("summon 1 player 1"));
    EXPECT_TRUE(a.router->intercept());
    a.fn(1, 1500);
    a.fn(0, 1600);
    EXPECT_TRUE(a.host.called("summon 1 player 1"));
}

// The same press held on is still the ARC's way Home, 2 s after it went down.
TEST(RouterLease, AFunctionHoldFromBeforeTheCpuMenuStillGoesHome) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    a.router->tapConnected(7, 0);
    a.fn(1, 100);
    a.fn(0, 200);
    a.fn(1, 900);
    ASSERT_TRUE(a.router->tapRequest(8, pp::kTapLeaseOn, 1000 * kMs));
    a.router->tick(2899 * kMs);
    EXPECT_FALSE(a.host.called("set sys.gammaos.nano.go_home=1"));
    a.router->tick(2900 * kMs);
    EXPECT_TRUE(a.host.called("set sys.gammaos.nano.go_home=1"));
}

// The overlay asks for the pad itself once it is up, with the lease the summon gave it: a press made before
// that request still closes its menu.
TEST(RouterLease, TheSummonedMenuAskingForItsLeaseLeavesTheButtonAsItWas) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    a.router->tapConnected(7, 0);
    a.fn(1, 100);
    a.fn(0, 200);
    a.fn(1, 300);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 350 * kMs));
    a.host.calls.clear();
    a.fn(0, 400);
    EXPECT_TRUE(a.host.called("summon 1 player 1"));
}

TEST(RouterLease, TheLastHoldersCloseTurnsInterceptOff) {
    Arc a;
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOn, 10 * kMs));
    EXPECT_TRUE(a.router->tapRequest(2, pp::kTapLeaseOn, 20 * kMs));
    EXPECT_EQ(a.router->leases(), 2u);
    a.router->tapGone(1, 30 * kMs);
    EXPECT_TRUE(a.router->intercept());
    a.host.calls.clear();
    a.router->tapGone(2, 40 * kMs);
    EXPECT_FALSE(a.router->intercept());
    EXPECT_EQ(a.host.calls, (std::vector<std::string>{"intercept off", "set sys.thimsy.padd.intercept=0"}));
    // A client that never held one closing changes nothing.
    a.router->tapConnected(3, 50 * kMs);
    a.host.calls.clear();
    a.router->tapGone(3, 60 * kMs);
    EXPECT_EQ(a.host.calls, std::vector<std::string>{});
}

TEST(RouterLease, HeldButtonsAreLetGoInOneBatch) {
    // Q4's pass rule: a button held as the menu opens is released within one frame.
    Arc a;
    a.key(a.buttons, BTN_SOUTH, 1, 10);  // the ARC's B, the bottom button
    a.key(a.buttons, BTN_TR, 1, 20);
    a.host.padBatches.clear();
    ASSERT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOn, 30 * kMs));
    ASSERT_EQ(a.host.padBatches.size(), 1u);
    const std::vector<std::string> batch = padd_test::fmt(a.host.padBatches[0]);
    EXPECT_NE(std::find(batch.begin(), batch.end(), "pad BTN_SOUTH 0"), batch.end());
    EXPECT_NE(std::find(batch.begin(), batch.end(), "pad BTN_TR 0"), batch.end());
    EXPECT_EQ(std::count(batch.begin(), batch.end(), "pad SYN_REPORT 0"), 1);
    EXPECT_EQ(batch.back(), "pad SYN_REPORT 0");
}

TEST(RouterLease, TheEmergencyDropsEveryLeaseAndResetsTheOverlay) {
    Arc a({{pp::kStagePidKey, "100"}});
    a.router->tapRequest(1, pp::kTapLeaseOn, 0);
    a.router->tapRequest(2, pp::kTapLeaseOn, 0);
    a.fn(1, 1000);
    a.router->tick(4000 * kMs);  // 3 s: Home, answered by an overlay that hangs after it
    a.host.store[pp::kHomeAckKey] = a.host.store[pp::kGoHomeKey];
    a.router->tick(5500 * kMs);
    EXPECT_EQ(a.router->leases(), 2u);
    a.host.calls.clear();
    a.router->tick(11000 * kMs);  // the function button held 10 s with the menu shown
    EXPECT_EQ(a.router->leases(), 0u);
    EXPECT_FALSE(a.router->intercept());
    EXPECT_EQ(a.host.store[pp::kInterceptKey], "0");
    EXPECT_TRUE(a.host.called("stage overlay-reset"));
    EXPECT_LT(a.host.at("set sys.thimsy.padd.intercept=0"), a.host.at("stage overlay-reset"));
    EXPECT_FALSE(a.host.called("stage close"));  // never a quit of its own
}

// The summon keys stay set until someone clears them: left at 1, the overlay the stage starts again
// raised the menu at once and took the pad back from the game.
TEST(RouterLease, TheEmergencyLeavesNoSummonForTheNextOverlay) {
    Arc a({{pp::kStagePidKey, "100"}, {pp::kOverlayPathKey, "a"}});
    a.router->tapConnected(1, 0);
    a.fn(1, 1000);
    a.fn(0, 1100);  // a tap: the menu opens, and hangs
    ASSERT_EQ(a.host.store[pp::kShowOverlayKey], "1");
    ASSERT_TRUE(a.router->intercept());
    a.fn(1, 2000);
    a.router->tick(4000 * kMs);  // the ARC's hold Home at 2 s, answered by an overlay that hangs after it
    a.host.store[pp::kHomeAckKey] = a.host.store[pp::kGoHomeKey];
    a.router->tick(5500 * kMs);
    ASSERT_TRUE(a.router->intercept());
    ASSERT_EQ(a.host.store[pp::kShowOverlayKey], "1");
    a.host.calls.clear();
    a.router->tick(12000 * kMs);
    EXPECT_FALSE(a.router->intercept());
    EXPECT_EQ(a.host.store[pp::kShowOverlayKey], "0");
    EXPECT_EQ(a.host.store[pp::kSummonKey], "0");
    ASSERT_TRUE(a.host.called("set sys.gammaos.nano.show_overlay=0"));
    EXPECT_LT(a.host.at("set sys.gammaos.nano.show_overlay=0"), a.host.at("stage overlay-reset"));
}

TEST(RouterLease, TheOverlaysKeyRequestsTapThimsyKeys) {
    Arc a;
    // Intercept on or off: Thimsy Keys is padd's own output, never grabbed (overlay.md 5.5).
    a.router->tapRequest(1, pp::kTapLeaseOn, 0);
    a.host.calls.clear();
    EXPECT_TRUE(a.router->tapRequest(1, std::string(pp::kTapKeyRequest) + std::to_string(KEY_ESC), 100 * kMs));
    EXPECT_TRUE(a.host.called("keys KEY_ESC 1"));
    EXPECT_EQ(a.router->nextDeadlineNs(), 200 * kMs);
    a.router->tick(200 * kMs);
    EXPECT_TRUE(a.host.called("keys KEY_ESC 0"));
    // Refused: a code Thimsy Keys lacks, a bad number, anything else.
    EXPECT_FALSE(a.router->tapRequest(1, "key 304", 300 * kMs));
    EXPECT_FALSE(a.router->tapRequest(1, "key 1x", 300 * kMs));
    EXPECT_FALSE(a.router->tapRequest(1, "key ", 300 * kMs));
    EXPECT_FALSE(a.router->tapRequest(1, "frobnicate", 300 * kMs));
    EXPECT_TRUE(a.router->intercept());  // nothing of that touched the lease
}

// The Quick Menu's "<Emulator> Menu" row (parity item 21, overlay.md 5.5): Nano gives its lease back
// and asks for the game's menu action on the same connection; padd runs the profile's menu action
// kThawNs later, once the game has been resumed. Only "menu" is accepted.
TEST(RouterLease, TheOverlaysActionRequestRunsTheMenuActionAfterTheThaw) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    HotkeyProfile p;
    std::string err;
    ASSERT_TRUE(parseHotkeyProfile(R"({"id": "seedlessds", "actions": {
        "menu": {"driver": "key", "key": "ESCAPE"}}, "menu_row": true})",
                                   &p, &err))
        << err;
    a.host.profiles.add(p);
    a.host.haveProfiles = true;
    a.host.store[pp::kGameDefinitionKey] = "seedlessds";
    a.set(pp::kStagePidKey, "100", 5);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 100 * kMs));
    a.host.calls.clear();
    // Refused, whatever the lease: another action, no name, an unknown word.
    EXPECT_FALSE(a.router->tapRequest(7, std::string(pp::kTapActionRequest) + "quit", 200 * kMs));
    EXPECT_FALSE(a.router->tapRequest(7, std::string(pp::kTapActionRequest) + "save_state", 200 * kMs));
    EXPECT_FALSE(a.router->tapRequest(7, pp::kTapActionRequest, 200 * kMs));
    EXPECT_FALSE(a.router->tapRequest(7, "action menu please", 200 * kMs));
    EXPECT_TRUE(a.router->intercept());
    EXPECT_FALSE(a.host.called("stage close"));
    // The row: the lease back, then the request, in one batch.
    EXPECT_TRUE(a.router->tapRequest(7, std::string(pp::kTapLeaseOff) + "\n", 1000 * kMs));
    EXPECT_TRUE(a.router->tapRequest(7, std::string(pp::kTapActionRequest) + "menu\n", 1000 * kMs));
    EXPECT_FALSE(a.router->intercept());
    EXPECT_FALSE(a.host.called("keys KEY_ESC 1"));  // not before the game has thawed
    a.router->tick(1499 * kMs);
    EXPECT_FALSE(a.host.called("keys KEY_ESC 1"));
    a.router->tick(1500 * kMs);
    EXPECT_TRUE(a.host.called("keys KEY_ESC 1"));
    a.router->tick(1600 * kMs);
    EXPECT_TRUE(a.host.called("keys KEY_ESC 0"));
}

TEST(RouterLease, AnActionAskedUnderAnotherLeaseWaitsForTheMenuToClose) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    HotkeyProfile p;
    std::string err;
    ASSERT_TRUE(parseHotkeyProfile(R"({"id": "seedlessds", "actions": {
        "menu": {"driver": "key", "key": "ESCAPE"}}})",
                                   &p, &err))
        << err;
    a.host.profiles.add(p);
    a.host.haveProfiles = true;
    a.host.store[pp::kGameDefinitionKey] = "seedlessds";
    a.set(pp::kStagePidKey, "100", 5);
    ASSERT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOn, 100 * kMs));
    ASSERT_TRUE(a.router->tapRequest(2, pp::kTapLeaseOn, 100 * kMs));
    a.host.calls.clear();
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOff, 1000 * kMs));
    EXPECT_TRUE(a.router->tapRequest(1, std::string(pp::kTapActionRequest) + "menu", 1000 * kMs));
    EXPECT_TRUE(a.router->intercept());  // client 2 still holds one
    a.router->tick(3000 * kMs);
    EXPECT_FALSE(a.host.called("keys KEY_ESC 1"));
    a.router->tapGone(2, 4000 * kMs);  // the last lease goes
    EXPECT_FALSE(a.router->intercept());
    a.router->tick(4499 * kMs);
    EXPECT_FALSE(a.host.called("keys KEY_ESC 1"));
    a.router->tick(4500 * kMs);
    EXPECT_TRUE(a.host.called("keys KEY_ESC 1"));
}

TEST(RouterLease, HoldToQuitClosesThroughTheStage) {
    Arc a({{pp::kStagePidKey, "100"}});
    a.fn(1, 1000);
    a.router->tick(4000 * kMs);
    EXPECT_TRUE(a.host.called("stage close"));  // the fallback profile's exit
    EXPECT_EQ(a.host.store.count(pp::kPaddRequestKey), 0u);
}

TEST(RouterLease, AStageThatDoesNotAnswerFallsBackToTheSession) {
    Arc a({{pp::kStagePidKey, "100"}});
    a.host.stageUp = false;
    a.fn(1, 1000);
    a.router->tick(4000 * kMs);
    EXPECT_TRUE(a.host.called("stage close"));
    EXPECT_EQ(a.host.store[pp::kPaddRequestKey], "1:quit-game");
}

TEST(RouterLease, WithoutAStageTheSessionQuits) {
    Arc a({{pp::kGamePidKey, "4242"}});
    a.fn(1, 1000);
    a.router->tick(4000 * kMs);
    EXPECT_EQ(a.host.store[pp::kPaddRequestKey], "1:quit-game");
    EXPECT_FALSE(a.host.called("stage close"));
}

// The session is still in its wake steps: what padd and Nano ask meanwhile waits in the store.
TEST(RouterLease, WhatWaitsForTheSessionIsKept) {
    Arc a({{pp::kGamePidKey, "4242"},
           {"persist.gammaos.gamepad.act_count", "2"},
           {"persist.gammaos.gamepad.act0_code", "310"},   // L1
           {"persist.gammaos.gamepad.act0_s", "sh=uptime"},
           {"persist.gammaos.gamepad.act1_code", "311"},   // R1
           {"persist.gammaos.gamepad.act1_s", "sh=date"},
           {"sys.thimsy.session.request", "14:wake\n15:perf:stock"}});
    a.key(a.buttons, BTN_TL, 1, 100);
    a.key(a.buttons, BTN_TL, 0, 150);
    a.key(a.buttons, BTN_TR, 1, 300);
    a.key(a.buttons, BTN_TR, 0, 350);
    EXPECT_EQ(a.host.store[pp::kPaddRequestKey], "1:pad-shell\n2:pad-shell");
    EXPECT_EQ(a.host.store[pp::padShellKey(1)], "uptime");
    EXPECT_EQ(a.host.store[pp::padShellKey(2)], "date");
    a.fn(1, 1000);
    a.router->tick(4000 * kMs);
    EXPECT_EQ(a.host.store[pp::kPaddRequestKey], "1:pad-shell\n2:pad-shell\n3:quit-game");
    EXPECT_EQ(a.host.store["sys.thimsy.session.request"], "14:wake\n15:perf:stock");
}

TEST(RouterLease, TheProfilesAreReadOncePerLaunch) {
    Arc a;
    EXPECT_EQ(a.host.profileLoads, 0);  // no game: nothing read
    a.host.store[pp::kSafeModeKey] = "1";
    a.set(pp::kStagePidKey, "100", 10);
    EXPECT_EQ(a.host.profileLoads, 1);
    EXPECT_TRUE(a.host.lastSafeMode);
    a.set(pp::kGameDefinitionKey, "retroarch", 20);  // another setting: not read again
    a.set(pp::kSwapKey, "1", 30);
    EXPECT_EQ(a.host.profileLoads, 1);
    a.set(pp::kStagePidKey, "200", 40);  // another launch
    EXPECT_EQ(a.host.profileLoads, 2);
    EXPECT_EQ(a.router->hotkeys().launch(), "stage 200");
    EXPECT_EQ(a.router->hotkeys().definition(), "retroarch");
}

TEST(RouterLease, TheMenuWithNoNanoMenuRunsTheProfilesAction) {
    // overlay.md 4.5: no Nano menu over the game; the tap runs the profile's menu action. The built-in
    // fallback has none, so nothing is sent and no request is left in the store (CU-PADD-ROUTER).
    Arc a({{pp::kStagePidKey, "100"}, {pp::kOverlayPathKey, "none"}});
    a.fn(1, 100);
    a.fn(0, 200);
    EXPECT_FALSE(a.host.called("summon 1 player 1"));
    EXPECT_EQ(a.host.store.count(pp::kActionKey), 0u);
    EXPECT_FALSE(a.router->intercept());
}

TEST(RouterLease, ALeaseRequestLetsAHeldKeyGo) {
    // HOTKEYS.md "Held keys never get stuck": the Quick Menu opening lets a key_hold go, whatever
    // raised it; here the overlay's own lease request (the Power-hold raise), no summon.
    Arc a({{pp::kOverlayPathKey, "a"}});
    runWithProfile(&a);
    a.fn(1, 1000);
    a.key(a.buttons, BTN_TL2, 1, 1010);  // function + L2: rewind, R held
    a.key(a.buttons, BTN_TL2, 0, 1020);
    a.fn(0, 1030);
    ASSERT_TRUE(a.host.called("keys KEY_R 1"));
    ASSERT_TRUE(a.router->hotkeys().holding("rewind"));
    a.host.calls.clear();
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOn, 1100 * kMs));
    EXPECT_TRUE(a.router->intercept());
    EXPECT_TRUE(a.host.called("keys KEY_R 0"));
    EXPECT_FALSE(a.router->hotkeys().holding("rewind"));
}

TEST(RouterLease, ASummonWithNoTapClientLetsASequenceGoOn) {
    // No overlay connected: intercept stays off and the game keeps its keys, so a running sequence is
    // not held back (nothing would let it go on again).
    Arc a({{pp::kOverlayPathKey, "a"}});
    runWithProfile(&a);
    a.fn(1, 1000);
    a.key(a.buttons, BTN_TR, 1, 1000);
    a.key(a.buttons, BTN_TR, 0, 1010);  // function + R1 let go: save_state, Page Up tapped
    a.fn(0, 1030);
    ASSERT_TRUE(a.host.called("keys KEY_PAGEUP 1"));
    a.router->tick(1110 * kMs);
    a.fn(1, 1120);
    a.fn(0, 1130);  // a tap: summon 1, with no client
    ASSERT_TRUE(a.host.called("summon 1 player 1"));
    EXPECT_FALSE(a.router->intercept());
    EXPECT_FALSE(a.router->hotkeys().sequenceWaiting());
    EXPECT_EQ(a.router->nextDeadlineNs(), 1160 * kMs);
    a.host.calls.clear();
    a.router->tick(1160 * kMs);
    EXPECT_TRUE(a.host.called("keys KEY_PAGEDOWN 1"));
}

// ---- hotkeys run on release, and L1 + R1 + Start + Select is the game's (NanoHotkeyCombo.h) ----

// What the game's device was sent for one key, in order: "BTN_TL 1", "BTN_TL 0".
std::vector<std::string> gameGot(const Arc& a, const std::set<std::string>& keys) {
    std::vector<std::string> l;
    for (const std::string& c : a.host.calls) {
        for (const std::string& k : keys) {
            if (c == "pad " + k + " 1" || c == "pad " + k + " 0") l.push_back(c.substr(4));
        }
    }
    return l;
}

TEST(RouterHotkeyRelease, TheComboRunsAsTheButtonIsLetGoAndTheGameNeverSeesIt) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    a.key(a.buttons, BTN_Z, 1, 1000);
    a.key(a.buttons, BTN_C, 1, 1050);
    a.key(a.buttons, BTN_TR, 1, 1100);
    EXPECT_FALSE(a.host.called("keys KEY_PAGEUP 1"));
    a.key(a.buttons, BTN_Z, 0, 1200);
    a.key(a.buttons, BTN_C, 0, 1210);
    EXPECT_FALSE(a.host.called("keys KEY_PAGEUP 1"));
    a.key(a.buttons, BTN_TR, 0, 1300);
    EXPECT_TRUE(a.host.called("keys KEY_PAGEUP 1"));
    EXPECT_EQ(gameGot(a, {"BTN_TL", "BTN_TR", "BTN_THUMBL", "BTN_THUMBR"}), std::vector<std::string>{});
}

TEST(RouterHotkeyRelease, TheFourButtonsRunNothingAndTheGameGetsThemAll) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_START+BUTTON_SELECT"}});
    runWithProfile(&a);
    a.key(a.buttons, BTN_START, 1, 1000);
    a.key(a.buttons, BTN_SELECT, 1, 1050);
    a.key(a.buttons, BTN_TR, 1, 1100);
    EXPECT_EQ(gameGot(a, {"BTN_TL", "BTN_TR", "BTN_START", "BTN_SELECT"}), std::vector<std::string>{});
    a.key(a.buttons, BTN_TL, 1, 1900);
    EXPECT_EQ(gameGot(a, {"BTN_TR"}), std::vector<std::string>{"BTN_TR 1"});
    EXPECT_EQ(gameGot(a, {"BTN_TL"}), std::vector<std::string>{"BTN_TL 1"});
    EXPECT_EQ(gameGot(a, {"BTN_START"}), std::vector<std::string>{"BTN_START 1"});
    EXPECT_EQ(gameGot(a, {"BTN_SELECT"}), std::vector<std::string>{"BTN_SELECT 1"});
    a.router->tick(6000 * kMs);  // no hold to quit, no Mouse Mode
    a.key(a.buttons, BTN_TR, 0, 6100);
    a.key(a.buttons, BTN_TL, 0, 6200);
    a.key(a.buttons, BTN_START, 0, 6300);
    a.key(a.buttons, BTN_SELECT, 0, 6400);
    EXPECT_EQ(gameGot(a, {"BTN_TR"}), (std::vector<std::string>{"BTN_TR 1", "BTN_TR 0"}));
    EXPECT_EQ(gameGot(a, {"BTN_TL"}), (std::vector<std::string>{"BTN_TL 1", "BTN_TL 0"}));
    EXPECT_EQ(gameGot(a, {"BTN_START"}), (std::vector<std::string>{"BTN_START 1", "BTN_START 0"}));
    EXPECT_EQ(gameGot(a, {"BTN_SELECT"}), (std::vector<std::string>{"BTN_SELECT 1", "BTN_SELECT 0"}));
    EXPECT_FALSE(a.host.called("keys KEY_PAGEUP 1"));
    EXPECT_FALSE(a.host.called("stage quit"));
    EXPECT_NE(a.host.store[pp::kMouseActiveKey], "1");
}

// With L3 + R3 as the combo, or none, the four are the game's from the first press on.
TEST(RouterHotkeyRelease, WithTheStickClicksAsTheComboOrNoneTheFourButtonsAreTheGames) {
    for (const char* combo : {"BUTTON_THUMBL+BUTTON_THUMBR", ""}) {
        SCOPED_TRACE(combo);
        Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, combo}});
        runWithProfile(&a);
        a.key(a.buttons, BTN_START, 1, 1000);
        a.key(a.buttons, BTN_SELECT, 1, 1050);
        a.key(a.buttons, BTN_TR, 1, 1100);
        a.key(a.buttons, BTN_TL, 1, 1900);
        EXPECT_EQ(gameGot(a, {"BTN_START", "BTN_SELECT", "BTN_TR", "BTN_TL"}),
                  (std::vector<std::string>{"BTN_START 1", "BTN_SELECT 1", "BTN_TR 1", "BTN_TL 1"}));
        a.router->tick(6000 * kMs);
        a.key(a.buttons, BTN_TR, 0, 6100);
        EXPECT_FALSE(a.host.called("keys KEY_PAGEUP 1"));
        EXPECT_FALSE(a.host.called("stage quit"));
    }
}

// The same over an emulator whose profile has a menu: its key is sent once, as the first of L1 and R1 is let go.
// The game never sees L1 and R1, and has Start and Select let go as the last of the four is pressed.
TEST(RouterHotkeyRelease, TheFourButtonsOpenTheEmulatorsMenu) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_START+BUTTON_SELECT"}});
    HotkeyProfile p;
    std::string err;
    ASSERT_TRUE(parseHotkeyProfile(R"({"id": "x", "actions": {"menu": {"driver": "key", "key": "TAB"}}})", &p, &err)) << err;
    a.host.profiles.add(p);
    a.host.haveProfiles = true;
    a.host.store[pp::kGameDefinitionKey] = "x";
    a.set(pp::kStagePidKey, "100", 5);
    a.host.calls.clear();
    a.key(a.buttons, BTN_START, 1, 1000);
    a.key(a.buttons, BTN_SELECT, 1, 1050);
    a.key(a.buttons, BTN_TR, 1, 1100);
    a.key(a.buttons, BTN_TL, 1, 1200);
    const auto& calls = a.host.calls;
    EXPECT_FALSE(a.host.called("keys KEY_TAB 1"));
    a.key(a.buttons, BTN_TR, 0, 1300);
    EXPECT_TRUE(a.host.called("keys KEY_TAB 1"));
    a.key(a.buttons, BTN_TL, 0, 1400);
    a.router->tick(1500 * kMs);
    a.key(a.buttons, BTN_START, 0, 1600);
    a.key(a.buttons, BTN_SELECT, 0, 1700);
    EXPECT_EQ(std::count(calls.begin(), calls.end(), "keys KEY_TAB 1"), 1);
    EXPECT_EQ(gameGot(a, {"BTN_TL", "BTN_TR", "BTN_START", "BTN_SELECT"}), std::vector<std::string>{});
    // And the next press of Start is the game's again: a tap as it is let go.
    a.key(a.buttons, BTN_START, 1, 2000);
    a.key(a.buttons, BTN_START, 0, 2100);
    a.router->tick(2300 * kMs);
    EXPECT_EQ(gameGot(a, {"BTN_START"}), (std::vector<std::string>{"BTN_START 1", "BTN_START 0"}));
}

// Flycast opens its menu at Select's press by itself: its key goes out only when Select, pressed last, stayed
// from it. The profile says so ("own_button").
TEST(RouterHotkeyRelease, AMenuTheGameOpenedItselfIsNotClosedAgain) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    HotkeyProfile p;
    std::string err;
    ASSERT_TRUE(parseHotkeyProfile(
        R"({"id": "x", "actions": {"menu": {"driver": "key", "key": "TAB", "own_button": "BUTTON_SELECT"}}})", &p, &err))
        << err;
    a.host.profiles.add(p);
    a.host.haveProfiles = true;
    a.host.store[pp::kGameDefinitionKey] = "x";
    a.set(pp::kStagePidKey, "100", 5);
    a.host.calls.clear();
    int64_t t = 1000;
    for (int code : {BTN_START, BTN_SELECT, BTN_TR, BTN_TL}) a.key(a.buttons, code, 1, t += 50);
    for (int code : {BTN_TR, BTN_TL, BTN_START, BTN_SELECT}) a.key(a.buttons, code, 0, t += 50);
    a.router->tick((t += 500) * kMs);
    EXPECT_FALSE(a.host.called("keys KEY_TAB 1"));
    EXPECT_TRUE(a.host.called("pad BTN_SELECT 1"));
    a.host.calls.clear();
    for (int code : {BTN_TR, BTN_TL, BTN_START, BTN_SELECT}) a.key(a.buttons, code, 1, t += 50);
    for (int code : {BTN_TR, BTN_TL, BTN_START, BTN_SELECT}) a.key(a.buttons, code, 0, t += 50);
    a.router->tick((t += 500) * kMs);
    EXPECT_TRUE(a.host.called("keys KEY_TAB 1"));
    EXPECT_FALSE(a.host.called("pad BTN_SELECT 1"));
    for (const char* k : {"BTN_TL", "BTN_TR", "BTN_START"}) EXPECT_TRUE(a.host.called(std::string("pad ") + k + " 0")) << k;
}

// The menu raised with one shoulder button held: neither its hotkey nor the button, stuck, reaches anything.
TEST(RouterHotkeyRelease, AWaitDroppedByTheMenuLeavesNoButtonDown) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    a.key(a.buttons, BTN_Z, 1, 1000);
    a.key(a.buttons, BTN_C, 1, 1050);
    a.key(a.buttons, BTN_TR, 1, 1100);
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOn, 1200 * kMs));
    a.key(a.buttons, BTN_TR, 0, 1300);
    a.key(a.buttons, BTN_Z, 0, 1310);
    a.key(a.buttons, BTN_C, 0, 1320);
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOff, 1400 * kMs));
    EXPECT_FALSE(a.host.called("keys KEY_PAGEUP 1"));
    EXPECT_EQ(gameGot(a, {"BTN_TR", "BTN_THUMBL", "BTN_THUMBR"}), std::vector<std::string>{});
    a.key(a.buttons, BTN_TR, 1, 1500);
    a.key(a.buttons, BTN_TR, 0, 1600);
    EXPECT_EQ(gameGot(a, {"BTN_TR"}), (std::vector<std::string>{"BTN_TR 1", "BTN_TR 0"}));
}

// ---- Back held 3 s (nano/NanoBackHold.h; ThimsyBackHold on Android, DECISIONS.md CU-W40-C4-2) ----

namespace {

// The test device with a Back button (tests/traces/back-device.json), a game under a stage, Nano's
// menu over it and one tap client (the overlay).
struct BackDev {
    LeaseHost host;
    std::unique_ptr<Router> router;
    int keys = -1;

    BackDev() {
        host.store = {{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}};
        PadSpec spec;
        std::string err;
        EXPECT_TRUE(loadPadSpec(padd_test::linuxDir() + "/src/thimsy-padd/tests/traces/back-device.json", &spec, &err))
            << err;
        router.reset(new Router(spec, &host));
        keys = router->spec().sourceIndex("keys");
        std::vector<std::optional<SourceCaps>> caps(router->spec().sources.size());
        SourceCaps k;
        k.keys = {BTN_SOUTH, BTN_EAST, BTN_TR, BTN_SELECT, BTN_START, KEY_BACK};
        caps[keys] = k;
        SourceCaps h;
        h.keys = {BTN_BACK};
        caps[router->spec().sourceIndex("home")] = h;
        router->begin(0);
        router->attachPad(caps);
        router->padReady("event9", 0);
        router->tapConnected(7, 0);
        host.calls.clear();
    }
    void back(int value, int64_t ms) {
        SourceEvent e;
        e.source = keys;
        e.type = EV_KEY;
        e.code = KEY_BACK;
        e.value = value;
        router->padEvent(e, ms * kMs);
        SourceEvent syn;
        syn.source = keys;
        syn.type = EV_SYN;
        syn.code = SYN_REPORT;
        router->padEvent(syn, ms * kMs);
    }
};

}  // namespace

TEST(RouterBackHold, HeldThreeSecondsTheOverlayComesUpAndIsAskedToGoHome) {
    BackDev d;
    d.host.store[pp::kHomeAckKey] = "4";  // an answer an earlier request left: the new number is above it
    d.back(1, 1000);
    d.router->tick(1500 * kMs);  // the long press: the game's quit
    d.host.calls.clear();
    d.router->tick(4000 * kMs);
    EXPECT_TRUE(d.router->intercept());
    EXPECT_TRUE(d.router->leased(7));
    EXPECT_EQ(d.host.store[pp::kShowOverlayKey], "1");
    EXPECT_EQ(d.host.store[pp::kGoHomeKey], "5");
    // The request first: the overlay's raise reads it and leaves the game running, so it can save.
    EXPECT_LT(d.host.at("set sys.gammaos.nano.go_home=5"), d.host.at("set sys.gammaos.nano.show_overlay=1"));
    EXPECT_FALSE(d.host.called("stage close"));  // the long press already quit it
    EXPECT_EQ(d.router->nextDeadlineNs(), 5500 * kMs);  // the check that Nano answered
    // The overlay answers: nothing more.
    d.host.store[pp::kHomeAckKey] = "5";
    d.host.calls.clear();
    d.router->tick(5500 * kMs);
    EXPECT_EQ(d.host.calls, std::vector<std::string>{});
}

TEST(RouterBackHold, WithTheMenuShownItQuitsTheGameBehindIt) {
    BackDev d;
    ASSERT_TRUE(d.router->tapRequest(7, pp::kTapLeaseOn, 10 * kMs));  // the menu is up
    d.host.calls.clear();
    d.back(1, 1000);
    d.router->tick(4000 * kMs);
    EXPECT_EQ(d.host.store[pp::kGoHomeKey], "1");
    EXPECT_TRUE(d.host.called("stage close"));  // ESC and STOP: the profile's quit
    EXPECT_LT(d.host.at("set sys.gammaos.nano.go_home=1"), d.host.at("stage close"));
}

TEST(RouterBackHold, UnansweredItAsksAgainThenRecovers) {
    BackDev d;
    d.back(1, 0);
    d.router->tick(3000 * kMs);
    EXPECT_EQ(d.host.store[pp::kGoHomeKey], "1");
    d.host.calls.clear();
    d.router->tick(4500 * kMs);  // no answer: asked again, with a new number
    EXPECT_EQ(d.host.store[pp::kGoHomeKey], "2");
    EXPECT_TRUE(d.router->intercept());
    EXPECT_FALSE(d.host.called("stage overlay-reset"));
    EXPECT_EQ(d.router->nextDeadlineNs(), 6000 * kMs);
    d.host.calls.clear();
    d.router->tick(6000 * kMs);  // still none: the pad back to the game, the overlay reset
    EXPECT_FALSE(d.router->intercept());
    EXPECT_EQ(d.router->leases(), 0u);
    EXPECT_TRUE(d.host.called("stage overlay-reset"));
    EXPECT_NE(d.router->nextDeadlineNs(), 6000 * kMs);  // nothing more to check
}

// The game (and the overlay with it) ended before the answer: Nano's home comes up by itself.
TEST(RouterBackHold, NothingIsAskedAgainOnceTheGameHasEnded) {
    BackDev d;
    d.back(1, 0);
    d.router->tick(3000 * kMs);
    d.back(0, 3100);
    d.host.store[pp::kStagePidKey] = "";
    d.host.store[pp::kShowOverlayKey] = "0";   // the stage's, as it exits
    d.router->applySettings(3800 * kMs);
    d.host.calls.clear();
    d.router->tick(4500 * kMs);
    EXPECT_EQ(d.host.store[pp::kGoHomeKey], "1");
    EXPECT_EQ(d.host.store[pp::kShowOverlayKey], "0");
    EXPECT_FALSE(d.host.called("set sys.gammaos.nano.show_overlay=1"));
    EXPECT_FALSE(d.host.called("stage overlay-reset"));
    EXPECT_FALSE(d.router->intercept());  // no lease is left behind either
    EXPECT_EQ(d.router->leases(), 0u);
}

// The ARC-D's F, held 2 s: the same way home, with the game's own quit in it.
TEST(RouterHoldHome, TheLoneFunctionButtonHeldGoesHome) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}, {pp::kHotkeysEnableKey, "0"}});
    a.router->tapConnected(7, 0);
    a.host.calls.clear();
    a.fn(1, 1000);
    a.router->tick(2999 * kMs);
    EXPECT_FALSE(a.host.called("stage close"));
    a.router->tick(3000 * kMs);
    EXPECT_TRUE(a.router->intercept());
    EXPECT_EQ(a.host.store[pp::kGoHomeKey], "1");
    EXPECT_EQ(a.host.store[pp::kShowOverlayKey], "1");
    EXPECT_LT(a.host.at("set sys.gammaos.nano.go_home=1"), a.host.at("set sys.gammaos.nano.show_overlay=1"));
    EXPECT_LT(a.host.at("set sys.gammaos.nano.show_overlay=1"), a.host.at("stage close"));
    EXPECT_FALSE(a.host.called("summon 1 player 1"));
    a.fn(0, 3100);
    EXPECT_FALSE(a.host.called("summon 1 player 1"));
}

// The game and its overlay ended with the intercept left on: the home is in front, so nothing is raised
// and the pad is given back.
TEST(RouterHoldHome, WithNoGameRunningNoMenuIsRaisedAndThePadIsGivenBack) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    a.router->tapConnected(7, 0);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 10 * kMs));
    a.host.store[pp::kStagePidKey] = "";
    a.host.store[pp::kShowOverlayKey] = "0";
    a.router->applySettings(500 * kMs);
    ASSERT_TRUE(a.router->intercept());
    a.fn(1, 1000);
    a.router->tick(4000 * kMs);
    EXPECT_EQ(a.host.store[pp::kGoHomeKey], "");
    EXPECT_EQ(a.host.store[pp::kShowOverlayKey], "0");
    EXPECT_FALSE(a.host.called("stage close"));
    EXPECT_FALSE(a.router->intercept());
}

TEST(RouterHoldHome, AKeptAppIsLeftRunning) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}, {"sys.thimsy.keep_running", "1"},
           {"sys.thimsy.game.package", "org.ppsspp.ppsspp"},
           {"persist.gammaos.nano.background_pkgs", "org.ppsspp.ppsspp"}});
    a.router->tapConnected(7, 0);
    a.fn(1, 1000);
    a.router->tick(4000 * kMs);
    EXPECT_EQ(a.host.store[pp::kGoHomeKey], "1");
    EXPECT_FALSE(a.host.called("stage close"));
}

TEST(RouterBackHold, WithNoNanoMenuOverTheGameQuittingItIsWhatBringsNanoBack) {
    // "" too: a port that has shown nothing yet (the stage clears the key for each game).
    for (const char* path : {"none", "none no hook within 60 s", ""}) {
        BackDev d;
        d.host.store[pp::kOverlayPathKey] = path;
        d.router->applySettings(10 * kMs);
        d.back(1, 2000);
        d.router->tick(5000 * kMs);  // the long press quit it at 2.5 s; the 3 s hold asks nothing more
        EXPECT_FALSE(d.host.called("set sys.gammaos.nano.go_home=1")) << path;
        EXPECT_EQ(std::count(d.host.calls.begin(), d.host.calls.end(), "stage close"), 1) << path;
        EXPECT_FALSE(d.router->intercept()) << path;
    }
}

// Keep Running in Background (parity item 19): Back held 3 s over a kept package goes home without the
// quit, as Android's nanoBackHoldKeeps, and only where the image keeps apps (sys.thimsy.keep_running,
// the session's: the marker and MemTotal above the cutoff, as the Quick Menu's Cap::KeepRunning).
TEST(RouterBackHold, AKeptAppGoesHomeWithoutItsQuit) {
    struct Case {
        const char* why;
        std::map<std::string, std::string> keys;
        bool quit;
    };
    const std::string list = "persist.gammaos.nano.background_pkgs";
    const std::vector<Case> cases = {
        {"listed", {{"sys.thimsy.keep_running", "1"}, {"sys.thimsy.game.package", "org.ppsspp.ppsspp"},
                    {list, "com.flycast.emulator,org.ppsspp.ppsspp"}}, false},
        {"in a continuation", {{"sys.thimsy.keep_running", "1"}, {"sys.thimsy.game.package", "org.ppsspp.ppsspp"},
                               {list, "com.flycast.emulator"}, {list + "_1", "org.ppsspp.ppsspp"}}, false},
        {"not listed", {{"sys.thimsy.keep_running", "1"}, {"sys.thimsy.game.package", "org.ppsspp.ppsspp"},
                        {list, "com.flycast.emulator"}}, true},
        {"a prefix only", {{"sys.thimsy.keep_running", "1"}, {"sys.thimsy.game.package", "org.ppsspp"},
                           {list, "org.ppsspp.ppsspp"}}, true},
        {"the image keeps none", {{"sys.thimsy.keep_running", "0"}, {"sys.thimsy.game.package", "org.ppsspp.ppsspp"},
                                  {list, "org.ppsspp.ppsspp"}}, true},
        {"RetroArch", {{"sys.thimsy.keep_running", "1"}, {"sys.thimsy.game.package", "com.retroarch.aarch64"},
                       {list, "com.retroarch.aarch64"}}, true},
        {"no package", {{"sys.thimsy.keep_running", "1"}, {list, "org.ppsspp.ppsspp"}}, true},
    };
    for (const Case& c : cases) {
        BackDev d;
        for (const auto& kv : c.keys) d.host.store[kv.first] = kv.second;
        ASSERT_TRUE(d.router->tapRequest(7, pp::kTapLeaseOn, 10 * kMs));  // the menu is up
        d.host.calls.clear();
        d.back(1, 1000);
        d.router->tick(4000 * kMs);
        EXPECT_EQ(d.host.store[pp::kGoHomeKey], "1") << c.why;   // Nano's menu always comes up
        EXPECT_EQ(d.host.called("stage close"), c.quit) << c.why;
    }
}

// Without a Nano menu over the game nothing could park a kept app: Back held quits it, as for any app,
// so the session's home comes back.
TEST(RouterBackHold, AKeptAppIsQuitWhereNoMenuCanParkIt) {
    BackDev d;
    d.host.store[pp::kOverlayPathKey] = "none";
    d.host.store["sys.thimsy.keep_running"] = "1";
    d.host.store["sys.thimsy.game.package"] = "org.ppsspp.ppsspp";
    d.host.store["persist.gammaos.nano.background_pkgs"] = "org.ppsspp.ppsspp";
    d.router->applySettings(10 * kMs);
    d.back(1, 2000);
    d.router->tick(5000 * kMs);
    EXPECT_FALSE(d.host.called("set sys.gammaos.nano.go_home=1"));
    EXPECT_TRUE(d.host.called("stage close"));
}

// ---- the two-finger tap over a game (W40-D3d; nano/NanoTwoFingerTap.h, core/TouchTap.h) ----

TEST(RouterTwoFingerTap, OffByDefault) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    EXPECT_FALSE(a.router->twoFingerTapOn());
    EXPECT_FALSE(a.router->twoFingerTap(100 * kMs));
    EXPECT_FALSE(a.host.called("summon 1 player 1"));
}

TEST(RouterTwoFingerTap, OnOverAGameItOpensTheQuickMenuAsTheFunctionButtonDoes) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}, {pp::kTwoFingerTapKey, "true"}});
    EXPECT_TRUE(a.router->twoFingerTapOn());
    a.router->tapConnected(7, 0);
    EXPECT_TRUE(a.router->twoFingerTap(100 * kMs));
    // The function button's summon: the lease first, then Android's keys and the tap's record.
    EXPECT_TRUE(a.router->intercept());
    EXPECT_TRUE(a.router->leased(7));
    EXPECT_EQ(a.host.store[pp::kSummonKey], "1");
    EXPECT_EQ(a.host.store[pp::kShowOverlayKey], "1");
    EXPECT_LT(a.host.at("intercept on"), a.host.at("summon 1 player 1"));
    // The menu is shown: a second tap does nothing (Android's show_overlay test).
    a.host.calls.clear();
    EXPECT_FALSE(a.router->twoFingerTap(200 * kMs));
    EXPECT_EQ(a.host.calls, std::vector<std::string>{});
}

// A summon from elsewhere under a clean hold (the two-finger tap while the function button is
// held) ends the published hold in the same pass: fn_hold reads "0" before the tap returns, so
// thimsy-rescue never times a hold a summon already answered (CU-W40-D13-4).
TEST(RouterTwoFingerTap, ASummonUnderACleanHoldEndsItAtOnce) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}, {pp::kTwoFingerTapKey, "true"}});
    a.router->tapConnected(7, 0);
    a.fn(1, 1000);
    EXPECT_EQ(a.host.store[pp::kFnHoldKey], "1000");
    EXPECT_TRUE(a.router->twoFingerTap(1500 * kMs));
    EXPECT_EQ(a.host.store[pp::kFnHoldKey], "0");
    a.fn(0, 1600);
    EXPECT_EQ(a.host.store[pp::kFnHoldKey], "0");
}

TEST(RouterTwoFingerTap, NotWithoutAGameNorWithNoNanoMenuOverIt) {
    // Nano's own screen: its menus read the touches themselves (NanoMenu::multiTouchFrame).
    Arc home({{pp::kOverlayPathKey, "a"}, {pp::kTwoFingerTapKey, "1"}});
    EXPECT_FALSE(home.router->twoFingerTap(100 * kMs));
    // A game with no Nano menu over it: nothing to open (the function button asks the game's own).
    Arc bare({{pp::kOverlayPathKey, "none"}, {pp::kStagePidKey, "100"}, {pp::kTwoFingerTapKey, "1"}});
    EXPECT_FALSE(bare.router->twoFingerTap(100 * kMs));
    EXPECT_FALSE(bare.host.called("summon 1 player 1"));
    // show_overlay already "1" (the menu up, no lease yet): Android's nanoOverApp says no.
    Arc shown({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}, {pp::kTwoFingerTapKey, "1"},
               {pp::kShowOverlayKey, "1"}});
    EXPECT_FALSE(shown.router->twoFingerTap(100 * kMs));
}

TEST(RouterTwoFingerTap, TheSwitchIsReadWhenItChanges) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    a.set(pp::kTwoFingerTapKey, "yes", 10);
    EXPECT_TRUE(a.router->twoFingerTapOn());
    a.set(pp::kTwoFingerTapKey, "false", 20);
    EXPECT_FALSE(a.router->twoFingerTapOn());
    // Its key wakes padd (padd_settings.d/chords.inc), but it is no Settings row (nano-144 has none).
    EXPECT_TRUE(pp::isWatched(pp::kTwoFingerTapKey));
    EXPECT_FALSE(pp::isPaddSetting(pp::kTwoFingerTapKey));
}

// A button action's tap of a gamepad button (Custom Button Actions, core/ButtonActions.h): the
// press now, the release HotkeyRouter::kTapNs later. A press and its release in one batch is one a
// game that reads the pad's state once a frame never sees.
const std::map<std::string, std::string> kR1TapsA = {{"persist.gammaos.gamepad.act_count", "1"},
                                                      {"persist.gammaos.gamepad.act0_code", "311"},
                                                      {"persist.gammaos.gamepad.act0_s", "key=304"}};
const std::vector<std::string> kADown = {"pad BTN_SOUTH 1", "pad SYN_REPORT 0"};
const std::vector<std::string> kAUp = {"pad BTN_SOUTH 0", "pad SYN_REPORT 0"};

std::vector<std::string> padCalls(const LeaseHost& host) {
    std::vector<std::string> out;
    for (const auto& b : host.padBatches) {
        for (const OutEvent& e : b) out.push_back(padd_test::fmt(e));
    }
    return out;
}

// ---- Keep Running in Background (parity item 19): a parked launch coming back ----

// L1's events on the game's pad (no face button: no swap, no source tag).
std::vector<std::string> l1Calls(const LeaseHost& host) {
    std::vector<std::string> out;
    for (const std::string& c : padCalls(host)) {
        if (c.rfind("pad BTN_TL ", 0) == 0) out.push_back(c);
    }
    return out;
}
const std::vector<std::string> kL1Down = {"pad BTN_TL 1"};
const std::vector<std::string> kL1Up = {"pad BTN_TL 0"};

// The session clears the stage's pid at a park and sets it again at the resume: the game then gets
// every held key let go (its evdev backlog from the home ends released), and the press held across the
// resume stays out of the game until it is released.
TEST(RouterKeepRunning, AResumedLaunchGetsEveryHeldKeyLetGo) {
    Arc a({{"sys.thimsy.keep_running", "1"}, {pp::kStagePidKey, "100"}});
    a.set(pp::kStagePidKey, "100", 10);
    a.key(a.buttons, BTN_TL, 1, 100);
    EXPECT_EQ(l1Calls(a.host), kL1Down);
    a.set(pp::kStagePidKey, "", 200);   // parked: the home runs, L1 still held
    a.host.padBatches.clear();
    a.set(pp::kStagePidKey, "100", 300);   // resumed
    EXPECT_EQ(l1Calls(a.host), kL1Up);
    a.host.padBatches.clear();
    a.key(a.buttons, BTN_TL, 0, 400);   // its release: nothing more
    EXPECT_TRUE(l1Calls(a.host).empty());
    a.key(a.buttons, BTN_TL, 1, 500);   // a new press reaches the game
    EXPECT_EQ(l1Calls(a.host), kL1Down);
}

TEST(RouterKeepRunning, ANewLaunchOrAnImageThatKeepsNoneLetsNothingGo) {
    for (const char* keeps : {"1", "0"}) {
        Arc a({{"sys.thimsy.keep_running", keeps}, {pp::kStagePidKey, "100"}});
        a.set(pp::kStagePidKey, "100", 10);
        a.key(a.buttons, BTN_TL, 1, 100);
        a.set(pp::kStagePidKey, "", 200);
        a.host.padBatches.clear();
        // Kept: another launch lets nothing go; keeping none: not even the same one coming back.
        a.set(pp::kStagePidKey, std::string(keeps) == "1" ? "200" : "100", 300);
        EXPECT_TRUE(l1Calls(a.host).empty()) << keeps;
    }
}

TEST(RouterButtonActions, APadTapIsHeldForATapsLength) {
    Arc a(kR1TapsA);
    a.key(a.buttons, BTN_TR, 1, 100);  // no long action: it fires at the press
    EXPECT_EQ(padCalls(a.host), kADown);
    EXPECT_EQ(a.router->nextDeadlineNs(), 100 * kMs + HotkeyRouter::kTapNs);
    a.key(a.buttons, BTN_TR, 0, 120);
    a.router->tick(199 * kMs);
    EXPECT_EQ(padCalls(a.host), kADown);  // still down
    a.host.padBatches.clear();
    a.router->tick(200 * kMs);
    EXPECT_EQ(padCalls(a.host), kAUp);
    EXPECT_EQ(a.router->nextDeadlineNs(), -1);
}

// The rule's button is the one the pad sends its code for (ButtonActions::seenCode): the settings'
// ABXY Swap and Button Remap reach the lookup (Router::applySettings).
TEST(RouterButtonActions, ARuleIsLookedUpByTheCodeThePadSends) {
    // A rule stored under 305 that taps L1 (310).
    std::map<std::string, std::string> store = {{"persist.gammaos.gamepad.act_count", "1"},
                                                {"persist.gammaos.gamepad.act0_code", "305"},
                                                {"persist.gammaos.gamepad.act0_s", "key=310"}};
    const std::vector<std::string> l1Down = {"pad BTN_TL 1", "pad SYN_REPORT 0"};
    const uint16_t bottom = BTN_SOUTH, right = BTN_EAST;  // the ARC's B and A, at their positions
    {
        Arc a(store);  // Swap off: the right button is sent as 305
        a.key(a.buttons, right, 1, 100);
        EXPECT_EQ(padCalls(a.host), l1Down);
    }
    store[pp::kSwapKey] = "1";
    {
        Arc a(store);  // Swap on: the bottom button is sent as 305
        a.router->applySettings(50 * kMs);
        a.host.padBatches.clear();
        a.key(a.buttons, bottom, 1, 100);
        EXPECT_EQ(padCalls(a.host), l1Down);
        a.key(a.buttons, bottom, 0, 110);
        a.router->tick(200 * kMs);
        a.host.padBatches.clear();
        a.key(a.buttons, right, 1, 300);  // sent as 304: no rule, the game's
        const std::vector<std::string> got = padCalls(a.host);
        EXPECT_EQ(std::count(got.begin(), got.end(), "pad BTN_SOUTH 1"), 1);
        EXPECT_EQ(std::count(got.begin(), got.end(), "pad BTN_TL 1"), 0);
    }
    store.erase(pp::kSwapKey);
    store[android::padxform::kRemapButtonsKey] = "311:305";  // R1 sent as the right button's code
    {
        Arc a(store);
        a.router->applySettings(50 * kMs);
        a.host.padBatches.clear();
        a.key(a.buttons, BTN_TR, 1, 100);
        EXPECT_EQ(padCalls(a.host), l1Down);
    }
}

TEST(RouterButtonActions, TappedAgainWhileDownItIsLetGoFirst) {
    Arc a(kR1TapsA);
    a.key(a.buttons, BTN_TR, 1, 100);
    a.key(a.buttons, BTN_TR, 0, 110);
    a.host.padBatches.clear();
    a.key(a.buttons, BTN_TR, 1, 150);  // 50 ms into the first tap
    std::vector<std::string> want = kAUp;
    want.insert(want.end(), kADown.begin(), kADown.end());
    EXPECT_EQ(padCalls(a.host), want);
    a.host.padBatches.clear();
    a.router->tick(200 * kMs);  // the first tap's time: nothing, the second one holds it
    EXPECT_EQ(padCalls(a.host), std::vector<std::string>{});
    a.router->tick(250 * kMs);
    EXPECT_EQ(padCalls(a.host), kAUp);
}

// The device has one state per key. A tap's release must not let go, for the game, a button the
// player holds themselves: the merger has it down and would never press it again.
TEST(RouterButtonActions, ATapsReleaseLeavesAButtonThePlayerHolds) {
    // R1 taps BTN_SOUTH (kR1TapsA), the ARC's bottom button.
    const uint16_t bottom = BTN_SOUTH;
    const std::vector<std::string> none;
    {
        Arc a(kR1TapsA);  // held before the tap
        a.key(a.buttons, bottom, 1, 50);
        a.key(a.buttons, BTN_TR, 1, 100);
        a.key(a.buttons, BTN_TR, 0, 110);
        a.host.padBatches.clear();
        a.router->tick(200 * kMs);  // the tap's time: the player still holds A
        EXPECT_EQ(padCalls(a.host), none);
        EXPECT_EQ(a.router->nextDeadlineNs(), -1);  // the tap is over all the same
        a.key(a.buttons, bottom, 0, 300);  // A goes up when the player lets go
        EXPECT_EQ(padCalls(a.host), (std::vector<std::string>{"pad MSC_SERIAL 1", "pad BTN_SOUTH 0", "pad SYN_REPORT 0"}));
    }
    {
        Arc a(kR1TapsA);  // pressed during the tap
        a.key(a.buttons, BTN_TR, 1, 100);
        a.key(a.buttons, bottom, 1, 150);
        a.host.padBatches.clear();
        a.router->tick(200 * kMs);
        EXPECT_EQ(padCalls(a.host), none);
    }
    {
        Arc a(kR1TapsA);  // held, and tapped twice: the second tap's "let go first" is no release either
        a.key(a.buttons, bottom, 1, 50);
        a.key(a.buttons, BTN_TR, 1, 100);
        a.key(a.buttons, BTN_TR, 0, 110);
        a.host.padBatches.clear();
        a.key(a.buttons, BTN_TR, 1, 150);
        EXPECT_EQ(padCalls(a.host), kADown);  // only the press, which the held button already shows
    }
    {
        Arc a(kR1TapsA);  // pressed and let go within the tap: the tap's own release still comes
        a.key(a.buttons, BTN_TR, 1, 100);
        a.key(a.buttons, bottom, 1, 120);
        a.key(a.buttons, bottom, 0, 140);
        a.host.padBatches.clear();
        a.router->tick(200 * kMs);
        EXPECT_EQ(padCalls(a.host), kAUp);
    }
}

TEST(RouterButtonActions, TheMenuTakingThePadLetsATappedButtonGo) {
    Arc a(kR1TapsA);
    a.router->tapConnected(7, 50 * kMs);
    a.key(a.buttons, BTN_TR, 1, 100);
    a.host.padBatches.clear();
    a.host.calls.clear();
    EXPECT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 130 * kMs));
    EXPECT_EQ(padCalls(a.host), kAUp);  // before the menu has the pad, not 70 ms into it
    EXPECT_LT(a.host.at("pad BTN_SOUTH 0"), a.host.at("intercept on"));
    a.host.padBatches.clear();
    a.router->tick(200 * kMs);
    EXPECT_EQ(padCalls(a.host), std::vector<std::string>{});
}

TEST(RouterLease, ASwitchReadsTheProfilesOncePerGame) {
    // Parity item 4: a switch starts a new game under the same stage. The session writes the stage's
    // pid before its game's, clears the game's between games, and writes the next one's at its spawn.
    Arc a;
    a.host.store[pp::kGameDefinitionKey] = "retroarch";
    a.set(pp::kStagePidKey, "100", 5);
    EXPECT_EQ(a.host.profileLoads, 1);
    a.set(pp::kGamePidKey, "200", 10);  // the launch's first game: read with the launch
    EXPECT_EQ(a.host.profileLoads, 1);
    a.set(pp::kSwapKey, "1", 12);  // another setting: not read again
    EXPECT_EQ(a.host.profileLoads, 1);
    a.set(pp::kGamePidKey, "", 15);  // between games: nothing read, still a launch
    EXPECT_EQ(a.host.profileLoads, 1);
    EXPECT_EQ(a.router->hotkeys().launch(), "stage 100");
    a.host.store[pp::kGameDefinitionKey] = "ppsspp";
    a.set(pp::kGamePidKey, "201", 20);  // the next game: read once
    EXPECT_EQ(a.host.profileLoads, 2);
    EXPECT_EQ(a.router->hotkeys().definition(), "ppsspp");
    a.set(pp::kSwapKey, "0", 25);
    EXPECT_EQ(a.host.profileLoads, 2);
    EXPECT_EQ(a.router->hotkeys().launch(), "stage 100");
    a.set(pp::kStagePidKey, "300", 30);  // another launch
    EXPECT_EQ(a.host.profileLoads, 3);
}

// The RG ARC-D, 2026-12-28: Joey64 hung, the player went home, and the quit's "then exit" (10 s) closed the
// game picked from the home 3.5 s after it started: a switch keeps the stage, and so the launch.
TEST(RouterLease, AQuitsFallbackNeverClosesTheNextGameOfASwitch) {
    for (const bool sameDefinition : {true, false}) {
        SCOPED_TRACE(sameDefinition);
        Arc a({{pp::kOverlayPathKey, "a"}});
        a.router->tapConnected(7, 0);
        HotkeyProfile p;
        std::string err;
        ASSERT_TRUE(parseHotkeyProfile(R"({"id": "joey64", "actions": {
            "quit": {"driver": "key", "key": "F8", "then": "exit", "timeout_ms": 10000}}})", &p, &err)) << err;
        a.host.profiles.add(p);
        a.host.haveProfiles = true;
        a.host.store[pp::kGameDefinitionKey] = "joey64";
        a.set(pp::kStagePidKey, "100", 5);
        a.set(pp::kGamePidKey, "200", 10);
        a.fn(1, 1000);
        a.router->tick(3000 * kMs);   // held 2 s: the way home, the quit in it
        a.fn(0, 3100);
        ASSERT_EQ(a.host.store[pp::kGoHomeKey], "1");
        ASSERT_FALSE(a.host.called("stage close"));
        a.set(pp::kGamePidKey, "", 7000);       // the switch: the old game has ended
        if (!sameDefinition) a.host.store[pp::kGameDefinitionKey] = "ppsspp";
        a.set(pp::kGamePidKey, "201", 7100);    // the one the player picked
        a.router->tick(20000 * kMs);
        EXPECT_FALSE(a.host.called("stage close"));
    }
}

// The other window of the same fault: the next game is picked while the hung one is still being closed for it
// (`close keep`, up to 6 s with its pid there). A `close` then would end the launch before that game starts.
TEST(RouterLease, AQuitsFallbackLeavesASwitchsCloseAlone) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    a.router->tapConnected(7, 0);
    HotkeyProfile p;
    std::string err;
    ASSERT_TRUE(parseHotkeyProfile(R"({"id": "joey64", "actions": {
        "quit": {"driver": "key", "key": "F8", "then": "exit", "timeout_ms": 10000}}})", &p, &err)) << err;
    a.host.profiles.add(p);
    a.host.haveProfiles = true;
    a.host.store[pp::kGameDefinitionKey] = "joey64";
    a.set(pp::kStagePidKey, "100", 5);
    a.set(pp::kGamePidKey, "200", 10);
    a.fn(1, 1000);
    a.router->tick(3000 * kMs);
    a.fn(0, 3100);
    a.host.store[pp::kGameClosingKey] = "1";   // the stage's, from its close to the game's end
    a.router->tick(13100 * kMs);
    EXPECT_FALSE(a.host.called("stage close"));
    a.host.store[pp::kGameClosingKey] = "";
    a.router->tick(14000 * kMs);
    EXPECT_FALSE(a.host.called("stage close"));   // dropped, not put off
}

TEST(RouterLease, AQuitsFallbackStillClosesTheGameItWasAskedFor) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    a.router->tapConnected(7, 0);
    HotkeyProfile p;
    std::string err;
    ASSERT_TRUE(parseHotkeyProfile(R"({"id": "joey64", "actions": {
        "quit": {"driver": "key", "key": "F8", "then": "exit", "timeout_ms": 10000}}})", &p, &err)) << err;
    a.host.profiles.add(p);
    a.host.haveProfiles = true;
    a.host.store[pp::kGameDefinitionKey] = "joey64";
    a.set(pp::kStagePidKey, "100", 5);
    a.fn(1, 1000);
    a.router->tick(3000 * kMs);
    a.fn(0, 3100);
    a.set(pp::kGamePidKey, "200", 3200);   // the launch's first pid ends nothing
    a.set(pp::kSwapKey, "1", 3300);
    a.router->tick(12900 * kMs);
    EXPECT_FALSE(a.host.called("stage close"));
    a.router->tick(13100 * kMs);
    EXPECT_TRUE(a.host.called("stage close"));
}

// ---- a switch to another game of the same emulator: the same stage, the same definition ----

namespace {

// The game under stage 100 quit by F held 2 s, its menu up and answering. The profile's quit is the
// emulator's own key, then the exit 10 s later (Joey64's): due at 13 s.
void quitWithItsKey(Arc* a) {
    HotkeyProfile p;
    std::string err;
    ASSERT_TRUE(parseHotkeyProfile(R"({"id": "x", "actions": {
        "quit": {"driver": "key", "key": "F8", "then": "exit", "timeout_ms": 10000}}})",
                                   &p, &err))
        << err;
    a->host.profiles.add(p);
    a->host.haveProfiles = true;
    a->host.store[pp::kGameDefinitionKey] = "x";
    a->set(pp::kStagePidKey, "100", 20);
    a->router->tapConnected(7, 30 * kMs);
    a->fn(1, 1000);
    a->router->tick(3000 * kMs);
    a->fn(0, 3100);
    a->host.store[pp::kHomeAckKey] = a->host.store[pp::kGoHomeKey];
    a->router->tick(4500 * kMs);
    ASSERT_TRUE(a->host.called("keys KEY_F8 1"));
    ASSERT_FALSE(a->host.called("stage close"));
}

}  // namespace

TEST(RouterSwitch, AGameThatIgnoresItsQuitKeyIsClosed) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    a.host.store[pp::kGamePidKey] = "200";
    quitWithItsKey(&a);
    a.router->tick(12999 * kMs);
    EXPECT_FALSE(a.host.called("stage close"));
    a.router->tick(13000 * kMs);
    EXPECT_TRUE(a.host.called("stage close"));
}

TEST(RouterSwitch, TheOldGamesQuitDoesNotCloseTheNextOne) {
    const struct {
        const char* how;
        const char* first;
        const char* then;
    } cases[] = {
        {"the next game runs", "", "201"},
        {"the gap between them was not seen", "201", "201"},
        {"still between the games", "", ""},
    };
    for (const auto& c : cases) {
        Arc a({{pp::kOverlayPathKey, "a"}});
        a.host.store[pp::kGamePidKey] = "200";
        quitWithItsKey(&a);
        a.set(pp::kGamePidKey, c.first, 8000);
        a.set(pp::kGamePidKey, c.then, 8500);
        a.router->tick(13000 * kMs);
        a.router->tick(20000 * kMs);
        EXPECT_FALSE(a.host.called("stage close")) << c.how;
    }
}

TEST(RouterSwitch, AnExitDueWhileTheOldGameStillSavesDoesNotEndTheSwitch) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    a.host.store[pp::kGamePidKey] = "200";
    quitWithItsKey(&a);
    EXPECT_STREQ(pp::kGameClosingKey, "sys.thimsy.game.closing");   // the stage's kKeyGameClosing
    a.host.store[pp::kGameClosingKey] = "1";   // its "close keep"
    a.router->tick(13000 * kMs);
    EXPECT_FALSE(a.host.called("stage close"));
}

TEST(RouterSwitch, AnExitDueBeforeTheLoopHearsTheOldGameIsGoneDoesNotEndTheSwitch) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    a.host.store[pp::kGamePidKey] = "200";
    quitWithItsKey(&a);
    a.host.store[pp::kGamePidKey] = "";   // no applySettings yet
    a.router->tick(13000 * kMs);
    EXPECT_FALSE(a.host.called("stage close"));
}

TEST(RouterSwitch, AQuitHeldWhileTheOldGameClosesEndsTheSwitchAtOnce) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    a.host.store[pp::kGamePidKey] = "200";
    quitWithItsKey(&a);
    a.host.store[pp::kGameClosingKey] = "1";
    a.fn(1, 6000);
    a.router->tick(8000 * kMs);
    EXPECT_TRUE(a.host.called("stage close"));
    EXPECT_EQ(std::count(a.host.calls.begin(), a.host.calls.end(), "keys KEY_F8 1"), 1);   // the first quit's
}

TEST(RouterSwitch, AQuitHeldBetweenTheGamesEndsTheSwitchAtOnce) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    a.host.store[pp::kGamePidKey] = "200";
    quitWithItsKey(&a);
    a.set(pp::kGamePidKey, "", 5000);   // the old game is gone, the stage no longer says "closing"
    a.fn(1, 6000);
    a.router->tick(8000 * kMs);
    EXPECT_TRUE(a.host.called("stage close"));
    EXPECT_EQ(std::count(a.host.calls.begin(), a.host.calls.end(), "keys KEY_F8 1"), 1);   // the first quit's
}

TEST(RouterSwitch, AWaitingDiscSwapDoesNotReachTheNextGame) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    runWithProfile(&a);
    a.set(pp::kGamePidKey, "200", 10);
    a.fn(1, 1000);
    a.key(a.buttons, BTN_TR, 1, 1000);
    a.key(a.buttons, BTN_TR, 0, 1010);
    a.fn(0, 1030);
    ASSERT_TRUE(a.host.called("keys KEY_PAGEUP 1"));
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 1040 * kMs));   // the menu, before the other keys
    a.router->tick(1110 * kMs);
    ASSERT_TRUE(a.router->hotkeys().sequenceWaiting());
    a.set(pp::kGamePidKey, "", 5000);
    a.set(pp::kGamePidKey, "201", 6000);
    a.host.calls.clear();
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOff, 8000 * kMs));
    for (int64_t ms = 8000; ms <= 9500; ms += 50) a.router->tick(ms * kMs);
    for (const std::string& c : a.host.calls) EXPECT_NE(c.compare(0, 5, "keys "), 0) << c;
}

// The stage's pid is there before its game's, at a start and when a parked launch comes back: what was
// pressed in between is that game's.
TEST(RouterSwitch, ALaunchsFirstGamePidDropsNothing) {
    for (const bool resumed : {false, true}) {
        Arc a({{pp::kOverlayPathKey, "a"}, {pp::kKeepRunningKey, "1"}});
        if (resumed) {
            a.set(pp::kStagePidKey, "100", 5);
            a.set(pp::kGamePidKey, "200", 6);
            a.set(pp::kStagePidKey, "", 7);
            a.set(pp::kGamePidKey, "", 8);
        }
        quitWithItsKey(&a);
        a.set(pp::kGamePidKey, "200", 5000);
        a.router->tick(13000 * kMs);
        EXPECT_TRUE(a.host.called("stage close")) << resumed;
    }
}

// ---- a device that goes with its buttons held ----

// One of the built-in pad's devices failing (a driver reload) is the player letting go of nothing: no Quick
// Menu, no hold to quit, no button action. The game sees its buttons let go.
TEST(RouterSourceGone, AHeldFunctionButtonOpensNothing) {
    Arc a({{pp::kOverlayPathKey, "a"}, {pp::kStagePidKey, "100"}});
    a.router->tapConnected(7, 0);
    a.key(a.buttons, BTN_TL, 1, 50);
    a.router->dropSource(a.buttons, 60 * kMs);
    EXPECT_EQ(l1Calls(a.host), (std::vector<std::string>{"pad BTN_TL 1", "pad BTN_TL 0"}));
    a.fn(1, 100);
    a.router->dropSource(a.home, 200 * kMs);
    EXPECT_FALSE(a.host.called("summon 1 player 1"));
    EXPECT_FALSE(a.router->intercept());
    a.router->tick(4000 * kMs);
    EXPECT_FALSE(a.host.called("stage close"));
}

TEST(RouterSourceGone, AHeldActionButtonFiresNothing) {
    std::map<std::string, std::string> store = kR1TapsA;
    store["persist.gammaos.gamepad.act0_l"] = "key=305";  // a long action too: the short one waits for the release
    Arc a(store);
    a.key(a.buttons, BTN_TR, 1, 100);
    a.router->dropSource(a.buttons, 150 * kMs);
    a.router->tick(5000 * kMs);
    EXPECT_EQ(padCalls(a.host), std::vector<std::string>{});
}

namespace {

class HeldPadHost : public LeaseHost {
 public:
    bool padState(int, std::set<uint16_t>* keys, std::map<uint16_t, int32_t>*) override {
        *keys = {BTN_TL};
        return true;
    }
};

}  // namespace

// The daemon's order at boot: an external pad is found, and may be played, before Thimsy Gamepad stands.
TEST(RouterStart, APadThereBeforeThimsyGamepadJoinsItWithoutAPress) {
    HeldPadHost host;
    Router router(arcSpec(), &host);
    router.begin(0);
    NodeInfo n;
    n.name = "Pad";
    n.bus = BUS_USB;
    n.vendor = 0x1234;
    n.product = 1;
    SourceCaps c;
    c.keys = {BTN_SOUTH, BTN_EAST, BTN_TL, BTN_TR};
    const auto l1 = [&router](int value, int64_t ms) {
        SourceEvent e;
        e.type = EV_KEY;
        e.code = BTN_TL;
        e.value = value;
        router.externalEvent(0, e, ms * kMs);
        SourceEvent syn;
        syn.type = EV_SYN;
        syn.code = SYN_REPORT;
        router.externalEvent(0, syn, ms * kMs);
    };
    router.padArrived(0, n, c, 0);
    l1(1, 10);
    EXPECT_TRUE(host.padBatches.empty());
    router.attachPad(std::vector<std::optional<SourceCaps>>(router.spec().sources.size()));
    router.padReady("event9", 20 * kMs);
    EXPECT_EQ(router.playerOf(0), Players::kBuiltIn);
    l1(0, 30);
    EXPECT_TRUE(l1Calls(host).empty());  // held since before: neither its press nor its release
    l1(1, 40);
    EXPECT_EQ(l1Calls(host), kL1Down);
}

// ---- what a hotkey uses never reaches the game (CU-HOTKEY-HOLD) ----

// A direction the game's device was sent (the hat off its middle), ever.
bool gameGotADirection(const Arc& a) {
    for (const auto& batch : a.host.padBatches) {
        for (const OutEvent& e : batch) {
            if (e.dev == Dev::Pad && e.type == EV_ABS && (e.code == ABS_HAT0X || e.code == ABS_HAT0Y) && e.value) return true;
        }
    }
    return false;
}
const std::set<std::string> kSticks = {"BTN_THUMBL", "BTN_THUMBR"};
using Got = std::vector<std::string>;

// The owner, 2026-12-30: no combo until the user picks one. Every button reaches the game as it is pressed, held
// included, and the function button has its hotkeys as before.
TEST(RouterHotkeyHold, WithNoComboChosenTheGameHasEveryButtonAsItIsPressed) {
    Arc a({{pp::kOverlayPathKey, "a"}});
    runWithProfile(&a);
    const std::vector<std::pair<uint16_t, std::string>> buttons = {
        {BTN_Z, "BTN_THUMBL"}, {BTN_C, "BTN_THUMBR"}, {BTN_START, "BTN_START"}, {BTN_SELECT, "BTN_SELECT"}, {BTN_TR, "BTN_TR"}};
    int64_t t = 1000;
    for (const auto& [code, name] : buttons) {
        a.key(a.buttons, code, 1, t += 10);
        EXPECT_EQ(gameGot(a, {name}), Got{name + " 1"});
    }
    a.router->tick((t += 9000) * kMs);   // held together: no hold to quit
    for (const auto& [code, name] : buttons) {
        a.key(a.buttons, code, 0, t += 10);
        EXPECT_EQ(gameGot(a, {name}), (Got{name + " 1", name + " 0"}));
    }
    EXPECT_FALSE(a.host.called("stage quit"));
    EXPECT_FALSE(a.host.called("keys KEY_PAGEUP 1"));
    a.host.calls.clear();
    a.fn(1, t += 100);
    a.key(a.buttons, BTN_TR, 1, t += 100);
    a.key(a.buttons, BTN_TR, 0, t += 100);
    a.fn(0, t += 100);
    EXPECT_TRUE(a.host.called("keys KEY_PAGEUP 1"));
    EXPECT_EQ(gameGot(a, {"BTN_TR"}), Got{});
}

TEST(RouterHotkeyHold, AComboButtonAloneIsATapAsItIsLetGo) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    a.key(a.buttons, BTN_Z, 1, 1000);
    a.router->tick(6000 * kMs);  // however long it is held
    EXPECT_EQ(gameGot(a, kSticks), Got{});
    a.key(a.buttons, BTN_Z, 0, 6010);
    EXPECT_EQ(gameGot(a, kSticks), Got{"BTN_THUMBL 1"});
    a.router->tick(6060 * kMs);  // a game that reads its pad 30 times a second has seen it by its end
    EXPECT_EQ(gameGot(a, kSticks), Got{"BTN_THUMBL 1"});
    a.router->tick(6111 * kMs);
    EXPECT_EQ(gameGot(a, kSticks), (Got{"BTN_THUMBL 1", "BTN_THUMBL 0"}));
}

TEST(RouterHotkeyHold, TwoQuickPressesAreTwoTaps) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    a.key(a.buttons, BTN_Z, 1, 1000);
    a.key(a.buttons, BTN_Z, 0, 1020);
    a.key(a.buttons, BTN_Z, 1, 1050);
    a.key(a.buttons, BTN_Z, 0, 1070);
    for (int64_t t = 1075; t < 1400; t += 5) a.router->tick(t * kMs);
    EXPECT_EQ(gameGot(a, kSticks), (Got{"BTN_THUMBL 1", "BTN_THUMBL 0", "BTN_THUMBL 1", "BTN_THUMBL 0"}));
    EXPECT_LT(a.router->nextDeadlineNs(), 0);
}

// How often a game that looks at its pad every EVERY ms (its first look OFFSET ms in) sees L3 pressed anew,
// the router ticking at its own deadlines.
int pressesSeen(const std::vector<int64_t>& letGo, int64_t every, int64_t offset) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    size_t read = a.host.padBatches.size();
    bool down = false, was = false;
    int seen = 0;
    size_t next = 0;
    for (int64_t t = 1000; t < 2000; ++t) {
        if (next < letGo.size() && t == letGo[next] - 15) a.key(a.buttons, BTN_Z, 1, t);
        if (next < letGo.size() && t == letGo[next]) a.key(a.buttons, BTN_Z, 0, t), ++next;
        const int64_t at = a.router->nextDeadlineNs();
        if (at >= 0 && at <= t * kMs) a.router->tick(t * kMs);
        if ((t - 1000 - offset) % every) continue;
        for (; read < a.host.padBatches.size(); ++read) {
            for (const OutEvent& e : a.host.padBatches[read]) {
                if (e.dev == Dev::Pad && e.type == EV_KEY && e.code == BTN_THUMBL) down = e.value;
            }
        }
        seen += down && !was;
        was = down;
    }
    return seen;
}

TEST(RouterHotkeyHold, AGameReadingThirtyTimesASecondSeesEveryQuickPress) {
    for (int64_t offset = 0; offset < 34; ++offset) {
        SCOPED_TRACE(offset);
        EXPECT_EQ(pressesSeen({1100}, 34, offset), 1);
        EXPECT_EQ(pressesSeen({1100, 1130}, 34, offset), 2);
        EXPECT_EQ(pressesSeen({1100, 1205}, 34, offset), 2);   // right after the first tap ended
        EXPECT_EQ(pressesSeen({1100, 1160, 1220}, 34, offset), 3);
    }
}

TEST(RouterHotkeyHold, ALateTickStillLeavesTheButtonUpBetweenTwoPresses) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    a.key(a.buttons, BTN_Z, 1, 1000);
    a.key(a.buttons, BTN_Z, 0, 1010);
    a.key(a.buttons, BTN_Z, 1, 1020);
    a.key(a.buttons, BTN_Z, 0, 1030);
    a.router->tick(1300 * kMs);
    EXPECT_EQ(gameGot(a, kSticks), (Got{"BTN_THUMBL 1", "BTN_THUMBL 0"}));
    a.router->tick(1340 * kMs);
    a.router->tick(1379 * kMs);
    EXPECT_EQ(gameGot(a, kSticks), (Got{"BTN_THUMBL 1", "BTN_THUMBL 0", "BTN_THUMBL 1"}));
    a.router->tick(1380 * kMs);
    EXPECT_EQ(gameGot(a, kSticks).size(), 4u);
}

TEST(RouterHotkeyHold, APressStillWaitingIsForgottenAsTheMenuOpens) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    a.key(a.buttons, BTN_Z, 1, 1000);
    a.key(a.buttons, BTN_Z, 0, 1010);
    a.key(a.buttons, BTN_Z, 1, 1020);
    a.key(a.buttons, BTN_Z, 0, 1030);
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOn, 1035 * kMs));
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOff, 1040 * kMs));
    for (int64_t t = 1045; t < 1400; t += 5) a.router->tick(t * kMs);
    EXPECT_EQ(gameGot(a, kSticks), (Got{"BTN_THUMBL 1", "BTN_THUMBL 0"}));
}

TEST(RouterHotkeyHold, AMenuOpeningUnderATapLeavesNothingPressed) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    a.key(a.buttons, BTN_Z, 1, 1000);
    a.key(a.buttons, BTN_Z, 0, 1020);
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOn, 1050 * kMs));
    EXPECT_EQ(gameGot(a, kSticks), (Got{"BTN_THUMBL 1", "BTN_THUMBL 0"}));
    a.router->tick(1300 * kMs);
    // One held as the menu opens and let go in it: no tap in the game after it closes.
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOff, 1400 * kMs));
    a.key(a.buttons, BTN_C, 1, 1500);
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOn, 1600 * kMs));
    a.key(a.buttons, BTN_C, 0, 1700);
    EXPECT_TRUE(a.router->tapRequest(1, pp::kTapLeaseOff, 1800 * kMs));
    a.router->tick(2000 * kMs);
    EXPECT_EQ(gameGot(a, {"BTN_THUMBR"}), Got{});
}

TEST(RouterHotkeyHold, ADirectionInTheComboNeverReachesTheGame) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    a.host.padBatches.clear();
    a.key(a.buttons, BTN_Z, 1, 1000);
    a.key(a.buttons, BTN_C, 1, 1050);
    a.key(a.buttons, BTN_DPAD_DOWN, 1, 1100);
    a.key(a.buttons, BTN_C, 0, 1200);
    a.key(a.buttons, BTN_Z, 0, 1210);
    a.router->tick(1400 * kMs);
    a.key(a.buttons, BTN_DPAD_DOWN, 0, 1500);  // let go last: the game gets nothing of it either
    EXPECT_FALSE(gameGotADirection(a));
    EXPECT_EQ(gameGot(a, kSticks), Got{});
    // Down is D-pad Acts As's "D-pad" on this pad without sticks: still a D-pad (tests/dpad_axis_test.cpp has the rest).
    a.key(a.buttons, BTN_DPAD_DOWN, 1, 1600);
    EXPECT_TRUE(gameGotADirection(a));
}

// A controller of player 1's without stick clicks: Start + Select as well, for as long as it is there.
TEST(RouterHotkeyHold, AControllerWithoutStickClicksBringsStartAndSelect) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    const auto startSelectR1 = [&a](int64_t ms) {
        a.host.calls.clear();
        a.key(a.buttons, BTN_START, 1, ms);
        a.key(a.buttons, BTN_SELECT, 1, ms + 10);
        a.key(a.buttons, BTN_TR, 1, ms + 20);
        a.key(a.buttons, BTN_TR, 0, ms + 30);
        a.key(a.buttons, BTN_SELECT, 0, ms + 40);
        a.key(a.buttons, BTN_START, 0, ms + 50);
        // The action's own keys follow one another: all of them out before the next try.
        for (int64_t t = ms + 60; t < ms + 1500; t += 20) a.router->tick(t * kMs);
        return a.host.called("keys KEY_PAGEUP 1");
    };
    EXPECT_FALSE(startSelectR1(1000));
    NodeInfo n;
    n.name = "Pad";
    n.bus = BUS_USB;
    n.vendor = 0x1234;
    n.product = 1;
    SourceCaps c;
    c.keys = {BTN_SOUTH, BTN_EAST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START};
    AbsInfo hat;
    hat.min = -1;
    hat.max = 1;
    c.abs[ABS_HAT0X] = c.abs[ABS_HAT0Y] = hat;
    a.router->padArrived(0, n, c, 2000 * kMs);
    ASSERT_EQ(a.router->playerOf(0), Players::kBuiltIn);
    EXPECT_TRUE(startSelectR1(3000));
    EXPECT_EQ(gameGot(a, {"BTN_START", "BTN_SELECT", "BTN_TR"}), Got{});
    // The browser in front: the hotkey alone there too, no address bar (Ctrl+L) and no tab bar (F13).
    a.set(pp::kGameBrowserKey, "1", 4600);
    ASSERT_TRUE(a.router->browser().active());
    EXPECT_TRUE(startSelectR1(4700));
    for (const char* k : {"keys KEY_L 1", "keys KEY_F13 1", "keys KEY_T 1", "keys KEY_TAB 1"}) {
        EXPECT_FALSE(a.host.called(k)) << k;
    }
    a.router->padLeft(0, 6500 * kMs);
    EXPECT_FALSE(startSelectR1(7000));
    EXPECT_TRUE(a.host.called("keys KEY_L 1"));   // the browser's own again
}

TEST(RouterHotkeyHold, AGameThatEndsUnderTheComboLeavesNothingForTheNext) {
    Arc a({{pp::kOverlayPathKey, "a"}, {android::hkcombo::kProp, "BUTTON_THUMBL+BUTTON_THUMBR"}});
    runWithProfile(&a);
    a.key(a.buttons, BTN_Z, 1, 1000);
    a.key(a.buttons, BTN_C, 1, 1050);
    a.set(pp::kStagePidKey, "", 1100);
    a.set(pp::kStagePidKey, "101", 1200);
    a.host.calls.clear();
    a.key(a.buttons, BTN_C, 0, 1300);
    a.key(a.buttons, BTN_Z, 0, 1310);
    a.router->tick(1500 * kMs);
    EXPECT_EQ(gameGot(a, kSticks), Got{});
    a.key(a.buttons, BTN_Z, 1, 1600);
    a.key(a.buttons, BTN_Z, 0, 1650);
    a.router->tick(1800 * kMs);
    EXPECT_EQ(gameGot(a, kSticks), (Got{"BTN_THUMBL 1", "BTN_THUMBL 0"}));
}

// ---- the ARC's A, B, X and Y by their print (CU-ARCD-LABELS-1) ----

namespace {

// What a button gives the game now; printed A is BTN_EAST and X BTN_NORTH.
std::string gives(Arc* a, uint16_t code, int64_t ms) {
    a->host.padBatches.clear();
    a->key(a->buttons, code, 1, ms);
    std::string got;
    for (const auto& batch : a->host.padBatches) {
        for (const OutEvent& e : batch) {
            if (e.dev == Dev::Pad && e.type == EV_KEY && e.value == 1) got += eventCodeName(e.type, e.code);
        }
    }
    a->key(a->buttons, code, 0, ms + 1);
    return got;
}
std::string printedA(Arc* a, int64_t ms) { return gives(a, BTN_EAST, ms); }
std::string printedX(Arc* a, int64_t ms) { return gives(a, BTN_NORTH, ms); }
// As the session writes a launch's keys: the kind before the pids.
void launch(Arc* a, const std::string& definition, const std::string& kind, const std::string& pid, int64_t ms) {
    a->set(pp::kGameDefinitionKey, definition, ms);
    a->set(pp::kGameKindKey, kind, ms);
    a->set(pp::kStagePidKey, "100", ms);
    a->set(pp::kGamePidKey, pid, ms);
}

}  // namespace

TEST(RouterPrinted, TheProgramInFrontDecides) {
    Arc a;
    EXPECT_EQ(printedA(&a, 1), "BTN_EAST");  // Nano's home
    a.set(pp::kGameKindKey, "standalone", 3);
    EXPECT_EQ(printedA(&a, 4), "BTN_EAST");  // nothing runs yet
    launch(&a, "retroarch", "retroarch", "200", 10);
    EXPECT_EQ(printedA(&a, 11), "BTN_EAST");
    // A switch of game under the same stage.
    a.set(pp::kGamePidKey, "", 20);
    a.set(pp::kGameDefinitionKey, "ppsspp", 21);
    a.set(pp::kGameKindKey, "standalone", 21);
    a.set(pp::kGamePidKey, "201", 22);
    EXPECT_EQ(printedA(&a, 23), "BTN_SOUTH");
    launch(&a, "cog", "app", "202", 30);
    EXPECT_EQ(printedA(&a, 31), "BTN_SOUTH");
    launch(&a, "portmaster", "port", "203", 40);
    EXPECT_EQ(printedA(&a, 41), "BTN_SOUTH");
    // Its end, as the session clears its keys: the pids first.
    a.set(pp::kStagePidKey, "", 50);
    a.set(pp::kGamePidKey, "", 51);
    EXPECT_EQ(printedA(&a, 52), "BTN_EAST");
}

// Joey64 has 307 (BTN_NORTH) as X by itself: only A and B are exchanged for it.
TEST(RouterPrinted, Joey64sXAndYAreByPrintAsTheyCome) {
    Arc a;
    launch(&a, "ppsspp", "standalone", "200", 1);
    EXPECT_EQ(printedX(&a, 2), "BTN_WEST");
    launch(&a, "joey64", "standalone", "201", 10);
    EXPECT_EQ(printedA(&a, 11), "BTN_SOUTH");
    EXPECT_EQ(printedX(&a, 13), "BTN_NORTH");
    launch(&a, "flycast", "standalone", "202", 40);
    EXPECT_EQ(printedX(&a, 41), "BTN_WEST");
}

TEST(RouterPrinted, AButtonHeldAsAProgramEndsIsNoPressForTheHome) {
    Arc a;
    launch(&a, "ppsspp", "standalone", "200", 1);
    a.key(a.buttons, BTN_EAST, 1, 10);
    EXPECT_TRUE(a.host.called("pad BTN_SOUTH 1"));
    a.host.calls.clear();
    a.set(pp::kStagePidKey, "", 20);
    a.set(pp::kGamePidKey, "", 21);
    EXPECT_TRUE(a.host.called("pad BTN_SOUTH 0"));
    a.key(a.buttons, BTN_EAST, 0, 30);
    EXPECT_FALSE(a.host.called("pad BTN_EAST 1"));
}

TEST(RouterPrinted, AParkedProgramThatComesBackHasItsOwn) {
    Arc a({{pp::kKeepRunningKey, "1"}});
    launch(&a, "ppsspp", "standalone", "200", 1);
    a.set(pp::kStagePidKey, "", 10);
    a.set(pp::kGamePidKey, "", 10);
    a.set(pp::kGameKindKey, "", 10);
    EXPECT_EQ(printedA(&a, 11), "BTN_EAST");
    launch(&a, "ppsspp", "standalone", "200", 20);
    EXPECT_EQ(printedA(&a, 21), "BTN_SOUTH");
}

TEST(RouterPrinted, TheMenuOverAProgramReadsTheButtonsAsBefore) {
    Arc a;
    launch(&a, "ppsspp", "standalone", "200", 1);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOn, 5 * kMs));
    a.host.calls.clear();
    a.key(a.buttons, BTN_EAST, 1, 10);
    EXPECT_TRUE(a.host.called("tap BTN_EAST 1"));
    a.key(a.buttons, BTN_EAST, 0, 11);
    ASSERT_TRUE(a.router->tapRequest(7, pp::kTapLeaseOff, 20 * kMs));
    EXPECT_EQ(printedA(&a, 30), "BTN_SOUTH");
}
