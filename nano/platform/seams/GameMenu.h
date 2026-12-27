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

// GameMenu: runs the focused game's own menu action, the "menu" action of its hotkey profile, for the
// Quick Menu's "<Emulator> Menu" row (parity item 21, docs/linux/design/parity-21-seedlessds-screens.md
// section 4; DECISIONS.md CU-SEEDLESS-SCREENS-2; the row's rule is NanoQuickEmuMenu.h). The Quick Menu
// is already closed when it is called (NanoMenu::emuMenuOpenFromQuickMenu), so the action reaches the
// game itself, one overlay at a time.
//
// Each platform:
//   Android (platform/firmware/GameMenu.cpp): no request reaches PhoneWindowManager's
//     ThimsyHotkeyController for a single action, and no Android profile sets "menu_row" (Back opens
//     the app's menu there): gameMenuActionPresent() is false, so the row never shows, and
//     runGameMenuAction() logs and returns false.
//   Linux (platform/linux/GameMenu.cpp): thimsy-padd runs it (core/Router.h's tap requests). On the
//     input policy's tap connection (InputPolicy.h) Nano gives its intercept lease back ("intercept
//     off") and then asks for the action ("action menu", padd_settings.d/router.inc's
//     kTapActionRequest), in that order on the same connection; with no lease held, on the standby
//     connection or a new one. padd runs the profile's menu action once intercept is off and the game
//     has had kThawNs to thaw (HotkeyRouter::runAfterThaw).
//   The host (platform/host/GameMenu.cpp): records "game-menu menu" (FakeSys.h's record and a
//     {"ev":"sys"} event) and answers true; gameMenuActionPresent() is true. A scenario can have the
//     function button pressed right then (sys.thimsy.host.game_menu_raise).
//
// Beside it, Quick Menu > Controller's Mouse Mode row (CU-ARCD-PAD-MENUS-5): Linux offers it over any
// app or game but its browser (padd's Browser Mode has the cursor there, and Mouse Mode is off). Android
// has gammapad's Quick Settings tile and does not: its Quick Menu is unchanged.
//
// Threads: the main loop (the Quick Menu's row). Neither function blocks: the requests are
// non-blocking sends on a local socket.
#pragma once

namespace nanoseam {

// Whether this platform can run a game's profile action from the Quick Menu: the row shows only then.
bool gameMenuActionPresent();

// Whether the Mouse Mode row is offered over what is in front now.
bool mouseModeRowOffered();

// Asks for the focused game's "menu" profile action, giving the menu's hold on the pad back first.
// False when it could not be asked (no padd, the firmware); the caller tells the user.
bool runGameMenuAction();

}  // namespace nanoseam
