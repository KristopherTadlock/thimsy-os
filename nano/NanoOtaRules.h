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

// System Update's rules that need no device (NanoMenuOta.cpp, NanoOtaCheck.cpp,
// platform/firmware/Updater.cpp): which files its browser lists, when Android's flasher counts as gone, and
// what an Android package's files are held to while they are unpacked.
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

// ---- Android's package, unpacked before it is confirmed (NanoOtaCheck.cpp, otaUnpackPackage) ----

// Whether an unpacked package belongs to the flasher and must be left alone by a Nano that starts: its
// service runs, or Nano has asked init to start it (the key is empty again after a restart of the device).
inline bool flasherHasPackage(const std::string& service, const std::string& prestage) {
    return service == "running" || prestage == "1";
}

// A zip member's name that stays inside the package folder.
inline bool safeMemberName(const std::string& n) {
    if (n.empty() || n[0] == '/' || n.find('\\') != std::string::npos || n.find('\0') != std::string::npos)
        return false;
    size_t i = 0;
    while (i <= n.size()) {
        size_t e = n.find('/', i);
        if (e == std::string::npos) e = n.size();
        const std::string seg = n.substr(i, e - i);
        if (seg == "..") return false;
        i = e + 1;
    }
    return true;
}

// The sizes are the zip's own word: a sum of them stops at the top instead of starting again at 0.
inline uint64_t addSizes(uint64_t a, uint64_t b) { return a > UINT64_MAX - b ? UINT64_MAX : a + b; }

inline int percentOf(uint64_t done, uint64_t total) {
    if (done >= total) return 100;
    return total > UINT64_MAX / 100 ? (int)(done / (total / 100)) : (int)(done * 100 / total);
}

// One file while it is unpacked, held to what the zip says of it. libziparchive looks at the length only
// after the last byte, and never at the checksum.
class MemberCheck {
 public:
    MemberCheck(uint64_t size, uint32_t crc) : mSize(size), mCrc(crc) {}
    // The next n bytes may be written: the file is not longer than the space check counted.
    bool take(uint64_t n) {
        if (n > mSize - mDone) return false;
        mDone += n;
        return true;
    }
    // All of it came out, and it is what was packed.
    bool whole(uint32_t crc) const { return mDone == mSize && crc == mCrc; }

 private:
    uint64_t mSize, mDone = 0;
    uint32_t mCrc;
};

}  // namespace nanoota
