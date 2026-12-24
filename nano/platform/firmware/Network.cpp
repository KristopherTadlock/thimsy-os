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

// The firmware's nanoplat::Network (NanoPlatform.h; docs/linux/IMPLEMENTATION.md B.6, G7-net): the
// Wi-Fi and Bluetooth commands of NanoMenuSettings.cpp's screens and NanoMenuNet.cpp's poll, and the
// parsers of their output (the Wi-Fi status and scan are read by NanoNetLists.h, which has a host test).
// The parsers build the platform's entries (nanoplat::WifiNetEntry, BtDevEntry), which have NanoMenu's
// fields. The Settings commands still go through NanoMenuSettings.cpp's runCmd and runCmdUnlocked (its lock
// and its timeouts), shellQuote and nanoNetBridgeCmd, declared here; the poll's through its own
// runCmdShellout, which moved here with it.

#define LOG_TAG "GammaOSNano"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#include <unistd.h>

#include <cutils/properties.h>
#include <log/log.h>

#include "NanoNetLists.h"
#include "NanoPlatform.h"
#include "Network.h"

namespace android {

bool nanoNetBridgeCmd(const char* verb, const std::string& arg);          // NanoMenuSettings.cpp
std::string runCmd(const std::string& cmdline, int timeoutSecs = 3);        // NanoMenuSettings.cpp
std::string runCmdUnlocked(const std::string& cmdline, int timeoutSecs);    // NanoMenuSettings.cpp
std::mutex& netHelperMutex();                                               // NanoMenuSettings.cpp
std::string shellQuote(const std::string& s);                               // NanoMenuSettings.cpp

namespace {

// The poll thread's shell-outs: runCmdUnlocked with 4 s, so a hung service call can't stop the poll
// thread for good, and at most 16 KiB of its output.
std::string runCmdShellout(const char* command) {
    std::string out = runCmdUnlocked(command, 4);
    if (out.size() > 16 * 1024) out.resize(16 * 1024);
    return out;
}

// Parse `cmd wifi list-networks` tabular output.
// Typical line:
//    Network Id  SSID                            Security type
//     0          MyHomeWiFi                      WPA2_PSK
std::vector<nanoplat::WifiNetEntry> parseSavedNetworks(
        const std::string& text) {
    std::vector<nanoplat::WifiNetEntry> out;
    size_t p = 0;
    bool skippedHeader = false;
    while (p < text.size()) {
        size_t eol = text.find('\n', p);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(p, eol - p);
        p = eol + 1;
        // Strip trailing \r
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        if (line.empty()) continue;
        // Skip the "Network Id" header line.
        if (!skippedHeader) {
            if (line.find("Network Id") != std::string::npos
                    || line.find("No networks") != std::string::npos) {
                skippedHeader = true;
                continue;
            }
            skippedHeader = true;
        }
        // Try to read an integer id at the start.
        size_t i = 0;
        while (i < line.size() && isspace((unsigned char)line[i])) i++;
        if (i >= line.size() || !isdigit((unsigned char)line[i])) continue;
        int id = atoi(line.c_str() + i);
        while (i < line.size() && !isspace((unsigned char)line[i])) i++;
        while (i < line.size() && isspace((unsigned char)line[i])) i++;
        if (i >= line.size()) continue;
        // SSID can contain spaces; consume up to the last run of
        // non-space characters for the Security column.
        size_t secEnd = line.size();
        while (secEnd > 0 && !isspace((unsigned char)line[secEnd - 1])) secEnd--;
        // Now secEnd is the start of the security token.
        size_t secStart = secEnd;
        while (secEnd < line.size() && !isspace((unsigned char)line[secEnd])) secEnd++;
        std::string secTok = line.substr(secStart, secEnd - secStart);
        // SSID spans from i up to secStart with trailing spaces trimmed.
        size_t ssidEnd = secStart;
        while (ssidEnd > i && isspace((unsigned char)line[ssidEnd - 1])) ssidEnd--;
        std::string ssid = line.substr(i, ssidEnd - i);
        if (ssid.empty()) continue;

        nanoplat::WifiNetEntry e{};
        e.ssid = ssid;
        e.savedNetId = id;
        e.rssi = -127;
        e.security = nanowifi::securityOfFlags(secTok);
        e.connected = false;
        out.push_back(std::move(e));
    }
    return out;
}

// Parse `gammaos-net bt list-bonded` output. TSV lines:
//    AA:BB:CC:DD:EE:FF<TAB>Device Name<TAB>ClassOfDevice<TAB>Connected
// The Connected column is "1" if the ACL link is live (reflected via
// BluetoothDevice.isConnected()), "0" otherwise. Older output without
// the 4th column is accepted for forward-compat; connected defaults
// to false in that case. A device chooses its own name, so a line may be the rest of a name with a
// line break in it: only a whole address starts a device.
std::vector<nanoplat::BtDevEntry> parseBondedDevices(const std::string& text) {
    std::vector<nanoplat::BtDevEntry> out;
    size_t p = 0;
    while (p < text.size()) {
        size_t eol = text.find('\n', p);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(p, eol - p);
        p = eol + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        if (line.empty()) continue;
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos || !nanonet::isMac(line.substr(0, t1))) continue;
        nanoplat::BtDevEntry d{};
        d.address = line.substr(0, t1);
        size_t t2 = line.find('\t', t1 + 1);
        size_t t3 = (t2 == std::string::npos) ? std::string::npos
                                              : line.find('\t', t2 + 1);
        if (t2 == std::string::npos) {
            d.name = line.substr(t1 + 1);
        } else {
            d.name = line.substr(t1 + 1, t2 - t1 - 1);
        }
        if (d.name.empty()) d.name = d.address;
        d.bonded = true;
        d.connected = false;
        // 3rd column = class-of-device, 4th = connected.
        if (t2 != std::string::npos) {
            const char* cp = line.c_str() + t2 + 1;
            char* ce = nullptr; long c = strtol(cp, &ce, 10);
            if (ce != cp) d.cod = (int)c;
        }
        if (t3 != std::string::npos) {
            const char* startp = line.c_str() + t3 + 1;
            char* endp = nullptr;
            long v = strtol(startp, &endp, 10);
            d.connected = (endp != startp) && v == 1;
        }
        out.push_back(std::move(d));
    }
    return out;
}

// Parse `gammaos-net bt scan` output. TSV lines:
//    AA:BB:CC:DD:EE:FF<TAB>Name<TAB>RSSI<TAB>ClassOfDevice<TAB>BondState
// BondState is the android.bluetooth BOND_* int: 10=NONE, 11=BONDING, 12=BONDED.
std::vector<nanoplat::BtDevEntry> parseBtScanResults(const std::string& text) {
    std::vector<nanoplat::BtDevEntry> out;
    size_t p = 0;
    while (p < text.size()) {
        size_t eol = text.find('\n', p);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(p, eol - p);
        p = eol + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos || !nanonet::isMac(line.substr(0, t1))) continue;
        size_t t2 = line.find('\t', t1 + 1);
        size_t t3 = (t2 == std::string::npos) ? std::string::npos
                                              : line.find('\t', t2 + 1);
        size_t t4 = (t3 == std::string::npos) ? std::string::npos
                                              : line.find('\t', t3 + 1);
        nanoplat::BtDevEntry d{};
        d.address = line.substr(0, t1);
        d.name = (t2 == std::string::npos) ? line.substr(t1 + 1)
                                           : line.substr(t1 + 1, t2 - t1 - 1);
        if (d.name.empty()) d.name = d.address;
        // 4th column = class-of-device (between t3 and t4).
        if (t3 != std::string::npos) {
            const char* cp = line.c_str() + t3 + 1;
            char* ce = nullptr; long c = strtol(cp, &ce, 10);
            if (ce != cp) d.cod = (int)c;
        }
        int bondState = 10; // BOND_NONE
        if (t4 != std::string::npos) {
            // -fno-exceptions in AOSP builds rules out std::stoi; strtol
            // silently returns 0 on a bad field, which we remap to BOND_NONE.
            const char* startp = line.c_str() + t4 + 1;
            char* endp = nullptr;
            long v = strtol(startp, &endp, 10);
            bondState = (endp != startp) ? static_cast<int>(v) : 10;
        }
        d.bonded = (bondState == 12); // BOND_BONDED
        d.connected = false;
        out.push_back(std::move(d));
    }
    return out;
}

