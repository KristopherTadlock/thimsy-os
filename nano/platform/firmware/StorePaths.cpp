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

// The firmware StorePaths (platform/seams/StorePaths.h; CU-ESDE-STORE): what the shared code did
// before the seam. Android has no default store (the ES-DE folder stays on internal storage until
// Move ES-DE to microSD or setup's Keep ES-DE on the microSD card) and says so once
// (hasDefaultStore), so the per-frame tick adds nothing while no store is set. It reads no
// card.json, and every path means itself. Reading card.json's aliases on Android is the floor's (LIBRARY-FORMAT 7,
// PARITY PA-62), not this change's.

#include "platform/seams/StorePaths.h"

#include <string>
#include <vector>

namespace nanoseam {

bool hasDefaultStore() { return false; }

std::string defaultStoreDir() { return std::string(); }

bool themesOnStore(const std::string& /*storeThemes*/) { return false; }

const char* featuredSystemDir() { return "androidgames"; }

bool storeOnItsWay() { return false; }

std::vector<std::string> cardAliases(const std::string& /*cardRoot*/) { return {}; }

std::string canonicalStorePath(const std::string& path, const std::string& /*foundIn*/) { return path; }

}  // namespace nanoseam
