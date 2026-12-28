// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PlugWake (modules/PlugWake.h; OWNER_DECISIONS_43 fix-plugwake-1/2) with a fake clock: the rule (the
// 20 s window, the first plug-in since boot, no wake on unplug at 95 % or more, the 10 s check of an
// unplug with the screen off, a blip, fix-review2-3's full source back within 5 minutes), and the
// module over a sleep: the charger made a wakeup source and put back, a plug change while asleep
// lighting the screen or keeping the wake dark, the unplug check holding a doze, a wake for
// something else or with no wakeup_active_count to tell, Power pressed with a plug change, a blip that is
// over before the wake, plug changes while dozing, and a screen lit during the check.
#include <memory>
#include <string>

#include "gtest/gtest.h"
#include "modules/PlugWake.h"
#include "session_power_fakes.h"

using namespace thimsy;
using namespace thimsy::session;
using power_test::Rig;

TEST(PlugWakeRule, APlugInWakesAfterTwentySecondsOutOrTheFirstTime) {
    PlugWakeRule r;
    r.start(false, 0);
    EXPECT_EQ(r.change(true, 5000, true, 50), PlugVerdict::Wake);   // the first since boot
    EXPECT_EQ(r.change(false, 40000, false, 50), PlugVerdict::None);   // screen on: nothing
    EXPECT_EQ(r.change(true, 50000, true, 50), PlugVerdict::StayOff);  // out 10 s
    EXPECT_EQ(r.change(false, 80000, false, 50), PlugVerdict::None);
    EXPECT_EQ(r.change(true, 100000, true, 50), PlugVerdict::Wake);    // out 20 s
    EXPECT_EQ(r.change(true, 100500, true, 50), PlugVerdict::None);    // no change
    EXPECT_STREQ(toString(PlugVerdict::CheckLater), "check later");
}

TEST(PlugWakeRule, BootedOnPowerTheNextPlugInIsNotTheFirst) {
    PlugWakeRule r;
    r.start(true, 0);
    EXPECT_EQ(r.change(false, 1000, false, 50), PlugVerdict::None);
    EXPECT_EQ(r.change(true, 3000, true, 50), PlugVerdict::StayOff);
}

TEST(PlugWakeRule, AnUnplugIsCheckedTenSecondsLater) {
    PlugWakeRule r;
    r.start(true, 0);
    EXPECT_EQ(r.change(false, 30000, true, 60), PlugVerdict::CheckLater);
    EXPECT_TRUE(r.checkPending());
    EXPECT_EQ(r.checkAt(), 40000);
    EXPECT_EQ(r.check(false, 39999), PlugVerdict::None);
    EXPECT_EQ(r.check(false, 40000), PlugVerdict::Wake);
    EXPECT_FALSE(r.checkPending());
    EXPECT_EQ(r.check(false, 50000), PlugVerdict::None);
}

TEST(PlugWakeRule, ABlipNeverWakes) {
    PlugWakeRule r;
    r.start(true, 0);
    EXPECT_EQ(r.change(false, 30000, true, 60), PlugVerdict::CheckLater);
    EXPECT_EQ(r.change(true, 34000, true, 60), PlugVerdict::StayOff);   // back within 10 s
    EXPECT_FALSE(r.checkPending());
    EXPECT_EQ(r.checkAt(), kNever);
}

TEST(PlugWakeRule, ACancelledCheckNeverWakesAndTheNextUnplugIsCheckedAgain) {
    PlugWakeRule r;
    r.start(true, 0);
    EXPECT_EQ(r.change(false, 30000, true, 60), PlugVerdict::CheckLater);
    r.cancelCheck();
    EXPECT_FALSE(r.checkPending());
    EXPECT_EQ(r.checkAt(), kNever);
    EXPECT_EQ(r.check(false, 40000), PlugVerdict::None);
    EXPECT_EQ(r.change(true, 60000, true, 60), PlugVerdict::Wake);   // out 30 s: the window still counts
    EXPECT_EQ(r.change(false, 90000, true, 60), PlugVerdict::CheckLater);
    EXPECT_EQ(r.check(false, 100000), PlugVerdict::Wake);
}

