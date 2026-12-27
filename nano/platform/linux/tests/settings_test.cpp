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

// The Linux settings table and capabilities (Settings.h, Capabilities.h; W6-caps) on a scratch
// property store: Nano's preferences round-trip, Android's settings tables and the keys another
// Android process acts on are unsupported, an unknown key fails closed, the Wi-Fi and Bluetooth
// switches go through the system actions, and no capability is claimed that Linux does not
// implement; every capability has a Linux rule (CU-REG-NANO). The fragment tables' own tests are
// settings_reg_nano_test.cpp and the rules' detection capabilities_test.cpp.

#include "Capabilities.h"
#include "Settings.h"
#include "actions/SystemActions.h"   // radioStartFailed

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

// The system actions, recording the radio switches the settings ask for.
class FakeRadios : public nanoplat::SystemActions {
 public:
    void setWifiEnabled(bool on) override { calls.push_back(on ? "wifi on" : "wifi off"); }
    void forgetWifiNetwork(int /*savedNetId*/) override {}
    void setBluetoothEnabled(bool on) override { calls.push_back(on ? "bluetooth on" : "bluetooth off"); }
    void connectBluetooth(const std::string& /*mac*/) override {}
    void setTimeFormat(bool /*h12*/) override {}
    void setTimeZone(const std::string& /*tz*/) override {}

    std::vector<std::string> calls;
};

class LinuxSettingsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        settings = nanolinux::settings::create(&radios);
        ASSERT_TRUE(settings != nullptr);
    }

    ScratchDir dir;
    FakeRadios radios;   // outlives settings (declared first)
    std::unique_ptr<nanoplat::Settings> settings;
};

TEST_F(LinuxSettingsTest, NanoPreferenceRoundTrips) {
    const std::string key = "persist.gammaos.nano.nav_sounds";
    EXPECT_TRUE(settings->supports(SettingSource::kProp, key));
    EXPECT_EQ(settings->read(SettingSource::kProp, key, "1"), "1");   // unset: the default
    EXPECT_TRUE(settings->write(SettingSource::kProp, key, "0"));
    EXPECT_EQ(prop("persist.gammaos.nano.nav_sounds"), "0");           // in the store, as is
    EXPECT_EQ(settings->read(SettingSource::kProp, key, "1"), "0");
    // The scraper's settings and Nano's language are Nano's own too.
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.scraper.region", "eu"));
    EXPECT_EQ(settings->read(SettingSource::kProp, "persist.gammaos.scraper.region", "us"), "eu");
    EXPECT_TRUE(settings->supports(SettingSource::kProp, "persist.sys.locale"));
}

// System Settings > CPU Quick Menu (D13c): thimsy-rescue reads the key from the same store, so the
// row shows and its value is kept as is.
TEST_F(LinuxSettingsTest, CpuQuickMenuIsKeptForThimsyRescue) {
    const std::string key = "persist.gammaos.nano.rescue.always";
    EXPECT_TRUE(settings->supports(SettingSource::kProp, key));
    EXPECT_TRUE(settings->write(SettingSource::kProp, key, "1"));
    EXPECT_EQ(prop(key.c_str()), "1");
    EXPECT_EQ(settings->read(SettingSource::kProp, key, "0"), "1");
}

TEST_F(LinuxSettingsTest, AValueTheStoreRefusesFails) {
    const std::string key = "persist.gammaos.nano.system_name";
    EXPECT_FALSE(settings->write(SettingSource::kProp, key, std::string(200, 'x')));   // over 91 bytes
    EXPECT_EQ(settings->read(SettingSource::kProp, key, "none"), "none");
}

TEST_F(LinuxSettingsTest, AndroidSettingsTablesAreUnsupported) {
    struct Row {
        SettingSource source;
        const char* key;
        const char* def;
    };
    const Row rows[] = {
        {SettingSource::kGlobal, "airplane_mode_on", "0"},
        {SettingSource::kGlobal, "adb_enabled", "0"},
        {SettingSource::kSecure, "ui_night_mode", "1"},
        {SettingSource::kSecure, "location_mode", "0"},
        {SettingSource::kSystem, "accelerometer_rotation", "0"},
        {SettingSource::kSystem, "screen_brightness_mode", "0"},
    };
    for (const Row& r : rows) {
        EXPECT_FALSE(settings->supports(r.source, r.key)) << r.key;
        EXPECT_EQ(settings->read(r.source, r.key, r.def), r.def) << r.key;
        EXPECT_FALSE(settings->write(r.source, r.key, "1")) << r.key;
        EXPECT_FALSE(settings->write(r.source, r.key, "1")) << r.key;   // again: still refused, logged once
        EXPECT_EQ(prop(r.key), "<unset>") << r.key;                      // nothing stored under any name
    }
    // The same names as properties are not Nano's preferences either.
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "font_scale"));
    EXPECT_FALSE(settings->supports(SettingSource::kNone, "persist.gammaos.nano.nav_sounds"));
}

