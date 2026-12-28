// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Battery module (modules/Battery.h) with a fake clock and a fake /sys/class/power_supply: the
// supplies read, the 20 % and 10 % warnings once each while discharging (re-armed by outside power
// or the level back over 25 %), the notice in toast.json and sys.gammaos.prompt.toast, the empty
// battery (0 %, or under device.json power.shutdown_mv) read again 10 s later, then the notice and the
// orderly power-off 3 s after it, outside power or a level put right in a sleep stopping it, and a
// charger too weak to.
#include <memory>
#include <string>

#include "gtest/gtest.h"
#include "modules/Battery.h"
#include "session_power_fakes.h"

using namespace thimsy;
using namespace thimsy::session;
using power_test::Rig;

namespace {

void battery(Rig* r, int percent, const std::string& status, const std::string& mv = "3800000") {
    r->services.supply("battery", "Battery",
                       {{"present", "1"}, {"capacity", std::to_string(percent)}, {"status", status}, {"voltage_now", mv}});
}

void charger(Rig* r, bool online) { r->services.supply("ac", "Mains", {{"online", online ? "1" : "0"}}); }

std::string toast(Rig* r) { return r->services.read(std::string(kPromptDir) + "/toast.json"); }

}  // namespace

TEST(BatterySupplies, ReadsTheBatteryAndTheChargers) {
    Rig r(makeBatteryModule());
    battery(&r, 57, "Discharging", "3712000");
    charger(&r, false);
    r.services.supply("usb", "USB", {{"online", "0"}});
    // A pad's own battery is not the console's.
    r.services.supply("ps-controller-battery-aa", "Battery", {{"scope", "Device"}, {"capacity", "3"}});
    SupplyState s = readSupplies(r.services.sysfs());
    EXPECT_TRUE(s.batteryFound);
    EXPECT_EQ(s.battery, "battery");
    EXPECT_EQ(s.percent, 57);
    EXPECT_EQ(s.voltageUv, 3712000);
    EXPECT_EQ(s.status, "Discharging");
    EXPECT_FALSE(s.externalPower);
    ASSERT_EQ(s.chargers.size(), 2u);
    r.services.supply("usb", "USB", {{"online", "1"}});
    EXPECT_TRUE(readSupplies(r.services.sysfs()).externalPower);
    // No capacity: charge_now / charge_full.
    Rig r2(makeBatteryModule());
    r2.services.supply("BAT0", "Battery", {{"charge_now", "1500000"}, {"charge_full", "3000000"}, {"status", "Full"}});
    s = readSupplies(r2.services.sysfs());
    EXPECT_EQ(s.percent, 50);
    EXPECT_TRUE(s.externalPower);   // a full battery is on outside power
}

// The charger's own word decides. RK817's driver tells of a pulled cable before it reads the battery's
// new status, so "Charging" stands beside online 0 when the event is handled.
TEST(BatterySupplies, APulledChargerIsOutWhateverTheBatteryStillSays) {
    for (const char* status : {"Charging", "Full"}) {
        Rig r(makeBatteryModule());
        battery(&r, 60, status);
        charger(&r, false);
        EXPECT_FALSE(readSupplies(r.services.sysfs()).externalPower) << status;
        r.services.supply("usb", "USB", {{"online", "1"}});   // another one is in
        EXPECT_TRUE(readSupplies(r.services.sysfs()).externalPower) << status;
    }
    // A charger whose online cannot be read says nothing: the battery's word counts.
    Rig r(makeBatteryModule());
    battery(&r, 60, "Charging");
    r.services.supply("ac", "Mains", {});
    EXPECT_TRUE(readSupplies(r.services.sysfs()).externalPower);
}

TEST(BatteryWarner, OnceAtLowOnceAtCriticalRearmedByPowerOrALevelBackUp) {
    BatteryWarner w;
    EXPECT_EQ(w.update(50, false), 0);
    EXPECT_EQ(w.update(20, false), 20);
    EXPECT_EQ(w.update(19, false), 0);
    EXPECT_EQ(w.update(21, false), 0);   // jitter at the threshold: no second warning
    EXPECT_EQ(w.update(20, false), 0);
    EXPECT_EQ(w.update(10, false), 10);
    EXPECT_EQ(w.update(4, false), 0);
    EXPECT_EQ(w.update(4, true), 0);     // plugged in: re-armed
    EXPECT_EQ(w.update(18, false), 20);
    EXPECT_EQ(w.update(25, false), 0);   // back to 25 %: re-armed
    EXPECT_EQ(w.update(15, false), 20);
    EXPECT_EQ(w.update(-1, false), 0);   // unknown
}