TEST(PlugWakeRule, NoUnplugWakeAtNinetyFiveOrInsideTheWindow) {
    PlugWakeRule r;
    r.start(true, 0);
    EXPECT_EQ(r.change(false, 30000, true, 95), PlugVerdict::StayOff);
    EXPECT_EQ(r.change(true, 60000, true, 95), PlugVerdict::Wake);   // the plug-in after it still wakes
    EXPECT_EQ(r.change(false, 70000, true, 40), PlugVerdict::StayOff);   // in only 10 s
    EXPECT_FALSE(r.checkPending());
}

// fix-review2-3: a power bank or dock that switches itself off at a full battery's small current for
// longer than the window, then on again: one wake for the plug-in, none for its returns within 5 min.
TEST(PlugWakeRule, AFullSourceBackWithinFiveMinutesDoesNotWakeAgain) {
    EXPECT_EQ(PlugWakeConfig().fullReplugMs, 300000);
    const Ms offs[] = {20000, 60000, 299999};
    for (Ms off : offs) {
        PlugWakeRule r;
        r.start(false, 0);
        Ms t = 10000;
        EXPECT_EQ(r.change(true, t, true, 90), PlugVerdict::Wake);   // plugged in at 90 %
        for (int i = 0; i < 5; i++) {
            t += 600000;   // charged to full, then the source switches off
            EXPECT_EQ(r.change(false, t, true, 100), PlugVerdict::StayOff);
            t += off;
            EXPECT_EQ(r.change(true, t, true, 100), PlugVerdict::StayOff) << "off " << off << " ms, " << i;
        }
    }
}

TEST(PlugWakeRule, AFullReplugStillWakesOutFiveMinutesBelowFullOrWithNoPlugInWakeYet) {
    // Out 5 minutes or more.
    PlugWakeRule a;
    a.start(false, 0);
    EXPECT_EQ(a.change(true, 1000, true, 100), PlugVerdict::Wake);
    EXPECT_EQ(a.change(false, 600000, true, 100), PlugVerdict::StayOff);
    EXPECT_EQ(a.change(true, 900000, true, 100), PlugVerdict::Wake);
    // Unplugged below full.
    PlugWakeRule b;
    b.start(false, 0);
    EXPECT_EQ(b.change(true, 1000, true, 90), PlugVerdict::Wake);
    EXPECT_EQ(b.change(false, 600000, true, 94), PlugVerdict::CheckLater);
    EXPECT_EQ(b.change(true, 660000, true, 95), PlugVerdict::Wake);
    // Below full at the plug-in.
    PlugWakeRule c;
    c.start(false, 0);
    EXPECT_EQ(c.change(true, 1000, true, 100), PlugVerdict::Wake);
    EXPECT_EQ(c.change(false, 600000, true, 100), PlugVerdict::StayOff);
    EXPECT_EQ(c.change(true, 660000, true, 94), PlugVerdict::Wake);
    // Booted on power: no plug-in woke the screen yet, so the first full replug still does.
    PlugWakeRule d;
    d.start(true, 0);
    EXPECT_EQ(d.change(false, 600000, true, 100), PlugVerdict::StayOff);
    EXPECT_EQ(d.change(true, 660000, true, 100), PlugVerdict::Wake);
    // fullReplugMs 0 turns the rule off.
    PlugWakeConfig off;
    off.fullReplugMs = 0;
    PlugWakeRule e(off);
    e.start(false, 0);
    EXPECT_EQ(e.change(true, 1000, true, 100), PlugVerdict::Wake);
    EXPECT_EQ(e.change(false, 600000, true, 100), PlugVerdict::StayOff);
    EXPECT_EQ(e.change(true, 660000, true, 100), PlugVerdict::Wake);
}

TEST(PlugWakeRule, APlugInWithTheScreenOnCountsForTheFullReplug) {
    PlugWakeRule r;
    r.start(false, 0);
    EXPECT_EQ(r.change(true, 1000, false, 100), PlugVerdict::None);   // the screen on: nothing to do
    EXPECT_EQ(r.change(false, 600000, true, 100), PlugVerdict::StayOff);
    EXPECT_EQ(r.change(true, 660000, true, 100), PlugVerdict::StayOff);
}

