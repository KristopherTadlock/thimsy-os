// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include <signal.h>

#include "core/Ladder.h"
#include "gtest/gtest.h"
#include "stage_test_util.h"

using namespace thimsy::stage;
using stagetest::count;

TEST(Ladder, RetroArchGetsQuitThenSigtermAfter3sThenTheKillAfter3sMore) {
    Ladder l(LadderConfig(), true, true);
    Acts a = l.close(1000);
    EXPECT_EQ(count(a, ActKind::WriteRa, "QUIT"), 1);
    EXPECT_EQ(count(a, ActKind::SignalGame), 0);
    EXPECT_EQ(count(l.onTick(3999), ActKind::SignalGame), 0);
    EXPECT_EQ(l.nextDeadline(), 4000);
    a = l.onTick(4000);
    EXPECT_EQ(l.step(), Ladder::Step::Term);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGCONT), 1);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    a = l.onTick(7000);
    EXPECT_EQ(l.step(), Ladder::Step::Killed);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
    EXPECT_EQ(l.nextDeadline(), 17000);
}

// CU-AUTOSAVE-OFF-3: with quit_press_twice on, the first QUIT only shows "press again"; a second one
// within RetroArch's 3 s quits.
TEST(Ladder, RetroArchGetsQuitAgainOneAndTwoSecondsLater) {
    Ladder l(LadderConfig(), true, true);
    l.close(1000);
    EXPECT_EQ(l.nextDeadline(), 2000);
    EXPECT_TRUE(l.onTick(1999).empty());
    EXPECT_EQ(count(l.onTick(2000), ActKind::WriteRa, "QUIT"), 1);
    EXPECT_EQ(l.nextDeadline(), 3000);
    EXPECT_EQ(count(l.onTick(3000), ActKind::WriteRa, "QUIT"), 1);
    EXPECT_EQ(l.nextDeadline(), 4000);   // no fourth
    EXPECT_TRUE(l.onTick(3500).empty());
}

TEST(Ladder, NoQuitAgainOnceRetroArchHasEnded) {
    Ladder l(LadderConfig(), true, true);
    l.close(0);
    l.mainExited(500);
    EXPECT_TRUE(l.onTick(1000).empty());
}

TEST(Ladder, OtherGamesAreAskedOnce) {
    Ladder l(LadderConfig(), false, true);
    l.close(0);
    EXPECT_EQ(l.nextDeadline(), 3000);
    EXPECT_TRUE(l.onTick(2500).empty());
}

TEST(Ladder, QuitAgainWaitsWhileTheGameIsFrozen) {
    Ladder l(LadderConfig(), true, true);
    l.close(0);
    l.hold(500, true);
    EXPECT_TRUE(l.onTick(5000).empty());
    l.hold(10500, false);
    EXPECT_EQ(l.nextDeadline(), 11000);
    EXPECT_EQ(count(l.onTick(11000), ActKind::WriteRa, "QUIT"), 1);
}

// CU-AUTOSAVE-OFF-2: the state is asked for before the quit, or the quit would not know of it.
TEST(Ladder, CloseSaveAsksForTheStateBeforeQuit) {
    Ladder l(LadderConfig(), true, true);
    Acts a = l.closeSave(0);
    const int save = stagetest::indexOf(a, ActKind::WriteRa, "THIMSY_SAVE_ON_QUIT");
    const int quit = stagetest::indexOf(a, ActKind::WriteRa, "QUIT");
    ASSERT_GE(save, 0);
    EXPECT_LT(save, quit);
    EXPECT_EQ(l.step(), Ladder::Step::Graceful);
    EXPECT_EQ(count(l.onTick(1000), ActKind::WriteRa, "THIMSY_SAVE_ON_QUIT"), 0);
    EXPECT_TRUE(l.closeSave(1100).empty());   // asked already
}

TEST(Ladder, AnOrdinaryCloseAsksForNoState) {
    Ladder l(LadderConfig(), true, true);
    Acts a = l.close(0);
    for (const Act& x : l.onTick(1000)) a.push_back(x);
    for (const Act& x : l.onTick(3000)) a.push_back(x);
    EXPECT_EQ(count(a, ActKind::WriteRa, "THIMSY_SAVE_ON_QUIT"), 0);
}

