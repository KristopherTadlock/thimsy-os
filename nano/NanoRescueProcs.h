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

// Which processes are a package's, for what nano-rescue does without system_server (PLAN.md section
// 4): the direct kill when a close gets no answer, the direct thaw, and whether the app still runs.
// A uid can be shared by several packages (android:sharedUserId): then only the processes named for
// the package (its own, "pkg", or one of its own, "pkg:name") are its, never another package's on the
// same uid. Pure, for the host tests; nano_rescue.cpp reads /data/system/packages.list and /proc.
#pragma once

#include <map>
#include <sstream>
#include <string>

namespace android {
namespace nanoprocs {

// Process.FIRST_APPLICATION_UID: nothing below it is ever killed or thawed.
constexpr int kFirstApplicationUid = 10000;

// /data/system/packages.list: "pkg uid debuggable data-dir seinfo gids ..." per line.
class PackageList {
public:
    void parse(const std::string& text) {
        mUids.clear();
        mCount.clear();
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) {
            std::istringstream ls(line);
            std::string name;
            int uid = -1;
            if (!(ls >> name >> uid) || uid < 0) continue;
            mUids[name] = uid;
            mCount[uid]++;
        }
    }
    // The package's uid, -1 when it is not listed.
    int uidOf(const std::string& pkg) const {
        auto it = mUids.find(pkg);
        return it == mUids.end() ? -1 : it->second;
    }
    // Whether another listed package runs as uid too.
    bool shared(int uid) const {
        auto it = mCount.find(uid);
        return it != mCount.end() && it->second > 1;
    }

private:
    std::map<std::string, int> mUids;
    std::map<int, int> mCount;
};

// The process name in /proc/<pid>/cmdline (its first, NUL-ended argument).
inline std::string processName(const std::string& cmdline) {
    const size_t nul = cmdline.find('\0');
    return nul == std::string::npos ? cmdline : cmdline.substr(0, nul);
}

// Whether a process running as procUid named name is pkg's (uid: pkg's, shared: whether another
// package has that uid). On a uid of its own every process is the package's (whatever android:process
// names it); on a shared uid only "pkg" and "pkg:...".
inline bool processOfPackage(int procUid, const std::string& name, const std::string& pkg, int uid, bool shared) {
    if (pkg.empty() || uid < kFirstApplicationUid || procUid != uid) return false;
    if (!shared) return true;
    return name == pkg || (name.size() > pkg.size() + 1 && name.compare(0, pkg.size(), pkg) == 0 &&
                           name[pkg.size()] == ':');
}

// Whether the package counts as running, by whether a process of it was found (uid: its own, -1 not
// listed). Only a uid of the apps' says no: on a system uid (Android's Settings) none is ever looked
// for, and a package not listed cannot be. Taken as gone, the CPU Quick Menu's Resume would leave the
// app for Nano's home.
inline bool countsAsRunning(int uid, bool processFound) { return uid < kFirstApplicationUid || processFound; }

}  // namespace nanoprocs
}  // namespace android
