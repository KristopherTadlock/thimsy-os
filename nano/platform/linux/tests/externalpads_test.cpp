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

// The Linux external controllers (ExternalPads.h) on a scratch property store and a slots file written as
// thimsy-padd writes it (its core/PadSlots.h formatSlotsFile, gammapad's format): the list, the commands
// (a new seq each time, past one an earlier Nano or padd left), and the names the shared readers use.

#include "ExternalPads.h"

#include <stdio.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "NanoExtPads.h"
#include "NanoSlots.h"
#include "thimsy/padd_protocol.h"

using compat_test::ScratchDir;
namespace pp = thimsy::padd;

namespace {

const char kBoot[] = "11111111-2222-3333-4444-555555555555";

// The handheld docked with three pads: one merged into player 1, one given player 2 by hand, one waiting;
// one that left.
std::string slotsText(const std::string& boot = kBoot) {
    return "boot " + boot + "\nformat 1\nsession 7\nmerge 1\nslot 1 live\nslot 2 live\n"
           "pad 0 1 builtin auto norumble 5448:0001:0001 - Thimsy Gamepad\n"
           "pad 41001 1 ext auto rumble 045e:028e:0114 - Microsoft X-Box 360 pad\n"
           "pad 41002 2 ext manual norumble 2dc8:6006:0111 e4%3A17 8BitDo Pro 2\n"
           "padkey 41002 2dc8:6006:e4%3A17 8BitDo Pro 2\n"
           "pad 41003 0 ext waiting norumble 054c:0ce6:8111 - DualSense Wireless Controller\n"
           "seen 4 manual 057e:2009:: Pro Controller\n";
}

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
        nanolinux::externalpads::Options o;
        o.slotsFile = dir / "padd-slots";
        o.bootId = kBoot;
        pads = nanolinux::externalpads::create(o);
        ASSERT_TRUE(pads != nullptr);
    }

    void write(const std::string& text) {
        FILE* f = fopen((dir / "padd-slots").c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        ASSERT_EQ(fwrite(text.data(), 1, text.size(), f), text.size());
        ASSERT_EQ(fclose(f), 0);
    }

    ScratchDir dir;
    std::unique_ptr<nanoplat::ExternalPads> pads;
};

TEST_F(LinuxExternalPadsTest, NoFileIsNotAvailable) {
    EXPECT_FALSE(pads->available());
    EXPECT_TRUE(pads->list().empty());
    std::vector<nanoplat::ExternalPad> read(1);
    EXPECT_FALSE(pads->read(&read));
    EXPECT_TRUE(read.empty());
}

// Another boot's file (a /run kept over a restart in a container; the rule is gammapad's) lists nobody.
TEST_F(LinuxExternalPadsTest, AnotherBootsFileIsNotRead) {
    write(slotsText("99999999-2222-3333-4444-555555555555"));
    EXPECT_FALSE(pads->available());
    EXPECT_TRUE(pads->list().empty());
}

TEST_F(LinuxExternalPadsTest, TheListIsPaddsSlots) {
    write(slotsText());
    EXPECT_TRUE(pads->available());
    const std::vector<nanoplat::ExternalPad> got = pads->list();
    ASSERT_EQ(got.size(), 4u);   // a controller that left is not listed
    EXPECT_TRUE(got[0].builtIn);
    EXPECT_EQ(got[0].player, 1);
    EXPECT_FALSE(got[0].canVibrate);
    EXPECT_EQ(got[1].id, 41001);
    EXPECT_EQ(got[1].player, 1);
    EXPECT_EQ(got[1].name, "Microsoft X-Box 360 pad");
    EXPECT_TRUE(got[1].canVibrate);
    EXPECT_FALSE(got[1].manual);
    EXPECT_EQ(got[2].player, 2);
    EXPECT_TRUE(got[2].manual);
    EXPECT_FALSE(got[2].canVibrate);
    EXPECT_EQ(got[3].player, 0);   // waiting
    EXPECT_LT(got[1].order, got[2].order);
    std::vector<nanoplat::ExternalPad> read;
    EXPECT_TRUE(pads->read(&read));
    EXPECT_EQ(read, got);
    // padd wrote a new file: the next read has it.
    write(std::string("boot ") + kBoot + "\nformat 1\nsession 7\nmerge 0\n");
    EXPECT_TRUE(pads->available());
    EXPECT_TRUE(pads->list().empty());
}

