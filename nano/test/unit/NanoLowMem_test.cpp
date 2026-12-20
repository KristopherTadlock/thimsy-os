// NanoLowMem: the low-memory rule (parity item 18, CU-BROWSER): MemTotal parsing and the cutoff.
#include <gtest/gtest.h>

#include "NanoLowMem.h"

using namespace android::lowmem;

TEST(NanoLowMem, ParsesMemTotal) {
    EXPECT_EQ(memTotalKb("MemTotal:        1913408 kB\nMemFree: 1 kB\n"), 1913408);
    EXPECT_EQ(memTotalKb("MemFree: 1 kB\nMemTotal:\t1300000 kB"), 1300000);
    EXPECT_EQ(memAvailableKb("MemTotal: 1 kB\nMemAvailable: 204800 kB\n"), 204800);
}

TEST(NanoLowMem, MissingOrBadLine) {
    EXPECT_EQ(memTotalKb(""), -1);
    EXPECT_EQ(memTotalKb("MemFree: 1 kB\n"), -1);
    EXPECT_EQ(memTotalKb("MemTotal: lots kB\n"), -1);
    EXPECT_EQ(memTotalKb("MemTotal: 1300000\n"), -1);          // no unit
    EXPECT_EQ(memTotalKb("MemTotal: 1300000 MB\n"), -1);
    EXPECT_EQ(memTotalKb("MemTotal: -5 kB\n"), -1);
    EXPECT_EQ(memTotalKb(" MemTotal: 1300000 kB\n"), -1);      // not at a line's start
    EXPECT_EQ(memTotalKb("MemTotalExtra: 5 kB\n"), -1);
    EXPECT_EQ(memAvailableKb("MemTotal: 5 kB\n"), -1);
}

TEST(NanoLowMem, Cutoff) {
    EXPECT_EQ(kLowMemKb, 1300000);
    EXPECT_TRUE(lowMemory(1300000));    // Android's cutoff itself is low (Fulguris there)
    EXPECT_FALSE(lowMemory(1300001));
    EXPECT_TRUE(lowMemory(1024000));    // the ARC-S
    EXPECT_FALSE(lowMemory(1913408));   // the ARC-D
    EXPECT_TRUE(lowMemory(-1));         // unreadable: the safe side
}
