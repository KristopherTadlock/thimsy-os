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

// The Linux GameMenu (platform/seams/GameMenu.h): thimsy-padd runs the focused game's "menu" profile
// action, asked for on the input policy's tap connection (InputPolicy.h's requestGameAction: the
// lease given back, then "action menu", on the same connection).

#define LOG_TAG "ThimsyInput"

#include "platform/seams/GameMenu.h"

#include <cutils/properties.h>
#include <log/log.h>

#include "InputPolicy.h"
#include "thimsy/padd_protocol.h"   // kGameBrowserKey: thimsy-padd's rule for the same question

namespace nanoseam {

bool gameMenuActionPresent() { return true; }

// thimsy-padd keeps Mouse Mode off over the browser and with Controller Bindings off (Router::updateMouse).
bool mouseModeRowOffered() {
    return property_get_int32(thimsy::padd::kGameBrowserKey, 0) == 0 &&
           property_get_int32("sys.gammaos.bindings.enabled", 1) != 0;
}

bool runGameMenuAction() {
    nanolinux::input::LinuxInputPolicy* p = nanolinux::input::active();
    if (p == nullptr) {
        ALOGW("game menu: no input policy; the menu action not asked for");
        return false;
    }
    return p->requestGameAction("menu");
}

}  // namespace nanoseam
