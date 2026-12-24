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

// The host's system seams (SEAM-SYS; platform/host/FakeSys.h): what they record, their
// {"ev":"sys"} events, and that they run no command.

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "headless_test_util.h"
#include "platform/host/FakeSys.h"
#include "platform/host/HostControl.h"
#include "platform/seams/Clock.h"
#include "platform/seams/FactoryReset.h"
#include "platform/seams/PerfMode.h"
#include "platform/seams/Radios.h"
#include "platform/seams/SystemLocale.h"
#include "platform/seams/UsbTransfer.h"

using namespace nanohost;
using headless_test::TmpDir;

TEST(FakeSys, RecordsEveryCall) {
    TmpDir dir;
    resetForTest();
    clearSysRecord();
    const std::string events = dir / "events.jsonl";
    ASSERT_TRUE(openEvents(events));

    nanoseam::perf::applyMode(nanoseam::perf::Mode::Powersave);
    nanoseam::perf::applyModeAndWait(nanoseam::perf::Mode::Max);
    EXPECT_TRUE(nanoseam::factoryreset::restoreDefaultsErases());
    nanoseam::factoryreset::request();
    nanoseam::radios::resetRadios();
    nanoseam::radios::setAirplaneMode(true);
    nanoseam::radios::setAirplaneMode(false);
    nanoseam::sysclock::setTimeManually(1767225600000LL);
    nanoseam::sysclock::setTimeManually(0);   // not recorded: nothing would happen
    EXPECT_TRUE(nanoseam::sysclock::setFromInternet());
    setFakeInternetTime(false);
    EXPECT_FALSE(nanoseam::sysclock::setFromInternet());
    setFakeInternetTime(true);
    nanoseam::sysclock::setTimeZoneManually("Etc/GMT-1");
    nanoseam::sysclock::setAutoTimeZone("");
    nanoseam::sysclock::setTimeZone("Europe/Berlin");
    EXPECT_FALSE(nanoseam::usbtransfer::nanoSetsGadget());   // no gadget on the host, as Linux
    EXPECT_EQ(nanoseam::usbtransfer::responderPid(), 0);     // and no responder
    nanoseam::usbtransfer::ensureOn();
    nanoseam::syslocale::languagePicked("de-DE");

    const std::vector<std::string> want = {
        "perf powersave", "perf max wait", "factory-reset", "radios reset", "airplane on", "airplane off",
        "time set 1767225600000", "time sync", "time sync", "zone manual Etc/GMT-1", "zone auto ",
        "zone Europe/Berlin", "usb transfer on", "language de-DE",
    };
    EXPECT_EQ(sysRecord(), want);
    const std::string text = headless_test::readFile(events);
    EXPECT_NE(text.find("{\"ev\":\"sys\""), std::string::npos);
    EXPECT_NE(text.find("\"call\":\"airplane on\""), std::string::npos);
    EXPECT_EQ(text.find("\"ev\":\"shell\""), std::string::npos);
    clearSysRecord();
    EXPECT_TRUE(sysRecord().empty());
    resetForTest();
}
