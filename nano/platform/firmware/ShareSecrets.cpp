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

// The firmware's share secrets (platform/seams/ShareSecrets.h): the gammaos-sharefs daemon's own
// password encoding and error key, as Nano used them before the share storage moved into
// NanoShareConfig.cpp (SHARES). The encoding is called from libgammaos_sharecfg (share_config.cpp),
// not copied, so Nano, the daemon, Settings and TvSettings keep one implementation of it.

#include <stdio.h>

#include <string>

#include <share_config.h>

#include "platform/seams/ShareSecrets.h"

namespace nanoseam {
namespace sharesecrets {

std::string encode(const std::string& plain) {
    return gammaos::sharefs::encryptSecret(plain);
}

std::string decode(const std::string& stored) {
    return gammaos::sharefs::decryptSecret(stored);
}

// share_config.cpp's errorPropKey, which the daemon writes through setShareError.
std::string errorKey(int slot) {
    if (slot < 1 || slot > gammaos::sharefs::kMaxShares) return std::string();
    char key[64];
    snprintf(key, sizeof(key), "sys.gammaos.share.%d.error", slot);
    return key;
}

// gammaos-sharefs mounts each share at /mnt/shares/<name> (share_config.h).
std::string mountRoot() {
    return "/mnt/shares";
}

}  // namespace sharesecrets
}  // namespace nanoseam
