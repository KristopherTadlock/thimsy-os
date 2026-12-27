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

// The Linux platform's nanoplat::SystemActions (docs/linux/IMPLEMENTATION.md B.6, G7-power):
//
// - setWifiEnabled: persist.thimsy.wifi.enabled (1 or 0), which D30net reads at boot, then the
//   session request `wifi:on` or `wifi:off`, for which thimsy-session runs `D30net start` or `stop`
//   as root (wpa_supplicant on the first wlan interface, with its control socket in
//   /run/wpa_supplicant, and udhcpc). Nano does not start daemons itself: it will run as user nano
//   (OA-27, OA-30; W40-D14b). After an `on` that failed the key stays 1, and the next `on` asks for
//   `wifi:off` first: a start cut short may have left wpa_supplicant running, which a second start
//   fails on.
// - forgetWifiNetwork: REMOVE_NETWORK <id> and SAVE_CONFIG on wpa_supplicant's control socket
//   (WpaCtrl.h); the id is wpa_supplicant's own network id. Once saved, the Internet Connection
//   wizard's settings for its SSID (netConfDir/<hex SSID>.conf) are removed, unless another saved
//   network has the same SSID, as Android drops a network's IP settings with it (W40-D15b).
// - setBluetoothEnabled: persist.thimsy.bluetooth.enabled (1 or 0), which D35bluetooth reads at
//   boot; on: the session request `bt:on` (the session runs `D35bluetooth start`: D-Bus and
//   bluetoothd, only on a device whose device.json has "bluetooth": true and with a controller),
//   then `bluetoothctl power on` (not when the request failed; tried up to 5 times 500 ms apart
//   while it fails at once, as bluetoothd may not have registered the controller yet); off:
//   `bluetoothctl power off`, then `bt:off`. When the session answers that the device has no
//   Bluetooth (error:none: the script's status 3, or no D35bluetooth on the image), the key goes
//   back to 0. bluetoothctl talks to bluetoothd over D-Bus, which group nano may do
//   (/etc/dbus-1/system.d/thimsy-nano.conf).
//   switchBluetooth is that whole switch on the caller's thread, for Network::setBtRadio (the PS3
//   wizard's Turn On/Off, which Nano already calls on a thread of its own).
//   connectBluetooth: `bluetoothctl connect <mac>`. An image without BlueZ logs that once per call.
// - setTimeFormat: nothing. persist.gammaos.nano.clock12, which Nano wrote just before, is the
//   only clock format on Linux.
// - setTimeZone: the zone's file must exist under /usr/share/zoneinfo; then the config's localtime
//   link (/etc/localtime links to /storage/.config/thimsy/localtime, a link Nano rewrites: the root
//   is read-only) is replaced atomically, persist.sys.timezone is set (Nano reads the zone back from
//   it, as on Android), and Nano's own process follows the new zone (TZ and tzset()).
//
// The Wi-Fi, forget and Bluetooth commands take seconds, and Nano calls them from its render thread
// (a menu row's press), so they run on a worker thread of their own, one at a time in the order
// asked (Options::background); persist.thimsy.wifi.enabled and persist.thimsy.bluetooth.enabled are
// written at once. The time zone is set
// on the caller's thread: it is quick, and Nano reads the zone back right after.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "NanoPlatform.h"
#include "Run.h"

namespace nanolinux {
namespace actions {

struct Options {
    std::string root;                                  // prefix for every path ("" on the device)
    std::string configDir = "/storage/.config/thimsy";  // holds the localtime link
    std::string zoneinfo = "/usr/share/zoneinfo";
    std::string wpaDir = "/run/wpa_supplicant";        // D30net's ctrl_interface
    std::string wpaLocalDir = "/tmp";                  // where this client binds its socket
    // NET-WIFI's settings per SSID (actions/Network.h's netConfDir): a forgotten network's go too.
    std::string netConfDir = "/storage/.config/thimsy/net";
    // The session's answer to wifi:on|off and bt:on|off (Run.h); the platform gives
    // sysseams::asker(). Empty: no session to ask, so the radios' daemons are not switched (logged).
    SessionAsk ask;
    // Runs a program (bluetoothctl); empty: runProgram (Run.h).
    std::function<RunResult(const std::vector<std::string>& argv, int timeoutMs)> run;
    // Makes this process follow the zone just set; empty: setenv("TZ", zone) and tzset().
    std::function<void(const std::string& zone)> followZone;
    // Waits between two tries of `bluetoothctl power on`; empty: nanosleep.
    std::function<void(int ms)> pause;
    // The Wi-Fi script, the forget and bluetoothctl run on the actions' own worker thread, one at a
    // time in the order asked, so the caller (Nano's render thread, for a menu press) never waits on
    // them; false runs them on the caller's thread (tests).
    bool background = true;
};

// An Olson zone id Nano may name ("Europe/London", "Etc/GMT+5"): letters, digits, '/', '_', '-',
// '+', no empty, "." or ".." component, at most 64 bytes.
bool validZoneId(const std::string& id);

// "AA:BB:CC:DD:EE:FF" (either case).
bool validMac(const std::string& mac);

// The last time this Nano turned the radio on, it did not come on (the session's error or silence, or
// no `power on`): its switch's key says 1 all the same. False again once it is switched. Settings asks,
// so that On chosen again is not taken as "already on".
inline std::atomic<bool>& radioStartFailed(bool bluetooth) {
    static std::atomic<bool> failed[2] = {};
    return failed[bluetooth ? 1 : 0];
}

// setBluetoothEnabled's switch, all of it on the caller's thread: the key, then D35bluetooth start
// and `bluetoothctl power on` (with its tries), or `power off` and bt:off. Uses the options' ask,
// run and pause.
void switchBluetooth(bool on, Options options = Options());

std::unique_ptr<nanoplat::SystemActions> create(Options options = Options());

}  // namespace actions
}  // namespace nanolinux
