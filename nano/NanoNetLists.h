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

}  // namespace nanonet
}  // namespace android
