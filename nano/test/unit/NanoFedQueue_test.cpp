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

// nano/NanoFedQueue.h: the coded pictures between a demuxer and the decoder, across seeks and the end.
#include <gtest/gtest.h>

#include <stdint.h>

#include <thread>
#include <utility>
#include <vector>

#include "NanoFedQueue.h"

using nanovideo::FedQueue;
using nanovideo::FedUnit;

namespace {

bool push(FedQueue& q, uint8_t tag) { return q.push(&tag, 1, (int64_t)tag * 1000); }

// The tag of the next picture, or -1.
int pop(FedQueue& q) {
    FedUnit u;
    if (!q.pop(u, 0)) return -1;
    return u.es.empty() ? -2 : (int)u.es[0];
}

void waitUntilFull(const FedQueue& q) {
    while (!q.demuxerWaits()) std::this_thread::yield();
}

}  // namespace

TEST(NanoFedQueue, KeepsTheOrder) {
    FedQueue q;
    EXPECT_TRUE(push(q, 1));
    EXPECT_TRUE(push(q, 2));
    FedUnit u;
    ASSERT_TRUE(q.pop(u, 0));
    EXPECT_EQ(u.ptsUs, 1000);
    q.giveBack(std::move(u));   // the decoder had no buffer
    EXPECT_EQ(pop(q), 1);
    EXPECT_EQ(pop(q), 2);
    EXPECT_EQ(pop(q), -1);
}

TEST(NanoFedQueue, AFullQueueHoldsTheDemuxer) {
    FedQueue q;
    for (size_t i = 0; i < FedQueue::kMaxUnits; i++) EXPECT_TRUE(push(q, 7));
    bool ok = false;
    std::thread demuxer([&] { ok = push(q, 9); });
    waitUntilFull(q);
    EXPECT_EQ(pop(q), 7);
    demuxer.join();
    EXPECT_TRUE(ok);
    EXPECT_TRUE(q.size() == FedQueue::kMaxUnits);
}

// The .avi demuxer feeds the sound too: a full queue must not hold it.
TEST(NanoFedQueue, APictureIsNotTakenWhileThereIsNoRoom) {
    FedQueue q;
    const uint8_t es[4] = {9, 9, 9, 9};
    for (size_t i = 0; i < FedQueue::kMaxUnits; i++) EXPECT_TRUE(q.tryPush(es, sizeof(es), 0));
    EXPECT_FALSE(q.tryPush(es, sizeof(es), 0));
    FedUnit u;
    ASSERT_TRUE(q.pop(u, 0));
    EXPECT_TRUE(push(q, 7));
    q.giveBack(std::move(u));          // the decoder had no buffer for it: one more than fits
    EXPECT_EQ(pop(q), 9);
    EXPECT_FALSE(q.tryPush(es, sizeof(es), 0));
    EXPECT_EQ(pop(q), 9);
    EXPECT_TRUE(q.tryPush(es, sizeof(es), 0));
    q.close();
    EXPECT_FALSE(q.tryPush(es, sizeof(es), 0));
}

TEST(NanoFedQueue, APictureTakenWithoutWaitingBelongsToTheNewestSeek) {
    FedQueue q;
    const uint8_t es[4] = {3, 3, 3, 3};
    q.flush(30.0);
    EXPECT_TRUE(q.tryPush(es, sizeof(es), 30000000));
    double base = 0.0;
    ASSERT_TRUE(q.takeFlush(&base));
    FedUnit u;
    ASSERT_TRUE(q.pop(u, 0));
    EXPECT_TRUE(u.ptsUs == 30000000);
    q.giveBack(std::move(u));
    EXPECT_EQ(pop(q), 3);
}

TEST(NanoFedQueue, LargePicturesFillItSooner) {
    FedQueue q;
    const std::vector<uint8_t> big(FedQueue::kMaxBytes / 2, 5);
    EXPECT_TRUE(q.push(big.data(), big.size(), 0));
    EXPECT_TRUE(q.push(big.data(), big.size(), 0));
    std::thread demuxer([&] { push(q, 9); });
    waitUntilFull(q);
    EXPECT_TRUE(q.size() == 2u);
    EXPECT_EQ(pop(q), 5);
    demuxer.join();
    EXPECT_TRUE(q.size() == 2u);
}

TEST(NanoFedQueue, AWaitingPictureFromBeforeASeekIsDropped) {
    FedQueue q;
    for (size_t i = 0; i < FedQueue::kMaxUnits; i++) EXPECT_TRUE(push(q, 7));
    bool ok = false;
    std::thread demuxer([&] { ok = push(q, 9); });
    waitUntilFull(q);
    q.flush(12.5);
    double base = 0.0;
    EXPECT_TRUE(q.takeFlush(&base));   // the decoder may be faster than the demuxer's thread
    demuxer.join();
    EXPECT_TRUE(ok);                   // the demuxer goes on
    EXPECT_EQ(pop(q), -1);
}

TEST(NanoFedQueue, APictureFedAfterASeekIsKept) {
    // The key picture often comes before the decoder has seen the seek; without it nothing decodes.
    FedQueue q;
    EXPECT_TRUE(push(q, 1));
    q.flush(30.0);
    EXPECT_TRUE(q.flushPending());
    EXPECT_TRUE(push(q, 2));
    q.pushEos();
    double base = 0.0;
    ASSERT_TRUE(q.takeFlush(&base));
    EXPECT_TRUE(base == 30.0);
    EXPECT_FALSE(q.takeFlush(&base));
    EXPECT_EQ(pop(q), 2);
    EXPECT_TRUE(q.eos());              // and a short rest of the file still ends
}

TEST(NanoFedQueue, ASeekTakesBackTheEndAndWhatTheDecoderHolds) {
    FedQueue q;
    EXPECT_TRUE(push(q, 1));
    q.pushEos();
    FedUnit u;
    ASSERT_TRUE(q.pop(u, 0));
    q.flush(0.0);
    EXPECT_FALSE(q.eos());
    q.giveBack(std::move(u));          // popped before the seek
    EXPECT_EQ(pop(q), -1);
}

TEST(NanoFedQueue, ARebuiltDecoderStartsEmptyButKeepsANewPlace) {
    FedQueue q;
    EXPECT_TRUE(push(q, 1));
    q.drop();
    EXPECT_EQ(pop(q), -1);
    q.flush(5.0);
    EXPECT_TRUE(push(q, 2));
    q.drop();                          // built again just as a seek came
    EXPECT_EQ(pop(q), 2);
}

TEST(NanoFedQueue, ClosingLetsTheDemuxerGo) {
    FedQueue q;
    for (size_t i = 0; i < FedQueue::kMaxUnits; i++) EXPECT_TRUE(push(q, 7));
    bool ok = true;
    std::thread demuxer([&] { ok = push(q, 9); });
    waitUntilFull(q);
    q.close();
    demuxer.join();
    EXPECT_FALSE(ok);
    EXPECT_FALSE(push(q, 9));
    q.open();
    EXPECT_EQ(pop(q), -1);
    EXPECT_TRUE(push(q, 3));
    EXPECT_EQ(pop(q), 3);
}
