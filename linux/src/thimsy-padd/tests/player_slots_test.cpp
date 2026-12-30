// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Player slots on Linux (player_slots_plan.md section 19 and its tests 20.7, T-L1 to T-L6; DECISIONS.md
// OA-85; docs/linux/controls.md 4), through the daemon's Router (core/Router.h) with a fake host
// (slots_host.h), whose devices fail a test on any button pressed or released twice and on a device taken
// away with something held.
#include <linux/input.h>

#include <algorithm>
#include <string>
#include <vector>

#include "NanoSlots.h"
#include "core/Mappings.h"
#include "core/PadSlots.h"
#include "gtest/gtest.h"
#include "slots_host.h"

using namespace padd;
using namespace padd_test;
namespace pp = thimsy::padd;
namespace ps = android::padslots;

namespace {

const std::map<std::string, std::string> kMergeOff = {{pp::kMergeKey, "0"}};

ps::SlotsFile parsed(const std::string& text) {
    ps::SlotsFile f;
    EXPECT_TRUE(ps::parseSlotsFile(text, f)) << text;
    return f;
}

// The slots file's line of a pad; memberId -1 when it has none.
ps::SlotPadLine lineOf(const SlotsHost& host, int handle) {
    for (const ps::SlotPadLine& l : parsed(host.slots).pads) {
        if (l.memberId == handle) return l;
    }
    return ps::SlotPadLine{};
}

}  // namespace

// ---- T-L1: a device per player, with one identity, whatever pads are behind it ----

TEST(PlayerSlots, EveryPlayersDeviceHasTheFixedIdentityAndPlayerOnesLayout) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = btPad("aa:bb:cc:dd:ee:01"), z = xpad("2");
    b.plug(&x);
    b.plug(&y);
    b.plug(&z);
    EXPECT_EQ(b.host.devices, (std::set<int>{2, 3, 4}));
    for (int n : {2, 3, 4}) {
        EXPECT_EQ(b.host.layouts[n].padKeys, b.router->merger()->layout().padKeys);
        EXPECT_EQ(b.host.layouts[n].padAbs.size(), b.router->merger()->layout().padAbs.size());
        EXPECT_TRUE(b.host.layouts[n].keysKeys.empty());
        EXPECT_EQ(b.host.get(pp::kPlayerKeyPrefix + std::to_string(n)),
                  "event" + std::to_string(20 + n) + " 5448:0001 Thimsy Player " + std::to_string(n));
    }
    EXPECT_EQ(b.host.get(std::string(pp::kPlayerKeyPrefix) + "1"), "event9 5448:0001 Thimsy Gamepad");
    EXPECT_EQ(b.host.get(std::string(pp::kPlayerKeyPrefix) + "5"), "");
    EXPECT_EQ(playerPhys(2), "thimsy-padd/p2");
    EXPECT_EQ(playerDeviceName(1), "Thimsy Gamepad");
    EXPECT_EQ(playerDeviceName(16), "Thimsy Player 16");
}

TEST(PlayerSlots, APadReachesItsPlayersDeviceByPosition) {
    Bench b(kMergeOff);
    Pad x = xpad("1");
    b.plug(&x);
    b.app("retro");
    b.press(&x, 307);  // xpad's X, its left button
    EXPECT_EQ(b.host.down[2], std::set<uint16_t>{BTN_WEST});
    b.release(&x, 307);
    b.event(&x, EV_ABS, ABS_X, -32768);
    EXPECT_EQ(b.host.axes[2][ABS_X], -32768);
    b.event(&x, EV_ABS, ABS_HAT0Y, -1);
    EXPECT_EQ(b.host.axes[2][ABS_HAT0Y], -1);
    EXPECT_TRUE(b.host.down[1].empty());
}

TEST(PlayerSlots, APlayerSharedByTwoPadsIsOnePad) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = xpad("2");
    b.plug(&x);
    b.plug(&y);
    b.app("retro");
    b.assign(&y, 2);  // by hand: the two share player 2
    EXPECT_EQ(b.router->playerOf(x.id), 2);
    EXPECT_EQ(b.router->playerOf(y.id), 2);
    b.host.clear();
    b.press(&x, BTN_SOUTH);
    b.press(&y, BTN_SOUTH);    // held by both: the host fails a second press
    b.release(&x, BTN_SOUTH);  // still held by the other
    EXPECT_TRUE(b.holds(2, BTN_SOUTH));
    b.release(&y, BTN_SOUTH);
    EXPECT_EQ(b.host.calls, (Strings{"p2 BTN_SOUTH 1", "p2 BTN_SOUTH 0"}));
    // One stick at rest never holds back the other's.
    b.event(&x, EV_ABS, ABS_X, 32767);
    b.event(&y, EV_ABS, ABS_X, 0);
    EXPECT_EQ(b.host.axes[2][ABS_X], 32767);
    // One of them unplugged mid-press: what only it held is let go, what both hold stays.
    b.press(&x, BTN_TL);
    b.press(&x, BTN_TR);
    b.press(&y, BTN_TR);
    b.unplug(&x);
    EXPECT_EQ(b.host.down[2], std::set<uint16_t>{BTN_TR});
    EXPECT_EQ(b.host.axes[2][ABS_X], 0);
    EXPECT_TRUE(b.host.devices.count(2));
}

// Sticks rest a little off the middle: the pad of the two that moved last has the player's stick.
TEST(PlayerSlots, APlayerSharedByTwoPadsHasTheStickMovedLast) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = xpad("2");
    y.abs[ABS_X] = 800;  // it lies there
    b.plug(&x);
    b.plug(&y);
    b.app("retro");
    b.assign(&y, 2);
    b.event(&x, EV_ABS, ABS_X, 20000);
    EXPECT_EQ(b.host.axes[2][ABS_X], 20000);
    b.event(&y, EV_ABS, ABS_X, 740);
    EXPECT_EQ(b.host.axes[2][ABS_X], 20000);
    b.event(&y, EV_ABS, ABS_X, -30000);
    EXPECT_EQ(b.host.axes[2][ABS_X], -30000);
    b.event(&x, EV_ABS, ABS_X, 19900);  // held, a hand's tremble
    EXPECT_EQ(b.host.axes[2][ABS_X], -30000);
    b.event(&y, EV_ABS, ABS_X, 800);  // let go: the other one is still pushed
    EXPECT_EQ(b.host.axes[2][ABS_X], 19900);
}

// ---- pads that come, go and move with a button held ----

TEST(PlayerSlots, APadThatMovesLetsGoWhereItWasAndIsNoPressWhereItGoes) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = xpad("2");
    b.plug(&x);
    b.plug(&y);
    b.app("retro");
    b.press(&x, BTN_SOUTH);
    b.host.clear();
    b.assign(&x, 7);
    EXPECT_FALSE(b.holds(2, BTN_SOUTH));
    EXPECT_FALSE(b.holds(7, BTN_SOUTH));
    // Its release is nothing on the new device; the next press is one.
    b.release(&x, BTN_SOUTH);
    EXPECT_EQ(b.host.at("p7 BTN_SOUTH 0"), -1);
    b.press(&x, BTN_SOUTH);
    EXPECT_TRUE(b.holds(7, BTN_SOUTH));
    // The other pad's player did not change, and the empty player 2 stays while the app runs.
    EXPECT_EQ(b.router->playerOf(y.id), 3);
    EXPECT_TRUE(b.host.devices.count(2));
    EXPECT_EQ(b.host.destroyed.count(2), 0u);
}

TEST(PlayerSlots, AFunctionButtonHeldAcrossAMoveIsNoTap) {
    Bench b({{pp::kMergeKey, "0"}, {pp::kOverlayPathKey, "a"}});
    Pad x = xpad("1");
    b.plug(&x);
    b.set(pp::kStagePidKey, "100");
    // Held as it becomes player 1's: neither the press nor the release reaches the hotkey layer.
    b.press(&x, BTN_MODE);
    b.assign(&x, 1);
    b.host.clear();
    b.wait(100);
    b.release(&x, BTN_MODE);
    EXPECT_FALSE(b.host.called("summon 1 player 1"));
    // Player 1's now: a tap is the Quick Menu.
    b.press(&x, BTN_MODE);
    b.wait(100);
    b.release(&x, BTN_MODE);
    EXPECT_TRUE(b.host.called("summon 1 player 1"));
    // Held as it leaves player 1: no tap either.
    b.host.clear();
    b.press(&x, BTN_MODE);
    b.assign(&x, 2);
    b.wait(100);
    b.release(&x, BTN_MODE);
    EXPECT_FALSE(b.host.called("summon 1 player 1"));
}

TEST(PlayerSlots, MergeTurnedOffWithAButtonHeld) {
    Bench b;
    Pad x = xpad("1");
    b.plug(&x);
    b.app("retro");
    b.press(&x, BTN_SOUTH);
    EXPECT_TRUE(b.holds(1, BTN_SOUTH));
    b.merge(false);
    EXPECT_FALSE(b.holds(1, BTN_SOUTH));
    EXPECT_FALSE(b.holds(2, BTN_SOUTH));
    b.merge(true);  // and back, still held
    EXPECT_FALSE(b.holds(1, BTN_SOUTH));
    b.release(&x, BTN_SOUTH);
    b.tap(&x, BTN_SOUTH);
    EXPECT_TRUE(b.host.down[1].empty());
}