// Trim leading/trailing whitespace + newlines from shell output.
static std::string netTrim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r'
                       || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t')) b++;
    return s.substr(b);
}

// Parse the WIFI network's LinkProperties out of `dumpsys connectivity` for the
// default-route gateway and DNS servers. The legacy dhcp.wlan0.gateway / net.dns1
// system properties are unset on modern Android (DHCP results live in
// ConnectivityService's LinkProperties), and direct ip/ip route do not work in
// nano's domain - but dumpsys (binder) does.
static void netGwDnsFromDumpsys(std::string& gw, std::string& dns1, std::string& dns2) {
    std::string d = runCmdUnlocked("dumpsys connectivity 2>/dev/null", 3);   // wifiAddresses
    size_t at = d.find("InterfaceName: wlan0");
    if (at == std::string::npos) return;
    size_t end = d.find("}  nc{", at);
    if (end == std::string::npos) end = d.find("NetworkAgentInfo{", at + 1);
    if (end == std::string::npos) end = d.size();
    std::string b = d.substr(at, end - at);
    auto splitCsv = [](const std::string& s) {
        std::vector<std::string> out; std::string cur;
        for (char c : s) { if (c == ',') { out.push_back(cur); cur.clear(); } else cur += c; }
        if (!cur.empty()) out.push_back(cur);
        return out;
    };
    // DnsAddresses: [ 8.8.8.8,8.8.4.4 ]   (comma-joined, each may have a leading '/')
    { size_t p = b.find("DnsAddresses: [");
      if (p != std::string::npos) { p += 15; size_t e = b.find(']', p);
        std::string inside = b.substr(p, (e == std::string::npos ? b.size() : e) - p);
        int idx = 0;
        for (auto& s : splitCsv(inside)) {
            std::string t = netTrim(s);
            if (!t.empty() && t[0] == '/') t = t.substr(1);
            if (t.empty()) continue;
            if (idx == 0) dns1 = t; else { dns2 = t; break; }
            idx++;
        }
      }
    }
    // Routes: [ 0.0.0.0/0 -> 192.168.0.1 wlan0 mtu 0, ... ]
    { size_t p = b.find("Routes: [");
      if (p != std::string::npos) { p += 9; size_t e = b.find(']', p);
        std::string inside = b.substr(p, (e == std::string::npos ? b.size() : e) - p);
        const std::string v4p = "0.0.0.0/0 -> ", v6p = "::/0 -> ";
        std::string v4gw, v6gw;
        for (auto& r : splitCsv(inside)) {
            std::string t = netTrim(r);
            if (t.rfind(v4p, 0) == 0) {
                std::string g = t.substr(v4p.size());
                g = g.substr(0, g.find(' '));
                if (g != "0.0.0.0" && !g.empty()) v4gw = g;
            } else if (t.rfind(v6p, 0) == 0) {
                std::string g = t.substr(v6p.size());
                g = g.substr(0, g.find(' '));
                if (g != "::" && !g.empty()) v6gw = g;
            }
        }
        gw = !v4gw.empty() ? v4gw : v6gw;
      }
    }
}

