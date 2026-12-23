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

#include <gtest/gtest.h>

#include "NanoNetLists.h"

namespace nanonet = android::nanonet;

namespace {
// NanoMenu's WifiNetEntry and BtDevEntry.
struct Wifi {
    std::string ssid, bssid;
    int rssi, security, savedNetId;
    bool connected;
};
struct Bt {
    std::string name, address;
    bool bonded, connected;
    int cod = 0;
};
}  // namespace

TEST(NanoNetLists, ReadsNetworksAndTheRadio) {
    const auto l = nanonet::parseWifi<Wifi>(
            "#radio=1\n"
            "Home|aa:bb:cc:dd:ee:ff|-48|3|2|1\n"
            "Far away||-127|2|7|0\n");
    EXPECT_TRUE(l.haveRadio);
    EXPECT_TRUE(l.radioOn);
    ASSERT_EQ(l.rows.size(), 2u);
    EXPECT_EQ(l.rows[0].ssid, "Home");
    EXPECT_EQ(l.rows[0].bssid, "aa:bb:cc:dd:ee:ff");
    EXPECT_EQ(l.rows[0].rssi, -48);
    EXPECT_EQ(l.rows[0].security, 3);
    EXPECT_EQ(l.rows[0].savedNetId, 2);
    EXPECT_TRUE(l.rows[0].connected);
    EXPECT_EQ(l.rows[1].savedNetId, 7);
    EXPECT_FALSE(l.rows[1].connected);

    EXPECT_FALSE(nanonet::parseWifi<Wifi>("").haveRadio);
    EXPECT_FALSE(nanonet::parseWifi<Wifi>("#radio=0\n").radioOn);
}

TEST(NanoNetLists, ANetworksNameCannotPassForOtherFields) {
    // A network named "Free|aa|-40|0|3|0" is not saved network 3, and one named as Nano's on/off row
    // is only a network.
    const auto l = nanonet::parseWifi<Wifi>(
            "#radio=1\n"
            "Free|aa|-40|0|3|0|02:00:00:00:00:01|-60|2|-1|0\n"
            "x|__TOGGLE__|-1|0|-4|0|02:00:00:00:00:02|-60|0|-1|0\n"
            "y|__TOGGLE__|-1|0|-4|0\n"
            "#radio=0\n"
            "#1 fan|02:00:00:00:00:03|-60|0|-1|0\n");
    EXPECT_TRUE(l.radioOn);
    ASSERT_EQ(l.rows.size(), 4u);
    EXPECT_EQ(l.rows[0].ssid, "Free|aa|-40|0|3|0");
    EXPECT_EQ(l.rows[0].savedNetId, -1);
    EXPECT_EQ(l.rows[0].security, 2);
    EXPECT_EQ(l.rows[1].ssid, "x|__TOGGLE__|-1|0|-4|0");
    EXPECT_EQ(l.rows[1].bssid, "02:00:00:00:00:02");
    EXPECT_EQ(l.rows[2].bssid, "");
    EXPECT_EQ(l.rows[3].ssid, "#1 fan");
}

TEST(NanoNetLists, LeavesOutRowsThatAreNoneAndBoundsNumbers) {
    const auto l = nanonet::parseWifi<Wifi>(
            "#radio=1\n"
            "|02:00:00:00:00:01|-60|0|-1|0\n"          // a hidden network has no name to show
            "short|row\n"
            "Odd|02:00:00:00:00:02|99999999999|9|x|7\n");
    ASSERT_EQ(l.rows.size(), 1u);
    EXPECT_EQ(l.rows[0].ssid, "Odd");
    EXPECT_EQ(l.rows[0].rssi, -127);
    EXPECT_EQ(l.rows[0].security, 2);   // not known: asks for a password, never joined as open
    EXPECT_EQ(l.rows[0].savedNetId, -1);
    EXPECT_FALSE(l.rows[0].connected);
}

TEST(NanoNetLists, ReadsDevicesWithARealAddressOnly) {
    const auto l = nanonet::parseBt<Bt>(
            "#radio=1\n"
            "Pad|One|AA:BB:CC:DD:EE:FF|1|1|1344\n"
            "|AA:BB:CC:DD:EE:01|0|0|0\n"
            "Bad|AA:BB; reboot #|1|1|0\n");
    ASSERT_EQ(l.rows.size(), 2u);
    EXPECT_EQ(l.rows[0].name, "Pad|One");
    EXPECT_EQ(l.rows[0].address, "AA:BB:CC:DD:EE:FF");
    EXPECT_TRUE(l.rows[0].bonded);
    EXPECT_TRUE(l.rows[0].connected);
    EXPECT_EQ(l.rows[0].cod, 1344);
    EXPECT_EQ(l.rows[1].name, "AA:BB:CC:DD:EE:01");
    EXPECT_FALSE(l.rows[1].bonded);
}
