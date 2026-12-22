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

// The Quick Menu's Close Game / Close App row and its confirmation (PLAN.md sections 2.1, 2.2):
// the row's label, the dialog's title and the name it shows, and where the cursor lands when the
// Quick Menu is raised. Shared by the XMB overlay and the CPU Quick Menu (nano-rescue); no Android
// code, so the host tests run it.
#pragma once

#include <string>

#include "NanoFocus.h"

namespace android {
namespace nanoclose {

// English keys; the menus translate them (ps3xmb/i18n).
constexpr const char* kCloseGame = "Close Game";
constexpr const char* kCloseApp = "Close App";
constexpr const char* kCloseGameTitle = "Close Game?";
constexpr const char* kCloseAppTitle = "Close App?";
// The dialog's body: %s is displayName().
constexpr const char* kCloseBody = "%s will be closed. Anything you haven't saved will be lost.";
// The name of a native session with no ROM name.
constexpr const char* kNativeGame = "Game";

// "Close Game" for a game (the ROM's own package in front, or a native session), else "Close App".
inline const char* label(const nanofocus::Focus& f) {
    return f.game() ? kCloseGame : kCloseApp;
}

inline const char* confirmTitle(const nanofocus::Focus& f) {
    return f.game() ? kCloseGameTitle : kCloseAppTitle;
}

// A ROM path's name as the game list shows it when it has no scraped name: the file name without
// its folder and extension ("/sdcard/ROMs/snes/Super Mario World (USA).sfc" -> "Super Mario World
// (USA)"). A name that is only an extension (".sfc") keeps it.
inline std::string romDisplayName(const std::string& path) {
    std::string name = path;
    const size_t slash = name.find_last_of('/');
    if (slash != std::string::npos) name = name.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name.erase(dot);
    return name;
}

// The name the dialog shows: for a game, its name in the game list (gameName, else the ROM file's
// name); for an app, its label in the Applications view. Then the package, which always exists for
// an app; a native session without a ROM name is "Game" (English key, translated).
inline std::string displayName(const nanofocus::Focus& f, const std::string& gameName, const std::string& romPath,
                               const std::string& appLabel) {
    if (f.game()) {
        if (!gameName.empty()) return gameName;
        if (!romPath.empty()) {
            const std::string n = romDisplayName(romPath);
            if (!n.empty()) return n;
        }
    }
    if (f.kind == nanofocus::FocusKind::App || f.kind == nanofocus::FocusKind::Game) {
        if (!appLabel.empty()) return appLabel;
        if (!f.pkg.empty()) return f.pkg;
    }
    return kNativeGame;
}

// displayName translated where it is the generic name (a game's or app's own name stays as it is).
template <typename Tr>
inline std::string translatedName(const std::string& name, Tr tr) {
    return name == kNativeGame ? std::string(tr(kNativeGame)) : name;
}

// Whether the app or game with focus is gone, from the platform's facts (LaunchWatch's
// LiveFacts, spelled here so this header stays pure: the caller copies them across). The
// Close row shows only for a live app in front (closeapp52/closerow52): gone once the
// platform says it finished behind another, or it is the app in front and that app is
// gone, or nothing is in front at all. Another app in front (a dialog, a picker) does not
// hide it. A native session is gone once its pid does not run. Unknown facts (not
// published) never hide it: the row is not taken away on a guess.
struct LiveFacts {
    bool published = false;
    std::string front;
    bool frontGone = false;
    std::string prevGone;
    bool pidRunning = false;
};
inline bool focusGone(const nanofocus::Focus& f, const LiveFacts& live) {
    if (!f.any()) return true;
    if (f.kind == nanofocus::FocusKind::NativeGame) return !live.pidRunning;
    if (!live.prevGone.empty() && live.prevGone == f.pkg) return true;
    if (!live.published) return false;
    if (live.front.empty()) return true;
    return live.front == f.pkg && live.frontGone;
}
// The row itself: the overlay up over a live app or game, never at Nano's home.
inline bool rowShown(bool overlayMode, bool wallpaper, const nanofocus::Focus& f, const LiveFacts& live) {
    return overlayMode && !wallpaper && f.any() && !focusGone(f, live);
}

// Where the cursor lands when the Quick Menu is raised (D11): on the first row after Close Game /
// Close App while that row is shown, so a reflex A never opens it; otherwise on the first row.
inline int landingRow(bool closeShown, int rowCount) {
    if (rowCount <= 0) return 0;
    return (closeShown && rowCount > 1) ? 1 : 0;
}

}  // namespace nanoclose
}  // namespace android