TEST(PlayerSlots, ALostReportIsReadAgain) {
    Bench b(kMergeOff);
    Pad x = xpad("1");
    b.plug(&x);
    b.app("retro");
    b.press(&x, BTN_SOUTH);
    SourceEvent e;
    e.type = EV_SYN;
    e.code = SYN_DROPPED;
    b.router->externalEvent(x.id, e, b.ms * kNsPerMs);
    e.code = SYN_REPORT;
    b.router->externalEvent(x.id, e, b.ms * kNsPerMs);
    ASSERT_TRUE(b.router->externalNeedsSync(x.id));
    b.router->syncExternal(x.id, {BTN_EAST}, {}, b.ms * kNsPerMs);
    EXPECT_EQ(b.host.down[2], std::set<uint16_t>{BTN_EAST});
    EXPECT_FALSE(b.router->externalNeedsSync(x.id));
}

// ---- devices that stay while a game runs ----

TEST(PlayerSlots, ADroppedPadsDeviceStaysWhileTheAppRuns) {
    Bench b(kMergeOff);
    Pad x = btPad("aa:01"), y = btPad("aa:02");
    b.plug(&x);
    b.plug(&y);
    b.app("retro");
    b.press(&x, BTN_SOUTH);
    b.unplug(&x);  // its battery, or the handheld slept
    EXPECT_EQ(b.router->life(2), ps::SlotLife::Idle);
    EXPECT_EQ(b.slotsLine(2), "idle");
    EXPECT_TRUE(b.host.down[2].empty());
    EXPECT_EQ(b.host.get(std::string(pp::kPlayerKeyPrefix) + "2"), "event22 5448:0001 Thimsy Player 2");
    b.wait(60000);
    b.plug(&x);  // back: its remembered number, the same device
    EXPECT_EQ(b.router->playerOf(x.id), 2);
    b.press(&x, BTN_SOUTH);
    EXPECT_TRUE(b.holds(2, BTN_SOUTH));
    EXPECT_EQ(b.host.created[2], 1);
    EXPECT_EQ(b.host.destroyed.count(2), 0u);
    b.release(&x, BTN_SOUTH);
    // On the home an empty player's device goes at once.
    b.app("");
    b.wait(6000);
    b.unplug(&x);
    EXPECT_FALSE(b.host.devices.count(2));
    EXPECT_TRUE(b.host.devices.count(3));  // nobody else was touched
    EXPECT_EQ(b.host.created[3], 1);
}

TEST(PlayerSlots, ASwitchOfLaunchKeepsTheAppsSession) {
    Bench b(kMergeOff);
    Pad x = btPad("aa:01");
    b.plug(&x);
    b.app("retro");
    b.unplug(&x);
    b.app("");  // the session clears the launch's keys between two games of one app
    b.wait(2000);
    EXPECT_TRUE(b.host.devices.count(2));
    b.app("retro");
    b.wait(60000);
    EXPECT_TRUE(b.host.devices.count(2));
    EXPECT_EQ(b.host.created[2], 1);
    // Over: the device goes, once.
    b.app("");
    b.wait(4999);
    EXPECT_TRUE(b.host.devices.count(2));
    b.wait(1);
    EXPECT_FALSE(b.host.devices.count(2));
    EXPECT_EQ(b.host.destroyed[2], 1);
    EXPECT_EQ(b.router->nextDeadlineNs(), -1);
}

TEST(PlayerSlots, AParkedAppKeepsItsPlayersDevices) {
    Bench b(kMergeOff);
    Pad x = btPad("aa:01");
    b.plug(&x);
    b.app("retro");
    b.unplug(&x);
    b.app("");
    b.set(pp::kLaunchParkedKey, "1:other,2:retro");
    b.wait(60000);
    EXPECT_TRUE(b.host.devices.count(2));
    b.set(pp::kLaunchParkedKey, "1:other");  // closed from the App Drawer
    b.wait(6000);
    EXPECT_FALSE(b.host.devices.count(2));
}

// Behind the app that is played, a parked one still has its players' devices open.
TEST(PlayerSlots, AnotherLaunchLeavesAParkedAppItsDevices) {
    Bench b(kMergeOff);
    Pad x = btPad("aa:01");
    b.plug(&x);
    b.app("joey");
    EXPECT_EQ(b.host.devices, (std::set<int>{2, 3, 4}));
    b.app("");
    b.set(pp::kLaunchParkedKey, "1:joey");
    b.app("retro");
    EXPECT_EQ(b.router->session(), "retro");
    EXPECT_EQ(b.host.devices, (std::set<int>{2, 3, 4}));
    EXPECT_EQ(b.slotsLine(2), "live");
    EXPECT_EQ(b.slotsLine(4), "idle");
    b.unplug(&x);  // it sleeps during the other game
    b.wait(60000);
    b.app("");
    b.wait(6000);
    EXPECT_EQ(b.router->session(), "");
    EXPECT_EQ(b.host.devices, (std::set<int>{2, 3, 4}));
    // It comes back: off the list first, its keys a moment later.
    b.set(pp::kLaunchParkedKey, "");
    b.wait(1000);
    b.app("joey");
    EXPECT_EQ(b.slotsLine(2), "standby");
    b.plug(&x);
    b.press(&x, BTN_SOUTH);
    EXPECT_TRUE(b.holds(2, BTN_SOUTH));
    b.release(&x, BTN_SOUTH);
    EXPECT_EQ(b.host.created, (std::map<int, int>{{2, 1}, {3, 1}, {4, 1}}));
    EXPECT_TRUE(b.host.destroyed.empty());
    b.app("");
    b.wait(6000);
    EXPECT_EQ(b.host.devices, std::set<int>{2});  // the pad's
}

TEST(PlayerSlots, AParkedAppThatIsClosedLetsItsDevicesGo) {
    Bench b;
    b.app("joey");
    b.app("");
    b.set(pp::kLaunchParkedKey, "1:joey");
    b.app("retro");
    b.set(pp::kLaunchParkedKey, "");  // from the App Drawer, over the game
    EXPECT_TRUE(b.host.devices.empty());
    EXPECT_EQ(b.router->session(), "retro");
    // On the home it may be on its way back, so it has the same moment as a launch that ends.
    b.app("joey");
    b.app("");
    b.set(pp::kLaunchParkedKey, "2:joey");
    b.app("retro");
    b.app("");
    b.wait(6000);
    b.set(pp::kLaunchParkedKey, "");
    b.wait(4999);
    EXPECT_EQ(b.host.devices, (std::set<int>{2, 3, 4}));
    b.wait(1);
    EXPECT_TRUE(b.host.devices.empty());
    EXPECT_EQ(b.router->nextDeadlineNs(), -1);
}

// The session writes a launch's keys one by one (launch.rs's set_game_keys), and padd may wake between any two.
TEST(PlayerSlots, HalfWrittenLaunchKeysAreNoOtherApp) {
    Bench b;
    b.app("joey");
    b.app("");
    b.set(pp::kLaunchParkedKey, "1:joey");
    b.wait(60000);
    b.set(pp::kLaunchParkedKey, "");
    b.set(pp::kGameDefinitionKey, "yaba");  // its definition's id, which could be any row's name
    EXPECT_EQ(b.router->session(), "joey");
    b.set(pp::kGamePackageKey, "joey");
    b.set(pp::kStagePidKey, "77");
    b.set(pp::kGamePidKey, "78");
    EXPECT_EQ(b.router->session(), "joey");
    // Another game under the same stage: the definition first again.
    b.set(pp::kGameDefinitionKey, "solo");
    EXPECT_EQ(b.router->session(), "joey");
    // Cleared as it ends, all of it between two of padd's reads: no launch, not one without a name.
    b.host.beforeRead = [&b](const std::string& key) {
        if (key != pp::kGamePackageKey) return;
        for (const char* k : {pp::kStagePidKey, pp::kGamePidKey, pp::kGameDefinitionKey, pp::kGamePackageKey}) {
            b.host.store[k] = "";
        }
    };
    b.set(pp::kSwapKey, "1");
    b.host.beforeRead = nullptr;
    EXPECT_EQ(b.router->session(), "joey");
    EXPECT_TRUE(b.host.destroyed.empty());
    EXPECT_EQ(b.host.created, (std::map<int, int>{{2, 1}, {3, 1}, {4, 1}}));
    b.set(pp::kSwapKey, "0");
    b.wait(6000);
    EXPECT_EQ(b.router->session(), "");
    // A launch that has no package goes by its definition, once it runs.
    b.set(pp::kGameDefinitionKey, "yaba");
    EXPECT_EQ(b.router->session(), "");
    b.set(pp::kStagePidKey, "79");
    EXPECT_EQ(b.router->session(), "yaba");
    EXPECT_EQ(b.router->gate().appLimit, 2);
}

