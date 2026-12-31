// The overlay raise for a chord: the button map alone over a game skips the XMB, and anything else
// shown later catches it up.

#include <gtest/gtest.h>

#include <vector>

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

// CU-MENU-MEMORY-6: what is free as an app starts is what the app is about to take.
TEST(OverlayAhead, AStartingAppGetsTheRamThatAMenuClosedOverARunningOneKeeps) {
    EXPECT_FALSE(Ahead::keepAll(false, 600, /*launching=*/true));
    EXPECT_TRUE(Ahead::keepAll(false, 600, false));
    EXPECT_FALSE(Ahead::keepAll(false, 150, false));
    EXPECT_FALSE(Ahead::keepAll(false, -1, false));
    EXPECT_TRUE(Ahead::keepAll(true, 100, true));      // 3 GB or more
}

// Its graphics memory goes back at every launch, its own pages only when RAM is short: else each game's first
// Quick Menu would read them back.
TEST(OverlayAhead, ALaunchPagesTheOverlayOutOnlyWhenRamIsShort) {
    EXPECT_FALSE(Ahead::pageOut(/*keepsAll=*/false, 600));
    EXPECT_FALSE(Ahead::pageOut(false, Ahead::kKeepMb));
    EXPECT_TRUE(Ahead::pageOut(false, Ahead::kKeepMb - 1));
    EXPECT_TRUE(Ahead::pageOut(false, -1));                          // /proc/meminfo not read
    EXPECT_FALSE(Ahead::pageOut(true, 100));                         // 3 GB or more
}

// CU-MENU-MEMORY-7: a build that waits for RAM is not one that is busy.
TEST(OverlayAhead, ASmallSetWithoutRamIsKnownAsRefused) {
    Ahead a;
    long mb = Ahead::kSmallMb - 1;
    const auto ram = [&] { return mb; };
    EXPECT_FALSE(a.refused(true));                                   // the app loads
    a.next(0, true, true, ram, true);
    EXPECT_FALSE(a.refused(true));                                   // it settles: the RAM was not looked at
    a.next(2000, true, true, ram, true);
    EXPECT_TRUE(a.refused(true));
    EXPECT_FALSE(a.refused(false));                                  // the small set is there
    mb = 400;
    EXPECT_EQ(a.next(7000, true, true, ram, true), Ahead::Do::Part);
    EXPECT_FALSE(a.refused(true));                                   // it is being built

    Ahead early;                                                     // refused while the app loaded: asked again after
    mb = Ahead::kSmallMb - 1;
    early.next(0, false, true, ram, true, true);
    EXPECT_FALSE(early.refused(true));
    early.next(100, true, true, ram, true, true);
    EXPECT_FALSE(early.refused(true));
    early.next(2100, true, true, ram, true, true);
    EXPECT_TRUE(early.refused(true));
}

// The small set (CU-QUICK-RAISE-4): less RAM to start, finished once begun, and never the one a Drop is meant for.
TEST(OverlayAhead, TheSmallSetNeedsLessRamThanTheRest) {
    Ahead a;
    long mb = Ahead::kSmallMb - 1;
    int asked = 0;
    const auto ram = [&] { asked++; return mb; };
    a.next(0, true, true, ram, true);
    EXPECT_EQ(a.next(2000, true, true, ram, true), Ahead::Do::Nothing);
    EXPECT_EQ(a.waitMs(2000, true, 250, true), 250);                          // not kept awake for it
    mb = Ahead::kSmallMb;
    EXPECT_EQ(a.next(3000, true, true, ram, true), Ahead::Do::Nothing);       // looked at every 5 s
    EXPECT_EQ(a.next(7000, true, true, ram, true), Ahead::Do::Part);
    EXPECT_EQ(asked, 2);
    a.ran(7000, 7008);
    EXPECT_EQ(a.waitMs(7008, true, 250, true), Ahead::kRestMs);
    mb = 20;                                                                  // the game takes the RAM meanwhile
    EXPECT_EQ(a.next(20000, true, true, ram, true), Ahead::Do::Part);
    // Built: the rest waits for more, and too little gives the rest back, once.
    EXPECT_TRUE(a.busy(true, false));                                         // not asked yet whether there is room
    EXPECT_FALSE(a.busy(false, false));
    mb = Ahead::kSmallMb;
    EXPECT_EQ(a.next(21000, true, true, ram), Ahead::Do::Nothing);
    EXPECT_FALSE(a.busy(true, false));
    mb = Ahead::kBuildMb;
    EXPECT_EQ(a.next(21000 + Ahead::kRamCheckKeptMs, true, true, ram), Ahead::Do::Part);
    EXPECT_TRUE(a.busy(true, false));
    mb = Ahead::kDropMb - 1;
    EXPECT_EQ(a.next(40000, true, true, ram), Ahead::Do::Drop);
    EXPECT_FALSE(a.busy(true, false));
    EXPECT_EQ(a.next(60000, true, true, ram), Ahead::Do::Nothing);
    // The picture is drawn again (another look, the memory kept): that is the small set's, after a Drop too.
    EXPECT_EQ(a.next(60001, true, true, ram, true), Ahead::Do::Part);
}

