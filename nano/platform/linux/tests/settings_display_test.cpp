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

// DISP-OUT's settings fragment (settings.d/display.inc) on a scratch property store: External
// Display's mode key is supported only where Nano can show on a monitor (Cap::ExternalDisplay, the
// session's sys.thimsy.display.external), kept under its own name, where thimsy-session's
// DisplayRoute module reads it.

#include "Capabilities.h"
#include "Settings.h"

#include <memory>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"

using compat_test::ScratchDir;
using nanoplat::SettingSource;

namespace {

constexpr const char kMode[] = "persist.gammaos.display.mode";

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "<unset>");
    return v;
}

class DisplaySettingsTest : public ::testing::Test {
 protected:
    // The session's key is written before the settings exist, as at boot (the session publishes it
    // when it starts, before it starts Nano).
    void start(const char* external) {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        if (external != nullptr) property_set("sys.thimsy.display.external", external);
        settings = nanolinux::settings::create(nullptr);
        ASSERT_TRUE(settings != nullptr);
    }

    ScratchDir dir;
    std::unique_ptr<nanoplat::Settings> settings;
};

TEST(DisplaySettingsRows, TheModeRowIsAFragmentRow) {
    const std::vector<std::string> rows = nanolinux::settings::fragmentSettings();
    bool found = false;
    for (const std::string& r : rows) found = found || r == std::string("prop ") + kMode;
    EXPECT_TRUE(found);
    EXPECT_FALSE(nanolinux::settings::isSessionSetting(kMode));   // in the fragment, not the base table
    EXPECT_TRUE(nanolinux::settings::fragmentProblems().empty());
}

TEST_F(DisplaySettingsTest, ModeKeptWhereAMonitorCanShowNano) {
    start("1");
    EXPECT_TRUE(settings->supports(SettingSource::kProp, kMode));
    // Unset reads as the caller's default (the menus' "docked").
    EXPECT_EQ(settings->read(SettingSource::kProp, kMode, "docked"), "docked");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kMode, "dual"));
    EXPECT_EQ(prop(kMode), "dual");   // under its own name, where the session reads it
    EXPECT_TRUE(settings->write(SettingSource::kProp, kMode, "docked"));
    EXPECT_EQ(settings->read(SettingSource::kProp, kMode, "mirror"), "docked");
    EXPECT_FALSE(settings->supports(SettingSource::kSystem, kMode));
}

TEST_F(DisplaySettingsTest, NoOutputNoMode) {
    start(nullptr);   // device.json lists no output: the session leaves the key unset
    EXPECT_FALSE(settings->supports(SettingSource::kProp, kMode));
    EXPECT_FALSE(settings->write(SettingSource::kProp, kMode, "docked"));
    EXPECT_EQ(prop(kMode), "<unset>");
}

TEST_F(DisplaySettingsTest, ZeroIsNoOutput) {
    start("0");
    EXPECT_FALSE(settings->supports(SettingSource::kProp, kMode));
}

}  // namespace
