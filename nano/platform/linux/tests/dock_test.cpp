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

// Linux's Dock seam (platform/seams/Dock.h; W40-D7d, CU-W40-D7-4): Nano's home sleep loop wakes on a
// controller's button only while the session's Doze module says it holds a docked doze.
#include <string>

#include <gtest/gtest.h>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "platform/seams/Dock.h"
#include "thimsy/padd_protocol.h"

using compat_test::ScratchDir;
namespace pp = thimsy::padd;

namespace {

class LinuxDock : public ::testing::Test {
 protected:
    ScratchDir dir;
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
    }
};

}  // namespace

TEST_F(LinuxDock, HeldOnlyWhileTheSessionSaysSo) {
    EXPECT_FALSE(nanoseam::dock::heldAwakeForDock());   // unset: the session holds nothing
    ASSERT_EQ(property_set(pp::kDockIdleKey, "1"), 0);
    EXPECT_TRUE(nanoseam::dock::heldAwakeForDock());
    ASSERT_EQ(property_set(pp::kDockIdleKey, "0"), 0);
    EXPECT_FALSE(nanoseam::dock::heldAwakeForDock());
}
