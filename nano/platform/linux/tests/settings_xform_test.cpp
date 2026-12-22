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

// PADD-XFORM's padd settings (libthimsy's padd_settings.d/xform.inc; docs/linux/controls.md 11.8)
// on a scratch property store: padd applies every one, so Nano's Gamepad Settings rows show on
// Linux and keep what they write, under Android's key, where padd reads it. The calibrating key is
// one padd watches while Nano's wizard is open, not a setting: no Settings row writes it.

#include "Capabilities.h"
#include "Settings.h"

#include <memory>
#include <string>

#include <cutils/properties.h>
#include <linux/input.h>

#include "compat_test_util.h"
#include "platform/seams/PadAxes.h"

using compat_test::ScratchDir;
using nanoplat::SettingSource;

namespace {

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "<unset>");
    return v;
}

class XformSettingsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        settings = nanolinux::settings::create(nullptr);
        ASSERT_TRUE(settings != nullptr);
    }

    ScratchDir dir;
    std::unique_ptr<nanoplat::Settings> settings;
};

struct KeyValue {
    const char* key;
    const char* value;   // a value the row writes (test/fixtures/padtransform/cases.json's shapes)
};

// Every THIMSY_PADD_SETTING line of xform.inc.
const KeyValue kXformSettings[] = {
    {"persist.gammaos.gamepad.invert_left", "1"},
    {"persist.gammaos.gamepad.invert_right", "1"},
    {"persist.gammaos.gamepad.analog_to_dpad", "1"},
    {"persist.gammaos.gamepad.dpad_to_analog", "1"},
    {"persist.gammaos.gamepad.dpad_threshold", "60"},
    {"persist.gammaos.gamepad.global_sensitivity", "150"},
    {"persist.gammaos.gamepad.remap_btn", "305:304,310:311"},
    {"persist.gammaos.gamepad.remap_axis", "0:3"},
    {"persist.gammaos.gamepad.combo_map", "314+315:316"},
    {"persist.gammaos.gamepad.axis_btn", "5:313:80:60:h"},
    {"persist.gammaos.gamepad.btn_axis", "312:10,313:9:16384:1"},
    {"persist.gammaos.gamepad.blacklist_pass", "316"},
    {"persist.gammaos.gamepad.cal_axis0", "0,-25000,25000,0,1.000,0"},
    {"persist.gammaos.gamepad.cal_axis1", "0,-25000,25000,0,1.000,0"},
    {"persist.gammaos.gamepad.cal_axis3", "0,-25000,25000,0,1.000,0"},
    {"persist.gammaos.gamepad.cal_axis4", "0,-25000,25000,0,1.000,0"},
    {"persist.gammaos.gamepad.pwm_enable", "1"},
    {"persist.gammaos.gamepad.pwm_intensity", "64"},
};

TEST_F(XformSettingsTest, EveryXformSettingIsPaddsAndRoundTrips) {
    for (const KeyValue& kv : kXformSettings) {
        EXPECT_TRUE(nanolinux::settings::isPaddSetting(kv.key)) << kv.key;
        EXPECT_TRUE(settings->supports(SettingSource::kProp, kv.key)) << kv.key;
        EXPECT_EQ(settings->read(SettingSource::kProp, kv.key, "def"), "def") << kv.key;   // unset
        EXPECT_TRUE(settings->write(SettingSource::kProp, kv.key, kv.value)) << kv.key;
        EXPECT_EQ(prop(kv.key), kv.value) << kv.key;   // under Android's key, where padd reads it
        EXPECT_EQ(settings->read(SettingSource::kProp, kv.key, "def"), kv.value) << kv.key;
        // A prop alone: Android's settings tables never hold it.
        EXPECT_FALSE(settings->supports(SettingSource::kSystem, kv.key)) << kv.key;
        EXPECT_FALSE(settings->supports(SettingSource::kGlobal, kv.key)) << kv.key;
    }
}

// Nano's wizard writes the sticks' cal_axis0, 1, 3 and 4 only; padd reads no other (controls.md 11.8).
TEST_F(XformSettingsTest, OnlyTheSticksAxesAreCalibrated) {
    for (const char* key : {"persist.gammaos.gamepad.cal_axis2", "persist.gammaos.gamepad.cal_axis5"}) {
        EXPECT_FALSE(nanolinux::settings::isPaddSetting(key)) << key;
    }
}

// Watched only: padd reads it, no Settings row writes it.
TEST_F(XformSettingsTest, CalibratingIsWatchedNotASetting) {
    const char* key = "sys.gammaos.gamepad.calibrating";
    EXPECT_FALSE(nanolinux::settings::isPaddSetting(key));
    EXPECT_FALSE(settings->supports(SettingSource::kProp, key));
    EXPECT_FALSE(settings->write(SettingSource::kProp, key, "1"));
    EXPECT_EQ(prop(key), "<unset>");
}

// The wizard saves the right stick under the codes the PadAxes seam names: the keys padd reads.
TEST_F(XformSettingsTest, TheWizardSavesTheRightStickWherePaddReadsIt) {
    ASSERT_TRUE(nanoseam::padaxes::rightStickOnRxRy());
    const std::string prefix = "persist.gammaos.gamepad.cal_axis";
    EXPECT_TRUE(nanolinux::settings::isPaddSetting(prefix + std::to_string(ABS_RX)));
    EXPECT_TRUE(nanolinux::settings::isPaddSetting(prefix + std::to_string(ABS_RY)));
}

}  // namespace
