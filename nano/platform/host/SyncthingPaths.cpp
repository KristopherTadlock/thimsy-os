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

// The host's Syncthing paths (platform/seams/SyncthingPaths.h; SYNCTHING): Linux's places and folder
// rules (platform/linux/SyncthingPathsRules.h) inside the headless jail, where /storage is the
// jail's. No daemon runs on the host: Syncthing counts as installed when a scenario writes the pack
// file, the Settings > Syncthing root then shows "Starting..." (nothing answers on 127.0.0.1:8384),
// and the folder rules are the device's. New folders go to internal storage: the host's drives say
// nothing of a boot card through nanoplat::Volumes (as host/StorePaths.cpp), and Linux's rule is
// tested in platform/linux/tests/syncthing_paths_test.cpp.

#include "platform/seams/SyncthingPaths.h"

#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include <cutils/properties.h>

#include "platform/linux/SyncthingPathsRules.h"

namespace nanoseam {
namespace syncthingpaths {

namespace {

constexpr const char kPackFile[] = "/storage/thimsy/packs/syncthing.erofs";
constexpr const char kConfigXml[] = "/storage/.config/thimsy/syncthing/config.xml";
constexpr const char kInternalRoot[] = "/storage/emulated/0/Syncthing";
constexpr const char kErrorKey[] = "sys.thimsy.syncthing.error";

}  // namespace

bool installed() {
    struct stat st;
    return stat(kPackFile, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

std::string configXml() { return kConfigXml; }

std::string defaultFolderRoot() { return kInternalRoot; }

// The image's hostname, so a scenario reads as a device would.
std::string factoryDeviceName() { return "thimsy"; }

std::string canonicalFolderPath(const std::string& path) {
    return nanolinux::syncthingrules::canonicalFolderPath(path);
}

bool isSupportedFolderPath(const std::string& path) {
    return nanolinux::syncthingrules::isSupportedFolderPath(path);
}

bool isRemovableFolderPath(const std::string& path) {
    return nanolinux::syncthingrules::isRemovableFolderPath(path);
}

void prepareFolderDir(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i < path.size() && path[i] != '/') continue;
        const std::string part = path.substr(0, i);
        if (access(part.c_str(), F_OK) == 0) continue;
        if (mkdir(part.c_str(), 0775) != 0 && errno != EEXIST) return;
    }
}

// A scenario may set the key to see the Status row's text.
std::string serviceProblem() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kErrorKey, v, "");
    return v;
}

}  // namespace syncthingpaths
}  // namespace nanoseam
