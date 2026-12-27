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
// section 4; DECISIONS.md CU-SEEDLESS-SCREENS-2, CU-ARCD-PAD-MENUS-2): over an emulator that opens its own
// menu with a key the handheld lacks (SeedlessDS and Joey64: Android's Back, PPSSPP: Escape), the Quick
// Menu offers that menu, over a game and over the emulator opened from Applications alike (a game may
// have been started inside it). The row is data-driven: it shows only when the focused app's hotkey profile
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

// The profile of the app in front: the first that names fgPkg in its "packages" (gammapad's rule,
// NanoPackageMatch.h). "emu:<id>" is a Linux emulator definition with no Android package (NanoFocus.h):
// thimsy-padd's rule then (HotkeyRouter.h), the profile with that id, else the one that lists it in
// "definitions" (RetroArch's lists its cores' definitions). The "*" fallback is "the rest", never an
// app's own profile. nullptr: none.
inline const nanohotkeys::Profile* emuProfileOf(const std::string& fgPkg,
                                                const std::vector<nanohotkeys::Profile>& profiles) {
    if (fgPkg.empty()) return nullptr;
    const auto isFallback = [](const nanohotkeys::Profile& p) {
        for (const std::string& entry : p.packages)
            if (entry == "*") return true;
        return false;
    };
    if (fgPkg.compare(0, 4, "emu:") == 0) {
        const std::string id = fgPkg.substr(4);
        if (id.empty()) return nullptr;
        for (const nanohotkeys::Profile& p : profiles)
            if (p.id == id && !isFallback(p)) return &p;
        for (const nanohotkeys::Profile& p : profiles) {
            const njson::Value* defs = p.json.find("definitions");
            if (!defs || !defs->isArray() || isFallback(p)) continue;
            for (const njson::Value& d : defs->arr)
                if (d.isString() && d.asString() == id) return &p;
        }
        return nullptr;
    }
    for (const nanohotkeys::Profile& p : profiles)
        for (const std::string& entry : p.packages)
            if (entry != "*" && nanopkg::packageMatches(entry, fgPkg)) return &p;
    return nullptr;
}

// The profile the Quick Menu's row runs for the app in front: emuProfileOf's, when it has "menu_row": true
// (a JSON boolean) and a "menu" action whose driver does something (not "none"). nullptr otherwise: the
// app's own profile decides, and a later one for the same package is not looked at.
inline const nanohotkeys::Profile* emuMenuProfile(const std::string& fgPkg,
                                                  const std::vector<nanohotkeys::Profile>& profiles) {
    const nanohotkeys::Profile* p = emuProfileOf(fgPkg, profiles);
    if (!p) return nullptr;
    const njson::Value* row = p->json.find("menu_row");
    if (!row || !row->isBool() || !row->asBool()) return nullptr;
    const njson::Value* actions = p->json.find("actions");
    const njson::Value* menu = actions && actions->isObject() ? actions->find("menu") : nullptr;
    if (!menu || !menu->isObject()) return nullptr;
    const njson::Value* driver = menu->find("driver");
    if (!driver || !driver->isString() || driver->asString().empty() || driver->asString() == "none")
        return nullptr;
    return p;
}

// Whether the row shows: only where Close Game / Close App shows (the overlay over a live app, never at
// the home), for a profile emuMenuProfile accepts, whether a game or the emulator itself was opened.
inline bool emuMenuRowShown(bool closeRowShown, const std::string& fgPkg,
                            const std::vector<nanohotkeys::Profile>& profiles) {
    return closeRowShown && emuMenuProfile(fgPkg, profiles) != nullptr;
}

// The emulator's name in the row's label ("%s Menu"): the profile's "name", else its id.
inline std::string emuMenuName(const nanohotkeys::Profile& p) {
    return p.name.empty() ? p.id : p.name;
}

}  // namespace nanoquick
}  // namespace android