TEST_F(LinuxSettingsTest, SystemSettingsLinuxImplementsAreKeptAsNanoReadsThem) {
    EXPECT_TRUE(settings->supports(SettingSource::kSystem, "font_scale"));
    EXPECT_EQ(settings->read(SettingSource::kSystem, "font_scale", "1.0"), "1.0");
    EXPECT_TRUE(settings->write(SettingSource::kSystem, "font_scale", "1.15"));
    EXPECT_EQ(prop("persist.gammaos.nano.fontscale"), "1.15");   // what the render loop applies
    EXPECT_EQ(settings->read(SettingSource::kSystem, "font_scale", "1.0"), "1.15");
    EXPECT_EQ(prop("font_scale"), "<unset>");
    EXPECT_FALSE(settings->supports(SettingSource::kGlobal, "font_scale"));   // only the system table's

    EXPECT_TRUE(settings->supports(SettingSource::kSystem, "screen_off_timeout"));
    EXPECT_TRUE(settings->write(SettingSource::kSystem, "screen_off_timeout", "300000"));
    EXPECT_EQ(settings->read(SettingSource::kSystem, "screen_off_timeout", "60000"), "300000");
    EXPECT_EQ(nanolinux::settings::nativeStoreKey(SettingSource::kSystem, "screen_off_timeout"),
              "persist.thimsy.system.screen_off_timeout");
    EXPECT_EQ(nanolinux::settings::nativeStoreKey(SettingSource::kProp, "font_scale"), "");
}

TEST_F(LinuxSettingsTest, WifiSwitchIsTheSystemActionsSwitch) {
    EXPECT_TRUE(settings->supports(SettingSource::kGlobal, "wifi_on"));
    // Unset: off, as D30net defaults, whatever the row's default.
    EXPECT_EQ(settings->read(SettingSource::kGlobal, "wifi_on", "1"), "0");
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "wifi_on", "1"));
    EXPECT_EQ(radios.calls, std::vector<std::string>({"wifi on"}));
    EXPECT_EQ(prop("wifi_on"), "<unset>");   // nothing kept under Android's name
    // The real action writes the switch's key at once; the read follows it.
    ASSERT_EQ(property_set("persist.thimsy.wifi.enabled", "1"), 0);
    EXPECT_EQ(settings->read(SettingSource::kGlobal, "wifi_on", "0"), "1");
    // Already on: D30net is not started a second time.
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "wifi_on", "true"));
    EXPECT_EQ(radios.calls.size(), 1u);
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "wifi_on", "0"));
    EXPECT_EQ(radios.calls, std::vector<std::string>({"wifi on", "wifi off"}));
    // The row's Scan option is the menu's own; as a value it is refused and does nothing.
    EXPECT_FALSE(settings->write(SettingSource::kGlobal, "wifi_on", "scan"));
    EXPECT_EQ(radios.calls.size(), 2u);
    // Only Android's global table names it.
    EXPECT_FALSE(settings->supports(SettingSource::kSystem, "wifi_on"));
    EXPECT_FALSE(settings->supports(SettingSource::kSecure, "wifi_on"));
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "wifi_on"));
    EXPECT_FALSE(settings->write(SettingSource::kProp, "wifi_on", "1"));
    EXPECT_EQ(radios.calls.size(), 2u);
}

// No Wi-Fi on the device (Cap::Wifi): unsupported, so the switch hides, until a USB stick is plugged in.
TEST_F(LinuxSettingsTest, WifiSwitchNeedsADeviceWithWifi) {
    ASSERT_EQ(property_set("sys.thimsy.net.wifi", "0"), 0);
    EXPECT_FALSE(settings->supports(SettingSource::kGlobal, "wifi_on"));
    EXPECT_EQ(settings->read(SettingSource::kGlobal, "wifi_on", "def"), "def");
    EXPECT_FALSE(settings->write(SettingSource::kGlobal, "wifi_on", "1"));
    EXPECT_TRUE(radios.calls.empty());
    ASSERT_EQ(property_set("sys.thimsy.net.wifi", "1"), 0);
    EXPECT_TRUE(settings->supports(SettingSource::kGlobal, "wifi_on"));
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "wifi_on", "1"));
    EXPECT_EQ(radios.calls, std::vector<std::string>({"wifi on"}));
}