// CU-QUICK-RAISE-8: what no picture of the game's waits for is made while the game loads.
TEST(OverlayAhead, TheSmallSetIsBegunWhileTheAppLoads) {
    Ahead a;
    long mb = 900;
    const auto ram = [&] { return mb; };
    EXPECT_EQ(a.next(100, false, true, ram), Ahead::Do::Nothing);                 // the rest never is
    EXPECT_EQ(a.next(100, false, true, ram, true, false), Ahead::Do::Nothing);    // nor its last part, the picture
    EXPECT_EQ(a.waitMs(100, true, 250, true, false), 250);
    EXPECT_EQ(a.next(100, false, true, ram, true, true), Ahead::Do::Part);
    a.ran(100, 130);
    EXPECT_EQ(a.waitMs(130, true, 250, true, true), 30);                          // the loop is up for the next
    EXPECT_EQ(a.next(159, false, true, ram, true, true), Ahead::Do::Nothing);     // with the same rests
    EXPECT_EQ(a.next(160, false, true, ram, true, true), Ahead::Do::Part);
    a.ran(160, 170);
    // The picture is up before it is through: the app settles first, as ever.
    EXPECT_EQ(a.next(200, true, true, ram, true, true), Ahead::Do::Nothing);
    EXPECT_EQ(a.waitMs(200 + Ahead::kSettleMs - 40, true, 250, true, true), 40);
    EXPECT_EQ(a.next(200 + Ahead::kSettleMs, true, true, ram, true, true), Ahead::Do::Part);
}

TEST(OverlayAhead, ALoadingAppShortOfRamIsLeftAlone) {
    Ahead a;
    long mb = Ahead::kSmallMb - 1;
    int asked = 0;
    const auto ram = [&] { asked++; return mb; };
    EXPECT_EQ(a.next(100, false, true, ram, true, true), Ahead::Do::Nothing);
    EXPECT_EQ(a.next(200, false, true, ram, true, true), Ahead::Do::Nothing);
    EXPECT_EQ(asked, 1);                                                          // looked at every 5 s
    EXPECT_EQ(a.waitMs(200, true, 250, true, true), 250);                         // and no spinning meanwhile
    mb = Ahead::kSmallMb;
    EXPECT_EQ(a.next(100 + Ahead::kRamCheckKeptMs, false, true, ram, true, true), Ahead::Do::Part);
}

// The game takes its memory while it loads: the build stops, and begins again only after another look.
TEST(OverlayAhead, AGameThatTakesTheRamWhileItLoadsStopsTheBuild) {
    Ahead a;
    long mb = 900;
    const auto ram = [&] { return mb; };
    EXPECT_EQ(a.next(100, false, true, ram, true, true), Ahead::Do::Part);
    a.ran(100, 101);
    mb = 60;
    EXPECT_EQ(a.next(100 + Ahead::kRamCheckMs, false, true, ram, true, true), Ahead::Do::Nothing);
    EXPECT_EQ(a.waitMs(1200, true, 250, true, true), 250);
    mb = 900;
    EXPECT_EQ(a.next(1200, false, true, ram, true, true), Ahead::Do::Nothing);
    EXPECT_EQ(a.next(100 + Ahead::kRamCheckMs + Ahead::kRamCheckKeptMs, false, true, ram, true, true), Ahead::Do::Part);
}

