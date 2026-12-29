#include <gtest/gtest.h>

#include "NanoLaunchGuard.h"

using namespace nanolaunchguard;

namespace {
const char* kRa = "com.retroarch.aarch64";
const char* kPpsspp = "org.ppsspp.ppsspp";
const char* kBrave = "com.brave.browser";

Input make(const std::string& target, const std::string& oldPkg, Drew drew = Drew::Unknown) {
    Input in;
    in.target = target;
    in.old.pkg = oldPkg;
    in.old.escApp = isEscApp(oldPkg);
    in.old.drew = drew;
    return in;
}
}  // namespace

TEST(LaunchGuard, NothingRunningNothingToDo) {
    EXPECT_EQ(decide(make(kRa, "")).step, Step::Nothing);
    Input in = make(kRa, kRa);
    in.old.running = false;   // a stale record: no process
    EXPECT_EQ(decide(in).step, Step::Nothing);
}

TEST(LaunchGuard, TheSameLiveSessionIsResumedNotKilled) {
    Input in = make(kRa, kRa, Drew::Yes);
    in.sameSession = true;
    EXPECT_EQ(decide(in).step, Step::Resume);
    in.old.drew = Drew::Unknown;   // started outside Nano: still resumed
    EXPECT_EQ(decide(in).step, Step::Resume);
}

TEST(LaunchGuard, ADifferentGameOfTheRunningEmulatorSavesFirst) {
    // Another ROM with RetroArch: the same package, not the same session.
    Decision d = decide(make(kRa, kRa, Drew::Yes));
    EXPECT_EQ(d.step, Step::EscThenForceStop);
    EXPECT_EQ(d.escWaitMs, kEscWaitMs);
    // Another emulator replaces it: it saves too.
    EXPECT_EQ(decide(make(kPpsspp, kRa, Drew::Yes)).step, Step::EscThenForceStop);
    // Any other app has no ESC save to wait for, a DS player the user installed included.
    EXPECT_FALSE(isEscApp("org.example.ds"));
    EXPECT_EQ(decide(make(kRa, "org.example.ds", Drew::Unknown)).step, Step::ForceStopNow);
}

TEST(LaunchGuard, AnInstanceThatNeverDrewAWindowIsStoppedAtOnce) {
    // The owner's hang: RetroArch's record with no window, the next game queued behind it.
    Decision d = decide(make(kRa, kRa, Drew::No));
    EXPECT_EQ(d.step, Step::ForceStopNow);
    EXPECT_EQ(d.escWaitMs, 0);
    EXPECT_EQ(decide(make(kPpsspp, kRa, Drew::No)).step, Step::ForceStopNow);
    EXPECT_EQ(decide(make(kBrave, kPpsspp, Drew::No)).step, Step::ForceStopNow);
    // It is not resumed even when it is the same session.
    Input in = make(kRa, kRa, Drew::No);
    in.sameSession = true;
    EXPECT_EQ(decide(in).step, Step::ForceStopNow);
}

TEST(LaunchGuard, KeepRunningAppsDoNotBlockAnotherLaunch) {
    Input in = make(kPpsspp, kBrave);
    in.old.keepAlive = true;
    EXPECT_EQ(decide(in).step, Step::LeaveRunning);
    // Even one that hangs: left alone for another package ...
    in.old.drew = Drew::No;
    EXPECT_EQ(decide(in).step, Step::LeaveRunning);
    // ... but it cannot be started over its own dead instance.
    Input same = make(kBrave, kBrave, Drew::No);
    same.old.keepAlive = true;
    EXPECT_EQ(decide(same).step, Step::ForceStopNow);
    // Its warm start (the same package, responsive) is not a kill.
    Input warm = make(kBrave, kBrave);
    warm.old.keepAlive = true;
    EXPECT_EQ(decide(warm).step, Step::Nothing);
}

TEST(LaunchGuard, AStandaloneAppIsStoppedUnlessKept) {
    EXPECT_EQ(decide(make(kRa, kPpsspp)).step, Step::ForceStopNow);
    EXPECT_EQ(decide(make(kRa, kPpsspp, Drew::Yes)).step, Step::ForceStopNow);
    EXPECT_EQ(decide(make(kBrave, kPpsspp, Drew::Unknown)).escWaitMs, 0);
}

TEST(LaunchGuard, TheDualScreenPanelAppIsNeverEscClosedAndKeepsItsRule) {
    Input in = make(kRa, kBrave);
    in.old.onPanel = true;
    EXPECT_EQ(decide(in).step, Step::ForceStopNow);
    in.old.keepAlive = true;
    EXPECT_EQ(decide(in).step, Step::LeaveRunning);
    // Only a RetroArch-like package on the panel is still not asked to save with ESC.
    Input odd = make(kPpsspp, kRa, Drew::Yes);
    odd.old.onPanel = true;
    EXPECT_EQ(decide(odd).step, Step::ForceStopNow);
}

