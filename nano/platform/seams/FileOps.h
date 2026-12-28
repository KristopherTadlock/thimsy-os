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

// FileOps: the folder work around a download (OA-4 migration step 4; CU-HTTP-SEAM,
// docs/linux/IMPLEMENTATION.md B.11): make a folder and its parents, remove a tree, move a file or
// folder into place, and give it the owner and label the platform's readers expect. All block; call
// them from a worker thread. Each returns true on success.
//
// Each platform:
//   Android (platform/firmware/FileOps.cpp): the programs Nano ran before, with the same arguments:
//     /system/bin/mkdir -p, /system/bin/rm -rf, /system/bin/mv, /system/bin/chown and
//     /system/bin/restorecon. Their output goes to Options::diagLog.
//   Linux (platform/linux/FileOps.cpp) and the host (platform/host/FileOps.cpp): the system calls
//     (mkdir, nftw and unlink/rmdir without following links, rename). fixOwnership does nothing:
//     there is no SELinux, and the files Nano makes already have the owner its readers run as.
#pragma once

#include <string>

namespace nanoseam {
namespace fileops {

struct Options {
    // A file the operation's diagnostics are appended to ("" none). Android: the programs' output;
    // Linux and the host: one line for a failure.
    std::string diagLog;
    // Android: how long a program may run, in milliseconds, before it is killed and the call fails
    // (0: as long as it takes). NanoSdMove's relabels give nano-144's restorecon timeouts. Linux and
    // the host do their work in the process and ignore it.
    int timeoutMs = 0;
};

// Who should own what fixOwnership is given.
enum class Owner {
    System,     // Android: system:system, as the bundled ES-DE themes; Linux: unchanged
    Unchanged,  // only the label (Android: restorecon); Linux: nothing
};

// `path` and every missing parent, as mkdir -p. true when `path` is a folder afterwards.
bool makeDirs(const std::string& path, const Options& opt = {});

// `path` and everything under it, as rm -rf: links are removed, never followed; a missing path is
// a success. Refused (false, nothing removed) unless removablePath(path).
bool removeTree(const std::string& path, const Options& opt = {});

// Moves `from` to `to` on the same file system. A file replaces a file `to`. A folder needs `to`
// to be missing (Android's mv would move a folder into an existing one; Linux's rename refuses a
// folder that is not empty), so callers remove `to` first, as the theme installer does.
bool moveTo(const std::string& from, const std::string& to, const Options& opt = {});

// Gives `path` (and, with recursive, everything under it) the owner and label of the platform's
// own files of that kind. Android: chown [-R] system:system (Owner::System), then restorecon [-R],
// with -D too for a folder in an app's private data (inAppData).
// Linux and the host: nothing, true.
bool fixOwnership(const std::string& path, Owner owner, bool recursive, const Options& opt = {});

// --- shared rules ---------------------------------------------------------------------------------

// A path removeTree accepts: absolute, not "/" (nor only slashes and dots), and without a ".."
// component, so a bad name from a list can never reach the root or climb out of its folder.
inline bool removablePath(const std::string& path) {
    if (path.size() < 2 || path[0] != '/') return false;
    bool named = false;
    size_t i = 0;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') i++;
        size_t j = i;
        while (j < path.size() && path[j] != '/') j++;
        const std::string part = path.substr(i, j - i);
        if (part == "..") return false;
        if (!part.empty() && part != ".") named = true;
        i = j;
    }
    return named;
}

// Something in an app's private data. Android's restorecon -R labels only the path it is given there
// and goes no deeper without -D. Shared storage and the cards never need it.
inline bool inAppData(const std::string& path) {
    for (const char* root : {"/data/data/", "/data/user/"}) {
        const std::string r = root;
        if (path.size() > r.size() && path.compare(0, r.size(), r) == 0) return true;
    }
    return false;
}

}  // namespace fileops
}  // namespace nanoseam
