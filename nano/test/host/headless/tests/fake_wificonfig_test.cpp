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

// The host's WifiConfig (NET-WIFI: platform/host/WifiConfig.cpp): one wificonfig event per call, with
// what the platform would apply and never the key itself.

#include <string>

#include <gtest/gtest.h>

#include "headless_test_util.h"
#include "platform/host/HostControl.h"
#include "platform/seams/WifiConfig.h"

using headless_test::TmpDir;

namespace {

class FakeWifiConfigTest : public ::testing::Test {
 protected:
    void SetUp() override {
        nanohost::resetForTest();
        events = dir / "events.jsonl";
        ASSERT_TRUE(nanohost::openEvents(events));
    }
    void TearDown() override { nanohost::resetForTest(); }
    std::string log() { return headless_test::readFile(events); }

    TmpDir dir;
    std::string events;
};

}  // namespace

TEST_F(FakeWifiConfigTest, StaticSettingsAreRecorded) {
    nanoseam::wificonfig::IpConfig ip;
    ip.staticIp = true;
    ip.address = "192.168.1.50";
    ip.subnet = "255.255.255.0";
    ip.gateway = "192.168.1.1";
    ip.dns1 = "1.1.1.1";
    ip.useProxy = true;
    ip.proxyHost = "proxy.lan";
    ip.proxyPort = "3128";
    ip.manualMtu = true;
    ip.mtu = "1400";
    EXPECT_TRUE(nanoseam::wificonfig::joinWifiWithConfig("Home", 2, "s3cret-key", ip));
    const std::string l = log();
    EXPECT_NE(l.find("\"ev\":\"wificonfig\""), std::string::npos) << l;
    EXPECT_NE(l.find("\"ssid\":\"Home\",\"security\":2,\"key\":true,\"ip\":\"static\",\"address\":\"192.168.1.50\","
                     "\"subnet\":\"255.255.255.0\",\"gateway\":\"192.168.1.1\",\"dns1\":\"1.1.1.1\",\"dns2\":\"\","
                     "\"proxy\":\"proxy.lan:3128\",\"mtu\":\"1400\""),
              std::string::npos) << l;
    EXPECT_EQ(l.find("s3cret"), std::string::npos);   // the key is never written
}

TEST_F(FakeWifiConfigTest, OnlyWhatTheModesTurnOn) {
    nanoseam::wificonfig::IpConfig ip;
    ip.address = "10.0.0.1";   // the address is automatic: not recorded
    ip.dns1 = "8.8.8.8";       // DNS automatic too
    ip.proxyHost = "proxy";    // "Do Not Use"
    ip.mtu = "1300";           // MTU automatic
    EXPECT_TRUE(nanoseam::wificonfig::joinWifiWithConfig("Cafe", 0, "", ip));
    const std::string l = log();
    EXPECT_NE(l.find("\"ssid\":\"Cafe\",\"security\":0,\"key\":false,\"ip\":\"dhcp\",\"address\":\"\",\"subnet\":\"\","
                     "\"gateway\":\"\",\"dns1\":\"\",\"dns2\":\"\",\"proxy\":\"\",\"mtu\":\"\""),
              std::string::npos) << l;
    ip.manualDns = true;
    EXPECT_TRUE(nanoseam::wificonfig::joinWifiWithConfig("Cafe", 0, "", ip));
    EXPECT_NE(log().find("\"dns1\":\"8.8.8.8\""), std::string::npos);
}
