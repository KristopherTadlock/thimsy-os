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

// The Linux capabilities' detection rules (Capabilities.h; CU-REG-NANO) on a scratch property store,
// a scratch features folder and a scratch family hook: a marker file, a device flag, a device count,
// a runtime key (followed as it changes, without a new object), the family hook's actions line, a
// two-condition rule, and the rules that never turn on.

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
using nanoplat::Cap;

namespace {

bool touch(const std::string& path, const char* text = "") {
    FILE* f = fopen(path.c_str(), "w");
    if (f == nullptr) return false;
    fputs(text, f);
    fclose(f);
    return true;
}

class CapabilityRulesTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        features = dir / "features";
        family = dir / "family";
        ASSERT_EQ(mkdir(features.c_str(), 0700), 0);
        ASSERT_EQ(mkdir(family.c_str(), 0700), 0);
        setenv("THIMSY_FEATURES_DIR", features.c_str(), 1);
        setenv("THIMSY_FAMILY_DIR", family.c_str(), 1);
        setenv("THIMSY_PLANE_LIB", "/nonexistent/libthimsy-plane.so", 1);
        setenv("THIMSY_SHADERS_DIR", "/nonexistent/builtin", 1);
        setenv("THIMSY_MEMINFO", "/nonexistent/meminfo", 1);
    }
    void TearDown() override {
        unsetenv("THIMSY_FEATURES_DIR");
        unsetenv("THIMSY_FAMILY_DIR");
        unsetenv("THIMSY_PLANE_LIB");
        unsetenv("THIMSY_SHADERS_DIR");
        unsetenv("THIMSY_MEMINFO");
    }

    ScratchDir dir;
    std::string features;
    std::string family;
};

TEST_F(CapabilityRulesTest, MarkerFiles) {
    // The rows of parity plan item 6 follow these markers: Quick Resume, Keep Running in
    // Background, the browser and per-app Screen Orientation show only with their backend's.
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::QuickResume));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::KeepRunning));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::WebBrowser));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::AppOrientation));
    ASSERT_TRUE(touch(features + "/quick-resume"));
    ASSERT_TRUE(touch(features + "/keep-running"));
    ASSERT_TRUE(touch(features + "/web-browser"));
    ASSERT_TRUE(touch(features + "/app-orientation"));
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    EXPECT_TRUE(caps->has(Cap::QuickResume));
    EXPECT_FALSE(caps->has(Cap::KeepRunning));      // the marker alone: no meminfo read (KeepRunningNeedsMemory)
    EXPECT_TRUE(caps->has(Cap::WebBrowser));
    EXPECT_TRUE(caps->has(Cap::AppOrientation));
    EXPECT_FALSE(caps->has(Cap::BluetoothAudio));   // its own marker
    // Read once, when made: a marker installed later needs a new object (a new image).
    ASSERT_TRUE(touch(features + "/bluetooth-audio"));
    EXPECT_FALSE(caps->has(Cap::BluetoothAudio));
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::BluetoothAudio));
    EXPECT_EQ(nanolinux::caps::markerPath("quick-resume"), features + "/quick-resume");
    // Parity item 15: BFI is its marker alone, whatever any display key says.
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::Bfi));
    ASSERT_TRUE(touch(features + "/bfi"));
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::Bfi));
    EXPECT_EQ(nanolinux::caps::markerPath("../etc"), "");
    EXPECT_EQ(nanolinux::caps::markerPath(""), "");
}

// parity-12: the charging-sounds and monitor-modes markers turn their caps on; lock-sounds
// is not installed (Android's Nano mode plays no lock sounds), so its cap stays false.
TEST_F(CapabilityRulesTest, Parity12Markers) {
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::ChargingSounds));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::MonitorModes));
    ASSERT_TRUE(touch(features + "/charging-sounds"));
    ASSERT_TRUE(touch(features + "/monitor-modes"));
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    EXPECT_TRUE(caps->has(Cap::ChargingSounds));
    EXPECT_TRUE(caps->has(Cap::MonitorModes));
    EXPECT_FALSE(caps->has(Cap::LockSounds));
}