// Nano announces the next app while the game it leaves is still in front (the Quick Menu's switch).
TEST(PlayerSlots, AnAnnouncedAppsDevicesStayUntilItComes) {
    Bench b(kMergeOff);
    Pad x = btPad("aa:01"), y = btPad("aa:02");
    b.plug(&x);
    b.plug(&y);
    b.app("retro");
    b.unplug(&x);  // player 2 is idle
    b.set(pp::kSessionKey, "1;joey");
    EXPECT_EQ(b.router->session(), "joey");
    EXPECT_EQ(parsed(b.host.slots).sessionSeq, 1);
    EXPECT_EQ(b.host.devices, (std::set<int>{2, 3, 4}));
    b.set(pp::kSwapKey, "1");  // any key read again
    EXPECT_EQ(b.router->session(), "joey");
    EXPECT_FALSE(b.host.get(std::string(pp::kPlayerKeyPrefix) + "4").empty());
    // The switch is refused: the game still played keeps its idle player.
    b.set(pp::kSessionKey, "2;");
    EXPECT_EQ(b.router->session(), "retro");
    EXPECT_EQ(b.host.devices, (std::set<int>{2, 3}));
    EXPECT_EQ(b.router->life(2), ps::SlotLife::Idle);
    // And once it goes through.
    b.set(pp::kSessionKey, "3;joey");
    b.app("");
    b.app("joey");
    b.wait(6000);
    EXPECT_EQ(b.router->session(), "joey");
    EXPECT_EQ(b.host.devices, (std::set<int>{2, 3, 4}));
    EXPECT_EQ(b.host.created[2], 1);
    EXPECT_EQ(b.host.destroyed.count(2), 0u);
}

TEST(PlayerSlots, StandbyDevicesAreThereBeforeTheAppLooks) {
    Bench b;
    // The session writes the package before the stage starts, with no pid yet.
    b.set(pp::kGamePackageKey, "joey");
    EXPECT_EQ(b.host.devices, (std::set<int>{2, 3, 4}));
    EXPECT_EQ(b.slotsLine(4), "standby");
    b.set(pp::kGamePidKey, "4242");
    Pad x = xpad("1"), y = xpad("2");
    b.plug(&x);  // merged
    b.plug(&y);
    EXPECT_EQ(b.router->playerOf(y.id), 2);
    EXPECT_EQ(b.slotsLine(2), "live");
    b.unplug(&y);
    EXPECT_EQ(b.slotsLine(2), "standby");
    EXPECT_EQ(b.host.created, (std::map<int, int>{{2, 1}, {3, 1}, {4, 1}}));
    b.app("");
    b.wait(6000);
    EXPECT_TRUE(b.host.devices.empty());
}

// The rows gammapad and padd both read (mods/gammapad/players.txt): each is one the parser takes, and the
// emulators with Linux builds have the owner's numbers.
TEST(PlayerSlots, TheSharedPlayersTable) {
    std::string text;
    ASSERT_TRUE(thimsy::readFile(linuxDir() + "/../mods/gammapad/players.txt", &text));
    // The image's file is Android's with Linux's own rows after it (thimsy-padd.mk).
    std::string own;
    ASSERT_TRUE(thimsy::readFile(linuxDir() + "/package/thimsy-padd/players-linux.txt", &own));
    text += own;
    Bench b({}, /*start=*/false);
    b.host.table = text;
    b.run();
    EXPECT_EQ(b.host.routes, Strings{});  // no row it could not read
    const std::map<std::string, std::pair<int, int>> want = {  // package -> players, standby
        {"com.retroarch.aarch64", {16, 0}},    {"com.flycast.emulator", {4, 4}},  // Linux's row, after Android's
        {"com.retroarch", {16, 0}},            {"org.scummvm.scummvm.debug", {1, 0}},
        {"com.joeysretro.joey64", {4, 4}},     {"org.mupen64plusae.v3.fzurita", {4, 0}},
        {"org.devmiyax.yabasanshioro2", {2, 0}}, {"com.seedlessds.app", {1, 0}},
        {"org.ppsspp.ppsspp", {1, 0}},         {"org.scummvm.scummvm", {1, 0}}};
    for (const auto& w : want) {
        SCOPED_TRACE(w.first);
        b.app(w.first);
        EXPECT_FALSE(b.router->gate().menuContext);
        EXPECT_EQ(b.router->gate().appLimit, w.second.first);
        EXPECT_EQ(b.router->gate().standby, w.second.second);
        b.app("");
        b.wait(6000);
    }
    b.app("emu:portmaster-gui");
    EXPECT_TRUE(b.router->gate().menuContext);
}

// ---- the gate: players 2 to 16 play games only ----

TEST(PlayerSlots, OnlyPlayerOneDrivesTheMenus) {
    Bench b(kMergeOff);
    Pad x = xpad("1");
    b.plug(&x);
    b.host.clear();
    b.press(&x, BTN_SOUTH);  // on the home
    b.event(&x, EV_ABS, ABS_HAT0Y, 1);
    EXPECT_EQ(b.host.calls, Strings{});
    // The app starts with both still held: no press there until they are let go.
    b.app("retro");
    EXPECT_FALSE(b.holds(2, BTN_SOUTH));
    EXPECT_EQ(b.host.axes[2][ABS_HAT0Y], 1);  // a direction is where it is
    b.release(&x, BTN_SOUTH);
    b.press(&x, BTN_SOUTH);
    EXPECT_TRUE(b.holds(2, BTN_SOUTH));
    // The Quick Menu opens: let go, and nothing under it, nor on the tap.
    b.router->tapRequest(1, pp::kTapLeaseOn, b.ms * kNsPerMs);
    EXPECT_TRUE(b.host.down[2].empty());
    EXPECT_EQ(b.host.axes[2][ABS_HAT0Y], 0);
    b.host.clear();
    b.press(&x, BTN_EAST);
    EXPECT_EQ(b.host.calls, Strings{});
    EXPECT_EQ(b.host.tap, Strings{});
    // It closes with a button held: the game never sees that press.
    b.router->tapRequest(1, pp::kTapLeaseOff, b.ms * kNsPerMs);
    EXPECT_TRUE(b.host.down[2].empty());
    b.release(&x, BTN_EAST);
    b.release(&x, BTN_SOUTH);
    b.press(&x, BTN_EAST);
    EXPECT_EQ(b.host.down[2], std::set<uint16_t>{BTN_EAST});
    // An app only player 1 navigates, and the browser.
    b.app("browser");
    EXPECT_TRUE(b.host.down[2].empty());
    b.release(&x, BTN_EAST);
    b.app("retro");
    b.press(&x, BTN_EAST);
    EXPECT_TRUE(b.holds(2, BTN_EAST));
    b.set(pp::kGameBrowserKey, "1");
    EXPECT_TRUE(b.host.down[2].empty());
}

TEST(PlayerSlots, ThePlayersPastTheAppsNumberAreSilent) {
    Bench b(kMergeOff);
    std::vector<Pad> pads;
    for (int i = 0; i < 9; ++i) pads.push_back(xpad(std::to_string(i + 1)));
    for (Pad& p : pads) b.plug(&p);
    const std::map<std::string, int> limits = {{"solo", 1}, {"yaba", 2}, {"joey", 4}, {"retro", 8}, {"unlisted", 16}};
    for (const auto& l : limits) {
        SCOPED_TRACE(l.first);
        b.app(l.first);
        for (size_t i = 0; i < pads.size(); ++i) {
            const int n = b.router->playerOf(pads[i].id);
            b.press(&pads[i], BTN_SOUTH);
            EXPECT_EQ(b.holds(n, BTN_SOUTH), n <= l.second) << "player " << n;
            b.release(&pads[i], BTN_SOUTH);
        }
        b.app("");
        b.wait(6000);
    }
    // Every one of them kept its device throughout.
    for (int n = 2; n <= 10; ++n) EXPECT_EQ(b.host.created[n], 1) << n;
}

TEST(PlayerSlots, ARunnersSessionIsNanosOwnGame) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = xpad("2");
    b.plug(&x);
    b.plug(&y);
    b.host.clear();
    b.set(pp::kSessionKey, "1;runner:two");  // no launch: the runner is in Nano itself
    EXPECT_EQ(b.router->session(), "runner:two");
    EXPECT_EQ(parsed(b.host.slots).sessionSeq, 1);  // the answer Nano waits for
    EXPECT_TRUE(b.host.wrote(pp::kSlotsGenKey));
    b.press(&x, BTN_SOUTH);
    b.press(&y, BTN_SOUTH);
    EXPECT_TRUE(b.holds(2, BTN_SOUTH));
    EXPECT_FALSE(b.holds(3, BTN_SOUTH));  // it takes two
    b.set(pp::kSessionKey, "2;");
    EXPECT_EQ(b.router->session(), "");
    EXPECT_TRUE(b.host.down[2].empty());
    EXPECT_EQ(parsed(b.host.slots).sessionSeq, 2);
    // One Nano announced for an app it launches outlives a launch that has not come yet.
    b.set(pp::kSessionKey, "3;joey");
    b.wait(60000);
    EXPECT_EQ(b.router->session(), "joey");
    b.app("joey");
    b.set(pp::kSessionKey, "4;");  // ended while its app still runs: the devices stay
    EXPECT_EQ(b.router->session(), "joey");
    EXPECT_EQ(parsed(b.host.slots).sessionSeq, 4);
    b.app("");
    b.wait(6000);
    EXPECT_EQ(b.router->session(), "");
}

