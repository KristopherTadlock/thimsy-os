// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The charge screen's rules (core/Charge.h) with a clock the test moves: the screen's time on, the
// 2 s Power hold, the 10 s unplug, the "?" that gives way once to the level, the reads, suspend.
#include <string>

#include "core/Charge.h"
#include "gtest/gtest.h"

using namespace thimsy::charge;

namespace {

Reading charging(int percent) {
    Reading r;
    r.batteryFound = true;
    r.percent = percent;
    r.status = "Charging";
    r.online = true;
    return r;
}

Reading unplugged(int percent) {
    Reading r = charging(percent);
    r.status = "Discharging";
    r.online = false;
    return r;
}

// Moves the clock to `until`, ticking at each deadline; a reading asked for is `r`. Returns the last
// output with an exit, or the last one.
Output runTo(ChargeCore& c, Ms from, Ms until, const Reading& r) {
    Output last;
    Ms now = from;
    for (int guard = 0; guard < 10000; ++guard) {
        const Ms d = c.nextDeadline();
        if (d == kNever || d > until) break;
        now = d < now ? now : d;
        Output o = c.tick(now);
        if (o.readSupplies) o = c.supply(now, r);
        last = o;
        if (o.exit != Exit::None) return o;
    }
    return last;
}

}  // namespace

TEST(Charge, TheScreenComesOnAtTheStartAndGoesOffAfterItsTime) {
    ChargeCore c;
    Output o = c.start(1000, charging(57));
    EXPECT_TRUE(o.screenChanged);
    EXPECT_TRUE(o.screenOn);
    EXPECT_TRUE(o.redraw);
    EXPECT_EQ(c.nextDeadline(), 1000 + c.config().screenOnMs);
    o = c.tick(1000 + c.config().screenOnMs - 1);
    EXPECT_FALSE(o.screenChanged);
    o = c.tick(1000 + c.config().screenOnMs);
    EXPECT_TRUE(o.screenChanged);
    EXPECT_FALSE(o.screenOn);
    EXPECT_FALSE(c.screenOn());
    // Then only the 30 s read is left.
    EXPECT_EQ(c.nextDeadline(), 1000 + c.config().pollMs);
}

TEST(Charge, AShortPressLightsTheScreenAgain) {
    ChargeCore c;
    c.start(0, charging(40));
    c.tick(8000);
    ASSERT_FALSE(c.screenOn());
    Output o = c.powerKey(20000, true);
    EXPECT_TRUE(o.screenChanged);
    EXPECT_TRUE(o.screenOn);
    o = c.powerKey(20300, false);
    EXPECT_EQ(o.exit, Exit::None);
    EXPECT_TRUE(c.screenOn());
    // Its time runs from the release.
    EXPECT_FALSE(c.tick(20300 + 7999).screenChanged);
    EXPECT_TRUE(c.tick(20300 + 8000).screenChanged);
    EXPECT_EQ(c.exited(), Exit::None);
}

TEST(Charge, PowerHeldTwoSecondsBoots) {
    ChargeCore c;
    c.start(0, charging(80));
    c.powerKey(5000, true);
    EXPECT_EQ(c.nextDeadline(), 7000);
    EXPECT_EQ(c.tick(6999).exit, Exit::None);
    EXPECT_EQ(c.tick(7000).exit, Exit::Boot);
    EXPECT_EQ(c.exited(), Exit::Boot);
    // Nothing more after the end.
    EXPECT_EQ(c.nextDeadline(), kNever);
    EXPECT_EQ(c.powerKey(7100, false).exit, Exit::None);
}

// Power went down while the system came up: main.cpp passes the press on right after the start.
TEST(Charge, PowerAlreadyHeldAtTheStartBootsTwoSecondsLater) {
    ChargeCore c;
    c.start(3000, charging(80));
    c.powerKey(3000, true);
    EXPECT_EQ(runTo(c, 3000, 4999, charging(80)).exit, Exit::None);
    EXPECT_EQ(runTo(c, 4999, 5000, charging(80)).exit, Exit::Boot);

    // Let go in time: a tap, no boot.
    ChargeCore tap;
    tap.start(3000, charging(80));
    tap.powerKey(3000, true);
    tap.powerKey(4500, false);
    EXPECT_EQ(runTo(tap, 4500, 60000, charging(80)).exit, Exit::None);
}