// And what it has left is asked once more behind its picture.
TEST(OverlayAhead, TheRamIsAskedAgainBehindTheGamesPicture) {
    Ahead a;
    long mb = 900;
    const auto ram = [&] { return mb; };
    EXPECT_EQ(a.next(100, false, true, ram, true, true), Ahead::Do::Part);
    a.ran(100, 101);
    mb = 60;
    EXPECT_EQ(a.next(200, true, true, ram, true), Ahead::Do::Nothing);
    EXPECT_EQ(a.next(200 + Ahead::kSettleMs, true, true, ram, true), Ahead::Do::Nothing);
    mb = 900;
    EXPECT_EQ(a.next(200 + Ahead::kSettleMs + Ahead::kRamCheckKeptMs, true, true, ram, true), Ahead::Do::Part);
}

// What no first picture needs (6 here) waits for the menu to be open.
TEST(OverlayAhead, ARunningGamePaysOnlyForTheFirstPicture) {
    using android::overlayraise::aheadLeft;
    for (int phase = 0; phase < 6; phase++) EXPECT_TRUE(aheadLeft(phase, 6, true, false)) << phase;
    EXPECT_FALSE(aheadLeft(6, 6, true, false));
    EXPECT_FALSE(aheadLeft(7, 6, true, false));
    EXPECT_TRUE(aheadLeft(7, 6, false, false));                                   // open, or a home
    EXPECT_TRUE(aheadLeft(7, 6, true, true));                                     // rest_behind 1
    for (const bool behind : {false, true}) EXPECT_FALSE(aheadLeft(-1, 6, behind, true));
}

TEST(OverlayAhead, AnAppHasItsPictureSomeSecondsAfterFocus) {
    android::overlayraise::FocusedFor f;
    const int k = android::overlayraise::FocusedFor::kPictureMs;
    EXPECT_FALSE(f.up(1000, ""));
    EXPECT_FALSE(f.up(1000 + k, ""));                    // the home, however long
    EXPECT_FALSE(f.up(20000, "org.a"));
    EXPECT_FALSE(f.up(20000 + k - 1, "org.a"));
    EXPECT_TRUE(f.up(20000 + k, "org.a"));
    EXPECT_FALSE(f.up(20001 + k, "org.b"));              // an app it opened
    EXPECT_FALSE(f.up(20002 + k, "org.a"));
    EXPECT_TRUE(f.up(20002 + 2 * k, "org.a"));
}

// CU-MENU-MEMORY-8: Android's overlay is not asked while it is the home, so it sees RetroArch twice in a row.
TEST(OverlayAhead, TheSamePackageLaunchedAgainLoadsAnew) {
    android::overlayraise::FocusedFor f;
    const int k = android::overlayraise::FocusedFor::kPictureMs;
    EXPECT_FALSE(f.up(1000, "com.retroarch", "500"));
    EXPECT_TRUE(f.up(1000 + k, "com.retroarch", "500"));
    EXPECT_TRUE(f.up(90000, "com.retroarch", "500"));             // its Quick Menu closed: still up
    EXPECT_FALSE(f.up(99000, "com.retroarch", "98000"));          // the next game
    EXPECT_FALSE(f.up(99000 + k - 1, "com.retroarch", "98000"));
    EXPECT_TRUE(f.up(99000 + k, "com.retroarch", "98000"));
}

TEST(OverlayRaise, OnlyMinimaDoesWithoutTheWave) {
    using android::overlayraise::lookHasNoWave;
    EXPECT_FALSE(lookHasNoWave(false, false, false, false));   // the XMB
    EXPECT_TRUE(lookHasNoWave(true, false, false, false));
    EXPECT_TRUE(lookHasNoWave(false, true, false, false));     // ES-DE, whose Quick Menu is Minima's
    EXPECT_TRUE(lookHasNoWave(false, false, true, false));
    EXPECT_FALSE(lookHasNoWave(true, false, false, true));     // the DSi look
}

// The home on an ES-DE theme: "the app" is the home standing still (NanoMenu::homeAheadMay), which it
// does from homeReadyMs on.
TEST(HomeAhead, BuildsAsSoonAsTheHomeHasStoodStill) {
    EXPECT_EQ(homeReadyMs(5000, 0, false), 6000);        // a second after the first frame
    EXPECT_EQ(homeReadyMs(5000, 5900, false), 6300);     // 400 ms after the last key
    EXPECT_EQ(homeReadyMs(5000, 5900, true), 8900);      // 3 s where the theme moves
    EXPECT_EQ(homeReadyMs(5000, 0, true), 6000);         // nobody touched it: its slide-in is not waited for

    // The condition and the pace together: the time is not counted twice.
    Ahead a(Ahead::kHomePace);
    auto ram = [] { return 900L; };
    const long long key = 20000, ready = homeReadyMs(5000, key, false);
    auto at = [&](long long now) { return a.next(now, now >= ready, true, ram); };
    EXPECT_EQ(at(key + 1), Ahead::Do::Nothing);
    EXPECT_EQ(at(key + 399), Ahead::Do::Nothing);
    EXPECT_EQ(at(key + 400), Ahead::Do::Part);
}

