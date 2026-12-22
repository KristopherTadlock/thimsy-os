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
    EXPECT_EQ(l.nextDeadline(), 4000);
    EXPECT_TRUE(l.onTick(3999).empty());
    a = l.onTick(4000);
    EXPECT_EQ(l.step(), Ladder::Step::Term);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGCONT), 1);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    a = l.onTick(7000);
    EXPECT_EQ(l.step(), Ladder::Step::Killed);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
    EXPECT_EQ(l.nextDeadline(), 17000);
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
    l.reset(false, 5000);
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