// ---- T-L2 and T-L3: ABXY Swap, the tap, the hotkeys and Mouse Mode are player 1's ----

TEST(PlayerSlots, AbxySwapIsPlayerOnesOnly) {
    Bench b({{pp::kMergeKey, "0"}, {pp::kSwapKey, "1"}});
    Pad x = xpad("1"), y = xpad("2");
    b.plug(&x);
    b.plug(&y);
    b.assign(&y, 1);
    b.app("retro");
    b.press(&x, BTN_SOUTH);
    EXPECT_EQ(b.host.down[2], std::set<uint16_t>{BTN_SOUTH});
    b.press(&y, BTN_SOUTH);
    EXPECT_EQ(b.host.down[1], std::set<uint16_t>{BTN_EAST});
    b.release(&y, BTN_SOUTH);
    b.own(b.buttons, EV_KEY, BTN_SOUTH, 1);  // the handheld's B
    EXPECT_EQ(b.host.down[1], std::set<uint16_t>{BTN_EAST});
    b.set(pp::kSwapKey, "0");  // with both held: only player 1's moves
    EXPECT_EQ(b.host.down[1], std::set<uint16_t>{BTN_SOUTH});
    EXPECT_EQ(b.host.down[2], std::set<uint16_t>{BTN_SOUTH});
}

TEST(PlayerSlots, NoOtherPlayerReachesTheHotkeysOrTheMouse) {
    Bench b({{pp::kMergeKey, "0"}, {pp::kOverlayPathKey, "a"}, {pp::kStartSelectLedKey, "1"}});
    Pad x = xpad("1");
    x.caps.keys.insert(KEY_BACK);
    x.caps.keys.insert(KEY_HOMEPAGE);
    b.plug(&x);
    b.app("retro");
    b.router->tapConnected(1, 0);
    b.host.clear();
    // The function button, alone and with every button, held past the quit and the emergency.
    b.press(&x, BTN_MODE);
    for (uint16_t k : {BTN_SOUTH, BTN_TL, BTN_TR, BTN_SELECT, BTN_START}) b.tap(&x, k);
    b.wait(11000);
    b.release(&x, BTN_MODE);
    b.wait(1000);
    // Start and Select, Select and R1 (Mouse Mode's combo) and View held 3 s.
    b.press(&x, BTN_SELECT);
    b.press(&x, BTN_START);
    b.press(&x, BTN_TR);
    b.wait(4000);
    for (uint16_t k : {BTN_SELECT, BTN_START, BTN_TR}) b.release(&x, k);
    b.press(&x, KEY_BACK);
    b.wait(4000);
    b.release(&x, KEY_BACK);
    for (const std::string& c : b.host.calls) {
        EXPECT_EQ(c.compare(0, 3, "p2 "), 0) << c;                  // its own device, and nothing else
        EXPECT_EQ(c.find("BTN_MODE"), std::string::npos) << c;      // Guide is player 1's key
    }
    EXPECT_EQ(b.host.writes, Strings{});
    EXPECT_FALSE(b.router->intercept());
    // The buttons themselves are the game's: Select from View too.
    EXPECT_GE(b.host.at("p2 BTN_SELECT 1"), 0);
}

// Mouse Mode is player 1's: with it on, players 2 to 4 play on with every button and stick.
TEST(PlayerSlots, MouseModeLeavesTheOtherPlayersTheirGame) {
    Bench b({{pp::kMergeKey, "0"}});
    Pad x = xpad("1"), y = xpad("2"), z = xpad("3");
    b.plug(&x);
    b.plug(&y);
    b.plug(&z);
    b.app("retro");
    b.set(pp::kMouseActiveKey, "1");
    ASSERT_TRUE(b.router->mouse().active());
    b.own(b.buttons, EV_KEY, BTN_SOUTH, 1);  // the handheld's bottom button
    EXPECT_EQ(b.host.down[1], std::set<uint16_t>{});
    int player = 2;
    for (Pad* pad : {&x, &y, &z}) {
        b.press(pad, BTN_SOUTH);
        b.press(pad, BTN_SELECT);
        b.press(pad, BTN_TR);
        EXPECT_EQ(b.host.down[player], (std::set<uint16_t>{BTN_SOUTH, BTN_SELECT, BTN_TR})) << player;
        ++player;
    }
    b.wait(3000);
    EXPECT_TRUE(b.router->mouse().active());  // their Select + R1 is no combo
}

// Mouse Mode's combo is of buttons somebody holds: not one whose pad went with it.
TEST(PlayerSlots, APadThatGoesTakesItsHalfOfTheMouseComboWithIt) {
    Bench b;
    Pad x = xpad("1");
    b.plug(&x);  // merged
    b.app("retro");
    b.press(&x, BTN_SELECT);
    b.unplug(&x);
    b.own(b.buttons, EV_KEY, BTN_TR, 1);
    b.wait(4000);
    EXPECT_NE(b.host.get(pp::kMouseActiveKey), "1");
    // Moved to another player it is not player 1's either.
    b.own(b.buttons, EV_KEY, BTN_TR, 0);
    b.plug(&x);
    b.press(&x, BTN_SELECT);
    b.assign(&x, 3);
    b.own(b.buttons, EV_KEY, BTN_TR, 1);
    b.wait(4000);
    EXPECT_NE(b.host.get(pp::kMouseActiveKey), "1");
    // Both held on the handheld itself: the combo.
    b.own(b.buttons, EV_KEY, BTN_SELECT, 1);
    b.wait(2000);
    EXPECT_EQ(b.host.get(pp::kMouseActiveKey), "1");
}

TEST(PlayerSlots, TheSettingsReachEveryPlayerButTheCombos) {
    Bench b({{pp::kMergeKey, "0"}});
    Pad x = xpad("1");
    b.plug(&x);
    b.app("retro");
    // Button Remap: the bottom button sends the right one's.
    b.set(android::padxform::kRemapButtonsKey, "304:305");
    b.press(&x, BTN_SOUTH);
    EXPECT_EQ(b.host.down[2], std::set<uint16_t>{BTN_EAST});
    b.release(&x, BTN_SOUTH);
    b.set(android::padxform::kRemapButtonsKey, "");
    // A combo (Select and Start give Guide) is player 1's; and no remap gives another player Guide.
    b.set(android::padxform::kComboMapKey, "314+315=316");
    b.press(&x, BTN_SELECT);
    b.press(&x, BTN_START);
    EXPECT_EQ(b.host.down[2], (std::set<uint16_t>{BTN_SELECT, BTN_START}));
    b.release(&x, BTN_SELECT);
    b.release(&x, BTN_START);
    b.set(android::padxform::kRemapButtonsKey, "304:316");
    b.press(&x, BTN_SOUTH);
    EXPECT_TRUE(b.host.down[2].empty());
}

TEST(PlayerSlots, AnEventCostsNoStoreRead) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = xpad("2");
    b.plug(&x);
    b.plug(&y);
    b.app("retro");
    b.host.reads = 0;
    b.host.writes.clear();
    for (int i = 0; i < 50; ++i) {
        b.tap(&x, BTN_SOUTH);
        b.event(&y, EV_ABS, ABS_X, 100 * i);
    }
    EXPECT_EQ(b.host.reads, 0);
    EXPECT_EQ(b.host.writes, Strings{});
}

// ---- numbers: the 17th waits, a restart, a boot ----

TEST(PlayerSlots, TheSeventeenthControllerWaitsForANumber) {
    Bench b;
    std::vector<Pad> pads;
    for (int i = 0; i < 18; ++i) pads.push_back(btPad("aa:" + std::to_string(100 + i)));
    for (Pad& p : pads) b.plug(&p);
    EXPECT_EQ(b.router->playerOf(pads[0].id), 1);
    EXPECT_EQ(b.router->playerOf(pads[15].id), 16);
    EXPECT_EQ(b.router->playerOf(pads[16].id), 0);
    EXPECT_EQ(b.router->playerOf(pads[17].id), 0);
    EXPECT_EQ(b.host.devices.size(), 15u);
    b.app("unlisted");
    b.host.clear();
    b.press(&pads[16], BTN_SOUTH);  // silent
    EXPECT_EQ(b.host.calls, Strings{});
    EXPECT_EQ(b.host.lit.count(pads[16].id), 0u);
    const ps::SlotPadLine waiting = lineOf(b.host, b.router->handleOf(pads[16].id));
    EXPECT_TRUE(waiting.waiting);
    EXPECT_EQ(waiting.player, 0);
    // sys.thimsy.padd.pads: those with a number, within what a property holds.
    const std::string list = b.host.get(pp::kPadsKey);
    EXPECT_LE(list.size(), 91u);
    EXPECT_EQ(list.find(std::to_string(b.router->handleOf(pads[16].id)) + ":"), std::string::npos) << list;
    // Player 5's pad goes: the one that waited longest takes it, and its held button is no press.
    b.unplug(&pads[4]);
    EXPECT_EQ(b.router->playerOf(pads[16].id), 5);
    EXPECT_EQ(b.router->playerOf(pads[17].id), 0);
    EXPECT_EQ(b.host.lit[pads[16].id], 5);
    EXPECT_FALSE(b.holds(5, BTN_SOUTH));
    b.release(&pads[16], BTN_SOUTH);
    b.press(&pads[16], BTN_SOUTH);
    EXPECT_TRUE(b.holds(5, BTN_SOUTH));
    EXPECT_EQ(b.host.created[5], 1);
    // The one that waits, put on player 1 by hand: no number to wait for.
    b.assign(&pads[17], 1);
    EXPECT_EQ(b.router->playerOf(pads[17].id), 1);
}