// Close Game or a switch, and power is held before RetroArch has quit.
TEST(Ladder, CloseSaveDuringACloseStillAsksForTheState) {
    Ladder l(LadderConfig(), true, true);
    l.close(0);
    Acts a = l.closeSave(500);
    EXPECT_EQ(count(a, ActKind::WriteRa, "THIMSY_SAVE_ON_QUIT"), 1);
    EXPECT_EQ(count(a, ActKind::WriteRa, "QUIT"), 0);   // its next one comes at 1 s
    EXPECT_EQ(l.nextDeadline(), 1000);
    Ladder late(LadderConfig(), true, true);
    late.close(0);
    late.onTick(3000);
    EXPECT_EQ(count(late.closeSave(3100), ActKind::WriteRa, "THIMSY_SAVE_ON_QUIT"), 1);
    Ladder gone(LadderConfig(), true, true);
    gone.closeNow(0);
    EXPECT_TRUE(gone.closeSave(100).empty());
}

TEST(Ladder, CloseSaveOfAnotherGameIsAPlainClose) {
    Ladder l(LadderConfig(), false, true);
    Acts a = l.closeSave(0);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
}

TEST(Ladder, ASwitchsNextGameIsAskedForItsOwnState) {
    Ladder l(LadderConfig(), true, true);
    l.closeSave(0);
    l.reset(true, 3000, false);
    EXPECT_EQ(l.nextDeadline(), kNever);
    EXPECT_EQ(count(l.closeSave(100), ActKind::WriteRa, "THIMSY_SAVE_ON_QUIT"), 1);
}

// Joey64 writes its recovery state and copies its saves for up to 12 s after SIGTERM: its definition asks
// 15 s, and nothing is killed before them.
TEST(Ladder, AnAskedGraceIsWaitedBeforeTheSecondStepAndTheKill) {
    LadderConfig config;
    config.graceMs = 15000;
    Ladder l(config, false, true);
    EXPECT_EQ(l.closeMs(), 18000);
    Acts a = l.close(1000);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    EXPECT_EQ(l.nextDeadline(), 16000);
    EXPECT_TRUE(l.onTick(15999).empty());
    a = l.onTick(16000);
    EXPECT_EQ(l.step(), Ladder::Step::Term);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    a = l.onTick(19000);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
}

TEST(Ladder, ASwitchsNextGameHasItsOwnGrace) {
    Ladder l(LadderConfig(), true, true);
    EXPECT_EQ(l.closeMs(), 6000);
    l.close(0);
    l.reset(false, 5000, false);
    EXPECT_EQ(l.step(), Ladder::Step::Idle);
    l.close(100);
    EXPECT_EQ(l.nextDeadline(), 5100);
}

TEST(Ladder, OtherGamesGetSigtermFirst) {
    Ladder l(LadderConfig(), false, true);
    Acts a = l.close(0);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
}

TEST(Ladder, CloseNowIsTheKillAtOnceWithNoQuitKeyOrSigterm) {
    Ladder l(LadderConfig(), true, true);
    Acts a = l.closeNow(500);
    EXPECT_EQ(l.step(), Ladder::Step::Killed);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_EQ(count(a, ActKind::SignalGame), 0);
}

TEST(Ladder, CloseNowDuringTheLadderSkipsTheRest) {
    Ladder l(LadderConfig(), false, true);
    l.close(0);
    Acts a = l.closeNow(1000);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
    EXPECT_EQ(l.nextDeadline(), 11000);
    // The graceful step's deadline is gone: no SIGTERM at 3 s.
    a = l.onTick(3000);
    EXPECT_EQ(count(a, ActKind::SignalGame), 0);
}

TEST(Ladder, ASecondCloseChangesNothing) {
    Ladder l(LadderConfig(), false, true);
    l.close(0);
    EXPECT_TRUE(l.close(2000).empty());
    EXPECT_EQ(l.nextDeadline(), 3000);
}

TEST(Ladder, TheMainProcessEndingKillsTheRestOfTheCgroup) {
    Ladder l(LadderConfig(), false, true);
    Acts a = l.mainExited(100);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
    EXPECT_TRUE(l.mainExited(200).empty());
}

