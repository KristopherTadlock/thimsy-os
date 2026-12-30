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

// The folders of a drive that hold the system's own files, not the player's: the scans of pictures, music,
// videos and games pass them by (linux/docs/programs.md 7.4). One rule for Android and Linux, since a card
// moves between the two. File Explorer shows everything. No Android headers, so the host tests run it.
#pragma once

#include <strings.h>

#include <string>

#include "NanoFileExplorerRules.h"  // isDriveTop, holdsDrives, baseName, parentDir

namespace android {
namespace nanoscan {

// `name` is the Linux system's folder at the top of a drive.
inline bool isLinuxFolderName(const std::string& name) { return strcasecmp(name.c_str(), "Linux") == 0; }

// <drive>/Linux, however it is spelled (a card's file system ignores case). Not a drive called Linux.
inline bool isLinuxFolder(const std::string& dir) {
    if (!isLinuxFolderName(fexp::baseName(dir))) return false;
    const std::string top = fexp::parentDir(dir);
    return !top.empty() && fexp::isDriveTop(top) && !fexp::holdsDrives(top);
}

// <drive>/Linux/opt, usr, etc or var. Linux/home is the player's and is scanned. By the path alone, and by the
// name first: a scan asks this for every folder it finds.
inline bool passedBy(const std::string& dir) {
    const std::string name = fexp::baseName(dir);
    if (name.size() != 3) return false;
    for (const char* n : {"opt", "usr", "etc", "var"})
        if (strcasecmp(name.c_str(), n) == 0) return isLinuxFolder(fexp::parentDir(dir));
    return false;
}

}  // namespace nanoscan
}  // namespace android
