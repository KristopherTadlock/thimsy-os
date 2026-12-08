// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Respawn.h"
#include "gtest/gtest.h"

using namespace thimsy::stage;

namespace {

// Starts r at now as pid.
void run(Respawner* r, Ms now, int pid) {
    r->starting(now);
    r->started(now, pid);
}

}  // namespace

TEST(Respawn, CrashesWaitOneTwoThenFourSeconds) {
    Respawner r;
    run(&r, 0, 10);
    ASSERT_TRUE(r.exited(1000, false));
    EXPECT_EQ(r.restartAt(), 2000);
    EXPECT_FALSE(r.due(1999));
    EXPECT_TRUE(r.due(2000));
    run(&r, 2000, 11);
    ASSERT_TRUE(r.exited(3000, false));
    EXPECT_EQ(r.restartAt(), 5000);
    run(&r, 5000, 12);
    ASSERT_TRUE(r.exited(6000, false));
    EXPECT_EQ(r.restartAt(), 10000);
    run(&r, 10000, 13);
    ASSERT_TRUE(r.exited(11000, false));
    EXPECT_EQ(r.restartAt(), 15000);   // the last delay repeats
}

TEST(Respawn, TheFifthCrashInAMinuteGivesUp) {
    Respawner r;
    Ms t = 0;
    for (int i = 0; i < 4; ++i) {
        run(&r, t, 10 + i);
        ASSERT_TRUE(r.exited(t + 100, false)) << i;
        t = r.restartAt();
    }
    run(&r, t, 20);
    EXPECT_FALSE(r.exited(t + 100, false));
    EXPECT_TRUE(r.gaveUp());
    EXPECT_EQ(r.nextDeadline(), kNever);
    EXPECT_FALSE(r.due(t + 100000));
}

TEST(Respawn, CrashesOlderThanAMinuteNoLongerCount) {
    Respawner r;
    for (int i = 0; i < 4; ++i) {
        run(&r, i * 10000, 10 + i);
        ASSERT_TRUE(r.exited(i * 10000 + 100, false));
    }
    // The last of them was at 30.1 s: at 100.1 s the window holds only the new crash, so it waits
    // 1 s again and does not give up.
    run(&r, 100000, 30);
    ASSERT_TRUE(r.exited(100100, false));
    EXPECT_EQ(r.restartAt(), 101100);
    EXPECT_EQ(r.crashesInWindow(100100), 1);
}

TEST(Respawn, AKillForARestartRestartsAtOnceButCounts) {
    Respawner r;
    run(&r, 0, 10);
    ASSERT_TRUE(r.exited(500, true));
    EXPECT_EQ(r.restartAt(), 500);
    EXPECT_TRUE(r.due(500));
    for (int i = 0; i < 3; ++i) {
        run(&r, 600 + i, 11 + i);
        ASSERT_TRUE(r.exited(700 + i, true));
    }
    run(&r, 800, 20);
    EXPECT_FALSE(r.exited(900, true));   // five in a minute
    EXPECT_TRUE(r.gaveUp());
}

TEST(Respawn, AFailedStartCountsAsACrash) {
    Respawner r;
    r.starting(0);
    r.started(0, -1);
    EXPECT_FALSE(r.running());
    EXPECT_EQ(r.restartAt(), 1000);
    EXPECT_EQ(r.crashesInWindow(0), 1);
}

TEST(Respawn, NothingRestartsAfterStop) {
    Respawner r;
    run(&r, 0, 10);
    r.stop();
    EXPECT_FALSE(r.exited(100, false));
    EXPECT_FALSE(r.gaveUp());
    EXPECT_FALSE(r.due(100000));
}

TEST(Respawn, AHoldKeepsADueRestartWaiting) {
    Respawner r;
    run(&r, 0, 10);
    r.exited(0, false);
    r.hold(true);
    EXPECT_FALSE(r.due(5000));
    EXPECT_EQ(r.nextDeadline(), kNever);
    r.hold(false);
    EXPECT_TRUE(r.due(5000));
}
