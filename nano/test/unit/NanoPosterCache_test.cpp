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

// NanoPosterCache.h: which posters of the video rows are read and which stay in graphics memory.

#include "NanoPosterCache.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

using android::PosterCache;

namespace {

std::string video(int i) { return "/storage/A/Movies/" + std::to_string(i) + ".mp4"; }

// One frame that draws rows from..to-1; what it asks for is read before the next. Returns how many.
int drawRows(PosterCache* c, int from, int to, std::vector<PosterCache::Tex>* deleted) {
    for (PosterCache::Tex t : c->frame()) deleted->push_back(t);
    int asked = 0;
    for (int i = from; i < to; i++) {
        uint64_t ticket = 0;
        c->draw(video(i), &ticket);
        if (ticket == 0) continue;
        asked++;
        if (c->landed(video(i), ticket)) c->put(video(i), 1000u + (PosterCache::Tex)i);
    }
    return asked;
}

}  // namespace

TEST(PosterCacheTest, ALibraryOfThousandsReadsOnlyTheRowsDrawn) {
    PosterCache c;
    std::vector<PosterCache::Tex> deleted;
    EXPECT_EQ(9, drawRows(&c, 2000, 2009, &deleted));
    EXPECT_EQ(9u, c.size());
    EXPECT_EQ(0, drawRows(&c, 2000, 2009, &deleted));   // each once
    uint64_t ticket = 0;
    EXPECT_EQ(3004u, c.draw(video(2004), &ticket));
    EXPECT_EQ(0u, ticket);
    EXPECT_TRUE(deleted.empty());
}

TEST(PosterCacheTest, AFewReadsAreOutAtATime) {
    PosterCache c;
    c.frame();
    std::vector<uint64_t> tickets;
    for (int i = 0; i < 9; i++) {
        uint64_t ticket = 0;
        EXPECT_EQ(0u, c.draw(video(i), &ticket));
        if (ticket) tickets.push_back(ticket);
    }
    ASSERT_EQ((size_t)PosterCache::kReads, tickets.size());
    EXPECT_TRUE(c.landed(video(0), tickets[0]));
    c.put(video(0), 7);
    c.frame();
    uint64_t ticket = 0;
    EXPECT_EQ(7u, c.draw(video(0), &ticket));
    c.draw(video(8), &ticket);   // the next one's turn
    EXPECT_NE(0u, ticket);
}

TEST(PosterCacheTest, ScrollingThroughAThousandKeepsALimitAndTheRowsShown) {
    PosterCache c;
    std::vector<PosterCache::Tex> deleted;
    for (int top = 0; top < 1000; top++) {
        drawRows(&c, top, top + 9, &deleted);
        ASSERT_LE(c.size(), PosterCache::kKept + 9);
        for (int i = top; i < top + 9; i++)
            ASSERT_EQ(0, std::count(deleted.begin(), deleted.end(), 1000u + (PosterCache::Tex)i)) << i;
    }
    drawRows(&c, 999, 1008, &deleted);
    EXPECT_EQ(PosterCache::kKept, c.size());
    EXPECT_EQ(1008u - PosterCache::kKept, deleted.size());   // each deleted once, none lost
    std::sort(deleted.begin(), deleted.end());
    EXPECT_TRUE(std::unique(deleted.begin(), deleted.end()) == deleted.end());
    EXPECT_EQ(1000u, deleted.front());                       // the longest unseen
    EXPECT_GT(drawRows(&c, 0, 9, &deleted), 0);              // back at the top: read again
}

TEST(PosterCacheTest, AScreenOfMoreThanTheLimitIsNotReadOverAndOver) {
    PosterCache c;
    std::vector<PosterCache::Tex> deleted;
    const int many = (int)PosterCache::kKept + 40;
    EXPECT_EQ(many, drawRows(&c, 0, many, &deleted));
    EXPECT_EQ(0, drawRows(&c, 0, many, &deleted));
    EXPECT_TRUE(deleted.empty());
}

TEST(PosterCacheTest, AVideoWithoutAPosterIsReadOnce) {
    PosterCache c;
    uint64_t ticket = 0;
    c.frame();
    c.draw(video(1), &ticket);
    ASSERT_NE(0u, ticket);
    c.landed(video(1), ticket);   // nothing there: no put()
    c.frame();
    EXPECT_EQ(0u, c.draw(video(1), &ticket));
    EXPECT_EQ(0u, ticket);
}

// Change Icon while the old poster is still being read: the old one is not shown for the new one.
TEST(PosterCacheTest, ANewPosterIsReadAgainAndTheOldReadDropped) {
    PosterCache c;
    uint64_t old = 0, fresh = 0;
    c.frame();
    c.draw(video(1), &old);
    EXPECT_EQ(0u, c.forget(video(1)));
    c.draw(video(1), &fresh);
    ASSERT_NE(0u, fresh);
    ASSERT_NE(old, fresh);
    EXPECT_FALSE(c.landed(video(1), old));
    EXPECT_TRUE(c.landed(video(1), fresh));
    c.put(video(1), 5);
    EXPECT_EQ(5u, c.forget(video(1)));   // the caller deletes it
    EXPECT_EQ(0u, c.size());
}

// The menu over a game gives its graphics memory back while a read is out.
TEST(PosterCacheTest, ClearGivesEveryTextureBackOnce) {
    PosterCache c;
    std::vector<PosterCache::Tex> deleted;
    drawRows(&c, 0, 3, &deleted);
    uint64_t ticket = 0;
    c.draw(video(9), &ticket);
    ASSERT_NE(0u, ticket);
    EXPECT_EQ(3u, c.clear().size());
    EXPECT_EQ(0u, c.size());
    EXPECT_FALSE(c.landed(video(9), ticket));
    EXPECT_EQ(3, drawRows(&c, 0, 3, &deleted));
}
