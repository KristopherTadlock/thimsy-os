// SurfaceFlinger's black backdrop and monitor recovery (GammaMonitorWatch.h, from the Thimsy patch),
// built on the host by tests/unit/test_surfaceflinger_monitor.py against tests/fixtures/nano_gtest.
#include <gtest/gtest.h>

#include "GammaMonitorWatch.h"

using namespace android::gammamonitor;

namespace {

constexpr Nsecs kMs = 1'000'000;
constexpr Nsecs kT0 = 1'000'000 * kMs;

}  // namespace

TEST(GammaMonitorWatch, Constants) {
    EXPECT_EQ(kEmptyHold, 2'000 * kMs);
    EXPECT_EQ(kRefusedFrames, 120u);
    EXPECT_EQ(kPendingTooLong, 2'000 * kMs);
    EXPECT_EQ(kPendingFrames, 30u);
    EXPECT_EQ(kRetry, 10'000 * kMs);
    EXPECT_EQ(kMaxTries, 2);
    EXPECT_EQ(kHealthy, 5'000 * kMs);
}

TEST(GammaMonitorWatch, TheLastFrameStaysThroughAGameStart) {
    // Test 43: a RetroArch start left the monitor empty for 64 frames at 60 Hz.
    Backdrop b;
    EXPECT_FALSE(onComposed(b, kT0, true, 0));
    EXPECT_EQ(b.emptySince, kT0);
    EXPECT_FALSE(onComposed(b, kT0 + 500 * kMs, true, 0));
    EXPECT_EQ(b.emptySince, kT0);   // from the first empty frame
    EXPECT_FALSE(due(b, kT0 + 1'067 * kMs));
    EXPECT_FALSE(onComposed(b, kT0 + 1'067 * kMs, true, 1));   // the game's first frame
    EXPECT_EQ(b.emptySince, 0);
    EXPECT_FALSE(due(b, kT0 + kEmptyHold));
    EXPECT_FALSE(b.shown);
}

TEST(GammaMonitorWatch, AnEmptyMonitorTurnsBlack) {
    // Main Screen = Built-in Screen: the monitor is the second screen, with no app on it.
    Backdrop b;
    onComposed(b, kT0, true, 0);
    EXPECT_FALSE(due(b, kT0 + kEmptyHold - 1));
    EXPECT_TRUE(due(b, kT0 + kEmptyHold));
    b.shown = true;   // what SurfaceFlinger does when it is due
    EXPECT_FALSE(due(b, kT0 + kEmptyHold + 1));
    // It stays while only the backdrop shows.
    EXPECT_FALSE(onComposed(b, kT0 + kEmptyHold + 16 * kMs, true, 0));
    EXPECT_TRUE(b.shown);
}

TEST(GammaMonitorWatch, TheBackdropGoesWhenSomethingShows) {
    Backdrop b;
    onComposed(b, kT0, true, 0);
    b.shown = true;
    EXPECT_TRUE(onComposed(b, kT0 + 3'000 * kMs, true, 1));   // an app opened there
    EXPECT_FALSE(b.shown);
    EXPECT_EQ(b.emptySince, 0);
    EXPECT_FALSE(onComposed(b, kT0 + 3'016 * kMs, true, 1));   // nothing more to rebuild
}

TEST(GammaMonitorWatch, NoBackdropForAMonitorOffOrMirroring) {
    Backdrop b;
    onComposed(b, kT0, true, 0);
    b.shown = true;
    EXPECT_TRUE(onComposed(b, kT0 + 3'000 * kMs, false, 0));   // switched off, or mirror mode
    EXPECT_FALSE(b.shown);
    EXPECT_FALSE(onComposed(b, kT0 + 6'000 * kMs, false, 0));
    EXPECT_FALSE(due(b, kT0 + 9'000 * kMs));
}

TEST(GammaMonitorWatch, RefusedFramesWithALayer) {
    Recovery r;
    for (uint32_t i = 1; i < kRefusedFrames; ++i) EXPECT_FALSE(onPresented(r, true, false));
    EXPECT_TRUE(onPresented(r, true, false));
    EXPECT_TRUE(onPresented(r, true, false));   // still refused
    EXPECT_FALSE(onPresented(r, true, true));   // a present fence ends the run
    EXPECT_EQ(r.refused, 0u);
}

TEST(GammaMonitorWatch, AFrameWithNoLayerIsNoRefusal) {
    Recovery r;
    for (uint32_t i = 0; i < 3 * kRefusedFrames; ++i) EXPECT_FALSE(onPresented(r, false, false));
    for (uint32_t i = 1; i < kRefusedFrames; ++i) onPresented(r, true, false);
    EXPECT_FALSE(onPresented(r, false, false));   // nothing on it: the run starts again
    EXPECT_FALSE(onPresented(r, true, false));
}

TEST(GammaMonitorWatch, APendingFenceNeedsTimeAndLaterFrames) {
    EXPECT_FALSE(pendingTooLong(kT0, 0, 1'000));   // none held
    EXPECT_FALSE(pendingTooLong(kT0 + kPendingTooLong - 1, kT0, kPendingFrames));
    // A composer whose fence signals only when the next frame replaces it: nothing changes for a
    // minute, so no frame comes after it.
    EXPECT_FALSE(pendingTooLong(kT0 + 60'000 * kMs, kT0, 0));
    EXPECT_FALSE(pendingTooLong(kT0 + 60'000 * kMs, kT0, kPendingFrames - 1));
    EXPECT_TRUE(pendingTooLong(kT0 + kPendingTooLong, kT0, kPendingFrames));
}

TEST(GammaMonitorWatch, AStoppedVsyncAloneIsNoStall) {
    // Its frames reach the screen: paced from predicted vsync, as before, never switched off and on.
    EXPECT_FALSE(vsyncStallShowsNothing(kT0, 0, 0));
    EXPECT_FALSE(vsyncStallShowsNothing(kT0 + 60'000 * kMs, 0, kRefusedFrames - 1));
    EXPECT_FALSE(vsyncStallShowsNothing(kT0 + kPendingTooLong - 1, kT0, 0));
    // A frame that never reached the screen (no later frames needed: SurfaceFlinger may hold them
    // back behind its fence), or the composer refusing frames.
    EXPECT_TRUE(vsyncStallShowsNothing(kT0 + kPendingTooLong, kT0, 0));
    EXPECT_TRUE(vsyncStallShowsNothing(kT0, 0, kRefusedFrames));
}

TEST(GammaMonitorWatch, TwoTriesTenSecondsApart) {
    Recovery r;
    r.refused = 50;
    EXPECT_TRUE(tryRecover(r, kT0));
    EXPECT_EQ(r.tries, 1);
    EXPECT_EQ(r.refused, 0u);
    EXPECT_FALSE(tryRecover(r, kT0 + kRetry - 1));
    EXPECT_TRUE(tryRecover(r, kT0 + kRetry));
    EXPECT_EQ(r.tries, 2);
    EXPECT_FALSE(tryRecover(r, kT0 + 10 * kRetry));   // given up on until it shows frames again
    EXPECT_EQ(r.tries, 2);
}

TEST(GammaMonitorWatch, FramesThatReachTheScreenGiveTheTriesBack) {
    Recovery r;
    tryRecover(r, kT0);
    tryRecover(r, kT0 + kRetry);
    const Nsecs back = kT0 + kRetry + 3'000 * kMs;
    onSignalled(r, back);
    onSignalled(r, back + kHealthy - 1);
    EXPECT_EQ(r.tries, 2);
    onSignalled(r, back + kHealthy);
    EXPECT_EQ(r.tries, 0);
    EXPECT_TRUE(tryRecover(r, back + kHealthy + kRetry));
}

TEST(GammaMonitorWatch, AStallEndsAHealthyRun) {
    Recovery r;
    tryRecover(r, kT0);
    onSignalled(r, kT0 + 1'000 * kMs);
    EXPECT_FALSE(tryRecover(r, kT0 + 2'000 * kMs));   // too soon, and the run is over
    EXPECT_EQ(r.healthySince, 0);
    onSignalled(r, kT0 + 3'000 * kMs);
    onSignalled(r, kT0 + 3'000 * kMs + kHealthy - 1);
    EXPECT_EQ(r.tries, 1);   // not 5 s since the stall
}

TEST(GammaMonitorWatch, StallNames) {
    EXPECT_STREQ(name(Stall::Refused), "the composer presents nothing");
    EXPECT_STREQ(name(Stall::NoVblank), "a frame never reached the screen");
    EXPECT_STREQ(name(Stall::NoVsync), "no vsync");
}
