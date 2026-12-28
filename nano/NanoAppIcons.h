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

// The apps' icons (Applications, Pinned Apps, the Control Center's grid, Launch Target): which file an
// app's icon is, and when a picture that did not load is looked for again. NanoMenu::appIconTex loads
// and caches the textures. Pure; host-tested (NanoAppIcons_test).
#pragma once

#include <stdint.h>

#include <map>
#include <string>

namespace android {
namespace nanoappicons {

// Where Android's system server keeps each package's launcher icon.
inline std::string packageIconFile(const std::string& package) {
    return "/data/system/nano_app_icons/" + package + ".png";
}

// The icon files a platform's own Applications list names (Emulators::applications: Linux's emulator
// definitions), by package. `listed` false: the platform has no list of its own, and every package's
// icon is packageIconFile's (Android).
struct Source {
    bool listed = false;
    std::map<std::string, std::string> files;

    // The file to load for `package`; "" when it has none (nothing to look for: a placeholder).
    std::string file(const std::string& package) const {
        if (!listed) return packageIconFile(package);
        auto it = files.find(package);
        return it == files.end() ? std::string() : it->second;
    }
};

// Icons that did not load, so a view drawn every frame does not open the same missing file every frame:
// it looks again after kRetryMs (Android writes its icons a while after the first start).
class Misses {
 public:
    static constexpr int64_t kRetryMs = 2000;

    bool due(const std::string& package, int64_t nowMs) const {
        auto it = at_.find(package);
        return it == at_.end() || nowMs - it->second >= kRetryMs || nowMs < it->second;
    }
    void missed(const std::string& package, int64_t nowMs) { at_[package] = nowMs; }
    void clear() { at_.clear(); }

 private:
    std::map<std::string, int64_t> at_;
};

}  // namespace nanoappicons
}  // namespace android
