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

// The button map's per-game arcade layer (arcade_controls_plan.md §4, §7): the per-core tables
// tools/arcade-inputs writes (mods/buttonmap-arcade/*.tsv, installed in
// /system/etc/nano_xmb/buttonmap/arcade/), looked up by the ROM's zip name with a bounded binary
// search, and the RetroPad -> game button layout of a game for the core's device type or button
// profile setting. Pure C++17 and POSIX: no Android header, so the host tests and
// the Linux build share it.
//
// The table: one game per line, sorted by set name (bytes), header lines ("#key<TAB>value",
// "#layout<TAB>name<TAB>ids") first. A game line is set, parent, class, players, ways, buttons,
// layout, labels, extras (tab-separated, trailing empty fields left out), or "set<TAB>=parent"
// for a clone with its parent's controls. tools/arcade-inputs/merge.py documents the fields.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace android {
namespace bmap {
namespace arcade {

constexpr size_t kMaxLine = 1024;          // a longer line is a malformed table
constexpr size_t kBlock = 4096;            // each read
constexpr size_t kMaxHeader = 64u << 10;   // the header lines' bytes
constexpr uint64_t kMaxTable = 16u << 20;  // a larger file is not a table
constexpr size_t kMaxLabel = 32;           // a game's button name, in bytes (cleanLabel)

// The lower-cased file name of the ROM without folder and without ".zip" / ".7z" ("SF2.ZIP" ->
// "sf2"), as the arcade cores find the driver; "" when that is not a set name ([a-z0-9_], at most
// 64 characters), as for a folder, a CHD or homebrew with spaces in its name.
std::string arcadeKey(const std::string& romPath);

// The table file a core's games are in ("mame.tsv"), "" for a core with none.
std::string tableFor(const std::string& core);

struct ArcadeHeader {
    std::string core, lockSha256, soSha256, upstream, mame, generator, licence;
    uint64_t soSize = 0;
    // name -> its entries: RetroPad ids for game buttons 1, 2 ... ("-" none), then "pad=macro".
    std::map<std::string, std::vector<std::string>> layouts;
    uint64_t dataStart = 0;            // the first game line's offset
};

struct ArcadeGame {
    std::string set;                   // as looked up (a clone keeps its own name)
    std::string parent;                // "" none
    bool viaParent = false;            // the fields are its parent's line (a "=parent" clone)
    std::string cls;                   // "stick", "neogeo", "dial", "lightgun" ... (merge.py)
    int players = 0, ways = 0;
    int buttons = 0;
    bool buttonsKnown = false;         // buttons is the highest index ("N"), not only a count ("~N")
    std::map<std::string, std::string> layout;   // "on"/"off", "c"/"m"/"6", "dev" -> layout name
    std::vector<std::string> labels;   // game button k's name at k-1, "" generic
    std::vector<std::string> extras;   // "pad=text", "l_x=text", "keyboard", "names=thimsy", "names=fbneo:SET"
};

enum class Lookup : uint8_t {
    kFound,
    kNotFound,     // a well-formed table without the game
    kNoTable,      // no file, or not a regular file
    kBadTable,     // malformed or unsorted where the search went, or a "=parent" chain
};

// The table's header lines. False when the file is not a table.
bool readArcadeHeader(const std::string& path, ArcadeHeader* out);
// The game's line: a binary search with reads of at most kBlock bytes, nothing kept in memory; a
// "=parent" line is followed one step only. *hdr gets the header when given.
Lookup lookupArcadeGame(const std::string& path, const std::string& set, ArcadeGame* out,
                        ArcadeHeader* hdr = nullptr);
// The same over a table's text (the tests, and what the file holds).
Lookup lookupArcadeText(const std::string& text, const std::string& set, ArcadeGame* out,
                        ArcadeHeader* hdr = nullptr);

// FinalBurn Neo's device types (retro_input.h): input_libretro_device_p1 1 (RetroArch's plain
// RetroPad, no .rmp) and 5 are Classic, 517 Modern, 261 the 6-Button Panel.
enum class FbneoDevice : uint8_t { kClassic, kModern, kSixButton, kOther };
FbneoDevice fbneoDevice(int id);

struct ArcadeLayout {
    bool ok = false;
    std::string name;                         // the header layout used
    std::map<std::string, int> button;        // RetroPad id -> game button (1-based), its first
    // A RetroPad button's further game buttons, in the layout's order: FinalBurn Neo puts two on one in
    // a few games (Forgotten Worlds' "No Attack" and "Turn - (digital)" on B), and a player's own
    // MAME settings can (applyMameCfg); MAME's tables never do.
    std::vector<std::pair<std::string, int>> more;
    // The layout's numbered entries in order: the RetroPad id the core reads for its button 1, 2 ...
    // ("-" none), whatever the game has. libretro MAME's joystick button j (JOYCODE_1_BUTTONj) is
    // joy[j-1] (input_retro.cpp: items ITEM_ID_BUTTON1 + j read button_mapping[j], 7 and 8 L3 and R3).
    std::vector<std::string> joy;
    std::map<std::string, std::string> macro; // RetroPad id -> a macro or button with no number ("ABC",
                                              // "3x Punch", the Neo Geo's "Select"), cleaned
    // The game's extras, cleaned: a RetroPad id ("r2") or an analog axis ("l_x", "r_y") -> what it
    // does ("Accelerate", "Fire Left / Right"); for any device.
    std::map<std::string, std::string> extra;
    bool keyboard = false;                    // the game needs a keyboard (its "keyboard" extra)
};
// RetroPad -> game button for this core and setting: mamearcade by its button profiles option
// (on / off), mame2003_plus by its device type (1, 257, 513, 769; anything else is 1), fbneo by
// its device type (fbneoDevice: 1, RetroArch's plain RetroPad when no .rmp sets one, and 5 are
// Classic; 517 Modern; 261 the 6-Button Panel). Only buttons 1..game.buttons when they are known.
ArcadeLayout layoutFor(const ArcadeGame& game, const ArcadeHeader& header, const std::string& core,
                       int device, bool profilesOn);

// A name as the panel shows it: "P1 " / "1P " and MAME 2003-Plus's "B1: " stripped, spaces trimmed
// and collapsed, at most kMaxLabel bytes (cut at a character boundary, not inside a UTF-8
// sequence); "" when nothing is left.
std::string cleanLabel(const std::string& label);
// Game button k's name (1-based), cleaned; "" when the table gives none.
std::string gameLabel(const ArcadeGame& game, int k);

// The table was made for another build of the core: the installed core at soPath is a regular file
// whose size is not the header's #soSize. False when either is unknown (no #soSize, or the file can't
// be stat'ed: Nano may not see RetroArch's core folder). Never reads or hashes the file.
bool madeForAnotherCore(const std::string& soPath, uint64_t soSize);

// The words the panel says for a class ("Spinner", "Needs a keyboard"); "" for a stick and buttons.
std::string classWords(const std::string& cls);

// ---- phase 4: the panel's drawing and header notes (arcade_controls_plan.md §7.4) ----

// The drawing for a game's panel class: "neogeo"; "twinstick", "dial", "trackball", "lightgun",
// "driving", "flight" (an analog stick); "" (the table only) for mahjong, keypad and gambling; else
// "arcade1".."arcade4" by the game's buttons (a count is enough here) and "arcade6" for five or more.
std::string drawingFor(const ArcadeGame& game);
// The header's notes for a game, in this order: "4-way stick" / "2-way stick" (its ways), "Spinner:
// left stick" (a dial), "Aim: right stick" (a twin stick whose right stick aims or fires: MAME's,
// which names no axis, or one whose right-stick extras say Fire / Aim / Shoot / Direction), "Needs a
// keyboard" (mahjong, keypad, or a game with the "keyboard" extra), "Not supported on a controller"
// (gambling).
std::vector<std::string> headerNotes(const ArcadeGame& game, const ArcadeLayout& layout);

// ---- phase 5: libretro MAME's own input settings (cfg/<set>.cfg, §7.5) ----

constexpr size_t kMaxMameCfg = 256u << 10;   // a larger cfg is not read

// Where libretro MAME keeps its cfg folder: the save folder RetroArch gives the core
// (runloop_path_set_redirect at v1.22.2: savefile_directory, the content's folder when that is empty
// or savefiles_in_content_dir is on, then the content folder's name when
// sort_savefiles_by_content_enable, then the core's library name when sort_savefiles_enable, on by
// default) + "/mame/cfg" (retro_init.cpp Set_Path_Option: <save dir>/mame/cfg).
struct SaveDirInputs {
    std::string savefileDirectory;   // retroarch.cfg's value; "" or "default" = defaultDir
    std::string defaultDir;          // RetroArch's default save folder (RetroArch/saves)
    bool sortByCore = true;          // sort_savefiles_enable
    bool sortByContent = false;      // sort_savefiles_by_content_enable
    bool inContentDir = false;       // savefiles_in_content_dir
    std::string romPath;
    std::string library;             // the core's library_name ("MAME")
};
std::string mameCfgFolder(const SaveDirInputs& in);

// One P1 button's setting in a MAME cfg: the joystick buttons j (JOYCODE_1_BUTTONj) that press game
// button k on their own, one per "OR" alternative; none when its sequence has none (NONE, a key, another
// pad: not on the pad in hand; two buttons held together: neither presses it alone).
using MameCfgButtons = std::map<int, std::vector<int>>;   // k -> its j's
// The <port type="P1_BUTTONk"> entries of a cfg's <system name="..."> (the game's set, or "default")
// with a <newseq type="standard">: a bounded scan of the text without its comments, not an XML parser
// (this file needs no tinyxml2). Of two entries for one button the last counts. False when the text is
// not a MAME cfg (no <mameconfig>, a tag that never closes, the system missing, or larger than
// kMaxMameCfg): then nothing changes.
bool parseMameCfg(const std::string& text, const std::string& system, MameCfgButtons* out);
// The layout with the cfg's buttons applied: game button k is pressed by RetroPad joy[j-1] for each of
// its j instead (none: by nothing). Two game buttons on one pad button are both kept (button and more):
// MAME presses both, and saves only the port the player changed. buttons: the game's highest button when
// known (-1: not known); a P1_BUTTONk past it is not the game's and changes nothing (default.cfg holds
// the changes for every game, so a 2-button game must not get a "Button 3" over its button 1). True when
// anything changed.
bool applyMameCfg(const MameCfgButtons& cfg, ArcadeLayout* layout, int buttons = -1);

// ---- build 44: a name for each RetroPad button (RetroArch's Quick Menu) ----

// What each RetroPad button does in the game with this layout, by RetroArch's names for the pad:
// "b", "a", "y", "x", "l", "r", "l2", "r2", "l3", "r3" -> the game button it presses by its name
// (gameLabel; of two on one pad button the first), else "Button k"; a macro or a button with no number ("3x Punch", "AB", "Select"); an
// extra on a pad (MAME's pedals: "r2" -> "Accelerate"). "select" -> "Coin", "start" -> "Start".
// "up", "down", "left", "right" -> the stick's directions in words, or the class's control (a dial's
// or a wheel's left and right: "Spinner", "Steering wheel"; a trackball's or a gun's four: "Trackball",
// "Light gun"). "l_x", "l_y", "r_x", "r_y" -> an analog extra ("Steering", "Fire Left / Right"). A pad
// that does nothing in the game is left out. A game whose button positions are not known ("~N") names
// its first N buttons by number. Empty when the layout is not ok. Thimsy's MAME wrapper core
// (tools/arcade-core-wrap in the build repo; a documented option the image does not ship) would send
// these to RetroArch.
std::map<std::string, std::string> retroPadNames(const ArcadeGame& game, const ArcadeLayout& layout);

// The core file a table's #soSize describes: coresDir + "/" + core + "_libretro_android.so", or, when
// that file is Thimsy's names wrapper (a regular file smaller than kMaxWrapper) and
// coresDir/thimsy-real/ holds a regular file of the same name, that file (the unmodified core the
// wrapper loads). "" for a core that is not a plain name. lstat only: never reads the files.
constexpr uint64_t kMaxWrapper = 16u << 20;
std::string installedArcadeCore(const std::string& coresDir, const std::string& core);

// ---- build 44, plan §15.6: names beyond the core's own (the owner's answer A, 2026-12-02) ----

// Where a game line's names come from, by its "names=" extra: the core's own source (no extra),
// Thimsy's own names in the line's labels ("names=thimsy"), or FinalBurn Neo's names of a set in
// fbneo.tsv ("names=fbneo:SET": the core's table holds only that mark, never FinalBurn Neo's text;
// the build repo's merge.py writes it only for reviewed Capcom sets whose buttons FinalBurn Neo reads
// from the same bits as the core numbers them). *fbneoSet gets SET.
enum class NamesFrom : uint8_t { kCore, kThimsy, kFbneo };
NamesFrom namesFrom(const ArcadeGame& game, std::string* fbneoSet = nullptr);
// FinalBurn Neo's names onto a game marked "names=fbneo:SET": fb is fbneo.tsv's line for SET. True,
// and game->labels replaced, when fb has the game's known number of buttons and names of its own
// (not Thimsy's); false leaves the game as it was.
bool borrowFbneoNames(const ArcadeGame& fb, ArcadeGame* game);
// The header's note on where the names come from: "Button names from FinalBurn Neo" (kFbneo),
// "Button names written by Thimsy" (kThimsy); "" for the core's own names, or when the game shows no
// name (a count only, or every label empty).
std::string namesNote(NamesFrom from, const ArcadeGame& game);

}  // namespace arcade
}  // namespace bmap
}  // namespace android