TEST(BatteryNotice, ToastJsonAndGeneration) {
    EXPECT_EQ(noticeJson(7, "battery_low", "19", 4000),
              "{\"v\":1,\"gen\":7,\"kind\":\"notice\",\"key\":\"battery_low\",\"arg\":\"19\",\"duration_ms\":4000}");
    EXPECT_EQ(toastJson(8, "Cursor mode ON", 2000),
              "{\"v\":1,\"gen\":8,\"kind\":\"toast\",\"text\":\"Cursor mode ON\",\"duration_ms\":2000}");
    EXPECT_NE(noticeJson(1, "k", "", 50000).find("\"duration_ms\":10000}"), std::string::npos);   // Nano's range
    EXPECT_NE(noticeJson(1, "k", "", 1).find("\"duration_ms\":500}"), std::string::npos);
    EXPECT_NE(noticeJson(1, "x\"y", "", 1).find("x\\\"y"), std::string::npos);
    EXPECT_EQ(nextToastGen(""), 1);
    EXPECT_EQ(nextToastGen("41"), 42);
    EXPECT_EQ(nextToastGen("41|hide"), 42);
}

TEST(BatteryModule, WarnsAtTwentyAndTenWhileDischarging) {
    Rig r(makeBatteryModule());
    battery(&r, 35, "Discharging");
    charger(&r, false);
    r.start();
    EXPECT_EQ(toast(&r), "");
    battery(&r, 20, "Discharging");
    r.uevent();
    EXPECT_NE(toast(&r).find("\"key\":\"battery_low\",\"arg\":\"20\""), std::string::npos);
    EXPECT_EQ(r.services.store().get("sys.gammaos.prompt.toast"), "1");
    battery(&r, 19, "Discharging");
    r.advance(60000);   // the 60 s read: no second warning
    EXPECT_EQ(r.services.store().get("sys.gammaos.prompt.toast"), "1");
    battery(&r, 10, "Discharging");
    r.advance(60000);   // a driver that sends no uevent: the 60 s read finds it
    EXPECT_NE(toast(&r).find("\"arg\":\"10\""), std::string::npos);
    EXPECT_EQ(r.services.store().get("sys.gammaos.prompt.toast"), "2");
    EXPECT_TRUE(r.services.requests.empty());
}

TEST(BatteryModule, ALowBatteryAtStartWarnsAtOnce) {
    Rig r(makeBatteryModule());
    battery(&r, 12, "Discharging");
    r.start();
    EXPECT_NE(toast(&r).find("\"arg\":\"12\""), std::string::npos);
}

TEST(BatteryModule, OnOutsidePowerNothingIsSaid) {
    Rig r(makeBatteryModule());
    battery(&r, 5, "Charging");
    charger(&r, true);
    r.start();
    r.advance(120000);
    EXPECT_EQ(toast(&r), "");
    EXPECT_TRUE(r.services.requests.empty());
}

TEST(BatteryModule, AnEmptyBatteryPowersOffAfterTheNotice) {
    Rig r(makeBatteryModule());
    battery(&r, 3, "Discharging");
    r.start();
    battery(&r, 0, "Discharging");
    r.uevent();
    EXPECT_TRUE(r.services.requests.empty());
    r.advance(9999);
    EXPECT_TRUE(r.services.requests.empty());   // read again at 10 s first
    r.advance(1);
    EXPECT_NE(toast(&r).find("\"arg\":\"0\""), std::string::npos);
    EXPECT_TRUE(r.services.requests.empty());   // the notice shows for 3 s
    r.advance(3000);
    ASSERT_EQ(r.services.requests.size(), 1u);
    EXPECT_EQ(r.services.requests[0], "poweroff");
    r.advance(120000);
    EXPECT_EQ(r.services.requests.size(), 1u);   // once
}

TEST(BatteryModule, AReadingThatRecoversIsNotEmpty) {
    Rig r(makeBatteryModule());
    battery(&r, 0, "Discharging");
    r.start();
    battery(&r, 4, "Discharging");   // the gauge settled
    r.advance(20000);
    EXPECT_TRUE(r.services.requests.empty());
    EXPECT_TRUE(r.services.logged("not empty after all"));
}

// Power tapped while the notice shows. The timers stand still in the sleep; RK817's driver puts the
// drifted level right at the wake, and the rest of the 3 s runs out after it.
TEST(BatteryModule, ALevelPutRightInASleepDuringTheNoticeIsNotEmpty) {
    Rig r(makeBatteryModule());
    battery(&r, 0, "Discharging");
    r.start();
    r.advance(11000);   // confirmed at 10 s; power-off due at 13 s
    EXPECT_TRUE(r.services.logged("powering off in 3 s"));
    battery(&r, 12, "Discharging");
    r.sleepSteps(SleepPhase::PostWake);
    r.advance(5000);
    EXPECT_TRUE(r.services.requests.empty());
    EXPECT_TRUE(r.services.logged("not empty after all"));
    // Empty later: the 10 s and the notice's 3 s from the start, then the power-off.
    battery(&r, 0, "Discharging");
    r.uevent();
    r.advance(12999);
    EXPECT_TRUE(r.services.requests.empty());
    r.advance(1);
    ASSERT_EQ(r.services.requests.size(), 1u);
    EXPECT_EQ(r.services.requests[0], "poweroff");
}

