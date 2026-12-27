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

// Thimsy's own per-game RetroArch remaps for the arcade cores (arcade_controls_plan.md §6, phase 5,
// D2 and D7): written just before Nano launches RetroArch with fbneo, mamearcade or mame2003_plus,
// only where the cores need evening out, and never over the player's own files:
//   - FinalBurn Neo's Neo Geo games with the NEOGEO mini layout (D2): input_libretro_device_p1 "517"
//     (Modern: A = Y, B = B, C = X, D = A); for the Neo Geo PCB sets (ms5pcb, svcpcb, kf2k3pcb),
//     whose Modern layout is their Classic one (FinalBurn Neo's HW_NEOGEO leaves them out), button
//     keys to the same layout instead (beside the device for Fight pad);
//   - libretro MAME's Neo Geo games whose button profile is layout B or C (Samurai Shodown, Last
//     Blade ...): button keys to the NEOGEO mini layout (or, with the Classic setting, every MAME Neo
//     Geo game's to Classic);
//   - MAME 2003-Plus's 6-button fighters: device "769" (6-Button: Y X L / B A R); its (mini) Neo Geo
//     games: button keys to the NEOGEO mini layout. Its Mortal Kombat games get nothing: MAME
//     2003-Plus numbers their buttons as its RetroPad device already places MAME's profile layout.
// Game Options > Arcade Layout picks per game: Auto (the above), Core default (nothing: the owned
// file goes) or Fight pad (FinalBurn Neo Modern 517, MAME 2003-Plus Fightstick 257; libretro MAME
// has no device types, so its games are offered Auto and Core default only).
//
// RetroArch gives a game without a remap of its own its content folder's, which for a game beside sf2.zip
// in a folder sf2 is Thimsy's file for sf2. Before such a game that file goes too; sf2's next start
// writes it again.
//
// Rules (§6.2): nothing while RetroArch runs (it writes its remaps when it closes); a game file only
// while no remap of the player's exists at game, content-folder or core level (they don't stack: a
// game file would hide them); Thimsy's game file is deleted at the next launch once the player has
// saved a folder or core remap; an Auto device type (517, 769) only while the player's settings set
// none of their own (input_libretro_device_p1 other than 1 in retroarch.cfg or a core, folder or game
// override: RetroArch applies the game remap after the overrides, so Thimsy's would replace it; Fight
// pad is the player's own choice in Nano and is written), and button keys only while that device type
// leaves the game's buttons where the keys expect them; nothing when one of those settings files is there
// but cannot be read; every write is recorded in the ownership sidecar (NanoOwnedFiles.h)
// with its keys, their values and the SHA-256 (keyed by remapRecordKey, so the record follows the
// remap folder when Move Emulator Files takes it to the card), and a file is changed or deleted only while it is
// still Thimsy's (ownsRemap): its text still has that hash, or it still sets those values and
// otherwise only what RetroArch's own save on exit adds as it was in force. RetroArch saves the
// remap in use again whenever a game closes (remap_save_on_exit, on by default), so the hash alone
// would hand the file to the player after one session. A file the player changed (RetroArch's Save
// Game Remap, or Quick Menu > Controls with that save on exit) sets something else and is theirs.
//
// Merge Controllers (controller_layout_plan.md §9.3) is to write a core remap of its own; when it
// lands, one writer must compose its keys and these into the same per-game file, or the core file
// would make this writer stand down (as for any core remap).
//
// The decisions are pure functions (host-tested, and the Linux build's to share); beforeLaunch is the
// thin runner over the files, POSIX only.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace android {
namespace nanoarcade {

// Settings > Gamepad Settings > Buttons > Neo Geo Layout: "mini" (D2's default) or "classic".
inline constexpr const char* kNeoLayoutProp = "persist.gammaos.nano.neogeo_layout";
// Game Options > Arcade Layout, per game set: {"<set>": "core" | "fight"} (Auto is no entry).
inline constexpr const char* kChoicesFile = "/data/system/nano_arcade_layouts.json";
// The ownership sidecar's owner name for these files.
inline constexpr const char* kOwner = "arcade-remap";

enum class NeoLayout : uint8_t { kMini, kClassic };
NeoLayout neoLayoutFrom(const std::string& prop);   // "classic" -> Classic, anything else mini (D2)

enum class Choice : uint8_t { kAuto, kCoreDefault, kFightPad };
const char* choiceId(Choice c);          // "auto", "core", "fight"
Choice choiceFrom(const std::string& id);
const char* choiceLabel(Choice c);       // "Auto", "Core default", "Fight pad" (translated by the menu)
Choice nextChoice(Choice c);             // Auto -> Core default -> Fight pad -> Auto
// The menu's cycle for a core: libretro MAME (no device types: its Fight pad is Auto) only Auto <->
// Core default; the others nextChoice(c).
Choice nextChoice(Choice c, const std::string& core);
// The choice as the menu shows it for a core: libretro MAME's stored Fight pad shows as Auto.
Choice shownChoice(Choice c, const std::string& core);
// The choice stored for a set; Auto when none (or the file is missing or bad).
Choice choiceFor(const std::string& file, const std::string& set);
// Stores it (Auto removes the entry). Replaced atomically, mode 0600. False when not written.
bool setChoice(const std::string& file, const std::string& set, Choice c);

// The cores this writer evens out (.so basenames) and their RetroArch library names (the remap
// folder's name); "" for any other core.
std::string libraryFor(const std::string& core);

// What the tables say about the game, for the decision.
struct GameFacts {
    std::string core, set;
    bool found = false;
    std::string cls;                    // "neogeo", "stick" ...
    int buttons = 0;
    std::string mameProfile;            // libretro MAME's profile-on layout ("neo", "fourb", "sf6", "mk"),
                                        // for MAME 2003-Plus the one MAME has for the same set
    std::vector<std::string> coreIds;   // the RetroPad id the core reads for game button 1, 2 ... in
                                        // the layout that applies (MAME: its profile-on one; MAME
                                        // 2003-Plus: RetroPad device 1's; FinalBurn Neo: Classic's);
                                        // "-" none
    bool modernIsClassic = false;       // FinalBurn Neo: the Modern device (517) reads the game's
                                        // buttons where Classic does, so it moves none of them
    bool punchKick = false;             // the game's buttons are named punches and kicks
};
// The game's facts from the arcade tables in arcadeDir (NanoButtonMapArcade.h); found false when
// the core has no table or the game is not in it.
GameFacts gameFacts(const std::string& arcadeDir, const std::string& core, const std::string& romPath);

// RetroArch settings, key -> value (unquoted).
using Settings = std::map<std::string, std::string>;

// The remap file Thimsy wants for the game: write false for none.
struct Wanted {
    bool write = false;
    std::string text;                   // the whole .rmp
    std::vector<std::string> keys;      // the settings it sets
    Settings values;                    // and their values
    std::string why;                    // for the log
};
Wanted wantedRemap(const GameFacts& g, NeoLayout neo, Choice choice, bool mameProfilesOn);

// The player's RetroPad position -> RetroPad id a remap sends, so that game button k (1-based) is on
// target[k] when the core reads game button k on coreIds[k-1]: the targeted positions, then the
// positions whose own id is now sent by another (a permutation, so no button is lost). Only the
// positions that change. Ids by RetroArch's order (b 0, y 1, select 2, start 3, ..., a 8, x 9, l 10,
// r 11, l2 12, r2 13, l3 14, r3 15).
std::map<int, int> buttonRemap(const std::vector<std::string>& coreIds, const std::map<int, std::string>& target);
int retroPadId(const std::string& name);   // "b" -> 0 ... "r3" -> 15; -1 when unknown

// What is there now, at the three levels RetroArch looks for a remap (game, content folder, core).
struct Existing {
    bool game = false, folder = false, core = false;
    bool gameOwned = false;             // the game file is still Thimsy's (ownsRemap)
    bool gameAsWanted = false;          // and it sets what is wanted now (as written, or as RetroArch
                                        // saved it again: setsOnly)
    std::string gameText;
};
enum class Act : uint8_t { kNone, kWrite, kDelete };
Act planRemap(const Existing& ex, const Wanted& w);

// RetroArch's save of the remap file in use (input_remapping_save_file, RetroArch 1.22.2), which runs
// whenever a game closes while remap_save_on_exit is on: written afresh (Thimsy's comment goes), with
// each button key that differs from the RetroPad's own id, and for every port up to input_max_users
// its device, analog-to-d-pad mode and remap port, and the turbo settings, all as they were in force.
// For a key such a save adds on its own: true, and *value the value it has when the player changed
// nothing (the setting in force, else RetroArch's default). False for any other key.
bool raSaveValue(const std::string& key, const Settings& inForce, std::string* value);
// Whether a remap's text sets exactly `values`, and every other key in it is one RetroArch's save adds
// with its value in force (raSaveValue), with no second line of a key that says otherwise and no remark
// after a value. False for empty values.
bool setsOnly(const Settings& values, const std::string& text, const Settings& inForce);
// The sidecar's key for Thimsy's remap file at `file` (RetroArch's remap folder/<library>/<name>.rmp):
// "retroarch-remaps/<library>/<name>.rmp", the same wherever the remap folder is. Move Emulator Files
// takes RetroArch's settings to the microSD card and back, rewriting input_remapping_directory and
// moving the .rmp files with it, so a record keyed by the full path would be lost at the move and the
// file would be the player's for good. A path without a library folder: the path itself.
std::string remapRecordKey(const std::string& file);
// Whether text is Thimsy's remap at `file` by its record in the sidecar (remapRecordKey; a record
// written under the full path before is read too): the hash of what was
// written, or the record's values as setsOnly takes them (RetroArch's save of it on exit). inForce:
// the game's settings as RetroArch layers them (retroarch.cfg, then the core, folder and game
// overrides). The test every change or deletion passes first.
bool ownsRemap(const std::string& sidecar, const std::string& file, const std::string& text, const Settings& inForce);

// ---- the runner ----

struct Launch {
    std::string core;                   // the .so basename ("fbneo")
    std::string romPath;
    std::string arcadeDir;              // the tables (Nano's first of /data/system and /system/etc)
    std::string raConfig;               // the retroarch.cfg the launch passes, "" RetroArch's default
    std::string defaultCfg;             // RetroArch's default retroarch.cfg
    std::string defaultCfgDir;          // its config folder for "default" (RetroArch/config)
    NeoLayout neo = NeoLayout::kMini;
    Choice choice = Choice::kAuto;
    bool retroarchRunning = false;
    std::string sidecar;                // NanoOwnedFiles.h kOwnedFile
    // A path as RetroArch's settings name it -> the path root reaches it at (nanora::raRawPath);
    // identity when unset (tests).
    std::function<std::string(const std::string&)> raw;
};
enum class Ran : uint8_t {
    kNotArcade,       // not one of the three cores, or no ROM
    kRetroArchRuns,   // not now: RetroArch writes its remaps when it closes
    kRemapsOff,       // auto_remaps_enable is off: RetroArch reads no remap
    kNothing,         // nothing wanted and nothing of Thimsy's there, the player's game file, or the
                      // player's own device type (an Auto write stands down)
    kKept,            // Thimsy's file is there and still the one wanted
    kWrote,
    kDeleted,         // Thimsy's game file went (a player's folder or core remap appeared, or not wanted),
                      // or the one RetroArch would have taken for this game as its folder's
    kFailed,
};
// The writer, just before a launch (NanoMenu's RetroArch launches, beside setLaunchGame). *why gets
// a line for the log. The caller holds nanora::kRaConfigLock.
Ran beforeLaunch(const Launch& l, std::string* why = nullptr);
// Deletes every file the sidecar records as this writer's that is still Thimsy's (its hash, or its
// values with RetroArch's save in inForce, ownsRemap); the number deleted. remapDir: RetroArch's
// remap folder now (input_remapping_directory), where a record by remapRecordKey is; a record under
// a full path is that path. A full reset: no menu calls it yet (OWNER_DECISIONS_44.md rr2-8); Core
// default in Game Options takes one game's. The caller holds nanora::kRaConfigLock.
int removeOwned(const std::string& sidecar, const std::string& remapDir,
                const std::function<std::string(const std::string&)>& raw = nullptr, const Settings& inForce = Settings());

}  // namespace nanoarcade
}  // namespace android
