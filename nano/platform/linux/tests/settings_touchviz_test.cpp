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

// Show Touches / Pointer Location's settings fragment (settings.d/touchviz.inc) (parity-13) on a scratch property store and a scratch features folder.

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

class TouchVizSettingsTest : public ::testing::Test {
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

TEST_F(TouchVizSettingsTest, HiddenWithoutTheMarkerOrTheTouchFlag) {
    {
        std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
        EXPECT_FALSE(s->supports(SettingSource::kSystem, "show_touches"));
        EXPECT_FALSE(s->supports(SettingSource::kSystem, "pointer_location"));
    }
    ASSERT_TRUE(touch(features + "/touch-viz"));
    {
        // The marker alone is not enough: no touchscreen (the ARC-S), no rows.
        std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
        EXPECT_FALSE(s->supports(SettingSource::kSystem, "show_touches"));
        EXPECT_FALSE(s->supports(SettingSource::kSystem, "pointer_location"));
    }
}

TEST_F(TouchVizSettingsTest, TouchRowsKeepTheirValuesWhereNanoReadsThem) {
    ASSERT_TRUE(touch(features + "/touch-viz"));
    ASSERT_EQ(property_set("ro.thimsy.device.touch", "true"), 0);
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->supports(SettingSource::kSystem, "show_touches"));
    EXPECT_TRUE(s->supports(SettingSource::kSystem, "pointer_location"));
    EXPECT_TRUE(s->write(SettingSource::kSystem, "show_touches", "1"));
    EXPECT_TRUE(s->write(SettingSource::kSystem, "pointer_location", "1"));
    EXPECT_EQ(prop("persist.thimsy.touch.show"), "1");
    EXPECT_EQ(prop("persist.thimsy.touch.pointer"), "1");
    EXPECT_EQ(s->read(SettingSource::kSystem, "show_touches", "0"), "1");
    EXPECT_EQ(prop("show_touches"), "<unset>");   // nothing under Android's name
}

}  // namespace
