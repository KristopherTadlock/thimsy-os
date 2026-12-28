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

// SEAM-SYS on Linux (CU-SEAM-SYS), on a scratch property store: the settings rows of
// settings.d/sys.inc (Airplane Mode, Automatic Date & Time, Performance Mode, Battery Saver hidden), and the
// Linux system seams (PerfMode.cpp, FactoryReset.cpp, Radios.cpp, Clock.cpp, SysSeams.cpp): the
// session requests they send, the answer they wait for, and the radios they turn through a
// recording SystemActions that keeps the switches as actions/SystemActions.cpp does.

#include "Capabilities.h"
#include "Settings.h"
#include "SysSeams.h"
#include "platform/seams/Clock.h"
#include "platform/seams/FactoryReset.h"
#include "platform/seams/PerfMode.h"
#include "platform/seams/Radios.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"

using compat_test::ScratchDir;
using nanoplat::Cap;
using nanoplat::SettingSource;
namespace sysseams = nanolinux::sysseams;

namespace {

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "<unset>");
    return v;
}

bool touch(const std::string& path, const char* text = "") {
    FILE* f = fopen(path.c_str(), "w");
    if (f == nullptr) return false;
    fputs(text, f);
    fclose(f);
    return true;
}

// Keeps the radio switches as Linux's SystemActions does (the key at once) and records each call.
class RecordingActions : public nanoplat::SystemActions {
 public:
    void setWifiEnabled(bool on) override {
        property_set("persist.thimsy.wifi.enabled", on ? "1" : "0");
        calls.push_back(on ? "wifi on" : "wifi off");
    }
    void forgetWifiNetwork(int id) override { calls.push_back("forget " + std::to_string(id)); }
    void setBluetoothEnabled(bool on) override {
        property_set("persist.thimsy.bluetooth.enabled", on ? "1" : "0");
        calls.push_back(on ? "bt on" : "bt off");
    }
    void connectBluetooth(const std::string& mac) override { calls.push_back("bt connect " + mac); }
    void setTimeFormat(bool h12) override { calls.push_back(h12 ? "time 12h" : "time 24h"); }
    void setTimeZone(const std::string& tz) override { calls.push_back("zone " + tz); }

    std::vector<std::string> calls;
};

class SysTest : public ::testing::Test {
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
        sysseams::Hooks h;
        h.actions = &actions;
        h.sleepMs = [this](int ms) { slept.push_back(ms); };
        sysseams::setHooksForTest(h);
    }
    void TearDown() override {
        if (answerer >= 0) nanocompat::removePropertyObserver(answerer);
        sysseams::setHooksForTest(sysseams::Hooks());
        unsetenv("THIMSY_FEATURES_DIR");
        unsetenv("THIMSY_FAMILY_DIR");
        unsetenv("THIMSY_PLANE_LIB");
        unsetenv("THIMSY_SHADERS_DIR");
    }

    // Session requests go to `requests` and are not written.
    void captureRequests() {
        sysseams::Hooks h = sysseams::hooks();
        h.sessionRequest = [this](const std::string& verb) { requests.push_back(verb); };
        sysseams::setHooksForTest(h);
    }

    // A stand-in session: answers each request written to sys.thimsy.session.request with
    // "<seq>:<answer>" in sys.thimsy.session.done, at once ("" answers nothing).
    void answerWith(const std::string& answer) {
        answerer = nanocompat::addPropertyObserver(
            "sys.thimsy.session.request", [this, answer](std::string_view, std::string_view value) {
                written.push_back(std::string(value));
                if (answer.empty()) return;
                const std::string v(value);
                const size_t colon = v.find(':');
                if (colon == std::string::npos) return;
                property_set("sys.thimsy.session.done", (v.substr(0, colon) + ":" + answer).c_str());
            });
    }

    // The family hook offers the performance profiles: Cap::CpuProfiles.
    void hookOffersProfiles() {
        ASSERT_EQ(property_set("ro.thimsy.family", "rk3566"), 0);
        ASSERT_EQ(mkdir((family + "/rk3566").c_str(), 0700), 0);
        ASSERT_TRUE(touch(family + "/rk3566/hook",
                          "#!/bin/sh\n# thimsy-hook-actions: boot perf-stock perf-max perf-powersave fixedperf-on\n"));
    }

    ScratchDir dir;
    std::string features;
    std::string family;
    RecordingActions actions;
    std::vector<int> slept;
    std::vector<std::string> requests;
    std::vector<std::string> written;
    int answerer = -1;
};

