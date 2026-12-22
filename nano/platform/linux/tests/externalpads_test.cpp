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
#include "NanoExtPads.h"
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

// The built-in controls are always listed, as player 1, never assigned and never with a motor.
TEST_F(LinuxExternalPadsTest, NothingPublishedIsTheBuiltInControlsAlone) {
    EXPECT_TRUE(pads->available());
    const std::vector<nanoplat::ExternalPad> got = pads->list();
    ASSERT_EQ(got.size(), 1u);
    EXPECT_TRUE(got[0].builtIn);
    EXPECT_EQ(got[0].id, nanolinux::externalpads::kBuiltInPadId);
    EXPECT_EQ(got[0].player, 1);
    EXPECT_FALSE(got[0].canVibrate);
    std::vector<nanoplat::ExternalPad> read;
    EXPECT_TRUE(pads->read(&read));
    EXPECT_EQ(read, got);
}

// What the shared screen shows of it: Merge, the built-in row, then each pad with its player.
TEST_F(LinuxExternalPadsTest, TheScreensRows) {
    ASSERT_EQ(property_set(pp::kPadsKey, "3:1 5:2"), 0);
    ASSERT_EQ(property_set(pp::kMergedKey, "- 045e:028e Microsoft X-Box 360 pad"), 0);
    ASSERT_EQ(property_set("sys.thimsy.padd.player.2", "event21 2dc8:6006 8BitDo Pro 2"), 0);
    EXPECT_FALSE(pads->needsControllerEnable());   // padd always runs
    const auto rows = android::extpads::buildRows(pads->list(), true, true, android::extpads::identityTr);
    ASSERT_EQ(rows.size(), 4u);
    EXPECT_EQ(rows[0].kind, android::extpads::RowKind::Merge);
    EXPECT_EQ(rows[1].kind, android::extpads::RowKind::BuiltIn);
    EXPECT_EQ(rows[2].label, "Microsoft X-Box 360 pad");
    EXPECT_EQ(rows[2].value, "Player 1");
    EXPECT_EQ(rows[3].label, "8BitDo Pro 2");
    EXPECT_EQ(rows[3].value, "Player 2");
    EXPECT_FALSE(rows[3].canVibrate);   // no Vibrate prompt until padd can
}

// Player 1's name is the merged pad's key, the others their player keys; past the players padd
// publishes there is no name. A malformed pair is left out.
TEST_F(LinuxExternalPadsTest, TheListIsPaddsPadsWithTheirNames) {
    ASSERT_EQ(property_set(pp::kPadsKey, "3:1 5:2 x:4 9:9"), 0);
    ASSERT_EQ(property_set(pp::kMergedKey, "- 045e:028e Microsoft X-Box 360 pad"), 0);
    ASSERT_EQ(property_set("sys.thimsy.padd.player.2", "event21 2dc8:6006 8BitDo Pro 2"), 0);
    const std::vector<nanoplat::ExternalPad> got = pads->list();
    ASSERT_EQ(got.size(), 4u);
    EXPECT_TRUE(got[0].builtIn);
    EXPECT_EQ(got[1].id, 3);
    EXPECT_EQ(got[1].player, 1);
    EXPECT_EQ(got[1].name, "Microsoft X-Box 360 pad");
    EXPECT_EQ(got[2].id, 5);
    EXPECT_EQ(got[2].player, 2);
    EXPECT_EQ(got[2].name, "8BitDo Pro 2");
    EXPECT_EQ(got[3].id, 9);
    EXPECT_EQ(got[3].player, 9);
    EXPECT_EQ(got[3].name, "");
    EXPECT_LT(got[1].order, got[2].order);   // connection order, for names twice there
}

// padd's plan has no Automatic and publishes 8 players (CU-SYNC57-6): neither is asked for. Vibrate and
// the reports are not there yet, and identify mode is taken without a write.
TEST_F(LinuxExternalPadsTest, WhatPaddCannotDoYetIsNotAsked) {
    EXPECT_FALSE(pads->assign(5, 0));
    EXPECT_FALSE(pads->assign(5, pp::kMaxPublishedPlayers + 1));
    EXPECT_EQ(prop(pp::kAssignKey), "");
    EXPECT_TRUE(pads->assign(5, pp::kMaxPublishedPlayers));
    EXPECT_FALSE(pads->vibrate(5));
    EXPECT_TRUE(pads->identify(true));
    EXPECT_STREQ(pads->pressedKey(), "");
    EXPECT_STREQ(pads->vibratedKey(), "");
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
