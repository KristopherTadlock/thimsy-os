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

// Linux's StorePaths (platform/seams/StorePaths.h; CU-ESDE-STORE):
//   - hasDefaultStore(): true. defaultStoreDir(): the boot card's games drive's ES-DE folder, made when missing
//     (Volumes.cpp's defaultStoreFolder; gap G1, decision I44).
//   - cardAliases() and canonicalStorePath(): a card's aliases from its emulator_config/card.json,
//     else the Cube prefixes in its own files, and the Cube's paths moved onto the card as it is
//     mounted here (StorePathsCard.h; gap G2, OA-19, D20(b)).
// The drives are Volumes.cpp's list (nanoplat::get().volumes); the store's folder is read from
// persist.gammaos.nano.esde.dir at each call that needs the aliases (not per frame).

#define LOG_TAG "ThimsyStorePaths"

#include "platform/seams/StorePaths.h"

#include <string>
#include <vector>

#include <cutils/properties.h>

#include "NanoPlatform.h"
#include "StorePathsCard.h"
#include "Volumes.h"

namespace nanoseam {

namespace {

nanolinux::storecard::AliasCache& aliasCache() {
    static nanolinux::storecard::AliasCache cache;
    return cache;
}

std::string storeDir() {
    char d[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.esde.dir", d, "");
    std::string dir = d;
    while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
    return dir;
}

}  // namespace

bool hasDefaultStore() { return true; }

std::string defaultStoreDir() {
    nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
    return volumes ? nanolinux::defaultStoreFolder(*volumes) : std::string();
}

std::vector<std::string> cardAliases(const std::string& cardRoot) {
    nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
    if (!volumes) return {};
    const unsigned mounts = nanolinux::timesMounted(*volumes, storepaths::volumeIdOf(cardRoot, "/storage", nullptr));
    return nanolinux::storecard::cardAliasesOn(*volumes, aliasCache(), "/storage", storeDir(), cardRoot, mounts);
}

std::string canonicalStorePath(const std::string& path, const std::string& foundIn) {
    // Only a path on another volume than the file's can need the lookup (StorePathsCard.h); the
    // store's folder is read only then.
    const std::string id = storepaths::volumeIdOf(path, "/storage", nullptr);
    if (id.empty()) return path;
    const std::string cardId = storepaths::volumeIdOf(foundIn, "/storage", nullptr);
    if (cardId.empty() || storepaths::sameVolumeId(id, cardId)) return path;
    nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
    if (!volumes) return path;
    return nanolinux::storecard::canonicalOn(*volumes, aliasCache(), "/storage", storeDir(), path, foundIn,
                                             nanolinux::timesMounted(*volumes, cardId));
}

}  // namespace nanoseam
