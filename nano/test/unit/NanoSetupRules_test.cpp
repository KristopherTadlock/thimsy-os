/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The setup wizard's rules (NanoSetupRules.h): the installing page never holds the user, a failed
// install is not shown as finished, and the log is split into whole lines.

#include <string.h>

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "NanoSetupRules.h"

namespace {

using setuprules::LogLines;
using setuprules::Page;
using setuprules::Result;

std::vector<std::string> feed(LogLines* log, const char* text) {
    std::vector<std::string> out;
    log->add(text, strlen(text), &out);
    return out;
}

}  // namespace

TEST(NanoSetupRules, ARunningStepWaitsWithNoButtons) {
    const Page p = setuprules::page(Result::Running, 0);
    EXPECT_EQ(p, Page::Waiting);
    EXPECT_FALSE(setuprules::mayContinue(p));
    EXPECT_FALSE(setuprules::mayRetry(p));
    EXPECT_FALSE(setuprules::continuesByItself(p));
    EXPECT_EQ(setuprules::page(Result::Running, setuprules::kQuietMs - 1), Page::Waiting);
}

TEST(NanoSetupRules, AStepThatStoppedWritingLetsTheUserGoOn) {
    const Page p = setuprules::page(Result::Running, setuprules::kQuietMs);
    EXPECT_EQ(p, Page::Slow);
    EXPECT_TRUE(setuprules::mayContinue(p));
    EXPECT_FALSE(setuprules::mayRetry(p));   // it may still run: never two at once
    EXPECT_FALSE(setuprules::continuesByItself(p));
}

TEST(NanoSetupRules, AStepGivenUpOnSaysSo) {
    const Page p = setuprules::page(Result::GaveUp, 0);
    EXPECT_EQ(p, Page::Slow);
    EXPECT_TRUE(setuprules::mayContinue(p));
    EXPECT_FALSE(setuprules::continuesByItself(p));
}

TEST(NanoSetupRules, AFailedStepIsNotDone) {
    const Page p = setuprules::page(Result::Failed, 0);
    EXPECT_EQ(p, Page::Failed);
    EXPECT_TRUE(setuprules::mayContinue(p));
    EXPECT_TRUE(setuprules::mayRetry(p));
    EXPECT_FALSE(setuprules::continuesByItself(p));   // the message stays until it is read
}

TEST(NanoSetupRules, AFinishedStepGoesOnByItself) {
    const Page p = setuprules::page(Result::Done, setuprules::kQuietMs * 2);
    EXPECT_EQ(p, Page::Done);
    EXPECT_TRUE(setuprules::mayContinue(p));
    EXPECT_FALSE(setuprules::mayRetry(p));
    EXPECT_TRUE(setuprules::continuesByItself(p));
}

TEST(NanoSetupRules, NoFilesMoveWhileTheStepMayStillWriteThem) {
    EXPECT_FALSE(setuprules::mayMoveFiles(Result::Running));
    EXPECT_TRUE(setuprules::mayMoveFiles(Result::Done));
    EXPECT_TRUE(setuprules::mayMoveFiles(Result::Failed));
    EXPECT_TRUE(setuprules::mayMoveFiles(Result::GaveUp));
}

TEST(NanoSetupRules, ALineReadWhileItIsWrittenIsOneLine) {
    LogLines log;
    EXPECT_EQ(feed(&log, "Installing apps\nExtr"), std::vector<std::string>{"Installing apps"});
    EXPECT_TRUE(feed(&log, "acting ga").empty());
    EXPECT_EQ(feed(&log, "mes\r\n\n"), std::vector<std::string>{"Extracting games"});
}

TEST(NanoSetupRules, TheLastLineNeedsNoEnd) {
    LogLines log;
    std::vector<std::string> out = feed(&log, "setup.sh exited with 0");
    EXPECT_TRUE(out.empty());
    log.end(&out);
    EXPECT_EQ(out, std::vector<std::string>{"setup.sh exited with 0"});
    log.end(&out);
    EXPECT_EQ(out.size(), 1u);
}

TEST(NanoSetupRules, ANewLogForgetsTheOldOnesHalfLine) {
    LogLines log;
    EXPECT_TRUE(feed(&log, "half").empty());
    log.reset();
    EXPECT_EQ(feed(&log, "whole\n"), std::vector<std::string>{"whole"});
}

TEST(NanoSetupRules, AVeryLongLineIsGivenOutInPieces) {
    LogLines log;
    const std::string text(LogLines::kMaxLine + 5, 'x');
    std::vector<std::string> out = feed(&log, text.c_str());
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].size(), LogLines::kMaxLine);
    log.end(&out);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[1], "xxxxx");
}

TEST(NanoSetupRules, OnlyTheNewestLinesAreKept) {
    std::vector<std::string> lines;
    for (size_t i = 0; i < setuprules::kMaxLines + 3; i++)
        setuprules::keepNewest(&lines, {std::to_string(i)});
    ASSERT_EQ(lines.size(), setuprules::kMaxLines);
    EXPECT_EQ(lines.front(), "3");
    EXPECT_EQ(lines.back(), std::to_string(setuprules::kMaxLines + 2));
}