// --- settings.d/sys.inc ---------------------------------------------------------------------------

TEST(SysSettingsRows, KeepTheRules) {
    for (const std::string& p : nanolinux::settings::fragmentProblems()) ADD_FAILURE() << p;
    const std::vector<std::string> rows = nanolinux::settings::fragmentSettings();
    for (const char* want : {"global airplane_mode_on", "global auto_time", "global low_power",
                             "prop persist.gammaos.performance_mode"}) {
        bool found = false;
        for (const std::string& r : rows) found = found || r == want;
        EXPECT_TRUE(found) << want;
    }
}

TEST(SysSettingsRows, StoreKeys) {
    EXPECT_EQ(nanolinux::settings::nativeStoreKey(SettingSource::kGlobal, "airplane_mode_on"), "persist.thimsy.airplane");
    EXPECT_EQ(nanolinux::settings::nativeStoreKey(SettingSource::kGlobal, "auto_time"), "persist.thimsy.time.ntp");
    EXPECT_EQ(nanolinux::settings::nativeStoreKey(SettingSource::kGlobal, "low_power"), "persist.thimsy.power.saver");
    EXPECT_EQ(nanolinux::settings::nativeStoreKey(SettingSource::kGlobal, "auto_time_zone"), "");   // no Linux zone provider
}

// S-2/datetime: Automatic Date & Time is persist.thimsy.time.ntp, on while unset (D40time's default).
TEST_F(SysTest, AutomaticTimeIsTheNtpKey) {
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(&actions);
    EXPECT_TRUE(s->supports(SettingSource::kGlobal, "auto_time"));
    EXPECT_EQ(s->read(SettingSource::kGlobal, "auto_time", "1"), "1");
    EXPECT_TRUE(s->write(SettingSource::kGlobal, "auto_time", "0"));
    EXPECT_EQ(prop("persist.thimsy.time.ntp"), "0");
    EXPECT_EQ(s->read(SettingSource::kGlobal, "auto_time", "1"), "0");
    EXPECT_FALSE(s->supports(SettingSource::kGlobal, "auto_time_zone"));
}

// S-2/airplane: shown where Cap::AirplaneMode holds (NANO_WITH_AIRPLANE; this program is built without
// it, so the row is hidden here), kept in persist.thimsy.airplane.
TEST_F(SysTest, AirplaneRowFollowsItsCapability) {
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(&actions);
    const bool cap = nanolinux::caps::create()->has(Cap::AirplaneMode);
    EXPECT_EQ(s->supports(SettingSource::kGlobal, "airplane_mode_on"), cap);
    if (!cap) {
        EXPECT_FALSE(s->write(SettingSource::kGlobal, "airplane_mode_on", "1"));
        EXPECT_EQ(prop("persist.thimsy.airplane"), "<unset>");
    }
}

// S-4: Performance Mode shows only where the family hook has the profiles. S-2/batterysaver: Battery
// Saver never shows on Linux, even then (Cap::BatterySaver; the owner's settings split, W40-C9).
TEST_F(SysTest, PerformanceFollowsTheHookAndBatterySaverIsHidden) {
    {
        std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(&actions);
        EXPECT_FALSE(s->supports(SettingSource::kProp, "persist.gammaos.performance_mode"));
        EXPECT_FALSE(s->supports(SettingSource::kGlobal, "low_power"));
    }
    hookOffersProfiles();
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(&actions);
    EXPECT_TRUE(s->supports(SettingSource::kProp, "persist.gammaos.performance_mode"));
    EXPECT_EQ(s->read(SettingSource::kProp, "persist.gammaos.performance_mode", "stock"), "stock");
    EXPECT_TRUE(s->write(SettingSource::kProp, "persist.gammaos.performance_mode", "max"));
    EXPECT_EQ(prop("persist.gammaos.performance_mode"), "max");
    EXPECT_FALSE(nanolinux::caps::create()->has(Cap::BatterySaver));
    EXPECT_FALSE(s->supports(SettingSource::kGlobal, "low_power"));
    EXPECT_FALSE(s->write(SettingSource::kGlobal, "low_power", "1"));
    EXPECT_EQ(prop("persist.thimsy.power.saver"), "<unset>");
    EXPECT_EQ(prop("low_power"), "<unset>");   // nothing kept under Android's name
}

