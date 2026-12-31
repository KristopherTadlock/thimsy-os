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

// D-pad defaults per platform and per game (docs/linux/DECISIONS.md CU-DPAD-AXIS-10 on): what the built-in
// D-pad is as a game starts, on a device that lacks a left stick. Nano knows the game, so it resolves the
// default here and publishes it (dpadaxis::kDefaultKey) with the launch; the pad daemons apply it. With a left
// stick nothing is published and nothing is shown. No Android dependency: host-tested.
//
// The order: the game's setting, the default shipped with the game (Thimsy's Wii layouts), the platform's
// setting, the platform's built-in default (Left Stick for kLeftStickPlatforms), the D-pad.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "NanoDpadAxis.h"

namespace android {
namespace dpaddefault {

// The player's choices. On this device only, as the per-game emulator picks: a card taken to another device
// does not carry them.
inline constexpr const char* kStoreFile = "/data/system/nano_dpad_defaults.json";
// The key of the game the last launch started, for the Quick Menu's row over it (every launch empties it).
inline constexpr const char* kRunningGameFile = "/data/system/nano_dpad_game.txt";
// "<key>\n<path>": the game Quick Resume runs, and the path this is true for.
inline constexpr const char* kQrGameFile = "/data/system/nano_qr_dpad.txt";

// The platforms whose built-in default is Left Stick (the owner's list: Dreamcast, Xbox, PS2, Dolphin's
// GameCube and Wii, PS Vita).
inline constexpr const char* kLeftStickPlatforms[] = {"dreamcast", "xbox", "ps2", "gc", "wii", "vita"};
bool leftStickPlatform(const std::string& platform);
// The platform of a system by its ROM folder, the second system it plays and its short name, in that order:
// the first that is one of kLeftStickPlatforms under any of its names, else the folder's own name.
std::string platformOf(const std::string& romDir, const std::string& shortname);
// "<platform>/<file name of the library entry>": a multi-disc game's playlist, never one of its discs. It stays
// the same as the ROMs move to the card or the folders change. "" without either.
std::string gameKey(const std::string& platform, const std::string& entryPath);
std::string platformOfKey(const std::string& key);

struct Store {
    std::map<std::string, dpadaxis::Mode> platforms, games;
    bool readable = true;   // false: the file is there and is not this store's; it is left alone
};
// An absent file is an empty store. A word that is no mode is left out.
Store load(const std::string& file);
enum class Section { Platform, Game };
// Sets (or, with no mode, removes) one choice: the file is read again under its lock first, as both Nano
// processes write it. False when it could not be saved, and for a file that is not this store's.
bool save(const std::string& file, Section section, const std::string& key, std::optional<dpadaxis::Mode> mode);
// The player's choice for key, when this device has that mode.
std::optional<dpadaxis::Mode> chosen(const Store& s, Section section, const std::string& key,
                                     const dpadaxis::Sticks& sticks);

// What a game starts with. game: "" for none (a platform's own value); shipped: the default shipped with it.
dpadaxis::Default resolve(const Store& s, const dpadaxis::Sticks& sticks, const std::string& platform,
                          const std::string& game, std::optional<dpadaxis::Mode> shipped);
// dpadaxis::kDefaultKey's value for a launch of that game by package: "" where defaults are not shown.
std::string published(const Store& s, const dpadaxis::Sticks& sticks, const std::string& platform,
                      const std::string& game, std::optional<dpadaxis::Mode> shipped, const std::string& package);
// And for an emulator opened with no game. platforms: those of the systems that launch package. Only when all of
// them are Left Stick platforms: the setting they all have, else Left Stick. "" otherwise (RetroArch, any app).
std::string publishedForApp(const Store& s, const dpadaxis::Sticks& sticks, const std::vector<std::string>& platforms,
                            const std::string& package);

}  // namespace dpaddefault
}  // namespace android
