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
// platform/firmware/Updater.cpp): which files its browser lists, when Android's flasher counts as gone, what
// an Android package's files are held to while they are unpacked, and what the online check takes from its
// server's answer.
#pragma once

#include <strings.h>

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoJson.h"
#include "NanoOtaCheck.h"   // otaCompareVersions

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

// ---- Android's screen while the flasher draws (main.cpp, rescue/nano_rescue.cpp) ----

// Whether the flasher has the screen: its service runs and it said it was ready to draw
// (sys.gammaos.ota.staged). Nano gives it the screen by ending. Init starts the overlay again, which has
// to stay away: as the home it would lie over the flasher and read the same buttons while the system is
// written. A flasher that ended has the screen no longer, whatever staged still says.
inline bool flasherHasScreen(const std::string& service, bool staged) { return service == "running" && staged; }

// nano-rescue's side of it. A flasher that ends without a restart of the device leaves show_overlay up and
// the overlay away until init's next start of it, up to 5 s later: it is on its way back, not dead, so the
// CPU Quick Menu waits a little longer. One that does not come back is dead after all.
class FlasherScreen {
 public:
    static constexpr int64_t kOverlayBackMs = 10000;
    // At each look, with flasherHasScreen's answer: whether the overlay is away because of the flasher.
    bool overlayAway(bool hasScreen, int64_t nowMs) {
        if (hasScreen) {
            mSeen = true;
            mLastMs = nowMs;
        }
        return mSeen && nowMs - mLastMs <= kOverlayBackMs;
    }

 private:
    bool mSeen = false;
    int64_t mLastMs = 0;
};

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

// ---- The online check and download (off: nano::kOnlineOtaEnabled) ----

constexpr uint64_t kMaxAnswerBytes = 1u << 20;   // the server's list of builds is a few KB

// curl's arguments for one address: options, then HTTPS only (redirects too), no more than maxBytes, and the
// address behind "--", so that no address is read as an option.
inline std::vector<std::string> fetchArgs(std::vector<std::string> options, uint64_t maxBytes,
                                          const std::string& out, const std::string& url) {
    for (const std::string& a : {std::string("--proto"), std::string("=https"), std::string("--proto-redir"),
                                 std::string("=https"), std::string("--max-filesize"),
                                 std::to_string(maxBytes), std::string("-o"), out, std::string("--"), url})
        options.push_back(a);
    return options;
}

// The installed system, as the server's entries are compared with it.
struct InstalledBuild {
    std::string version, releaseType;
    int64_t date = 0;               // seconds, UTC
    bool allowDowngrade = false;
};

struct PublishedBuild {
    std::string version, filename, url;
    uint64_t size = 0;
    int64_t date = 0;
};

// A whole number above 0 that a double holds exactly; 0 for anything else.
inline int64_t positiveWhole(const android::njson::Value* v) {
    if (!v || !v->isNumber() || android::njson::nonFinite(v->num)) return 0;
    if (v->num < 1.0 || v->num > 9007199254740992.0) return 0;
    const int64_t n = (int64_t)v->num;
    return (double)n == v->num ? n : 0;
}

// Unreadable: not the server's format, or nothing to offer while an entry is broken (that is no "up to date").
enum class Answer { Unreadable, NoUpdate, Update };

// The newest entry of {"response":[...]} that this device may install: of the same release type, not an older
// version, and built later than the installed system (unless downgrading is allowed).
inline Answer newestBuild(const std::string& body, const InstalledBuild& now, PublishedBuild* out) {
    android::njson::Value root;
    if (body.size() > kMaxAnswerBytes || !android::njson::parse(body, &root, 65536)) return Answer::Unreadable;
    const android::njson::Value* list = root.find("response");
    if (!list || !list->isArray()) return Answer::Unreadable;
    bool found = false, broken = false;
    for (const android::njson::Value& e : list->arr) {
        PublishedBuild b;
        b.version = e.getString("version");
        b.filename = e.getString("filename");
        b.url = e.getString("url");
        b.size = (uint64_t)positiveWhole(e.find("size"));
        b.date = positiveWhole(e.find("datetime"));
        const std::string type = e.getString("romtype");
        if (b.version.empty() || b.filename.empty() || b.size == 0 || b.date == 0 || type.empty() ||
            strncasecmp(b.url.c_str(), "https://", 8) != 0) {
            broken = true;
            continue;
        }
        if (strcasecmp(type.c_str(), now.releaseType.c_str()) != 0) continue;
        if (nano::otaCompareVersions(b.version, now.version) < 0) continue;
        if (!now.allowDowngrade && b.date <= now.date) continue;
        if (found && b.date <= out->date) continue;
        found = true;
        *out = std::move(b);
    }
    return found ? Answer::Update : broken ? Answer::Unreadable : Answer::NoUpdate;
}

}  // namespace nanoota
