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

// The firmware's GameMenu (platform/seams/GameMenu.h): Android has no request for one profile action
// (Back opens an app's own menu there), so the Quick Menu's "<Emulator> Menu" row never shows.

#define LOG_TAG "GammaOSNano"

#include "platform/seams/GameMenu.h"

#include <log/log.h>

namespace nanoseam {

bool gameMenuActionPresent() { return false; }

bool mouseModeRowOffered() { return false; }

bool runGameMenuAction() {
    ALOGW("game menu: no profile action request on this platform; nothing sent");
    return false;
}

}  // namespace nanoseam
