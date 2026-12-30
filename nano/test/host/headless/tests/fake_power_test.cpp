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

// The host's fake power and system actions (platform/host/FakePower.h): what they record and report,
// and their {"ev":"power"} and {"ev":"action"} events.

#include <memory>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <nanocompat/nanocompat.h>

#include "headless_test_util.h"
#include "platform/host/FakePower.h"
#include "platform/host/HostControl.h"

using namespace nanohost;

TEST(FakePower, BatteryIsScripted) {
    setFakeBattery(-1, false);
    std::unique_ptr<nanoplat::Power> p = createFakePower();
    int pct = -1;
    bool charging = false;
    p->readBattery(pct, charging);
    EXPECT_EQ(pct, -1);  // none scripted: left as it was
    setFakeBattery(64, true);
    p->readBattery(pct, charging);
    EXPECT_EQ(pct, 64);
    EXPECT_TRUE(charging);
    setFakeBattery(150, false);
    p->readBattery(pct, charging);
    EXPECT_EQ(pct, 100);
    EXPECT_FALSE(charging);
    setFakeBattery(-1, false);
    EXPECT_EQ(powerRecord().batteryReads, 3);
}

// The charger reads (W37-storage): the scripted chargers and the battery.
TEST(FakePower, ChargersAreScripted) {
    setFakeBattery(-1, false);
    setFakeSupplies(false, false);
    std::unique_ptr<nanoplat::Power> p = createFakePower();
    nanoplat::Power::Supplies s = p->supplies();
    EXPECT_FALSE(s.usbOnline);
    EXPECT_FALSE(s.acOnline);
    EXPECT_FALSE(s.capacityKnown);
    EXPECT_FALSE(p->usbOnline());
    EXPECT_FALSE(p->externalPower());
    setFakeBattery(97, false);
    setFakeSupplies(true, false);
    s = p->supplies();
    EXPECT_TRUE(s.usbOnline);
    EXPECT_TRUE(s.capacityKnown);
    EXPECT_EQ(s.capacity, 97);
    EXPECT_TRUE(p->usbOnline());
    EXPECT_TRUE(p->externalPower());
    setFakeSupplies(false, false);
    setFakeBattery(50, true);
    EXPECT_TRUE(p->externalPower());   // a charging battery is outside power
    EXPECT_EQ(powerRecord().supplyReads, 7);
    setFakeBattery(-1, false);
}

TEST(FakePower, RecordsBrightnessAndActions) {
    headless_test::TmpDir dir;
    const std::string events = dir / "events.jsonl";
    ASSERT_TRUE(openEvents(events));
    std::unique_ptr<nanoplat::Power> p = createFakePower();
    EXPECT_FALSE(p->setBrightnessViaHal(200));
    EXPECT_EQ(p->savedBrightness(), -1);
    p->mirrorBrightness(128);
    EXPECT_FALSE(p->powerActionClosesGame());   // as the firmware: Nano sends the exit key and waits
    p->powerAction("shutdown");
    p->powerAction("reboot");
    PowerRecord r = powerRecord();
    EXPECT_EQ(r.halCalls, 1);
    EXPECT_EQ(r.halLevel, 200);
    EXPECT_EQ(r.mirrors, 1);
    EXPECT_EQ(r.mirrorLevel, 128);
    EXPECT_EQ(r.savedReads, 1);
    EXPECT_EQ(r.actions, (std::vector<std::string>{"shutdown", "reboot"}));
    const std::string text = headless_test::readFile(events);
    EXPECT_NE(text.find("{\"ev\":\"power\""), std::string::npos);
    EXPECT_NE(text.find("\"op\":\"mirror\",\"level\":128"), std::string::npos);
    EXPECT_NE(text.find("\"op\":\"action\",\"action\":\"shutdown\""), std::string::npos);
    // A new fake starts a new record.
    std::unique_ptr<nanoplat::Power> q = createFakePower();
    EXPECT_TRUE(powerRecord().actions.empty());
    ASSERT_TRUE(openEvents(""));
}

