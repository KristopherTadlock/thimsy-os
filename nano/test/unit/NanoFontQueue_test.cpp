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

#include <gtest/gtest.h>

#include <vector>

#include "NanoFontQueue.h"

using namespace android::nanofont;
using Answer = FontQueue::Answer;
using Outcome = FontQueue::Outcome;

namespace {
Ask at(uint32_t off, uint32_t len = 100, int file = 0) { return Ask::bytes(file, off, len); }
constexpr uint32_t kFar = 1024 * 1024;
}  // namespace

TEST(NanoFontQueue, AskedTwiceIsReadOnce) {
    FontQueue q;
    EXPECT_TRUE(q.idle());
    EXPECT_TRUE(q.ask(at(5), Want::Ahead, 0) == Answer::Queued);
    EXPECT_TRUE(q.ask(at(5), Want::Ahead, 0) == Answer::Already);
    EXPECT_EQ(q.waiting(), 1u);
    EXPECT_EQ(q.take().size(), 1u);
    EXPECT_TRUE(q.ask(at(5), Want::Screen, 0) == Answer::Already);   // being read
    EXPECT_TRUE(q.take().empty());
    q.done(at(5), Outcome::Ok, 0);
    EXPECT_TRUE(q.ask(at(5), Want::Screen, 0) == Answer::Queued);    // let go of since, so read again
}

TEST(NanoFontQueue, WhatTheScreenWaitsForComesFirst) {
    FontQueue q;
    q.ask(at(0), Want::Ahead, 0);
    q.ask(at(kFar), Want::Language, 0);
    q.ask(at(2 * kFar), Want::Ahead, 0);
    q.ask(Ask::part(0, 1), Want::Screen, 0);
    q.ask(at(2 * kFar), Want::Screen, 0);   // moves up; among equals the one asked for first
    EXPECT_TRUE(q.take()[0] == at(2 * kFar));
    EXPECT_TRUE(q.take()[0] == Ask::part(0, 1));
    EXPECT_TRUE(q.take()[0] == at(kFar));
    EXPECT_TRUE(q.take()[0] == at(0));
}

TEST(NanoFontQueue, NearRangesOfOneFileAreReadTogether) {
    FontQueue q;
    q.ask(at(10 * kFar), Want::Screen, 0);
    q.ask(at(10 * kFar - 100 - FontQueue::kGap), Want::Ahead, 0);        // just near enough
    q.ask(at(10 * kFar + 300 + FontQueue::kGap + 1), Want::Ahead, 0);    // just not
    q.ask(at(10 * kFar + 200), Want::Ahead, 0);
    q.ask(at(10 * kFar + 400, 100, 1), Want::Ahead, 0);                  // another file
    q.ask(Ask::open(0, 0), Want::Ahead, 0);
    const std::vector<Ask> got = q.take();
    ASSERT_EQ(got.size(), 3u);
    EXPECT_TRUE(got[0] == at(10 * kFar - 100 - FontQueue::kGap));
    EXPECT_TRUE(got[1] == at(10 * kFar));
    EXPECT_TRUE(got[2] == at(10 * kFar + 200));
    EXPECT_EQ(q.waiting(), 3u);
}

TEST(NanoFontQueue, OneReadIsNeverLongerThanItsLimit) {
    FontQueue q;
    for (uint32_t i = 0; i < 100; i++) q.ask(at(i * 20 * 1024), Want::Ahead, 0);
    size_t reads = 0, asks = 0;
    while (!q.idle()) {
        const std::vector<Ask> got = q.take();
        ASSERT_FALSE(got.empty());
        EXPECT_LE(got.back().a + got.back().b - got.front().a, FontQueue::kReadAtMost);
        reads++;
        asks += got.size();
    }
    EXPECT_EQ(asks, 100u);
    EXPECT_LE(reads, 10u);
}

