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

// Xbox-style triggers (xbox_triggers_plan.md, owner's "simpler plan"): the built-in pad (gammapad's
// "Xbox Wireless Controller") reports its triggers only as the axes AXIS_LTRIGGER 17 / AXIS_RTRIGGER
// 18 (plus BRAKE 23 / GAS 22), never as KEYCODE_BUTTON_L2 104 / R2 105. The emulators' saved trigger
// PINS on those two key codes can no longer fire; these steps move only them, so each emulator falls
// back to its own Xbox handling of the axes, and every other binding stays as the user left it:
//  - RetroArch: input_playerN_l2_btn "104" / r2_btn "105" (with no axis bind) become "nul", so the
//    pad's autoconfig ("Xbox Wireless Controller 2020.cfg": l2 +6, r2 +7) decides; any other bind on
//    104/105 with no axis (the state hotkeys Select + L2/R2, a player's own) moves to the axis +6/+7.
//    In both configs (default and launch) and every core/folder/game override under their
//    rgui_config_directory. One step for each config (its id names the config's path, so the card's
//    launch config is done once it is there, also when the first run found the card unmounted and
//    only the internal default; another card's config gets its own step). A config whose overrides are
//    on a card that is out is not recorded until they were seen.
//  - Dolphin: `Button L2` / `Button R2` become `Axis 17+` / `Axis 18+` in sections whose Device is the
//    pad (and in tokens qualified with it), in GCPadNew.ini, WiimoteNew.ini and Config/Profiles. One
//    step for each Config folder: Move Emulator Files puts one on the card, which may be out.
//  - PPSSPP: [ControlMapping] tokens 10-104 / 10-105 become 10-4034 / 10-4036 (the trigger axes), a
//    token already in the list dropped (Fast-forward and Pause already hold the axes).
//  - SeedlessDS: keymap.xml k_8 = 104 (DS L) / k_9 = 105 (DS R) cleared to -1 (its analog-trigger
//    path presses L/R from the axes); any other key or special on 104/105 is logged. Not when the
//    user turned that path off (_AnalogTriggers false in seedless_config.xml, kept by owner decision
//    D7): then L/R keep their key binds, so persist.gammaos.gamepad.digital_triggers=1 still brings
//    the old behaviour back (the step is still recorded: the binds are only kept, nothing is lost).
//    When the file is there but does not say, nothing is cleared and the step waits.
//  - YabaSanshiro 2: keymap_v2.json entries on 104/105 get the axis codes (0x80000000 | axis for a
//    button, 0x90000000 | axis for the analog L/R). A fresh install needs no seed: the app's own
//    default for an Xbox pad already puts L/R on AXIS_BRAKE/GAS (PadManagerV16.kt loadSettings).
//  - Azahar: a ZL/ZR (or L/R) bound to key 104/105 (its Auto-map does that every time it runs) moves
//    to the axis 17/18. Since 2127.0 its binds are in config/config.ini of its user folder ([Controls]
//    button_zl = engine:gamepad,code:104 becomes engine:gamepad,axis:17,threshold:0.5,direction:1), and
//    in the per-game files beside it (config/custom/<title id>.ini, which override it); before that, and
//    until 2127 has run once and moved them (GamepadHelper.migrateGamepadSharedPrefsToActiveSettings),
//    in its SharedPreferences (InputMapping_HostAxis_17/18, which the move reads). Both are done. Not
//    one-time: run at every provisioning, which is Nano's re-check after the user ran Auto-map (the
//    home screen comes back before the next game).
// Each one-time step is recorded in the ownership sidecar (NanoOwnedFiles.h) once its files were
// there, all could be listed and none failed, so it never runs again and a later choice of the user's stays. Never while
// the emulator runs (it writes its settings back when it closes). A recorded step costs only the
// sidecar check: its files are not read or listed (provisioning runs at every overlay raise too).
// Only while gammapad's virtual pad is really analog-only (padAnalogOnly: its node has no BTN_TL2 /
// BTN_TR2): on another identity preset (Xbox 360/One, DualShock, Switch Pro), with digital_triggers on
// or with gammapad off, 104/105 still arrive and the axes 17/18 may not, so nothing moves and no step
// is recorded; they run once the pad is analog-only.
// No Android dependency: host-tested.
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace android {
namespace trigpins {

inline constexpr int kKeyL2 = 104;   // KEYCODE_BUTTON_L2
inline constexpr int kKeyR2 = 105;   // KEYCODE_BUTTON_R2
inline constexpr int kAxisL = 17;    // AXIS_LTRIGGER
inline constexpr int kAxisR = 18;    // AXIS_RTRIGGER

// The sidecar's migration ids. RetroArch's is a prefix: "xbox_triggers_retroarch:<config path>" (the
// path as root reaches it, Places::raConfigs), one for each config.
inline constexpr const char* kRetroArchId = "xbox_triggers_retroarch";
std::string retroarchStepId(const std::string& config);
// Dolphin's is a prefix too, "xbox_triggers_dolphin_v2:<Config folder>". Earlier builds had one step for all
// the folders, and their records do not say which folders were there: up to test 57 "xbox_triggers_dolphin",
// also recorded on a Dolphin moved to the card whose files still named the old pad (slots56 had passed the
// linked folder by); in test 58 the bare "xbox_triggers_dolphin_v2". So neither counts, and each folder is
// done once more: that changes only pins on keys the pad does not have.
inline constexpr const char* kDolphinId = "xbox_triggers_dolphin_v2";
std::string dolphinStepId(const std::string& configDir);
inline constexpr const char* kPpssppId = "xbox_triggers_ppsspp";
inline constexpr const char* kSeedlessId = "xbox_triggers_seedlessds";
inline constexpr const char* kYabaId = "xbox_triggers_yabasanshiro2";

// ---- the text steps: each returns whether it changed the text; line ends (LF or CRLF) are kept ----

// A RetroArch config or override, its lines read as RetroArch reads them (nanora::cfgLine).
bool retroarchPins(std::string* text);
// A Dolphin GCPadNew.ini / WiimoteNew.ini / profile; padName is the pad's Android name (gammapad's
// persist.gammaos.gamepad.device_name, "Xbox Wireless Controller" by default).
bool dolphinPins(std::string* text, const std::string& padName);
// A PPSSPP controls.ini or per-game ini ([ControlMapping] only; a byte order mark is kept).
bool ppssppPins(std::string* text);
// Azahar's SharedPreferences (2126 and before). *left gets what could not move (an axis already bound
// to another button, a hotkey on 104/105).
bool azaharPins(std::string* text, std::vector<std::string>* left);
// Azahar's config.ini or a per-game config/custom/*.ini (2127.0 on, InputMappingSetting.kt): in
// [Controls], button_zl/zr/l/r on "engine:gamepad,code:104|105" become the axis 17/18 pressed past
// half way. *left gets what could not move (the axis already bound to another of its settings, a
// hotkey on 104/105).
bool azaharIniPins(std::string* text, std::vector<std::string>* left);
// SeedlessDS's keymap.xml. *left gets the other keys and specials on 104/105 (they cannot be pressed
// any more, and SeedlessDS captures keys only).
bool seedlessPins(std::string* text, std::vector<std::string>* left);
// Whether SeedlessDS's seedless_config.xml has its analog-trigger path on (_AnalogTriggers). Unset is on
// (the app's default; Nano's seedlessds.json rule sets it true when unset); kUnknown when the file
// names it in a form that is not read here.
enum class AnalogTriggers : uint8_t { kOn, kOff, kUnknown };
AnalogTriggers seedlessAnalogTriggers(const std::string& configText);
// YabaSanshiro 2's keymap_v2.json / keymap_player2_v2.json.
bool yabaPins(std::string* text);

// ---- the run over the files, from Nano's provisioning (NanoHotkeys.cpp); the caller holds
// nanora::kRaConfigLock ----

struct Places {
    std::vector<std::string> raConfigs;    // RetroArch's default and launch configs, as root reaches them
    std::string raDefaultConfigDir;        // the config folder "default" names, as root reaches it
    std::vector<std::string> dolphinConfigDirs;   // Dolphin's Config folders (through Move Emulator Files' links)
    // The sidecar's id, but for the Config folder, of the step that renames the old pad to padName in
    // Dolphin's files (dolwii::kSlots56Id): a folder waits until it is recorded. "": no such step.
    std::string dolphinRenameId;
    std::string ppssppSystemDir;           // PPSSPP's PSP/SYSTEM, where its memory stick is
    std::vector<std::string> seedlessKeymaps;     // SeedlessDS's shared_prefs/keymap.xml
    std::string seedlessConfig;            // SeedlessDS's shared_prefs/seedless_config.xml
    std::vector<std::string> yabaKeymaps;  // YabaSanshiro 2's keymap_v2.json, keymap_player2_v2.json
    std::string azaharPrefs;               // Azahar's default SharedPreferences
    // The config folder of Azahar's user folder (CITRA_DIRECTORY/config), as root reaches it; "" when
    // no user folder is set. Its config.ini and custom/*.ini.
    std::string azaharConfigDir;
    std::string padName = "Xbox Wireless Controller";
    std::string sidecar;                   // the ownership sidecar (nanoowned::kOwnedFile)
    std::set<std::string> running;         // packages with a process
    // gammapad's virtual pad has the trigger axes only (padAnalogOnly). False: run() does nothing.
    bool padAnalogOnly = true;
};

// Whether the virtual pad (the node with phys "gammapad-virtual") is analog-only, from its key bits:
// found, and neither BTN_TL2 nor BTN_TR2. gammapad strips both only where the identity's layout takes
// the trigger axes as Android's triggers and digital_triggers is 0 (identityTriggersAreAxes). No node
// (gammapad off or not up yet) is not analog-only.
inline bool padAnalogOnly(bool found, bool hasTl2, bool hasTr2) {
    return found && !hasTl2 && !hasTr2;
}

enum class Ran : uint8_t {
    kDone,          // ran now (changed lists what was written)
    kAlreadyDone,   // recorded before
    kRunning,       // the emulator is open: tried at the next provisioning
    kNoFile,        // none of its files there yet: tried again
    kFailed,        // a file could not be written, or not all of them be seen: tried again
};

struct Result {
    // RetroArch's is the sum of its configs' steps, Dolphin's of its folders': kFailed, then kRunning, kDone, kNoFile (a config
    // not there yet is tried again), kAlreadyDone.
    Ran retroarch = Ran::kNoFile, dolphin = Ran::kNoFile, ppsspp = Ran::kNoFile, seedless = Ran::kNoFile,
        yaba = Ran::kNoFile, azahar = Ran::kNoFile;
    std::vector<std::string> changed;   // the files written
    std::vector<std::string> notes;     // "<file>: <what was left>"
    size_t looked = 0;                  // configs read and folders listed to find the files (none
                                        // for a recorded step)
};

Result run(const Places& p);

}  // namespace trigpins
}  // namespace android
