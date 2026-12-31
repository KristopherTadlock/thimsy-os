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

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "NanoDpadAxis.h"
#include "platform/seams/DpadFiles.h"

namespace android {
namespace dpaddefault {

// The files (platform/seams/DpadFiles.h): the player's choices, the running game's key, Quick Resume's.
inline constexpr const char* kStoreFile = nanoseam::dpadfiles::kStore;
inline constexpr const char* kRunningGameFile = nanoseam::dpadfiles::kRunningGame;
inline constexpr const char* kQrGameFile = nanoseam::dpadfiles::kQrGame;

// The platforms whose built-in default is Left Stick (the owner's list: Dreamcast, Xbox, PS2, Dolphin's
// GameCube and Wii, PS Vita).
inline constexpr const char* kLeftStickPlatforms[] = {"dreamcast", "xbox", "ps2", "gc", "wii", "vita"};
bool leftStickPlatform(const std::string& platform);
// The platform of a system by its ROM folder, the second system it plays and its short name, in that order:
// the first that is one of kLeftStickPlatforms under any of its names, else the folder's own name.
std::string platformOf(const std::string& romDir, const std::string& shortname);
// "<platform>/<the library entry's path inside its system's folder romDir>": a multi-disc game's playlist, never
// one of its discs. It stays the same as the ROMs move to the card. An entry under no folder of that name has its
// folder and file name. "" without a platform or a file name.
std::string gameKey(const std::string& platform, const std::string& entryPath, const std::string& romDir);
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
// And for an emulator opened with no game. platforms: those of the systems that launch package (none for Vita3K,
// which has no system: PS Vita). Only when all of
// them are Left Stick platforms: the setting they all have, else Left Stick. "" otherwise (RetroArch, any app).
std::string publishedForApp(const Store& s, const dpadaxis::Sticks& sticks, const std::vector<std::string>& platforms,
                            const std::string& package);

// kRunningGameFile's lines: the game the last launch started, and the app it runs in.
struct Running {
    std::string key, package, romDir, disc;
};
// False with no game.
bool parseRunning(const std::string& text, Running* out);
// Whether that game is what runs behind the menu: behind is the package of the app there. The file is emptied by
// Nano's own launches only, so another app opened without Nano leaves the last game's lines.
bool runningBehind(const Running& r, const std::string& behind);

// The defaults shipped with games, by disc, so a menu need not read a disc again.
class ShippedCache {
public:
    // False: the disc could not be read, and it is asked again the next time.
    using Read = std::function<bool(std::optional<dpadaxis::Mode>*)>;
    using Run = std::function<void(std::function<void()>)>;
    // later: READ must not run on the caller's thread (a network share, whose server may not answer). RUN takes
    // it to another, and nothing is known meanwhile. The cache must outlive what RUN was given.
    std::optional<dpadaxis::Mode> get(const std::string& key, bool later, const Read& read, const Run& run);

private:
    void readAndKeep(const std::string& key, const Read& read);
    std::mutex mMutex;
    std::map<std::string, std::optional<dpadaxis::Mode>> mKnown;
    std::set<std::string> mPending;
};

}  // namespace dpaddefault
}  // namespace android
