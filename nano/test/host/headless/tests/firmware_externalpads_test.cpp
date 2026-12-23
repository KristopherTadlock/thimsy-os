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

// The firmware's external controllers (platform/firmware/ExternalPads.cpp; player_slots_plan.md 7.8 and
// 10.1), compiled and run off Android: with no slots file (gammapad has published none) the screen gets no
// list, and each request goes out in the property gammapad watches, numbered on from the one there.

#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <nanocompat/nanocompat.h>

#include "NanoExtPads.h"
#include "NanoSlots.h"
#include "headless_test_util.h"
#include "platform/firmware/ExternalPads.h"

using headless_test::TmpDir;

namespace {

class FirmwareExternalPads : public ::testing::Test {
 protected:
    void SetUp() override {
        nanocompat::InitOptions o;
        o.persistFile = dir / "persist.props";
        o.runDir = dir / "run";
        o.watch = false;
        std::string err;
        ASSERT_TRUE(nanocompat::init(o, &err)) << err;
        for (const char* key : {"sys.gammaos.gamepad.assign", "sys.gammaos.gamepad.vibrate", "sys.gammaos.gamepad.identify"})
            property_set(key, "");
        pads = nanofirmware::createExternalPads();
    }
    static std::string prop(const char* key) {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(key, v, "");
        return v;
    }

    TmpDir dir;
    std::unique_ptr<nanoplat::ExternalPads> pads;
};

}  // namespace

TEST_F(FirmwareExternalPads, NoSlotsFileIsNoList) {
    if (access(android::nanoslots::kSlotsFile, F_OK) == 0) return;  // an Android device's own
    EXPECT_FALSE(pads->available());
    EXPECT_TRUE(pads->list().empty());
    std::vector<nanoplat::ExternalPad> got(1);
    EXPECT_FALSE(pads->read(&got));
    EXPECT_TRUE(got.empty());
}

TEST_F(FirmwareExternalPads, RequestsAreNumberedInGammapadsProperties) {
    EXPECT_TRUE(pads->assign(1005, 3));
    EXPECT_EQ(prop("sys.gammaos.gamepad.assign"), "1 1005 3");
    EXPECT_TRUE(pads->assign(1005, 0));  // Automatic
    EXPECT_EQ(prop("sys.gammaos.gamepad.assign"), "2 1005 0");
    EXPECT_EQ(pads->lastVibrateSeq(), -1);
    property_set("sys.gammaos.gamepad.vibrate", "41 7");  // a Nano before this one
    EXPECT_TRUE(pads->vibrate(1006));
    EXPECT_EQ(prop("sys.gammaos.gamepad.vibrate"), "42 1006");
    EXPECT_EQ(pads->lastVibrateSeq(), 42);
    EXPECT_TRUE(pads->identify(true));
    EXPECT_EQ(prop("sys.gammaos.gamepad.identify"), "1 on");
    EXPECT_TRUE(pads->identify(false));
    EXPECT_EQ(prop("sys.gammaos.gamepad.identify"), "2 off");
}

TEST_F(FirmwareExternalPads, ItsAnswersAreGammapads) {
    EXPECT_EQ(std::string(pads->pressedKey()), "sys.gammaos.gamepad.pressed");
    EXPECT_EQ(std::string(pads->vibratedKey()), "sys.gammaos.gamepad.vibrated");
    EXPECT_TRUE(pads->needsControllerEnable());
}