// The switch says on after a start that failed: On chosen again tries again.
TEST_F(LinuxSettingsTest, OnTriesAgainAfterAFailedStart) {
    ASSERT_EQ(property_set("ro.thimsy.device.bluetooth", "true"), 0);
    ASSERT_EQ(property_set("persist.thimsy.wifi.enabled", "1"), 0);
    ASSERT_EQ(property_set("persist.thimsy.bluetooth.enabled", "1"), 0);
    nanolinux::actions::radioStartFailed(false) = true;
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "bluetooth_on", "1"));   // Bluetooth is on
    EXPECT_TRUE(radios.calls.empty());
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "wifi_on", "1"));
    EXPECT_EQ(radios.calls, std::vector<std::string>({"wifi on"}));
    nanolinux::actions::radioStartFailed(false) = false;
    nanolinux::actions::radioStartFailed(true) = true;
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "wifi_on", "1"));
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "bluetooth_on", "1"));
    nanolinux::actions::radioStartFailed(true) = false;
    EXPECT_EQ(radios.calls, std::vector<std::string>({"wifi on", "bluetooth on"}));
}

TEST_F(LinuxSettingsTest, BluetoothSwitchNeedsADeviceWithBluetooth) {
    // device.json without "bluetooth": true: unsupported, the row hides.
    EXPECT_FALSE(settings->supports(SettingSource::kGlobal, "bluetooth_on"));
    EXPECT_EQ(settings->read(SettingSource::kGlobal, "bluetooth_on", "def"), "def");
    EXPECT_FALSE(settings->write(SettingSource::kGlobal, "bluetooth_on", "1"));
    EXPECT_TRUE(radios.calls.empty());

    ASSERT_EQ(property_set("ro.thimsy.device.bluetooth", "true"), 0);   // as thimsy-prop boot writes it
    EXPECT_TRUE(settings->supports(SettingSource::kGlobal, "bluetooth_on"));
    EXPECT_EQ(settings->read(SettingSource::kGlobal, "bluetooth_on", "1"), "0");   // off by default
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "bluetooth_on", "1"));
    EXPECT_EQ(radios.calls, std::vector<std::string>({"bluetooth on"}));
    ASSERT_EQ(property_set("persist.thimsy.bluetooth.enabled", "1"), 0);
    EXPECT_EQ(settings->read(SettingSource::kGlobal, "bluetooth_on", "0"), "1");
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "bluetooth_on", "1"));   // already on
    EXPECT_TRUE(settings->write(SettingSource::kGlobal, "bluetooth_on", "false"));
    EXPECT_EQ(radios.calls, std::vector<std::string>({"bluetooth on", "bluetooth off"}));
    EXPECT_EQ(prop("bluetooth_on"), "<unset>");
}

TEST(LinuxSettingsRadios, UnsupportedWithoutTheSystemActions) {
    ScratchDir dir;
    std::string err;
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
    ASSERT_EQ(property_set("ro.thimsy.device.bluetooth", "true"), 0);
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(settings != nullptr);
    EXPECT_FALSE(settings->supports(SettingSource::kGlobal, "wifi_on"));
    EXPECT_FALSE(settings->supports(SettingSource::kGlobal, "bluetooth_on"));
    EXPECT_FALSE(settings->write(SettingSource::kGlobal, "wifi_on", "1"));
    EXPECT_EQ(prop("persist.thimsy.wifi.enabled"), "<unset>");
    EXPECT_TRUE(settings->supports(SettingSource::kProp, "persist.gammaos.nano.nav_sounds"));   // the rest stays
}