TEST(Ladder, WithoutACgroupTheGroupGetsSigkill) {
    Ladder l(LadderConfig(), false, false);
    Acts a = l.closeNow(0);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGKILL), 1);
}

TEST(Ladder, AnUnkillableGameIsGivenUpAfter10s) {
    Ladder l(LadderConfig(), false, true);
    l.closeNow(0);
    EXPECT_TRUE(l.onTick(9999).empty());
    l.onTick(10000);
    EXPECT_EQ(l.step(), Ladder::Step::GaveUp);
    EXPECT_EQ(l.nextDeadline(), kNever);
}

TEST(Ladder, FinishedStopsEveryTimer) {
    Ladder l(LadderConfig(), true, true);
    l.close(0);
    l.finished();
    EXPECT_EQ(l.nextDeadline(), kNever);
    EXPECT_TRUE(l.onTick(100000).empty());
    EXPECT_TRUE(l.closeNow(100000).empty());
}

// ---- The clean close (CU-CLOSE58-1; Android's ThimsyCleanClose): Flycast's `close now` ----

namespace {

Ladder cleanLadder() {
    LadderConfig config;
    config.graceMs = 5000;   // Flycast's
    config.clean = true;
    return Ladder(config, false, true);
}

// Runs the ladder's ticks to `until`, answering each reading with cpuUsec(now). Returns when the kill
// came, or -1.
template <typename Cpu>
Ms killedAt(Ladder* l, Ms from, Ms until, Cpu cpuUsec) {
    for (Ms t = from; t <= until; t += 10) {
        Acts a = l->onTick(t);
        if (count(a, ActKind::ReadWork) > 0) {
            Acts more = l->work(t, cpuUsec(t));
            a.insert(a.end(), more.begin(), more.end());
        }
        if (count(a, ActKind::CgroupKill) > 0) return t;
        EXPECT_EQ(count(a, ActKind::SignalGame), 0) << "asked twice, at " << t;
    }
    return -1;
}

}  // namespace

TEST(LadderClean, CloseNowAsksTheProgramToEndAndDoesNotKillIt) {
    Ladder l = cleanLadder();
    Acts a = l.closeNow(1000);
    EXPECT_EQ(l.step(), Ladder::Step::Clean);
    EXPECT_TRUE(l.running());
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGCONT), 1);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    EXPECT_EQ(count(a, ActKind::ReadWork), 1);
}

TEST(LadderClean, OneThatEndsAtOnceIsSweptUpAtOnce) {
    Ladder l = cleanLadder();
    l.closeNow(0);
    Acts a = l.mainExited(80);   // a child it forked, still running, goes with it
    EXPECT_EQ(l.step(), Ladder::Step::Killed);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
    EXPECT_TRUE(l.work(100, 5000000).empty());   // a reading that comes late changes nothing
}

TEST(LadderClean, OneThatWritesForThreeSecondsIsWaitedFor) {
    Ladder l = cleanLadder();
    l.closeNow(0);
    l.work(0, 500000);
    EXPECT_EQ(killedAt(&l, 10, 3000, [](Ms t) { return 500000 + t * 300; }), -1);   // 30 % of a core
    EXPECT_EQ(l.step(), Ladder::Step::Clean);
    EXPECT_EQ(count(l.mainExited(3010), ActKind::CgroupKill), 1);
}

TEST(LadderClean, OneThatDoesNothingIsKilledAfterOneAndAHalfSeconds) {
    Ladder l = cleanLadder();
    l.closeNow(0);
    l.work(0, 500000);
    EXPECT_EQ(killedAt(&l, 10, 7000, [](Ms) { return 500000; }), 1500);
}

TEST(LadderClean, TheIdleLimitCountsFromItsLastWork) {
    Ladder l = cleanLadder();
    l.closeNow(0);
    l.work(0, 0);
    EXPECT_EQ(killedAt(&l, 10, 7000, [](Ms t) { return (t < 2000 ? t : 2000) * 1000; }), 3500);
}

// Less than a clock tick in all is no work, as Android's reading cannot show it.
TEST(LadderClean, AFewMicrosecondsAreNoWork) {
    Ladder l = cleanLadder();
    l.closeNow(0);
    l.work(0, 0);
    EXPECT_EQ(killedAt(&l, 10, 7000, [](Ms t) { return t; }), 1500);
}

