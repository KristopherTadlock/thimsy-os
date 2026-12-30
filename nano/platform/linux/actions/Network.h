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

// The Linux platform's nanoplat::Network (docs/linux/IMPLEMENTATION.md B.6, G7-net).
//
// Wi-Fi: wpa_supplicant's control socket (WpaCtrl.h), the first interface socket in D30net's
// /run/wpa_supplicant. No socket means wpa_supplicant is not running: the radio is off.
// - The state: STATUS (wpa_state, ssid, id, ip_address, address), SIGNAL_POLL's RSSI for the bars.
// - The lists: LIST_NETWORKS (and GET_NETWORK <id> key_mgmt for each saved network's security),
//   SCAN_RESULTS, and BSS RANGE=<id>- when that reply is full (4096 bytes, about 60 access points);
//   their SSIDs are wpa_supplicant's printf-escaped text (decodeWpaText). SCAN asks for a fresh scan.
// - Connecting a saved network: SELECT_NETWORK <id>, waiting for STATUS to show it COMPLETED, then
//   ENABLE_NETWORK all (SELECT_NETWORK disables the others) and SAVE_CONFIG. The wait ends early when
//   the network is forgotten (GET_NETWORK <id> fails).
// - Joining: the saved network with that SSID, else ADD_NETWORK; SET_NETWORK ssid (as hex), key_mgmt
//   and the key (psk, sae_password or wep_key0, quoted); SELECT_NETWORK; the wait (and one retry
//   when the key was not refused); ENABLE_NETWORK all and SAVE_CONFIG. A key is never logged.
//   A network the last scan does not name, or known to hide its name, gets scan_ssid 1: it answers only
//   a scan that asks for it.
// - A wrong password: the network is [TEMP-DISABLED] in LIST_NETWORKS (wpa_supplicant's response to
//   an authentication failure; it does not say which).
// - The addresses: STATUS's ip_address and address (else /sys/class/net/<if>/address); the default
//   gateway from /proc/net/route; the DNS servers from /etc/resolv.conf (Wi-Fi's own from
//   /run/thimsy/net/resolv.wifi while a cable is in: wired-action).
// - The wired network (wiredAddresses; CU-FIRST-BOOT-11): eth0 to eth9 with a default route, which
//   thimsy-session's Wired module gives and takes away. It goes before Wi-Fi, as its route does: the
//   Internet Connection Test and System Information's IP address are the wired network's while it is up.
// - "Validated" (the Internet Connection Test, wifiLink; NET-WIFI, CU-NET-WIFI-6): an address and a
//   probe that passed, Android's own: the name connectivitycheck.gstatic.com resolved, then a plain
//   HTTP GET of /generate_204 answered 204 (or 200 with an empty body), straight to the server, not
//   through the proxy. The probe runs on a thread of its own, at most one at a time, bounded by
//   probeTimeoutMs once the name is resolved; wifiLink returns the last result for the address at
//   once and starts a new probe when that result is older than probeCacheMs. Nothing is sent while
//   no one asks (the wizard's test and the Settings test are the only callers).
// - The Internet Connection wizard's advanced settings (joinWithConfig, the WifiConfig seam's Linux
//   side; CU-NET-WIFI-1 to 4): saved for the SSID in netConfDir/<hex of the SSID>.conf, the network
//   joined with its id_str set to that hex, then, when it is connected, the action script run once
//   (wpa-action IFACE APPLY ID), by the session as root (wifi:apply:IFACE:ID). wpa_cli runs the same script at each connection (D30net). A network
//   the plain join adds anew gets no id_str, and a settings file left for its SSID by a forgotten
//   network is removed, so a new network is automatic, as on Android.
//
// Bluetooth: bluetoothctl (BlueZ), run on demand through the runner (Run.h), never a shell: show
// (Powered), devices Paired (paired-devices before BlueZ 5.65) checked by info <mac> (Name, Class,
// Paired, Connected), --timeout N scan on then devices for an inquiry, --agent NoInputNoOutput pair,
// trust and connect for a pairing (after a 5 s scan when info no longer knows the device: BlueZ drops
// an unpaired device TemporaryTimeout, 30 s, after it last saw it), remove, connect, disconnect.
// The wizard's Connect and Disconnect answer when the link is really there or gone, as gammaos-net's do:
// after BlueZ's own answer info <mac> is read every half second, for 36 s at most until Connected has held
// for three looks (twelve when it was up before), and for 8 s until it is gone. Nothing here ends another
// caller's scan: each bluetoothctl is its own D-Bus client, and BlueZ scans while any client asks for it.
// The wizard's pairing (btWizPair) goes through the pairing agent, thimsy-btagent (BT-AGENT,
// linux/docs/bluetooth.md), while it runs (sys.thimsy.btagent.ready=1): Nano writes the device and
// the mode (sys.thimsy.bt.pair_cmd: "ask" for "--ask", "pin" with the PIN, "auto" for none), the
// agent pairs it on its own bus connection and takes each question to the wizard
// (sys.gammaos.bt.pair_request/pair_reply, as gammaos-net does on Android), and Nano waits for its
// result (sys.thimsy.bt.pair_result), then trusts and connects as before. When an agent does not
// take the command within 3 s, or none runs, "--ask" and a PIN fail (logged) and nothing is paired;
// only "" pairs without it.
// Accepting an inbound request (btConfirmInbound) is the agent's sys.thimsy.bt.inbound_reply; the
// discoverable window and the refusal are the BtPairing seam's (btSetDiscoverable and
// btConfirmInbound below). setBtRadio is the whole Bluetooth switch
// (actions::switchBluetooth: the key, D35bluetooth and power on|off), as the legacy screen's
// setBluetoothEnabled is, so the PS3 wizard starts and stops the daemons too. Bluetooth reads as off
// without running bluetoothctl unless the daemons are meant to run: ro.thimsy.device.bluetooth is
// true, persist.thimsy.bluetooth.enabled is 1 and the system bus's socket is there (D35bluetooth
// starts neither otherwise, and the net poll asks every few seconds). When bluetoothctl is missing,
// or two runs in a row are ended without a word (no bluetoothd: run with a command it says nothing
// while it waits for one), Bluetooth reads as unknown and bluetoothctl is not run again for 30 s, or
// until the switch is used.
//
// Every call runs on the caller's thread and is bounded: each control request by wpaReplyMs, each
// bluetoothctl by its own deadline (a few seconds; a scan its length plus 5 s; a pairing 60 s), and
// the waits for a connection by about 25 s (the Bluetooth wizard's by 36 s, on its worker thread).
// The calls the menu makes on its render or input thread
// (wifiRadioEnabled, wifiAddresses, wifiMacAndIp: one or two requests; unpairBt: bluetoothctl remove
// with a 4 s deadline) stay well under its 8 s watchdog. joinWithConfig (the WifiConfig seam) blocks
// for the join's waits (about 25 s at most), then the action script (a few seconds; 30 s at most), and
// is called only from the Internet Connection wizard's worker thread. Any thread; no state is shared but the
// Bluetooth back-off and the Internet probe's last result. The probe alone runs on a thread of its
// own (wifiLink never waits for it); destroying the Network stops it and waits for it to end.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "NanoPlatform.h"
#include "Run.h"
#include "platform/seams/WifiConfig.h"

