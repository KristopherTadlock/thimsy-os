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

// Per-app Screen Orientation's token (parity item 20, docs/linux/design/parity-20-app-orientation.md):
// the one pure resolver both builds use. Android publishes its answer to
// sys.gammaos.nano.force_orientation for WindowManagerService; Linux's Launcher turns a launch by
// it and the overlay turns a running program by its change. Rules 1-3 are Android's as they were;
// rule 4 gains the ROM game: with no app launched, a game in front (app_launched and launch_app
// set) resolves its emulator package's entry, else Nano's own setting, so a ROM game with no entry
// behaves exactly as before and the Quick Menu's row over it now preselects and writes that entry.

#pragma once

#include <functional>
#include <map>
#include <string>

#include "NanoCanvasTurn.h"  // canvasturn::homeTurnFor
#include "NanoJson.h"
#include "platform/seams/Folders.h"

namespace android {
namespace orienttoken {

struct Inputs {
    bool nanoInFront = false;      // the home, or the overlay over a program
    std::string orientMode;        // persist.gammaos.nano.orient_mode ("normal", "force_*")
    std::string nanoSetting;       // persist.gammaos.nano.orientation ("" reads as "landscape")
    std::string launchedPkg;       // sys.gammaos.nano.launched_pkg (an app launch only)
    bool appLaunched = false;      // sys.gammaos.nano.app_launched
    std::string launchApp;         // sys.gammaos.nano.launch_app (the emulator's package for a ROM)
};

// The stored entry for a package, or "" for none ("Default" erases it).
using Lookup = std::function<std::string(const std::string& pkg)>;

// The package the Quick Menu's Screen Orientation row reads and writes: the app in front, else a
// ROM game's emulator package, else "" (nothing behind the menu to turn).
inline std::string targetPackage(const Inputs& in) {
    if (!in.launchedPkg.empty()) return in.launchedPkg;
    if (in.appLaunched && !in.launchApp.empty()) return in.launchApp;
    return std::string();
}

inline std::string resolve(const Inputs& in, const Lookup& appEntry) {
    const std::string nanoSetting = in.nanoSetting.empty() ? "landscape" : in.nanoSetting;
    if (in.nanoInFront) return nanoSetting;                       // rule 1
    if (in.orientMode == "force_landscape") return "landscape";   // rule 2
    if (in.orientMode == "force_portrait") return "portrait";
    if (in.orientMode == "force_rev_landscape") return "rev_landscape";
    if (in.orientMode == "force_rev_portrait") return "rev_portrait";
    if (!in.launchedPkg.empty()) {                                // rule 3
        const std::string entry = appEntry ? appEntry(in.launchedPkg) : std::string();
        return entry.empty() ? "none" : entry;
    }
    if (in.appLaunched && !in.launchApp.empty()) {                // rule 4, the ROM game
        const std::string entry = appEntry ? appEntry(in.launchApp) : std::string();
        return entry.empty() ? nanoSetting : entry;
    }
    return nanoSetting;                                           // rule 4, nothing in front
}

// A token as the turn added to the panel's own rotation. "landscape", "none", "auto" and anything
// unknown: 0.
inline int turnFor(const std::string& token) { return canvasturn::homeTurnFor(token); }

// The same with Auto resolved: "auto" takes autoTurn, the turn the accelerometer gives now in
// homeTurnFor's degrees (on Linux the session's Accel module publishes it, IIO-ACCEL; Android's
// WindowManager follows its own sensor path and never asks), and 0 (Landscape) when autoTurn is not
// 90, 180 or 270, as the home's Auto reads until a turn is published. Every other token as turnFor.
inline int turnFor(const std::string& token, int autoTurn) {
    if (token != "auto") return turnFor(token);
    return autoTurn == 90 || autoTurn == 180 || autoTurn == 270 ? autoTurn : 0;
}

// The turn a game is launched with, or turned to while it runs: the panel's own rotation and the token's.
// A quarter turn in the token shows a landscape screen on a portrait panel; 0 or 180 its own shape. A
// panel's rotation is one of the four turns; any other value, -90 too, is none.
inline int gameTurn(int panelDeg, const std::string& token, int autoTurn) {
    const int panel = panelDeg == 90 || panelDeg == 180 || panelDeg == 270 ? panelDeg : 0;
    return canvasturn::contentTurn(panel, turnFor(token, autoTurn));
}

// Where the per-app entries are kept, on both builds.
inline const char* const kAppOrientFile = NANO_STATE("nano_app_orient.json");

// nano_app_orient.json's text ({"version":1,"apps":{<package>:<token>}}) as the entry map.
// Bad JSON, a missing or non-object "apps", and non-string or empty values give no entry for them,
// exactly as appOrientLoad read it before this header.
inline std::map<std::string, std::string> parseApps(const std::string& content) {
    std::map<std::string, std::string> out;
    njson::Value root;
    if (!njson::parse(content, &root) || !root.isObject()) return out;
    if (const njson::Value* apps = root.find("apps"); apps && apps->isObject())
        for (const auto& kv : apps->obj)
            if (kv.second.isString() && !kv.second.str.empty()) out[kv.first] = kv.second.str;
    return out;
}

}  // namespace orienttoken
}  // namespace android