class FirmwareNetwork : public nanoplat::Network {
 public:
    // NanoMenuNet.cpp: netPollThreadFunc()'s start.
    void autoEnableWifi() override {
        // Once, at the start: Android brings the radio back by itself, this only helps it along when
        // it is on by its own record (wifi_on), networks are saved and it is off all the same. A radio
        // the player turned off stays off over a restart, as on Linux, and in Airplane Mode too
        // (nano-144 review 52).
        if (!nanowifi::mayStartRadio(runCmdShellout("settings get global airplane_mode_on 2>/dev/null"),
                                     runCmdShellout("settings get global wifi_on 2>/dev/null"))) {
            ALOGI("Nano: Wi-Fi is turned off or Airplane Mode is on: left as it is");
            return;
        }
        if (nanonet::parseWifiStatus(runCmdShellout("cmd wifi status 2>/dev/null")).on) return;
        if (parseSavedNetworks(runCmdShellout("cmd wifi list-networks 2>/dev/null")).empty()) return;
        ALOGI("GammaOS Nano: auto-enabling Wi-Fi (saved networks present)");
        (void)runCmdShellout("cmd wifi set-wifi-enabled enabled 2>/dev/null");
    }

    // NanoMenuNet.cpp: netPollThreadFunc()'s shell fallback, when the bridge has not published.
    void pollState(WifiLevel& wifiLevel, int& wifiBars, std::string& wifiSsid, BtLevel& btLevel,
                   int& btConnected) override {
        // --- WiFi (shell fallback) --------------------------------
        const nanonet::WifiStatus st = nanonet::parseWifiStatus(runCmdShellout("cmd wifi status 2>/dev/null"));
        if (!st.known) {
            // Service missing or binder refused. Leave as Unknown.
        } else if (!st.on) {
            wifiLevel = kWifiLevel_Off;
        } else if (!st.ssid.empty()) {
            wifiLevel = kWifiLevel_Connected;
            // A mid-strength 2-bar hint when no signal was given: the connection itself is real.
            wifiBars = st.rssi > -127 ? nanowifi::barsOfRssi(st.rssi) : 2;
            wifiSsid = st.ssid;
        } else {
            wifiLevel = kWifiLevel_Disconnected;
        }

        // --- Bluetooth (shell fallback) ---------------------------
        // Read the REAL adapter state from dumpsys. `settings get global
        // bluetooth_on` is NOT reliable: `cmd bluetooth_manager enable/disable`
        // (which the radio toggle uses) does not update that setting, so it
        // stays stale. dumpsys reports the live "enabled: true/false" and is
        // also the source for the connected count, so one query covers both.
        std::string d = runCmdShellout("dumpsys bluetooth_manager 2>/dev/null");
        bool on = (d.find("enabled: true") != std::string::npos);
        if (d.empty()) {
            // No answer (the service is not up, or too slow): not "off". Leave as Unknown.
        } else if (!on) {
            btLevel = kBtLevel_Off;
        } else {
            btLevel = kBtLevel_On;
            // Count connected devices. The relevant lines look like:
            //       Connected = true
            // mapping onto audio + input + wearable profiles.
            size_t p = 0;
            while ((p = d.find("Connected = true", p)) != std::string::npos) {
                btConnected++;
                p += 16;
            }
            if (btConnected > 0) btLevel = kBtLevel_Connected;
        }
    }

