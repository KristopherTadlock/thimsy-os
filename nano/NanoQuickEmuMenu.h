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

// The Quick Menu's "<Emulator> Menu" row (parity item 21, docs/linux/design/parity-21-seedlessds-screens.md
// section 4; DECISIONS.md CU-SEEDLESS-SCREENS-2): over a game whose emulator opens its own menu with a
// key the handheld lacks (SeedlessDS: Android's Back, which the RG ARC has no button for), the Quick
// Menu offers that menu. The row is data-driven: it shows only when the focused app's hotkey profile
// says "menu_row": true and has a "menu" action to run. Android's profiles (mods/hotkeys/*.json) never
// set it, so Android's Quick Menu is unchanged; Linux's merged profiles carry it from
// mods/hotkeys/linux/<id>.json (linux/tools/hotkey_profiles.py). Pure, so the host unit tests reach it
// (nano/test/unit/NanoQuickEmuMenu_test.cpp); NanoMenu::buildQuickMenuItems reads it.
#pragma once

#include <string>
#include <vector>

#include "NanoHotkeys.h"
#include "NanoJson.h"
#include "NanoPackageMatch.h"

namespace android {
namespace nanoquick {

// The profile the Quick Menu's row runs for the app in front: the first profile that names fgPkg in its
// "packages" (gammapad's rule, NanoPackageMatch.h; the "*" fallback is never it), when that profile has
// "menu_row": true (a JSON boolean) and a "menu" action whose driver does something (not "none").
// nullptr otherwise, and for an empty package.
inline const nanohotkeys::Profile* emuMenuProfile(const std::string& fgPkg,
                                                  const std::vector<nanohotkeys::Profile>& profiles) {
    if (fgPkg.empty()) return nullptr;
    for (const nanohotkeys::Profile& p : profiles) {
        bool serves = false;
        for (const std::string& entry : p.packages) {
            if (entry == "*") continue;   // fallback.json: "the rest", never the app's own profile
            if (nanopkg::packageMatches(entry, fgPkg)) {
                serves = true;
                break;
            }
        }
        if (!serves) continue;
        // The app's profile decides; a later profile for the same package is not looked at.
        const njson::Value* row = p.json.find("menu_row");
        if (!row || !row->isBool() || !row->asBool()) return nullptr;
        const njson::Value* actions = p.json.find("actions");
        const njson::Value* menu = actions && actions->isObject() ? actions->find("menu") : nullptr;
        if (!menu || !menu->isObject()) return nullptr;
        const njson::Value* driver = menu->find("driver");
        if (!driver || !driver->isString() || driver->asString().empty() || driver->asString() == "none")
            return nullptr;
        return &p;
    }
    return nullptr;
}

// Whether the row shows: only where Close Game / Close App shows (the overlay over a live app, never at
// the home), over a game (not over another app), and for a profile emuMenuProfile accepts.
inline bool emuMenuRowShown(bool closeRowShown, bool focusIsGame, const std::string& fgPkg,
                            const std::vector<nanohotkeys::Profile>& profiles) {
    if (!closeRowShown || !focusIsGame) return false;
    return emuMenuProfile(fgPkg, profiles) != nullptr;
}

// The emulator's name in the row's label ("%s Menu"): the profile's "name", else its id.
inline std::string emuMenuName(const nanohotkeys::Profile& p) {
    return p.name.empty() ? p.id : p.name;
}

}  // namespace nanoquick
}  // namespace android