TEST(NanoFontQueue, FullForWhatIsReadAheadNotForTheScreen) {
    FontQueue q;
    for (uint32_t i = 0; i < FontQueue::kMaxRanges; i++) q.ask(at(i * 200), Want::Ahead, 0);
    EXPECT_TRUE(q.ask(at(kFar * 100), Want::Ahead, 0) == Answer::Full);
    EXPECT_TRUE(q.ask(at(kFar * 100), Want::Screen, 0) == Answer::Queued);
    EXPECT_EQ(q.waiting(), FontQueue::kMaxRanges);
    // The one asked for last made room.
    EXPECT_TRUE(q.ask(at((FontQueue::kMaxRanges - 1) * 200), Want::Ahead, 0) == Answer::Full);
    EXPECT_TRUE(q.ask(at(0), Want::Ahead, 0) == Answer::Already);
    EXPECT_TRUE(q.ask(Ask::part(0, 0), Want::Ahead, 0) == Answer::Queued);   // a part is no range
    // Room again once some are read.
    size_t n = q.take().size();
    EXPECT_GT(n, 0u);
    n = q.take().size();
    EXPECT_GT(n, 0u);
    EXPECT_TRUE(q.ask(at(kFar * 101), Want::Ahead, 0) == Answer::Queued);
}

TEST(NanoFontQueue, FullOfWhatTheScreenWantsStaysFull) {
    FontQueue q;
    for (uint32_t i = 0; i < FontQueue::kMaxRanges; i++) q.ask(at(i * 200), Want::Screen, 0);
    EXPECT_TRUE(q.ask(at(kFar * 100), Want::Screen, 0) == Answer::Full);
}

TEST(NanoFontQueue, AFailedReadWaitsLongerEachTime) {
    FontQueue q;
    int64_t now = 1000;
    for (const int64_t wait : {5000, 15000, 60000, 60000, 60000}) {
        EXPECT_TRUE(q.ask(at(1), Want::Screen, now) == Answer::Queued);
        q.take();
        q.done(at(1), Outcome::Failed, now);
        EXPECT_TRUE(q.ask(at(1), Want::Screen, now + wait - 1) == Answer::Later);
        EXPECT_EQ(q.nextTry(now), now + wait);
        now += wait;
        EXPECT_EQ(q.nextTry(now), INT64_MAX);   // it is time: nothing to wake for any more
    }
    q.ask(at(1), Want::Screen, now);
    q.take();
    q.done(at(1), Outcome::Ok, now);
    q.ask(at(1), Want::Screen, now);
    q.take();
    q.done(at(1), Outcome::Failed, now);
    EXPECT_EQ(q.nextTry(now), now + 5000);   // it had worked in between
}

TEST(NanoFontQueue, WhatNobodyWaitsForWakesNothing) {
    FontQueue q;
    q.ask(at(1), Want::Ahead, 0);
    q.take();
    q.done(at(1), Outcome::Failed, 0);
    EXPECT_EQ(q.nextTry(0), INT64_MAX);
    EXPECT_TRUE(q.ask(at(1), Want::Ahead, 10) == Answer::Later);
    EXPECT_EQ(q.nextTry(10), INT64_MAX);
    EXPECT_TRUE(q.ask(at(1), Want::Screen, 20) == Answer::Later);
    EXPECT_EQ(q.nextTry(20), 5000);
}

// A name in a list asked for it ahead of time, and is on the screen before the card has answered.
TEST(NanoFontQueue, WantedOnTheScreenWhileItIsRead) {
    FontQueue q;
    q.ask(at(1), Want::Ahead, 0);
    q.take();
    EXPECT_TRUE(q.ask(at(1), Want::Screen, 10) == Answer::Already);
    EXPECT_TRUE(q.ask(at(1), Want::Ahead, 20) == Answer::Already);
    q.done(at(1), Outcome::Failed, 30);
    EXPECT_EQ(q.nextTry(30), 5030);   // else its text would keep its gap until something else woke the menu
}