// KEEPRUN (parity item 19): Keep Running needs thimsy-session's marker and MemTotal above Android's
// low-memory cutoff (NanoLowMem.h): the ARC-D keeps apps, the ARC-S and the cutoff itself do not.
TEST_F(CapabilityRulesTest, KeepRunningNeedsMemory) {
    const std::string meminfo = dir / "meminfo";
    ASSERT_TRUE(touch(meminfo, "MemTotal:        1913408 kB\n"));
    setenv("THIMSY_MEMINFO", meminfo.c_str(), 1);
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::KeepRunning));   // no marker
    ASSERT_TRUE(touch(features + "/keep-running"));
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::KeepRunning));    // marker and the ARC-D's memory
    ASSERT_TRUE(touch(meminfo, "MemTotal:        1300001 kB\n"));
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::KeepRunning));
    ASSERT_TRUE(touch(meminfo, "MemTotal:        1300000 kB\n"));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::KeepRunning));   // at the cutoff: low memory
    ASSERT_TRUE(touch(meminfo, "MemTotal:         964608 kB\n"));     // the ARC-S
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::KeepRunning));
    ASSERT_TRUE(touch(meminfo, "MemTotal: lots\n"));                   // unreadable: the safe side
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::KeepRunning));
    setenv("THIMSY_MEMINFO", "/nonexistent/meminfo", 1);
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::KeepRunning));
}

// W40-D5: thimsy-padd's marker shows Custom Button Actions and, since D5b, Per-App Actions, whose
// picker lists the emulator definitions (CU-W40-D5-6), and since D5c Launch App and Run Shell
// Command (CU-W40-D5-9, -10).
TEST_F(CapabilityRulesTest, PadActionsMarker) {
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::PadActions));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::PerAppPadActions));
    ASSERT_TRUE(touch(features + "/pad-actions"));
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    EXPECT_TRUE(caps->has(Cap::PadActions));
    EXPECT_TRUE(caps->has(Cap::PerAppPadActions));
    EXPECT_TRUE(caps->has(Cap::PadActionLaunch));      // the home and the session's PadShell
    EXPECT_FALSE(caps->has(Cap::PadActionActivity));   // Android activities
}

// W40-D6c: thimsy-shaderc's marker shows the Custom shader types, with the runner (Global Shaders'
// rule) there too, since a custom bundle is drawn by it (CU-W40-D6-3).
TEST_F(CapabilityRulesTest, CustomShadersMarker) {
    ASSERT_TRUE(touch(features + "/custom-shaders"));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::CustomShaders));   // no runner (SetUp's paths)
    const std::string lib = dir.path() + "/libthimsy-plane.so";
    const std::string builtin = dir.path() + "/builtin";
    ASSERT_TRUE(touch(lib));
    ASSERT_EQ(mkdir(builtin.c_str(), 0700), 0);
    ASSERT_EQ(mkdir((builtin + "/crt-simple").c_str(), 0700), 0);
    ASSERT_TRUE(touch(builtin + "/crt-simple/manifest"));
    setenv("THIMSY_PLANE_LIB", lib.c_str(), 1);
    setenv("THIMSY_SHADERS_DIR", builtin.c_str(), 1);
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::GlobalShaders));
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::CustomShaders));
    ASSERT_EQ(unlink((features + "/custom-shaders").c_str()), 0);
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::CustomShaders));   // the runner alone
}

