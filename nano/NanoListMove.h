// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// A list of games was read, renamed or sorted again: where each game of it is now. Nano's lists point at
// games by their place in their system's list (Ps3Item::b), so whatever pointed at one before has to follow
// it, or it names another game (NanoMenu::gamesMoved). Header only and plain C++, for the unit tests.
#pragma once

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace android {
namespace listmove {

class Moved {
public:
    Moved(const std::vector<std::string>& before, const std::vector<std::string>& now)
        : mBefore(before), mSame(before == now), mCount((int)now.size()) {
        if (mSame) return;
        for (size_t i = 0; i < now.size(); i++) mNow.emplace(now[i], (int)i);
    }
    // The game that was at PLACE: its place now, -1 when it left the list (or none was there).
    int of(int place) const {
        if (place < 0 || place >= (int)mBefore.size()) return -1;
        if (mSame) return place;
        const auto it = mNow.find(mBefore[(size_t)place]);
        return it == mNow.end() ? -1 : it->second;
    }
    // A highlight: on its game, or as near as it was when that one left.
    int highlight(int place) const {
        const int at = of(place);
        return at >= 0 ? at : std::max(0, std::min(place, mCount - 1));
    }

private:
    const std::vector<std::string>& mBefore;
    const bool mSame;
    const int mCount;
    std::unordered_map<std::string, int> mNow;
};

// The row of a list built again that the highlight goes to: the one with the game KEEP (PATHOF(row) is a
// row's game, "" for none), else the row it was on, or the last. When several rows have it, the one it was
// on stays. FOUND (may be null): whether KEEP is there.
template <typename Rows, typename PathOf>
int highlightedRow(const Rows& rows, PathOf pathOf, const std::string& keep, int was, bool* found = nullptr) {
    if (found != nullptr) *found = false;
    if (was >= 0 && was < (int)rows.size() && !keep.empty() && pathOf(rows[(size_t)was]) == keep) {
        if (found != nullptr) *found = true;
        return was;
    }
    for (size_t i = 0; i < rows.size() && !keep.empty(); i++) {
        if (pathOf(rows[i]) != keep) continue;
        if (found != nullptr) *found = true;
        return (int)i;
    }
    return std::max(0, std::min(was, (int)rows.size() - 1));
}

// Whether NOW has an entry that BEFORE had not (a system's folders with games: one more was found).
inline bool gained(const std::vector<std::string>& before, const std::vector<std::string>& now) {
    return std::any_of(now.begin(), now.end(), [&before](const std::string& s) {
        return std::find(before.begin(), before.end(), s) == before.end();
    });
}

// A scan Nano started by itself found fewer games of a system than the list has: whether the list stays,
// as on a drive that is not there yet. HAD and NOW: how many folders had games and have them now;
// JUSTSTARTED: Nano has only just come up; EMPTY: no game was found; WHOLELIST: the games are an app's own
// list, read whole (ScummVM's), so fewer were removed there, the last one too.
inline bool keepsList(size_t had, size_t now, bool justStarted, bool empty, bool wholeList) {
    return !wholeList && (now < had || (justStarted && empty));
}

}  // namespace listmove
}  // namespace android
