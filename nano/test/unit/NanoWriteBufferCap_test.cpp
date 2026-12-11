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

// NanoWriteBufferCap.h (W40-D8f, CU-W40-D8-6): the write buffer's range, the order of its two writes and
// the number both builds and thimsy-session read, one copy for all of them.
#include <gtest/gtest.h>

#include "NanoWriteBuffer.h"
#include "NanoWriteBufferCap.h"

using namespace android::writebuf;

TEST(WriteBufferCap, nano144sSizes) {
    EXPECT_EQ(kIdleCap, 33554432);
    EXPECT_EQ(backgroundFor(kIdleCap), 16777216);   // gammaos-nano.rc's and S00base's boot values
    EXPECT_EQ(kMinCap, 4 * kMiB);
    EXPECT_EQ(kMaxCap, 64 * kMiB);
    // The controller's own starts and steps stay inside the range.
    EXPECT_TRUE(capOk(kIdleCap));
    EXPECT_TRUE(capOk(kInternalStart));
    EXPECT_TRUE(capOk(kRemovableStart));
    EXPECT_TRUE(capOk(clampCap(1)));
    EXPECT_TRUE(capOk(clampCap(INT64_MAX / 2)));
    EXPECT_FALSE(capOk(kMinCap - 1));
    EXPECT_FALSE(capOk(kMaxCap + 1));
}

TEST(WriteBufferCap, TheBackgroundPartIsNeverOverTheLimitBetweenTheWrites) {
    // Down: the background part first. Up, the same, or unknown: the limit first.
    EXPECT_TRUE(backgroundFirst(8 * kMiB, kIdleCap));
    EXPECT_FALSE(backgroundFirst(48 * kMiB, kIdleCap));
    EXPECT_FALSE(backgroundFirst(kIdleCap, kIdleCap));
    EXPECT_FALSE(backgroundFirst(8 * kMiB, -1));
}

TEST(WriteBufferCap, TheNumberIsAWholeNumber) {
    int64_t v = -1;
    EXPECT_TRUE(parseCap("33554432", &v));
    EXPECT_EQ(v, 33554432);
    EXPECT_TRUE(parseCap("16777216\n", &v));   // as /proc gives it
    EXPECT_EQ(v, 16777216);
    for (const char* bad : {"", "-1", "12 MB", "0x100", "1e6", "12\n3", " 12", "99999999999999999999"})
        EXPECT_FALSE(parseCap(bad, &v)) << bad;
    EXPECT_FALSE(parseCap(nullptr, &v));
}
