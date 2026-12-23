// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Wlan module (modules/Wlan.h) over a temporary sysfs: sys.thimsy.net.wifi at the start, with a
// slow driver, with none, with a USB stick plugged in and pulled, and after a driver crash.
#include <string>

#include "gtest/gtest.h"
#include "modules/Wlan.h"
#include "session_sys_fake.h"
#include "thimsy/uevent.h"

using namespace sessionsys_test;

namespace {

constexpr const char* kWlan0 = "/sys/class/net/wlan0";

std::string wifi(Rig& rig) { return rig.svc.store().get(wlan::kKey); }

void addInterface(Rig& rig, const std::string& name) {
    ASSERT_TRUE(rig.svc.write("/sys/class/net/" + name + "/address", "00:11:22:33:44:55\n"));
}

void event(Rig& rig, const std::string& action) {
    Uevent ev;
    ev.action = action;
    ev.subsystem = "net";
    rig.host->uevent(ev);
}

// wlan0 appears (a stick plugged in, a driver that got there).
void plugIn(Rig& rig) {
    addInterface(rig, "wlan0");
    event(rig, "add");
}

void pull(Rig& rig) {
    removeTree(rig.svc.root() + kWlan0);
    event(rig, "remove");
}

}  // namespace

TEST(Wlan, AnInterfaceAtTheStartIsWifi) {
    Rig rig;
    addInterface(rig, "lo");
    addInterface(rig, "wlan0");
    rig.start(makeWlanModule());
    EXPECT_EQ(wifi(rig), "1");
}

TEST(Wlan, NoneSaysSoOnlyAfterTheWait) {
    Rig rig;
    addInterface(rig, "lo");
    addInterface(rig, "eth0");   // a dock's adapter is no Wi-Fi
    rig.start(makeWlanModule());
    EXPECT_EQ(wifi(rig), "");    // unset: Nano shows its rows
    rig.advance(wlan::kSettleMs - 1);
    EXPECT_EQ(wifi(rig), "");
    rig.advance(1);
    EXPECT_EQ(wifi(rig), "0");
}

TEST(Wlan, ADriverThatLoadsSlowlyIsNeverNone) {
    Rig rig;
    rig.start(makeWlanModule());
    rig.advance(wlan::kSettleMs / 2);
    plugIn(rig);
    EXPECT_EQ(wifi(rig), "1");
    rig.advance(wlan::kSettleMs * 2);
    EXPECT_EQ(wifi(rig), "1");
}

TEST(Wlan, ABuiltInChipWithoutItsDriverIsWifi) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/sys/bus/sdio/devices/mmc2:0001:1/class", "0x07\n"));
    rig.start(makeWlanModule());
    EXPECT_EQ(wifi(rig), "1");
    rig.advance(wlan::kSettleMs * 2);
    EXPECT_EQ(wifi(rig), "1");
}

TEST(Wlan, AStickPluggedInAndPulled) {
    Rig rig;
    rig.start(makeWlanModule());
    rig.advance(wlan::kSettleMs);
    ASSERT_EQ(wifi(rig), "0");
    plugIn(rig);
    EXPECT_EQ(wifi(rig), "1");   // at once
    pull(rig);
    EXPECT_EQ(wifi(rig), "1");
    rig.advance(wlan::kSettleMs);
    EXPECT_EQ(wifi(rig), "0");
    plugIn(rig);
    EXPECT_EQ(wifi(rig), "1");
}

TEST(Wlan, AStickOffTheBusForAMomentStays) {
    Rig rig;
    rig.start(makeWlanModule());
    rig.advance(wlan::kSettleMs);
    plugIn(rig);
    pull(rig);   // a wake
    rig.advance(wlan::kSettleMs / 2);
    plugIn(rig);
    rig.advance(wlan::kSettleMs * 2);
    EXPECT_EQ(wifi(rig), "1");
}

TEST(Wlan, AWiredAdapterIsNoWifi) {
    Rig rig;
    rig.start(makeWlanModule());
    rig.advance(wlan::kSettleMs);
    addInterface(rig, "eth0");
    event(rig, "add");
    EXPECT_EQ(wifi(rig), "0");
}

// Wi-Fi was there at the start: the interface that goes is a crashed driver's, and the rows stay.
TEST(Wlan, ACrashedDriverKeepsWifi) {
    Rig rig;
    addInterface(rig, "wlan0");
    rig.start(makeWlanModule());
    pull(rig);
    rig.advance(wlan::kSettleMs * 3);
    EXPECT_EQ(wifi(rig), "1");
}
