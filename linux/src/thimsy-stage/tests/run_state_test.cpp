// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/RunState.h"
#include "gtest/gtest.h"
#include "stage_test_util.h"

using namespace thimsy::stage;
using stagetest::count;
using thimsyra::RaStatus;

TEST(RunState, MenuNeverTouchesTheFreezer) {
    RunState rs(RunStateConfig(), false);
    Acts a = rs.add(0, kReasonMenu);
    EXPECT_EQ(count(a, ActKind::CgroupFreeze), 0);
    EXPECT_TRUE(rs.held());
    a = rs.remove(10, kReasonMenu);
    EXPECT_EQ(count(a, ActKind::CgroupFreeze), 0);
    EXPECT_FALSE(rs.held());
}

TEST(RunState, AGameThatIsNotRetroArchGetsNoCommands) {
    RunState rs(RunStateConfig(), false);
    Acts a = rs.add(0, kReasonMenu);
    append(&a, rs.remove(10, kReasonMenu));
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_EQ(rs.nextDeadline(), kNever);
}

TEST(RunState, RetroArchPlayingIsToggledAtThePauseAndBackAtTheResume) {
    RunState rs(RunStateConfig(), true);
    Acts a = rs.add(0, kReasonMenu);
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 0);   // not before the answer
    EXPECT_EQ(rs.nextDeadline(), 500);
    a = rs.raStatus(40, RaStatus::kPlaying);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 1);
    EXPECT_TRUE(rs.raToggled());
    a = rs.remove(5000, kReasonMenu);
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    a = rs.raStatus(5030, RaStatus::kPaused);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 1);
    EXPECT_FALSE(rs.raToggled());
}

TEST(RunState, AGameThePlayerPausedStaysPaused) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);
    Acts a = rs.raStatus(30, RaStatus::kPaused);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 0);
    EXPECT_FALSE(rs.raToggled());
    // At the resume the stage has nothing to undo: no question, no toggle.
    a = rs.remove(1000, kReasonMenu);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
}

TEST(RunState, NotToggledBackWhenThePlayerAlreadyUnpaused) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);
    rs.raStatus(30, RaStatus::kPlaying);
    rs.remove(1000, kReasonMenu);
    for (int i = 1; i < thimsyra::kRaPlayingAnswers; i++) {
        Acts more = rs.raStatus(1000 + 16 * i, RaStatus::kPlaying);
        EXPECT_EQ(count(more, ActKind::WriteRa, "GET_STATUS"), 1);
        EXPECT_EQ(count(more, ActKind::WriteRa, "PAUSE_TOGGLE"), 0);
    }
    Acts a = rs.raStatus(1100, RaStatus::kPlaying);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_FALSE(rs.raToggled());
    EXPECT_FALSE(rs.querying());
}

// RG ARC-D, 2026-12-28: held at its flip under the menu, RetroArch reads the toggle and the question at
// the close together, answers PLAYING and pauses. The game stayed paused with the menu gone.
TEST(RunState, APauseRetroArchHadNotActedOnYetIsStillTakenBack) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);
    rs.raStatus(30, RaStatus::kPlaying);
    rs.remove(1000, kReasonMenu);
    Acts a = rs.raStatus(1010, RaStatus::kPlaying);   // answered before the toggle acted
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    EXPECT_TRUE(rs.raToggled());
    a = rs.raStatus(1026, RaStatus::kPaused);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 1);
    EXPECT_FALSE(rs.raToggled());
}

TEST(RunState, TheMenuBackDuringTheSecondQuestionLeavesThePauseAlone) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);
    rs.raStatus(30, RaStatus::kPlaying);
    rs.remove(1000, kReasonMenu);
    rs.raStatus(1010, RaStatus::kPlaying);
    rs.add(1015, kReasonMenu);
    Acts a = rs.raStatus(1026, RaStatus::kPaused);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_TRUE(rs.raToggled());
    a = rs.remove(2000, kReasonMenu);   // the next close asks from the start
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    a = rs.raStatus(2010, RaStatus::kPaused);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 1);
}

TEST(RunState, MenuAndClockAreOnePause) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);
    rs.raStatus(30, RaStatus::kPlaying);
    Acts a = rs.add(100, kReasonClock);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    a = rs.remove(200, kReasonMenu);   // the clock still holds it
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_TRUE(rs.held());
    a = rs.remove(300, kReasonClock);
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
}

TEST(RunState, SleepFreezesAndTheWakeLeavesTheMenuInPlace) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);
    rs.raStatus(30, RaStatus::kPlaying);
    Acts a = rs.add(1000, kReasonSleep);
    EXPECT_EQ(count(a, ActKind::CgroupFreeze, 1), 1);
    EXPECT_TRUE(rs.frozen());
    a = rs.remove(60000, kReasonSleep);
    EXPECT_EQ(count(a, ActKind::CgroupFreeze, 0), 1);
    EXPECT_TRUE(rs.has(kReasonMenu));   // the gate stays until the menu closes
    EXPECT_TRUE(rs.raToggled());
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);   // nothing to ask: still held and toggled
}

