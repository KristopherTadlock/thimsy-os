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

// A network changed from open to WPA2: Android keeps both profiles under the one name, and the lower id is the
// old one's, which cannot join it any more.
TEST(NanoNetLists, TheSavedProfileFitsTheNetworksSecurity) {
    using nanowifi::kSecOpen;
    using nanowifi::kSecOwe;
    using nanowifi::kSecWep;
    using nanowifi::kSecWpa2;
    using nanowifi::kSecWpa3;
    auto row = [](const std::string& ssid, int security, int id) { return Wifi{ssid, "", -127, security, id, false}; };
    const std::vector<Wifi> saved = {row("Home", kSecOpen, 1), row("Cafe", kSecWpa2, 2), row("Home", kSecWpa2, 5)};
    EXPECT_EQ(nanonet::savedIdFor(saved, "Home", kSecWpa2), 5);
    EXPECT_EQ(nanonet::savedIdFor(saved, "Home", kSecWpa3), 5);   // WPA2 and WPA3 share a profile
    EXPECT_EQ(nanonet::savedIdFor(saved, "Home", kSecOpen), 1);
    EXPECT_EQ(nanonet::savedIdFor(saved, "Home", kSecOwe), 1);    // so do open and Enhanced Open
    EXPECT_EQ(nanonet::savedIdFor(saved, "Home", kSecWep), 1);    // none fits: the lowest, still shown as saved
    EXPECT_EQ(nanonet::savedIdFor(saved, "Cafe", kSecOpen), 2);
    EXPECT_EQ(nanonet::savedIdFor(saved, "Other", kSecOpen), -1);
    // Whatever their order; two that fit give the lowest id.
    const std::vector<Wifi> wep = {row("Home", kSecWpa3, 7), row("Home", kSecWpa2, 6), row("Home", kSecWep, 3)};
    EXPECT_EQ(nanonet::savedIdFor(wep, "Home", kSecWpa2), 6);
    EXPECT_EQ(nanonet::savedIdFor(wep, "Home", kSecWep), 3);
}

TEST(NanoNetLists, ReadsTheJoinedNetwork) {
    const auto st = nanonet::parseWifiStatus(
            "Wifi is enabled\n"
            "Wifi scanning is always available\n"
            "==== ClientModeManager instance: ConcreteClientModeManager{id=1 iface=wlan0} ====\n"
            "Wifi is connected to \"Home, upstairs\"\n"
            "WifiInfo: SSID: \"Home, upstairs\", BSSID: 02:00:00:00:00:01, MAC: 02:00:00:00:00:02, "
            "IP: /192.168.1.5, Security type: 2, Supplicant state: COMPLETED, Wi-Fi standard: 5, "
            "RSSI: -61, Link speed: 390Mbps\n");
    EXPECT_TRUE(st.known);
    EXPECT_TRUE(st.on);
    EXPECT_EQ(st.ssid, "Home, upstairs");
    EXPECT_EQ(st.rssi, -61);
    EXPECT_EQ(st.ip, "192.168.1.5");
}

TEST(NanoNetLists, NoNetworkIsNotReadAsOne) {
    // "SSID:" is in "BSSID:" too: a network without a name is not one called after its address.
    const auto unnamed = nanonet::parseWifiStatus(
            "Wifi is enabled\n"
            "WifiInfo: SSID: <unknown ssid>, BSSID: 02:00:00:00:00:01, IP: /0.0.0.0, "
            "Supplicant state: COMPLETED, RSSI: -127\n");
    EXPECT_TRUE(unnamed.on);
    EXPECT_EQ(unnamed.ssid, "");
    EXPECT_EQ(unnamed.ip, "");
    EXPECT_EQ(unnamed.rssi, -127);

    EXPECT_EQ(nanonet::parseWifiStatus("Wifi is enabled\n"
                                       "WifiInfo: SSID: \"Home\", BSSID: 02:00:00:00:00:01, "
                                       "Supplicant state: FOUR_WAY_HANDSHAKE, RSSI: -50\n").ssid, "");
    EXPECT_EQ(nanonet::parseWifiStatus("Wifi is enabled\nWifi is not connected\n").ssid, "");
}

TEST(NanoNetLists, ReadsTheRadioOnlyFromAnAnswer) {
    const auto off = nanonet::parseWifiStatus("Wifi is disabled\nWifi scanning is always available\n");
    EXPECT_TRUE(off.known);
    EXPECT_FALSE(off.on);
    EXPECT_FALSE(nanonet::parseWifiStatus("").known);
    const auto early = nanonet::parseWifiStatus("cmd: Can't find service: wifi\n");
    EXPECT_FALSE(early.known);
    EXPECT_FALSE(early.on);
}

TEST(NanoNetLists, ANetworksNameCannotPassForTheStatus) {
    const auto st = nanonet::parseWifiStatus(
            "Wifi is enabled\n"
            "Wifi is connected to \"x SSID: y, BSSID: z\"\n"
            "WifiInfo: SSID: \"Wifi is disabled, BSSID: RSSI: -9 IP: /9.9.9.9\", BSSID: 02:00:00:00:00:01, "
            "IP: /10.0.0.2, Supplicant state: COMPLETED, RSSI: -70, Link speed: 1Mbps\n");
    EXPECT_TRUE(st.on);
    EXPECT_EQ(st.ssid, "Wifi is disabled, BSSID: RSSI: -9 IP: /9.9.9.9");
    EXPECT_EQ(st.rssi, -70);
    EXPECT_EQ(st.ip, "10.0.0.2");
}

TEST(NanoNetLists, ReadsAScanWithAnyName) {
    const auto rows = nanonet::parseWifiScan<Wifi>(
            "    BSSID              Frequency      RSSI           Age(sec)     SSID                 Flags\n"
            "  02:00:00:00:00:01       5180       -52(0:-54/1:-57)    1.234    The Wireless Signal   [WPA2-PSK-CCMP][ESS]\n"
            "  02:00:00:00:00:02       2412       -70    >1000.0    Free [WPA2] wifi      [ESS]\n"
            "  02:00:00:00:00:03       2412       -70    2.000                            [WPA2-PSK-CCMP][ESS]\n"
            "  02:00:00:00:00:04       2412       12     2.000    Office                [RSN-EAP/SHA256-CCMP][ESS]\r\n"
            "No scan results\n");
    ASSERT_EQ(rows.size(), 3u);   // the third hides its name
    EXPECT_EQ(rows[0].ssid, "The Wireless Signal");
    EXPECT_EQ(rows[0].bssid, "02:00:00:00:00:01");
    EXPECT_EQ(rows[0].rssi, -52);
    EXPECT_EQ(rows[0].security, 2);
    EXPECT_EQ(rows[0].savedNetId, -1);
    EXPECT_EQ(rows[1].ssid, "Free [WPA2] wifi");   // an open network, joined by its whole name
    EXPECT_EQ(rows[1].security, 0);
    EXPECT_EQ(rows[2].ssid, "Office");
    EXPECT_EQ(rows[2].security, 2);   // a company network is never shown as open
    EXPECT_EQ(rows[2].rssi, -127);
}
