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

// The settings fragments (Settings.cpp's fragment table, settings.d/; CU-REG-NANO) on a scratch
// property store: every row keeps the rules, the lookups do not depend on the rows' order, and
// REG-NANO's own rows (settings.d/reg-nano.inc) behave as the Settings tree's rows need: Neo Geo
// Layout and the QS Blacklist keys round-trip, Use 24-Hour Format is clock12 read as "12"/"24",
// About Device's Build Number and Kernel Version read Linux's own and refuse a write, and BP Grace
// Frames stays unsupported.

#include "Capabilities.h"
#include "Settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

class FragmentSettingsTest : public ::testing::Test {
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

TEST(SettingsFragments, EveryRowKeepsTheRules) {
    const std::vector<std::string> problems = nanolinux::settings::fragmentProblems();
    for (const std::string& p : problems) ADD_FAILURE() << p;
    EXPECT_TRUE(problems.empty());
}

TEST(SettingsFragments, OneRowPerSettingAndNoneInTheBaseTables) {
    const std::vector<std::string> rows = nanolinux::settings::fragmentSettings();
    ASSERT_FALSE(rows.empty());   // reg-nano.inc's at least
    for (size_t i = 1; i < rows.size(); ++i) EXPECT_NE(rows[i - 1], rows[i]) << rows[i];
    for (const std::string& r : rows) {
        if (r.rfind("prop ", 0) != 0 || r.back() == '*') continue;
        const std::string key = r.substr(5);
        EXPECT_FALSE(nanolinux::settings::isNanoPreference(key)) << key;
        EXPECT_FALSE(nanolinux::settings::isPaddSetting(key)) << key;
        EXPECT_FALSE(nanolinux::settings::isSessionSetting(key)) << key;
    }
    // The order the lookups use: by store, then by key (strcmp), whatever the files' order.
    std::vector<std::string> props;
    for (const std::string& r : rows) {
        if (r.rfind("prop ", 0) == 0 && r.back() != '*') props.push_back(r);
    }
    for (size_t i = 1; i < props.size(); ++i) EXPECT_LT(strcmp(props[i - 1].c_str(), props[i].c_str()), 0);
}

// S-1/neogeo (W37-arcade-5): Gamepad Settings > Buttons > Neo Geo Layout shows and keeps its value.
TEST_F(FragmentSettingsTest, NeoGeoLayoutRoundTrips) {
    const std::string key = "persist.gammaos.nano.neogeo_layout";
    EXPECT_TRUE(settings->supports(SettingSource::kProp, key));
    EXPECT_EQ(settings->read(SettingSource::kProp, key, "mini"), "mini");
    EXPECT_TRUE(settings->write(SettingSource::kProp, key, "classic"));
    EXPECT_EQ(prop("persist.gammaos.nano.neogeo_layout"), "classic");   // where NanoArcadeRemap.h reads it
    EXPECT_EQ(settings->read(SettingSource::kProp, key, "mini"), "classic");
    EXPECT_FALSE(settings->supports(SettingSource::kSystem, key));
}

// S-16/qsblacklist: the QS Blacklist row and the chunks the Quick Menu reads with it.
TEST_F(FragmentSettingsTest, QsBlacklistKeysRoundTrip) {
    for (const char* key : {"persist.gammaos.qs.blacklist", "persist.gammaos.qs.blacklist_0",
                            "persist.gammaos.qs.blacklist_4"}) {
        EXPECT_TRUE(settings->supports(SettingSource::kProp, key)) << key;
        EXPECT_TRUE(settings->write(SettingSource::kProp, key, "kiosk,fan")) << key;
        EXPECT_EQ(prop(key), "kiosk,fan") << key;
    }
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "persist.gammaos.qs.blacklist_5"));
    // QS Override Default Tiles is Android's SystemUI's alone (S-16/androidonly).
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "persist.gammaos.qs.override_default_tiles"));
}

// S-2/datetime: system time_12_24 over persist.gammaos.nano.clock12, which Nano's clocks read.
TEST_F(FragmentSettingsTest, TimeFormatIsClock12) {
    EXPECT_TRUE(settings->supports(SettingSource::kSystem, "time_12_24"));
    EXPECT_EQ(nanolinux::settings::nativeStoreKey(SettingSource::kSystem, "time_12_24"),
              "persist.gammaos.nano.clock12");
    // Unset reads 24-hour whatever the caller's default, as Nano's clocks treat an unset clock12.
    EXPECT_EQ(settings->read(SettingSource::kSystem, "time_12_24", "12"), "24");
    EXPECT_TRUE(settings->write(SettingSource::kSystem, "time_12_24", "24"));
    EXPECT_EQ(prop("persist.gammaos.nano.clock12"), "0");
    EXPECT_EQ(settings->read(SettingSource::kSystem, "time_12_24", "12"), "24");
    EXPECT_TRUE(settings->write(SettingSource::kSystem, "time_12_24", "12"));
    EXPECT_EQ(prop("persist.gammaos.nano.clock12"), "1");
    EXPECT_EQ(settings->read(SettingSource::kSystem, "time_12_24", "24"), "12");
    // The row is a toggle (Use 24-Hour Format): "1" is on, 24-hour; "0" off, 12-hour.
    EXPECT_TRUE(settings->write(SettingSource::kSystem, "time_12_24", "1"));
    EXPECT_EQ(prop("persist.gammaos.nano.clock12"), "0");
    EXPECT_TRUE(settings->write(SettingSource::kSystem, "time_12_24", "0"));
    EXPECT_EQ(prop("persist.gammaos.nano.clock12"), "1");
    // Anything else is refused and changes nothing.
    EXPECT_FALSE(settings->write(SettingSource::kSystem, "time_12_24", "13"));
    EXPECT_EQ(prop("persist.gammaos.nano.clock12"), "1");
    EXPECT_EQ(prop("time_12_24"), "<unset>");   // nothing kept under Android's name
    EXPECT_FALSE(settings->supports(SettingSource::kGlobal, "time_12_24"));
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "time_12_24"));
}