TEST(RunState, NothingIsAskedWhileFrozenAndTheThawAsks) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonSleep);
    Acts a = rs.add(100, kReasonMenu);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_EQ(rs.nextDeadline(), kNever);
    a = rs.remove(5000, kReasonSleep);
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
}

TEST(RunState, AFreezeCancelsAQuestionAndALateAnswerIsDropped) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);          // question 1
    rs.add(10, kReasonSleep);        // cancelled
    EXPECT_FALSE(rs.querying());
    Acts a = rs.remove(5000, kReasonSleep);   // question 2
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    // RetroArch answers both, in order: the first answer is the cancelled question's.
    a = rs.raStatus(5010, RaStatus::kPaused);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_TRUE(rs.querying());
    a = rs.raStatus(5020, RaStatus::kPlaying);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 1);
}

TEST(RunState, NoAnswerAtThePauseMeansNoToggle) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);
    Acts a = rs.onTick(500);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_FALSE(rs.raToggled());
    EXPECT_EQ(rs.nextDeadline(), kNever);
    // The answer that comes after the wait is dropped.
    a = rs.raStatus(800, RaStatus::kPlaying);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    a = rs.remove(2000, kReasonMenu);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
}

TEST(RunState, NoAnswerAtTheResumeIsAskedAgainThenForgotten) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);
    rs.raStatus(30, RaStatus::kPlaying);
    rs.remove(1000, kReasonMenu);                 // question at 1000
    Acts a = rs.onTick(1500);                     // no answer: asked again
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    a = rs.onTick(2000);                          // and again
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    a = rs.onTick(2500);                          // the third wait: forgotten, not toggled blind
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_FALSE(rs.raToggled());
    EXPECT_EQ(rs.nextDeadline(), kNever);
}

TEST(RunState, AResumeBeforeTheAnswerNeverToggles) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);
    rs.remove(10, kReasonMenu);
    Acts a = rs.raStatus(20, RaStatus::kPlaying);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
    EXPECT_FALSE(rs.raToggled());
}

TEST(RunState, ACloseDropsTheHoldsWithNoToggleBackAndThaws) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonMenu);
    rs.raStatus(30, RaStatus::kPlaying);
    rs.add(100, kReasonSleep);
    Acts a = rs.dropHolds(true);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);   // RetroArch quits paused
    EXPECT_EQ(count(a, ActKind::CgroupFreeze, 0), 1);
    EXPECT_EQ(rs.reasons(), 0u);
    EXPECT_FALSE(rs.raToggled());
}

TEST(RunState, CloseNowLeavesTheFreezerAlone) {
    RunState rs(RunStateConfig(), true);
    rs.add(0, kReasonSleep);
    Acts a = rs.dropHolds(false);
    EXPECT_EQ(count(a, ActKind::CgroupFreeze), 0);
    EXPECT_TRUE(rs.frozen());
}

// Keep Running (parity item 19): a park is the freezer, like a sleep; a sleep's thaw leaves a parked
// game frozen, only the unpark thaws it, and close's dropHolds thaws it for its ladder.
TEST(RunState, ParkFreezesAndOnlyItsOwnRemovalThawsIt) {
    RunState rs(RunStateConfig(), false);
    Acts a = rs.add(0, kReasonPark);
    EXPECT_EQ(count(a, ActKind::CgroupFreeze, 1), 1);
    EXPECT_TRUE(rs.frozen());
    EXPECT_TRUE(rs.parked());
    EXPECT_EQ(count(rs.add(1, kReasonSleep), ActKind::CgroupFreeze), 0);
    EXPECT_EQ(count(rs.remove(2, kReasonSleep), ActKind::CgroupFreeze), 0);
    EXPECT_TRUE(rs.frozen());
    a = rs.remove(3, kReasonPark);
    EXPECT_EQ(count(a, ActKind::CgroupFreeze, 0), 1);
    EXPECT_FALSE(rs.frozen());
    EXPECT_FALSE(rs.parked());
    rs.add(4, kReasonPark);
    a = rs.dropHolds(true);
    EXPECT_EQ(count(a, ActKind::CgroupFreeze, 0), 1);
    EXPECT_FALSE(rs.parked());
    EXPECT_FALSE(rs.frozen());
    // A sleep, then a park: one freeze; the wake leaves the park in place.
    RunState rs2(RunStateConfig(), true);
    EXPECT_EQ(count(rs2.add(0, kReasonSleep), ActKind::CgroupFreeze, 1), 1);
    EXPECT_EQ(count(rs2.add(1, kReasonPark), ActKind::CgroupFreeze), 0);
    EXPECT_EQ(count(rs2.remove(2, kReasonSleep), ActKind::CgroupFreeze), 0);
    EXPECT_TRUE(rs2.frozen());
}