    // refreshWifiList()'s shell path.
    WifiRadio wifiListRadio() override {
        // Off: list-networks and list-scan-results return nothing; the switch's row still shows.
        const nanonet::WifiStatus st = nanonet::parseWifiStatus(runCmd("cmd wifi status"));
        return {st.on, st.ssid};
    }

    WifiLists wifiLists() override {
        std::string savedText = runCmd("cmd wifi list-networks");
        std::string scanText = runCmd("cmd wifi list-scan-results");
        auto saved = parseSavedNetworks(savedText);
        auto scanned = nanonet::parseWifiScan<nanoplat::WifiNetEntry>(scanText);
        return {std::move(saved), std::move(scanned)};
    }

    // wifiScanThreadFunc().
    void startWifiScan() override {
        if (!nanoNetBridgeCmd("wifi_scan", "")) (void)runCmd("cmd wifi start-scan");
    }

    // connectToSavedWifi()'s worker.
    bool connectSavedWifi(int savedNetId) override {
        char cmd[96];
        snprintf(cmd, sizeof(cmd),
                 "gammaos-net wifi connect-saved %d", savedNetId);
        std::string result = runCmd(cmd, 30);   // association + DHCP can take >3s
        bool ok = result.find("OK") != std::string::npos;
        if (!ok) {
            ALOGW("connectToSavedWifi id=%d failed: %s",
                  savedNetId, result.c_str());
        }
        return ok;
    }

    // addAndConnectWifi(): starts the connect (nano-144 wifipw48: connect-network only starts the
    // attempt, it waits 0.5 s and says "Connection initiated" or "Connection failed"; the outcome is
    // read by NanoMenu::wifiAwaitOutcome).
    bool joinWifi(const std::string& ssid, int security, const std::string& password, bool force) override {
        // cmd wifi connect-network SSID <security> <password>
        // Accepts: open, owe, wpa2, wpa3, wep per WifiShellCommand#connectNetwork.
        const char* secTok = "open";
        switch (security) {
        case 0: secTok = "open"; break;
        case 1: secTok = "wep";  break;
        case 2: secTok = "wpa2"; break;
        case 3: secTok = "wpa3"; break;
        case 4: secTok = "owe";  break;
        }
        std::string cmdline = "cmd wifi connect-network "
                            + shellQuote(ssid) + " " + secTok;
        if (security != 0 && security != 4) {
            cmdline += " " + shellQuote(password);
        }
        // Don't tear down a working link: if we are already associated with this
        // SSID, skip the (disruptive) reconnect. connect-network re-creates the
        // profile and re-associates, which briefly drops an otherwise-good
        // connection - and the wizard runs the connectivity test right after.
        // force==true (an explicit "Change Password") always overwrites, even
        // while connected, so a deliberate key change is not silently dropped.
        std::string st = runCmd("cmd wifi status 2>/dev/null");
        if (!force && nanonet::parseWifiStatus(st).ssid == ssid) return false;
        // The line it prints never holds the key, so it is safe to log.
        std::string out = runCmd(cmdline, 30);
        ALOGI("wifi connect-network: %.100s", out.c_str());
        return out.find("Connection failed") != std::string::npos;
    }

