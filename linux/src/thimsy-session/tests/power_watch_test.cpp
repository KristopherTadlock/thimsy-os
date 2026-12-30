// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PowerWatch (core/PowerWatch.h, OA-17) with a fake clock and a fake key state: the 7 s orderly
// shutdown, the 12 s forced one, the 60 s emergency, a hold let go early, a release the session
// missed, a shutdown Nano started, and a hold across a suspend.
#include <utility>
#include <vector>

#include "core/PowerWatch.h"
#include "gtest/gtest.h"

using namespace thimsy::session;

namespace {

// Ticks the watch at each deadline up to `until` (as the session's loop does) and gathers the steps.
// underway(now) and physical(now) stand in for the store and EVIOCGKEY.
template <class Underway, class Physical>
std::vector<std::pair<Ms, PowerStep>> run(PowerWatch* w, Ms until, Underway underway, Physical physical) {
    std::vector<std::pair<Ms, PowerStep>> out;
    for (int guard = 0; guard < 10000; ++guard) {
        const Ms d = w->nextDeadline();
        if (d == kNever || d > until) break;
        for (PowerStep s : w->onTick(d, physical(d), underway(d))) out.push_back({d, s});
    }
    return out;
}

KeyState unknown(Ms) { return KeyState::Unknown; }

}  // namespace

TEST(PowerWatch, NothingIsReadWhileTheKeyIsUp) {
    PowerWatch w;
    EXPECT_EQ(w.nextDeadline(), kNever);
    w.onKey(true, 1000);
    w.onKey(false, 1500);
    EXPECT_EQ(w.nextDeadline(), kNever);
}

TEST(PowerWatch, SevenSecondsStartTheOrderlyShutdownThenTheGuard) {
    PowerWatch w;
    w.onKey(true, 1000);
    EXPECT_EQ(w.nextDeadline(), 8000);
    bool started = false;
    auto steps = run(&w, 8000, [&](Ms) { return started; }, unknown);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].first, 8000);
    EXPECT_EQ(steps[0].second, PowerStep::Orderly);
    EXPECT_TRUE(w.triggered());
    // The session sets its flag: the next poll (250 ms) starts the guard; nothing forced at 12 s.
    started = true;
    steps = run(&w, 30000, [&](Ms) { return started; }, unknown);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].first, 8250);
    EXPECT_EQ(steps[0].second, PowerStep::Guard);
    EXPECT_EQ(w.underwaySince(), 8250);
    // 60 s later, still running: the emergency, once.
    EXPECT_EQ(w.nextDeadline(), 68250);
    steps = run(&w, 200000, [&](Ms) { return true; }, unknown);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].first, 68250);
    EXPECT_EQ(steps[0].second, PowerStep::Emergency);
    EXPECT_EQ(w.nextDeadline(), kNever);
    EXPECT_STREQ(toString(PowerStep::Emergency), "emergency");
}

TEST(PowerWatch, LetGoBeforeSevenSecondsDoesNothing) {
    PowerWatch w;
    w.onKey(true, 0);
    EXPECT_TRUE(w.onTick(6999, KeyState::Unknown, false).empty());
    w.onKey(false, 6990);
    EXPECT_EQ(w.nextDeadline(), kNever);
    EXPECT_FALSE(w.triggered());
}

TEST(PowerWatch, AMissedReleaseIsCaughtByTheKernelsState) {
    PowerWatch w;
    w.onKey(true, 0);   // the release never came through the events
    auto steps = run(&w, 20000, [](Ms) { return false; }, [](Ms) { return KeyState::Up; });
    EXPECT_TRUE(steps.empty());
    EXPECT_FALSE(w.held());
    EXPECT_EQ(w.nextDeadline(), kNever);
}

TEST(PowerWatch, TheKeyStillDownInTheKernelKeepsTheHold) {
    PowerWatch w;
    w.onKey(true, 0);
    auto steps = run(&w, 7000, [](Ms) { return false; }, [](Ms) { return KeyState::Down; });
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].second, PowerStep::Orderly);
}

TEST(PowerWatch, TwelveSecondsWithNothingUnderWayForceOne) {
    PowerWatch w;
    w.onKey(true, 0);
    // The orderly shutdown never shows as under way (it could not start).
    auto steps = run(&w, 13000, [](Ms) { return false; }, unknown);
    ASSERT_EQ(steps.size(), 3u);
    EXPECT_EQ(steps[0].second, PowerStep::Orderly);
    EXPECT_EQ(steps[0].first, 7000);
    EXPECT_EQ(steps[1].second, PowerStep::Forced);
    EXPECT_EQ(steps[1].first, 12000);
    EXPECT_EQ(steps[2].second, PowerStep::Guard);
    EXPECT_EQ(w.underwaySince(), 12000);
    EXPECT_EQ(w.nextDeadline(), 72000);
}

TEST(PowerWatch, LetGoAfterSevenSecondsWithNothingUnderWayStartsOver) {
    PowerWatch w;
    w.onKey(true, 0);
    auto steps = run(&w, 7000, [](Ms) { return false; }, unknown);
    ASSERT_EQ(steps.size(), 1u);
    w.onKey(false, 9000);
    steps = run(&w, 13000, [](Ms) { return false; }, unknown);
    EXPECT_TRUE(steps.empty());   // no forced shutdown: the key was let go
    EXPECT_FALSE(w.triggered());
    EXPECT_EQ(w.nextDeadline(), kNever);
    // A new hold counts from its own press.
    w.onKey(true, 20000);
    EXPECT_EQ(w.nextDeadline(), 27000);
}

TEST(PowerWatch, AShutdownNanoStartedIsWatchedNotStartedAgain) {
    PowerWatch w;
    w.onKey(true, 0);
    // Nano's power menu (the 3 s press) shut down at 5 s: under way before the 7 s mark.
    auto steps = run(&w, 80000, [](Ms t) { return t >= 5000; }, unknown);
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_EQ(steps[0].second, PowerStep::Guard);
    EXPECT_EQ(steps[0].first, 7000);
    EXPECT_EQ(steps[1].second, PowerStep::Emergency);
    EXPECT_EQ(steps[1].first, 67000);
}

TEST(PowerWatch, ASuspendEndsAHoldButNotAShutdownUnderWay) {
    PowerWatch w;
    w.onKey(true, 0);
    w.noteResumed(3000);   // the press slept the device: its hold is over
    EXPECT_EQ(w.nextDeadline(), kNever);

    PowerWatch u;
    u.onKey(true, 0);
    run(&u, 8000, [](Ms t) { return t >= 7000; }, unknown);
    ASSERT_GE(u.underwaySince(), 0);
    u.noteResumed(9000);
    EXPECT_NE(u.nextDeadline(), kNever);   // the 60 s guard goes on
}

// rcK reads the times with /proc/uptime's two decimals.
TEST(PowerWatch, ShutdownLineHasUptimesDecimals) {
    EXPECT_EQ(shutdownLine("reboot", 19735, 19740), "reboot 19.73 19.74\n");
    EXPECT_EQ(shutdownLine("poweroff", 5000, 3605019), "poweroff 5.00 3605.01\n");
}

TEST(PowerWatch, EveryPressStartsANewHold) {
    PowerWatch w;
    w.onKey(true, 0);
    w.onKey(true, 5000);   // a release was missed between them
    EXPECT_EQ(w.nextDeadline(), 12000);
}
