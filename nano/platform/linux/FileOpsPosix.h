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

// The system-call FileOps behind platform/seams/FileOps.h (CU-HTTP-SEAM), shared by Linux's
// FileOps.cpp and the host's (which adds its events). Header-only for the same reason as
// HttpCurl.h: sources.txt's [linux] and [host] sections list only their own folder's files.
#pragma once

#include <errno.h>
#include <ftw.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include "platform/seams/FileOps.h"

namespace nanolinux {
namespace fileopsposix {

// One line about a failed operation, appended to `log` ("" nothing).
inline void logFailure(const std::string& log, const char* fn, const std::string& path, int err) {
    if (log.empty()) return;
    FILE* f = fopen(log.c_str(), "ae");
    if (f == nullptr) return;
    fprintf(f, "fileops: %s %s: %s\n", fn, path.c_str(), strerror(err));
    fclose(f);
}

inline bool isDir(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// mkdir -p: each missing component with mode 0777 less the umask, as mkdir -p makes them.
inline bool makeDirs(const std::string& path, const nanoseam::fileops::Options& opt) {
    if (path.empty()) return false;
    size_t pos = 0;
    while (pos != std::string::npos) {
        pos = path.find('/', pos + 1);
        const std::string part = path.substr(0, pos);
        if (part.empty() || part == "/") continue;
        if (mkdir(part.c_str(), 0777) != 0 && errno != EEXIST) {
            logFailure(opt.diagLog, "mkdir", part, errno);
            return false;
        }
    }
    if (!isDir(path)) {
        logFailure(opt.diagLog, "mkdir", path, ENOTDIR);
        return false;
    }
    return true;
}

inline int removeOne(const char* p, const struct stat*, int type, struct FTW*) {
    const int rc = (type == FTW_DP) ? rmdir(p) : unlink(p);
    return (rc != 0 && errno != ENOENT) ? -1 : 0;
}

// rm -rf: depth first, links removed and never followed (FTW_PHYS), mounts crossed as rm -rf does.
inline bool removeTree(const std::string& path, const nanoseam::fileops::Options& opt) {
    if (!nanoseam::fileops::removablePath(path)) {
        logFailure(opt.diagLog, "remove (refused)", path, EINVAL);
        return false;
    }
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return errno == ENOENT;
    if (!S_ISDIR(st.st_mode)) {
        if (unlink(path.c_str()) == 0 || errno == ENOENT) return true;
        logFailure(opt.diagLog, "remove", path, errno);
        return false;
    }
    if (nftw(path.c_str(), &removeOne, 32, FTW_DEPTH | FTW_PHYS) != 0) {
        logFailure(opt.diagLog, "remove", path, errno);
        return false;
    }
    return lstat(path.c_str(), &st) != 0 && errno == ENOENT;
}

// rename(2): atomic on one file system; refused across file systems (EXDEV) and over a folder that
// is not empty, so a half-copied tree never appears.
inline bool moveTo(const std::string& from, const std::string& to, const nanoseam::fileops::Options& opt) {
    if (from.empty() || to.empty()) return false;
    if (rename(from.c_str(), to.c_str()) == 0) return true;
    logFailure(opt.diagLog, "move", from + " -> " + to, errno);
    return false;
}

}  // namespace fileopsposix
}  // namespace nanolinux