    // wifiConnectWatch(): one poll.
    JoinCheck checkWifiJoin(const std::string& ssid) override {
        if (nanonet::parseWifiStatus(runCmd("cmd wifi status 2>/dev/null")).ssid == ssid) return JoinCheck::Connected;
        if (wifiNetState(ssid).reason == nanowifi::Fail::WrongPassword) return JoinCheck::WrongPassword;
        return JoinCheck::Pending;
    }

    // nano-144 review50: only WifiConfigManager's network list (it comes after the logs and metrics,
    // past runCmd's 256 KB on a device up for a while), and without the shared helper lock: a read
    // that the render path's helper calls must not wait behind.
    nanowifi::NetBlock wifiNetState(const std::string& ssid) override {
        return nanowifi::parseDump(
                runCmdUnlocked("dumpsys wifi 2>/dev/null | sed -n '/Configured networks Begin/,/Configured networks End/p'", 8),
                ssid);
    }

    // nano-144 review50's forget, as it was: the check and `cmd wifi forget-network` under the shared
    // helper lock, which the connect's runCmd takes too.
    bool forgetFailedJoin(int savedNetId, const std::function<bool()>& stillCurrent) override {
        if (savedNetId < 0) return false;
        char cmd[96];
        snprintf(cmd, sizeof(cmd), "cmd wifi forget-network %d 2>&1", savedNetId);
        std::lock_guard<std::mutex> lk(netHelperMutex());
        if (!stillCurrent()) return false;
        // It says "Forget successful", "Forget failed", or nothing when Android takes its time.
        const std::string out = runCmdUnlocked(cmd, 3);
        return out.find("Forget failed") == std::string::npos;
    }

    // nano-144 review50: without the shared lock (a worker's gammaos-net connect holds it for up to
    // 30 s, and this runs on the input thread: the switch froze Nano), bounded to 2 s.
    std::string wifiConnectedSsidNow() override {
        return nanonet::parseWifiStatus(runCmdUnlocked("cmd wifi status 2>/dev/null", 2)).ssid;
    }

    // nano-144 review50: a key Android refuses on this build's two paths (cmd wifi connect-network and
    // gammaos-net wifi configure both put the key in quotes, as an ASCII passphrase):
    // nanowifi::passwordRefused, and beyond it a 64-digit raw key (66 with the quotes, over Android's
    // 65) and a length Android counts in characters, not UTF-8 bytes.
    bool wifiRefusesKey(int security, const std::string& pw) override {
        if (nanowifi::passwordRefused(security, pw)) return true;
        if (security != nanowifi::kSecWpa2 && security != nanowifi::kSecWpa3) return false;
        size_t chars = 0;
        for (unsigned char c : pw) if ((c & 0xC0) != 0x80) chars++;
        return chars < (security == nanowifi::kSecWpa2 ? 8u : 1u) || chars > 63;
    }

    // This, wifiAddresses, wifiMacAndIp and wifiLink run on the menu's thread, or it waits for them:
    // without the shared lock (a connect holds it for up to 30 s), each bounded.
    bool wifiRadioEnabled() override {
        return nanonet::parseWifiStatus(runCmdUnlocked("cmd wifi status 2>/dev/null", 2)).on;
    }

