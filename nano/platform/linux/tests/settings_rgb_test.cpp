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

// RGB-LED's settings (settings.d/rgb.inc; docs/linux/DECISIONS.md CU-RGB-LED) on a scratch property
// store: on a device with an RGB leds block (ro.thimsy.device.leds, which thimsy-prop boot writes for
// it) the RGB rows keep their values where thimsy-session's Leds module reads them; elsewhere they are
// hidden and a write stores nothing. The effects' supported flags are the session's, read-only here.
// Follow Screen's sampler rows need RGB-FOLLOW's led-follow marker as well; its tuning keys have no row.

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

// The rows Settings > RGB, Quick Menu > Device > RGB and the Toolbox's RGB LED and Start+Select LED
// write.
const char* const kRows[] = {
    "persist.gammaos.rgb.enable",
    "persist.gammargb.control",
    "persist.gammaos.rgb.effect",
    "persist.gammaos.rgb.effect_speed",
    "persist.gammaos.rgb.led_brightness",
    "persist.gammaos.rgb.min_led_brightness",
    "persist.gammaos.rgb.scale_with_brightness",
    "persist.gammaos.rgb.split",
    "persist.gammaos.rgb.color_split",
    "persist.gammaos.rgb.left_hex_custom",
    "persist.gammaos.rgb.right_hex_custom",
    "persist.gammaos.rgb.fade.enable",
    "persist.gammaos.rgb.fade.fps",
    "persist.gammaos.primary.rgb_hex",
    "persist.gammaos.primary.rgb_hex_custom",
    "persist.gammaos.startselectled",
};

// Settings > RGB's Follow Screen rows: Cap::LedFollow, an RGB block and RGB-FOLLOW's marker.
const char* const kSamplerRows[] = {
    "persist.gammaos.rgb.fps",
    "persist.gammaos.rgb.sample.pre_fx",
    "persist.gammaos.rgb.saturation_boost",
};

// The sampler's tuning keys: no row on Android either, never supported.
const char* const kNoRow[] = {
    "persist.gammaos.rgb.gray_tolerance",
    "persist.gammaos.rgb.brightness_curve_exp",
};

class RgbSettingsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        // A scratch features folder: no marker unless a test installs one.
        features = dir / "features";
        ASSERT_EQ(mkdir(features.c_str(), 0700), 0);
        setenv("THIMSY_FEATURES_DIR", features.c_str(), 1);
    }
    void TearDown() override { unsetenv("THIMSY_FEATURES_DIR"); }
    // The settings as Nano makes them, on a device with or without an RGB block.
    std::unique_ptr<nanoplat::Settings> make(bool leds) {
        if (leds) {
            EXPECT_EQ(property_set("ro.thimsy.device.leds", "1"), 0);   // as thimsy-prop boot
        }
        return nanolinux::settings::create(nullptr);
    }
    // RGB-FOLLOW's marker, as its image installs it.
    bool installFollowMarker() {
        FILE* f = fopen((features + "/led-follow").c_str(), "w");
        if (f == nullptr) return false;
        fclose(f);
        return true;
    }

    ScratchDir dir;
    std::string features;
};

TEST_F(RgbSettingsTest, HiddenWithoutAnRgbBlock) {
    std::unique_ptr<nanoplat::Settings> settings = make(false);
    ASSERT_TRUE(settings != nullptr);
    for (const char* key : kRows) {
        EXPECT_FALSE(settings->supports(SettingSource::kProp, key)) << key;
        EXPECT_FALSE(settings->write(SettingSource::kProp, key, "1")) << key;
        EXPECT_EQ(prop(key), "<unset>") << key;   // never stored as if it had worked
    }
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "persist.gammaos.rgb.effect1.supported"));
}