// The hold that shut the device down goes on into the charge screen. The kernel shows no press for it
// (io/Keys.h), only its release: it never boots, and a new press needs its own two seconds.
TEST(Charge, TheHoldThatShutTheDeviceDownDoesNotBootIt) {
    ChargeCore c;
    c.start(0, charging(80));
    EXPECT_EQ(runTo(c, 0, 5000, charging(80)).exit, Exit::None);
    c.powerKey(5000, false);
    EXPECT_EQ(runTo(c, 5000, 6000, charging(80)).exit, Exit::None);
    c.powerKey(6000, true);
    EXPECT_EQ(runTo(c, 6000, 7999, charging(80)).exit, Exit::None);
    EXPECT_EQ(runTo(c, 7999, 8000, charging(80)).exit, Exit::Boot);
}

TEST(Charge, AReleaseBeforeTwoSecondsDoesNotBoot) {
    ChargeCore c;
    c.start(0, charging(80));
    c.powerKey(5000, true);
    c.powerKey(6900, false);
    EXPECT_EQ(c.tick(7000).exit, Exit::None);
    // A second press starts its own two seconds; a press repeated without a release does not.
    c.powerKey(10000, true);
    c.powerKey(11000, true);
    EXPECT_EQ(c.tick(11999).exit, Exit::None);
    EXPECT_EQ(c.tick(12000).exit, Exit::Boot);
}

TEST(Charge, AReleaseWithoutItsPressIsIgnored) {
    ChargeCore c;
    c.start(0, charging(80));
    Output o = c.powerKey(100, false);
    EXPECT_FALSE(o.screenChanged);
    EXPECT_FALSE(c.keyDown());
}

TEST(Charge, TheChargerOutTenSecondsPowersOff) {
    ChargeCore c;
    c.start(0, charging(60));
    c.tick(8000);   // screen off
    Output o = c.supply(20000, unplugged(60));
    EXPECT_TRUE(o.screenChanged);   // the unplug shows
    EXPECT_TRUE(o.screenOn);
    EXPECT_EQ(o.exit, Exit::None);
    o = runTo(c, 20000, 29999, unplugged(60));
    EXPECT_EQ(o.exit, Exit::None);
    o = runTo(c, 29999, 30000, unplugged(60));
    EXPECT_EQ(o.exit, Exit::PowerOff);
}

TEST(Charge, ThePlugBackInTimeKeepsCharging) {
    ChargeCore c;
    c.start(0, charging(60));
    c.supply(20000, unplugged(60));
    Output o = c.supply(25000, charging(60));
    EXPECT_TRUE(o.screenOn);
    EXPECT_EQ(runTo(c, 25000, 100000, charging(60)).exit, Exit::None);
    EXPECT_EQ(c.exited(), Exit::None);
}

TEST(Charge, StartedWithoutTheChargerPowersOffTenSecondsLater) {
    ChargeCore c;
    c.start(0, unplugged(30));
    EXPECT_EQ(runTo(c, 0, 9999, unplugged(30)).exit, Exit::None);
    EXPECT_EQ(runTo(c, 9999, 10000, unplugged(30)).exit, Exit::PowerOff);
}

TEST(Charge, TheUnplugDeadlineReadsTheSuppliesFirst) {
    ChargeCore c;
    c.start(0, charging(60));
    c.supply(1000, unplugged(60));
    Output o = c.tick(11000);
    EXPECT_TRUE(o.readSupplies);
    EXPECT_EQ(o.exit, Exit::None);
    // The uevent of the plug-in was missed, but the read sees the charger: no power-off.
    o = c.supply(11000, charging(60));
    EXPECT_EQ(o.exit, Exit::None);
    EXPECT_EQ(c.exited(), Exit::None);
}