TEST_F(LinuxSettingsTest, UnknownKeysFailClosed) {
    const char* unknown[] = {
        "persist.gammaos.nano.a_row_added_upstream",   // named like Nano's, but not in the table
        "persist.example.anything",
        "sys.gammaos.nano.factory_reset",
    };
    for (const char* key : unknown) {
        EXPECT_FALSE(settings->supports(SettingSource::kProp, key)) << key;
        EXPECT_EQ(settings->read(SettingSource::kProp, key, "def"), "def") << key;
        EXPECT_FALSE(settings->write(SettingSource::kProp, key, "1")) << key;
        EXPECT_EQ(prop(key), "<unset>") << key;
    }
    EXPECT_FALSE(settings->supports(SettingSource::kProp, ""));
    EXPECT_FALSE(settings->write(SettingSource::kProp, "", "1"));
    EXPECT_EQ(settings->read(SettingSource::kProp, "", "def"), "def");
}

TEST_F(LinuxSettingsTest, KeysAnotherAndroidProcessActsOnAreUnsupported) {
    const char* others[] = {
        "persist.gammaos.nano.display.saturation",   // Android's colour matrix (cmd color_display)
        "persist.gammaos.nano.display.reading",      // LiveDisplay, through the framework bridge
        "persist.gammaos.nano.screencal.top.red",    // the RK356x display controller and composer

        "persist.gammaos.shader.enable",             // SurfaceFlinger's filters (Linux's runner is not
                                                     // shipped here: GlobalShaderKeysOnceShipped)
        "persist.gammaos.rotate.enabled",            // WindowManager
        "persist.gammaos.rgb.effect",                // the RGB light service
        "persist.gammaos.display.ctrl_focus",        // Controller Focus (LogicalDisplayMapper)
        "ro.build.version.release",                  // read-only, and Android's version
    };
    for (const char* key : others) {
        EXPECT_FALSE(settings->supports(SettingSource::kProp, key)) << key;
        EXPECT_FALSE(settings->write(SettingSource::kProp, key, "1")) << key;
        EXPECT_EQ(prop(key), "<unset>") << key;   // never stored as if it had worked
    }
    // No gamepad config_version bump either: the firmware's hook is the firmware's.
    EXPECT_EQ(prop("persist.gammaos.gamepad.config_version"), "<unset>");
}

// W26-shaders: once the image ships the global shaders' plane hook and built-in bundles, the shader
// runner acts on persist.gammaos.shader.*, so the Settings tree's shader rows and Toolbox > CRT
// Shader keep and apply them, as Cap::GlobalShaders offers them (docs/linux/global-shaders.md 6, 7).
TEST_F(LinuxSettingsTest, GlobalShaderKeysOnceShipped) {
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
    std::unique_ptr<nanoplat::Settings> shipped = nanolinux::settings::create(&radios);
    unsetenv("THIMSY_PLANE_LIB");
    unsetenv("THIMSY_SHADERS_DIR");
    ASSERT_TRUE(shipped != nullptr);
    for (const char* key : {"persist.gammaos.shader.enable", "persist.gammaos.shader.type",
                            "persist.gammaos.shader.crt-simple.curv", "persist.gammaos.shader.blurfill.orientation"}) {
        EXPECT_TRUE(shipped->supports(SettingSource::kProp, key)) << key;
        EXPECT_FALSE(settings->supports(SettingSource::kProp, key)) << key;   // not shipped
    }
    EXPECT_TRUE(shipped->write(SettingSource::kProp, "persist.gammaos.shader.type", "lcd3x"));
    EXPECT_EQ(prop("persist.gammaos.shader.type"), "lcd3x");   // in the store, as the runner reads it
    EXPECT_EQ(shipped->read(SettingSource::kProp, "persist.gammaos.shader.type", ""), "lcd3x");
    // The prefix alone is no key, and other Android-consumed families stay unsupported.
    EXPECT_FALSE(shipped->supports(SettingSource::kProp, "persist.gammaos.shader."));
    EXPECT_FALSE(shipped->supports(SettingSource::kProp, "persist.gammaos.rgb.effect"));
    EXPECT_FALSE(shipped->supports(SettingSource::kSystem, "persist.gammaos.shader.enable"));
}

