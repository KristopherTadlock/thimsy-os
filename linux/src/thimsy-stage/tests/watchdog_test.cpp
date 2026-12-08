// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Output.h"
#include "core/Watchdog.h"
#include "gtest/gtest.h"

using namespace thimsy::stage;

TEST(Watchdog, UnarmedUntilTheFirstHeartbeat) {
    Watchdog w;
    EXPECT_FALSE(w.armed());
    EXPECT_FALSE(w.due(100000));
    EXPECT_EQ(w.nextDeadline(), kNever);
}

TEST(Watchdog, FiresAfterTwoSecondsWithoutAHeartbeat) {
    Watchdog w;
    w.beat(1000);
    w.beat(1500);
    EXPECT_EQ(w.nextDeadline(), 3500);
    EXPECT_FALSE(w.due(3499));
    EXPECT_TRUE(w.due(3500));
}

TEST(Watchdog, HeartbeatOffDisarms) {
    Watchdog w;
    w.beat(0);
    w.disarm();
    EXPECT_FALSE(w.due(10000));
}

TEST(Watchdog, ASleepNeverFiresItAndTheWakeStartsFromZero) {
    Watchdog w;
    w.beat(0);
    w.setAsleep(true, 100);
    EXPECT_FALSE(w.due(60000));
    EXPECT_EQ(w.nextDeadline(), kNever);
    w.setAsleep(false, 60000);   // thaw sleep
    EXPECT_FALSE(w.due(61999));
    EXPECT_TRUE(w.due(62000));
}

TEST(Output, ExternalConnectors) {
    EXPECT_TRUE(isExternalConnector("HDMI-A-1"));
    EXPECT_TRUE(isExternalConnector("DP-2"));
    EXPECT_FALSE(isExternalConnector("eDP-1"));
    EXPECT_FALSE(isExternalConnector("DSI-1"));
    EXPECT_FALSE(isExternalConnector("LVDS-1"));
    EXPECT_FALSE(isExternalConnector("DPI-1"));
    EXPECT_FALSE(isExternalConnector(""));
    EXPECT_FALSE(isExternalConnector("HDMI-A-"));
}

TEST(Output, AnUnplugClosesAfterTwoSecondsUnlessItComesBack) {
    UnplugWatch u(true);
    u.changed(0, true);
    EXPECT_EQ(u.nextDeadline(), kNever);
    u.changed(1000, false);
    EXPECT_EQ(u.nextDeadline(), 3000);
    u.changed(1500, false);   // a second uevent does not move it
    EXPECT_EQ(u.nextDeadline(), 3000);
    u.changed(2000, true);    // back in time
    EXPECT_FALSE(u.fire(5000));
    u.changed(6000, false);
    EXPECT_FALSE(u.fire(7999));
    EXPECT_TRUE(u.fire(8000));
    EXPECT_FALSE(u.fire(9000));   // once
}

TEST(Output, APanelLaunchIsNotWatched) {
    UnplugWatch u(false);
    u.changed(0, false);
    EXPECT_EQ(u.nextDeadline(), kNever);
    EXPECT_FALSE(u.fire(100000));
}
