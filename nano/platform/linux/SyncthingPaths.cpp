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

// Linux's Syncthing paths (platform/seams/SyncthingPaths.h; SYNCTHING, docs/linux/DECISIONS.md
// CU-SYNCTHING). thimsy-session's Syncthing module (an MIT program: it follows the same documented
// paths, it shares no code with this file, I5; linux/docs/session.md "Syncthing") runs the daemon
// from the Syncthing pack with its home in the config store's folder:
//   - the pack, /storage/thimsy/packs/syncthing.erofs, is on the card's data partition (card
//     assembly puts it there when the tier built it; the installer's profile may leave it out). It is
//     mounted only in the daemon's own mount namespace, only while Syncthing is on, so "installed"
//     is the file being there;
//   - the home, /storage/.config/thimsy/syncthing, holds config.xml and the API key the REST client
//     reads (the daemon is another user, but its files are Nano's on the disk: thimsy-session's
//     core/launch_views.rs);
//   - new folders go to the boot card's games drive (Volumes.h's bootGamesDrive: <drive>/Syncthing),
//     where the games and saves are, else to internal storage, /storage/emulated/0/Syncthing.
// The folder rules are SyncthingPathsRules.h's.

#define LOG_TAG "ThimsySyncthingPaths"

#include "platform/seams/SyncthingPaths.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include <cutils/properties.h>
#include <log/log.h>

#include "NanoPlatform.h"
#include "SyncthingPathsRules.h"
#include "Volumes.h"

namespace nanoseam {
namespace syncthingpaths {

namespace {

// The pack and the home, as thimsy-session's Syncthing module names them (modules/syncthing.rs).
constexpr const char kPackFile[] = "/storage/thimsy/packs/syncthing.erofs";
constexpr const char kConfigXml[] = "/storage/.config/thimsy/syncthing/config.xml";
constexpr const char kInternalRoot[] = "/storage/emulated/0/Syncthing";
// The module's reason the daemon is not running ("" while it runs or starts).
constexpr const char kErrorKey[] = "sys.thimsy.syncthing.error";
// The image's hostname (common.fragment's BR2_TARGET_GENERIC_HOSTNAME), when gethostname fails.
constexpr const char kImageHostname[] = "thimsy";

}  // namespace

bool installed() {
    struct stat st;
    return stat(kPackFile, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

std::string configXml() { return kConfigXml; }

std::string defaultFolderRoot() {
    nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
    const std::string drive = volumes ? nanolinux::bootGamesDrive(*volumes) : std::string();
    return drive.empty() ? std::string(kInternalRoot) : drive + "/Syncthing";
}

// Syncthing's fresh config takes os.Hostname(): the kernel's node name, which S00base sets from
// /etc/hostname.
std::string factoryDeviceName() {
    char name[256] = {};
    if (gethostname(name, sizeof(name) - 1) == 0 && name[0] != '\0') return name;
    return kImageHostname;
}

std::string canonicalFolderPath(const std::string& path) {
    return nanolinux::syncthingrules::canonicalFolderPath(path);
}

bool isSupportedFolderPath(const std::string& path) {
    return nanolinux::syncthingrules::isSupportedFolderPath(path);
}

bool isRemovableFolderPath(const std::string& path) {
    return nanolinux::syncthingrules::isRemovableFolderPath(path);
}

// Only the missing tail is made; an existing folder keeps its owner and mode. The daemon sees
// Nano's files as its own (thimsy-session's core/launch_views.rs), so a folder Nano makes is the daemon's.
void prepareFolderDir(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i < path.size() && path[i] != '/') continue;
        const std::string part = path.substr(0, i);
        if (access(part.c_str(), F_OK) == 0) continue;
        if (mkdir(part.c_str(), 0775) != 0 && errno != EEXIST) {
            ALOGW("syncthing: cannot make %s: %s", part.c_str(), strerror(errno));
            return;
        }
    }
}

std::string serviceProblem() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kErrorKey, v, "");
    return v;
}

}  // namespace syncthingpaths
}  // namespace nanoseam