TEST_F(LinuxSettingsTest, DeviceNameIsReadNotWritten) {
    ASSERT_EQ(property_set("ro.product.model", "RG ARC-D"), 0);   // as thimsy-prop boot writes it
    EXPECT_TRUE(nanolinux::settings::isReadOnlySetting(SettingSource::kProp, "ro.product.model"));
    EXPECT_TRUE(settings->supports(SettingSource::kProp, "ro.product.model"));   // About's row shows
    EXPECT_EQ(settings->read(SettingSource::kProp, "ro.product.model", ""), "RG ARC-D");
    EXPECT_FALSE(settings->write(SettingSource::kProp, "ro.product.model", "other"));
    EXPECT_EQ(prop("ro.product.model"), "RG ARC-D");
    // Only as a property: no system table holds it.
    EXPECT_FALSE(nanolinux::settings::isReadOnlySetting(SettingSource::kSystem, "ro.product.model"));
    EXPECT_FALSE(settings->supports(SettingSource::kSystem, "ro.product.model"));
    // The About rows Linux does not provide stay hidden (Build Number and Kernel Version read Linux's
    // own: settings_reg_nano_test).
    const char* hidden[] = {"ro.build.version.release", "ro.lineage.version", "gsm.version.baseband"};
    for (const char* key : hidden) {
        EXPECT_FALSE(nanolinux::settings::isReadOnlySetting(SettingSource::kProp, key)) << key;
        EXPECT_FALSE(settings->supports(SettingSource::kProp, key)) << key;
        EXPECT_EQ(settings->read(SettingSource::kProp, key, "def"), "def") << key;
    }
}

// External Display > Audio Output (FEATURE-GAPS D-8, DECISIONS.md W38-audio): thimsy-session reads
// the key when it starts Nano and gives Nano the HDMI or the built-in card, so the row shows and
// keeps its value in the store, as system_server's on Android.
TEST_F(LinuxSettingsTest, AudioOutputIsTheSessions) {
    const char* key = "persist.gammaos.display.audio";
    EXPECT_TRUE(nanolinux::settings::isSessionSetting(key));
    EXPECT_TRUE(settings->supports(SettingSource::kProp, key));
    EXPECT_EQ(settings->read(SettingSource::kProp, key, "monitor"), "monitor");   // the row's default
    EXPECT_TRUE(settings->write(SettingSource::kProp, key, "speakers"));
    EXPECT_EQ(prop(key), "speakers");   // in the store, where the session reads it
    EXPECT_EQ(settings->read(SettingSource::kProp, key, "monitor"), "speakers");
    // Only as a property, and Controller Focus, its neighbour, stays hidden (D-9).
    EXPECT_FALSE(settings->supports(SettingSource::kSystem, key));
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "persist.gammaos.display.ctrl_focus"));
}

TEST(LinuxSettingsTable, SessionsTableIsSortedAndApart) {
    const std::vector<std::string> keys = nanolinux::settings::sessionSettings();
    ASSERT_FALSE(keys.empty());
    for (size_t i = 0; i < keys.size(); ++i) {
        EXPECT_TRUE(nanolinux::settings::isSessionSetting(keys[i])) << keys[i];
        EXPECT_FALSE(nanolinux::settings::isNanoPreference(keys[i])) << keys[i];
        EXPECT_FALSE(nanolinux::settings::isPaddSetting(keys[i])) << keys[i];
        if (i > 0) {
            EXPECT_LT(strcmp(keys[i - 1].c_str(), keys[i].c_str()), 0) << keys[i];
        }
    }
}

TEST_F(LinuxSettingsTest, ControlsSettingsAreThimsyPadds) {
    // ABXY Swap and the hotkeys: thimsy-padd acts on them for every pad (docs/linux/controls.md).
    const char* padd[] = {
        "persist.gammaos.gamepad.abxy_swap", "persist.gammaos.hotkeys.enable", "persist.gammaos.hotkeys.save",
        "persist.gammaos.hotkeys.buttonmap", "persist.gammaos.hotkeys.quithold", "sys.gammaos.bindings.enabled",
        // The Disc Swap Button: padd's disc chord reads it since W40-D5b, so its row shows (CU-SYNC144-4).
        "persist.gammaos.hotkeys.disc",
    };
    for (const char* key : padd) {
        EXPECT_TRUE(settings->supports(SettingSource::kProp, key)) << key;
        EXPECT_TRUE(settings->write(SettingSource::kProp, key, "1")) << key;
        EXPECT_EQ(prop(key), "1") << key;
        EXPECT_EQ(settings->read(SettingSource::kProp, key, "def"), "1") << key;
    }
    // Toolbox's "%s Button Opens Quick Menu": PhoneWindowManager's on Android, padd's hotkey layer on
    // Linux (PADD-CHORDS, S-9), so the row shows and its write reaches padd.
    const char* fnKey = "persist.gammaos.nano.mode_quick_settings";
    EXPECT_TRUE(settings->supports(SettingSource::kProp, fnKey));
    EXPECT_TRUE(settings->write(SettingSource::kProp, fnKey, "0"));
    EXPECT_EQ(prop(fnKey), "0");
    // Universal Hotkeys is persist.gammaos.hotkeys.enable (HOTKEYS.md); ".enabled" is no key at all.
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "persist.gammaos.hotkeys.enabled"));
    EXPECT_FALSE(settings->supports(SettingSource::kSystem, "persist.gammaos.gamepad.abxy_swap"));
}