// W40-C9, the owner's Linux settings split, as parity-13 and parity-14 amended it: the animation
// scales, Battery Saver, Do Not Disturb, Location and Deep Sleep Mode are Android's alone, so their
// rows stay hidden on Linux even with every marker the features near them install (touch-viz,
// usb-debugging, stay-awake) and the family hook's profiles. Stay Awake, Show Touches and Pointer
// Location are DeveloperOptionsRows' (parity-13), USB and Wireless Debugging settings_usb_test's
// (parity-14).
TEST_F(SysTest, AndroidOnlyRowsStayHidden) {
    for (const char* m : {"touch-viz", "usb-debugging", "stay-awake", "screen-saver"}) {
        ASSERT_TRUE(touch(features + "/" + m));
    }
    hookOffersProfiles();
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(&actions);
    struct Row { SettingSource source; const char* key; };
    for (const Row& r : {Row{SettingSource::kGlobal, "transition_animation_scale"},
                         Row{SettingSource::kGlobal, "window_animation_scale"},
                         Row{SettingSource::kGlobal, "animator_duration_scale"},
                         Row{SettingSource::kGlobal, "low_power"},
                         Row{SettingSource::kGlobal, "zen_mode"},
                         Row{SettingSource::kSecure, "location_mode"},
                         Row{SettingSource::kProp, "persist.gammaos.ultra_low_power_saving_mode"}}) {
        EXPECT_FALSE(s->supports(r.source, r.key)) << r.key;
    }
}

// parity-13: Stay Awake, Show Touches and Pointer Location are supported only with their
// markers (and, for the touch rows, the device's touch flag).
TEST_F(SysTest, DeveloperOptionsRows) {
    {
        std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(&actions);
        EXPECT_FALSE(s->supports(SettingSource::kGlobal, "stay_on_while_plugged_in"));
        EXPECT_FALSE(s->supports(SettingSource::kSystem, "show_touches"));
        EXPECT_FALSE(s->supports(SettingSource::kSystem, "pointer_location"));
    }
    ASSERT_TRUE(touch(features + "/stay-awake"));
    ASSERT_TRUE(touch(features + "/touch-viz"));
    {
        std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(&actions);
        EXPECT_TRUE(s->supports(SettingSource::kGlobal, "stay_on_while_plugged_in"));
        // No touch flag (the ARC-S): the touch rows stay hidden even with the marker.
        EXPECT_FALSE(s->supports(SettingSource::kSystem, "show_touches"));
        EXPECT_FALSE(s->supports(SettingSource::kSystem, "pointer_location"));
    }
    ASSERT_EQ(property_set("ro.thimsy.device.touch", "true"), 0);
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(&actions);
    EXPECT_TRUE(s->supports(SettingSource::kSystem, "show_touches"));
    EXPECT_TRUE(s->supports(SettingSource::kSystem, "pointer_location"));
}

// --- PerfMode -------------------------------------------------------------------------------------

TEST(PerfModeNames, ParseAndName) {
    using nanoseam::perf::Mode;
    EXPECT_EQ(nanoseam::perf::parseMode("max"), Mode::Max);
    EXPECT_EQ(nanoseam::perf::parseMode("powersave"), Mode::Powersave);
    EXPECT_EQ(nanoseam::perf::parseMode("stock"), Mode::Stock);
    EXPECT_EQ(nanoseam::perf::parseMode("turbo"), Mode::Stock);
    EXPECT_EQ(nanoseam::perf::parseMode(""), Mode::Stock);
    EXPECT_EQ(nanoseam::perf::parseMode(nullptr), Mode::Stock);
    EXPECT_STREQ(nanoseam::perf::modeName(Mode::Max), "max");
    EXPECT_STREQ(nanoseam::perf::modeName(Mode::Powersave), "powersave");
    EXPECT_STREQ(nanoseam::perf::modeName(Mode::Stock), "stock");
    EXPECT_EQ(sysseams::perfVerb(Mode::Powersave), "perf:powersave");
}