TEST(HomeAhead, GivesWayToMovement) {
    Ahead a(Ahead::kHomePace);
    auto ram = [] { return 900L; };
    EXPECT_EQ(a.next(1000, false, true, ram), Ahead::Do::Nothing);   // still starting, or scrolling
    EXPECT_EQ(a.waitMs(1000, true, 1000), 1000);                     // which wakes nothing
    EXPECT_EQ(a.next(1500, true, true, ram), Ahead::Do::Part);
    EXPECT_EQ(a.sliceMs(), 4);
    a.ran(1500, 1504);
    EXPECT_EQ(a.waitMs(1504, true, 1000), Ahead::kRestMs);
    EXPECT_EQ(a.next(1510, true, true, ram), Ahead::Do::Nothing);    // a frame's rest
    EXPECT_EQ(a.next(1520, true, true, ram), Ahead::Do::Part);
    EXPECT_EQ(a.next(1530, false, true, ram), Ahead::Do::Nothing);   // a press: at once out of the way
    EXPECT_EQ(a.next(2000, true, true, ram), Ahead::Do::Part);
    a.ran(2000, 2030, true);                                         // no game to leave the GPU to
    EXPECT_EQ(a.next(2060, true, true, ram), Ahead::Do::Part);
}

TEST(HomeAhead, AShortOfRamHomeIsNotKeptAwake) {
    Ahead a(Ahead::kHomePace);
    long mb = Ahead::kHomePace.buildMb - 1;
    int looks = 0;
    auto ram = [&] { looks++; return mb; };
    EXPECT_EQ(a.next(400, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.waitMs(400, true, 1000), 1000);
    EXPECT_EQ(a.next(1400, true, true, ram), Ahead::Do::Nothing);
    EXPECT_EQ(looks, 1);
    mb = 500;
    EXPECT_EQ(a.next(5400, true, true, ram), Ahead::Do::Part);
    mb = 100;
    EXPECT_EQ(a.next(6400, true, true, ram), Ahead::Do::Drop);       // nothing more until a press
    EXPECT_EQ(a.waitMs(6400, true, 1000), 1000);
    EXPECT_EQ(a.next(60000, true, true, ram), Ahead::Do::Nothing);
}

// 120 to 220 MB free: no reason to begin, but what a press has begun is finished.
TEST(HomeAhead, APressWithLittleRamIsFinished) {
    Ahead a(Ahead::kHomePace);
    long mb = 150;
    auto ram = [&] { return mb; };
    EXPECT_EQ(a.next(1000, true, true, ram), Ahead::Do::Nothing);
    a.opened();
    EXPECT_EQ(a.next(1400, true, true, ram), Ahead::Do::Part);
    a.ran(1400, 1404);
    EXPECT_EQ(a.waitMs(1404, true, 1000), Ahead::kRestMs);           // and the home is kept up for it
    EXPECT_EQ(a.next(1420, true, true, ram), Ahead::Do::Part);
    mb = 110;                                                        // looked at every second
    EXPECT_EQ(a.next(2500, true, true, ram), Ahead::Do::Drop);
}

TEST(HomeAhead, APressWithHardlyAnyRamGetsNoMoreThanItsPicture) {
    Ahead a(Ahead::kHomePace);
    long mb = 100;
    auto ram = [&] { return mb; };
    a.opened();
    EXPECT_EQ(a.next(1000, true, true, ram), Ahead::Do::Drop);
    EXPECT_EQ(a.next(1500, true, true, ram), Ahead::Do::Nothing);
    mb = 400;                                                        // a later press finds room again
    a.opened();
    EXPECT_EQ(a.next(9000, true, true, ram), Ahead::Do::Part);
}

// Built and not opened yet: the RAM is still looked at, in passes the loop makes anyway.
TEST(HomeAhead, AnUnopenedMenuIsGivenBackWhenRamRunsShort) {
    Ahead a(Ahead::kHomePace);
    long mb = 500;
    auto ram = [&] { return mb; };
    ASSERT_EQ(a.next(1000, true, true, ram), Ahead::Do::Part);
    EXPECT_EQ(a.next(3000, true, false, ram), Ahead::Do::Nothing);   // all built
    EXPECT_EQ(a.waitMs(3000, false, 1000), 1000);
    mb = 80;
    EXPECT_EQ(a.next(7900, true, false, ram), Ahead::Do::Nothing);
    EXPECT_EQ(a.next(8000, true, false, ram), Ahead::Do::Drop);
}

TEST(HomeAhead, AnEventsAgeInEitherClock) {
    const long long real = 1798500000000LL, mono = 90000;
    EXPECT_EQ(eventAgeMs(real - 240, real, mono), 240);              // evdev's own
    EXPECT_EQ(eventAgeMs(mono - 35, real, mono), 35);                // the menu feed's
    EXPECT_EQ(eventAgeMs(real, real, mono), 0);
    EXPECT_EQ(eventAgeMs(0, real, mono), 0);                         // not stamped
    EXPECT_EQ(eventAgeMs(real + 900, real, mono), 0);                // the clock was set back meanwhile
    EXPECT_EQ(eventAgeMs(real - 3600000, real, mono), 0);            // or forward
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

// The owner, 2026-12-28: "Keep the fade in short". Over a game alone; the home's entrance stays.
TEST(OverlayFade, ShortOverAnApp) {
    EXPECT_EQ(fadeMs(true, -1), 150);        // nothing set
    EXPECT_EQ(fadeMs(true, 520), 520);       // the look before it back
    EXPECT_EQ(fadeMs(true, 0), 0);
    EXPECT_EQ(fadeMs(true, 90000), kFadeMostMs);
}

TEST(OverlayFade, TheHomeKeepsItsEntrance) {
    EXPECT_EQ(fadeMs(false, -1), 520);
    EXPECT_EQ(fadeMs(false, 0), 520);        // the setting is for over an app
}

// The Quick Menu over a game waited for lists it does not show: after a minute the folders of every system
// were looked for again before its first frame. They are read behind the picture, a step in each frame.
TEST(LateLists, AStepInEachFrameOnceThePictureIsUpAndFadedIn) {
    using S = LateLists::Step;
    LateLists l;
    EXPECT_FALSE(l.pending());                                               // never raised
    EXPECT_EQ(l.now(true, 5, false, false), LateLists::Do::Nothing);
    l.arm();
    EXPECT_EQ(l.now(true, 0, false, false), LateLists::Do::Nothing);         // no picture yet
    EXPECT_EQ(l.now(true, 1, true, false), LateLists::Do::Nothing);          // it fades in
    std::vector<S> order;
    for (int frame = 2; l.pending() && frame < 50; frame++) {
        ASSERT_EQ(l.now(true, frame, false, false), LateLists::Do::Step);
        order.push_back(l.step());
        l.ran(l.step() == S::Folders && order.size() < 4);                   // the folders take three parts
    }
    EXPECT_EQ(order, (std::vector<S>{S::Edits, S::Folders, S::Folders, S::Folders, S::Store, S::ThemeSet,
                                     S::Collections, S::Flags}));
    l.ran(false);                                                            // nothing after the last
    EXPECT_EQ(l.step(), S::Done);
}

TEST(LateLists, AllAtOnceWhereGamesAreShown) {
    LateLists l;
    l.arm();
    EXPECT_EQ(l.now(true, 0, false, true), LateLists::Do::All);              // raised into a game list
    EXPECT_EQ(l.now(true, 3, true, true), LateLists::Do::All);               // left the menu while it fades in
    EXPECT_EQ(l.now(false, 3, false, true), LateLists::Do::Nothing);         // not up
}

TEST(LateLists, AMenuClosedEarlyStartsAgainAtTheNextRaise) {
    LateLists l;
    l.arm();
    l.ran(false);
    l.ran(false);
    ASSERT_EQ(l.step(), LateLists::Step::Store);
    EXPECT_EQ(l.now(false, 9, false, false), LateLists::Do::Nothing);        // hidden: nothing goes on behind the game
    EXPECT_TRUE(l.pending());
    l.arm();
    EXPECT_EQ(l.step(), LateLists::Step::Edits);
}

namespace {
long long gNow = 0;
long long testClock() { return gNow; }

// A picture of n things, each taking `cost` ms the first time it is drawn; what was drawn, part by part.
std::vector<std::vector<int>> rehearse(Rehearsal& r, int n, int budgetMs, int cost) {
    std::vector<std::vector<int>> parts;
    bool more = true;
    for (int part = 0; more && part < 1000; part++) {
        r.begin(part, testClock, budgetMs);
        parts.emplace_back();
        for (int i = 0; i < n; i++) {
            const Rehearsal::Share share(r);
            if (!share) continue;
            gNow += cost;
            parts.back().push_back(i);
        }
        more = r.end();
    }
    return parts;
}
}  // namespace

// The Quick Menu's first picture (28 to 63 ms on the RG ARC-D) is drawn once behind the game, in parts.
TEST(Rehearsal, EachThingIsDrawnOnceAndNoPartGoesOnPastItsTime) {
    Rehearsal r;
    using P = std::vector<std::vector<int>>;
    EXPECT_EQ(rehearse(r, 7, 8, 3), (P{{0, 1, 2}, {3, 4, 5}, {6}}));         // 0, 3 and 6 ms: begun within 8
    EXPECT_EQ(r.drawn(), 7);
    EXPECT_FALSE(r.on());
    EXPECT_EQ(rehearse(r, 3, 8, 0), (P{{0, 1, 2}}));                         // again, from the start
    EXPECT_EQ(rehearse(r, 0, 8, 3), (P{{}}));                                // an empty menu
}

TEST(Rehearsal, AThingLongerThanAPartStillGetsDone) {
    Rehearsal r;
    using P = std::vector<std::vector<int>>;
    EXPECT_EQ(rehearse(r, 3, 8, 40), (P{{0}, {1}, {2}}));
}

TEST(Rehearsal, TheTimeRunsFromThePartsOwnFirstThing) {
    Rehearsal r;
    r.begin(0, testClock, 8);
    gNow += 100;   // the layout before it
    { const Rehearsal::Share s(r); EXPECT_TRUE((bool)s); }
    { const Rehearsal::Share s(r); EXPECT_TRUE((bool)s); }
    gNow += 8;
    { const Rehearsal::Share s(r); EXPECT_FALSE((bool)s); }
    gNow -= 8;
    { const Rehearsal::Share s(r); EXPECT_FALSE((bool)s); }                  // and nothing after the first left out
    EXPECT_TRUE(r.end());
}

// A glowing label draws its text itself: one thing, or the parts would count differently.
TEST(Rehearsal, WhatAThingDrawsItselfCountsAsIt) {
    Rehearsal r;
    for (int part = 0; part < 2; part++) {
        r.begin(part, testClock, 8);
        for (int i = 0; i < 2; i++) {
            const Rehearsal::Share label(r);
            EXPECT_EQ((bool)label, i == part) << part << i;
            if (!label) continue;
            gNow += 9;
            const Rehearsal::Share text(r);
            EXPECT_TRUE((bool)text);
        }
        EXPECT_EQ(r.end(), part == 0);
    }
    EXPECT_EQ(r.drawn(), 2);
}

TEST(Rehearsal, OutsideItEverythingIsDrawn) {
    Rehearsal r;
    for (int i = 0; i < 3; i++) {
        const Rehearsal::Share s(r);
        EXPECT_TRUE((bool)s);
    }
    EXPECT_EQ(r.drawn(), 0);
}

TEST(Rehearsal, APictureThatNeverEndsTheSameWayIsLeft) {
    Rehearsal r;
    EXPECT_EQ((int)rehearse(r, 5000, 8, 20).size(), Rehearsal::kMostParts);
}

TEST(Rehearsal, AgainOnlyForAnotherLook) {
    EXPECT_FALSE(rehearseAgain(true, true, "xmb en", "xmb en"));
    EXPECT_TRUE(rehearseAgain(true, true, "xmb en", "xmb de"));              // the language changed
    EXPECT_TRUE(rehearseAgain(true, true, "", "xmb en"));                    // built, and never drawn
    EXPECT_FALSE(rehearseAgain(false, true, "", "xmb en"));                  // the build comes first, and ends with it
    EXPECT_FALSE(rehearseAgain(true, false, "", "xmb en"));                  // given back: the next raise loads it
}