namespace {

void setup(Rig* r, bool online, int percent, const std::string& count = "3") {
    r->services.supply("battery", "Battery", {{"capacity", std::to_string(percent)}, {"status", online ? "Charging" : "Discharging"}});
    r->services.supply("ac", "Mains", {{"online", online ? "1" : "0"}});
    r->services.write("/sys/class/power_supply/ac/device/power/wakeup", "disabled\n");
    r->services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", count + "\n");
    // The kernel's other count, which stands still for a suspend the session asks for.
    r->services.write("/sys/class/power_supply/ac/device/power/wakeup_count", "0\n");
}

void power(Rig* r, bool online) {
    r->services.supply("ac", "Mains", {{"online", online ? "1" : "0"}});
    r->services.supply("battery", "Battery", {{"status", online ? "Charging" : "Discharging"}});
}

// A sysfs file's first line, as the module reads it.
std::string line(Rig* r, const std::string& abs) {
    std::string t = r->services.read(abs);
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r')) t.pop_back();
    return t;
}

std::string wakeupNode(Rig* r) { return line(r, "/sys/class/power_supply/ac/device/power/wakeup"); }

}  // namespace

TEST(PlugWakeModule, TheChargerIsAWakeupSourceOnlyWhileAsleep) {
    Rig r(makePlugWakeModule());
    setup(&r, false, 50);
    r.start();
    r.sleepSteps(SleepPhase::PreSuspend);
    EXPECT_EQ(wakeupNode(&r), "enabled");
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_EQ(wakeupNode(&r), "disabled");
    EXPECT_TRUE(r.services.keptOff.empty());
}

TEST(PlugWakeModule, APlugInWhileAsleepLightsTheScreen) {
    Rig r(makePlugWakeModule());
    setup(&r, false, 50);
    r.start();
    r.services.clock += 60000;
    r.sleepSteps(SleepPhase::PreSuspend);
    power(&r, true);
    r.services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", "4\n");   // the charger woke it
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_TRUE(r.services.keptOff.empty());   // the wake lights it as usual
    EXPECT_TRUE(r.services.logged("plug-in: the screen comes on"));
    r.uevent();   // the change's own uevent, after the wake: already handled
    EXPECT_TRUE(r.services.wakes.empty());
}

