// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A respawned session's give-up on an earlier session's rcD (core/DeferredWatch.h; DECISIONS.md
// CU-SESSION-ROWS-1): 300 s after deferred-start's stamp as Nano counts it, clamped to [0, 300 s],
// the respawn's own 300 s when the stamp gives no clock to count from. One case each.
#include <limits>
#include <string>

#include "core/DeferredWatch.h"
#include "gtest/gtest.h"

using namespace thimsy::session;

namespace {

constexpr Ms kFull = 300000;

}  // namespace

TEST(DeferredWatch, StampLongPastGivesUpAtOnce) {
    EXPECT_EQ(deferredGiveUpInMs("12.5\n", 400.0), Ms{0});
}

TEST(DeferredWatch, StampExactly300sAgoGivesUpAtOnce) {
    EXPECT_EQ(deferredGiveUpInMs("100\n", 400.0), Ms{0});
}

TEST(DeferredWatch, Stamp100sAgoLeaves200s) {
    EXPECT_EQ(deferredGiveUpInMs("100\n", 200.0), Ms{200000});
}

TEST(DeferredWatch, FractionsCountToTheMillisecond) {
    // thimsy_mark writes /proc/uptime's first field, hundredths of a second.
    EXPECT_EQ(deferredGiveUpInMs("12.50\n", 112.75), Ms{199750});
}

TEST(DeferredWatch, StampWrittenNowLeavesTheFull300s) {
    EXPECT_EQ(deferredGiveUpInMs("250", 250.0), kFull);
}

TEST(DeferredWatch, EmptyStampFallsBackToTheRespawns300s) {
    // thimsy_mark's ">" write truncates first: a torn breadcrumb reads empty.
    EXPECT_EQ(deferredGiveUpInMs("", 1000.0), kFull);
}

TEST(DeferredWatch, NewlineOnlyFallsBack) {
    EXPECT_EQ(deferredGiveUpInMs("\n", 1000.0), kFull);
}

TEST(DeferredWatch, GarbageFallsBack) {
    EXPECT_EQ(deferredGiveUpInMs("abc", 1000.0), kFull);
}

TEST(DeferredWatch, NegativeStampFallsBack) {
    EXPECT_EQ(deferredGiveUpInMs("-1", 1000.0), kFull);
}

TEST(DeferredWatch, NotANumberFallsBack) {
    EXPECT_EQ(deferredGiveUpInMs("nan", 1000.0), kFull);
}

TEST(DeferredWatch, FutureStampIsClampedTo300s) {
    // A clock read before the stamp was written, or a wrong value: never longer than a stamp
    // written now would wait.
    EXPECT_EQ(deferredGiveUpInMs("500", 100.0), kFull);
}

TEST(DeferredWatch, HugeStampIsClampedTo300s) {
    EXPECT_EQ(deferredGiveUpInMs("1e30", 100.0), kFull);
}

TEST(DeferredWatch, InfiniteStampIsClampedTo300s) {
    EXPECT_EQ(deferredGiveUpInMs("inf", 100.0), kFull);
}

TEST(DeferredWatch, NowNotFiniteFallsBack) {
    EXPECT_EQ(deferredGiveUpInMs("100", std::numeric_limits<double>::infinity()), kFull);
    EXPECT_EQ(deferredGiveUpInMs("100", std::numeric_limits<double>::quiet_NaN()), kFull);
}

TEST(DeferredWatch, AlwaysInRange) {
    for (const char* stamp : {"0", "1", "299.99", "300", "300.01", "1e300", "-inf", "+inf", "0x10", " 42"}) {
        for (double now : {0.0, 0.5, 299.0, 301.0, 1e9}) {
            const Ms left = deferredGiveUpInMs(stamp, now);
            EXPECT_GE(left, Ms{0});
            EXPECT_LE(left, kFull);
        }
    }
}
