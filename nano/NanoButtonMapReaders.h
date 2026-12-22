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

// The button map's per-emulator readers (button_map_overlay_plan.md §3): each reads the emulator's
// own binding files under ReaderEnv.root, exactly as the emulator would resolve them at its shipped
// version, and returns console button -> the inputs that press it. Files are apps' own (untrusted):
// every read is bounded, no link is followed, and malformed text gives defaults or "not mapped".
#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "NanoAppFiles.h"
#include "NanoButtonMap.h"

namespace android {
namespace bmap {

// One part of a combination: any of its inputs (a stick's four directions shown as the stick), and
// whether it is pressed once to turn it on and again to turn it off (Dolphin's toggle()).
struct ChordPart {
    std::vector<Input> any;
    bool toggle = false;
};
struct EmuBind {
    std::string id;            // anchor id ("btn-a", "dpad-up", "stick-l:up"), or "" for text rows
    std::string name;          // the console's name for it when not the art's ("Turbo B", "C-Up")
    std::vector<Input> in;     // any of these presses it; empty = unbound
    std::vector<std::vector<Input>> chords;   // or these held together ("L1 + A")
    std::vector<std::vector<ChordPart>> combos;   // or these parts held together ("R1 + Right stick")
    std::string keysFormat;    // the row's keys put into this ("Shown while %s held"), "" as they are
    std::string note;
    // Per-game labels (Row.control): the row's id ("" = id, else "name:" + name), the same control's
    // other ids, and Thimsy's shipped label (an arcade game's button name, a Wii game's action).
    std::string control;
    std::vector<std::string> aliases;
    std::string label;
    bool labelTranslatable = false;   // an arcade game's button name: translated as before (uiStrings())
};
struct ReadView {              // MapView, as a reader gives it
    std::string title, drawing, console;
    std::vector<EmuBind> binds;
    std::vector<std::string> headerNotes;
};
struct EmuHotkey {
    std::string action;        // English
    std::vector<Input> chord;  // all held, the last one pressed
    bool hold = false;         // the chord is held a while (RetroArch's Hold Start menu combo)
};
struct ReadResult {
    std::string console;       // system id of the console drawn ("" = keep the context's)
    std::string drawing;       // a drawing override ("" = the system's)
    std::string emulatorName;  // "RetroArch Snes9x", "PPSSPP"
    std::vector<EmuBind> binds;
    std::vector<EmuHotkey> hotkeys;
    Source source = Source::kUnknown;
    std::string notMappedWhere;
    std::vector<std::string> notes;
    std::vector<std::string> headerNotes;   // MapResult.headerNotes, before build() adds its own
    bool arcade = false;                    // a perGame core: build() adds the coin hint and players' note
    bool tableOnly = false;                 // no drawing (an arcade mahjong, keypad or gambling game)
    std::vector<ReadView> views;            // MapResult.views
    // The game's key in the labels file when the reader made it (Dolphin, from the disc it read), and
    // the user's labels when it read them (Dolphin's motion rows split by them): build() then reads
    // neither again.
    std::string gameKey;
    bool userLabelsRead = false;
    std::map<std::string, std::string> userLabels;
};

ReadResult readRetroArch(const ReaderEnv& env, const Context& ctx, const Catalog& cat);
ReadResult readPpsspp(const ReaderEnv& env, const Context& ctx);
ReadResult readDolphin(const ReaderEnv& env, const Context& ctx);
ReadResult readAzahar(const ReaderEnv& env, const Context& ctx);
ReadResult readFlycast(const ReaderEnv& env, const Context& ctx);
ReadResult readArmsx2(const ReaderEnv& env, const Context& ctx);
ReadResult readVita3k(const ReaderEnv& env, const Context& ctx);
ReadResult readWatermelonDs(const ReaderEnv& env, const Context& ctx);
ReadResult readDrasticNano(const ReaderEnv& env, const Context& ctx);
ReadResult readDrastic(const ReaderEnv& env, const Context& ctx);
// DraStic's Linux build: env.paths.drasticCfg (controls_a[...] keyboard keys, controls_b[...] the
// joystick's buttons and axes through env.paths.padKeys and padAbs).
ReadResult readDrasticCfg(const ReaderEnv& env, const Context& ctx);
// A PortMaster port (Linux): ctx.romPath is its launch script; the .gptk gptokeyb is given there
// (else the first in the port's folder) says which key or mouse action each pad button sends.
ReadResult readPortMaster(const ReaderEnv& env, const Context& ctx);
ReadResult readM64PlusFz(const ReaderEnv& env, const Context& ctx);
ReadResult readScummvm(const ReaderEnv& env, const Context& ctx);
ReadResult readSeedlessDs(const ReaderEnv& env, const Context& ctx);
ReadResult readHakuX(const ReaderEnv& env, const Context& ctx);
ReadResult readJoey64(const ReaderEnv& env, const Context& ctx);
ReadResult readYabaSanshiro2(const ReaderEnv& env, const Context& ctx);
// The reader for ctx.emulator; source kUnknown with a note for an emulator it does not know.
ReadResult readEmulator(const ReaderEnv& env, const Context& ctx, const Catalog& cat);

// ---- shared pieces, exposed for the tests ----

// A device path read under root: bounded (maxBytes; by default an app's settings file, which may
// hold the app's library: appdef::kMaxSettingsFile), regular file, no link followed in the app's
// folder. /sdcard and /storage/emulated/0 are read at /data/media/0, /data/user/0 at /data/data;
// with env.paths.plainPaths (Linux) every absolute path is read as it is named.
bool readAppFile(const ReaderEnv& env, const std::string& devicePath, std::string* out,
                 size_t maxBytes = appdef::kMaxSettingsFile);
// devicePath with the links Move Emulator Files to microSD leaves on its way (Dolphin's folders)
// replaced by the card folders they point to; "" when a link points anywhere but
// <card>/emulator_config.
std::string throughMoveLinks(const ReaderEnv& env, const std::string& devicePath);
// readAppFile at throughMoveLinks(devicePath).
bool readMovedAppFile(const ReaderEnv& env, const std::string& devicePath, std::string* out,
                      size_t maxBytes = appdef::kMaxSettingsFile);
// RetroArch-style "key = \"value\"" text: the value of the last line naming key ("" absent).
std::string cfgValue(const std::string& text, const std::string& key, bool* found = nullptr);
// An INI section's key ("" absent); section "" is before the first header.
std::string iniValue(const std::string& text, const std::string& section, const std::string& key,
                     bool* found = nullptr);
bool iniHasSection(const std::string& text, const std::string& section);
// A PSP disc's id ("ULUS10041") from an ISO's UMD_DATA.BIN or a PBP's PARAM.SFO; "" otherwise.
std::string pspDiscId(const ReaderEnv& env, const std::string& devicePath);
// A Dolphin game: its id and revision from the disc header (ISO, GCM, RVZ/WIA's copy of it, WBFS,
// CISO, GCZ's first block, stored or zlib; an .m3u's first disc), and Wii or GameCube by the header's
// magic; with no header (a .wad, or no disc), Wii when
// the file is a .wad or the system's name says Wii ("wii", "wiiware"), else GameCube.
struct DolphinDisc {
    std::string id6;   // "" unknown
    int rev = 0;
    bool isWii = false, isGc = false;
};
DolphinDisc dolphinDisc(const ReaderEnv& env, const std::string& romPath, const std::string& systemId);
// Dolphin's GameSettings files for a game, in the order Dolphin layers them (the last wins):
// <id1>.ini, <id3>.ini, <id6>.ini, <id6>r<rev>.ini.
std::vector<std::string> dolphinGameInis(const DolphinDisc& d);
// A Dolphin control expression read into b: inputs, | alternatives, & held together, toggle(),
// @(a+b) hotkeys, ! guards (left out) and !x alone ("Shown while x held"); any other form is shown as
// written, with the note "advanced".
void dolphinExpression(const std::string& expr, EmuBind* b);
// SeedlessDS's Linux key table (parity-17, DECISIONS.md CU-SEEDLESS-LINUX-3): each SDL game
// controller element, by SDL's name ("a", "x", "dpup", "lefttrigger"), and the Android key code the
// Linux frontend sends for it: the code Android's built-in pad gives at the same position
// (docs/linux/controls.md C-5A: a bottom 96, b right 97, x left 99, y top 100), so keymap.xml's codes
// mean the same buttons on both builds. The fork's linux/src/input.c holds the same table; the
// reader maps a code back through it (env.paths.sdlPads).
std::vector<std::pair<std::string, int>> seedlessSdlKeyTable();

}  // namespace bmap
}  // namespace android
