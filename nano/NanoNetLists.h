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

// The Wi-Fi and Bluetooth lists Android's NanoNetBridge writes, one row a line, after "#radio=0|1":
//   ssid|bssid|rssi|security|savedNetId|connected
//   name|address|bonded|connected|cod
// The first field is a name anyone nearby can choose, "|" included, so a row is read from its end. A
// row that cannot be one (no name, no address) is left out. Entry is NanoMenu's WifiNetEntry or
// BtDevEntry.
// Below them, what `cmd wifi` prints (status, list-scan-results), for the times without the bridge and for
// a connect's outcome.
#pragma once

#include <stdlib.h>
#include <string>
#include <utility>
#include <vector>

#include "NanoWifiResult.h"  // the security numbers

namespace android {
namespace nanonet {

template <typename Entry>
struct List {
    bool haveRadio = false, radioOn = false;
    std::vector<Entry> rows;
};

// The n fields of a row, the first one taking every "|" there is too many; false with too few.
inline bool splitRow(const std::string& line, size_t n, std::vector<std::string>* out) {
    out->assign(n, std::string());
    size_t end = line.size();
    for (size_t i = n - 1; i > 0; i--) {
        const size_t bar = end == 0 ? std::string::npos : line.rfind('|', end - 1);
        if (bar == std::string::npos) return false;
        (*out)[i] = line.substr(bar + 1, end - bar - 1);
        end = bar;
    }
    (*out)[0] = line.substr(0, end);
    return true;
}

// A whole number from lo to hi, or `other` for anything else.
inline int numberOr(const std::string& s, int lo, int hi, int other) {
    if (s.empty() || s.size() > 10) return other;
    char* rest = nullptr;
    const long long v = strtoll(s.c_str(), &rest, 10);
    return *rest == '\0' && v >= lo && v <= hi ? (int)v : other;
}

// "AA:BB:CC:DD:EE:FF".
inline bool isMac(const std::string& s) {
    if (s.size() != 17) return false;
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (i % 3 == 2 ? c != ':' : !hex) return false;
    }
    return true;
}

// Calls row(line) for each row; the first "#radio=" line gives the radio's state.
template <typename Row>
inline void eachRow(const std::string& text, bool* haveRadio, bool* radioOn, Row row) {
    size_t p = 0;
    while (p < text.size()) {
        size_t eol = text.find('\n', p);
        if (eol == std::string::npos) eol = text.size();
        const std::string line = text.substr(p, eol - p);
        p = eol + 1;
        if (line.empty()) continue;
        if (line[0] == '#' && line.find('|') == std::string::npos) {
            if (!*haveRadio && line.compare(0, 7, "#radio=") == 0) {
                *haveRadio = true;
                *radioOn = line.substr(7) == "1";
            }
            continue;
        }
        row(line);
    }
}

template <typename Entry>
inline List<Entry> parseWifi(const std::string& text) {
    List<Entry> l;
    std::vector<std::string> f;
    eachRow(text, &l.haveRadio, &l.radioOn, [&](const std::string& line) {
        if (!splitRow(line, 6, &f) || f[0].empty()) return;
        Entry e{};
        e.ssid = f[0];
        e.bssid = isMac(f[1]) ? f[1] : std::string();
        e.rssi = numberOr(f[2], -200, 100, -127);
        // A security not known asks for a password: never taken for an open network.
        e.security = numberOr(f[3], 0, 4, nanowifi::kSecWpa2);
        e.savedNetId = numberOr(f[4], 0, 0x7fffffff, -1);
        e.connected = numberOr(f[5], 0, 1, 0) != 0;
        l.rows.push_back(std::move(e));
    });
    return l;
}

template <typename Entry>
inline List<Entry> parseBt(const std::string& text) {
    List<Entry> l;
    std::vector<std::string> f;
    eachRow(text, &l.haveRadio, &l.radioOn, [&](const std::string& line) {
        if (!splitRow(line, 5, &f) || !isMac(f[1])) return;
        Entry d{};
        d.name = f[0].empty() ? f[1] : f[0];
        d.address = f[1];
        d.bonded = numberOr(f[2], 0, 1, 0) != 0;
        d.connected = numberOr(f[3], 0, 1, 0) != 0;
        d.cod = numberOr(f[4], 0, 0x7fffffff, 0);
        l.rows.push_back(std::move(d));
    });
    return l;
}

// The saved profile to join or forget for the network `ssid` in range, whose access point has `security`:
// the lowest id of that kind (nanowifi::securityKind), else the lowest of the name; -1 for none. The other
// kind's profile cannot join it. NanoNetBridge.java's publishWifiList (the usual list on Android) goes by the
// kind too; it also knows the joined profile, which comes first there, and falls back to the last of the name.
template <typename Entry>
inline int savedIdFor(const std::vector<Entry>& saved, const std::string& ssid, int security) {
    int best = -1;
    bool bestFits = false;
    for (const Entry& e : saved) {
        if (e.savedNetId < 0 || e.ssid != ssid) continue;
        const bool fits = nanowifi::securityKind(e.security) == nanowifi::securityKind(security);
        if (best >= 0 && (fits == bestFits ? e.savedNetId >= best : bestFits)) continue;
        best = e.savedNetId;
        bestFits = fits;
    }
    return best;
}

// What `cmd wifi status` says:
//   Wifi is enabled                      (or: Wifi is disabled)
//   Wifi is connected to "Home"
//   WifiInfo: SSID: "Home", BSSID: ..., IP: /192.168.1.5, ..., Supplicant state: COMPLETED, ..., RSSI: -55, ...
// A network's name can hold any of these words, so it ends at its line's last ", BSSID:" and the other
// values are read after it.
struct WifiStatus {
    bool known = false, on = false;   // known: the service said whether the radio is on
    std::string ssid;                 // the joined network, "" for none
    int rssi = -127;                  // dBm, -127 when not known
    std::string ip;                   // IPv4, "" for none
};

inline WifiStatus parseWifiStatus(const std::string& text) {
    WifiStatus st;
    const size_t npos = std::string::npos;
    for (size_t p = 0, eol = 0; p < text.size() && st.ssid.empty(); p = eol + 1) {
        eol = text.find('\n', p);
        if (eol == npos) eol = text.size();
        const std::string line = text.substr(p, eol - p);
        if (line.rfind("Wifi is ", 0) == 0) {
            const bool off = line.rfind("Wifi is disabled", 0) == 0;
            if (off || line.rfind("Wifi is enabled", 0) == 0 || line.rfind("Wifi is connected to", 0) == 0) {
                st.known = true;
                st.on = !off;
            }
            continue;
        }
        size_t s = line.find("SSID: ");
        while (s != npos && s > 0 && line[s - 1] == 'B') s = line.find("SSID: ", s + 1);   // not BSSID
        const size_t e = line.rfind(", BSSID:");
        if (s == npos || e == npos || e < s + 6) continue;
        const size_t state = line.find("Supplicant state: ", e);
        if (state != npos && line.compare(state + 18, 9, "COMPLETED") != 0) continue;   // still joining
        const std::string rest = text.substr(p + e);
        size_t at = rest.find("RSSI: ");
        if (at == npos) at = rest.find("Rssi: ");
        if (at != npos) {
            const int v = atoi(rest.c_str() + at + 6);
            if (v < 0 && v > -127) st.rssi = v;
        }
        at = rest.find("IP: /");
        if (at != npos) {
            const size_t end = rest.find_first_not_of("0123456789.", at + 5);
            st.ip = rest.substr(at + 5, end == npos ? npos : end - (at + 5));
            if (st.ip == "0.0.0.0" || st.ip.find('.') == npos) st.ip.clear();
        }
        std::string name = line.substr(s + 6, e - (s + 6));
        if (name.size() >= 2 && name.front() == '"' && name.back() == '"') name = name.substr(1, name.size() - 2);
        if (name != "<unknown ssid>" && name != "<none>") st.ssid = name;
    }
    return st;
}

// `cmd wifi list-scan-results`, one access point a line:
//   BSSID              Frequency      RSSI           Age(sec)     SSID                 Flags
//   aa:bb:cc:dd:ee:ff       5180      -52            1.234        The Wireless Signal  [WPA2-PSK-CCMP][ESS]
// The first four and the last never hold a blank, the name may hold anything ("Free [WPA2] wifi"): it is
// what is left between them. A hidden network has none and is left out.
template <typename Entry>
inline std::vector<Entry> parseWifiScan(const std::string& text) {
    std::vector<Entry> out;
    const char* blanks = " \t\r";
    const size_t npos = std::string::npos;
    for (size_t p = 0, eol = 0; p < text.size(); p = eol + 1) {
        eol = text.find('\n', p);
        if (eol == npos) eol = text.size();
        std::string line = text.substr(p, eol - p);
        line.erase(line.find_last_not_of(blanks) + 1);
        std::string col[4];
        size_t i = 0;
        for (std::string& c : col) {
            const size_t from = line.find_first_not_of(blanks, i);
            i = from == npos ? npos : line.find_first_of(blanks, from);
            if (i == npos) break;
            c = line.substr(from, i - from);
        }
        if (i == npos || !isMac(col[0])) continue;   // the header, or no scan row
        const size_t name = line.find_first_not_of(blanks, i), flags = line.find_last_of(blanks) + 1;
        if (flags <= name || line[flags] != '[') continue;
        Entry e{};
        e.ssid = line.substr(name, flags - name);
        e.ssid.erase(e.ssid.find_last_not_of(blanks) + 1);
        if (e.ssid.size() >= 2 && e.ssid.front() == '"' && e.ssid.back() == '"')
            e.ssid = e.ssid.substr(1, e.ssid.size() - 2);
        if (e.ssid.empty() || e.ssid == "<unknown ssid>") continue;
        e.bssid = col[0];
        const int dbm = atoi(col[2].c_str());   // "-52", or with each antenna's: "-52(0:-54/1:-57)"
        e.rssi = dbm < 0 && dbm >= -120 ? dbm : -127;
        e.security = nanowifi::securityOfFlags(line.substr(flags));
        e.savedNetId = -1;
        e.connected = false;
        out.push_back(std::move(e));
    }
    return out;
}

}  // namespace nanonet
}  // namespace android
