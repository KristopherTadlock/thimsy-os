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

// The host's StorePaths (platform/seams/StorePaths.h; CU-ESDE-STORE): Linux's alias rules
// (platform/linux/StorePathsCard.h) over the host's scripted drives (FakeVolumes.h), inside the
// headless jail, where a drive's folder is /storage/<id> as on a device. The scenario
// nano/test/host/scenarios/esde_store_cube_card.jsonl writes the android-cube card fixture's ES-DE
// files (linux/tests/fixtures/card/android-cube) to the jail's drive to see the Cube's paths resolve
// through the shared callers. No default store: the host's drives say nothing of a boot card
// through nanoplat::Volumes, so a scenario that wants store mode sets persist.gammaos.nano.esde.dir
// in its config, hasDefaultStore() is false and defaultStoreDir() is "" (Linux's rule is tested in
// platform/linux/tests/volumes_test.cpp).

#include "platform/seams/StorePaths.h"

#include <string>
#include <vector>

#include "NanoPlatform.h"
#include "platform/linux/StorePathsCard.h"

namespace nanoseam {

namespace {

nanolinux::storecard::AliasCache& aliasCache() {
    static nanolinux::storecard::AliasCache cache;
    return cache;
}

}  // namespace

bool hasDefaultStore() { return false; }

std::string defaultStoreDir() { return std::string(); }

bool themesOnStore(const std::string& /*storeThemes*/) { return false; }

const char* featuredSystemDir() { return "ports"; }

bool storeOnItsWay() { return false; }

std::vector<std::string> cardAliases(const std::string& cardRoot) {
    nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
    if (!volumes) return {};
    return nanolinux::storecard::cardAliasesOn(*volumes, aliasCache(), "/storage",
                                                nanolinux::storecard::storeFolder(), cardRoot);
}

std::string canonicalStorePath(const std::string& path, const std::string& foundIn) {
    const std::string id = storepaths::volumeIdOf(path, "/storage", nullptr);
    if (id.empty()) return path;
    const std::string cardId = storepaths::volumeIdOf(foundIn, "/storage", nullptr);
    if (cardId.empty() || storepaths::sameVolumeId(id, cardId)) return path;
    nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
    if (!volumes) return path;
    return nanolinux::storecard::canonicalOn(*volumes, aliasCache(), "/storage", nanolinux::storecard::storeFolder(),
                                             path, foundIn);
}

}  // namespace nanoseam