TEST_F(SysTest, ApplyModeIsAPerfRequest) {
    captureRequests();
    nanoseam::perf::applyMode(nanoseam::perf::Mode::Max);
    nanoseam::perf::applyMode(nanoseam::perf::Mode::Stock);
    EXPECT_EQ(requests, (std::vector<std::string>{"perf:max", "perf:stock"}));
}

// applyModeAndWait writes the request through the control keys' sequence and waits for its answer.
TEST_F(SysTest, ApplyModeAndWaitWaitsForTheAnswer) {
    answerWith("ok");
    nanoseam::perf::applyModeAndWait(nanoseam::perf::Mode::Powersave);
    EXPECT_EQ(written, (std::vector<std::string>{"1:perf:powersave"}));
    EXPECT_EQ(prop("sys.thimsy.session.done"), "1:ok");
    EXPECT_TRUE(slept.empty());   // answered at once: no poll
}

// --- FactoryReset ---------------------------------------------------------------------------------

TEST_F(SysTest, FactoryResetIsASessionRequest) {
    captureRequests();
    EXPECT_TRUE(nanoseam::factoryreset::restoreDefaultsErases());
    nanoseam::factoryreset::request();
    EXPECT_EQ(requests, (std::vector<std::string>{"factory-reset"}));
}

// --- Radios ---------------------------------------------------------------------------------------

TEST_F(SysTest, ResetTurnsBothRadiosOffAndOn) {
    ASSERT_EQ(property_set("ro.thimsy.device.bluetooth", "true"), 0);
    ASSERT_EQ(property_set("persist.thimsy.wifi.enabled", "1"), 0);
    ASSERT_EQ(property_set("persist.thimsy.bluetooth.enabled", "1"), 0);
    nanoseam::radios::resetRadios();
    EXPECT_EQ(actions.calls, (std::vector<std::string>{"wifi off", "bt off", "wifi on", "bt on"}));
    EXPECT_EQ(slept, (std::vector<int>{500}));
}

// A radio that was off is only turned on (Android's reset ends with both on); D30net start is not run
// twice. No Bluetooth calls on a device without Bluetooth.
TEST_F(SysTest, ResetTurnsOnWhatWasOffAndSkipsMissingBluetooth) {
    ASSERT_EQ(property_set("persist.thimsy.wifi.enabled", "0"), 0);
    nanoseam::radios::resetRadios();
    EXPECT_EQ(actions.calls, (std::vector<std::string>{"wifi on"}));
}

TEST_F(SysTest, AirplaneModeTurnsTheRadiosOffAndBack) {
    ASSERT_EQ(property_set("ro.thimsy.device.bluetooth", "true"), 0);
    ASSERT_EQ(property_set("persist.thimsy.wifi.enabled", "1"), 0);
    ASSERT_EQ(property_set("persist.thimsy.bluetooth.enabled", "0"), 0);
    std::unique_ptr<nanoplat::Settings> s = nanolinux::settings::create(&actions);

    nanoseam::radios::setAirplaneMode(true);
    EXPECT_EQ(prop("persist.thimsy.airplane"), "1");
    EXPECT_EQ(prop("persist.thimsy.airplane.wifi"), "1");
    EXPECT_EQ(prop("persist.thimsy.airplane.bluetooth"), "0");
    EXPECT_EQ(actions.calls, (std::vector<std::string>{"wifi off"}));
    // The Wi-Fi and Bluetooth rows read off while it is on.
    EXPECT_EQ(s->read(SettingSource::kGlobal, "wifi_on", "1"), "0");
    EXPECT_EQ(s->read(SettingSource::kGlobal, "bluetooth_on", "1"), "0");

    nanoseam::radios::setAirplaneMode(true);   // again: nothing changes, the states before it are kept
    EXPECT_EQ(actions.calls.size(), 1u);
    EXPECT_EQ(prop("persist.thimsy.airplane.wifi"), "1");

    nanoseam::radios::setAirplaneMode(false);
    EXPECT_EQ(prop("persist.thimsy.airplane"), "0");
    EXPECT_EQ(prop("persist.thimsy.airplane.wifi"), "<unset>");
    EXPECT_EQ(prop("persist.thimsy.airplane.bluetooth"), "<unset>");
    EXPECT_EQ(actions.calls, (std::vector<std::string>{"wifi off", "wifi on"}));   // Bluetooth was off
    EXPECT_EQ(s->read(SettingSource::kGlobal, "wifi_on", "0"), "1");

    nanoseam::radios::setAirplaneMode(false);   // again: nothing to give back
    EXPECT_EQ(actions.calls.size(), 2u);
}