TEST(BatteryModule, ABatteryStillEmptyAfterASleepDuringTheNoticePowersOff) {
    Rig r(makeBatteryModule());
    battery(&r, 0, "Discharging");
    r.start();
    r.advance(11000);
    r.sleepSteps(SleepPhase::PostWake);
    r.advance(1999);
    EXPECT_TRUE(r.services.requests.empty());
    r.advance(1);
    ASSERT_EQ(r.services.requests.size(), 1u);
    EXPECT_EQ(r.services.requests[0], "poweroff");
}

TEST(BatteryModule, OutsidePowerStopsTheEmptyShutdown) {
    Rig r(makeBatteryModule());
    battery(&r, 0, "Discharging");
    r.start();
    r.advance(10000);   // confirmed: the notice; power-off in 3 s
    charger(&r, true);
    r.uevent();
    r.advance(10000);
    EXPECT_TRUE(r.services.requests.empty());
    EXPECT_TRUE(r.services.logged("outside power came"));
}

// An RG ARC in a game on a computer's port: the charger is online, yet RK817's driver says "Discharging"
// (the battery's current is under 0) and the level reaches 0 %. The game is closed in order.
TEST(BatteryModule, AChargerTooWeakForTheGameStillPowersOffWhenEmpty) {
    Rig r(makeBatteryModule());
    battery(&r, 3, "Discharging");
    charger(&r, true);
    r.start();
    r.advance(60000);
    EXPECT_EQ(toast(&r), "");   // plugged in: no low-battery warning, as on Android
    battery(&r, 0, "Discharging");
    r.uevent();
    r.advance(10000);
    EXPECT_NE(toast(&r).find("\"arg\":\"0\""), std::string::npos);
    r.uevent();   // another read of the same: the power-off stays
    r.advance(3000);
    ASSERT_EQ(r.services.requests.size(), 1u);
    EXPECT_EQ(r.services.requests[0], "poweroff");
}

// 0 % on a charger that does charge it, or holds it: nothing to do.
TEST(BatteryModule, AnEmptyBatteryThatChargesStaysOn) {
    for (const char* status : {"Charging", "Not charging"}) {
        Rig r(makeBatteryModule());
        battery(&r, 0, status);
        charger(&r, true);
        r.start();
        r.advance(120000);
        EXPECT_TRUE(r.services.requests.empty()) << status;
        EXPECT_EQ(toast(&r), "") << status;
    }
}

// A battery that charges is never powered off or warned about, not even beside a charger that says
// offline: after an unplug the status is a few seconds old, and the next read finds it gone.
TEST(BatteryModule, ABatteryThatChargesIsNotEmptyBesideAnOfflineCharger) {
    Rig r(makeBatteryModule());
    battery(&r, 0, "Charging");
    charger(&r, false);
    r.start();
    r.advance(30000);
    EXPECT_TRUE(r.services.requests.empty());
    EXPECT_EQ(toast(&r), "");
    battery(&r, 0, "Discharging");   // the cable is out indeed: the 60 s read
    r.advance(30000 + 10000 + 3000);
    ASSERT_EQ(r.services.requests.size(), 1u);
    EXPECT_EQ(r.services.requests[0], "poweroff");
}

// Plugged in during the notice. RK817's driver still says "Discharging" for up to 8 s: the 10 s start
// again, and by then the battery charges.
TEST(BatteryModule, APlugInWhoseStatusComesLateStopsTheEmptyShutdown) {
    Rig r(makeBatteryModule());
    battery(&r, 0, "Discharging");
    charger(&r, false);
    r.start();
    r.advance(12000);   // confirmed at 10 s; power-off due at 13 s
    charger(&r, true);
    r.uevent();
    EXPECT_TRUE(r.services.logged("outside power came"));
    r.advance(8000);
    battery(&r, 0, "Charging");
    r.uevent();
    r.advance(120000);
    EXPECT_TRUE(r.services.requests.empty());
}

TEST(BatteryModule, UnderShutdownMvIsEmpty) {
    Rig r(makeBatteryModule(), "{\"power\": {\"shutdown_mv\": 3400}}");
    battery(&r, 6, "Discharging", "3390000");
    r.start();
    r.advance(13000);
    ASSERT_EQ(r.services.requests.size(), 1u);
    EXPECT_EQ(r.services.requests[0], "poweroff");
    // Without the field the voltage alone is no reason.
    Rig r2(makeBatteryModule());
    battery(&r2, 6, "Discharging", "3390000");
    r2.start();
    r2.advance(13000);
    EXPECT_TRUE(r2.services.requests.empty());
    EXPECT_TRUE(batteryEmpty(readSupplies(r.services.sysfs()), 3400));
    EXPECT_FALSE(batteryEmpty(readSupplies(r.services.sysfs()), 0));
}

TEST(BatteryModule, NoBatteryNoWork) {
    Rig r(makeBatteryModule());
    charger(&r, true);
    r.start();
    r.advance(200000);
    EXPECT_EQ(toast(&r), "");
    EXPECT_TRUE(r.services.requests.empty());
}