// What the shared screen shows of it: Merge, the built-in row, then each controller.
TEST_F(LinuxExternalPadsTest, TheScreensRows) {
    write(slotsText());
    EXPECT_FALSE(pads->needsControllerEnable());   // padd always runs
    const auto rows = android::extpads::buildRows(pads->list(), true, true, android::extpads::identityTr);
    ASSERT_EQ(rows.size(), 5u);
    EXPECT_EQ(rows[0].kind, android::extpads::RowKind::Merge);
    EXPECT_EQ(rows[1].kind, android::extpads::RowKind::BuiltIn);
    EXPECT_EQ(rows[2].label, "Microsoft X-Box 360 pad");
    EXPECT_EQ(rows[2].value, "Player 1");
    EXPECT_TRUE(rows[2].canVibrate);
    EXPECT_EQ(rows[3].label, "8BitDo Pro 2");
    EXPECT_EQ(rows[3].value, "Player 2 *");
    EXPECT_FALSE(rows[3].canVibrate);
    EXPECT_EQ(rows[4].value, "Waiting");
}

// Each request has a new seq, so padd acts on every one, even the same request twice; a request an
// earlier Nano left is counted on from. Automatic is 0, and all 16 players can be asked for.
TEST_F(LinuxExternalPadsTest, EachAssignIsNew) {
    EXPECT_TRUE(pads->assign(5, 1));
    EXPECT_EQ(prop(pp::kAssignKey), "1 5 1");
    EXPECT_TRUE(pads->assign(5, 1));
    EXPECT_EQ(prop(pp::kAssignKey), "2 5 1");
    ASSERT_EQ(property_set(pp::kAssignKey, "41 0 2"), 0);
    EXPECT_TRUE(pads->assign(3, 0));
    EXPECT_EQ(prop(pp::kAssignKey), "42 3 0");
    EXPECT_TRUE(pads->assign(41002, 16));
    // As padd reads it.
    long seq = 0;
    int id = 0, player = 0;
    ASSERT_TRUE(pp::parseAssign(prop(pp::kAssignKey), &seq, &id, &player));
    EXPECT_EQ(seq, 43);
    EXPECT_EQ(id, 41002);
    EXPECT_EQ(player, 16);
}

TEST_F(LinuxExternalPadsTest, VibrateSaysItsNumber) {
    EXPECT_EQ(pads->lastVibrateSeq(), -1);
    EXPECT_TRUE(pads->vibrate(41001));
    EXPECT_EQ(prop(pp::kVibrateKey), pp::vibrateValue(1, 41001));
    EXPECT_EQ(pads->lastVibrateSeq(), 1);
    EXPECT_TRUE(pads->vibrate(41001));
    EXPECT_EQ(pads->lastVibrateSeq(), 2);
    EXPECT_STREQ(pads->vibratedKey(), pp::kVibratedKey);
    using android::extpads::Vibrated;
    EXPECT_EQ(android::extpads::parseVibrated("2 busy", pads->lastVibrateSeq()), Vibrated::Busy);
    EXPECT_EQ(android::extpads::parseVibrated("1 ok", pads->lastVibrateSeq()), Vibrated::Ignore);
}

TEST_F(LinuxExternalPadsTest, IdentifyIsOnThenOff) {
    EXPECT_TRUE(pads->identify(true));
    EXPECT_EQ(prop(pp::kIdentifyKey), pp::identifyValue(1, true));
    EXPECT_TRUE(pads->identify(false));
    EXPECT_EQ(prop(pp::kIdentifyKey), pp::identifyValue(2, false));
    EXPECT_STREQ(pads->pressedKey(), pp::kPressedKey);
}

// createPlatform's useSlotNames: the shared readers (launch sessions, the runner, Button Map, the "All 16
// players are taken" notice) read padd's file and keys, and look at no Controller Enable.
TEST(LinuxSlotNames, AreTheProtocols) {
    const android::nanoslots::Names before = android::nanoslots::names();
    nanolinux::externalpads::useSlotNames();
    const android::nanoslots::Names& n = android::nanoslots::names();
    EXPECT_STREQ(n.slotsFile, pp::kSlotsFile);
    EXPECT_STREQ(n.slotsGen, pp::kSlotsGenKey);
    EXPECT_STREQ(n.playersFile, pp::kPlayersFile);
    EXPECT_EQ(n.enableKey, nullptr);
    EXPECT_EQ(n.serviceKey, nullptr);
    EXPECT_STREQ(android::nanoslots::kSessionProp, pp::kSessionKey);   // one name on both builds
    android::nanoslots::names() = before;
}

}  // namespace
