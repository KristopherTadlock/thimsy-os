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

// Item searchret (owner, 2026-12-09): a game launched from the search list comes back to its own
// system's game list with that game selected, not to wherever the cursor was before the search.
// This is the pure part: find a launched ROM again in the current lists, by its system id and its
// path, so a rescan, a hidden system or a renamed spelling can never put the cursor on another game.
// No Android calls: Android's Nano and the Linux build (nanoplat) share it; host-tested
// (test/unit/NanoReturnPlace_test.cpp).
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nanoreturnplace {

// How well the target was found, best first.
enum class Kind {
    None,         // the system is gone: leave the menu where it is
    SystemOnly,   // the system is there but the game is not: the system's list, top selected
    SameFile,     // the same file under another spelling of its folder
    Exact,        // the very same path
};

struct Place {
    Kind kind = Kind::None;
    int sys = -1;    // an index into the systems the caller passed
    int game = -1;   // an index into that system's roms (0 for SystemOnly)
};

// Finds ROM in SYSTEMS (anything with .id and .roms, as XmbSystem has). With a SYS_ID only that
// system is looked at, so the same file name in two systems never lands in the wrong one; with an
// empty SYS_ID every system is (a Recently Played entry, which knows only the path). Pass 1 is the
// exact path; pass 2 asks SAME(romInList, rom) for the same file spelled another way. Never another game.
template <class Systems, class Same>
Place resolve(const Systems& systems, const std::string& sysId, const std::string& rom, Same same) {
    Place out;
    const int n = (int)systems.size();
    int sameSys = -1, sameGame = -1, onlySys = -1;
    for (int s = 0; s < n; s++) {
        if (!sysId.empty() && systems[s].id != sysId) continue;
        if (onlySys < 0) onlySys = s;
        const auto& roms = systems[s].roms;
        for (int r = 0; r < (int)roms.size(); r++) {
            if (roms[r] == rom) { out.kind = Kind::Exact; out.sys = s; out.game = r; return out; }
            if (sameSys < 0 && same(roms[r], rom)) { sameSys = s; sameGame = r; }
        }
    }
    if (sameSys >= 0) { out.kind = Kind::SameFile; out.sys = sameSys; out.game = sameGame; return out; }
    if (onlySys >= 0 && !sysId.empty()) { out.kind = Kind::SystemOnly; out.sys = onlySys; out.game = 0; }
    return out;
}

// resolve() with no system id for each of WANTED (the favorites, a collection's games), in one pass over the
// library instead of one for each. SAME can only say yes to two paths that end in the same file name.
template <class Systems, class Same>
std::vector<Place> resolveAll(const Systems& systems, const std::vector<std::string>& wanted, Same same) {
    auto fileName = [](const std::string& path) {
        const size_t slash = path.rfind('/');
        return std::string_view(path).substr(slash == std::string::npos ? 0 : slash + 1);
    };
    std::vector<Place> out(wanted.size());
    std::unordered_map<std::string_view, std::vector<size_t>> byName;
    for (size_t w = 0; w < wanted.size(); w++) byName[fileName(wanted[w])].push_back(w);
    if (byName.empty()) return out;
    for (int s = 0; s < (int)systems.size(); s++) {
        const auto& roms = systems[s].roms;
        for (int r = 0; r < (int)roms.size(); r++) {
            const auto it = byName.find(fileName(roms[r]));
            if (it == byName.end()) continue;
            for (size_t w : it->second) {
                Place& p = out[w];
                if (p.kind == Kind::Exact) continue;
                if (roms[r] == wanted[w]) p.kind = Kind::Exact;
                else if (p.kind == Kind::None && same(roms[r], wanted[w])) p.kind = Kind::SameFile;
                else continue;
                p.sys = s;
                p.game = r;
            }
        }
    }
    return out;
}

// Which home the menu is in. The ES-DE home lends its settings levels (Game Options among them) to the
// Minima theme while one is open (mEsdeSettingsMinima: mEsdeTheme is false then, the menu is still the ES-DE
// home), so the ES-DE home is either flag. A search opened from a game list's options is launched from just
// that state: placing the menu by mEsdeTheme alone left the ES-DE game cursor on the game the list had before
// the search, and that old game is what the ES-DE return then saved.
inline bool esdeHome(bool esdeTheme, bool esdeSettingsMinima) { return esdeTheme || esdeSettingsMinima; }

// Whether the launched game's place goes in the one-shot property that the fresh home reads: only where this
// process exits (PERSIST) and the home that starts next has no place of its own. The ES-DE and DSi homes
// save their own right after the menu is placed.
inline bool usesProperty(bool persist, bool esdeTheme, bool esdeSettingsMinima, bool ndsTheme) {
    return persist && !esdeHome(esdeTheme, esdeSettingsMinima) && !ndsTheme;
}

// Whether a menu that reads the place also takes it. An overlay that ends with its game (Linux) only stands
// there until the new home takes over: the place is that home's.
inline bool takesProperty(bool overlay, bool endsWithItsGame) { return !overlay || !endsWithItsGame; }

// "<system id>|<rom key>", as the one-shot property that carries the place across a restart of Nano.
// The id never holds a '|'; the key may (only the first '|' splits). False for anything malformed.
inline std::string encode(const std::string& sysId, const std::string& romKey) {
    if (sysId.empty() || romKey.empty() || sysId.find('|') != std::string::npos) return std::string();
    return sysId + "|" + romKey;
}

inline bool decode(const std::string& v, std::string* sysId, std::string* romKey) {
    const size_t bar = v.find('|');
    if (bar == std::string::npos || bar == 0 || bar + 1 >= v.size()) return false;
    if (sysId) *sysId = v.substr(0, bar);
    if (romKey) *romKey = v.substr(bar + 1);
    return true;
}

// The one-shot is read at start and retried while the library loads; it is given up after this long,
// or at the first key the user presses (the same rule as the ES-DE return, esde_return).
constexpr long long kRetryMs = 20000;

}  // namespace nanoreturnplace
