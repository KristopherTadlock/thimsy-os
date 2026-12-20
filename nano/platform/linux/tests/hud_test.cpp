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

// The HUD seam's Linux side (platform/seams/Hud.h, parity-08): the session's sys.thimsy.hud.*
// keys, one step per change, volume first, the first call only recording.

#include <gtest/gtest.h>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "platform/seams/Hud.h"

namespace hud = nanoseam::hud;

namespace {

class LinuxHud : public compat_test::StoreTest {};

}  // namespace

TEST_F(LinuxHud, StepsAreReportedOnceVolumeFirst) {
    EXPECT_TRUE(hud::present());
    property_set(hud::kVolumeKey, "60");
    hud::Step step;
    EXPECT_FALSE(hud::take(&step));   // the first call only records: no bar for a left-over level
    EXPECT_FALSE(hud::take(&step));   // unchanged: nothing
    property_set(hud::kVolumeKey, "65");
    ASSERT_TRUE(hud::take(&step));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Volume);
    EXPECT_EQ(step.value, 65);
    EXPECT_FALSE(hud::take(&step));
    // Both changed: volume first, brightness on the next call.
    property_set(hud::kBrightnessKey, "126");
    property_set(hud::kVolumeKey, "70");
    ASSERT_TRUE(hud::take(&step));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Volume);
    EXPECT_EQ(step.value, 70);
    ASSERT_TRUE(hud::take(&step));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Brightness);
    EXPECT_EQ(step.value, 126);
    EXPECT_FALSE(hud::take(&step));
    // A step at the limit rewrites the same value: still a step (the serial moved).
    property_set(hud::kVolumeKey, "70");
    ASSERT_TRUE(hud::take(&step));
    EXPECT_EQ(step.value, 70);
    // Out of range is no step.
    property_set(hud::kVolumeKey, "700");
    property_set(hud::kBrightnessKey, "0");
    EXPECT_FALSE(hud::take(&step));
}