TEST(LaunchGuard, WhatTheOldAppDrew) {
    // Nano launched RetroArch at 1000 ms.
    EXPECT_EQ(drewFrom(kRa, kRa, kRa, 1000, 3000), Drew::Yes);
    EXPECT_EQ(drewFrom(kRa, kRa, "", 1000, 5000), Drew::Unknown);            // 4 s: still starting
    EXPECT_EQ(drewFrom(kRa, kRa, "", 1000, 1000 + kNeverDrewMs), Drew::No);   // 20 s: stuck
    EXPECT_EQ(drewFrom(kRa, kRa, kBrave, 1000, 40000), Drew::No);             // another app's window is not its
    EXPECT_EQ(drewFrom(kRa, kBrave, "", 1000, 40000), Drew::Unknown);         // not the app Nano launched
    EXPECT_EQ(drewFrom(kRa, kRa, "", 0, 40000), Drew::Unknown);               // no start time: unknown
    EXPECT_EQ(drewFrom("", kRa, "", 1000, 40000), Drew::Unknown);
}

TEST(LaunchGuard, TheLaunchedAppIsUsedOnlyWhereTheOverlayHasNoRecord) {
    // Another package that Nano launched and lost track of (the Back hold clears the overlay's record).
    EXPECT_TRUE(useLaunchedApp(kPpsspp, true, kRa, "", true, Drew::Unknown));
    // Not when nothing was launched, or no app is started (a move between screens).
    EXPECT_FALSE(useLaunchedApp(kPpsspp, false, kRa, "", true, Drew::Unknown));
    EXPECT_FALSE(useLaunchedApp(kPpsspp, true, kRa, "", false, Drew::Unknown));
    EXPECT_FALSE(useLaunchedApp("", true, kRa, "", true, Drew::Unknown));
    // Never the second screen's app.
    EXPECT_FALSE(useLaunchedApp(kBrave, true, kRa, kBrave, true, Drew::Unknown));
    // The same package: a game that was left saving or never drew, not a kept app's warm start.
    EXPECT_TRUE(useLaunchedApp(kRa, true, kRa, "", true, Drew::Unknown));
    EXPECT_TRUE(useLaunchedApp(kBrave, true, kBrave, "", true, Drew::No));
    EXPECT_FALSE(useLaunchedApp(kBrave, true, kBrave, "", true, Drew::Unknown));
    EXPECT_FALSE(useLaunchedApp(kBrave, true, kBrave, "", true, Drew::Yes));
}

TEST(LaunchGuard, AStuckLaunchIsGivenUpAfterTwelveSeconds) {
    EXPECT_FALSE(startFailed(true, false, false, kStartWatchMs));        // not past it yet
    EXPECT_TRUE(startFailed(true, false, false, kStartWatchMs + 1));
    EXPECT_FALSE(startFailed(true, true, false, 60000));                 // it drew
    EXPECT_FALSE(startFailed(false, false, false, 60000));               // a warm start is not watched
    EXPECT_FALSE(startFailed(true, false, true, 60000));                 // the old app is still closing
}

// Linux: an emulator whose definition asks for 60 s, started over a running game.
TEST(LaunchGuard, AStartMayTakeAsLongAsThePlatformSays) {
    StartLimit limit;
    EXPECT_EQ(limit.ms, 30000);                      // Android's, unchanged
    EXPECT_EQ(undrawnCeilingMs(limit), 90000);
    limit.ms = 60000;
    EXPECT_FALSE(startFailed(true, false, false, 31000, limit));
    EXPECT_TRUE(startFailed(true, false, false, 61000, limit));
    limit.ms = 300000;                               // the most a definition may ask for
    EXPECT_GT(undrawnCeilingMs(limit), limit.ms);    // the backstop never comes before the give-up
}

// Linux: a port that unpacks without a picture, or draws where the hook does not see it. The overlay goes
// at the limit and the port runs on.
TEST(LaunchGuard, AStartThatIsLeftRunningIsNeverGivenUp) {
    StartLimit limit;
    limit.ms = 60000;
    limit.leaveRunning = true;
    EXPECT_FALSE(startFailed(true, false, false, 61000, limit));
    EXPECT_FALSE(startFailed(true, false, false, 600000, limit));
    EXPECT_EQ(undrawnCeilingMs(limit), 60000);
}

TEST(LaunchGuard, TheOverlayDropsOnlyOnAnAppThatDrew) {
    EXPECT_TRUE(launchReady(true, true, true));
    EXPECT_FALSE(launchReady(true, false, true));    // the hung record is the resumed activity too
    EXPECT_TRUE(launchReady(false, false, true));    // a warm start: the foreground app is enough
    EXPECT_FALSE(launchReady(false, true, false));
}

TEST(LaunchGuard, AFailedLaunchIsCalledAGameOrAnApp) {
    EXPECT_TRUE(launchIsGame(kRa, "/roms/snes/a.sfc"));
    EXPECT_TRUE(launchIsGame(kRa, ""));                 // RetroArch with no record of the ROM
    EXPECT_TRUE(launchIsGame(kPpsspp, "/roms/psp/a.iso"));
    EXPECT_FALSE(launchIsGame(kPpsspp, ""));            // PPSSPP on its own menu
    EXPECT_FALSE(launchIsGame(kBrave, ""));
}
