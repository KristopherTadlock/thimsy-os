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

// SESSION-POWER's settings fragment (settings.d/sounds.inc, CU-SESSION-POWER) on a scratch property
// store and a scratch features folder: Charging Sounds and Screen Lock Sounds are hidden until their
// markers are shipped, and then keep their value where thimsy-session's Sounds module reads it.

#include "Capabilities.h"
#include "Settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <memory>
#include <string>

#include <cutils/properties.h>

#include "compat_test_util.h"

using compat_test::ScratchDir;
using nanoplat::SettingSource;

namespace {

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "<unset>");
    return v;
}

bool touch(const std::string& path) {
    FILE* f = fopen(path.c_str(), "w");
    if (f == nullptr) return false;
    fclose(f);
    return true;
}

class SoundsSettingsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        features = dir / "features";
        ASSERT_EQ(mkdir(features.c_str(), 0700), 0);
        setenv("THIMSY_FEATURES_DIR", features.c_str(), 1);
    }
    void TearDown() override { unsetenv("THIMSY_FEATURES_DIR"); }

    ScratchDir dir;
    std::string features;
};

TEST_F(SoundsSettingsTest, HiddenWithoutTheirMarkers) {
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(settings != nullptr);
    EXPECT_FALSE(settings->supports(SettingSource::kSecure, "charging_sounds_enabled"));
    EXPECT_FALSE(settings->supports(SettingSource::kSystem, "lockscreen_sounds_enabled"));
    EXPECT_FALSE(settings->write(SettingSource::kSecure, "charging_sounds_enabled", "0"));
    EXPECT_EQ(prop("persist.thimsy.sound.charging"), "<unset>");
}

TEST_F(SoundsSettingsTest, ChargingSoundsKeepTheirValueForTheSession) {
    ASSERT_TRUE(touch(features + "/charging-sounds"));
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(settings != nullptr);
    EXPECT_TRUE(settings->supports(SettingSource::kSecure, "charging_sounds_enabled"));
    EXPECT_EQ(settings->read(SettingSource::kSecure, "charging_sounds_enabled", "1"), "1");   // unset: Nano's default
    EXPECT_TRUE(settings->write(SettingSource::kSecure, "charging_sounds_enabled", "0"));
    EXPECT_EQ(prop("persist.thimsy.sound.charging"), "0");   // where the Sounds module reads it
    EXPECT_EQ(settings->read(SettingSource::kSecure, "charging_sounds_enabled", "1"), "0");
    EXPECT_EQ(prop("charging_sounds_enabled"), "<unset>");   // nothing kept under Android's name
    // Only the secure row: the same name elsewhere is not it.
    EXPECT_FALSE(settings->supports(SettingSource::kSystem, "charging_sounds_enabled"));
    // Screen Lock Sounds stays hidden: no lock-sounds marker ships (parity-12).
    EXPECT_FALSE(settings->supports(SettingSource::kSystem, "lockscreen_sounds_enabled"));
}

TEST_F(SoundsSettingsTest, ScreenLockSoundsWithTheirMarker) {
    ASSERT_TRUE(touch(features + "/lock-sounds"));
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(settings != nullptr);
    EXPECT_TRUE(settings->supports(SettingSource::kSystem, "lockscreen_sounds_enabled"));
    EXPECT_TRUE(settings->write(SettingSource::kSystem, "lockscreen_sounds_enabled", "1"));
    EXPECT_EQ(prop("persist.thimsy.sound.lock"), "1");
    EXPECT_FALSE(settings->supports(SettingSource::kSecure, "charging_sounds_enabled"));
}

}  // namespace