// Radios that were off before airplane mode are off after it.
TEST_F(SysTest, AirplaneModeLeavesRadiosThatWereOffAlone) {
    ASSERT_EQ(property_set("ro.thimsy.device.bluetooth", "true"), 0);
    ASSERT_EQ(property_set("persist.thimsy.wifi.enabled", "0"), 0);
    ASSERT_EQ(property_set("persist.thimsy.bluetooth.enabled", "0"), 0);
    nanoseam::radios::setAirplaneMode(true);
    nanoseam::radios::setAirplaneMode(false);
    EXPECT_TRUE(actions.calls.empty());
    EXPECT_EQ(prop("persist.thimsy.airplane"), "0");
    EXPECT_EQ(prop("persist.thimsy.wifi.enabled"), "0");
    EXPECT_EQ(prop("persist.thimsy.bluetooth.enabled"), "0");
}

// The settings row (or a write before the seam) may have set persist.thimsy.airplane already: the
// seam still remembers and turns the radios off. A radio turned on while it is on stays on.
TEST_F(SysTest, AirplaneModeAfterTheRowsWriteAndARadioTurnedOnMeanwhile) {
    ASSERT_EQ(property_set("ro.thimsy.device.bluetooth", "true"), 0);
    ASSERT_EQ(property_set("persist.thimsy.wifi.enabled", "0"), 0);
    ASSERT_EQ(property_set("persist.thimsy.bluetooth.enabled", "1"), 0);
    ASSERT_EQ(property_set("persist.thimsy.airplane", "1"), 0);   // the row's write, as on Android
    nanoseam::radios::setAirplaneMode(true);
    EXPECT_EQ(actions.calls, (std::vector<std::string>{"bt off"}));
    actions.setWifiEnabled(true);   // the user turns Wi-Fi on in airplane mode
    nanoseam::radios::setAirplaneMode(false);
    EXPECT_EQ(actions.calls, (std::vector<std::string>{"bt off", "wifi on", "bt on"}));
    EXPECT_EQ(prop("persist.thimsy.wifi.enabled"), "1");
    EXPECT_EQ(prop("persist.thimsy.bluetooth.enabled"), "1");
}

// --- Clock ----------------------------------------------------------------------------------------

TEST_F(SysTest, SetManuallyTurnsNetworkTimeOffThenSetsTheClock) {
    captureRequests();
    nanoseam::sysclock::setTimeManually(1767225600000LL);
    EXPECT_EQ(prop("persist.thimsy.time.ntp"), "0");
    EXPECT_EQ(requests, (std::vector<std::string>{"set-time:1767225600000"}));
    nanoseam::sysclock::setTimeManually(0);
    nanoseam::sysclock::setTimeManually(-5);
    EXPECT_EQ(requests.size(), 1u);
    EXPECT_EQ(sysseams::setTimeVerb(42), "set-time:42");
}

TEST_F(SysTest, SetFromInternetTurnsNetworkTimeOnAndWaits) {
    ASSERT_EQ(property_set("persist.thimsy.time.ntp", "0"), 0);
    answerWith("ok");
    EXPECT_TRUE(nanoseam::sysclock::setFromInternet());
    EXPECT_EQ(prop("persist.thimsy.time.ntp"), "1");
    EXPECT_EQ(written, (std::vector<std::string>{"1:sync-time"}));
}

TEST_F(SysTest, SetFromInternetFailsOnAnError) {
    answerWith("error:no network");
    EXPECT_FALSE(nanoseam::sysclock::setFromInternet());
    EXPECT_EQ(prop("sys.thimsy.session.done"), "1:error:no network");
}

