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

// DpadFiles: where Nano keeps the D-pad defaults' files (NanoDpadDefaults.h; CU-DPAD-AXIS-11). One list for every
// platform, in the header, as PrivatePlaces.h's: /data/system is Nano's own tree on Android and Linux alike.
#pragma once

namespace nanoseam {
namespace dpadfiles {

// The player's choices. On this device only, as the per-game emulator picks: a card taken to another device
// does not carry them.
inline constexpr const char* kStore = "/data/system/nano_dpad_defaults.json";
// The key of the game the last launch started, for the Quick Menu's row over it (every launch empties it).
inline constexpr const char* kRunningGame = "/data/system/nano_dpad_game.txt";
// "<key>\n<path>": the game Quick Resume runs, and the path this is true for.
inline constexpr const char* kQrGame = "/data/system/nano_qr_dpad.txt";

}  // namespace dpadfiles
}  // namespace nanoseam