TEST(NanoFontQueue, WhatNeverComesIsNotReadAgain) {
    FontQueue q;
    q.ask(Ask::part(0, 2), Want::Screen, 0);
    q.take();
    q.done(Ask::part(0, 2), Outcome::Gone, 0);
    EXPECT_TRUE(q.ask(Ask::part(0, 2), Want::Screen, 1000000) == Answer::Gone);
    EXPECT_EQ(q.nextTry(0), INT64_MAX);
    EXPECT_TRUE(q.idle());
}

TEST(NanoFontQueue, NothingAheadWhenMemoryIsShort) {
    FontQueue q;
    q.refuseAhead(true);
    EXPECT_TRUE(q.ask(at(1), Want::Ahead, 0) == Answer::Full);
    EXPECT_TRUE(q.ask(at(1), Want::Screen, 0) == Answer::Queued);
    q.refuseAhead(false);
    EXPECT_TRUE(q.ask(at(2), Want::Ahead, 0) == Answer::Queued);
}

TEST(NanoFontQueue, FailuresAreNotRememberedWithoutEnd) {
    FontQueue q;
    for (uint32_t i = 0; i < FontQueue::kMaxRanges + 50; i++) {
        q.ask(at(i * 200), Want::Screen, i);
        q.take();
        q.done(at(i * 200), Outcome::Failed, i);
    }
    // The last one is remembered, whatever went to make room for it.
    EXPECT_TRUE(q.ask(at((FontQueue::kMaxRanges + 49) * 200), Want::Screen, FontQueue::kMaxRanges + 49) == Answer::Later);
}

TEST(NanoFontHolds, ATextWaitsForItsLetterThreeSecondsAtMost) {
    FontHolds h;
    EXPECT_EQ(h.nextDeadline(0), INT64_MAX);
    EXPECT_TRUE(h.hold(7, 100));
    EXPECT_TRUE(h.hold(7, 100 + FontHolds::kHoldMs - 1));
    EXPECT_EQ(h.nextDeadline(200), 100 + FontHolds::kHoldMs);
    EXPECT_FALSE(h.hold(7, 100 + FontHolds::kHoldMs));
    EXPECT_EQ(h.nextDeadline(100 + FontHolds::kHoldMs), INT64_MAX);
    h.arrived(7);
    EXPECT_EQ(h.size(), 0u);
}

TEST(NanoFontHolds, AFailedReadEndsTheWaitAtOnce) {
    FontHolds h;
    EXPECT_TRUE(h.hold(7, 100));
    EXPECT_TRUE(h.hold(8, 200));
    h.giveUp(7);
    EXPECT_FALSE(h.hold(7, 101));
    EXPECT_EQ(h.nextDeadline(101), 200 + FontHolds::kHoldMs);
    h.clear();
    EXPECT_TRUE(h.hold(7, 5000));
}

TEST(NanoFontBudget, LetsGoInItsOrderUntilItFits) {
    using W = FontBudget::What;
    const int64_t now = 1000000, old = now - FontBudget::kInUseMs, fresh = old + 1;
    const std::vector<FontBudget::Holding> held = {
        {W::CjkFace, 100, old}, {W::OtherPart, 100, old}, {W::OtherPart, 100, old - 5}, {W::Singles, 50, old},
        {W::Emoji, 100, fresh}, {W::Script, 100, old},
    };
    EXPECT_TRUE(FontBudget::toLetGo(held, now, 550).empty());
    EXPECT_TRUE((FontBudget::toLetGo(held, now, 549) == std::vector<size_t>{3}));
    EXPECT_TRUE((FontBudget::toLetGo(held, now, 499) == std::vector<size_t>{3, 2}));
    // What was drawn within the last minute stays, over the limit or not.
    EXPECT_TRUE((FontBudget::toLetGo(held, now, 0) == std::vector<size_t>{3, 2, 1, 5, 0}));
}
