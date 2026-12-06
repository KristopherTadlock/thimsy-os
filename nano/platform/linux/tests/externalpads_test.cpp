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

// The Linux external controllers (ExternalPads.h; W31-external-controllers) on a scratch property
// store, with thimsy-padd's keys written as padd writes them: the list (ids, numbers, the names from
// the player keys) and the requests (a new seq each time, past one an earlier Nano or padd left).

#include "ExternalPads.h"

#include <memory>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "thimsy/padd_protocol.h"

using compat_test::ScratchDir;
namespace pp = thimsy::padd;

namespace {

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

class LinuxExternalPadsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        pads = nanolinux::externalpads::create();
        ASSERT_TRUE(pads != nullptr);
    }

    ScratchDir dir;
    std::unique_ptr<nanoplat::ExternalPads> pads;
};

TEST_F(LinuxExternalPadsTest, NothingPublishedIsNoPads) {
    EXPECT_TRUE(pads->available());
    EXPECT_TRUE(pads->list().empty());
}

// Player 1's name is the merged pad's key, the others their player keys; past the players padd
// publishes there is no name. A malformed pair is left out.
TEST_F(LinuxExternalPadsTest, TheListIsPaddsPadsWithTheirNames) {
    ASSERT_EQ(property_set(pp::kPadsKey, "3:1 5:2 x:4 9:9"), 0);
    ASSERT_EQ(property_set(pp::kMergedKey, "- 045e:028e Microsoft X-Box 360 pad"), 0);
    ASSERT_EQ(property_set("sys.thimsy.padd.player.2", "event21 2dc8:6006 8BitDo Pro 2"), 0);
    const std::vector<nanoplat::ExternalPad> got = pads->list();
    ASSERT_EQ(got.size(), 3u);
    EXPECT_EQ(got[0].id, 3);
    EXPECT_EQ(got[0].player, 1);
    EXPECT_EQ(got[0].name, "Microsoft X-Box 360 pad");
    EXPECT_EQ(got[1].id, 5);
    EXPECT_EQ(got[1].player, 2);
    EXPECT_EQ(got[1].name, "8BitDo Pro 2");
    EXPECT_EQ(got[2].id, 9);
    EXPECT_EQ(got[2].player, 9);
    EXPECT_EQ(got[2].name, "");
}

// Each request has a new seq, so padd acts on every one, even the same request twice; a request an
// earlier Nano left is counted on from.
TEST_F(LinuxExternalPadsTest, EachRequestIsNew) {
    EXPECT_TRUE(pads->assign(5, 1));
    EXPECT_EQ(prop(pp::kAssignKey), "1 5 1");
    EXPECT_TRUE(pads->assign(5, 1));
    EXPECT_EQ(prop(pp::kAssignKey), "2 5 1");
    ASSERT_EQ(property_set(pp::kAssignKey, "41 0 2"), 0);
    EXPECT_TRUE(pads->assign(3, 4));
    EXPECT_EQ(prop(pp::kAssignKey), "42 3 4");
    long seq = 0;
    int id = 0, player = 0;
    ASSERT_TRUE(pp::parseAssign(prop(pp::kAssignKey), &seq, &id, &player));
    EXPECT_EQ(seq, 42);
    EXPECT_EQ(id, 3);
    EXPECT_EQ(player, 4);
}

}  // namespace