TEST_F(RgbSettingsTest, RowsKeepTheirValuesForTheLedsModule) {
    std::unique_ptr<nanoplat::Settings> settings = make(true);
    ASSERT_TRUE(settings != nullptr);
    for (const char* key : kRows) {
        EXPECT_TRUE(settings->supports(SettingSource::kProp, key)) << key;
        EXPECT_FALSE(nanolinux::settings::isReadOnlySetting(SettingSource::kProp, key)) << key;
    }
    // Effect > Rainbow (Effect 2), as closePs3Dialog writes it.
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.rgb.enable", "1"));
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammargb.control", "on"));
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.rgb.effect", "2"));
    EXPECT_EQ(prop("persist.gammaos.rgb.effect"), "2");   // the key the Leds module watches
    EXPECT_EQ(settings->read(SettingSource::kProp, "persist.gammaos.rgb.effect", "follow"), "2");
    // An unset row reads the row's default.
    EXPECT_EQ(settings->read(SettingSource::kProp, "persist.gammaos.rgb.led_brightness", "255"), "255");
    // LED Colour (applyRgbSolidColor writes the custom key and its mirror).
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.primary.rgb_hex_custom", "#3AA0FF"));
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.primary.rgb_hex", "#3AA0FF"));
    EXPECT_EQ(prop("persist.gammaos.primary.rgb_hex_custom"), "#3AA0FF");
    // Only the prop source: no Android settings table holds them.
    EXPECT_FALSE(settings->supports(SettingSource::kSystem, "persist.gammaos.rgb.effect"));
}

TEST_F(RgbSettingsTest, EffectFlagsAreTheSessionsAndTheSamplerWaits) {
    std::unique_ptr<nanoplat::Settings> settings = make(true);
    ASSERT_TRUE(settings != nullptr);
    for (int n = 1; n <= 5; ++n) {
        const std::string key = "persist.gammaos.rgb.effect" + std::to_string(n) + ".supported";
        EXPECT_TRUE(settings->supports(SettingSource::kProp, key)) << key;
        EXPECT_TRUE(nanolinux::settings::isReadOnlySetting(SettingSource::kProp, key)) << key;
        EXPECT_FALSE(settings->write(SettingSource::kProp, key, "1")) << key;
    }
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "persist.gammaos.rgb.effect6.supported"));
    ASSERT_EQ(property_set("persist.gammaos.rgb.effect3.supported", "1"), 0);   // as the Leds module
    EXPECT_EQ(settings->read(SettingSource::kProp, "persist.gammaos.rgb.effect3.supported", "0"), "1");
    // No led-follow marker: the sampler rows stay hidden; the tuning keys have no row at all.
    for (const char* key : kSamplerRows) {
        EXPECT_FALSE(settings->supports(SettingSource::kProp, key)) << key;
        EXPECT_FALSE(settings->write(SettingSource::kProp, key, "1")) << key;
    }
    for (const char* key : kNoRow) {
        EXPECT_FALSE(settings->supports(SettingSource::kProp, key)) << key;
    }
}

TEST_F(RgbSettingsTest, SamplerRowsWithRgbFollowsMarker) {
    ASSERT_TRUE(installFollowMarker());
    // The marker alone is not enough: Cap::LedFollow needs the RGB block too.
    std::unique_ptr<nanoplat::Settings> without = make(false);
    ASSERT_TRUE(without != nullptr);
    for (const char* key : kSamplerRows) {
        EXPECT_FALSE(without->supports(SettingSource::kProp, key)) << key;
    }
    std::unique_ptr<nanoplat::Settings> settings = make(true);
    ASSERT_TRUE(settings != nullptr);
    for (const char* key : kSamplerRows) {
        EXPECT_TRUE(settings->supports(SettingSource::kProp, key)) << key;
        EXPECT_FALSE(nanolinux::settings::isReadOnlySetting(SettingSource::kProp, key)) << key;
    }
    // Sampling FPS as Nano's slider writes it, kept where RGB-FOLLOW's sampler reads it.
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.rgb.fps", "30"));
    EXPECT_EQ(prop("persist.gammaos.rgb.fps"), "30");
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.rgb.saturation_boost", "150"));
    EXPECT_EQ(settings->read(SettingSource::kProp, "persist.gammaos.rgb.saturation_boost", "100"), "150");
    for (const char* key : kNoRow) {
        EXPECT_FALSE(settings->supports(SettingSource::kProp, key)) << key;
    }
}

}  // namespace
