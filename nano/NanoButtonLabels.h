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

// Per-game Button Map labels (wiibmap53, button_map_overlay_plan.md "Per-game labels"): what each
// console control does in one game ("Shake" -> "Spin", "Buttons/A" -> "Jump"), shown in the map's
// "In game" column and on the drawing's chips. Thimsy ships defaults (the arcade games' button names,
// the Wii games' actions in games.json); the user's own labels, typed in the map's edit mode, win over
// them and are kept per game in one JSON file:
//
//   {"version":1,"items":[{"game":"dolphin:RMG","title":"Super Mario Galaxy","rom":"...","updated":...,
//                          "labels":{"Shake":"Spin attack","Buttons/A":"Jump"}}]}
//
// in /data/system/nano_button_labels.json, or <ES-DE folder>/nano/button_labels.json when the library
// was moved to the card (persist.gammaos.nano.esde.dir set). Nano is the only writer.
// A file that is there but does not read or parse is never overwritten (the names.json rule).
// Pure (file I/O only on the paths given): host-tested, and shared with the Linux build (OA-4).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "NanoButtonMap.h"

namespace android {
namespace njson {
class Value;
}  // namespace njson
namespace bmap {
namespace labels {

constexpr size_t kMaxLabelChars = 24;                  // Unicode characters (owner question Q10)
constexpr size_t kMaxFileBytes = 4u << 20;             // the labels file is read whole, at map open
// The values in it (each about 100 bytes in memory): more than a file Nano wrote of that size can hold.
constexpr size_t kMaxFileValues = kMaxFileBytes / 16;
constexpr const char* kInternalPath = "/data/system/nano_button_labels.json";
constexpr const char* kEsdeRel = "nano/button_labels.json";   // under the ES-DE folder (store mode)
constexpr const char* kEsdeProp = "persist.gammaos.nano.esde.dir";

using LabelMap = std::map<std::string, std::string>;   // control id -> label

// A label as stored and shown: control characters and line ends dropped, whitespace trimmed and
// collapsed to single spaces, at most kMaxLabelChars characters (cut at a character boundary, never
// inside a UTF-8 sequence; a broken sequence's bytes are dropped). "" when nothing is left.
std::string cleanLabel(const std::string& text);

// The group a control belongs to: a Dolphin key loses its last "/Up", "/Down", "/Left", "/Right",
// "/Forward" or "/Backward" ("Nunchuk/Stick/Up" -> "Nunchuk/Stick", "Swing/Forward" -> "Swing");
// an anchor direction its ":dir" ("stick-l:up" -> "stick-l"), and "dpad-up/down/left/right" is
// "dpad". Any other control is its own group (returned unchanged).
std::string groupOf(const std::string& control);

// The label of a control in a map: the control itself, then each alias, then their groups. nullptr
// when none.
const std::string* lookup(const LabelMap& m, const std::string& control,
                          const std::vector<std::string>& aliases = std::vector<std::string>());

// One game's key in the labels file, "" when the game is not known (nothing to edit):
//   "dolphin:<id3>"  a Wii or GameCube disc with an id (every region shares it, as games.json does)
//   "psp:<disc id>"  a PSP game with a disc id (not a homebrew's stock one, which many share)
//   "arcade:<set>"   a game under an arcade core (fbneo, mamearcade, mame2003_plus)
//   "<system>:<stem>" any other ROM: the file name without folder and last extension, ASCII letters
//                    lower-cased, spaces collapsed, disc tokens ("(Disc 2)", "(Disk 2)", "(CD 2)",
//                    "(Disc 1 of 2)", "(Disc A)", "(Side B)") removed, so moving a file or any disc of a
//                    game keeps its labels. The system is the ROM's own (Context.keySystem: the game
//                    list's folder, the same from Game Options and over the running game), else the
//                    context's. A file name every game's folder has ("EBOOT.PBP", "disc.gdi",
//                    "Disc 1.chd") says nothing: the game's folder then names it. An item saved under
//                    such a name before that is read as the game's its "rom" names (the
//                    last one edited: the file kept no more)
//   "app:<package>"  an app with no ROM
// cat may be nullptr (the system id is then the context's, lower-cased).
std::string gameKey(const ReaderEnv& env, const Context& ctx, const Catalog* cat);
// A ROM path without the archive member RetroArch's history writes after it ("x.zip#x.sfc" is "x.zip").
// Only after an archive's extension: a '#' is also part of file names ("Game #2.sfc").
std::string withoutMember(const std::string& path);
// The file part of rule 5 ("Final Fantasy VII (Disc 2).chd" -> "final fantasy vii"); an archive's member
// ("Game.zip#Game.sfc", RetroArch's history) is the archive.
std::string romStem(const std::string& romPath);
// The key of an item of the file: its "game", with the file part as gameKey makes it now ("dreamcast:disc"
// is "dreamcast:crazy taxi" by the item's "rom", "snes:game.zip#game" is "snes:game").
std::string itemKey(const njson::Value& item);

// Where the labels file is: <esdeDir>/nano/button_labels.json when esdeDir (the property) is set,
// else kInternalPath.
std::string labelsPath(const std::string& esdeDir);

// ---- the file ----

enum class Status : uint8_t {
    kOk,
    kMissing,     // no file: no labels, and the first write creates it
    kDamaged,     // there, but unreadable, too big or not JSON: never written over
    kNewer,       // "version" > 1: read, never written
    kIoError,     // the write itself failed (the file is as it was)
    kNoGame,      // an empty game key
};
// English text for a failed write, for the editor's hint line ("" for kOk / kMissing).
const char* statusText(Status s);

// The labels of one game from the file's text. kOk with an empty map when it has none. rom: the game's file
// when it is known: labels typed for that file from another list are its labels too (Edit.rom likewise).
Status parseLabels(const std::string& text, const std::string& game, LabelMap* out,
                   const std::string& rom = std::string());
// The file's text with one game's labels changed: set (or, with an empty cleaned text, removed) the
// label of control; an item with no label left is removed. title is written for people (never a key), rom
// also finds the game's item (parseLabels), which keeps its list's key when game is only the folders' (a
// Quick Resume boot); unknown fields of the file and its items are kept. exists: whether there was a file
// (text is then its content). kOk with *out the new text.
struct Edit {
    std::string game, control, text, title, rom;
    int64_t now = 0;               // seconds since the epoch ("updated")
    bool resetGame = false;        // remove every label of the game (control and text ignored)
    // The user's labels of other ids removed in the same write (clearFor): a folded row's directions,
    // the group a row's label came from.
    std::vector<std::string> alsoRemove;
};
Status applyEdit(const std::string& text, bool exists, const Edit& e, std::string* out);

// The same on the file at path: read (bounded), parse, and for a write tmp + fsync + rename (and the
// folder's fsync), mode 0600. A missing folder is made for the card's nano/ folder only (the caller's
// ES-DE folder exists). An empty (or blank) file is no file: a write the card lost holds nothing, and
// the first save starts it again (the names.json rule). An edit that changes nothing writes nothing.
Status readLabels(const std::string& path, const std::string& game, LabelMap* out,
                  const std::string& rom = std::string());
Status writeEdit(const std::string& path, const Edit& e);

// Whether a labels file's text may be moved to the card (Move ES-DE to microSD): it parses and is not
// from a newer Thimsy (a version 2 file merged into the card's version 1 would lose its guard).
bool fileMovable(const std::string& text);

// ---- one row's edit (the editor; pure, review of wiibmap53) ----

// Whether the user's label a row shows comes from its group (or an alias's group), not from its own id
// or an alias: "Swing" labelled, the split "Swing forward" row showing it.
bool userLabelFromGroup(const LabelMap& user, const std::string& control, const std::vector<std::string>& aliases);
// The user's labels, besides the row's own id, that one row's edit removes so the result shows:
//   - the row's aliases (its own id wins anyway; a stale alias label would come back after a reset);
//   - a folded row (its id a group: "D-Pad", "dpad", "Swing"): every id of that group ("D-Pad/Up" ...),
//     so the whole group shows the new text, or Thimsy's after a reset;
//   - reset only: the group the label shown came from (userLabelFromGroup), so the reset is seen. Its
//     other directions lose that label too (they showed the same text).
std::vector<std::string> clearFor(const LabelMap& user, const std::string& control,
                                  const std::vector<std::string>& aliases, bool reset);

}  // namespace labels
}  // namespace bmap
}  // namespace android
