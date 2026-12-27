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

// The firmware's system seams (SEAM-SYS: platform/firmware/PerfMode.cpp, FactoryReset.cpp, Radios.cpp,
// Clock.cpp) against the property shims and the host's record-only shell gate: each runs exactly the
// command or property write the menus ran before the move (NanoMenu.cpp's nanoApplyPerfClock and the
// Quick Resume preview, NanoMenuSettingsTree.cpp's Reset Wi-Fi & Bluetooth and Factory Reset,
// NanoMenuPS3Menu.cpp's Airplane Mode toggle, Set Manually, Daylight Saving, Set via Internet,
// setClockFromInternet and the time zone globe). Nothing runs: the gate records each command.

#include <string>

#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <nanocompat/nanocompat.h>

#include "headless_test_util.h"
#include "platform/host/HostControl.h"
#include "platform/host/ShellGateHost.h"
#include "platform/seams/Clock.h"
#include "platform/seams/FactoryReset.h"
#include "platform/seams/PerfMode.h"
#include "platform/seams/Radios.h"
#include "platform/seams/UsbTransfer.h"

using namespace nanohost;
using headless_test::TmpDir;

namespace {

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "<unset>");
    return v;
}

class FirmwareSysTest : public ::testing::Test {
 protected:
    void SetUp() override {
        resetForTest();
        nanocompat::InitOptions o;
        o.persistFile = dir / "persist.props";
        o.runDir = dir / "run";
        o.watch = false;
        std::string err;
        ASSERT_TRUE(nanocompat::init(o, &err)) << err;
        events = dir / "events.jsonl";
        ASSERT_TRUE(openEvents(events));
        shell::setRules({}, 0);   // every command "succeeds"
    }
    void TearDown() override {
        shell::setRules({}, 127);
        resetForTest();
    }
    std::string log() { return headless_test::readFile(events); }
    // The gate recorded `fn` running exactly `cmd`.
    bool ran(const std::string& cmd, const char* fn = "system") {
        return log().find(std::string("\"fn\":\"") + fn + "\",\"cmd\":" + jsonQuote(cmd)) != std::string::npos;
    }
    size_t shells() {
        const std::string l = log();
        size_t n = 0;
        for (size_t at = l.find("\"ev\":\"shell\""); at != std::string::npos; at = l.find("\"ev\":\"shell\"", at + 1)) n++;
        return n;
    }

    TmpDir dir;
    std::string events;
};

TEST_F(FirmwareSysTest, PerfModeRunsTheSetclockScripts) {
    nanoseam::perf::applyMode(nanoseam::perf::Mode::Max);
    nanoseam::perf::applyMode(nanoseam::perf::parseMode("powersave"));
    nanoseam::perf::applyMode(nanoseam::perf::parseMode("bogus; rm -rf /"));   // validated: stock
    nanoseam::perf::applyModeAndWait(nanoseam::perf::Mode::Max);
    EXPECT_TRUE(ran("/vendor/bin/setclock_max.sh &"));
    EXPECT_TRUE(ran("/vendor/bin/setclock_powersave.sh &"));
    EXPECT_TRUE(ran("/vendor/bin/setclock_stock.sh &"));
    EXPECT_TRUE(ran("/vendor/bin/setclock_max.sh"));
    EXPECT_EQ(shells(), 4u);
}

TEST_F(FirmwareSysTest, FactoryResetWritesTheProperty) {
    EXPECT_FALSE(nanoseam::factoryreset::restoreDefaultsErases());   // until the OQ-RESET Cube check
    nanoseam::factoryreset::request();
    EXPECT_EQ(prop("sys.gammaos.nano.factory_reset"), "1");
    EXPECT_EQ(shells(), 0u);
}

TEST_F(FirmwareSysTest, RadiosRunTheCmdCommands) {
    nanoseam::radios::resetRadios();
    EXPECT_TRUE(ran("cmd wifi set-wifi-enabled disabled 2>/dev/null"));
    EXPECT_TRUE(ran("cmd bluetooth_manager disable 2>/dev/null"));
    EXPECT_TRUE(ran("cmd wifi set-wifi-enabled enabled 2>/dev/null"));
    EXPECT_TRUE(ran("cmd bluetooth_manager enable 2>/dev/null"));
    const std::string l = log();
    EXPECT_LT(l.find("bluetooth_manager disable"), l.find("set-wifi-enabled enabled"));   // off, then on
    nanoseam::radios::setAirplaneMode(true);
    nanoseam::radios::setAirplaneMode(false);
    EXPECT_TRUE(ran("cmd connectivity airplane-mode enable 2>/dev/null"));
    EXPECT_TRUE(ran("cmd connectivity airplane-mode disable 2>/dev/null"));
    EXPECT_EQ(shells(), 6u);
}

