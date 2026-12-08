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

// Linux's FileOps (platform/seams/FileOps.h; CU-HTTP-SEAM): the system calls (FileOpsPosix.h), no
// programs (ShellGate refuses mkdir, rm, mv, chown and restorecon). fixOwnership does nothing: the
// image has no SELinux, and what Nano makes is owned by Nano's user, which its readers (Nano, and the
// emulators through the files' modes) can read.

#include "platform/seams/FileOps.h"

#include <string>

#include "FileOpsPosix.h"

namespace nanoseam {
namespace fileops {

bool makeDirs(const std::string& path, const Options& opt) {
    return nanolinux::fileopsposix::makeDirs(path, opt);
}

bool removeTree(const std::string& path, const Options& opt) {
    return nanolinux::fileopsposix::removeTree(path, opt);
}

bool moveTo(const std::string& from, const std::string& to, const Options& opt) {
    return nanolinux::fileopsposix::moveTo(from, to, opt);
}

bool fixOwnership(const std::string& path, Owner, bool, const Options&) {
    return !path.empty();
}

}  // namespace fileops
}  // namespace nanoseam
