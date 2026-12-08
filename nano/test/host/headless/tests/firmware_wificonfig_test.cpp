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

// The firmware's WifiConfig (NET-WIFI: platform/firmware/WifiConfig.cpp): the gammaos-net wifi
// configure command NanoMenuSettings.cpp's connectWithWizardSettings built before the seam, word for
// word, with its 30 s limit. runCmd is NanoMenuSettings.cpp's; here it only records the command, and
// shellQuote is NanoLaunch.cpp's, the same rule as NanoMenuSettings.cpp's copy.

#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "NanoLaunch.h"
#include "platform/seams/WifiConfig.h"

namespace android {

std::vector<std::pair<std::string, int>> gRan;

std::string runCmd(const std::string& cmdline, int timeoutSecs) {
    gRan.emplace_back(cmdline, timeoutSecs);
    return std::string();
}

std::string shellQuote(const std::string& s) { return nanolaunch::shellQuote(s); }

}  // namespace android

namespace {

using nanoseam::wificonfig::IpConfig;
using nanoseam::wificonfig::joinWifiWithConfig;

// The command one call ran ("" when it ran none or more than one).
std::string ranFor(const std::string& ssid, int security, const std::string& key, const IpConfig& ip) {
    android::gRan.clear();
    EXPECT_TRUE(joinWifiWithConfig(ssid, security, key, ip));
    if (android::gRan.size() != 1) return std::string();
    EXPECT_EQ(android::gRan[0].second, 30);
    return android::gRan[0].first;
}

IpConfig everything() {
    IpConfig ip;
    ip.staticIp = true;
    ip.address = "192.168.1.50";
    ip.subnet = "255.255.255.0";
    ip.gateway = "192.168.1.1";
    ip.manualDns = true;
    ip.dns1 = "1.1.1.1";
    ip.dns2 = "8.8.8.8";
    ip.useProxy = true;
    ip.proxyHost = "proxy.lan";
    ip.proxyPort = "3128";
    ip.manualMtu = true;
    ip.mtu = "1400";
    return ip;
}

}  // namespace

TEST(FirmwareWifiConfig, StaticAddressProxyAndMtu) {
    EXPECT_EQ(ranFor("Home", 2, "pass'word", everything()),
              "gammaos-net wifi configure 'Home' wpa2 'pass'\\''word'"
              " --ip '192.168.1.50' --subnet '255.255.255.0' --gw '192.168.1.1'"
              " --dns1 '1.1.1.1' --dns2 '8.8.8.8'"
              " --proxy-host 'proxy.lan' --proxy-port '3128' --mtu '1400'");
}

TEST(FirmwareWifiConfig, StaticTakesOnlyWhatWasGiven) {
    IpConfig ip;
    ip.staticIp = true;   // the address always goes, even empty, as before
    EXPECT_EQ(ranFor("Lab", 3, "secret12", ip), "gammaos-net wifi configure 'Lab' wpa3 'secret12' --ip ''");
    ip.address = "10.0.0.2";
    ip.dns2 = "9.9.9.9";
    EXPECT_EQ(ranFor("Lab", 1, "abcde", ip),
              "gammaos-net wifi configure 'Lab' wep 'abcde' --ip '10.0.0.2' --dns2 '9.9.9.9'");
}

TEST(FirmwareWifiConfig, ManualDnsWithAnAutomaticAddress) {
    IpConfig ip;
    ip.manualDns = true;
    ip.dns1 = "8.8.8.8";
    ip.dns2 = "8.8.4.4";
    ip.address = "10.0.0.9";   // not sent: the address is automatic
    EXPECT_EQ(ranFor("Cafe", 0, "ignored", ip),
              "gammaos-net wifi configure 'Cafe' open --dns1 '8.8.8.8' --dns2 '8.8.4.4' --dns-only 1");
    ip.dns1 = "";   // no primary server: no DNS words at all
    EXPECT_EQ(ranFor("Cafe", 4, "ignored", ip), "gammaos-net wifi configure 'Cafe' owe");
    ip.manualDns = false;
    ip.dns1 = "8.8.8.8";
    EXPECT_EQ(ranFor("Cafe", 0, "", ip), "gammaos-net wifi configure 'Cafe' open");
}

TEST(FirmwareWifiConfig, ProxyAndMtuModes) {
    IpConfig ip;
    ip.useProxy = true;
    ip.proxyHost = "proxy";
    EXPECT_EQ(ranFor("A", 2, "k1234567", ip), "gammaos-net wifi configure 'A' wpa2 'k1234567' --proxy-host 'proxy'");
    ip.proxyHost = "";   // "Use" with no address: no proxy words
    ip.manualMtu = true;
    ip.mtu = "1300";
    EXPECT_EQ(ranFor("A", 2, "k1234567", ip), "gammaos-net wifi configure 'A' wpa2 'k1234567' --mtu '1300'");
    ip.manualMtu = false;   // "Automatic" with a value left from before: not sent
    EXPECT_EQ(ranFor("A", 2, "k1234567", ip), "gammaos-net wifi configure 'A' wpa2 'k1234567'");
    EXPECT_EQ(ranFor("A", 7, "k1234567", ip), "gammaos-net wifi configure 'A' open 'k1234567'");   // unknown: open
}
