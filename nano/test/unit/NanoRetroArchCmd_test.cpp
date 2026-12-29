// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// RetroArch's command-port rules (NanoRetroArchCmd.h), the one copy Android's retroarch_cmd driver
// and Linux's thimsy-stage share: GET_STATUS's answer, and when PAUSE_TOGGLE is sent.

#include <gtest/gtest.h>

#include "NanoRetroArchCmd.h"

using namespace thimsyra;

TEST(RetroArchCmd, ParsesGetStatus) {
    EXPECT_EQ(RaStatus::kPlaying, parseRaStatus("GET_STATUS PLAYING super_nes,Chrono Trigger,crc32=2d206bf7\n"));
    EXPECT_EQ(RaStatus::kPaused, parseRaStatus("GET_STATUS PAUSED n64,Mario,crc32=0\n"));
    EXPECT_EQ(RaStatus::kContentless, parseRaStatus("GET_STATUS CONTENTLESS"));
    EXPECT_EQ(RaStatus::kContentless, parseRaStatus("GET_STATUS CONTENTLESS\n"));
    EXPECT_EQ(RaStatus::kNoAnswer, parseRaStatus(""));
    EXPECT_EQ(RaStatus::kNoAnswer, parseRaStatus("GET_STATUS"));
    EXPECT_EQ(RaStatus::kNoAnswer, parseRaStatus("GET_STATUS RUNNING x"));
    EXPECT_EQ(RaStatus::kNoAnswer, parseRaStatus("GET_STATUS PLAYINGX a,b"));   // the word, not a prefix
    EXPECT_EQ(RaStatus::kNoAnswer, parseRaStatus("VERSION 1.22.2"));
}

// Only the whole line counts: a core's own message about a state is no saved state.
TEST(RetroArchCmd, ParsesTheQuitsStateLine) {
    EXPECT_EQ(RaState::kSaved, parseRaState("THIMSY_STATE saved"));
    EXPECT_EQ(RaState::kSaved, parseRaState("THIMSY_STATE saved\r\n"));
    EXPECT_EQ(RaState::kNone, parseRaState("THIMSY_STATE none"));
    EXPECT_EQ(RaState::kNotOne, parseRaState(""));
    EXPECT_EQ(RaState::kNotOne, parseRaState("THIMSY_STATE"));
    EXPECT_EQ(RaState::kNotOne, parseRaState("THIMSY_STATE saved?"));
    EXPECT_EQ(RaState::kNotOne, parseRaState("core: THIMSY_STATE saved"));
    EXPECT_EQ(RaState::kNotOne, parseRaState("GET_STATUS PLAYING a,THIMSY_STATE saved"));
}

TEST(RetroArchCmd, APlayerPausedRetroArchStaysPaused) {
    EXPECT_TRUE(raToggleAtPause(RaStatus::kPlaying));
    EXPECT_FALSE(raToggleAtPause(RaStatus::kPaused));        // the player paused it: left as it is
    EXPECT_FALSE(raToggleAtPause(RaStatus::kContentless));
    EXPECT_FALSE(raToggleAtPause(RaStatus::kNoAnswer));
    EXPECT_TRUE(raToggleAtResume(true, RaStatus::kPaused));
    EXPECT_FALSE(raToggleAtResume(false, RaStatus::kPaused)); // still the player's pause
    EXPECT_FALSE(raToggleAtResume(true, RaStatus::kPlaying)); // already running: a toggle would pause it
    EXPECT_FALSE(raToggleAtResume(true, RaStatus::kNoAnswer));
}

// RG ARC-D, 2026-12-28: a RetroArch that stood still under the menu answers PLAYING at the close and
// acts on the toggle right after, and the game stayed paused.
TEST(RetroArchCmd, TheQuestionAtTheCloseIsAskedAgainWhileTheAnswerIsPlaying) {
    std::vector<RaStatus> answers;
    std::size_t asked = 0;
    auto now = [&] { return asked < answers.size() ? answers[asked++] : RaStatus::kNoAnswer; };
    auto back = [&](bool ours, std::vector<RaStatus> a) { answers = std::move(a); asked = 0; return raToggleBack(ours, now); };
    EXPECT_TRUE(back(true, {RaStatus::kPaused}));
    EXPECT_EQ(asked, 1u);
    EXPECT_TRUE(back(true, {RaStatus::kPlaying, RaStatus::kPaused}));
    EXPECT_FALSE(back(true, {RaStatus::kPlaying, RaStatus::kPlaying, RaStatus::kPlaying, RaStatus::kPaused}));
    EXPECT_EQ(asked, static_cast<std::size_t>(kRaPlayingAnswers));   // the player unpaused it
    EXPECT_FALSE(back(true, {RaStatus::kPlaying, RaStatus::kNoAnswer}));
    EXPECT_FALSE(back(true, {RaStatus::kContentless}));
    EXPECT_FALSE(back(false, {RaStatus::kPaused}));                  // the player's own pause
    EXPECT_EQ(asked, 0u);
}
