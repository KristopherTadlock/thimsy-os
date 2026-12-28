// What waits while emulator files move to the microSD card (NanoMoveGate.h): only what the move
// touches, a slow card noticed, a big move offered instead of run silently, and a launch waiting
// for the card to mount. Test 43: Android Settings was refused for the 51 s a silent move of
// hakuX's 726 MB ran.

#include <gtest/gtest.h>

#include "NanoMoveGate.h"

using namespace android::nanomovegate;

namespace {
const char* const kSettings = "com.android.settings";
const char* const kHakux = "com.rfandango.haku_x";
const char* const kRetroArch = "com.retroarch.aarch64";
const std::vector<std::string> kMovingHakux = {kHakux};
constexpr uint64_t kMB = 1ull << 20;
}  // namespace

TEST(MoveGate, SettingsAndPlainAppsNeverWait) {
    // The owner's case: this Nano moves hakuX's files.
    EXPECT_FALSE(launchWaits(kSettings, false, true, kMovingHakux, false));
    EXPECT_FALSE(launchWaits("org.mozilla.firefox", false, true, kMovingHakux, false));
    // The other Nano's move, or a sync: still not an emulator.
    EXPECT_FALSE(launchWaits(kSettings, false, false, {}, true));
    EXPECT_FALSE(launchWaits("com.android.tv.settings", false, true, kMovingHakux, true));
}

TEST(MoveGate, OnlyTheEmulatorsWhoseFilesMoveWait) {
    EXPECT_TRUE(launchWaits(kHakux, false, true, kMovingHakux, false));
    // An emulator this move leaves alone starts.
    EXPECT_FALSE(launchWaits(kRetroArch, false, true, kMovingHakux, false));
    // The other Nano's move or a sync: every emulator waits (which it moves is not known here).
    EXPECT_TRUE(launchWaits(kRetroArch, false, false, {}, true));
    EXPECT_TRUE(launchWaits("com.seedlessds.app", false, false, {}, true));
    EXPECT_TRUE(launchWaits("me.magnum.melondualds", false, false, {}, true));
}

TEST(MoveGate, GamesWaitForAnyMove) {
    EXPECT_TRUE(launchWaits(kRetroArch, true, true, kMovingHakux, false));
    EXPECT_TRUE(launchWaits(kRetroArch, true, false, {}, true));
}

// A frontend the player installed (ES-DE, Daijisho) opened from the overlay during the quiet move after
// a game: it can start Dolphin or hakuX past Nano's gate, so it waits as a game does.
TEST(MoveGate, FrontendsWaitLikeAGame) {
    for (const char* fe : {"org.es_de.frontend", "com.magneticchen.daijishou"}) {
        EXPECT_TRUE(isFrontendPkg(fe)) << fe;
        EXPECT_FALSE(isEmulatorPkg(fe)) << fe;
        EXPECT_TRUE(launchWaits(fe, false, true, kMovingHakux, false)) << fe;
        EXPECT_TRUE(launchWaits(fe, false, false, {}, true)) << fe;
        EXPECT_FALSE(launchWaits(fe, false, false, {}, false)) << fe;   // no move: at once
    }
    EXPECT_FALSE(isFrontendPkg(kSettings));
    EXPECT_FALSE(isFrontendPkg(kRetroArch));
}

TEST(MoveGate, NothingWaitsWithoutAMove) {
    EXPECT_FALSE(launchWaits(kHakux, true, false, kMovingHakux, false));
    EXPECT_FALSE(launchWaits(kHakux, false, false, {}, false));
}

TEST(MoveGate, EveryEmulatorIsKnown) {
    for (const char* pkg : {"com.retroarch.aarch64", "org.ppsspp.ppsspp", "com.flycast.emulator",
                            "org.mupen64plusae.v3.fzurita", "com.armsx2", "org.scummvm.scummvm", "org.vita3k.emulator",
                            "org.dolphinemu.dolphinemu", "org.azahar_emu.azahar", "com.rfandango.haku_x",
                            "com.seedlessds.app", "me.magnum.melondualds"})
        EXPECT_TRUE(isEmulatorPkg(pkg)) << pkg;
    EXPECT_FALSE(isEmulatorPkg(kSettings));
    EXPECT_FALSE(isEmulatorPkg("org.example.ds"));   // no emulator of the image: Nano moves nothing of it
    EXPECT_FALSE(isEmulatorPkg(""));
}

TEST(MoveGate, ABigQuietMoveIsOffered) {
    // hakuX's 726 MB: offered, not moved.
    std::vector<int> offered;
    EXPECT_TRUE(quietGroupsKept({{12, 726 * kMB}}, kQuietMoveMaxBytes, &offered).empty());
    EXPECT_EQ(std::vector<int>({12}), offered);
    // A first run's settings move silently.
    offered.clear();
    EXPECT_EQ(std::vector<int>({2}), quietGroupsKept({{2, 3 * kMB}}, kQuietMoveMaxBytes, &offered));
    EXPECT_TRUE(offered.empty());
}