namespace nanolinux {
namespace net {

struct Options {
    std::string root;                              // prefix for every path ("" on the device)
    std::string wpaDir = "/run/wpa_supplicant";    // D30net's ctrl_interface
    std::string wpaLocalDir = "/tmp";              // where the client binds its socket
    std::string procRoute = "/proc/net/route";
    std::string resolvConf = "/etc/resolv.conf";
    std::string sysNet = "/sys/class/net";
    std::string wifiResolv = "/run/thimsy/net/resolv.wifi";   // wpa-action's
    // An interface's IPv4 address, "" when it has none; empty: SIOCGIFADDR.
    std::function<std::string(const std::string& ifname)> ifaceAddress;
    int wpaReplyMs = 3000;                         // each control request's deadline
    // Runs bluetoothctl; empty: actions::runProgram.
    std::function<actions::RunResult(const std::vector<std::string>& argv, int timeoutMs)> run;
    // The waits between looks at a connection in progress; empty: usleep.
    std::function<void(int ms)> sleep;
    // CLOCK_MONOTONIC milliseconds, for the Bluetooth back-off, the probe's cache and the limits of
    // the waits for a connection; empty: clock_gettime.
    std::function<long long()> nowMs;
    // D35bluetooth's system bus: no socket, no bluetoothd to ask.
    std::string busSocket = "/run/dbus/system_bus_socket";
    // Reads a property ("" when unset); empty: property_get.
    std::function<std::string(const char* key)> prop;
    // Writes a property (0 when stored); empty: property_set.
    std::function<int(const char* key, const char* value)> setProp;

