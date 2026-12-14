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

// The host's PadOpen (platform/host/PadOpen.cpp; platform/seams/PadOpen.h, CU-W40-D5-9): Linux's
// rule (platform/linux/PadOpenKey.h) over the host's property store. A request waiting is seen
// without taking it, and the home's tick (NanoMenu::padOpenTick, through takeWhenReady) asks whether
// the home could start an app only then (stack review round 2, M4).

#include <optional>
#include <string>

#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <nanocompat/nanocompat.h>

#include "headless_test_util.h"
#include "platform/linux/PadOpenKey.h"
#include "platform/seams/PadOpen.h"
#include "thimsy/padd_protocol.h"

using headless_test::TmpDir;
namespace pp = thimsy::padd;

namespace {

class FakePadOpen : public ::testing::Test {
 protected:
    void SetUp() override {
        nanocompat::InitOptions o;
        o.persistFile = dir / "persist.props";
        o.runDir = dir / "run";
        o.watch = false;
        std::string err;
        ASSERT_TRUE(nanocompat::init(o, &err)) << err;
    }
    static std::string key() {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(pp::kPadOpenKey, v, "");
        return v;
    }

    TmpDir dir;
};

}  // namespace

TEST_F(FakePadOpen, PendingReadsTheKeyAndLeavesIt) {
    EXPECT_FALSE(nanoseam::padopen::pending());
    const std::string v = pp::padOpenValue(nanolinux::padopen::monotonicMs(), "ppsspp");
    ASSERT_EQ(property_set(pp::kPadOpenKey, v.c_str()), 0);
    EXPECT_TRUE(nanoseam::padopen::pending());
    EXPECT_EQ(key(), v);
    EXPECT_EQ(nanoseam::padopen::take().value_or(""), "ppsspp");
    EXPECT_EQ(key(), "");
    EXPECT_FALSE(nanoseam::padopen::pending());
}

TEST_F(FakePadOpen, TheHomeIsAskedOnlyWithARequestWaiting) {
    int asked = 0;
    bool ready = false;
    auto home = [&]() { asked++; return ready; };
    EXPECT_FALSE(nanoseam::padopen::takeWhenReady(home));
    EXPECT_EQ(asked, 0);   // the idle home: nothing asked

    const std::string v = pp::padOpenValue(nanolinux::padopen::monotonicMs(), "retroarch");
    ASSERT_EQ(property_set(pp::kPadOpenKey, v.c_str()), 0);
    EXPECT_FALSE(nanoseam::padopen::takeWhenReady(home));
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(key(), v);   // not ready: the request waits

    ready = true;
    EXPECT_EQ(nanoseam::padopen::takeWhenReady(home).value_or(""), "retroarch");
    EXPECT_EQ(asked, 2);
    EXPECT_EQ(key(), "");
}
