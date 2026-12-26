#include "NanoLibraryRead.h"

#include <gtest/gtest.h>

using android::LibraryRead;

TEST(LibraryReadTest, UnknownUntilAScanWithTheDrivesInIsTaken) {
    LibraryRead r;
    EXPECT_FALSE(r.known());
    r.scanStarted(true);
    EXPECT_FALSE(r.known());
    EXPECT_TRUE(r.resultIn(false));
    EXPECT_TRUE(r.known());
    EXPECT_FALSE(r.resultIn(false));   // it becomes known once
}

TEST(LibraryReadTest, AScanFromBeforeTheDrivesSaysNothing) {
    LibraryRead r;
    r.scanStarted(false);
    EXPECT_FALSE(r.resultIn(false));
    EXPECT_FALSE(r.known());
    EXPECT_FALSE(r.scanDue(1000, [] { return false; }));   // still being checked
    EXPECT_TRUE(r.scanDue(3000, [] { return true; }));     // mounted: scan now
    r.scanStarted(true);
    EXPECT_TRUE(r.resultIn(false));
}

TEST(LibraryReadTest, AResultWithAnotherScanAskedForSaysNothing) {
    LibraryRead r;
    r.scanStarted(true);
    EXPECT_FALSE(r.resultIn(true));
    EXPECT_FALSE(r.known());
    r.scanStarted(true);
    EXPECT_TRUE(r.resultIn(false));
}

TEST(LibraryReadTest, TheDrivesAreLookedAtEveryTwoSecondsAndNeverOnceKnown) {
    LibraryRead r;
    int looks = 0;
    auto look = [&looks] { ++looks; return false; };
    for (int64_t t = 0; t < 10000; t += 100) EXPECT_FALSE(r.scanDue(t, look));
    EXPECT_EQ(looks, 5);
    r.scanStarted(true);
    r.resultIn(false);
    EXPECT_FALSE(r.scanDue(60000, look));
    EXPECT_EQ(looks, 5);
}
