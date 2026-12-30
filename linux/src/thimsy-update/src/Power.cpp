// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Power.h"

#include <dirent.h>
#include <stdlib.h>

#include "Text.h"

namespace thimsy {
namespace update {

PowerState readPower(const std::string& root) {
    PowerState p;
    const std::string dir = root + "/sys/class/power_supply";
    DIR* d = opendir(dir.c_str());
    if (!d) return p;
    while (const struct dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        const std::string at = dir + "/" + e->d_name + "/";
        auto line = [&](const char* name) { return firstLine(readSmall(at + name)); };
        const std::string type = line("type");
        if (type == "Battery") {
            if (line("scope") == "Device") continue;
            const std::string capacity = line("capacity"), status = line("status");
            if (!capacity.empty()) p.percent = atoi(capacity.c_str());
            if (status == "Charging" || status == "Full") p.charger = true;
        } else if (!type.empty() && line("online") == "1") {
            p.charger = true;
        }
    }
    closedir(d);
    return p;
}

}  // namespace update
}  // namespace thimsy
