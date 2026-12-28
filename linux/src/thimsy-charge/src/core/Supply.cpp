// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Supply.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

namespace thimsy {
namespace charge {

namespace {

constexpr const char* kSupplyDir = "/sys/class/power_supply";

std::string trimmed(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

bool readLine(const std::string& path, std::string* out) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    if (!std::getline(f, line) && line.empty()) return false;
    *out = trimmed(line);
    return true;
}

bool readNumber(const std::string& path, long long* out) {
    std::string t;
    if (!readLine(path, &t) || t.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const long long v = strtoll(t.c_str(), &end, 10);
    if (errno != 0 || end == t.c_str() || *end != '\0') return false;
    *out = v;
    return true;
}

int clampPercent(long long v) { return static_cast<int>(std::max<long long>(0, std::min<long long>(100, v))); }

std::vector<std::string> listDir(const std::string& dir) {
    std::vector<std::string> names;
    DIR* d = opendir(dir.c_str());
    if (!d) return names;
    while (struct dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        names.push_back(n);
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    return names;
}

}  // namespace

Reading readSupply(const std::string& root) {
    Reading r;
    bool chargerTold = false;
    const std::string base = root + kSupplyDir;
    for (const std::string& name : listDir(base)) {
        const std::string dir = base + "/" + name;
        std::string type, scope;
        readLine(dir + "/type", &type);
        if (readLine(dir + "/scope", &scope) && scope == "Device") continue;
        long long v = 0;
        if (type == "Battery") {
            if (readNumber(dir + "/present", &v) && v == 0) continue;
            if (r.batteryFound) continue;   // the first by name
            r.batteryFound = true;
            long long now = 0, full = 0;
            if (readNumber(dir + "/capacity", &v)) {
                r.percent = clampPercent(v);
            } else if (readNumber(dir + "/charge_now", &now) && readNumber(dir + "/charge_full", &full) && full > 0) {
                r.percent = clampPercent(now * 100 / full);
            } else if (readNumber(dir + "/energy_now", &now) && readNumber(dir + "/energy_full", &full) && full > 0) {
                r.percent = clampPercent(now * 100 / full);
            }
            readLine(dir + "/status", &r.status);
        } else if (!type.empty()) {
            if (readNumber(dir + "/online", &v)) {
                chargerTold = true;
                if (v != 0) r.online = true;
            }
        }
    }
    // The battery's word only where no charger gives one: RK817's driver tells of a pulled charger first
    // and reads the battery's new status after it, with no second event.
    if (!chargerTold && (r.status == "Charging" || r.status == "Full")) r.online = true;
    return r;
}

}  // namespace charge
}  // namespace thimsy