TEST(MoveGate, SmallGroupsMoveWhileTheTotalFits) {
    std::vector<int> offered;
    const auto kept = quietGroupsKept({{0, 40 * kMB}, {12, 726 * kMB}, {2, 20 * kMB}, {10, 10 * kMB}},
                                      kQuietMoveMaxBytes, &offered);
    EXPECT_EQ(std::vector<int>({0, 2}), kept);   // 60 MB; Dolphin's 10 MB more would pass 64 MB
    EXPECT_EQ(std::vector<int>({12, 10}), offered);
    // Exactly the cap still moves.
    offered.clear();
    EXPECT_EQ(std::vector<int>({1}), quietGroupsKept({{1, kQuietMoveMaxBytes}}, kQuietMoveMaxBytes, &offered));
    EXPECT_TRUE(quietGroupsKept({{3, kQuietMoveMaxBytes + 1}}, kQuietMoveMaxBytes, nullptr).empty());
}

TEST(MoveGate, AStalledMoveIsSlowOnlyWhileALaunchWaits) {
    MoveWatch w;
    EXPECT_FALSE(w.slow(true, 0));   // not started
    w.start(1000);
    w.progress(5 * kMB, 2000);
    EXPECT_FALSE(w.slow(true, 2000 + kStallMs - 1));
    EXPECT_TRUE(w.slow(true, 2000 + kStallMs));
    EXPECT_FALSE(w.slow(false, 2000 + kStallMs));   // nobody waits: not yet
    // Bytes moving again: not slow.
    w.progress(6 * kMB, 40000);
    EXPECT_FALSE(w.slow(true, 40000 + kStallMs - 1));
    // The same count is no progress.
    w.progress(6 * kMB, 50000);
    EXPECT_TRUE(w.slow(true, 40000 + kStallMs));
}

TEST(MoveGate, ALongQuietMoveIsSlowEvenWhileItMoves) {
    MoveWatch w;
    w.start(0);
    for (int64_t t = 1000; t < kQuietSlowMs; t += 1000) {
        w.progress((uint64_t)t * 1000, t);
        EXPECT_FALSE(w.slow(false, t));
    }
    w.progress(999 * kMB, kQuietSlowMs);
    EXPECT_TRUE(w.slow(false, kQuietSlowMs));
    w.stop();
    EXPECT_FALSE(w.slow(true, kQuietSlowMs * 2));
}

TEST(MoveGate, ALaunchWaitsForTheCardToMount) {
    CardWait c;
    EXPECT_TRUE(c.waits(true, false, 5000));
    EXPECT_TRUE(c.waits(true, false, 5000 + kCardWaitMs - 1));
    EXPECT_FALSE(c.waits(true, true, 5000 + kCardWaitMs - 1));   // mounted
    EXPECT_FALSE(c.timedOut());
    EXPECT_FALSE(c.waits(true, false, 30000));   // seen once: a card taken out later is not waited for
}

TEST(MoveGate, TheCardWaitEndsAfter15Seconds) {
    CardWait c;
    EXPECT_TRUE(c.waits(true, false, 0));
    EXPECT_FALSE(c.waits(true, false, kCardWaitMs));
    EXPECT_TRUE(c.timedOut());
    EXPECT_FALSE(c.waits(true, false, kCardWaitMs + 1));   // never again in this Nano
}

// emuCardWaiting with no card adopted (an adoption that did not finish): the slot's volume is no longer on
// its way once it is mounted, a moment before apps can reach it. A launch that waits goes on waiting.
TEST(MoveGate, AWaitThatBeganIsKnownUntilItEnds) {
    CardWait c;
    EXPECT_FALSE(c.waiting());
    EXPECT_FALSE(c.waits(false, false, 0));   // no card on its way: none begins
    EXPECT_FALSE(c.waiting());
    EXPECT_TRUE(c.waits(true, false, 1000));
    EXPECT_TRUE(c.waiting());
    EXPECT_TRUE(c.waits(c.waiting(), false, 2000));   // mounted, not reachable yet
    EXPECT_FALSE(c.waits(true, true, 3000));
    EXPECT_FALSE(c.waiting());
    CardWait out;   // the card pulled out meanwhile: 15 s in all
    EXPECT_TRUE(out.waits(true, false, 0));
    EXPECT_FALSE(out.waits(out.waiting(), false, kCardWaitMs));
    EXPECT_FALSE(out.waiting());
}

TEST(MoveGate, NoCardExpectedNoWait) {
    CardWait c;
    EXPECT_FALSE(c.waits(false, false, 0));
    // Expected later (a removable volume appeared): the wait starts then.
    EXPECT_TRUE(c.waits(true, false, 100000));
    EXPECT_FALSE(c.waits(true, true, 100001));
}
