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

// The Linux WifiConfig (platform/seams/WifiConfig.h; NET-WIFI, CU-NET-WIFI-1 to 4): the settings are
// saved for the SSID and applied by wpa_cli's action script; the work is actions/Network.cpp's
// joinWithConfig, on the device's paths (/storage/.config/thimsy/net, /usr/share/thimsy/net/wpa-action,
// /run/wpa_supplicant).

#include "platform/seams/WifiConfig.h"

#include <string>

#include "SysSeams.h"
#include "actions/Network.h"

namespace nanoseam {
namespace wificonfig {

bool joinWifiWithConfig(const std::string& ssid, int security, const std::string& key, const IpConfig& ip) {
    // wpa-action APPLY is root's: the session runs it (wifi:apply, OA-27, W40-D14b).
    nanolinux::net::Options o;
    o.ask = nanolinux::sysseams::asker();
    return nanolinux::net::joinWithConfig(ssid, security, key, ip, o);
}

}  // namespace wificonfig
}  // namespace nanoseam
