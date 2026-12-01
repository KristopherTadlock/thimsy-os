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

// A hotkey profile's package entry (mods/hotkeys/*.json "packages", HOTKEYS.md) against a package:
// gammapad's rule, the one rule for every reader of the profiles (the button map's emulator and
// browser lookups, NanoButtonMap.cpp; the game pause's driver, NanoOverlayPause.h). Pure, so the
// host unit tests reach it without a .cpp (NanoButtonMap_test.cpp tests it through bmap's name).
#pragma once

#include <string>

namespace android {
namespace nanopkg {

// Exact, or a prefix ending in '*' ("net.slions.fulguris.*"). An empty entry matches nothing. A bare
// "*" matches every package; callers that treat it as "the rest" (fallback.json) test for it first.
inline bool packageMatches(const std::string& entry, const std::string& pkg) {
    if (!entry.empty() && entry.back() == '*') return pkg.compare(0, entry.size() - 1, entry, 0, entry.size() - 1) == 0;
    return !entry.empty() && entry == pkg;
}

}  // namespace nanopkg
}  // namespace android
