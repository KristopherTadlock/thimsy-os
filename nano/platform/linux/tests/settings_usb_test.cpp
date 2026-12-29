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

// Parity-14's settings fragment (settings.d/usb.inc): USB Debugging and
// Wireless Debugging are SSH. USB hides without the usb-debugging marker or
// where the port is not a USB device (sys.thimsy.usb.supported); Wireless
// hides without Wi-Fi (sys.thimsy.net.wifi 0). Values land where the session's
// Debug and Usb modules read them.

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

class UsbSettingsTest : public ::testing::Test {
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

TEST_F(UsbSettingsTest, HiddenWithoutTheMarker) {
    property_set("sys.thimsy.usb.supported", "1");
    property_set("sys.thimsy.net.wifi", "1");
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_FALSE(s->supports(SettingSource::kGlobal, "adb_enabled"));
    EXPECT_FALSE(s->supports(SettingSource::kGlobal, "adb_wifi_enabled"));
    EXPECT_FALSE(s->write(SettingSource::kGlobal, "adb_enabled", "1"));
    EXPECT_EQ(prop("persist.thimsy.usb.debug"), "<unset>");
}

TEST_F(UsbSettingsTest, UsbHidesWhereThePortIsNotADevice) {
    ASSERT_TRUE(touch(features + "/usb-debugging"));
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_FALSE(s->supports(SettingSource::kGlobal, "adb_enabled"));
    property_set("sys.thimsy.usb.supported", "0");
    EXPECT_FALSE(s->supports(SettingSource::kGlobal, "adb_enabled"));
    property_set("sys.thimsy.usb.supported", "1");
    EXPECT_TRUE(s->supports(SettingSource::kGlobal, "adb_enabled"));
    EXPECT_TRUE(s->write(SettingSource::kGlobal, "adb_enabled", "1"));
    EXPECT_EQ(prop("persist.thimsy.usb.debug"), "1");
    EXPECT_EQ(prop("adb_enabled"), "<unset>");   // nothing kept under Android's name
}

TEST_F(UsbSettingsTest, WirelessHidesWithoutWifi) {
    ASSERT_TRUE(touch(features + "/usb-debugging"));
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->supports(SettingSource::kGlobal, "adb_wifi_enabled"));   // not known yet
    property_set("sys.thimsy.net.wifi", "0");
    EXPECT_FALSE(s->supports(SettingSource::kGlobal, "adb_wifi_enabled"));
    property_set("sys.thimsy.net.wifi", "1");
    EXPECT_TRUE(s->supports(SettingSource::kGlobal, "adb_wifi_enabled"));
    EXPECT_TRUE(s->write(SettingSource::kGlobal, "adb_wifi_enabled", "1"));
    EXPECT_EQ(prop("persist.thimsy.ssh.enabled"), "1");
    EXPECT_EQ(prop("adb_wifi_enabled"), "<unset>");
}

// Debugging Password: shown with SSH's marker alone, read from the session and never written.
TEST_F(UsbSettingsTest, DebuggingPasswordShowsTheSessionsAnswer) {
    const char key[] = "sys.thimsy.ssh.password";
    std::unique_ptr<nanoplat::Settings> without = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(without != nullptr);
    EXPECT_FALSE(without->supports(SettingSource::kProp, key));
    EXPECT_FALSE(nanolinux::caps::create()->has(nanoplat::Cap::DebugPassword));
    ASSERT_TRUE(touch(features + "/usb-debugging"));
    EXPECT_TRUE(nanolinux::caps::create()->has(nanoplat::Cap::DebugPassword));
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->supports(SettingSource::kProp, key));
    EXPECT_EQ(s->read(SettingSource::kProp, key, "0"), "0");   // no session yet: Not Set
    property_set(key, "1");
    EXPECT_EQ(s->read(SettingSource::kProp, key, "0"), "1");
    EXPECT_FALSE(s->write(SettingSource::kProp, key, "0"));
    EXPECT_EQ(prop(key), "1");
}

// SSH is on in a dev image until it is turned off (D50ssh): there the unset row says On.
TEST_F(UsbSettingsTest, WirelessUnsetIsOffOutsideADevImage) {
    ASSERT_TRUE(touch(features + "/usb-debugging"));
    property_set("sys.thimsy.net.wifi", "1");
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->read(SettingSource::kGlobal, "adb_wifi_enabled", "0"), "0");
    property_set("ro.thimsy.build.type", "release");
    EXPECT_EQ(s->read(SettingSource::kGlobal, "adb_wifi_enabled", "0"), "0");
}

TEST_F(UsbSettingsTest, WirelessUnsetIsOnInADevImageUntilTurnedOff) {
    ASSERT_TRUE(touch(features + "/usb-debugging"));
    property_set("sys.thimsy.net.wifi", "1");
    property_set("sys.thimsy.usb.supported", "1");
    property_set("ro.thimsy.build.type", "dev");
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->read(SettingSource::kGlobal, "adb_wifi_enabled", "0"), "1");
    EXPECT_EQ(s->read(SettingSource::kGlobal, "adb_enabled", "0"), "0");   // USB Debugging stays off
    EXPECT_TRUE(s->write(SettingSource::kGlobal, "adb_wifi_enabled", "0"));
    EXPECT_EQ(s->read(SettingSource::kGlobal, "adb_wifi_enabled", "0"), "0");
}

}  // namespace
