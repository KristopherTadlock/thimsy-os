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

// System Update's rules that need no device (NanoMenuOta.cpp, platform/firmware/Updater.cpp): which
// files its browser lists, and when Android's flasher counts as gone.
#pragma once

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace nanoota {

struct UpdateFile {
    std::string path, name;
    uint64_t size = 0;
    int64_t mtime = 0;
};

// Whether a file of this name is offered: the platform's ending, and not hidden. A Mac leaves a small
// "._<name>" beside every file it copies to a card, and the newest file is listed first.
inline bool offered(const std::string& name, const std::string& suffix) {
    return name.size() > suffix.size() && name[0] != '.' &&
           name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// The list as it is shown: newest first, and of files with the same name and size (one package copied to
// two places) the newest only.
inline std::vector<UpdateFile> listed(std::vector<UpdateFile> found) {
    std::stable_sort(found.begin(), found.end(),
                     [](const UpdateFile& a, const UpdateFile& b) { return a.mtime > b.mtime; });
    std::vector<UpdateFile> out;
    std::set<std::pair<std::string, uint64_t>> seen;
    for (UpdateFile& f : found) {
        if (seen.emplace(f.name, f.size).second) out.push_back(std::move(f));
    }
    return out;
}

// Android's flasher prepares itself while Nano shows "Preparing update", a screen with no buttons that
// keeps the device awake, and says so when it is ready. One that ended first never does. Its service not
// running is not enough by itself (init needs a moment to start it): it counts as gone once it has not run
// and its percentage has not moved for kGoneMs.
class FlasherWatch {
 public:
    static constexpr int64_t kGoneMs = 60000;

    void start(int64_t nowMs) {
        mAliveMs = nowMs;
        mPercent = 0;
        mSeen = false;
    }
    // One look: true when the flasher is gone.
    bool gone(bool running, int percent, int64_t nowMs) {
        if (running || percent != mPercent) {
            mAliveMs = nowMs;
            mPercent = percent;
            mSeen = true;
        }
        return nowMs - mAliveMs > kGoneMs;
    }
    bool seen() const { return mSeen; }   // it did start

 private:
    int64_t mAliveMs = 0;
    int mPercent = 0;
    bool mSeen = false;
};

}  // namespace nanoota