TEST_F(CapabilityRulesTest, DeviceKeys) {
    // An ro.* key is set once (as thimsy-prop boot sets it), so the "no" answers use keys of their own.
    ASSERT_EQ(property_set("ro.thimsy.device.accelerometer", "false"), 0);
    std::unique_ptr<nanoplat::Capabilities> before = nanolinux::caps::create();
    EXPECT_FALSE(before->has(Cap::Accelerometer));   // a flag that is false
    EXPECT_FALSE(before->has(Cap::Fan));             // a flag that is not set
    ASSERT_EQ(property_set("ro.thimsy.device.fan", "true"), 0);   // as thimsy-prop boot writes a flag
    ASSERT_EQ(property_set("ro.thimsy.device.panels", "2"), 0);
    ASSERT_EQ(property_set("ro.thimsy.device.leds", "1"), 0);
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    EXPECT_TRUE(caps->has(Cap::Fan));
    // Two panels alone: no Control Center and no Dual-Stack Display until the session splits them
    // (CU-DUAL-PANEL-7, -9).
    EXPECT_FALSE(caps->has(Cap::DualStack));
    EXPECT_FALSE(caps->has(Cap::ControlCenter));
    ASSERT_EQ(property_set("sys.thimsy.display.panels_split", "1"), 0);
    EXPECT_TRUE(caps->has(Cap::ControlCenter));   // the same object: the observer saw the write
    EXPECT_TRUE(caps->has(Cap::DualStack));
    ASSERT_EQ(property_set("sys.thimsy.display.panels_split", "0"), 0);
    EXPECT_FALSE(caps->has(Cap::ControlCenter));
    EXPECT_FALSE(caps->has(Cap::DualStack));
    EXPECT_TRUE(caps->has(Cap::Leds));
    // Two conditions: RGB Follow Screen also needs its marker.
    EXPECT_FALSE(caps->has(Cap::LedFollow));
    ASSERT_TRUE(touch(features + "/led-follow"));
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::LedFollow));
    // Show Touches needs a touchscreen as well as TOUCH-VIZ's marker.
    ASSERT_TRUE(touch(features + "/touch-viz"));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::TouchViz));
    ASSERT_EQ(property_set("ro.thimsy.device.touch", "true"), 0);
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::TouchViz));
}

// IIO-ACCEL: Cap::Accelerometer is the device flag and the Accel module's reader together,
// so Auto is offered only where the reader has its sensor.
TEST_F(CapabilityRulesTest, AccelerometerNeedsTheReader) {
    ASSERT_EQ(property_set("ro.thimsy.device.accelerometer", "1"), 0);
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    EXPECT_FALSE(caps->has(Cap::Accelerometer));   // declared, but no sensor read yet
    ASSERT_EQ(property_set("sys.thimsy.accel.present", "1"), 0);
    EXPECT_TRUE(caps->has(Cap::Accelerometer));    // the same object: the observer saw it
    ASSERT_EQ(property_set("sys.thimsy.accel.present", "0"), 0);
    EXPECT_FALSE(caps->has(Cap::Accelerometer));
}

TEST_F(CapabilityRulesTest, RuntimeKeysAreFollowed) {
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    EXPECT_FALSE(caps->has(Cap::Mtp));
    EXPECT_FALSE(caps->has(Cap::DualScreen));
    ASSERT_EQ(property_set("sys.thimsy.usb.supported", "1"), 0);
    EXPECT_TRUE(caps->has(Cap::Mtp));   // the same object: the observer saw the write
    ASSERT_EQ(property_set("sys.thimsy.display.dual", "1"), 0);
    EXPECT_TRUE(caps->has(Cap::DualScreen));
    // Dual Screen on: still no app on the second screen until DUAL-2b's re-target (CU-DUAL-15).
    EXPECT_FALSE(caps->has(Cap::SecondScreenApps));
    ASSERT_EQ(property_set("sys.thimsy.display.dual", "0"), 0);
    EXPECT_FALSE(caps->has(Cap::DualScreen));
    // A runtime key already set when the object is made.
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::Mtp));
    // The session's split alone, on a one-panel device: no Control Center and no Dual-Stack Display
    // (CU-DUAL-PANEL-7, -9).
    ASSERT_EQ(property_set("sys.thimsy.display.panels_split", "1"), 0);
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::ControlCenter));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::DualStack));
    ASSERT_EQ(property_set("sys.thimsy.display.panels_split", "0"), 0);
}

