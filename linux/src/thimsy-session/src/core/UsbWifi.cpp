// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/UsbWifi.h"

#include <fnmatch.h>

#include <algorithm>
#include <sstream>

namespace thimsy {
namespace session {
namespace usbwifi {

const std::vector<std::string>& drivers() {
    static const std::vector<std::string> kDrivers = {
        // Atheros
        "ar5523", "ath9k_htc", "carl9170",
        // Broadcom
        "brcmfmac",
        // MediaTek
        "mt7601u", "mt76x0u", "mt76x2u",
        // Ralink (rt2500usb needs no firmware)
        "rt2500usb", "rt2800usb", "rt73usb",
        // Realtek (rtl8187 needs no firmware)
        "rtl8187", "rtl8192cu", "rtl8192du", "rtl8xxxu",
        "rtw88_8723du", "rtw88_8812au", "rtw88_8814au", "rtw88_8821au", "rtw88_8821cu",
        "rtw88_8822bu", "rtw88_8822cu",
        // Realtek, Wi-Fi 6 and 7 (CU-DRIVERS-3): their firmware is in the images whose kernel has them
        "rtw89_8851bu", "rtw89_8852au", "rtw89_8852bu", "rtw89_8852cu", "rtw89_8922au",
    };
    return kDrivers;
}

std::vector<Alias> parseAliases(const std::string& text) {
    std::vector<Alias> out;
    const std::vector<std::string>& known = drivers();
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.compare(0, 10, "alias usb:") != 0) continue;
        std::istringstream words(line);
        std::string word;
        Alias a;
        if (!(words >> word >> a.pattern >> a.module)) continue;
        if (std::find(known.begin(), known.end(), a.module) == known.end()) continue;
        out.push_back(a);
    }
    return out;
}

bool isUsbModalias(const std::string& s) {
    if (s.compare(0, 5, "usb:v") != 0 || s.size() > 128) return false;
    for (char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ':';
        if (!ok) return false;
    }
    return true;
}

std::vector<std::string> driversFor(const std::vector<Alias>& aliases, const std::string& modalias) {
    std::vector<std::string> out;
    if (!isUsbModalias(modalias)) return out;
    for (const Alias& a : aliases) {
        if (fnmatch(a.pattern.c_str(), modalias.c_str(), 0) != 0) continue;
        if (std::find(out.begin(), out.end(), a.module) == out.end()) out.push_back(a.module);
    }
    return out;
}

}  // namespace usbwifi
}  // namespace session
}  // namespace thimsy
