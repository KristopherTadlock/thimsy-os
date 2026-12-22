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

// Stay Awake While Charging's settings fragment (settings.d/idle.inc) (parity-13) on a scratch property store and a scratch features folder.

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

class IdleSettingsTest : public ::testing::Test {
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

TEST_F(IdleSettingsTest, HiddenWithoutTheMarker) {
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_FALSE(s->supports(SettingSource::kGlobal, "stay_on_while_plugged_in"));
    EXPECT_FALSE(s->write(SettingSource::kGlobal, "stay_on_while_plugged_in", "7"));
    EXPECT_EQ(prop("persist.thimsy.power.stay_awake"), "<unset>");
}

TEST_F(IdleSettingsTest, StayAwakeKeepsItsValueWhereNanoReadsIt) {
    ASSERT_TRUE(touch(features + "/stay-awake"));
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->supports(SettingSource::kGlobal, "stay_on_while_plugged_in"));
    EXPECT_EQ(s->read(SettingSource::kGlobal, "stay_on_while_plugged_in", "0"), "0");
    EXPECT_TRUE(s->write(SettingSource::kGlobal, "stay_on_while_plugged_in", "7"));
    EXPECT_EQ(prop("persist.thimsy.power.stay_awake"), "7");
    EXPECT_EQ(s->read(SettingSource::kGlobal, "stay_on_while_plugged_in", "0"), "7");
    EXPECT_EQ(prop("stay_on_while_plugged_in"), "<unset>");   // nothing under Android's name
    EXPECT_FALSE(s->supports(SettingSource::kSystem, "stay_on_while_plugged_in"));
}

}  // namespace