TEST(LinuxSettingsTable, PaddsTableIsSortedAndControls) {
    const std::vector<std::string> keys = nanolinux::settings::paddSettings();
    ASSERT_FALSE(keys.empty());
    for (size_t i = 0; i < keys.size(); ++i) {
        EXPECT_TRUE(nanolinux::settings::isPaddSetting(keys[i])) << keys[i];
        EXPECT_FALSE(nanolinux::settings::isNanoPreference(keys[i])) << keys[i];
        if (i > 0) {
            EXPECT_LT(strcmp(keys[i - 1].c_str(), keys[i].c_str()), 0) << keys[i];
        }
        // The controls keys, and the function button's Toolbox switch (PADD-CHORDS, S-9).
        const bool controls = keys[i].rfind("persist.gammaos.gamepad.", 0) == 0 ||
                              keys[i].rfind("persist.gammaos.hotkeys.", 0) == 0 ||
                              keys[i] == "sys.gammaos.bindings.enabled" ||
                              keys[i] == "persist.gammaos.nano.mode_quick_settings";
        EXPECT_TRUE(controls) << keys[i];
    }
}

TEST(LinuxSettingsTable, IsSortedUniqueAndNanosOwn) {
    const std::vector<std::string> keys = nanolinux::settings::nanoPreferences();
    ASSERT_FALSE(keys.empty());
    for (size_t i = 0; i < keys.size(); ++i) {
        EXPECT_TRUE(nanolinux::settings::isNanoPreference(keys[i])) << keys[i];
        if (i > 0) {
            EXPECT_LT(strcmp(keys[i - 1].c_str(), keys[i].c_str()), 0) << keys[i];
        }
        const bool nanoFamily = keys[i].rfind("persist.gammaos.nano.", 0) == 0 ||
                                keys[i].rfind("persist.gammaos.scraper.", 0) == 0 || keys[i] == "persist.sys.locale";
        EXPECT_TRUE(nanoFamily) << keys[i];
    }
}

TEST(LinuxCapabilities, ClaimsNothingLinuxDoesNotImplement) {
    // A fresh store: no device key and no runtime key is set.
    ScratchDir dir;
    std::string err;
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
    // W26-shaders: no plane hook and no built-in bundles here, so the global shaders are not shipped
    // (linuxplatform_test covers them shipped). No marker file and no family hook either
    // (CU-REG-NANO; capabilities_test covers them).
    setenv("THIMSY_PLANE_LIB", "/nonexistent/libthimsy-plane.so", 1);
    setenv("THIMSY_SHADERS_DIR", "/nonexistent/builtin", 1);
    setenv("THIMSY_FEATURES_DIR", "/nonexistent/features", 1);
    setenv("THIMSY_FAMILY_DIR", "/nonexistent/family", 1);
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    unsetenv("THIMSY_PLANE_LIB");
    unsetenv("THIMSY_SHADERS_DIR");
    unsetenv("THIMSY_FEATURES_DIR");
    unsetenv("THIMSY_FAMILY_DIR");
    ASSERT_TRUE(caps != nullptr);
    for (int i = 0; i < static_cast<int>(nanoplat::Cap::Count); ++i) {
        const nanoplat::Cap cap = static_cast<nanoplat::Cap>(i);
        // Not a feature but how Linux's shader runner behaves: it publishes the status for every
        // custom type (W26-shaders).
        if (cap == nanoplat::Cap::ShaderStatusEveryCustomType) continue;
        // Shown until the session says that the device has none.
        if (cap == nanoplat::Cap::Wifi) continue;
        EXPECT_FALSE(caps->has(cap)) << "Cap " << i;
    }
    EXPECT_TRUE(caps->has(nanoplat::Cap::ShaderStatusEveryCustomType));
    EXPECT_TRUE(caps->has(nanoplat::Cap::Wifi));
    EXPECT_FALSE(caps->has(nanoplat::Cap::GlobalShaders));
    EXPECT_FALSE(caps->has(nanoplat::Cap::CustomShaders));   // no thimsy-shaderc (CU-W40-D6-3)
    EXPECT_FALSE(caps->has(nanoplat::Cap::FactoryReset));
    EXPECT_FALSE(caps->has(nanoplat::Cap::RebootRecovery));
    EXPECT_FALSE(caps->has(nanoplat::Cap::OtaUpdate));   // OA-16
    // The catch-up's row gates (CU-REG-NANO): hidden on Linux until their packages land.
    EXPECT_FALSE(caps->has(nanoplat::Cap::Notifications));       // Q-16
    EXPECT_FALSE(caps->has(nanoplat::Cap::Applications));        // E-21, until APPS
    EXPECT_FALSE(caps->has(nanoplat::Cap::CpuProfiles));         // S-4, until SESSION-SYS
    EXPECT_FALSE(caps->has(nanoplat::Cap::AppButtonMappings));   // C-4g: never
}

