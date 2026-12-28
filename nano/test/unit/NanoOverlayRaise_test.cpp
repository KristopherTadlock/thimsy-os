// The overlay raise for a chord: the button map alone over a game skips the XMB, and anything else
// shown later catches it up.

#include <gtest/gtest.h>

#include "NanoOverlayRaise.h"

using namespace android::overlayraise;

TEST(OverlayRaise, OnlyTheButtonMapOverAGameSkipsTheXmb) {
    EXPECT_TRUE(mapOnly(kSummonButtonMap, false));
    EXPECT_FALSE(mapOnly(kSummonButtonMap, true));   // raised as the launcher: the home is the menu
    for (int s : {kSummonNone, kSummonQuickMenu, kSummonApplications}) {
        EXPECT_FALSE(mapOnly(s, false)) << s;
        EXPECT_FALSE(mapOnly(s, true)) << s;
    }
}

TEST(OverlayRaise, CatchesUpOnceSomethingButTheMapShows) {
    EXPECT_FALSE(catchUp(true, true, true));     // the map is still all there is
    EXPECT_TRUE(catchUp(true, true, false));     // the map closed into the menu, or another summon
    EXPECT_FALSE(catchUp(true, false, false));   // hidden: the next raise prepares for itself
    EXPECT_FALSE(catchUp(false, true, false));   // already prepared
}