TEST(PlayerSlots, ARestartOfPaddGivesEveryPadItsNumberAndIdBack) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = xpad("2"), z = btPad("aa:03"), w = btPad("aa:04");
    b.plug(&x);
    b.plug(&y);
    b.plug(&z);
    b.plug(&w);
    b.assign(&y, 7);
    b.unplug(&w);  // player 5, remembered
    const int hx = b.router->handleOf(x.id), hy = b.router->handleOf(y.id);
    const std::string before = b.host.get(pp::kPadsKey);
    b.restart();
    // The new padd finds them in another order, before its pad stands.
    b.ms = 70000;
    b.begin();
    b.plug(&z);
    b.plug(&y);
    b.plug(&x);
    EXPECT_EQ(b.router->playerOf(x.id), 0);  // not placed before the scan is over
    b.router->settled(b.ms * kNsPerMs);
    EXPECT_TRUE(b.host.devices.empty());  // Thimsy Gamepad is the first device made
    b.stand();
    EXPECT_EQ(b.host.get(pp::kPadsKey), before);
    EXPECT_EQ(b.router->playerOf(x.id), 2);
    EXPECT_EQ(b.router->playerOf(y.id), 7);
    EXPECT_EQ(b.router->playerOf(z.id), 4);
    EXPECT_EQ(b.router->handleOf(x.id), hx);
    EXPECT_EQ(b.router->handleOf(y.id), hy);
    EXPECT_TRUE(lineOf(b.host, hy).manual);
    EXPECT_EQ(b.router->playerOf(y.id), 7);  // the assign left in the store was the earlier padd's
    b.plug(&w);
    EXPECT_EQ(b.router->playerOf(w.id), 5);
}

TEST(PlayerSlots, ANewBootStartsAfresh) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = xpad("2");
    b.plug(&x);
    b.plug(&y);
    b.assign(&x, 9);
    b.restart();
    b.host.boot = "boot-2";
    b.begin();
    EXPECT_FALSE(b.router->restoring());
    b.plug(&y);
    b.plug(&x);
    b.stand();
    b.router->settled(0);
    EXPECT_EQ(b.router->playerOf(x.id), 2);
    EXPECT_EQ(b.router->playerOf(y.id), 3);
}

TEST(PlayerSlots, AnotherMergeSettingKeepsOnlyWhatItMay) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = xpad("2");
    b.plug(&x);
    b.plug(&y);
    b.restart();
    b.host.store[pp::kMergeKey] = "1";
    b.begin();
    EXPECT_TRUE(b.router->restoring());
    b.plug(&x);
    b.plug(&y);
    b.stand();
    b.router->settled(0);
    EXPECT_EQ(b.router->playerOf(x.id), 1);
    EXPECT_EQ(b.router->playerOf(y.id), 2);
}

TEST(PlayerSlots, AFileThatIsNotTheBootsOwnIsNotRead) {
    for (const char* text : {"", "garbage\n", "boot boot-1\nformat 99\nmerge 1\npad 5 3 ext auto norumble 045e:028e:0114 - x\n"}) {
        Bench b({}, /*start=*/false);
        b.host.slots = text;
        b.begin();
        EXPECT_FALSE(b.router->restoring());
        b.stand();
        b.router->settled(0);
        Pad x = xpad("1");
        b.plug(&x);
        EXPECT_EQ(b.router->playerOf(x.id), 1);
    }
}

TEST(PlayerSlots, ThePadsOfOneScanAreNumberedInBootOrder) {
    // However the kernel found them: USB before Bluetooth, then by port and by address.
    for (int order = 0; order < 2; ++order) {
        Bench b(kMergeOff, /*start=*/false);
        Pad u1 = xpad("1"), u2 = xpad("2"), t1 = btPad("aa:01"), t2 = btPad("aa:02");
        std::vector<Pad*> found = {&t2, &u2, &t1, &u1};
        if (order) std::reverse(found.begin(), found.end());
        b.begin();
        for (Pad* p : found) b.plug(p);
        b.stand();
        EXPECT_TRUE(b.host.devices.empty());  // no device for a pad that has no number yet
        b.router->settled(0);
        EXPECT_EQ(b.router->playerOf(u1.id), 2);
        EXPECT_EQ(b.router->playerOf(u2.id), 3);
        EXPECT_EQ(b.router->playerOf(t1.id), 4);
        EXPECT_EQ(b.router->playerOf(t2.id), 5);
        // Pads that turn up together later too (a hub plugged in): behind those already there.
        Pad u0 = xpad("0"), u9 = xpad("9");
        b.router->gather();
        b.plug(&u9);
        b.plug(&u0);
        b.router->settled(0);
        EXPECT_EQ(b.router->playerOf(u0.id), 6);
        EXPECT_EQ(b.router->playerOf(u9.id), 7);
    }
}

// ---- which nodes are one controller ----

TEST(PlayerSlots, PadsBehindOneReceiverAreControllersOfTheirOwn) {
    Bench b(kMergeOff);
    // An Xbox 360 wireless receiver: one phys for every pad, an interface each.
    Pad x = xpad("1", 0), y = xpad("1", 2);
    b.plug(&x);
    b.plug(&y);
    EXPECT_NE(b.router->handleOf(x.id), b.router->handleOf(y.id));
    EXPECT_EQ(b.router->playerOf(x.id), 2);
    EXPECT_EQ(b.router->playerOf(y.id), 3);
    // The second keeps its number when the first goes, and the first gets its own back.
    b.unplug(&x);
    EXPECT_EQ(b.router->playerOf(y.id), 3);
    b.plug(&x);
    EXPECT_EQ(b.router->playerOf(x.id), 2);
}

TEST(PlayerSlots, AKeyOnlyNodeIsItsPads) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), keys = xpad("1");
    keys.info.name = x.info.name;
    keys.info.phys = "usb-xhci-hcd.0.auto-1/input1";
    keys.info.usbInterface = 1;
    keys.caps = SourceCaps{};
    keys.caps.keys = {KEY_BACK, KEY_HOMEPAGE};
    b.plug(&x);
    b.plug(&keys);
    EXPECT_EQ(b.router->handleOf(keys.id), b.router->handleOf(x.id));
    EXPECT_EQ(b.router->playerOf(keys.id), 2);
    b.app("retro");
    b.press(&keys, KEY_BACK);
    b.press(&x, BTN_SELECT);
    EXPECT_EQ(b.host.down[2], std::set<uint16_t>{BTN_SELECT});
    b.unplug(&keys);  // the pad itself holds it still, and stays the player
    EXPECT_EQ(b.host.down[2], std::set<uint16_t>{BTN_SELECT});
    EXPECT_EQ(b.router->playerOf(x.id), 2);
    // A key-only node of the handheld itself is the built-in controls'.
    Pad own;
    own.info.name = "gpio-extra";
    own.info.bus = BUS_HOST;
    own.caps.keys = {BTN_THUMBL};
    b.plug(&own);
    EXPECT_EQ(b.router->handleOf(own.id), Router::kBuiltInMember);
    EXPECT_EQ(b.router->playerOf(own.id), 1);
    b.press(&own, BTN_THUMBL);
    EXPECT_TRUE(b.holds(1, BTN_THUMBL));
}

TEST(PlayerSlots, APadThatReEnumeratesTakesItsPlaceBack) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), other = xpad("2");
    b.plug(&x);
    b.plug(&other);
    // The new node comes before the old one is seen to go.
    x.connected = false;
    Pad again = xpad("1");
    b.plug(&again);
    EXPECT_EQ(b.router->handleOf(again.id), b.router->handleOf(x.id));
    b.unplug(&x);
    EXPECT_EQ(b.router->playerOf(again.id), 2);
    EXPECT_EQ(b.router->playerOf(other.id), 3);
    EXPECT_EQ(b.host.destroyed.count(2), 0u);
}

// ---- T-L6: the built-in controls are player 1 ----