    // buildNetStatusBody().
    WifiAddresses wifiAddresses(bool connected) override {
        // IP from the framework status (binder); gateway + DNS from the connectivity
        // dump's LinkProperties (the legacy dhcp.*/net.dns* props are unset). MAC via
        // sysfs. Direct ip/ip route do not work in nano (see startNetTest).
        const std::string ip = nanonet::parseWifiStatus(runCmdUnlocked("cmd wifi status 2>/dev/null", 2)).ip;
        std::string gw, dns, dns2;
        if (connected) netGwDnsFromDumpsys(gw, dns, dns2);
        std::string mac = netTrim(runCmdUnlocked("cat /sys/class/net/wlan0/address 2>/dev/null", 1));
        return {ip, gw, dns, dns2, mac};
    }

    // buildSysInfoBody().
    WifiMacAndIp wifiMacAndIp() override {
        // Wi-Fi MAC via sysfs; IPv4 from the framework status (binder), exactly like
        // buildNetStatusBody (direct ip/route do not work in nano's restricted runtime).
        std::string mac = netTrim(runCmdUnlocked("cat /sys/class/net/wlan0/address 2>/dev/null", 1));
        const std::string ip = nanonet::parseWifiStatus(runCmdUnlocked("cmd wifi status 2>/dev/null", 2)).ip;
        return {mac, ip};
    }

    // startNetTest(): one poll.
    WifiLink wifiLink() override {
        // Single source of truth that works in nano's restricted runtime: the
        // framework "cmd wifi status" (binder). Direct ip/ping do NOT work here -
        // ping needs CAP_NET_RAW (nano's init capabilities allowlist omits it) and
        // the RTNETLINK read for `ip` is unavailable to the bootanim domain, so
        // both return empty and every test row read "Failed" even when online.
        // `cmd wifi status` reports the DHCP IP and Android's own INTERNET /
        // VALIDATED capability (VALIDATED = the OS confirmed reachability + DNS).
        const std::string st = runCmdUnlocked("cmd wifi status 2>/dev/null", 2);
        return {nanonet::parseWifiStatus(st).ip, st.find("VALIDATED") != std::string::npos};
    }

    // refreshBtList()'s shell path.
    BtList btListState() override {
        // gammaos-net bt list-bonded is the same getBondedDevices() call
        // Settings uses; it works whether or not `cmd bluetooth_manager`
        // ever shipped a list-bonded-devices subcommand. We still parse
        // dumpsys once to flip the connected bit on live links, because
        // BluetoothManager has no public "is this one connected right now"
        // query for classic HID/A2DP profiles.
        //
        // Detect radio state so the toggle row reflects reality (not from
        // bluetooth_on, which can be stale: pollState). When BT is
        // off we still want the list to render with just the toggle row.
        const bool btOn = btRadioOn();
        std::string bondText = btOn ? runCmd("gammaos-net bt list-bonded", 12)
                                    : std::string();
        auto devs = parseBondedDevices(bondText);
        // Connection state now rides the 4th TSV column from gammaos-net bt
        // list-bonded (BluetoothDevice.isConnected() on the framework side).
        // The old dumpsys scrape was slow (~500 ms) and brittle.
        return {btOn, std::move(devs)};
    }

    // discoverBtDevices().
    std::vector<nanoplat::BtDevEntry> discoverBt() override {
        std::string scanText = runCmd("gammaos-net bt scan 8", 30);
        auto scanned = parseBtScanResults(scanText);
        return scanned;
    }

    // pairBtDevice()'s worker, without the bridge.
    bool pairBt(const std::string& macCopy) override {
        bool ok;
        std::string cmd = "gammaos-net bt pair " + shellQuote(macCopy);
        std::string result = runCmd(cmd.c_str(), 80);   // a BT bond takes 30s+ (SSP + profiles); never a 3s cap
        ok = result.find("OK") != std::string::npos;
        if (!ok) ALOGW("pairBtDevice %s failed: %s",
                       macCopy.c_str(), result.c_str());
        return ok;
    }

    // unpairBtDevice(), without the bridge.
    bool unpairBt(const std::string& mac) override {
        bool ok;
        std::string cmd = "gammaos-net bt unpair " + shellQuote(mac);
        std::string result = runCmd(cmd.c_str(), 20);
        ok = result.find("OK") != std::string::npos;
        if (!ok) ALOGW("unpairBtDevice %s failed: %s",
                       mac.c_str(), result.c_str());
        return ok;
    }

