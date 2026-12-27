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

// A line of hints that is wider than its screen or panel is drawn smaller.
#include <gtest/gtest.h>

#include "NanoRowFit.h"

using android::rowfit::shrink;
using android::rowfit::shrinkLine;

TEST(NanoRowFit, AFooterChangesOnlyWhenItIsCut) {
    EXPECT_EQ(shrinkLine(720.0f, 500.0f), 1.0f);
    EXPECT_EQ(shrinkLine(720.0f, 710.0f), 1.0f);     // near the edges, but whole: as it was
    EXPECT_NEAR(shrinkLine(480.0f, 600.0f) * 600.0f, 460.8f, 0.01f);
    EXPECT_EQ(shrinkLine(0.0f, 100.0f), 1.0f);
}

TEST(NanoRowFit, NoRoomOrNoTextChangesNothing) {
    EXPECT_NEAR(shrink(0.0f, 100.0f), 1.0f, 0.0001f);
    EXPECT_NEAR(shrink(100.0f, 0.0f), 1.0f, 0.0001f);
}