TEST(PlayerSlots, TheBuiltInControlsArePlayerOneInBothModes) {
    for (const char* merge : {"1", "0"}) {
        SCOPED_TRACE(merge);
        Bench b({{pp::kMergeKey, merge}});
        const ps::SlotPadLine own = lineOf(b.host, Router::kBuiltInMember);
        EXPECT_TRUE(own.builtIn);
        EXPECT_EQ(own.player, 1);
        EXPECT_FALSE(own.rumble);
        EXPECT_EQ(own.name, "Thimsy Gamepad");
        EXPECT_EQ(b.slotsLine(1), "live");
        // No request moves them.
        const std::string before = b.host.slots;
        for (int n : {0, 2, 16, 17, -1}) {
            b.set(pp::kAssignKey, std::to_string(++b.seq) + " " + std::to_string(Router::kBuiltInMember) + " " +
                                      std::to_string(n));
        }
        EXPECT_EQ(b.host.slots, before);
        Pad x = xpad("1");
        b.plug(&x);
        EXPECT_EQ(b.router->playerOf(x.id), merge[0] == '1' ? 1 : 2);
        b.app("retro");
        b.own(b.buttons, EV_KEY, BTN_SOUTH, 1);
        EXPECT_TRUE(b.holds(1, BTN_SOUTH));
    }
}

TEST(PlayerSlots, AutomaticTakesTheLowestFreeNumber) {
    Bench b;
    Pad x = xpad("1"), y = xpad("2"), z = xpad("3");
    b.plug(&x);
    b.plug(&y);
    b.plug(&z);
    b.assign(&z, 12);
    EXPECT_TRUE(lineOf(b.host, b.router->handleOf(z.id)).manual);
    b.assign(&z, 0);
    EXPECT_EQ(b.router->playerOf(z.id), 3);
    EXPECT_FALSE(lineOf(b.host, b.router->handleOf(z.id)).manual);
    // The number it has already, now by hand: only the mark changes, and the file says so.
    const std::string gen = b.host.get(pp::kSlotsGenKey);
    b.assign(&z, 3);
    EXPECT_TRUE(lineOf(b.host, b.router->handleOf(z.id)).manual);
    EXPECT_NE(b.host.get(pp::kSlotsGenKey), gen);
    // The same request again is not acted on twice.
    b.assign(&y, 3);
    b.set(pp::kSwapKey, "1");
    EXPECT_EQ(b.router->playerOf(y.id), 3);
}

// ---- T-L5: Vibrate, identify and the press reports ----

TEST(PlayerSlots, VibratePlaysThatPadAndAnswers) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = xpad("2"), quiet = btPad("aa:03");
    b.plug(&x);
    b.plug(&y);
    b.plug(&quiet);
    b.ms = 5000;
    auto ask = [&](long seq, int member) {
        b.host.clear();
        b.set(pp::kVibrateKey, pp::vibrateValue(seq, member));
        return b.host.get(pp::kVibratedKey);
    };
    // The sub-section is closed: a stray request plays nothing and gets no answer.
    EXPECT_EQ(ask(1, b.router->handleOf(x.id)), "");
    b.set(pp::kIdentifyKey, pp::identifyValue(1, true));
    EXPECT_TRUE(b.router->identifying());
    EXPECT_EQ(ask(2, b.router->handleOf(y.id)), "2 ok");
    EXPECT_EQ(b.host.calls, Strings{"buzz " + std::to_string(y.id)});
    EXPECT_EQ(ask(3, b.router->handleOf(y.id)), "3 busy");  // once a second
    EXPECT_EQ(b.host.calls, Strings{});
    EXPECT_EQ(ask(4, b.router->handleOf(x.id)), "4 ok");  // a limit of each pad's own
    b.ms += 1000;
    EXPECT_EQ(ask(5, b.router->handleOf(y.id)), "5 ok");
    EXPECT_EQ(ask(6, b.router->handleOf(quiet.id)), "6 nomotor");
    EXPECT_EQ(ask(7, Router::kBuiltInMember), "7 nomotor");  // never the handheld's own motor
    EXPECT_EQ(ask(8, 12345), "8 gone");
    b.host.motorsPlay = false;
    b.ms += 1000;
    EXPECT_EQ(ask(9, b.router->handleOf(y.id)), "9 fail");
    // The same request read again (any store change) is not played again.
    b.host.clear();
    b.set(pp::kSwapKey, "1");
    EXPECT_EQ(b.host.calls, Strings{});
    // Over a game it is Nano's only while the Quick Menu is up.
    b.app("retro");
    EXPECT_FALSE(b.router->identifying());
    b.router->tapRequest(1, pp::kTapLeaseOn, b.ms * kNsPerMs);
    EXPECT_TRUE(b.router->identifying());
    b.set(pp::kIdentifyKey, pp::identifyValue(2, false));
    EXPECT_FALSE(b.router->identifying());
}

TEST(PlayerSlots, PressesAreReportedWhileTheSubSectionIsOpen) {
    Bench b(kMergeOff);
    Pad x = xpad("1");
    b.plug(&x);
    b.router->tapRequest(1, pp::kTapLeaseOn, 0);
    const std::string id = std::to_string(b.router->handleOf(x.id));
    const std::string own = std::to_string(Router::kBuiltInMember);
    b.ms = 1000;
    b.tap(&x, BTN_SOUTH);
    EXPECT_FALSE(b.host.wrote(pp::kPressedKey));  // closed
    b.set(pp::kIdentifyKey, pp::identifyValue(1, true));
    // Another player's press: the report, and nothing for the menu to act on.
    b.host.clear();
    b.tap(&x, BTN_SOUTH);
    EXPECT_EQ(b.host.get(pp::kPressedKey), "1 " + id);
    EXPECT_EQ(b.host.tap, Strings{});
    EXPECT_EQ(b.host.calls, Strings{});
    // At most one report in 250 ms for a pad.
    b.ms += 100;
    b.tap(&x, BTN_EAST);
    EXPECT_EQ(b.host.get(pp::kPressedKey), "1 " + id);
    // Player 1's press: the report, and the menu gets it as well.
    b.own(b.buttons, EV_KEY, BTN_SOUTH, 1);
    EXPECT_EQ(b.host.get(pp::kPressedKey), "2 " + own + " " + id);
    EXPECT_EQ(b.host.tap.empty(), false);
    b.own(b.buttons, EV_KEY, BTN_SOUTH, 0);
    // What counts: the d-pad and a trigger pulled past half, once each; no stick, no release, and not the
    // handheld's function button.
    b.ms += 1000;
    b.event(&x, EV_ABS, ABS_X, 32767);
    EXPECT_EQ(b.host.get(pp::kPressedKey), "2 " + own + " " + id);
    b.event(&x, EV_ABS, ABS_HAT0X, 1);
    EXPECT_EQ(b.host.get(pp::kPressedKey), "3 " + id);
    b.ms += 1000;
    b.event(&x, EV_ABS, ABS_HAT0X, 0);
    b.event(&x, EV_ABS, ABS_Z, 100);
    EXPECT_EQ(b.host.get(pp::kPressedKey), "3 " + id);
    b.event(&x, EV_ABS, ABS_Z, 200);
    EXPECT_EQ(b.host.get(pp::kPressedKey), "4 " + id);
    b.ms += 1000;
    b.event(&x, EV_ABS, ABS_Z, 255);
    b.own(b.home, EV_KEY, BTN_BACK, 1);
    b.own(b.home, EV_KEY, BTN_BACK, 0);
    EXPECT_EQ(b.host.get(pp::kPressedKey), "4 " + id);
}

TEST(PlayerSlots, AWaitingPadsPressesAreReportedToo) {
    Bench b;
    std::vector<Pad> pads;
    for (int i = 0; i < 17; ++i) pads.push_back(btPad("aa:" + std::to_string(100 + i)));
    for (Pad& p : pads) b.plug(&p);
    b.set(pp::kIdentifyKey, pp::identifyValue(1, true));
    b.press(&pads[16], BTN_SOUTH);
    EXPECT_EQ(b.host.get(pp::kPressedKey), "1 " + std::to_string(b.router->handleOf(pads[16].id)));
}

// ---- rumble and the player lights ----

TEST(PlayerSlots, RumbleGoesToThePlayersOwnPads) {
    Bench b(kMergeOff);
    Pad x = xpad("1"), y = xpad("2"), quiet = btPad("aa:03"), one = xpad("4");
    b.plug(&x);
    b.plug(&y);
    b.plug(&quiet);
    b.plug(&one);
    b.assign(&y, 2);
    b.assign(&quiet, 2);
    b.assign(&one, 1);
    EXPECT_EQ(b.router->rumblePads(2), (std::vector<int>{x.id, y.id}));
    const auto none = [](const std::string&) { return false; };
    EXPECT_EQ(b.router->rumbleTarget(none).kind, Router::RumbleTarget::Kind::BuiltIn);
    // Player 1's: the pad pressed last; another player's press moves nothing.
    b.tap(&one, BTN_SOUTH);
    b.tap(&x, BTN_SOUTH);
    Router::RumbleTarget t = b.router->rumbleTarget(none);
    EXPECT_EQ(t.kind, Router::RumbleTarget::Kind::Pad);
    EXPECT_EQ(t.id, one.id);
    // Moved to another player: the host is told, once, and player 1's rumble is the handheld's again.
    b.host.clear();
    b.assign(&one, 3);
    EXPECT_EQ(b.host.moved[one.id], 3);
    EXPECT_EQ(std::count(b.host.calls.begin(), b.host.calls.end(), "pad " + std::to_string(one.id) + " -> 3"), 1);
    EXPECT_EQ(b.router->rumbleTarget(none).kind, Router::RumbleTarget::Kind::BuiltIn);
    EXPECT_EQ(b.router->rumblePads(3), std::vector<int>{one.id});
    b.own(b.buttons, EV_KEY, BTN_SOUTH, 1);
    EXPECT_EQ(b.router->rumbleTarget(none).kind, Router::RumbleTarget::Kind::BuiltIn);
}

