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

// AUDIO-BT's settings fragment (settings.d/multivolume.inc, CU-AUDIO-BT) on a scratch property store
// and a scratch features folder: Multi-Volume is hidden until its marker is shipped, and then keeps
// its value under Android's name, where thimsy-session reads it.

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

constexpr const char* kKey = "persist.gammaos.audio.multivolume";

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

class MultiVolumeSettingsTest : public ::testing::Test {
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

TEST_F(MultiVolumeSettingsTest, HiddenWithoutItsMarker) {
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(settings != nullptr);
    EXPECT_FALSE(settings->supports(SettingSource::kProp, kKey));
    EXPECT_FALSE(settings->write(SettingSource::kProp, kKey, "true"));
    EXPECT_EQ(prop(kKey), "<unset>");
}

TEST_F(MultiVolumeSettingsTest, KeptUnderAndroidsNameForTheSession) {
    ASSERT_TRUE(touch(features + "/multi-volume"));
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(settings != nullptr);
    EXPECT_TRUE(settings->supports(SettingSource::kProp, kKey));
    EXPECT_EQ(settings->read(SettingSource::kProp, kKey, "false"), "false");   // unset: off, as the row shows
    EXPECT_TRUE(settings->write(SettingSource::kProp, kKey, "true"));
    EXPECT_EQ(prop(kKey), "true");   // where thimsy-session reads it
    EXPECT_EQ(settings->read(SettingSource::kProp, kKey, "false"), "true");
    // Only the property row: a settings-provider row of the same name is not it.
    EXPECT_FALSE(settings->supports(SettingSource::kGlobal, kKey));
}

}  // namespace
