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

// The host's FileOps (platform/seams/FileOps.h; CU-HTTP-SEAM): Linux's system calls
// (platform/linux/FileOpsPosix.h), inside the headless jail, each logged as an event so a scenario
// can check what an installer did: {"ev":"fileops","fn":...,"path":...,"ok":true|false}. fixOwnership
// changes nothing, as on Linux, and its event names the owner Android would have set.

#include "platform/seams/FileOps.h"

#include <string>

#include "HostControl.h"
#include "platform/linux/FileOpsPosix.h"

namespace nanoseam {
namespace fileops {

namespace {

bool record(const char* fn, const std::string& path, bool ok, const std::string& extra = std::string()) {
    nanohost::event("fileops", "\"fn\":" + nanohost::jsonQuote(fn) + ",\"path\":" + nanohost::jsonQuote(path) +
                                       extra + ",\"ok\":" + (ok ? "true" : "false"));
    return ok;
}

}  // namespace

bool makeDirs(const std::string& path, const Options& opt) {
    return record("makeDirs", path, nanolinux::fileopsposix::makeDirs(path, opt));
}

bool removeTree(const std::string& path, const Options& opt) {
    return record("removeTree", path, nanolinux::fileopsposix::removeTree(path, opt));
}

bool moveTo(const std::string& from, const std::string& to, const Options& opt) {
    return record("moveTo", from, nanolinux::fileopsposix::moveTo(from, to, opt),
                  ",\"to\":" + nanohost::jsonQuote(to));
}

bool fixOwnership(const std::string& path, Owner owner, bool recursive, const Options&) {
    return record("fixOwnership", path, !path.empty(),
                  std::string(",\"owner\":") + (owner == Owner::System ? "\"system\"" : "\"unchanged\"") +
                          ",\"recursive\":" + (recursive ? "true" : "false"));
}

}  // namespace fileops
}  // namespace nanoseam
