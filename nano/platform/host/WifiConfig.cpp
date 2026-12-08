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

// The host's WifiConfig (platform/seams/WifiConfig.h): nothing is joined. Each call is one event,
//
//   {"ev":"wificonfig","ssid":...,"security":N,"key":true|false,"ip":"static"|"dhcp",
//    "address":...,"subnet":...,"gateway":...,"dns1":...,"dns2":...,"proxy":"host:port"|"host"|"",
//    "mtu":...}
//
// so a scenario can check what the wizard asked for. The key itself is never written: "key" says
// whether one was given. dns1 and dns2 are those the platform would use (empty with an automatic
// address and DNS), proxy and mtu likewise.

#include <string>

#include "platform/host/HostControl.h"
#include "platform/seams/WifiConfig.h"

namespace nanoseam {
namespace wificonfig {

bool joinWifiWithConfig(const std::string& ssid, int security, const std::string& key, const IpConfig& ip) {
    using nanohost::jsonQuote;
    const bool dns = ip.staticIp || ip.manualDns;
    std::string proxy;
    if (ip.useProxy && !ip.proxyHost.empty())
        proxy = ip.proxyHost + (ip.proxyPort.empty() ? std::string() : ":" + ip.proxyPort);
    std::string f = "\"ssid\":" + jsonQuote(ssid) + ",\"security\":" + std::to_string(security) +
                    ",\"key\":" + (key.empty() ? "false" : "true") +
                    ",\"ip\":" + (ip.staticIp ? "\"static\"" : "\"dhcp\"") +
                    ",\"address\":" + jsonQuote(ip.staticIp ? ip.address : std::string()) +
                    ",\"subnet\":" + jsonQuote(ip.staticIp ? ip.subnet : std::string()) +
                    ",\"gateway\":" + jsonQuote(ip.staticIp ? ip.gateway : std::string()) +
                    ",\"dns1\":" + jsonQuote(dns ? ip.dns1 : std::string()) +
                    ",\"dns2\":" + jsonQuote(dns ? ip.dns2 : std::string()) +
                    ",\"proxy\":" + jsonQuote(proxy) +
                    ",\"mtu\":" + jsonQuote(ip.manualMtu ? ip.mtu : std::string());
    nanohost::event("wificonfig", f);
    return true;
}

}  // namespace wificonfig
}  // namespace nanoseam
