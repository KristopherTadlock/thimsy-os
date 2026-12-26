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

// DISPLAY-2's settings fragment (settings.d/colour.inc) on a scratch property store: the LiveDisplay
// rows (Night Light in Linux's own keys, the calibration, Saturation and Reading Mode under Nano's)
// and DC Dimming Emulation are supported only where the CRTC Nano shows on can hold them: Saturation
// and Reading Mode with a CTM (Cap::DisplayColour, the display's sys.thimsy.display.colour), the others
// also with a gamma table alone (Cap::DisplayGains, sys.thimsy.display.gains), DC Dimming Emulation only on
// the built-in panel (Cap::DcDimming, sys.thimsy.display.dcdimming); Refresh Rate Lock and Refresh Rate
// only where the image ships the lock (Cap::RefreshLock, the marker refresh-lock).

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

const std::vector<std::string> kColourProps = {
    "persist.gammaos.dcdimmingemulation",     "persist.gammaos.nano.display.cal_b",
    "persist.gammaos.nano.display.cal_g",     "persist.gammaos.nano.display.cal_r",
    "persist.gammaos.nano.display.reading",   "persist.gammaos.nano.display.saturation",
};
// Those that mix the channels: a gamma table cannot hold them.
const std::vector<std::string> kMatrixProps = {
    "persist.gammaos.nano.display.reading",
    "persist.gammaos.nano.display.saturation",
};
const std::vector<std::string> kRefreshProps = {
    "persist.gammaos.refresh.lock",
    "persist.gammaos.refresh.rate",
};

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

class ColourSettingsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        features = dir / "features";
        ASSERT_EQ(mkdir(features.c_str(), 0700), 0);
        setenv("THIMSY_FEATURES_DIR", features.c_str(), 1);
    }
    void TearDown() override { unsetenv("THIMSY_FEATURES_DIR"); }

    // The display's key is written before the settings exist, as at boot (startScanout publishes it
    // before the menus are built); `colour` nullptr leaves both unset, `gains` nullptr gives both the
    // same, as on a CRTC with a CTM or with neither.
    std::unique_ptr<nanoplat::Settings> start(const char* colour, const char* gains = nullptr) {
        if (colour != nullptr) {
            property_set("sys.thimsy.display.colour", colour);
            property_set("sys.thimsy.display.gains", gains != nullptr ? gains : colour);
            property_set("sys.thimsy.display.dcdimming", gains != nullptr ? gains : colour);
        }
        return nanolinux::settings::create(nullptr);
    }

    ScratchDir dir;
    std::string features;
};

}  // namespace

TEST(ColourSettingsRows, TheRowsKeepTheRules) {
    for (const std::string& p : nanolinux::settings::fragmentProblems()) ADD_FAILURE() << p;
    std::vector<std::string> rows;
    for (const std::string& r : nanolinux::settings::fragmentSettings()) rows.push_back(r);
    auto has = [&](const std::string& row) {
        for (const std::string& r : rows)
            if (r == row) return true;
        return false;
    };
    for (const std::string& k : kColourProps) EXPECT_TRUE(has("prop " + k)) << k;
    for (const std::string& k : kRefreshProps) EXPECT_TRUE(has("prop " + k)) << k;
    EXPECT_TRUE(has("secure night_display_activated"));
    EXPECT_TRUE(has("secure night_display_color_temperature"));
    // Not Nano's own preferences: gated rows of the fragment.
    for (const std::string& k : kColourProps) EXPECT_FALSE(nanolinux::settings::isNanoPreference(k)) << k;
    EXPECT_EQ(nanolinux::settings::nativeStoreKey(SettingSource::kSecure, "night_display_activated"),
              "persist.thimsy.night_display.activated");
    EXPECT_EQ(nanolinux::settings::nativeStoreKey(SettingSource::kSecure, "night_display_color_temperature"),
              "persist.thimsy.night_display.temperature");
}

TEST_F(ColourSettingsTest, HiddenWithoutACtm) {
    for (const char* colour : {static_cast<const char*>(nullptr), "0"}) {
        std::unique_ptr<nanoplat::Settings> settings = start(colour);
        ASSERT_TRUE(settings != nullptr);
        for (const std::string& k : kColourProps) EXPECT_FALSE(settings->supports(SettingSource::kProp, k)) << k;
        EXPECT_FALSE(settings->supports(SettingSource::kSecure, "night_display_activated"));
        EXPECT_FALSE(settings->write(SettingSource::kSecure, "night_display_activated", "1"));
        EXPECT_EQ(prop("persist.thimsy.night_display.activated"), "<unset>");
        EXPECT_FALSE(settings->write(SettingSource::kProp, "persist.gammaos.nano.display.saturation", "40"));
        EXPECT_EQ(prop("persist.gammaos.nano.display.saturation"), "<unset>");
    }
}

