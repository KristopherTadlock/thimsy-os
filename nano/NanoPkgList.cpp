/*
 * Copyright (C) 2026 GammaOS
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

// The per-app package lists (NanoPkgList.h): moved here from NanoMenuPS3Menu.cpp so the platforms
// read the same lists the XMB option menu writes (DUAL-PANEL-c, DECISIONS.md CU-DUAL-PANEL-8).

#include "NanoPkgList.h"

#include <cutils/properties.h>
#include <stdio.h>

#include <algorithm>

std::vector<std::string> nanoPkgListRead(const char* baseProp) {
    std::vector<std::string> out;
    auto addFrom = [&](const char* raw) {
        std::string s(raw);
        size_t start = 0;
        while (start <= s.size()) {
            size_t comma = s.find(',', start);
            size_t end = (comma == std::string::npos) ? s.size() : comma;
            std::string tok = s.substr(start, end - start);
            size_t a = tok.find_first_not_of(" \t");
            size_t b = tok.find_last_not_of(" \t");
            if (a != std::string::npos) {
                tok = tok.substr(a, b - a + 1);
                if (!tok.empty()) out.push_back(tok);
            }
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
    };
    char v[PROPERTY_VALUE_MAX];
    property_get(baseProp, v, "");
    addFrom(v);
    for (int i = 1; ; i++) {
        char key[96];
        snprintf(key, sizeof key, "%s_%d", baseProp, i);
        property_get(key, v, "");
        if (v[0] == '\0') break;   // first empty continuation ends the list (matches the framework reader)
        addFrom(v);
    }
    return out;
}

bool nanoPkgListHas(const char* baseProp, const std::string& pkg) {
    if (pkg.empty()) return false;
    for (const auto& p : nanoPkgListRead(baseProp))
        if (p == pkg) return true;
    return false;
}

void nanoPkgListSet(const char* baseProp, const std::string& pkg, bool enable) {
    if (pkg.empty()) return;
    std::vector<std::string> pkgs = nanoPkgListRead(baseProp);
    bool present = false;
    for (const auto& p : pkgs)
        if (p == pkg) { present = true; break; }
    if (enable == present) return;   // already in the desired state -> no write
    if (enable) pkgs.push_back(pkg);
    else pkgs.erase(std::remove(pkgs.begin(), pkgs.end(), pkg), pkgs.end());

    // Re-pack the list comma-joined into the base prop + _1/_2/..., keeping each value within the
    // sysprop cap (PROPERTY_VALUE_MAX counts the NUL, so 91 usable chars).
    const size_t kCap = PROPERTY_VALUE_MAX - 1;
    std::vector<std::string> chunks;
    std::string cur;
    for (const auto& p : pkgs) {
        size_t addLen = cur.empty() ? p.size() : p.size() + 1;   // +1 for the joining comma
        if (!cur.empty() && cur.size() + addLen > kCap) { chunks.push_back(cur); cur.clear(); }
        if (!cur.empty()) cur += ",";
        cur += p;
    }
    if (!cur.empty()) chunks.push_back(cur);

    property_set(baseProp, chunks.empty() ? "" : chunks[0].c_str());
    int idx = 1;
    for (; idx < (int)chunks.size(); idx++) {
        char key[96];
        snprintf(key, sizeof key, "%s_%d", baseProp, idx);
        property_set(key, chunks[idx].c_str());
    }
    // Clear any leftover continuation props left behind by a previously longer list.
    for (; ; idx++) {
        char key[96];
        snprintf(key, sizeof key, "%s_%d", baseProp, idx);
        char v[PROPERTY_VALUE_MAX];
        property_get(key, v, "");
        if (v[0] == '\0') break;
        property_set(key, "");
    }
}
