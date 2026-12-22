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

// Nano's emulator catalog as the unit tests read it: the platforms it lists, and those ES-DE has no
// system for. For the tests of the names (NanoEsdeSystemName_test.cpp) and of the themes' art under
// those names (NanoEsdeSystemArt_test.cpp, which also needs a zip reader).
#pragma once

#include "NanoJson.h"

#include <dirent.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "nano_test_util.h"

namespace nanotest {

// Catalog platforms ES-DE has no system for: themes look their art up under the platform id. Slate
// has none (it draws its default); the Thimsy build adds Colorful pictures for them.
inline const std::set<std::string> kNoEsdeSystem = {
    "advision", "apf", "atom", "cannonball", "cavestory", "chip8", "ebook", "elektor", "flashback", "idtech",
    "microvision", "moonlight", "namcops2", "pet", "pico", "quake2", "studio2", "varcade", "vc4000", "videos",
    "xcloud",
};

inline std::string dataDir() {
    const std::string fx = fixtureDir();
    return fx.substr(0, fx.size() - strlen("/test/fixtures"));
}

// The uniqueId of every platform in Nano's emulator catalog.
inline std::vector<std::string> catalogPlatforms() {
    std::vector<std::string> out;
    const std::string dir = dataDir() + "/ps3xmb/daijishou";
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    for (dirent* e = readdir(d); e; e = readdir(d)) {
        const std::string n = e->d_name;
        if (n.size() <= 5 || n.compare(n.size() - 5, 5, ".json") != 0) continue;
        std::ifstream f(dir + "/" + n);
        std::stringstream ss;
        ss << f.rdbuf();
        android::njson::Value root;
        if (!android::njson::parse(ss.str(), &root) || !root.isObject()) continue;
        const android::njson::Value* pl = root.find("platform");
        if (pl && pl->isObject() && !pl->getString("uniqueId").empty()) out.push_back(pl->getString("uniqueId"));
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace nanotest
