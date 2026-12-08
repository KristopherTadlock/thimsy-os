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

// Linux's Syncthing folder rules (platform/seams/SyncthingPaths.h; CU-SYNCTHING-5), header-only so
// Linux's seam file and the host's share them (as StorePathsCard.h is shared).
//
// On Linux a drive is mounted at /storage/<id> with no FUSE layer over it, and internal storage is
// the real folder /storage/emulated/0 on the data partition. So the daemon is given the /storage
// path itself. The Android-shaped names that are only links on Linux are resolved to it:
// /sdcard and /storage/self/primary (the primary user's storage), /data/media/<user> and
// /mnt/user/<user>/emulated/<user> (internal storage), /mnt/media_rw/<id> (a drive). The daemon runs
// in its own mount namespace where /data and /mnt/media_rw (links into /storage/.config and /run/thimsy)
// are hidden, so a path through them would not be found.
#pragma once

#include <string>

namespace nanolinux {
namespace syncthingrules {

inline bool startsWith(const std::string& s, const char* pfx) { return s.rfind(pfx, 0) == 0; }

inline bool allDigits(const std::string& s) {
    return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos;
}

// "<root><rest>" where rest is what follows `n` characters of p ("" or "/...").
inline std::string reroot(const std::string& root, const std::string& p, size_t n) {
    return root + (n < p.size() ? p.substr(n) : std::string());
}

inline std::string canonicalFolderPath(const std::string& in) {
    std::string p;
    for (char c : in) {
        if (c != '/' || p.empty() || p.back() != '/') p += c;
    }
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    if (p == "/sdcard" || startsWith(p, "/sdcard/")) return reroot("/storage/emulated/0", p, 7);
    if (p == "/storage/self/primary" || startsWith(p, "/storage/self/primary/")) {
        return reroot("/storage/emulated/0", p, 21);
    }
    // /data/media/<user>/... is internal storage (S00base's link /data/media/0).
    if (startsWith(p, "/data/media/")) {
        const std::string rest = p.substr(12);
        const size_t sl = rest.find('/');
        const std::string user = rest.substr(0, sl);
        if (!allDigits(user)) return p;
        return "/storage/emulated/" + user + (sl == std::string::npos ? std::string() : rest.substr(sl));
    }
    // Android's vold view, /mnt/user/<user>/emulated/<user>/... .
    if (startsWith(p, "/mnt/user/")) {
        std::string rest = p.substr(10);
        const size_t e = rest.find("emulated/");
        if (e == std::string::npos) return p;
        rest = rest.substr(e + 9);
        const size_t sl = rest.find('/');
        const std::string user = rest.substr(0, sl);
        if (!allDigits(user)) return p;
        return "/storage/emulated/" + user + (sl == std::string::npos ? std::string() : rest.substr(sl));
    }
    // /mnt/media_rw/<id> links to the drive's folder /storage/<id> (the session's alias directory).
    if (startsWith(p, "/mnt/media_rw/")) {
        const std::string rest = p.substr(14);
        if (rest.empty() || rest[0] == '/') return p;
        return "/storage/" + rest;
    }
    return p;
}

// /storage/<id>[/...] where <id> is a drive: not internal storage (emulated, self), not the card's
// own thimsy/ folder, not the data partition's lost+found (/storage is its ext4 root), not a hidden
// folder (.config).
inline bool isRemovableFolderPath(const std::string& path) {
    const std::string p = canonicalFolderPath(path);
    if (!startsWith(p, "/storage/")) return false;
    const std::string rest = p.substr(9);
    const std::string vol = rest.substr(0, rest.find('/'));
    if (vol.empty() || vol[0] == '.') return false;
    return vol != "emulated" && vol != "self" && vol != "thimsy" && vol != "lost+found";
}

inline bool isSupportedFolderPath(const std::string& path) {
    const std::string p = canonicalFolderPath(path);
    if (startsWith(p, "/storage/emulated/")) {
        const std::string rest = p.substr(18);
        return allDigits(rest.substr(0, rest.find('/')));
    }
    return isRemovableFolderPath(p);
}

}  // namespace syncthingrules
}  // namespace nanolinux
