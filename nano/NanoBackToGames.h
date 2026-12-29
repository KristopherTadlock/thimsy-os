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

// CU-BACK-GAMES (owner, 2026-12-29): Back at the top level of a home theme opens that theme's games. One rule for
// every theme. No Android calls: host-tested (test/unit/NanoBackToGames_test.cpp).
#pragma once

#include <cstddef>

namespace nanobackgames {

// What stands at the top level.
enum class Top {
    None,             // a level, a category that was entered, or ES-DE's own views: Back walks up as ever
    Bar,              // the XMB's category bar, a category's items under it
    Categories,       // DSi's and Minima's list of categories
    EsdeCategories,   // the same list as the ES-DE home's root menu (CU-ESDE-ROOT)
};

enum class Act {
    AsBefore,   // not this rule's: over an app Back returns to it, and without Game nothing happens
    ShowGame,   // the bar moves to Game, on the row it was left on
    OpenGame,   // Game is entered, as choosing it does
    Platforms,  // the root menu closes: ES-DE's platforms list
    Stay,       // Back held as long as the way home takes: the home is on the screen already
};

struct State {
    Top top = Top::None;
    bool home = false;           // Nano is the home, not a menu over an app
    int game = -1;               // Game's place among the categories; -1: hidden in Home Categories, or none yet
    int category = 0;            // the category the cursor is on
    bool quickSummoned = false;  // the XMB's Quick Menu, opened by the function button or a power hold
    bool held = false;           // the Back key was held as long as the way home takes (NanoBackHold.h)
};

inline Act atTop(const State& s) {
    if (s.top == Top::None || !s.home || s.quickSummoned) return Act::AsBefore;
    if (s.held) return Act::Stay;
    if (s.top == Top::EsdeCategories) return Act::Platforms;
    if (s.game < 0) return Act::AsBefore;
    if (s.top == Top::Categories) return Act::OpenGame;
    return s.category == s.game ? Act::AsBefore : Act::ShowGame;
}

// The Back prompt of a list of categories names where it leads. Both words are in every language file.
inline const char* prompt(Act act) { return act == Act::AsBefore ? "Back" : "Game"; }

template <typename Categories>
int gameCategory(const Categories& cats) {
    for (std::size_t i = 0; i < cats.size(); i++)
        if (cats[i].name == "Game") return (int)i;
    return -1;
}

}  // namespace nanobackgames