TEST(PlugWakeModule, AnUnplugInsideTheWindowKeepsTheWakeDark) {
    Rig r(makePlugWakeModule());
    setup(&r, false, 50);
    r.start();
    power(&r, true);
    r.uevent();             // plugged in while awake
    r.services.clock += 5000;
    r.sleepSteps(SleepPhase::PreSuspend);
    power(&r, false);       // pulled 5 s after: inside the window
    r.services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", "4\n");
    r.sleepSteps(SleepPhase::PostWake);
    ASSERT_EQ(r.services.keptOff.size(), 1u);
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(PlugWakeModule, AFullBatteryUnplugKeepsTheWakeDark) {
    Rig r(makePlugWakeModule());
    setup(&r, true, 98);
    r.start();
    r.services.clock += 600000;
    r.sleepSteps(SleepPhase::PreSuspend);
    power(&r, false);
    r.services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", "4\n");
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_EQ(r.services.keptOff.size(), 1u);
    EXPECT_TRUE(r.services.wakes.empty());
}

TEST(PlugWakeModule, AnUnplugIsCheckedInADozeAndWakesIfThePowerStaysOut) {
    Rig r(makePlugWakeModule());
    setup(&r, true, 60);
    r.start();
    r.services.clock += 600000;
    r.sleepSteps(SleepPhase::PreSuspend);
    power(&r, false);
    r.services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", "4\n");
    r.sleepSteps(SleepPhase::PostWake);
    ASSERT_EQ(r.services.keptOff.size(), 1u);
    EXPECT_EQ(r.host->dozeReason(), "PlugWake: an unplug is being checked");
    r.setKey("sys.thimsy.power.state", "sleeping");   // the session dozes
    r.advance(9999);
    EXPECT_TRUE(r.services.wakes.empty());
    r.advance(1);
    ASSERT_EQ(r.services.wakes.size(), 1u);
    EXPECT_EQ(r.host->dozeReason(), "");
}

// The cable pulled in a doze, Power tapped to look at the screen, and tapped again to sleep, all within
// the 10 s: the unplug was seen, so nothing lights the screen against the second tap.
TEST(PlugWakeModule, AScreenLitDuringTheCheckEndsIt) {
    Rig r(makePlugWakeModule());
    setup(&r, true, 60);
    r.start();
    r.setKey("sys.thimsy.power.state", "sleeping");
    r.services.clock += 600000;
    power(&r, false);
    r.uevent();
    EXPECT_EQ(r.host->dozeReason(), "PlugWake: an unplug is being checked");
    r.advance(3000);
    const int changes = r.services.dozeChanges;
    r.setKey("sys.thimsy.power.state", "awake");
    EXPECT_EQ(r.host->dozeReason(), "");   // the second tap suspends at once
    EXPECT_GT(r.services.dozeChanges, changes);
    r.advance(2000);
    r.setKey("sys.thimsy.power.state", "sleeping");
    r.advance(20000);
    EXPECT_TRUE(r.services.wakes.empty());
}

// The dark wake that began the check says "awake" as well before the device dozes: nobody saw that.
TEST(PlugWakeModule, AWakeKeptDarkDoesNotEndTheCheck) {
    Rig r(makePlugWakeModule());
    setup(&r, true, 60);
    r.start();
    r.services.clock += 600000;
    r.setKey("sys.thimsy.power.state", "sleeping");
    r.sleepSteps(SleepPhase::PreSuspend);
    power(&r, false);
    r.services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", "4\n");
    r.sleepSteps(SleepPhase::PostWake);
    ASSERT_TRUE(r.services.screenKeptOff());
    r.setKey("sys.thimsy.power.state", "awake");
    EXPECT_EQ(r.host->dozeReason(), "PlugWake: an unplug is being checked");
    r.setKey("sys.thimsy.power.state", "sleeping");
    r.advance(10000);
    EXPECT_EQ(r.services.wakes.size(), 1u);
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(PlugWakeModule, AnUnplugBlipEndsTheDozeWithoutWaking) {
    Rig r(makePlugWakeModule());
    setup(&r, true, 60);
    r.start();
    r.services.clock += 600000;
    r.sleepSteps(SleepPhase::PreSuspend);
    power(&r, false);
    r.services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", "4\n");
    r.sleepSteps(SleepPhase::PostWake);
    r.setKey("sys.thimsy.power.state", "sleeping");
    const int changes = r.services.dozeChanges;
    r.advance(3000);
    power(&r, true);   // back within 10 s
    r.uevent();
    EXPECT_EQ(r.host->dozeReason(), "");
    EXPECT_GT(r.services.dozeChanges, changes);   // the session hears the doze is free
    r.advance(20000);
    EXPECT_TRUE(r.services.wakes.empty());
}

TEST(PlugWakeModule, AWakeForSomethingElseIsLitAsUsual) {
    Rig r(makePlugWakeModule());
    setup(&r, true, 60);
    r.start();
    r.services.clock += 5000;
    r.sleepSteps(SleepPhase::PreSuspend);
    power(&r, false);   // unplugged while asleep, but the power key woke it: the count did not move
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_TRUE(r.services.keptOff.empty());
    EXPECT_TRUE(r.services.logged("woke for something else"));
}

// The cable pulled and Power pressed before the device was up: both counts rose, and the player who
// pressed gets the screen, at a full battery too.
TEST(PlugWakeModule, PowerPressedWithTheUnplugLightsTheScreen) {
    Rig r(makePlugWakeModule());
    setup(&r, true, 98);
    r.start();
    r.services.clock += 600000;
    r.sleepSteps(SleepPhase::PreSuspend);
    power(&r, false);
    r.services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", "4\n");
    r.services.pressed = true;
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_TRUE(r.services.keptOff.empty());
    EXPECT_TRUE(r.services.logged("Power was pressed too"));
    EXPECT_EQ(r.host->dozeReason(), "");
}

// A power bank that switches off and on again, faster than the device wakes: the power reads as before,
// and only the count tells what woke it.
TEST(PlugWakeModule, ABlipOverBeforeTheWakeKeepsItDark) {
    Rig r(makePlugWakeModule());
    setup(&r, true, 60);
    r.start();
    r.services.clock += 600000;
    r.sleepSteps(SleepPhase::PreSuspend);
    r.services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", "4\n");
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_EQ(r.services.keptOff.size(), 1u);
    EXPECT_EQ(r.host->dozeReason(), "");   // it sleeps again at once
    r.advance(20000);
    EXPECT_TRUE(r.services.wakes.empty());
}

TEST(PlugWakeModule, ABlipWithPowerPressedLightsTheScreen) {
    Rig r(makePlugWakeModule());
    setup(&r, true, 60);
    r.start();
    r.services.clock += 600000;
    r.sleepSteps(SleepPhase::PreSuspend);
    r.services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", "4\n");
    r.services.pressed = true;
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_TRUE(r.services.keptOff.empty());
}

// On battery before and after: a cable put in and pulled out again. No rule keeps that dark.
TEST(PlugWakeModule, ACablePutInAndPulledBeforeTheWakeLightsTheScreen) {
    Rig r(makePlugWakeModule());
    setup(&r, false, 60);
    r.start();
    r.services.clock += 600000;
    r.sleepSteps(SleepPhase::PreSuspend);
    r.services.write("/sys/class/power_supply/ac/device/power/wakeup_active_count", "4\n");
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_TRUE(r.services.keptOff.empty());
}

// RK817's driver tells of the pulled cable before it reads the battery's new status: "Charging" stands
// beside online 0, and no second event follows.
TEST(PlugWakeModule, AnUnplugWhileDozingIsSeenBesideAStaleStatus) {
    Rig r(makePlugWakeModule());
    setup(&r, true, 60);
    r.start();
    r.setKey("sys.thimsy.power.state", "sleeping");
    r.services.clock += 600000;
    r.services.supply("ac", "Mains", {{"online", "0"}});
    r.uevent();
    EXPECT_EQ(r.host->dozeReason(), "PlugWake: an unplug is being checked");
}

// No wakeup_active_count to read (device.json names a node without one): the charger cannot be told from
// the power key, so the wake lights as usual. A plug change while asleep never keeps it dark then.
TEST(PlugWakeModule, NoWakeupCountLightsTheWake) {
    Rig r(makePlugWakeModule(), "{\"power\": {\"charger_wakeup\": [\"/sys/devices/platform/charger/power/wakeup\"]}}");
    setup(&r, true, 98);
    r.services.write("/sys/devices/platform/charger/power/wakeup", "disabled\n");
    r.start();
    r.services.clock += 600000;
    r.sleepSteps(SleepPhase::PreSuspend);
    power(&r, false);   // unplugged while asleep at 98 %; later the power key wakes it
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_TRUE(r.services.keptOff.empty());
    EXPECT_TRUE(r.services.logged("no wakeup_active_count tells"));
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(PlugWakeModule, WhileDozingAPlugInWakesTheScreen) {
    Rig r(makePlugWakeModule());
    setup(&r, false, 50);
    r.start();
    r.setKey("sys.thimsy.power.state", "sleeping");   // a doze (the scraper runs)
    r.services.clock += 30000;
    power(&r, true);
    r.uevent();
    ASSERT_EQ(r.services.wakes.size(), 1u);
    // Awake: plug changes do nothing.
    r.setKey("sys.thimsy.power.state", "awake");
    r.services.clock += 30000;
    power(&r, false);
    r.uevent();
    r.advance(20000);
    EXPECT_EQ(r.services.wakes.size(), 1u);
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(PlugWakeModule, OffInDeviceJsonDoesNothing) {
    Rig r(makePlugWakeModule(), "{\"power\": {\"plug_wake\": false}}");
    setup(&r, false, 50);
    r.start();
    r.sleepSteps(SleepPhase::PreSuspend);
    EXPECT_EQ(wakeupNode(&r), "disabled");
    power(&r, true);
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_TRUE(r.services.keptOff.empty());
}

TEST(PlugWakeModule, DeviceJsonNamesTheNodes) {
    Rig r(makePlugWakeModule(), "{\"power\": {\"charger_wakeup\": [\"/sys/devices/platform/charger/power/wakeup\"]}}");
    setup(&r, false, 50);
    r.services.write("/sys/devices/platform/charger/power/wakeup", "disabled\n");
    r.start();
    r.sleepSteps(SleepPhase::PreSuspend);
    EXPECT_EQ(line(&r, "/sys/devices/platform/charger/power/wakeup"), "enabled");
    EXPECT_EQ(wakeupNode(&r), "disabled");   // not named: left alone
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_EQ(line(&r, "/sys/devices/platform/charger/power/wakeup"), "disabled");
}