// The moves' page: B cancels while every original is still in its place.
TEST(NanoSetupRules, AMoveThatCopiesCanBeCancelledOnce) {
    for (int step : {setuprules::kMoveEsde, setuprules::kMoveEmulators}) {
        EXPECT_TRUE(setuprules::mayCancelMove(step, false, false)) << step;
        EXPECT_FALSE(setuprules::mayCancelMove(step, false, true)) << step;   // asked already
    }
}

TEST(NanoSetupRules, AMovePastItsCopyOnlyFinishes) {
    EXPECT_FALSE(setuprules::mayCancelMove(setuprules::kMoveEsde, true, false));
    EXPECT_FALSE(setuprules::mayCancelMove(setuprules::kMoveEmulators, true, false));
}

TEST(NanoSetupRules, WhatComesAfterEsDesFinishedMoveCanBeCancelled) {
    EXPECT_TRUE(setuprules::mayCancelMove(setuprules::kMoveNext, true, false));       // committed: ES-DE's
    EXPECT_TRUE(setuprules::mayCancelMove(setuprules::kMoveSettings, true, false));
}

TEST(NanoSetupRules, APageThatHasNotStartedOrIsDoneHasNothingToCancel) {
    EXPECT_FALSE(setuprules::mayCancelMove(setuprules::kMoveStart, false, false));
    EXPECT_FALSE(setuprules::mayCancelMove(setuprules::kMoveDone, false, false));
}

// A cancelled move that has stood still for a minute: the card is not answering.
TEST(NanoSetupRules, ACancelledMoveThatStandsStillSaysTheCardIsNotAnswering) {
    for (int step : {setuprules::kMoveEsde, setuprules::kMoveEmulators, setuprules::kMoveSettings}) {
        EXPECT_TRUE(setuprules::cardNotAnswering(step, false, true, setuprules::kCardQuietMs)) << step;
        EXPECT_FALSE(setuprules::cardNotAnswering(step, false, true, setuprules::kCardQuietMs - 1)) << step;
        EXPECT_FALSE(setuprules::cardNotAnswering(step, false, false, setuprules::kCardQuietMs)) << step;   // not cancelled
    }
}

TEST(NanoSetupRules, NothingSaysTheDeviceCanBeTurnedOffWhileOriginalsAreDeleted) {
    for (int step : {setuprules::kMoveEsde, setuprules::kMoveEmulators})
        EXPECT_FALSE(setuprules::cardNotAnswering(step, true, true, setuprules::kCardQuietMs)) << step;
    EXPECT_TRUE(setuprules::cardNotAnswering(setuprules::kMoveSettings, true, true, setuprules::kCardQuietMs));   // ES-DE's, done
    EXPECT_FALSE(setuprules::cardNotAnswering(setuprules::kMoveDone, false, true, setuprules::kCardQuietMs));
}

// One long flush reports nothing, but the card's count of written sectors goes on.
TEST(NanoSetupRules, ACardThatStillWritesIsAnswering) {
    setuprules::CardWatch w;
    w.look(5000, 100000);   // at the cancel
    w.look(9000, 150000);
    EXPECT_EQ(150000, w.movedMs);
    EXPECT_FALSE(w.due(151999));
    EXPECT_TRUE(w.due(152000));
    w.look(9000, 170000);   // nothing written since
    w.look(-1, 200000);     // not read
    EXPECT_EQ(150000, w.movedMs);
    EXPECT_FALSE(setuprules::cardNotAnswering(setuprules::kMoveEsde, false, true, 209999 - w.movedMs));
    EXPECT_TRUE(setuprules::cardNotAnswering(setuprules::kMoveEsde, false, true, 210000 - w.movedMs));
}

// The setup's pages as NanoMenu::SetupWizardStep orders them: language, Wi-Fi, date and time, zone.
TEST(NanoSetupRules, WithoutWifiGoingOnSkipsItsPageToTheZone) {
    constexpr int kLanguage = 1, kWifi = 2, kDateTime = 3, kZone = 4;
    EXPECT_EQ(setuprules::skipWifiPage(kWifi, false, kWifi, kZone), kZone);
    EXPECT_EQ(setuprules::skipWifiPage(kWifi, true, kWifi, kZone), kWifi);
    for (int page : {kLanguage, kDateTime, kZone})   // every other page stays
        EXPECT_EQ(setuprules::skipWifiPage(page, false, kWifi, kZone), page);
}

TEST(NanoSetupRules, WithoutWifiGoingBackSkipsItsPageToTheLanguage) {
    constexpr int kLanguage = 1, kWifi = 2;
    EXPECT_EQ(setuprules::skipWifiPage(kWifi, false, kWifi, kLanguage), kLanguage);
    EXPECT_EQ(setuprules::skipWifiPage(kWifi, true, kWifi, kLanguage), kWifi);
}