TEST_F(ColourSettingsTest, KeptWhereTheCrtcHasACtm) {
    std::unique_ptr<nanoplat::Settings> settings = start("1");
    ASSERT_TRUE(settings != nullptr);
    for (const std::string& k : kColourProps) EXPECT_TRUE(settings->supports(SettingSource::kProp, k)) << k;
    // Night Light: Android's secure keys, kept in Linux's own.
    EXPECT_TRUE(settings->supports(SettingSource::kSecure, "night_display_activated"));
    EXPECT_EQ(settings->read(SettingSource::kSecure, "night_display_activated", "0"), "0");  // unset: the default
    EXPECT_TRUE(settings->write(SettingSource::kSecure, "night_display_activated", "1"));
    EXPECT_EQ(prop("persist.thimsy.night_display.activated"), "1");
    EXPECT_EQ(prop("night_display_activated"), "<unset>");
    EXPECT_TRUE(settings->write(SettingSource::kSecure, "night_display_color_temperature", "3200"));
    EXPECT_EQ(prop("persist.thimsy.night_display.temperature"), "3200");
    EXPECT_EQ(settings->read(SettingSource::kSecure, "night_display_color_temperature", "2850"), "3200");
    // Nano's keys under their own names, where the display reads them.
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.nano.display.cal_b", "80"));
    EXPECT_EQ(prop("persist.gammaos.nano.display.cal_b"), "80");
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.dcdimmingemulation", "1"));
    EXPECT_EQ(prop("persist.gammaos.dcdimmingemulation"), "1");
    // Not the global or system tables.
    EXPECT_FALSE(settings->supports(SettingSource::kGlobal, "night_display_activated"));
    // The refresh rows are the lock's, not the colour's.
    for (const std::string& k : kRefreshProps) EXPECT_FALSE(settings->supports(SettingSource::kProp, k)) << k;
}

// The RG ARCs: a gamma table and no CTM.
TEST_F(ColourSettingsTest, AGammaTableAloneKeepsTheGains) {
    std::unique_ptr<nanoplat::Settings> settings = start("0", "1");
    ASSERT_TRUE(settings != nullptr);
    for (const std::string& k : kColourProps) {
        const bool mixes = k == kMatrixProps[0] || k == kMatrixProps[1];
        EXPECT_EQ(settings->supports(SettingSource::kProp, k), !mixes) << k;
    }
    EXPECT_TRUE(settings->supports(SettingSource::kSecure, "night_display_activated"));
    EXPECT_TRUE(settings->supports(SettingSource::kSecure, "night_display_color_temperature"));
    EXPECT_FALSE(settings->write(SettingSource::kProp, "persist.gammaos.nano.display.saturation", "40"));
    // The kernel refused the table: the rows go while the menu is open.
    property_set("sys.thimsy.display.gains", "0");
    property_set("sys.thimsy.display.dcdimming", "0");
    for (const std::string& k : kColourProps) EXPECT_FALSE(settings->supports(SettingSource::kProp, k)) << k;
    EXPECT_FALSE(settings->supports(SettingSource::kSecure, "night_display_activated"));
}

// On a monitor DC Dimming Emulation has no backlight to hold; the other rows stay.
TEST_F(ColourSettingsTest, NoDcDimmingRowOnAMonitor) {
    std::unique_ptr<nanoplat::Settings> settings = start("1");
    ASSERT_TRUE(settings != nullptr);
    property_set("sys.thimsy.display.dcdimming", "0");
    for (const std::string& k : kColourProps)
        EXPECT_EQ(settings->supports(SettingSource::kProp, k), k != "persist.gammaos.dcdimmingemulation") << k;
    EXPECT_TRUE(settings->supports(SettingSource::kSecure, "night_display_activated"));
    property_set("sys.thimsy.display.dcdimming", "1");
    EXPECT_TRUE(settings->supports(SettingSource::kProp, "persist.gammaos.dcdimmingemulation"));
}

// The runtime key follows the CRTC: a later splash on a CRTC without a CTM hides the rows again.
TEST_F(ColourSettingsTest, FollowsTheDisplaysKey) {
    std::unique_ptr<nanoplat::Settings> settings = start("1");
    ASSERT_TRUE(settings != nullptr);
    EXPECT_TRUE(settings->supports(SettingSource::kProp, "persist.gammaos.nano.display.reading"));
    property_set("sys.thimsy.display.colour", "0");
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "persist.gammaos.nano.display.reading"));
}

TEST_F(ColourSettingsTest, RefreshLockWithItsMarker) {
    {
        std::unique_ptr<nanoplat::Settings> settings = start("1");
        for (const std::string& k : kRefreshProps) EXPECT_FALSE(settings->supports(SettingSource::kProp, k)) << k;
        EXPECT_FALSE(settings->write(SettingSource::kProp, "persist.gammaos.refresh.lock", "1"));
        EXPECT_EQ(prop("persist.gammaos.refresh.lock"), "<unset>");
    }
    ASSERT_TRUE(touch(features + "/refresh-lock"));  // as PLANE-DISPLAY's hook package installs it
    std::unique_ptr<nanoplat::Settings> settings = start(nullptr);
    for (const std::string& k : kRefreshProps) EXPECT_TRUE(settings->supports(SettingSource::kProp, k)) << k;
    // 0/1 as Android's SurfaceFlinger reads it (GetIntProperty), the rate in Hz (0 Automatic).
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.refresh.lock", "1"));
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.refresh.rate", "60"));
    EXPECT_EQ(prop("persist.gammaos.refresh.lock"), "1");
    EXPECT_EQ(prop("persist.gammaos.refresh.rate"), "60");
}