// S-16/about: Build Number and Kernel Version read the image's own, read-only.
TEST_F(FragmentSettingsTest, AboutRowsReadLinuxsOwn) {
    EXPECT_TRUE(nanolinux::settings::isReadOnlySetting(SettingSource::kProp, "ro.build.display.id"));
    EXPECT_TRUE(nanolinux::settings::isReadOnlySetting(SettingSource::kProp, "ro.gammaos.kernel.version"));
    EXPECT_TRUE(settings->supports(SettingSource::kProp, "ro.build.display.id"));
    EXPECT_EQ(settings->read(SettingSource::kProp, "ro.build.display.id", ""), "");   // nothing yet
    ASSERT_EQ(property_set("ro.thimsy.build.version", "0.1.0-alpha1"), 0);   // as 20-build-props.sh
    EXPECT_EQ(settings->read(SettingSource::kProp, "ro.build.display.id", ""), "0.1.0-alpha1");
    ASSERT_EQ(property_set("ro.thimsy.build.commit", "1a2b3c4d5e6f"), 0);
    EXPECT_EQ(settings->read(SettingSource::kProp, "ro.build.display.id", ""), "0.1.0-alpha1 (1a2b3c4d5e6f)");
    EXPECT_FALSE(settings->write(SettingSource::kProp, "ro.build.display.id", "x"));
    EXPECT_EQ(prop("ro.build.display.id"), "<unset>");
    EXPECT_EQ(prop("ro.thimsy.build.version"), "0.1.0-alpha1");

    ASSERT_EQ(property_set("ro.thimsy.kernel", "6.12.8"), 0);   // as thimsy-prop boot (REG-BUILD)
    EXPECT_EQ(settings->read(SettingSource::kProp, "ro.gammaos.kernel.version", ""), "6.12.8");
    EXPECT_FALSE(settings->write(SettingSource::kProp, "ro.gammaos.kernel.version", "x"));
    EXPECT_EQ(prop("ro.thimsy.kernel"), "6.12.8");
    // The rows naming Android's and the modem's versions stay hidden.
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "ro.build.version.release"));
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "gsm.version.baseband"));
}

// Q-15-testoverlay: BP Grace Frames is SurfaceFlinger's back-pressure window; even with the global
// shaders shipped its row stays hidden.
TEST_F(FragmentSettingsTest, BpGraceFramesStaysUnsupported) {
    const std::string lib = dir / "libthimsy-plane.so";
    const std::string builtin = dir / "builtin";
    FILE* f = fopen(lib.c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    ASSERT_EQ(mkdir(builtin.c_str(), 0700), 0);
    ASSERT_EQ(mkdir((builtin + "/crt-simple").c_str(), 0700), 0);
    f = fopen((builtin + "/crt-simple/manifest").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    setenv("THIMSY_PLANE_LIB", lib.c_str(), 1);
    setenv("THIMSY_SHADERS_DIR", builtin.c_str(), 1);
    std::unique_ptr<nanoplat::Settings> shipped = nanolinux::settings::create(nullptr);
    unsetenv("THIMSY_PLANE_LIB");
    unsetenv("THIMSY_SHADERS_DIR");
    ASSERT_TRUE(shipped != nullptr);
    EXPECT_TRUE(shipped->supports(SettingSource::kProp, "persist.gammaos.shader.enable"));
    EXPECT_FALSE(shipped->supports(SettingSource::kProp, "persist.gammaos.shader.bp_grace_frames"));
    EXPECT_FALSE(shipped->write(SettingSource::kProp, "persist.gammaos.shader.bp_grace_frames", "6"));
    EXPECT_EQ(prop("persist.gammaos.shader.bp_grace_frames"), "<unset>");
    // test_overlay is ported (SHADE-CHAIN), so it is not left out with it.
    EXPECT_TRUE(shipped->supports(SettingSource::kProp, "persist.gammaos.shader.test_overlay"));
}

}  // namespace
