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

// WifiConfig: joining a Wi-Fi network with the Internet Connection wizard's advanced settings
// (NET-WIFI; docs/linux/IMPLEMENTATION.md B.14): a static IPv4 address, manual DNS servers, an HTTP
// proxy and the MTU. The wizard's plain join (all settings automatic) stays nanoplat::Network's
// joinWifi.
//
//   firmware  gammaos-net wifi configure, built from the settings exactly as NanoMenuSettings.cpp's
//             connectWithWizardSettings built it before the seam, run through runCmd with its 30 s
//             limit. gammaos-net (system-signed) applies a WifiManager IpConfiguration (address,
//             gateway, DNS), a ProxyInfo and the MTU, then associates.
//   linux     the settings are saved for the SSID in /storage/.config/thimsy/net/<hex of the SSID>.conf
//             and the network's wpa_supplicant id_str is that hex, then the network is joined as
//             joinWifi joins it (force). wpa_cli's action script (/usr/share/thimsy/net/wpa-action,
//             started by D30net) applies the file at each connection: the static address, default
//             route and resolv.conf, or udhcpc with the manual DNS kept; the MTU; the proxy into
//             persist.thimsy.net.proxy. When the network is connected afterwards, Nano runs the
//             action script once more ("APPLY"), for a network that was already connected.
//   host      recorded (an {"ev":"wificonfig",...} event), nothing joined.
//
// Blocks for up to about 30 s on the firmware (its command's limit), and on Linux for the join's waits
// (about 25 s at most) and then the action script (a few seconds; 30 s at most): call it from a
// worker thread, never the render or input thread. Nothing here runs per frame.
#pragma once

#include <string>

namespace nanoseam {
namespace wificonfig {

// The wizard's advanced settings, as its fields hold them (NanoMenuPS3Menu.cpp checks each field:
// dotted IPv4 addresses, a port of 1-65535, an MTU of 576-9000).
struct IpConfig {
    // "IP Address Setting: Manual". address is required then; subnet (a dotted netmask), gateway,
    // dns1 and dns2 are optional ("" not given).
    bool staticIp = false;
    std::string address;
    std::string subnet;
    std::string gateway;
    // "DNS Setting: Manual" with an automatic address: the DHCP address with dns1 (and dns2) as the
    // name servers. With staticIp, dns1 and dns2 are taken whatever this says.
    bool manualDns = false;
    std::string dns1;
    std::string dns2;
    // "Proxy Server: Use": an HTTP proxy for this network. proxyPort "" leaves the port to the
    // platform (gammaos-net's default on Android; 8080 on Linux, CU-HTTP-SEAM-4).
    bool useProxy = false;
    std::string proxyHost;
    std::string proxyPort;
    // "MTU: Manual": the link's MTU, in bytes as text ("" or manualMtu false: automatic).
    bool manualMtu = false;
    std::string mtu;
};

// Saves the network `ssid` with `security` (nanoplat::WifiNetEntry's: 0 open, 1 WEP, 2 WPA/WPA2
// personal, 3 WPA3 personal, 4 OWE) and `key` (ignored for open and OWE) and the settings `ip`, and
// connects to it. false when the settings were refused before anything was changed (Linux: only a
// static address that is not an IPv4 address, which the wizard refuses too; any other value Linux
// cannot use is left out of that network's settings and logged, PARITY.md PA-174) or nothing could be
// asked (no wpa_supplicant); the firmware always answers true, as its command's outcome is not read.
bool joinWifiWithConfig(const std::string& ssid, int security, const std::string& key, const IpConfig& ip);

}  // namespace wificonfig
}  // namespace nanoseam
