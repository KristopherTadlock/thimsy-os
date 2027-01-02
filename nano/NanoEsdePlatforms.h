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

// CU-ESDE-PLATFORMS (owner, 2026-12-28): the two platforms the ES-DE home shows beside the library's systems,
// Applications and Recently Played. The platforms list holds places in the library (NanoMenu::mXmbSystems);
// these two have reserved ids far above any place, so whatever asks "is this a system of the library?" says no.
// No Android calls: host-tested (test/unit/NanoEsdePlatforms_test.cpp).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "NanoReturnPlace.h"

namespace nanoesdeplatforms {

constexpr int kApps = 1 << 20;
constexpr int kRecent = kApps + 1;
constexpr bool isExtra(int id) { return id == kApps || id == kRecent; }

// The two after the library's systems. Never alone: without a system the view says so (No systems, Scanning).
inline void append(std::vector<int>* list, bool apps, bool recent) {
    if (list->empty()) return;
    if (apps) list->push_back(kApps);
    if (recent) list->push_back(kRecent);
}

// The Thimsy theme set (scripts/thimsy_theme.py), ordered as Colorful is. It was Colorful Tiles
// (colorful-tiles-es-de) until the owner renamed it Thimsy (2027-01-01); a stored choice of the old
// name still means this set.
constexpr const char* kTilesSet = "thimsy-es-de";
inline std::string migratedSet(const std::string& set) {
    return set == "colorful-tiles-es-de" ? std::string(kTilesSet) : set;
}

// The year of a system whose release has none: it goes after the dated ones.
constexpr int kNoYear = 9999;

// The order under the Colorfully themes (owner, 2026-12-31): Applications, Recently Played, the platform's own
// game collection (FEATURED(id): PortMaster on Linux, Android Games on Android), then the other systems by
// YEAR(id) of release, one year's by NAME(id).
template <class Featured, class Year, class Name>
void orderByRelease(std::vector<int>* list, Featured featured, Year year, Name name) {
    struct Key { int group, year; std::string name; int id; };
    std::vector<Key> keys;
    keys.reserve(list->size());
    for (int id : *list) {
        if (isExtra(id)) keys.push_back({id == kApps ? 0 : 1, 0, std::string(), id});
        else if (featured(id)) keys.push_back({2, 0, std::string(), id});
        else keys.push_back({3, year(id), name(id), id});
    }
    std::stable_sort(keys.begin(), keys.end(), [](const Key& a, const Key& b) {
        if (a.group != b.group) return a.group < b.group;
        if (a.year != b.year) return a.year < b.year;
        return a.name < b.name;
    });
    for (size_t i = 0; i < keys.size(); i++) (*list)[i] = keys[i].id;
}

// Thimsy's platforms view (owner, 2027-01-01): the page and the tiles' backdrop are the
// Background Colour setting's colour (Thimsy Blue by default), the selected tile's highlight is the
// Colour setting's (Thimsy Red by default), and the tile art is trimmed of its transparent padding so
// the content itself fits the tile. Its game lists keep the platform's colours and art as they are.
inline bool tilesPlatforms(const std::string& set, bool gamelist) {
    return !gamelist && set == kTilesSet;
}
inline bool backgroundElement(const std::string& set, bool gamelist, const std::string& name) {
    // Only the page: the top banner (system-name-background / system-metadata-background) stays
    // transparent with white text (owner, 2027-01-01, the Game Boy banner as the reference).
    return tilesPlatforms(set, gamelist) && name == "background";
}
// Thimsy's game lists (owner, 2027-01-01): the list background is the same Background Colour as
// the tile view (Thimsy Blue by default), not Colorful (Dark)'s near-black.
inline bool gamelistBackgroundElement(const std::string& set, bool gamelist, const std::string& name) {
    return gamelist && set == kTilesSet && name == "gamelist-background";
}

// The platform selection text (owner, 2027-01-01) is dark on a light chosen colour and white on a
// dark one: relative luminance of the sRGB colour, dark text past the point where black reads
// better than white (Thimsy Blue and Thimsy Red both take white; white and yellow take dark).
inline bool darkTextOn(float r, float g, float b) {
    auto lin = [](float v) {
        v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
        return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * lin(r) + 0.7152f * lin(g) + 0.0722f * lin(b) > 0.35f;
}

// The ES-DE menu's Platform Sort row (owner, 2026-12-31): the property holds "release" or "name"; unset, the
// Colorfully themes (THEME_BY_RELEASE) sort by release year and the others by name.
inline const char* const kSortProp = "persist.gammaos.nano.esde.platformsort";
inline bool byReleaseYear(const std::string& choice, bool themeByRelease) {
    if (choice == "release") return true;
    if (choice == "name") return false;
    return themeByRelease;
}

// Where a fresh home starts under the Colorfully themes (owner, 2026-12-31): Recently Played's place in LIST,
// or -1 when it has none (nothing played), which leaves the cursor where it is.
inline int startPlace(const std::vector<int>& list) {
    for (size_t i = 0; i < list.size(); i++)
        if (list[i] == kRecent) return (int)i;
    return -1;
}

// The platform DIR (+1, -1) away from place SEL, around the ends. WITH_APPS false: from one game list to the
// next, where Applications has no list to show. SEL when there is no other.
inline int step(const std::vector<int>& list, int sel, int dir, bool withApps) {
    const int n = (int)list.size();
    for (int k = 1; k < n; k++) {
        const int at = (((sel + dir * k) % n) + n) % n;
        if (withApps || list[at] != kApps) return at;
    }
    return sel;
}

// One vertical step in a grid of COUNT entries in COLUMNS columns, from SEL, DY rows down
// (negative: up; only its sign counts). Owner, 2027-01-02: down from the second-to-last row
// whose column the partial last row has no entry for lands on the FIRST entry of the last
// row, not wrapped to the top. With WRAP (the system grid), down from the last row wraps to
// the top in the same column, and up from the first row wraps to the last row in the same
// column -- or to its first entry when that column is missing there. Without WRAP (the
// gamelist grid, ES-DE's guard), up in the first row and down in the last row stay put;
// the partial-row landing above still applies, so the result is never past the end.
inline int gridVerticalStep(int sel, int count, int columns, int dy, bool wrap) {
    if (count <= 0) return 0;
    const int cols = columns > 0 ? columns : 1;
    sel = sel < 0 ? 0 : (sel >= count ? count - 1 : sel);
    if (dy == 0) return sel;
    const int row = sel / cols, col = sel % cols;
    const int rows = (count + cols - 1) / cols;
    const int lastRowStart = (rows - 1) * cols;
    const int lastRowCount = count - lastRowStart;
    if (dy > 0) {
        if (row < rows - 1)
            return (row + 1 == rows - 1 && col >= lastRowCount) ? lastRowStart : sel + cols;
        return wrap ? col : sel;   // the first row is full whenever there is a row below it
    }
    if (row > 0) return sel - cols;
    if (!wrap) return sel;
    return col < lastRowCount ? lastRowStart + col : lastRowStart;
}

// Recently Played: where each of its games is in the library, newest first. ROMS (the list the view draws)
// has the library's own spelling of each path, so art, metadata and favourites are the game's own.
class RecentGames {
public:
    // Whether update() has something to do: RECENTS (anything with .romPath and .romDir), the number of games
    // or a game's place changed. Asked before every frame: no allocation.
    template <class Systems, class Recents>
    bool stale(const Systems& systems, const Recents& recents, const std::vector<std::string>& roms) const {
        if (games(systems) != mGames || recents.size() != mFrom.size()) return true;
        for (size_t i = 0; i < mFrom.size(); i++)
            if (recents[i].romPath != mFrom[i].first || recents[i].romDir != mFrom[i].second) return true;
        for (size_t row = 0; row < roms.size(); row++)
            if (!at(systems, roms, (int)row, nullptr, nullptr)) return true;
        return false;
    }

    // Reads the list again into ROMS. A game is looked for in the system SYSTEM_OF(entry) names (its place, or
    // -1), then in the others; one the library does not have is left out, and one game is one row.
    // SAME: two spellings of one file (NanoReturnPlace.h).
    template <class Systems, class Recents, class SystemOf, class Same>
    void update(const Systems& systems, const Recents& recents, SystemOf systemOf, Same same,
                std::vector<std::string>* roms) {
        mGames = games(systems);
        mFrom.clear();
        std::vector<std::pair<int, int>> found(recents.size(), {-1, -1});
        std::vector<std::string> elsewhere;
        std::vector<size_t> elsewhereOf;
        for (size_t i = 0; i < recents.size(); i++) {
            const std::string& rom = recents[i].romPath;
            mFrom.emplace_back(rom, recents[i].romDir);
            const int s = systemOf(recents[i]);
            if (s >= 0 && s < (int)systems.size()) {
                const auto& list = systems[s].roms;
                auto it = std::find(list.begin(), list.end(), rom);
                if (it == list.end())
                    it = std::find_if(list.begin(), list.end(), [&](const std::string& r) { return same(r, rom); });
                if (it != list.end()) { found[i] = {s, (int)(it - list.begin())}; continue; }
            }
            elsewhere.push_back(rom);
            elsewhereOf.push_back(i);
        }
        if (!elsewhere.empty()) {
            const auto places = nanoreturnplace::resolveAll(systems, elsewhere, same);
            for (size_t k = 0; k < places.size(); k++)
                if (places[k].kind != nanoreturnplace::Kind::None)
                    found[elsewhereOf[k]] = {places[k].sys, places[k].game};
        }
        mRows.clear();
        roms->clear();
        for (const auto& place : found) {
            if (place.first < 0 || std::find(mRows.begin(), mRows.end(), place) != mRows.end()) continue;
            mRows.push_back(place);
            roms->push_back(systems[place.first].roms[place.second]);
        }
    }

    // The game of ROW in the library. False out of range, and when the library has changed since: never another game.
    template <class Systems>
    bool at(const Systems& systems, const std::vector<std::string>& roms, int row, int* sys, int* game) const {
        if (row < 0 || row >= (int)mRows.size() || row >= (int)roms.size()) return false;
        const int s = mRows[row].first, g = mRows[row].second;
        if (s >= (int)systems.size() || g >= (int)systems[s].roms.size() || systems[s].roms[g] != roms[row])
            return false;
        if (sys) *sys = s;
        if (game) *game = g;
        return true;
    }

private:
    template <class Systems>
    static size_t games(const Systems& systems) {
        size_t n = 0;
        for (const auto& s : systems) n += s.roms.size();
        return n;
    }
    std::vector<std::pair<std::string, std::string>> mFrom;   // the entries it was made from: path, folder
    size_t mGames = 0;                                        // and the library's number of games
    std::vector<std::pair<int, int>> mRows;                   // system and game
};

}  // namespace nanoesdeplatforms