TEST_F(FirmwareSysTest, ClockRunsTheAndroidCommands) {
    nanoseam::sysclock::setTimeManually(1767225600000LL);
    EXPECT_TRUE(ran("settings put global auto_time 0 2>/dev/null"));
    EXPECT_TRUE(ran("cmd alarm set-time 1767225600000 2>/dev/null"));
    nanoseam::sysclock::setTimeManually(0);   // nothing
    EXPECT_EQ(shells(), 2u);

    nanoseam::sysclock::setTimeZoneManually("Etc/GMT-1");
    EXPECT_TRUE(ran("settings put global auto_time_zone 0 2>/dev/null"));
    EXPECT_TRUE(ran("cmd alarm set-timezone 'Etc/GMT-1' 2>/dev/null"));
    nanoseam::sysclock::setAutoTimeZone("Europe/London");
    EXPECT_TRUE(ran("settings put global auto_time_zone 1 2>/dev/null"));
    EXPECT_TRUE(ran("cmd alarm set-timezone 'Europe/London' 2>/dev/null"));
    nanoseam::sysclock::setAutoTimeZone("");   // only the automatic zone
    EXPECT_EQ(shells(), 7u);
    nanoseam::sysclock::setTimeZone("Europe/Berlin");
    EXPECT_TRUE(ran("setprop persist.sys.timezone 'Europe/Berlin'"));
}

// The zone's name comes from a file or a stored setting: it stays one word.
TEST_F(FirmwareSysTest, AZoneNameNeverRunsAsACommand) {
    nanoseam::sysclock::setTimeZoneManually("UTC; reboot");
    EXPECT_TRUE(ran("cmd alarm set-timezone 'UTC; reboot' 2>/dev/null"));
    nanoseam::sysclock::setAutoTimeZone("$(reboot)");
    EXPECT_TRUE(ran("cmd alarm set-timezone '$(reboot)' 2>/dev/null"));
    nanoseam::sysclock::setTimeZone("a'b");
    EXPECT_TRUE(ran("setprop persist.sys.timezone 'a'\\''b'"));
}

TEST_F(FirmwareSysTest, SetFromInternetSetsTheClockFromTheDateHeader) {
    shell::Rule date;
    date.match = "curl -sI --max-time 8 http://example.com 2>/dev/null | grep -i '^date:'";
    date.exact = true;
    date.out = "date: Thu, 04 Jun 2026 13:57:10 GMT\r\n";
    shell::setRules({date}, 0);
    EXPECT_TRUE(nanoseam::sysclock::setFromInternet());
    EXPECT_TRUE(ran("settings put global auto_time 1 2>/dev/null"));
    EXPECT_TRUE(ran(date.match, "popen"));
    EXPECT_TRUE(ran("cmd alarm set-time 1780581430000 2>/dev/null"));
}

TEST_F(FirmwareSysTest, SetFromInternetWithoutADateHeader) {
    shell::Rule none;
    none.match = "curl ";
    none.out = "";
    shell::setRules({none}, 0);
    EXPECT_FALSE(nanoseam::sysclock::setFromInternet());
    EXPECT_EQ(log().find("cmd alarm set-time"), std::string::npos);
}

// UsbTransfer (CU-W40-D8-2): on the firmware Nano sets the gadget up itself, as before (usbModeTick),
// and ensureOn runs nothing.
TEST_F(FirmwareSysTest, UsbTransferIsNanosOwn) {
    EXPECT_TRUE(nanoseam::usbtransfer::nanoSetsGadget());
    EXPECT_EQ(nanoseam::usbtransfer::responderPid(), 0);   // Nano finds Android's MTP host itself
    nanoseam::usbtransfer::ensureOn();
    EXPECT_EQ(log().find("gammaos-net"), std::string::npos);
}

}  // namespace