// Another request's answer lands right after this one's: the key holds only the latest, but the wait
// saw this one through its observer (CU-SEAM-SYS-4).
TEST_F(SysTest, AnAnswerOverwrittenAtOnceIsStillSeen) {
    answerer = nanocompat::addPropertyObserver(
        "sys.thimsy.session.request", [this](std::string_view, std::string_view value) {
            written.push_back(std::string(value));
            const std::string v(value);
            const size_t colon = v.find(':');
            if (colon == std::string::npos) return;
            property_set("sys.thimsy.session.done", (v.substr(0, colon) + ":ok").c_str());
            property_set("sys.thimsy.session.done", "99:error:another request");
        });
    EXPECT_TRUE(nanoseam::sysclock::setFromInternet());
    EXPECT_EQ(written, (std::vector<std::string>{"1:sync-time"}));
    EXPECT_EQ(prop("sys.thimsy.session.done"), "99:error:another request");
    EXPECT_TRUE(slept.empty());   // found on the first look: no poll
}

// The request waits behind one the session has not read yet: its own number, on the last line, is the one
// whose answer counts.
TEST_F(SysTest, AWaitingRequestBeforeItDoesNotHideTheAnswer) {
    ASSERT_EQ(property_set("sys.thimsy.session.taken", "3"), 0);
    ASSERT_EQ(property_set("sys.thimsy.session.request", "4:perf:max"), 0);
    answerer = nanocompat::addPropertyObserver(
        "sys.thimsy.session.request", [this](std::string_view, std::string_view value) {
            written.push_back(std::string(value));
            property_set("sys.thimsy.session.done", "4:error:no family hook");
            property_set("sys.thimsy.session.done", "5:ok");
        });
    EXPECT_TRUE(nanoseam::sysclock::setFromInternet());
    EXPECT_EQ(written, (std::vector<std::string>{"4:perf:max\n5:sync-time"}));
}

// No answer: it gives up after kSyncWaitMs (the polls are the hooks' sleeps here, so no real wait).
TEST_F(SysTest, SetFromInternetGivesUpWithoutAnAnswer) {
    answerWith("");
    ASSERT_EQ(property_set("sys.thimsy.session.done", "7:ok"), 0);   // an older answer is not this one
    EXPECT_FALSE(nanoseam::sysclock::setFromInternet());
    EXPECT_EQ(written, (std::vector<std::string>{"1:sync-time"}));
    int total = 0;
    for (int ms : slept) total += ms;
    EXPECT_GE(total, nanoseam::sysclock::kSyncWaitMs);
    EXPECT_LE(total, nanoseam::sysclock::kSyncWaitMs + 100);
}

// Slow name lookups: the session's one try ends well only as its 20 s (D40time sync) run out. The clock is
// set, so the answer still counts; Nano gave up after 15 s and said that it could not be set.
TEST_F(SysTest, SetFromInternetTakesALateAnswer) {
    answerWith("");
    int total = 0;
    sysseams::Hooks h = sysseams::hooks();
    h.sleepMs = [&total](int ms) {
        const bool before = total < 20500;
        total += ms;
        if (before && total >= 20500) property_set("sys.thimsy.session.done", "1:ok");
    };
    sysseams::setHooksForTest(h);
    EXPECT_TRUE(nanoseam::sysclock::setFromInternet());
    EXPECT_EQ(written, (std::vector<std::string>{"1:sync-time"}));
    EXPECT_EQ(total, 20500);
}

// A replaced request cannot be seen, so nothing is waited for.
TEST_F(SysTest, ACapturedRequestIsUnanswered) {
    captureRequests();
    EXPECT_FALSE(nanoseam::sysclock::setFromInternet());
    EXPECT_EQ(requests, (std::vector<std::string>{"sync-time"}));
    EXPECT_TRUE(slept.empty());
}

TEST_F(SysTest, ZonesGoToTheSystemActions) {
    nanoseam::sysclock::setTimeZone("Europe/Berlin");
    nanoseam::sysclock::setTimeZoneManually("Etc/GMT-1");
    nanoseam::sysclock::setAutoTimeZone("Europe/London");
    nanoseam::sysclock::setAutoTimeZone("");   // automatic, with no zone to go back to: nothing
    nanoseam::sysclock::setTimeZone("");
    EXPECT_EQ(actions.calls,
              (std::vector<std::string>{"zone Europe/Berlin", "zone Etc/GMT-1", "zone Europe/London"}));
}

}  // namespace