    // NET-WIFI. The wizard's settings, one file per SSID. wpa_cli's action script (D30net) applies
    // them; Nano asks the session for that (wifi:apply:<iface>:<id>, run as root: OA-27, W40-D14b).
    std::string netConfDir = "/storage/.config/thimsy/net";
    // The session's answer to wifi:apply and to the Bluetooth switch's bt:on|off (actions/Run.h);
    // the platform gives sysseams::asker(). Empty: nothing is applied or switched (logged).
    actions::SessionAsk ask;
    // The Internet Connection Test's probe: Android's default (AOSP NetworkMonitor's HTTP probe URL,
    // http://connectivitycheck.gstatic.com/generate_204) and its 10 s socket timeout.
    std::string probeHost = "connectivitycheck.gstatic.com";
    int probePort = 80;
    std::string probePath = "/generate_204";
    int probeTimeoutMs = 10000;   // connect, send and the answer's head, after the name is resolved
    int probeCacheMs = 5000;      // a result is given again this long before a new probe starts
    // The probe's name lookup: the host's numeric addresses (empty: not resolved); empty: getaddrinfo.
    std::function<std::vector<std::string>(const std::string& host)> resolve;
};

// wpa_supplicant's printf-escaped text (printf_encode: \\ \" \n \r \t \e \xNN, octal) as bytes.
std::string decodeWpaText(const std::string& s);

// `s` as lower-case hex ("616263" for "abc"), as SET_NETWORK takes an SSID unquoted.
std::string hexOf(const std::string& s);

// The security of a scan result's flags ("[WPA2-PSK-CCMP][ESS]"): WifiNetEntry's 0-4.
int securityOfFlags(const std::string& flags);

// The security of a saved network's key_mgmt ("WPA-PSK", "SAE", "NONE"...), WEP when key_mgmt is
// NONE and the network has a WEP key.
int securityOfKeyMgmt(const std::string& keyMgmt, bool hasWepKey);

// A dBm level as the HUD's 0-4 bars (NanoMenuNet.cpp's thresholds).
int barsOfRssi(int rssi);

std::unique_ptr<nanoplat::Network> create(Options options = Options());

// --- NET-WIFI: the wizard's advanced settings and the Internet Connection Test's probe -----------

// The settings file's text for `ip` (lines of key=value: ip, address, prefix, gateway, dns1, dns2,
// proxy, mtu; wpa-action and udhcpc.script read them), with the addresses written plainly
// ("192.168.001.010" as "192.168.1.10"). Numbers are read as the wizard's sscanf "%d" checks read
// them (blanks before, a sign). false and *why (no value of the settings) only for a static address
// that is not four numbers of 0-255, which the wizard refuses too. Any other value Linux cannot use
// is left out on its own and logged, and the join goes on (CU-NET-WIFI-2, PARITY.md PA-192): a
// subnet mask that is not a netmask gives /24; a router or DNS server that is not IPv4 is left out;
// a proxy host with other characters than a host name's gives no proxy, except "host:port" typed in
// the host field with the port field empty, which is split (a leading "http://" and a trailing "/"
// are dropped); a proxy port outside 1-65535 is left out; an MTU outside 576-9000 is automatic.
bool settingsText(const nanoseam::wificonfig::IpConfig& ip, std::string* text, std::string* why);

// A netmask's prefix length ("255.255.255.0" is 24; a bare 1-32 is taken as one); -1 when it is not
// a netmask.
int prefixOfNetmask(const std::string& mask);

// The WifiConfig seam's Linux side, on the platform's own Network (what create() returned), so the
// join holds its lock and wifiNetState reports the cause of a failure: saves the settings for `ssid`,
// joins it as joinWifi does (force), and runs the action script when it is connected. Blocks for the
// join's waits (about 25 s at most), then the action script (30 s at most): call it from a worker
// thread. false for another Network.
bool joinWithConfig(nanoplat::Network& net, const std::string& ssid, int security, const std::string& key,
                    const nanoseam::wificonfig::IpConfig& ip);

// One probe now, on the caller's thread (wifiLink runs it on its own): true when the answer passed.
bool probeInternet(const Options& options);

// The probe answer's head (the status line and headers): true for 204, and for 200 with
// Content-Length 0 (AOSP NetworkMonitor counts that as no portal too).
bool probeAnswerOk(const std::string& head);

// The Bluetooth pairing seam's Linux side (platform/seams/BtPairing.h, BT-AGENT). Both run on the
// caller's thread and are bounded by a few seconds; call them off the render thread.
//
// btSetDiscoverable: `seconds` 1-3600 makes the controller pairable and discoverable for that long
// (bluetoothctl pairable on, discoverable-timeout <seconds>, discoverable on); 0 ends it
// (discoverable off). False when Bluetooth is off (no bluetoothctl is run then) or a step failed.
bool btSetDiscoverable(int seconds, Options options = Options());
// btConfirmInbound: the user's answer to the registration request of `mac` that the agent put in
// sys.gammaos.bt.inbound (variant `variant`, for the log): sys.thimsy.bt.inbound_reply "<mac>
// accept" or "<mac> reject". False when `mac` is not an address or no agent runs.
bool btConfirmInbound(const std::string& mac, int variant, bool accept, Options options = Options());

}  // namespace net
}  // namespace nanolinux