TEST(PlayerSlots, TheLightsShowThePlayerAndAreAskedOnce) {
    Bench b;
    Pad x = xpad("1"), y = xpad("2");
    b.plug(&x);
    b.plug(&y);
    EXPECT_EQ(b.host.lit, (std::map<int, int>{{x.id, 1}, {y.id, 2}}));
    EXPECT_EQ(b.host.lightCalls, 2);
    b.app("retro");
    b.set(pp::kSwapKey, "1");
    EXPECT_EQ(b.host.lightCalls, 2);
    b.assign(&y, 6);
    EXPECT_EQ(b.host.lit[y.id], 6);
    EXPECT_EQ(b.host.lightCalls, 3);
}

// The daemon's scans place what they find together (gather, settled): a new node of a controller that has its
// number shows it, whatever the kernel lit it with.
TEST(PlayerSlots, ANewNodeOfAControllerShowsItsNumber) {
    Bench b(kMergeOff);
    Pad x = btPad("aa:01");
    b.plug(&x);
    Pad cable = btPad("aa:01");
    cable.info.bus = BUS_USB;
    cable.info.phys = "usb-xhci-hcd.0.auto-1/input0";
    cable.info.usbInterface = 0;
    b.router->gather();
    b.plug(&cable);
    b.router->settled(b.ms * kNsPerMs);
    EXPECT_EQ(b.router->handleOf(cable.id), b.router->handleOf(x.id));
    EXPECT_EQ(b.host.lit, (std::map<int, int>{{x.id, 2}, {cable.id, 2}}));
    EXPECT_EQ(b.host.lightCalls, 2);
    b.router->gather();  // a scan with nothing new
    b.router->settled(b.ms * kNsPerMs);
    EXPECT_EQ(b.host.lightCalls, 2);
}

// ---- a device or a file that cannot be made ----

TEST(PlayerSlots, ADeviceThatCannotBeMadeIsAskedForAgain) {
    Bench b(kMergeOff);
    b.host.refuse.insert(2);
    Pad x = xpad("1"), y = xpad("2");
    b.plug(&x);
    b.plug(&y);
    EXPECT_EQ(b.router->playerOf(x.id), 2);  // its number stands
    EXPECT_EQ(b.host.devices, std::set<int>{3});
    EXPECT_EQ(b.host.get(std::string(pp::kPlayerKeyPrefix) + "2"), "");
    b.press(&x, BTN_SOUTH);
    b.host.refuse.clear();
    b.app("retro");
    EXPECT_TRUE(b.host.devices.count(2));
    EXPECT_FALSE(b.holds(2, BTN_SOUTH));  // held from before
    b.release(&x, BTN_SOUTH);
    b.press(&x, BTN_SOUTH);
    EXPECT_TRUE(b.holds(2, BTN_SOUTH));
}

TEST(PlayerSlots, TheSlotsFileIsWrittenAfterEveryChangeAndOnlyThen) {
    Bench b(kMergeOff);
    EXPECT_EQ(b.host.get(pp::kSlotsGenKey), "1");
    Pad x = xpad("1"), y = btPad("aa:02");
    b.plug(&x);
    b.plug(&y);
    EXPECT_EQ(b.host.get(pp::kSlotsGenKey), "3");
    const ps::SlotPadLine line = lineOf(b.host, b.router->handleOf(x.id));
    EXPECT_EQ(line.player, 2);
    EXPECT_TRUE(line.rumble);
    EXPECT_EQ(line.vid, 0x045e);
    EXPECT_EQ(line.pid, 0x028e);
    EXPECT_EQ(line.name, "Microsoft X-Box 360 pad");
    EXPECT_EQ(lineOf(b.host, b.router->handleOf(y.id)).uniq, "aa:02");
    EXPECT_FALSE(lineOf(b.host, b.router->handleOf(y.id)).rumble);
    b.app("retro");
    b.tap(&x, BTN_SOUTH);
    b.set(pp::kSwapKey, "1");
    EXPECT_EQ(b.host.get(pp::kSlotsGenKey), "3");  // a session alone changes no line
    b.unplug(&y);
    EXPECT_EQ(b.host.get(pp::kSlotsGenKey), "4");
    EXPECT_NE(b.host.slots.find("seen 3 auto aa:02\n"), std::string::npos) << b.host.slots;
    // One that could not be written is written at the next change.
    b.host.saves = false;
    b.assign(&x, 5);
    EXPECT_EQ(b.host.get(pp::kSlotsGenKey), "4");
    b.host.saves = true;
    b.assign(&x, 6);
    EXPECT_EQ(b.host.get(pp::kSlotsGenKey), "5");
}

// ---- pads with odd layouts, through the Router ----

TEST(PlayerSlots, APadWithNoGamepadButtonsAndAPadWithAnalogTriggersOnly) {
    Bench b(kMergeOff);
    // An old USB pad (a joystick's codes from BTN_TRIGGER), named in Devices to Capture.
    Pad old = xpad("1");
    old.info.name = "USB Gamepad";
    old.info.driver = "hid-generic";
    old.info.vendor = 0x0079;
    old.info.product = 0x0006;
    old.caps = SourceCaps{};
    for (uint16_t k = BTN_TRIGGER; k < BTN_TRIGGER + 12; ++k) old.caps.keys.insert(k);
    for (uint16_t a : {ABS_X, ABS_Y, ABS_Z, ABS_RZ}) old.caps.abs[a] = axis(0, 255);
    Pad x = xpad("2");  // xpad has no BTN_TL2: its triggers are ABS_Z and ABS_RZ alone
    b.plug(&old);
    b.plug(&x);
    b.app("retro");
    b.press(&old, BTN_TRIGGER + 2);
    EXPECT_EQ(b.host.down[2], std::set<uint16_t>{BTN_SOUTH});
    b.release(&old, BTN_TRIGGER + 2);
    b.event(&x, EV_ABS, ABS_Z, 255);
    EXPECT_EQ(b.host.down[3], std::set<uint16_t>{BTN_TL2});  // the ARC's pad has no trigger axes
    b.unplug(&x);  // pulled as it goes: let go
    EXPECT_TRUE(b.host.down[3].empty());
}

// A HID pad's sticks go from 0 to 255 and read 0 until its first report, which some send only when touched.
TEST(PlayerSlots, APadThatHasNotReportedYetHasItsSticksAtRest) {
    Bench b;
    b.app("retro");
    Pad x = xpad("1"), y = btPad("aa"), z = btPad("bb");
    for (Pad* p : {&y, &z}) {
        for (uint16_t a : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) {
            p->caps.abs[a] = axis(0, 255);
            p->abs[a] = 0;
        }
        p->abs[ABS_Z] = p->abs[ABS_RZ] = 0;
    }
    z.abs[ABS_X] = 255;  // this one's stick is held as it comes
    b.plug(&x);
    b.plug(&y);
    b.plug(&z);
    ASSERT_EQ(b.router->playerOf(y.id), 2);
    for (const auto& a : b.host.axes[2]) EXPECT_EQ(a.second, 0) << a.first;
    EXPECT_EQ(b.host.axes[3][ABS_X], 32767);
    EXPECT_EQ(b.host.axes[3][ABS_Y], 0);
    // Its first report, and from then on 0 is where the stick is, on another player's device too.
    b.event(&y, EV_ABS, ABS_X, 255);
    EXPECT_EQ(b.host.axes[2][ABS_X], 32767);
    b.event(&y, EV_ABS, ABS_X, 0);
    EXPECT_EQ(b.host.axes[2][ABS_X], -32768);
    b.assign(&y, 4);
    EXPECT_EQ(b.host.axes[2][ABS_X], 0);
    EXPECT_EQ(b.host.axes[4][ABS_X], -32768);
}

// The kernel gives a vibration or light command written to a pad back as that pad's own event (gammapad's
// outputEcho: on the Cube one went round for ever and the pad never stopped shaking). None of them is input.
const uint16_t kEchoes[] = {EV_FF, EV_FF_STATUS, EV_LED, EV_SND};