TEST(Charge, TheBatteryFoundLateReplacesTheQuestionMarkOnce) {
    ChargeCore c;
    Reading none;
    none.online = true;   // the charger's supply, no battery yet
    c.start(0, none);
    // Read every second while the battery is not found.
    EXPECT_EQ(c.nextDeadline(), 1000);
    c.tick(8000);   // the screen goes off
    ASSERT_FALSE(c.screenOn());
    Output o = c.supply(9000, charging(33));
    EXPECT_TRUE(o.screenChanged);
    EXPECT_TRUE(o.screenOn);
    c.tick(17000);
    ASSERT_FALSE(c.screenOn());
    // A read that fails now and then must not light it each time it recovers.
    Reading flaky = charging(33);
    flaky.percent = -1;
    EXPECT_FALSE(c.supply(18000, flaky).screenChanged);
    EXPECT_FALSE(c.supply(19000, charging(33)).screenChanged);
    EXPECT_FALSE(c.screenOn());
    // Found: back to the 30 s read.
    EXPECT_EQ(c.nextDeadline(), 19000 + c.config().pollMs);
}

TEST(Charge, TheFastReadStopsAfterAMinute) {
    ChargeCore c;
    Reading none;
    none.online = true;
    c.start(0, none);
    runTo(c, 0, 60000, none);
    EXPECT_EQ(c.nextDeadline(), 60000 + c.config().pollMs);
}

TEST(Charge, ALevelChangeRedrawsOnlyWhileTheScreenIsOn) {
    ChargeCore c;
    c.start(0, charging(50));
    Output o = c.supply(1000, charging(51));
    EXPECT_TRUE(o.redraw);
    EXPECT_FALSE(o.screenChanged);
    o = c.supply(1500, charging(51));
    EXPECT_FALSE(o.redraw);
    c.tick(9000);
    o = c.supply(10000, charging(52));
    EXPECT_FALSE(o.redraw);
    EXPECT_FALSE(o.screenChanged);
    EXPECT_EQ(c.reading().percent, 52);
}

TEST(Charge, TheReadEveryThirtySeconds) {
    ChargeCore c;
    c.start(0, charging(50));
    c.tick(8000);
    EXPECT_FALSE(c.tick(29999).readSupplies);
    EXPECT_TRUE(c.tick(30000).readSupplies);
    EXPECT_EQ(c.nextDeadline(), 60000);
    // A uevent's read moves the next one.
    c.supply(45000, charging(51));
    EXPECT_EQ(c.nextDeadline(), 75000);
}

TEST(Charge, SuspendOnlyWhenAskedWithTheScreenOffAndOnPower) {
    ChargeCore off;
    off.start(0, charging(50));
    off.tick(8000);
    EXPECT_FALSE(off.shouldSuspend());

    ChargeConfig cfg;
    cfg.suspend = true;
    ChargeCore c(cfg);
    c.start(0, charging(50));
    EXPECT_FALSE(c.shouldSuspend());   // the screen is on
    c.tick(8000);
    EXPECT_TRUE(c.shouldSuspend());
    c.powerKey(9000, true);
    EXPECT_FALSE(c.shouldSuspend());
    c.powerKey(9100, false);
    c.tick(17100);
    EXPECT_TRUE(c.shouldSuspend());
    c.supply(20000, unplugged(50));
    EXPECT_FALSE(c.shouldSuspend());   // the unplug's 10 s
    c.disableSuspend();
    c.supply(21000, charging(50));
    c.tick(29000);
    EXPECT_FALSE(c.shouldSuspend());
}

TEST(Charge, NothingBeforeTheStart) {
    ChargeCore c;
    EXPECT_EQ(c.nextDeadline(), kNever);
    EXPECT_EQ(c.powerKey(0, true).exit, Exit::None);
    EXPECT_FALSE(c.keyDown());
    EXPECT_STREQ(toString(Exit::Boot), "boot");
    EXPECT_STREQ(toString(Exit::PowerOff), "poweroff");
}