// Cap::Wifi hides only on the session's "0" (its Wlan module); unset, before it is sure, it shows.
TEST_F(CapabilityRulesTest, WifiShowsUntilTheSessionSaysNone) {
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    EXPECT_TRUE(caps->has(Cap::Wifi));    // unset
    ASSERT_EQ(property_set("sys.thimsy.net.wifi", "0"), 0);
    EXPECT_FALSE(caps->has(Cap::Wifi));   // the same object: the observer saw the write
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::Wifi));   // set before the object is made
    ASSERT_EQ(property_set("sys.thimsy.net.wifi", "1"), 0);
    EXPECT_TRUE(caps->has(Cap::Wifi));    // a USB stick plugged in
    ASSERT_EQ(property_set("sys.thimsy.net.wifi", "0"), 0);
    EXPECT_FALSE(caps->has(Cap::Wifi));   // and pulled
}

// Cap::Bluetooth is the device's description, as the Bluetooth switch: a device that says nothing has none.
TEST_F(CapabilityRulesTest, BluetoothIsTheDevicesDescription) {
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::Bluetooth));   // no "bluetooth" (the ARC-S)
    ASSERT_EQ(property_set("ro.thimsy.device.bluetooth", "true"), 0);
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::Bluetooth));
}

// Airplane Mode and Reset Wi-Fi & Bluetooth hide only with no radio left. (Their capabilities also
// need a feature define this program is built without, so the condition is asked alone.)
TEST_F(CapabilityRulesTest, AirplaneModeAndResetNeedARadio) {
    using nanolinux::caps::Source;
    using nanolinux::caps::keyAnswer;
    for (Cap cap : {Cap::AirplaneMode, Cap::ResetRadios}) {
        const nanolinux::caps::Condition& c = nanolinux::caps::ruleFor(cap)->second;
        EXPECT_EQ(c.source, Source::AnyRadio);
        EXPECT_STREQ(c.name, "sys.thimsy.net.wifi");
    }
    EXPECT_FALSE(keyAnswer(Source::AnyRadio, "0", false));   // the ARC-S: nothing to turn off
    EXPECT_TRUE(keyAnswer(Source::AnyRadio, "0", true));     // Bluetooth is left
    EXPECT_TRUE(keyAnswer(Source::AnyRadio, "1", false));
    EXPECT_TRUE(keyAnswer(Source::AnyRadio, "", false));     // not known yet
}

TEST_F(CapabilityRulesTest, WhatAKeySaysForEachSource) {
    using nanolinux::caps::Source;
    using nanolinux::caps::followsKey;
    using nanolinux::caps::keyAnswer;
    EXPECT_FALSE(keyAnswer(Source::RuntimeKey, "", true));
    EXPECT_TRUE(keyAnswer(Source::RuntimeKey, "1", false));
    EXPECT_TRUE(keyAnswer(Source::RuntimeKeyNotOff, "", false));
    EXPECT_FALSE(keyAnswer(Source::RuntimeKeyNotOff, "0", true));   // Bluetooth is not Wi-Fi
    EXPECT_FALSE(keyAnswer(Source::RuntimeKeyNotOff, "false", false));
    EXPECT_FALSE(keyAnswer(Source::Marker, "1", true));
    EXPECT_TRUE(followsKey(Source::RuntimeKey));
    EXPECT_TRUE(followsKey(Source::RuntimeKeyNotOff));
    EXPECT_TRUE(followsKey(Source::AnyRadio));
    EXPECT_FALSE(followsKey(Source::DeviceFlag));
    EXPECT_FALSE(followsKey(Source::None));
}

TEST_F(CapabilityRulesTest, FamilyHookActions) {
    ASSERT_EQ(property_set("ro.thimsy.family", "rk3566"), 0);
    ASSERT_EQ(mkdir((family + "/rk3566").c_str(), 0700), 0);
    // Today's hook has fixedperf-on/off but no perf-<mode> actions: no Performance Mode.
    ASSERT_TRUE(touch(family + "/rk3566/hook",
                      "#!/bin/sh\n# thimsy-hook-actions: boot deferred fixedperf-on fixedperf-off\n"));
    EXPECT_FALSE(nanolinux::caps::familyHookOffers("perf-max"));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::CpuProfiles));
    ASSERT_TRUE(touch(family + "/rk3566/hook",
                      "#!/bin/sh\n# The family hook.\n# thimsy-hook-actions: boot perf-stock perf-max perf-powersave\n"));
    EXPECT_TRUE(nanolinux::caps::familyHookOffers("perf-max"));
    EXPECT_FALSE(nanolinux::caps::familyHookOffers("perf-ma"));   // whole words only
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::CpuProfiles));
}

