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

// The firmware's WifiConfig (platform/seams/WifiConfig.h): the gammaos-net wifi configure command
// NanoMenuSettings.cpp's connectWithWizardSettings built from the wizard's settings, word for word,
// run through that file's runCmd (its lock and the 30 s limit) and quoted by its shellQuote.

#include <string>

#include "platform/seams/WifiConfig.h"

namespace android {

std::string runCmd(const std::string& cmdline, int timeoutSecs);   // NanoMenuSettings.cpp
std::string shellQuote(const std::string& s);                       // NanoMenuSettings.cpp

}  // namespace android

namespace nanoseam {
namespace wificonfig {

bool joinWifiWithConfig(const std::string& ssid, int security, const std::string& key, const IpConfig& ip) {
    using android::shellQuote;
    const char* secTok = "open";
    switch (security) {
        case 1: secTok = "wep";  break;
        case 2: secTok = "wpa2"; break;
        case 3: secTok = "wpa3"; break;
        case 4: secTok = "owe";  break;
        default: secTok = "open"; break;
    }
    std::string cmd = "gammaos-net wifi configure "
                    + shellQuote(ssid) + " " + secTok;
    if (security != 0 && security != 4)
        cmd += " " + shellQuote(key);
    if (ip.staticIp) {
        cmd += " --ip " + shellQuote(ip.address);
        if (!ip.subnet.empty()) cmd += " --subnet " + shellQuote(ip.subnet);
        if (!ip.gateway.empty()) cmd += " --gw " + shellQuote(ip.gateway);
        if (!ip.dns1.empty()) cmd += " --dns1 " + shellQuote(ip.dns1);
        if (!ip.dns2.empty()) cmd += " --dns2 " + shellQuote(ip.dns2);
    } else if (ip.manualDns && !ip.dns1.empty()) {
        cmd += " --dns1 " + shellQuote(ip.dns1);
        if (!ip.dns2.empty()) cmd += " --dns2 " + shellQuote(ip.dns2);
        cmd += " --dns-only 1";   // DHCP address, manual DNS (re-pinned from lease)
    }
    if (ip.useProxy && !ip.proxyHost.empty()) {
        cmd += " --proxy-host " + shellQuote(ip.proxyHost);
        if (!ip.proxyPort.empty()) cmd += " --proxy-port " + shellQuote(ip.proxyPort);
    }
    if (ip.manualMtu && !ip.mtu.empty())
        cmd += " --mtu " + shellQuote(ip.mtu);
    (void)android::runCmd(cmd, 30);   // gammaos-net wifi configure: static-IP apply + associate + DHCP
    return true;
}

}  // namespace wificonfig
}  // namespace nanoseam