// The RG ARC-D's Quick Menu took 2.25 s at every game's first raise: built ahead behind the game.
TEST(OverlayAhead, WaitsForTheAppAndLetsItSettle) {
    Ahead a;
    auto ram = [] { return 1200L; };
    EXPECT_EQ(a.next(1000, false, true, ram), Ahead::Do::Nothing);   // still loading, no picture
    EXPECT_EQ(a.next(9000, false, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.next(10000, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.next(10000 + Ahead::kSettleMs - 1, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.next(10000 + Ahead::kSettleMs, true, true, ram), Ahead::Do::Part);
    EXPECT_EQ(a.waitMs(10000 + Ahead::kSettleMs, true, 250), 1);     // begun: the loop comes back at once
    EXPECT_EQ(a.next(12100, false, true, ram), Ahead::Do::Nothing);  // the picture went (a new game's video)
    EXPECT_EQ(a.waitMs(12100, true, 250), 250);                      // no spinning at 1 ms without a picture
    EXPECT_EQ(a.next(12200, true, true, ram), Ahead::Do::Nothing);   // it settles again
    EXPECT_EQ(a.waitMs(12200, true, 250), 250);                      // nor while it settles
    EXPECT_EQ(a.waitMs(12200 + Ahead::kSettleMs - 40, true, 250), 40);
    EXPECT_EQ(a.next(12200 + Ahead::kSettleMs, true, true, ram), Ahead::Do::Part);
}

TEST(OverlayAhead, RestsAsLongAsItWorked) {
    Ahead a;
    auto ram = [] { return 1200L; };
    a.next(0, true, true, ram);
    ASSERT_EQ(a.next(2000, true, true, ram), Ahead::Do::Part);
    a.ran(2000, 2040);                                               // one 512x512 icon
    EXPECT_EQ(a.next(2079, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.waitMs(2050, true, 250), 30);
    EXPECT_EQ(a.next(2080, true, true, ram), Ahead::Do::Part);
    a.ran(2080, 2083);                                               // short parts: a frame's rest at least
    EXPECT_EQ(a.next(2083 + Ahead::kRestMs - 1, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.next(2083 + Ahead::kRestMs, true, true, ram), Ahead::Do::Part);
    a.ran(2100, 2900);                                               // never past the loop's own sleep
    EXPECT_EQ(a.waitMs(2900, true, 250), 250);
    EXPECT_EQ(a.waitMs(2900, false, 250), 250);                      // built: the loop sleeps as before
    EXPECT_EQ(a.next(9000, true, false, ram), Ahead::Do::Nothing);
}

// The text pre-warm: no raise waits for it, and it is the GPU's biggest share.
TEST(OverlayAhead, WhatNoRaiseWaitsForRestsLonger) {
    Ahead a;
    auto ram = [] { return 1200L; };
    a.next(0, true, true, ram);
    ASSERT_EQ(a.next(2000, true, true, ram), Ahead::Do::Part);
    a.ran(2000, 2030, true);
    EXPECT_EQ(a.next(2030 + 30 * Ahead::kExtraRest - 1, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.waitMs(2030, true, 250), 30 * Ahead::kExtraRest);
    EXPECT_EQ(a.next(2030 + 30 * Ahead::kExtraRest, true, true, ram), Ahead::Do::Part);
    a.ran(2200, 2202, true);
    EXPECT_EQ(a.waitMs(2202, true, 250), Ahead::kRestMs);
}

TEST(OverlayAhead, BuildsOnlyWithRoomAndGivesItBackWhenShort) {
    Ahead a;
    long mb = 250;                                                   // not enough to start
    int looks = 0;
    auto ram = [&] { looks++; return mb; };
    a.next(0, true, true, ram);
    EXPECT_EQ(looks, 0);                                             // not read before it is needed
    EXPECT_EQ(a.next(2000, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.waitMs(2000, true, 250), 250);
    EXPECT_EQ(a.next(2250, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(looks, 1);                                             // not at every pass of the loop
    mb = 600;
    EXPECT_EQ(a.next(2000 + Ahead::kRamCheckKeptMs, true, true, ram), Ahead::Do::Part);
    mb = 130;                                                        // the game took more: still built on
    EXPECT_EQ(a.next(8100, true, true, ram), Ahead::Do::Part);
    mb = 100;
    EXPECT_EQ(a.next(9200, true, true, ram), Ahead::Do::Drop);
    mb = 900;
    EXPECT_EQ(a.next(60000, true, true, ram), Ahead::Do::Nothing);   // not built and dropped in turns
    a.parked();
    EXPECT_EQ(a.next(61000, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.next(63000, true, true, ram), Ahead::Do::Part);      // the next park may
}

TEST(OverlayAhead, AKeptMenuIsGivenBackToo) {
    Ahead a;
    long mb = 500;
    auto ram = [&] { return mb; };
    a.next(0, true, false, ram);
    EXPECT_EQ(a.next(2000, true, false, ram), Ahead::Do::Nothing);
    mb = 60;
    EXPECT_EQ(a.next(3000, true, false, ram), Ahead::Do::Nothing);   // looked at every 5 s
    EXPECT_EQ(a.next(7000, true, false, ram), Ahead::Do::Drop);
    EXPECT_TRUE(Ahead::keep(1200));
    EXPECT_FALSE(Ahead::keep(150));
    EXPECT_FALSE(Ahead::keep(-1));                                   // /proc/meminfo not read
}

// The home on an ES-DE theme: "the app" is the home standing still (NanoMenu::homeAheadMay).
TEST(HomeAhead, BuildsSoonAfterTheLastMovement) {
    Ahead a(Ahead::kHomePace);
    auto ram = [] { return 900L; };
    EXPECT_EQ(a.next(1000, false, true, ram), Ahead::Do::Nothing);   // still starting, or scrolling
    EXPECT_EQ(a.waitMs(1000, true, 1000), 1000);                     // which wakes nothing
    EXPECT_EQ(a.next(1100, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.waitMs(1100, true, 1000), 400);                      // an idle home is up in time
    EXPECT_EQ(a.next(1500, true, true, ram), Ahead::Do::Part);
    EXPECT_EQ(a.sliceMs(), 4);
    a.ran(1500, 1504);
    EXPECT_EQ(a.next(1510, true, true, ram), Ahead::Do::Nothing);    // a frame's rest
    EXPECT_EQ(a.next(1520, true, true, ram), Ahead::Do::Part);
    EXPECT_EQ(a.next(1530, false, true, ram), Ahead::Do::Nothing);   // a press: at once out of the way
    EXPECT_EQ(a.next(1600, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.next(2000, true, true, ram), Ahead::Do::Part);
    a.ran(2000, 2030, true);                                         // no game to leave the GPU to
    EXPECT_EQ(a.next(2060, true, true, ram), Ahead::Do::Part);
}

TEST(HomeAhead, AShortOfRamHomeIsNotKeptAwake) {
    Ahead a(Ahead::kHomePace);
    long mb = Ahead::kHomePace.buildMb - 1;
    int looks = 0;
    auto ram = [&] { looks++; return mb; };
    a.next(0, true, true, ram);
    EXPECT_EQ(a.next(400, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.waitMs(400, true, 1000), 1000);
    EXPECT_EQ(a.next(1400, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(looks, 1);
    mb = 500;
    EXPECT_EQ(a.next(5400, true, true, ram), Ahead::Do::Part);
    mb = 100;
    EXPECT_EQ(a.next(6400, true, true, ram), Ahead::Do::Drop);       // the home stops there for good
    EXPECT_EQ(a.waitMs(6400, true, 1000), 1000);
}

TEST(HomeAhead, AParkKeepsThePace) {
    Ahead a(Ahead::kHomePace);
    a.parked();
    EXPECT_EQ(a.sliceMs(), Ahead::kHomePace.sliceMs);
    EXPECT_EQ(Ahead().sliceMs(), Ahead::kSliceMs);
}

TEST(OverlayRaise, TheMapAloneDrawsNoScrimWave) {
    EXPECT_TRUE(scrimWave(true, false, false));
    EXPECT_TRUE(scrimWave(false, true, false));
    EXPECT_FALSE(scrimWave(false, false, false));
    EXPECT_FALSE(scrimWave(true, false, true));    // ps3bg::render would init it, unfrozen, for nothing
    EXPECT_FALSE(scrimWave(true, true, true));
}
