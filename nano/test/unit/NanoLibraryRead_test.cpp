#include "NanoLibraryRead.h"

#include <gtest/gtest.h>

using android::LibraryRead;
using android::SetupScan;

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

// CU-SETUP-WORK-1: the scan under the setup wizard's last pages.
TEST(SetupScanTest, OnlyOnceTheCopyingIsOverAndNotBesideTheMoves) {
    EXPECT_TRUE(SetupScan::may(true, true, false));
    EXPECT_FALSE(SetupScan::may(false, true, false));   // Android: at the wizard's end, as before
    EXPECT_FALSE(SetupScan::may(true, false, false));   // still copying, or given up on
    EXPECT_FALSE(SetupScan::may(true, true, true));     // the page that moves files
}

TEST(SetupScanTest, ItsResultWaitsForTheWizardsEnd) {
    SetupScan s;
    EXPECT_FALSE(s.holds(true));   // another scan's result is taken as always
    s.start("drives");
    EXPECT_TRUE(s.holds(true));
    EXPECT_FALSE(s.holds(false));
    EXPECT_FALSE(s.stale("drives"));   // the home shows it at once
}

TEST(SetupScanTest, ADriveOrFolderChangedSinceMakesItStale) {
    SetupScan s;
    EXPECT_FALSE(s.stale("drives"));   // none was made: nothing to drop
    s.start("drives");
    EXPECT_TRUE(s.stale("drives and a card"));
    EXPECT_TRUE(s.stale(""));
}

TEST(SetupScanTest, ACardTakenOutAndPutBackIsSeenWhileItIsOut) {
    const std::string card = "/dev/a /storage/A exfat rw 0 0\n";
    const std::string both = card + "/dev/b /storage/B exfat rw 0 0\n";
    SetupScan s;
    EXPECT_FALSE(s.remounted(both));   // none was made
    s.start(both + "\n/storage/A/ROMs");
    EXPECT_FALSE(s.remounted(both));
    EXPECT_TRUE(s.remounted(card));    // the last line gone
    EXPECT_TRUE(s.remounted(""));
    EXPECT_TRUE(s.remounted(both + "/dev/c /storage/C exfat rw 0 0\n"));
    s.forget();                        // NanoMenu::setupScanDrop
    EXPECT_FALSE(s.remounted(both));
}

TEST(SetupScanTest, AfterTheMovesItIsMadeAgain) {
    SetupScan s;
    LibraryRead r;
    s.start("before");
    r.scanStarted(true);
    s.forget();   // the moves' page: NanoMenu::setupScanDrop
    r = {};
    EXPECT_FALSE(s.holds(true));       // the old one is taken out of the way, its games dropped
    EXPECT_FALSE(r.resultIn(false));   // and says nothing about the library
    EXPECT_TRUE(r.scanDue(5000, [] { return true; }));
    s.start("after");
    r.scanStarted(true);
    EXPECT_FALSE(s.stale("after"));
    EXPECT_TRUE(r.resultIn(false));
}