// A hung program that spins looks busy: the total limit covers it.
TEST(LadderClean, OneThatSpinsIsKilledAfterSixSeconds) {
    Ladder l = cleanLadder();
    l.closeNow(0);
    l.work(0, 0);
    EXPECT_EQ(killedAt(&l, 10, 7000, [](Ms t) { return t * 1000; }), 6000);
}

TEST(LadderClean, OneWhoseWorkCannotBeReadHasTheTotalLimitAlone) {
    Ladder l = cleanLadder();
    l.closeNow(0);
    l.work(0, -1);
    EXPECT_EQ(killedAt(&l, 10, 7000, [](Ms) { return -1; }), 6000);
}

TEST(LadderClean, ASecondCloseNowAndACloseWaitForTheFirst) {
    Ladder l = cleanLadder();
    l.closeNow(0);
    l.work(0, 0);
    EXPECT_TRUE(l.closeNow(1000).empty());
    EXPECT_TRUE(l.close(1200).empty());   // a power-off meanwhile
    EXPECT_EQ(l.step(), Ladder::Step::Clean);
    EXPECT_EQ(killedAt(&l, 1200, 7000, [](Ms) { return 0; }), 1500);   // counted from the first
}

TEST(LadderClean, CloseNowDuringACloseCountsItsSigtermAsTheAsking) {
    Ladder l = cleanLadder();
    l.close(0);
    Acts a = l.closeNow(2000);
    EXPECT_EQ(count(a, ActKind::SignalGame), 0);   // it has its SIGTERM
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    EXPECT_EQ(l.step(), Ladder::Step::Clean);
    l.work(2000, 0);
    EXPECT_EQ(killedAt(&l, 2010, 9000, [](Ms t) { return t * 1000; }), 6000);   // six seconds from the `close`
}

TEST(LadderClean, CloseNowSixSecondsIntoACloseIsTheKill) {
    Ladder l = cleanLadder();
    l.close(0);
    l.onTick(5000);
    EXPECT_EQ(l.step(), Ladder::Step::Term);
    EXPECT_EQ(count(l.closeNow(6500), ActKind::CgroupKill), 1);
}

TEST(LadderClean, TheTimeItIsFrozenDoesNotCount) {
    Ladder l = cleanLadder();
    l.closeNow(0);
    l.work(0, 0);
    l.hold(1000, true);
    EXPECT_EQ(l.nextDeadline(), kNever);
    EXPECT_TRUE(l.onTick(60000).empty());
    EXPECT_TRUE(l.work(60000, 0).empty());
    l.hold(100000, false);
    EXPECT_EQ(killedAt(&l, 100000, 110000, [](Ms) { return 0; }), 100500);   // 1 s was gone before it
}

TEST(Ladder, AFrozenGamesLadderStandsStillToo) {
    Ladder l(LadderConfig(), false, true);
    l.close(0);
    l.hold(1000, true);
    EXPECT_TRUE(l.onTick(50000).empty());
    l.hold(50000, false);
    EXPECT_EQ(l.nextDeadline(), 52000);
    // Not the wait for the kill, which a frozen game takes too.
    l.onTick(52000);
    l.onTick(55000);
    EXPECT_EQ(l.step(), Ladder::Step::Killed);
    l.hold(55000, true);
    EXPECT_EQ(l.nextDeadline(), 65000);
}

// OA-80: RetroArch's Close Game saves nothing, whatever a definition says.
TEST(LadderClean, NeverForRetroArch) {
    LadderConfig config;
    config.clean = true;
    Ladder l(config, true, true);
    EXPECT_FALSE(l.clean());
    EXPECT_EQ(count(l.closeNow(0), ActKind::CgroupKill), 1);
}

TEST(LadderClean, ASwitchsNextGameHasItsOwn) {
    Ladder l = cleanLadder();
    l.reset(false, 3000, false);
    EXPECT_EQ(count(l.closeNow(0), ActKind::CgroupKill), 1);
    l.reset(false, 5000, true);
    EXPECT_EQ(count(l.closeNow(0), ActKind::SignalGame, SIGTERM), 1);
}
