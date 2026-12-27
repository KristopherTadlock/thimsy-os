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

// The host's GameMenu (platform/seams/GameMenu.h): the request is recorded (FakeSys.h's record, a
// {"ev":"sys","call":"game-menu menu"} event), so a headless scenario can assert the Quick Menu's
// "<Emulator> Menu" row asked for it once. With sys.thimsy.host.game_menu_raise 1 the function button is
// pressed at that moment, the Quick Menu just closed: the overlay is asked for as padd asks for it.

#include "platform/seams/GameMenu.h"

#include <cutils/properties.h>

#include "FakeSys.h"

namespace nanoseam {

bool gameMenuActionPresent() { return true; }

bool mouseModeRowOffered() { return true; }

bool runGameMenuAction() {
    nanohost::recordSys("game-menu menu");
    if (property_get_bool("sys.thimsy.host.game_menu_raise", false)) {
        property_set("sys.gammaos.nano.qs_summon", "1");
        property_set("sys.gammaos.nano.show_overlay", "1");
    }
    return true;
}

}  // namespace nanoseam