TEST_F(CapabilityRulesTest, AFamilyThatIsNotAPlainNameIsNeverFollowed) {
    ASSERT_EQ(mkdir((family + "/rk3566").c_str(), 0700), 0);
    ASSERT_TRUE(touch(family + "/rk3566/hook", "#!/bin/sh\n# thimsy-hook-actions: perf-max\n"));
    ASSERT_EQ(property_set("ro.thimsy.family", "../family/rk3566"), 0);   // set once, as an ro.* key is
    EXPECT_FALSE(nanolinux::caps::familyHookOffers("perf-max"));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::CpuProfiles));
}

TEST_F(CapabilityRulesTest, NeverAndDefines) {
    for (const char* m : {"notifications", "applications", "factory-reset"}) ASSERT_TRUE(touch(features + "/" + m));
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    EXPECT_FALSE(caps->has(Cap::Notifications));       // Never: no marker turns it on
    EXPECT_FALSE(caps->has(Cap::AppButtonMappings));
    EXPECT_FALSE(caps->has(Cap::EmulatorFilesMove));   // the emulators' files are on the card by themselves
    EXPECT_FALSE(caps->has(Cap::BatterySaver));        // W40-C9: Android's alone
    EXPECT_FALSE(caps->has(Cap::PadActionActivity));   // W40-D5: Android activities
    EXPECT_FALSE(caps->has(Cap::PadActionLaunch));     // W40-D5c: padd's marker (not touched here)
    EXPECT_TRUE(caps->has(Cap::FactoryReset));         // its marker
    EXPECT_FALSE(caps->has(Cap::Applications));        // a runtime key, not a marker
    // This test program is built without the feature defines.
    EXPECT_FALSE(caps->has(Cap::MediaPlayback));
    EXPECT_FALSE(caps->has(Cap::ArchiveBrowsing));
    EXPECT_FALSE(caps->has(Cap::ManualViewer));
    EXPECT_FALSE(caps->has(Cap::ResetRadios));
    EXPECT_FALSE(caps->has(Cap::AirplaneMode));
    EXPECT_TRUE(caps->has(Cap::ShaderStatusEveryCustomType));
    EXPECT_FALSE(caps->has(Cap::Count));
}

// BROWSER (parity item 18): WebBrowser follows thimsy-cog's marker; BrowserTabs also needs
// MemTotal above Android's low-memory cutoff (the ARC-D yes, the ARC-S one page).
TEST_F(CapabilityRulesTest, WebBrowserAndTabs) {
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::WebBrowser));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::BrowserTabs));
    ASSERT_TRUE(touch(features + "/web-browser"));
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::WebBrowser));
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::BrowserTabs));   // no meminfo: the safe side
    const std::string meminfo = dir.path() + "/meminfo";
    ASSERT_TRUE(touch(meminfo, "MemTotal:        1300000 kB\n"));
    setenv("THIMSY_MEMINFO", meminfo.c_str(), 1);
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::BrowserTabs));   // at the cutoff: low
    ASSERT_TRUE(touch(meminfo, "MemTotal:        1300001 kB\n"));
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::BrowserTabs));
    ASSERT_TRUE(touch(meminfo, "MemTotal:        1913408 kB\n"));     // the ARC-D
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::BrowserTabs));
    ASSERT_TRUE(touch(meminfo, "MemTotal:         964608 kB\n"));      // the ARC-S
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::BrowserTabs));
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::WebBrowser));      // one page still shows
}

}  // namespace
