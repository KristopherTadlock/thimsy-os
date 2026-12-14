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

// The host's menu feed (platform/host/FakeMenuFeed.h, W40-D3c, CU-W40-D3-6): the runner's `feed`
// lines reach Nano through the MenuFeed seam only while the fake input policy has the game's pad
// silenced, as Linux's padd tap; what arrives before that is dropped, as Linux's standby read.

#include <linux/input.h>

#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "headless_test_util.h"
#include "platform/host/FakeInput.h"
#include "platform/host/FakeMenuFeed.h"
#include "platform/host/HostControl.h"
#include "platform/seams/MenuFeed.h"

using namespace nanohost;
using headless_test::TmpDir;

namespace {

struct FakeMenuFeedTest : public ::testing::Test {
    TmpDir dir;
    std::string events;
    std::unique_ptr<nanoplat::InputPolicy> input;

    void SetUp() override {
        resetForTest();
        resetMenuFeedForTest();
        events = dir / "events.jsonl";
        ASSERT_TRUE(openEvents(events));
        input = createFakeInput();
        ASSERT_TRUE(installMenuFeed());
    }
    void TearDown() override {
        resetMenuFeedForTest();
        resetForTest();
    }
    size_t count(const std::string& needle) {
        size_t n = 0;
        for (const auto& l : headless_test::lines(headless_test::readFile(events))) n += l.find(needle) != std::string::npos;
        return n;
    }
};

TEST_F(FakeMenuFeedTest, ClosedUntilTheGamePadIsSilenced) {
    EXPECT_TRUE(nanoseam::menuFeedPresent());   // the host has a feed, as Linux: NanoMenu polls it
    EXPECT_EQ(nanoseam::menuFeedFd(), -1);
    ASSERT_TRUE(feedEvent(EV_KEY, BTN_SOUTH, 1));
    std::vector<struct input_event> out;
    EXPECT_EQ(nanoseam::readMenuFeed(&out), 0u);  // dropped, as Linux's standby read
    EXPECT_TRUE(out.empty());
    const MenuFeedRecord r = menuFeedRecord();
    EXPECT_EQ(r.written, 1u);
    EXPECT_EQ(r.dropped, 1u);
    EXPECT_EQ(r.delivered, 0u);
}

TEST_F(FakeMenuFeedTest, DeliversWhileSilenced) {
    input->silenceGamePad(true);
    ASSERT_GE(nanoseam::menuFeedFd(), 0);
    ASSERT_TRUE(handleControl("feed 0xF5 1 1"));  // a Quick Menu summon (nanoseam::kMenuSummonEvent)
    ASSERT_TRUE(feedEvent(EV_KEY, BTN_EAST, 1));
    std::vector<struct input_event> out;
    ASSERT_EQ(nanoseam::readMenuFeed(&out), 2u);
    EXPECT_EQ(out[0].type, nanoseam::kMenuSummonEvent);
    EXPECT_EQ(out[0].code, 1);
    EXPECT_EQ(out[1].type, EV_KEY);
    EXPECT_EQ(out[1].code, BTN_EAST);
    EXPECT_EQ(out[1].value, 1);
    EXPECT_EQ(nanoseam::readMenuFeed(&out), 0u);  // drained
    EXPECT_EQ(menuFeedRecord().delivered, 2u);

    // Beside each event, the code a Custom Button Actions capture stores (round 2's I1): the key's
    // position in gammapad's numbering (the left button 307, the top 308), any other event as read.
    ASSERT_TRUE(feedEvent(EV_KEY, BTN_WEST, 1));
    ASSERT_TRUE(feedEvent(EV_KEY, BTN_SOUTH, 1));
    out.clear();
    std::vector<int> rules;
    ASSERT_EQ(nanoseam::readMenuFeed(&out, &rules), 2u);
    EXPECT_EQ(rules, (std::vector<int>{BTN_NORTH, BTN_SOUTH}));
    EXPECT_EQ(count("\"type\":245,\"code\":1,\"value\":1"), 1u);

    input->silenceGamePad(false);
    EXPECT_EQ(nanoseam::menuFeedFd(), -1);
}

TEST_F(FakeMenuFeedTest, StandbyIsRecordedAndToldOnChange) {
    nanoseam::menuFeedStandby(true);
    nanoseam::menuFeedStandby(true);
    nanoseam::menuFeedStandby(false);
    const MenuFeedRecord r = menuFeedRecord();
    EXPECT_EQ(r.standbyCalls, 3);
    EXPECT_FALSE(r.standby);
    EXPECT_EQ(count("\"op\":\"standby\",\"on\":true"), 1u);
    EXPECT_EQ(count("\"op\":\"standby\",\"on\":false"), 1u);
}

TEST_F(FakeMenuFeedTest, InstallIsOnceAndResetClosesIt) {
    EXPECT_TRUE(installMenuFeed());
    EXPECT_TRUE(menuFeedRecord().installed);
    resetMenuFeedForTest();
    EXPECT_FALSE(feedEvent(EV_KEY, BTN_SOUTH, 1));
    EXPECT_FALSE(handleControl("feed 1 304 1"));  // the handler went with it
}

}  // namespace