    // btWizRefreshBondedAsync() and btWizToggleRadioAsync(): the radio's real state.
    bool btRadioOn() override {
        std::string d = runCmd("dumpsys bluetooth_manager 2>/dev/null");
        bool on = (d.find("enabled: true") != std::string::npos);
        return on;
    }

    // The Bluetooth wizard's bonded list (gammaos-net auto-enables the adapter).
    std::vector<nanoplat::BtDevEntry> bondedBt() override {
        std::string txt = runCmd("gammaos-net bt list-bonded", 12);
        auto devs = parseBondedDevices(txt);
        return devs;
    }

    // btWizToggleRadioAsync().
    void setBtRadio(bool on) override {
        // BluetoothAdapter.enable()/disable() via the helper PERSISTS bluetooth_on,
        // so the radio stays in the requested state - unlike `cmd bluetooth_manager`
        // from nano's context, which left bluetooth_on=1 and let the service
        // reconcile the radio back on.
        if (!nanoNetBridgeCmd(on ? "bt_enable" : "bt_disable", ""))
            runCmd(on ? "gammaos-net bt radio on" : "gammaos-net bt radio off", 20);   // waits ~10s for the adapter
    }

    // btWizScanAsync(), without the bridge.
    std::vector<nanoplat::BtDevEntry> btWizScan() override {
        // Legacy one-shot inquiry (15s) via the gammaos-net helper.
        std::string txt = runCmd("gammaos-net bt scan 15", 40);
        auto devs = parseBtScanResults(txt);
        return devs;
    }

    // btWizPairAsync()'s worker.
    bool btWizPair(const std::string& a, const std::string& p) override {
        std::string cmd = "gammaos-net bt pair " + shellQuote(a);
        if (!p.empty()) cmd += " " + shellQuote(p);   // a PIN, or --ask: the UI answers what the device asks
        // A BT bond blocks for the whole SSP + profile-connect exchange (5-30s+, worst case ~75s
        // with the transport fallback). runCmd's default 3s cap SIGTERMs it mid-bond, so the pair
        // returns no "OK" and the wizard shows "could not be registered" - the exact regression the
        // fb8b541745e watchdog-bound introduced. This runs on a detached worker, so a long cap is safe.
        // --ask can wait on the user for up to a minute per prompt (a PIN typed from the manual),
        // on each transport.
        std::string r = runCmdUnlocked(cmd, p == "--ask" ? 320 : 80);
        property_set("sys.gammaos.bt_autopair", "0");   // in case the helper was stopped mid-pair
        const bool ok = r.find("OK") != std::string::npos;
        if (!ok) ALOGW("btWizPair %s failed: %s", a.c_str(), r.c_str());
        return ok;
    }

    // btWizInboundAcceptAsync()'s worker: the accept (it then waits for the bond).
    void btConfirmInbound(const std::string& a, int v) override {
        // Apply the user's accept to the pending inbound request, then wait for
        // the bond to land (the BondStateMachine patch left it pending).
        std::string cmd = "gammaos-net bt confirm " + shellQuote(a) + " accept";
        if (v == 0) cmd += " 0000";   // classic PIN inbound: default 0000
        runCmd(cmd.c_str(), 20);
    }

    // btWizConnectAsync()'s worker.
    bool btWizConnect(const std::string& a) override {
        // The helper waits until the device is really connected (about 36 s at most): without the
        // shared lock, which render-path helper calls need.
        std::string r = runCmdUnlocked("gammaos-net bt connect " + shellQuote(a), 50);
        return r.find("OK") != std::string::npos;
    }

    // btWizDisconnectAsync()'s worker.
    bool btWizDisconnect(const std::string& a) override {
        // The helper waits for the link to end (about 5 s for a classic pad, 8 s at most), so the list
        // read next no longer says connected: without the shared lock, as for connect.
        std::string r = runCmdUnlocked("gammaos-net bt disconnect " + shellQuote(a), 25);
        return r.find("OK") != std::string::npos;
    }

    // btWizUnpairAsync()'s worker.
    bool btWizUnpair(const std::string& a) override {
        std::string r = runCmd("gammaos-net bt unpair " + shellQuote(a), 20);
        return r.find("OK") != std::string::npos;
    }
};

}  // namespace
}  // namespace android

std::unique_ptr<nanoplat::Network> nanofirmware::createNetwork() {
    return std::unique_ptr<nanoplat::Network>(new android::FirmwareNetwork);
}