// CU-REG-NANO: every capability has exactly one Linux rule, in Cap order, with a source and an
// owner, so Linux's answer is written down for each (the table's static_assert checks the count).
TEST(LinuxCapabilities, EveryCapHasALinuxRule) {
    using nanolinux::caps::Source;
    EXPECT_EQ(nanolinux::caps::ruleCount(), static_cast<size_t>(nanoplat::Cap::Count));
    for (int i = 0; i < static_cast<int>(nanoplat::Cap::Count); ++i) {
        const nanoplat::Cap cap = static_cast<nanoplat::Cap>(i);
        const nanolinux::caps::Rule* rule = nanolinux::caps::ruleFor(cap);
        ASSERT_TRUE(rule != nullptr) << "Cap " << i;
        EXPECT_EQ(static_cast<int>(rule->cap), i);
        EXPECT_NE(rule->first.source, Source::None) << "Cap " << i;
        EXPECT_TRUE(rule->owner != nullptr && *rule->owner) << "Cap " << i;
        for (const nanolinux::caps::Condition* c : {&rule->first, &rule->second}) {
            const bool named = c->source == Source::Define || c->source == Source::Marker ||
                               c->source == Source::DeviceFlag || c->source == Source::DeviceCount ||
                               nanolinux::caps::followsKey(c->source) || c->source == Source::HookAction;
            EXPECT_EQ(named, c->name != nullptr && *c->name) << "Cap " << i;
            if (c->source == Source::Marker) {
                EXPECT_NE(nanolinux::caps::markerPath(c->name), "") << c->name;
            }
            if (nanolinux::caps::followsKey(c->source)) {
                EXPECT_EQ(std::string(c->name).rfind("sys.thimsy.", 0), 0u) << c->name;
            }
            if (c->source == Source::Define) {
                EXPECT_EQ(std::string(c->name).rfind("NANO_FEATURE_", 0), 0u) << c->name;
            }
            EXPECT_STRNE(nanolinux::caps::sourceName(c->source), "?");
        }
    }
    EXPECT_TRUE(nanolinux::caps::ruleFor(nanoplat::Cap::Count) == nullptr);
    // The rules the plan names (linux-catchup-plan-v2, REG-NANO).
    EXPECT_STREQ(nanolinux::caps::ruleFor(nanoplat::Cap::DualScreen)->first.name, "sys.thimsy.display.dual");
    EXPECT_STREQ(nanolinux::caps::ruleFor(nanoplat::Cap::QuickResume)->first.name, "quick-resume");
    EXPECT_STREQ(nanolinux::caps::ruleFor(nanoplat::Cap::BluetoothAudio)->first.name, "bluetooth-audio");
    EXPECT_STREQ(nanolinux::caps::ruleFor(nanoplat::Cap::KeepRunning)->first.name, "keep-running");
    EXPECT_STREQ(nanolinux::caps::ruleFor(nanoplat::Cap::CpuProfiles)->first.name, "perf-max");
    EXPECT_STREQ(nanolinux::caps::ruleFor(nanoplat::Cap::Mtp)->first.name, "sys.thimsy.usb.supported");
    EXPECT_EQ(nanolinux::caps::ruleFor(nanoplat::Cap::Notifications)->first.source, Source::Never);
    EXPECT_EQ(nanolinux::caps::ruleFor(nanoplat::Cap::AppButtonMappings)->first.source, Source::Never);
}

}  // namespace