TEST(PlayerSlots, AVibrationOrLightCommandNeverComesRoundAgain) {
    static_assert(EV_FF == 0x15 && EV_FF_STATUS == 0x17 && EV_LED == 0x11 && EV_SND == 0x12, "outputEcho's numbers");
    Bench b(kMergeOff, /*start=*/false);
    b.host.table += "everyone 16\n";
    b.run();
    std::vector<Pad> pads;
    for (int n = 2; n <= 16; ++n) pads.push_back(btPad("aa:bb:cc:dd:ee:" + std::to_string(10 + n)));
    Pad keys = pads[0];  // player 2's key-only node: a companion that padd reads
    keys.caps = SourceCaps{};
    keys.caps.keys = {KEY_BACK};
    for (Pad& p : pads) b.plug(&p);
    b.plug(&keys);
    ASSERT_EQ(b.router->playerOf(keys.id), 2);
    ASSERT_EQ(b.router->playerOf(pads[14].id), 16);
    b.app("everyone");
    // Codes that would be a button's, an axis's or a function key's, were the type not looked at.
    const auto silent = [&](const std::string& who) {
        EXPECT_EQ(b.host.calls, Strings{}) << who;
        EXPECT_EQ(b.host.tap, Strings{}) << who;
        EXPECT_EQ(b.host.writes, Strings{}) << who;
        b.host.clear();
    };
    b.host.clear();
    for (uint16_t type : kEchoes) {
        for (uint16_t code : {0, 1, FF_RUMBLE, FF_GAIN, KEY_BACK, BTN_SOUTH}) {
            for (Pad& p : pads) b.event(&p, type, code, 1);
            b.event(&keys, type, code, 1);
            b.own(b.buttons, type, code, 1);
            b.own(b.home, type, code, 1);
            silent("type " + std::to_string(type) + " code " + std::to_string(code));
        }
    }
    // The pads play on: each press reaches its own player once.
    for (int n = 2; n <= 16; ++n) {
        b.press(&pads[n - 2], BTN_SOUTH);
        EXPECT_TRUE(b.holds(n, BTN_SOUTH)) << n;
        b.release(&pads[n - 2], BTN_SOUTH);
    }
    // Merged into player 1: neither Thimsy Gamepad, nor the hotkeys, nor the menu's tap.
    b.merge(true);
    b.assign(&pads[0], 1);
    ASSERT_EQ(b.router->playerOf(pads[0].id), 1);
    for (const char* lease : {pp::kTapLeaseOff, pp::kTapLeaseOn}) {
        b.router->tapRequest(1, lease, b.ms * kNsPerMs);
        b.set(pp::kIdentifyKey, pp::identifyValue(1, true));  // the sub-section's press report hears every pad
        b.host.clear();
        for (uint16_t type : kEchoes) {
            b.event(&pads[0], type, BTN_SOUTH, 1);
            b.event(&pads[0], type, FF_RUMBLE, 1);
            silent(std::string("merged, ") + lease);
        }
    }
}

// Vibrate on a pad that has not been touched yet: the command that comes back is not its first report, or
// the stick the kernel still calls 0 (a HID pad's far left) would be believed as the pad changes player.
TEST(PlayerSlots, AVibrationCommandIsNotAPadsFirstReport) {
    for (uint16_t type : kEchoes) {
        Bench b;
        b.app("retro");
        Pad x = xpad("1"), y = btPad("aa");
        y.caps.abs[ABS_X] = axis(0, 255);
        y.abs[ABS_X] = 0;
        b.plug(&x);
        b.plug(&y);
        ASSERT_EQ(b.router->playerOf(y.id), 2);
        b.event(&y, type, 1, 1);
        b.assign(&y, 4);
        ASSERT_EQ(b.router->playerOf(y.id), 4);
        EXPECT_EQ(b.host.axes[4][ABS_X], 0) << type;
    }
}

// ---- everything at once ----

// A long random run of pads coming, going, moving and being pressed while apps start, end and open menus:
// the host fails on a stuck or doubled button at each step, and at the end nothing is held anywhere.
TEST(PlayerSlots, NothingIsEverStuckOrDoubled) {
    uint32_t seed = 12345;
    auto roll = [&seed](uint32_t n) {
        seed = seed * 1103515245u + 12345u;
        return (seed >> 16) % n;
    };
    Bench b;
    std::vector<Pad> pads;
    for (int i = 0; i < 6; ++i) pads.push_back(xpad(std::to_string(i + 1)));
    for (int i = 0; i < 13; ++i) pads.push_back(btPad("aa:" + std::to_string(100 + i)));
    const uint16_t codes[] = {BTN_SOUTH, BTN_EAST, BTN_TL, BTN_MODE, BTN_SELECT, BTN_START};
    const char* apps[] = {"", "retro", "yaba", "joey", "solo", "browser", "unlisted"};
    bool menu = false;
    for (int step = 0; step < 20000 && !::testing::Test::HasFailure(); ++step) {
        SCOPED_TRACE(step);
        Pad& p = pads[roll(static_cast<uint32_t>(pads.size()))];
        const uint32_t what = roll(100);
        if (p.id < 0) {
            if (what < 50) b.plug(&p);
            else b.wait(roll(400));
            continue;
        }
        if (what < 55) {
            const uint16_t c = codes[roll(6)];
            if (p.keys.count(c)) b.release(&p, c);
            else b.press(&p, c);
        } else if (what < 70) {
            const uint16_t a[] = {ABS_X, ABS_RX, ABS_Z, ABS_HAT0Y};
            const uint16_t c = a[roll(4)];
            const AbsInfo r = p.caps.abs.at(c);
            b.event(&p, EV_ABS, c, roll(2) ? r.max : c == ABS_Z ? r.min : 0);
        } else if (what < 76) {
            b.unplug(&p);
        } else if (what < 84) {
            b.assign(&p, static_cast<int>(roll(17)));
        } else if (what < 86) {
            b.merge(roll(2) == 0);
        } else if (what < 90) {
            b.app(apps[roll(7)]);
        } else if (what < 94) {
            menu = !menu;
            b.router->tapRequest(1, menu ? pp::kTapLeaseOn : pp::kTapLeaseOff, b.ms * kNsPerMs);
        } else {
            b.wait(roll(4000));
        }
        // A player with a pad has its device; every published node is one that stands.
        for (const Pad& q : pads) {
            const int n = q.id < 0 ? 0 : b.router->playerOf(q.id);
            EXPECT_TRUE(n <= 1 || b.host.devices.count(n)) << n;
        }
        for (int n = 2; n <= 16; ++n) {
            EXPECT_EQ(b.host.get(pp::kPlayerKeyPrefix + std::to_string(n)).empty(), b.host.devices.count(n) == 0) << n;
        }
    }
    b.router->tapGone(1, b.ms * kNsPerMs);
    for (Pad& p : pads) {
        if (p.id < 0) continue;
        for (uint16_t c : std::set<uint16_t>(p.keys)) b.release(&p, c);
        for (const auto& a : std::map<uint16_t, int32_t>(p.abs)) b.event(&p, EV_ABS, a.first, 0);
    }
    b.wait(20000);
    for (const auto& d : b.host.down) EXPECT_TRUE(d.second.empty()) << "player " << d.first;
    for (const auto& a : b.host.axes) {
        for (const auto& v : a.second) EXPECT_EQ(v.second, 0) << "player " << a.first << " axis " << v.first;
    }
    for (Pad& p : pads) {
        if (p.id >= 0) b.unplug(&p);
    }
    b.app("");
    b.wait(20000);
    EXPECT_TRUE(b.host.devices.empty());
}

// ---- the names both sides use ----

TEST(PlayerSlots, TheNamesAreTheSharedOnes) {
    EXPECT_STREQ(pp::kSessionKey, android::nanoslots::kSessionProp);
    EXPECT_EQ(ps::slotName(2), std::string(pp::kPlayerNamePrefix) + "2");
    EXPECT_EQ(retroarchAutoconfigFile(1), std::string(pp::kRetroarchAutoconfigFile));
    EXPECT_EQ(retroarchAutoconfigFile(3), "autoconfig/udev/Thimsy Player 3.cfg");
}

// The ARC's own A is an Xbox pad's under a standalone (CU-ARCD-LABELS-1); a controller's stays, as player 1's
// second pad and as another player's.
TEST(PlayerSlots, OnlyTheArcsOwnButtonsGoByTheirPrint) {
    for (const bool merge : {true, false}) {
        SCOPED_TRACE(merge);
        Bench b(merge ? std::map<std::string, std::string>{} : kMergeOff);
        Pad x = xpad("1");
        b.plug(&x);
        b.set(pp::kGameKindKey, "standalone");
        b.app("unlisted");
        ASSERT_TRUE(b.router->merger()->printed());
        const int n = merge ? 1 : 2;
        const std::pair<uint16_t, uint16_t> buttons[] = {
            {304, BTN_SOUTH}, {305, BTN_EAST}, {307, BTN_WEST}, {308, BTN_NORTH}};
        for (const auto& k : buttons) {
            b.press(&x, k.first);
            EXPECT_EQ(b.host.down[n], std::set<uint16_t>{k.second}) << k.first;
            b.release(&x, k.first);
        }
    }
}
