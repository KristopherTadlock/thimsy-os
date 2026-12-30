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

// Item searchhome (owner, 2026-12-10): while the search bar is empty, the search view shows the five
// games played most recently (then a "See more..." row when there are more), and below them the
// favorites. "See more..." opens a second full-screen list of ALL recently played games. This is the pure
// part: from the recents list (newest first) and the favorites list, pick which rows the home view shows and
// in what order. Sort rules (owner, 2026-12-10): Recently Played is by TIME, newest first (the order the
// recents list is kept in); every other list the search shows (Favorites here, the typed results in the
// menu code) is ALPHABETICAL by display name, case-insensitive (compareNames below).
// No Android calls: Android's Nano and the Linux build (nanoplat) share it; host-tested
// (test/unit/NanoSearchHome_test.cpp).
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <unordered_set>
#include <vector>

namespace nanosearchhome {

// How many recent games the home view shows at most (the owner asked for five).
constexpr size_t kMaxRecent = 5;

// A recently played game. KEY is the same game whichever way its path is spelled (the caller passes
// NanoMenu::hiddenKey of the path), EXISTS says the game's file is still there.
struct Recent {
    std::string key;
    bool exists = true;
};

// A favorite, as the caller resolved it in the game lists. KEY as above. NAME is the display name the
// Favorites section is sorted by. RESOLVED is false for a favorite whose system is gone (the Favorites
// page leaves those out too).
struct Fav {
    std::string key;
    bool resolved = true;
    std::string name;
};

// SeeMore is the sixth row of the Recently Played area: it opens the full list.
enum class Section { Recent, Favorite, SeeMore };

// One row of a list: SRC is the index into the recents or the favorites array that was given (unused for
// SeeMore).
struct Row {
    Section section;
    size_t src;
};

// Compare two display names for the alphabetical lists: case-insensitive, by bytes after folding the
// ASCII letters. Locale-independent on purpose (strcasecmp follows the C library's locale; this does not),
// so the same list sorts the same on every device and on the Linux build. Returns <0, 0 or >0.
inline int compareNames(const std::string& a, const std::string& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; i++) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x = (unsigned char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (unsigned char)(y + 32);
        if (x != y) return x < y ? -1 : 1;
    }
    if (a.size() == b.size()) return 0;
    return a.size() < b.size() ? -1 : 1;
}

// The playable recents, in the order given (newest first): a game whose file is gone or whose key came
// before is skipped, so a missing or repeated game never takes a slot. Returns indexes into RECENTS.
inline std::vector<size_t> playableRecents(const std::vector<Recent>& recents) {
    std::vector<size_t> out;
    std::unordered_set<std::string> seen;
    for (size_t i = 0; i < recents.size(); i++) {
        if (!recents[i].exists) continue;
        if (!seen.insert(recents[i].key).second) continue;
        out.push_back(i);
    }
    return out;
}

// Every playable recent game, newest first: the "See more..." list.
inline std::vector<Row> buildAllRecents(const std::vector<Recent>& recents) {
    std::vector<Row> rows;
    for (size_t i : playableRecents(recents)) rows.push_back({Section::Recent, i});
    return rows;
}

// The home view. Recently Played first: the newest MAXRECENT playable games (time order, newest first),
// then a SeeMore row only when more playable games exist than are shown (with five or fewer there is
// nothing more to see, so no row). Then Favorites: every favorite once (a repeated key keeps its first
// place), unresolved ones skipped, no limit, ALPHABETICAL by name (compareNames; equal names keep the
// order given). A game that is both recent and a favorite is shown in both sections, on purpose: the
// owner asked for the favorites "below that", whole.
inline std::vector<Row> build(const std::vector<Recent>& recents, const std::vector<Fav>& favs,
                              size_t maxRecent = kMaxRecent) {
    std::vector<Row> rows;
    const std::vector<size_t> play = playableRecents(recents);
    const size_t shown = std::min(play.size(), maxRecent);
    for (size_t k = 0; k < shown; k++) rows.push_back({Section::Recent, play[k]});
    if (shown > 0 && play.size() > shown) rows.push_back({Section::SeeMore, 0});
    std::unordered_set<std::string> seen;
    std::vector<size_t> fav;
    for (size_t i = 0; i < favs.size(); i++) {
        if (!favs[i].resolved) continue;
        if (!seen.insert(favs[i].key).second) continue;
        fav.push_back(i);
    }
    std::stable_sort(fav.begin(), fav.end(), [&](size_t a, size_t b) {
        return compareNames(favs[a].name, favs[b].name) < 0;
    });
    for (size_t i : fav) rows.push_back({Section::Favorite, i});
    return rows;
}


// Item searchui52 (owner, build 51): the search view looks the same whichever list it was opened from.
// The ES-DE home draws the shared XMB chrome (instead of its own list) for a native menu level or a modal;
// the search is one of those modals and it stays drawn while its keyboard is open. This is the whole rule
// for that choice, with the flags the renderer has: before, the search's keyboard (a modal that hides the
// plain modal rule) drew the ES-DE home over the search view when no menu level was open (opened from the
// platform list) and the search view when one was (opened from Game Options in a game list).
struct EsdeRoute {
    bool searchActive = false;      // the search view is open
    bool modalOpen = false;         // any modal (ndsInModal)
    bool keyboardOpen = false;      // the on-screen keyboard is open
    bool wizardOnThisPanel = false; // the Wi-Fi / Bluetooth wizard is open and the keyboard shares its panel
    bool nativeMenuLevel = false;   // a menu level is open (mPs3Stack not empty)
    bool discList = false;          // the disc picker's own ES-DE list is the modal
    bool overHome = false;          // a dialog, option panel or progress window drawn over the home itself
};
inline bool esdeDrawsXmbChrome(const EsdeRoute& r) {
    if (r.searchActive) return true;   // the search view and its keyboard, from wherever the search was opened
    if (r.discList || r.overHome) return false;
    return (r.modalOpen && (!r.keyboardOpen || r.wizardOnThisPanel)) || r.nativeMenuLevel;
}

}  // namespace nanosearchhome