// The screen timeout's calls (W37-screen): recorded in order, each an event; the file transfer is
// what the test set.
TEST(FakePower, RecordsTheScreenHolds) {
    headless_test::TmpDir dir;
    const std::string events = dir / "events.jsonl";
    ASSERT_TRUE(openEvents(events));
    setFakeFileTransfer(false);
    std::unique_ptr<nanoplat::Power> p = createFakePower();
    p->setScreenHold(false, true);
    p->setScreenHold(true, true);
    p->setScreenHold(false, false);
    p->setOwnTimeout(true);
    p->setOwnTimeout(false);
    EXPECT_FALSE(p->fileTransferActive());
    setFakeFileTransfer(true);
    EXPECT_TRUE(p->fileTransferActive());
    setFakeFileTransfer(false);
    PowerRecord r = powerRecord();
    EXPECT_EQ(r.screenHolds, (std::vector<std::string>{"home 1", "overlay 1", "home 0"}));
    EXPECT_EQ(r.ownTimeouts, (std::vector<std::string>{"1", "0"}));
    EXPECT_EQ(r.transferReads, 2);
    const std::string text = headless_test::readFile(events);
    EXPECT_NE(text.find("\"op\":\"screen_hold\",\"overlay\":true,\"hold\":true"), std::string::npos);
    EXPECT_NE(text.find("\"op\":\"own_timeout\",\"own\":false"), std::string::npos);
    ASSERT_TRUE(openEvents(""));
}

TEST(FakeActions, RecordsEachCall) {
    headless_test::TmpDir dir;
    const std::string events = dir / "events.jsonl";
    ASSERT_TRUE(openEvents(events));
    std::unique_ptr<nanoplat::SystemActions> a = createFakeActions();
    a->setWifiEnabled(true);
    a->forgetWifiNetwork(3);
    a->setWifiEnabled(false);
    a->setBluetoothEnabled(true);
    a->connectBluetooth("AA:BB:CC:DD:EE:FF");
    a->setBluetoothEnabled(false);
    a->setTimeFormat(true);
    a->setTimeFormat(false);
    a->setTimeZone("Europe/London");
    EXPECT_EQ(actionsRecord(),
              (std::vector<std::string>{"wifi on", "forget 3", "wifi off", "bt on", "bt connect AA:BB:CC:DD:EE:FF",
                                        "bt off", "time 12h", "time 24h", "zone Europe/London"}));
    const std::string text = headless_test::readFile(events);
    EXPECT_NE(text.find("{\"ev\":\"action\""), std::string::npos);
    EXPECT_NE(text.find("\"call\":\"zone Europe/London\""), std::string::npos);
    std::unique_ptr<nanoplat::SystemActions> b = createFakeActions();
    EXPECT_TRUE(actionsRecord().empty());
    ASSERT_TRUE(openEvents(""));
}

namespace {

// The session's keys live in the property store: each case gets its own, as nano-headless's jail
// gives Nano one (with none, every key reads as its default and a write is refused).
class FakePowerKeys : public ::testing::Test {
 protected:
    void SetUp() override {
        nanocompat::InitOptions o;
        o.persistFile = dir / "persist.props";
        o.runDir = dir / "run";
        o.watch = false;
        std::string err;
        ASSERT_TRUE(nanocompat::init(o, &err)) << err;
    }
    headless_test::TmpDir dir;
};

}  // namespace

// Parity plan item 5: the fake follows the session's keys as Linux's does.
TEST_F(FakePowerKeys, PowerHoldAndShutdownFollowTheSessionKeys) {
    setFakePowerHoldCount(3);
    setFakeShutdownStarted(false);
    std::unique_ptr<nanoplat::Power> p = createFakePower();
    EXPECT_FALSE(p->takePowerHold());  // the first call only records the count
    EXPECT_FALSE(p->takePowerHold());
    setFakePowerHoldCount(4);
    EXPECT_TRUE(p->takePowerHold());
    EXPECT_FALSE(p->takePowerHold());
    EXPECT_EQ(powerRecord().powerHolds, 1);
    EXPECT_FALSE(p->shutdownStarted());
    setFakeShutdownStarted(true);
    EXPECT_TRUE(p->shutdownStarted());
    EXPECT_FALSE(p->shutdownRestarts());
    property_set("sys.thimsy.shutdown_restart", "1");
    EXPECT_TRUE(p->shutdownRestarts());
    setFakeShutdownStarted(false);
    EXPECT_FALSE(p->shutdownStarted());
}

// A count the session has not written yet (no key when Nano starts): its first write is a hold, and
// writing the same count again (a serial move with no new value) is not.
TEST_F(FakePowerKeys, APowerHoldCountCreatedLaterIsAHold) {
    property_set("sys.thimsy.key.power_long", "");
    std::unique_ptr<nanoplat::Power> p = createFakePower();
    const int before = powerRecord().powerHolds;
    EXPECT_FALSE(p->takePowerHold());  // records "" (no count)
    EXPECT_FALSE(p->takePowerHold());
    setFakePowerHoldCount(1);
    EXPECT_TRUE(p->takePowerHold());
    setFakePowerHoldCount(1);
    EXPECT_FALSE(p->takePowerHold());
    EXPECT_EQ(powerRecord().powerHolds, before + 1);
}
