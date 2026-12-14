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

// The firmware's menu feed (platform/firmware/MenuFeed.cpp; platform/seams/MenuFeed.h): none.
// menuFeedPresent() is false, which is what lets NanoMenu::menuFeedPoll return at once on Android and
// pollInput walk its devices in place (stack review round 2, I5); the other calls stay no-ops.

#include <linux/input.h>

#include <vector>

#include <gtest/gtest.h>

#include "platform/seams/MenuFeed.h"

TEST(FirmwareMenuFeed, ThereIsNone) {
    EXPECT_FALSE(nanoseam::menuFeedPresent());
    nanoseam::menuFeedStandby(true);
    EXPECT_EQ(nanoseam::menuFeedFd(), -1);
    std::vector<struct input_event> out;
    EXPECT_EQ(nanoseam::readMenuFeed(&out), 0u);
    EXPECT_TRUE(out.empty());
    EXPECT_FALSE(nanoseam::menuFeedPresent());
}
