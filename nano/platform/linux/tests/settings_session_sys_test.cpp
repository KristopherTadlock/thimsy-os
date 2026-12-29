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

// SESSION-SYS's settings rows (settings.d/session-sys.inc; CU-SESSION-SYS) on a scratch property
// store and a scratch features folder: Fan Speed, Virtual Memory and the safe-mode key stay hidden
// until their capabilities are there (the device's fan block, the swap and safe-mode markers), then
// keep their values under Android's names, where the session's modules read them; the safe-mode key
// is read-only.

#include "Capabilities.h"
#include "Settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <memory>
#include <string>
#include <vector>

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

class SessionSysSettingsTest : public ::testing::Test {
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

}  // namespace

TEST(SessionSysFragment, RowsKeepTheRules) {
    const std::vector<std::string> problems = nanolinux::settings::fragmentProblems();
    for (const std::string& p : problems) ADD_FAILURE() << p;
    const std::vector<std::string> rows = nanolinux::settings::fragmentSettings();
    bool fan = false, swap = false, safe = false;
    for (const std::string& r : rows) {
        fan = fan || r == "prop persist.gammaos.fan_mode";
        swap = swap || r == "prop persist.gammaos.swap.size_mb";
        safe = safe || r == "prop sys.thimsy.safe_mode";
    }
    EXPECT_TRUE(fan);
    EXPECT_TRUE(swap);
    EXPECT_TRUE(safe);
}

TEST_F(SessionSysSettingsTest, HiddenWithoutTheirCapabilities) {
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_FALSE(s->supports(SettingSource::kProp, "persist.gammaos.fan_mode"));
    EXPECT_FALSE(s->supports(SettingSource::kProp, "persist.gammaos.swap.size_mb"));
    EXPECT_FALSE(s->supports(SettingSource::kProp, "sys.thimsy.safe_mode"));
    EXPECT_FALSE(s->write(SettingSource::kProp, "persist.gammaos.fan_mode", "max"));
    EXPECT_EQ(prop("persist.gammaos.fan_mode"), "<unset>");
}

TEST_F(SessionSysSettingsTest, FanSpeedOnADeviceWithAFan) {
    ASSERT_EQ(property_set("ro.thimsy.device.fan", "1"), 0);   // thimsy-prop boot, from the fan block
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->supports(SettingSource::kProp, "persist.gammaos.fan_mode"));
    EXPECT_EQ(s->read(SettingSource::kProp, "persist.gammaos.fan_mode", "auto"), "auto");
    EXPECT_TRUE(s->write(SettingSource::kProp, "persist.gammaos.fan_mode", "cool"));
    EXPECT_EQ(prop("persist.gammaos.fan_mode"), "cool");   // where the session's Fan module reads it
    EXPECT_EQ(s->read(SettingSource::kProp, "persist.gammaos.fan_mode", "auto"), "cool");
    EXPECT_FALSE(s->supports(SettingSource::kProp, "persist.gammaos.swap.size_mb"));   // its own marker
}

TEST_F(SessionSysSettingsTest, VirtualMemoryWithTheSwapMarker) {
    ASSERT_TRUE(touch(features + "/swap"));
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->supports(SettingSource::kProp, "persist.gammaos.swap.size_mb"));
    EXPECT_EQ(s->read(SettingSource::kProp, "persist.gammaos.swap.size_mb", "auto"), "auto");
    EXPECT_TRUE(s->write(SettingSource::kProp, "persist.gammaos.swap.size_mb", "0"));
    EXPECT_EQ(prop("persist.gammaos.swap.size_mb"), "0");   // the session's Swap module reads it
    EXPECT_TRUE(s->write(SettingSource::kProp, "persist.gammaos.swap.size_mb", "auto"));
    EXPECT_EQ(prop("persist.gammaos.swap.size_mb"), "auto");
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    EXPECT_TRUE(caps->has(nanoplat::Cap::Swap));
    EXPECT_TRUE(caps->has(nanoplat::Cap::SwapAutomatic));   // so the row offers these two
    EXPECT_FALSE(s->supports(SettingSource::kProp, "persist.gammaos.fan_mode"));
}

TEST_F(SessionSysSettingsTest, SafeModeKeyIsReadOnly) {
    ASSERT_TRUE(touch(features + "/safe-mode"));
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->supports(SettingSource::kProp, "sys.thimsy.safe_mode"));
    EXPECT_TRUE(nanolinux::settings::isReadOnlySetting(SettingSource::kProp, "sys.thimsy.safe_mode"));
    EXPECT_EQ(s->read(SettingSource::kProp, "sys.thimsy.safe_mode", "0"), "0");
    ASSERT_EQ(property_set("sys.thimsy.safe_mode", "1"), 0);   // as the session's SafeMode module
    EXPECT_EQ(s->read(SettingSource::kProp, "sys.thimsy.safe_mode", "0"), "1");
    EXPECT_FALSE(s->write(SettingSource::kProp, "sys.thimsy.safe_mode", "0"));
    EXPECT_EQ(prop("sys.thimsy.safe_mode"), "1");
}
