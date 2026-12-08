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

// The firmware's Syncthing paths (platform/seams/SyncthingPaths.h; SYNCTHING): what
// NanoSyncthing.cpp and NanoMenuSyncthing.cpp used before the seam, moved here unchanged. The daemon
// is external/gammaos-syncthing, started by init (syncthing.rc) as system with the media_rw groups,
// home /data/misc/syncthing; its SELinux domain covers /data/media and /mnt/media_rw only.

#include "platform/seams/SyncthingPaths.h"

#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include <private/android_filesystem_config.h>   // AID_MEDIA_RW

namespace nanoseam {
namespace syncthingpaths {

namespace {

constexpr const char kBinary[] = "/system/bin/syncthing";
constexpr const char kConfigXml[] = "/data/misc/syncthing/config.xml";   // the home syncthing.rc fixes
constexpr const char kDefaultRoot[] = "/data/media/0/Syncthing";

bool startsWith(const std::string& s, const char* pfx) { return s.rfind(pfx, 0) == 0; }

}  // namespace

// Existence only: nano is not allowed to execute the daemon's binary under SELinux, so X_OK would
// read as "not installed" on an enforcing device.
bool installed() { return access(kBinary, F_OK) == 0; }

std::string configXml() { return kConfigXml; }

std::string defaultFolderRoot() { return kDefaultRoot; }

// Syncthing names a new device after the hostname, which on Android is "localhost".
std::string factoryDeviceName() { return "localhost"; }

std::string canonicalFolderPath(const std::string& in) {
    // Collapse repeated slashes and drop a trailing one so the prefix tests below are exact.
    std::string p;
    for (char c : in) if (c != '/' || p.empty() || p.back() != '/') p += c;
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    // /sdcard and /storage/self/primary are the primary user's internal storage.
    if (p == "/sdcard" || startsWith(p, "/sdcard/")) return "/data/media/0" + p.substr(7);
    if (p == "/storage/self/primary" || startsWith(p, "/storage/self/primary/")) return "/data/media/0" + p.substr(21);
    // /storage/emulated/<user>/... and the vold view /mnt/user/<user>/emulated/<user>/... .
    static const char* kEmu[] = { "/storage/emulated/", "/mnt/user/" };
    for (const char* root : kEmu) {
        if (!startsWith(p, root)) continue;
        std::string rest = p.substr(strlen(root));
        if (root[1] == 'm') { size_t e = rest.find("emulated/"); if (e == std::string::npos) return p; rest = rest.substr(e + 9); }
        size_t sl = rest.find('/');
        std::string user = rest.substr(0, sl);
        if (user.empty() || user.find_first_not_of("0123456789") != std::string::npos) return p;
        return "/data/media/" + user + (sl == std::string::npos ? "" : rest.substr(sl));
    }
    // /storage/<volume>/... is a removable card; vold's raw mount of it is /mnt/media_rw/<volume>.
    if (startsWith(p, "/storage/")) {
        std::string rest = p.substr(9);
        size_t sl = rest.find('/');
        std::string vol = rest.substr(0, sl);
        if (!vol.empty() && vol != "emulated" && vol != "self") return "/mnt/media_rw/" + rest;
    }
    return p;
}

bool isSupportedFolderPath(const std::string& path) {
    const std::string p = canonicalFolderPath(path);
    if (startsWith(p, "/data/media/")) {
        size_t sl = p.find('/', 12);
        std::string user = p.substr(12, sl == std::string::npos ? std::string::npos : sl - 12);
        return !user.empty() && user.find_first_not_of("0123456789") == std::string::npos;
    }
    return isRemovableFolderPath(p);
}

bool isRemovableFolderPath(const std::string& path) {
    const std::string p = canonicalFolderPath(path);
    return startsWith(p, "/mnt/media_rw/") && p.size() > 14 && p[14] != '/';
}

// nano runs as root, so a plain mkdir would leave a root-owned directory the daemon (system, group
// media_rw) cannot write into; internal storage is media_rw:media_rw with the setgid bit, so match
// that. Only the missing tail is created; an existing path is left exactly as it is.
void prepareFolderDir(const std::string& path) {
    std::string cur;
    size_t pos = 0;
    while (pos < path.size()) {
        size_t next = path.find('/', pos + 1);
        cur = path.substr(0, next == std::string::npos ? path.size() : next);
        if (cur.size() > 1 && access(cur.c_str(), F_OK) != 0) {
            if (mkdir(cur.c_str(), 02775) == 0) chown(cur.c_str(), AID_MEDIA_RW, AID_MEDIA_RW);
        }
        if (next == std::string::npos) break;
        pos = next;
    }
}

// init reports nothing back: the menu's Status row says "Starting..." until the daemon answers.
std::string serviceProblem() { return std::string(); }

}  // namespace syncthingpaths
}  // namespace nanoseam
