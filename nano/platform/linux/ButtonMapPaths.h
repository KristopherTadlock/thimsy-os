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

// Linux's ButtonMapPaths (nano/platform/seams/ButtonMapPaths.h, CU-BMAP): where the button map's
// readers find RetroArch's, PPSSPP's, ScummVM's, SeedlessDS's, Flycast's, Mupen64Plus' and the ports'
// files on Thimsy Base, and the pad RetroArch and SDL number their binds by. pathsFor is
// the pure part (tested by tests/buttonmappaths_test.cpp); padCodesAt and the seam's own function
// read the device.
//
// The standalones' places come from the emulator definitions (NanoEmuDefs: each one's config
// block, and Mupen64Plus' --datadir), with the Linux layout's constants below as the fallback when
// no definition names them (HOME=/storage for every game, LIBRARY-FORMAT.md 4.18 and 4.19). The
// pad is the one in hand: the pad that pressed the chord (sys.gammaos.nano.bmap_dev), when that
// names a padd device, else player 1's (only player 1 opens the map).
#pragma once

#include <string>
#include <vector>

#include "NanoButtonMap.h"
#include "NanoEmuDefs.h"
#include "NanoPlatform.h"

namespace nanolinux {
namespace buttonmap {

// The standalones' files with HOME=/storage (the definitions' config blocks).
extern const char kPpssppMemstick[];   // /storage/.config/ppsspp (PSP/SYSTEM/controls.ini inside)
extern const char kScummvmIni[];       // /storage/.config/scummvm/scummvm.ini
extern const char kFlycastHome[];      // /storage/.config/flycast (emu.cfg, mappings/)
extern const char kFlycastSystemMappings[];  // /etc/flycast/mappings (the package's)
extern const char kM64Cfg[];           // /storage/.config/mupen64plus/mupen64plus.cfg
extern const char kM64DataDir[];       // /usr/share/mupen64plus (InputAutoCfg.ini)
// Each one's definition's config.home names it; these are the shipped definitions' values, for one that is
// not installed.
extern const char kYabasanshiro2Home[];  // /storage/.config/yabasanshiro2 (keymap_v2.json inside)
extern const char kSeedlessData[];     // /storage/.config/seedlessds (shared_prefs/keymap.xml, seedless_config.xml)
extern const char kJoey64Home[];       // /storage/.local/share/joey64 (JOEY64_HOME; files/controls/ inside)
extern const char kHakuxHome[];        // /storage/.local/share/hakux (HAKUX_HOME; files/controllers.json inside)
// The system Ports shows PortMaster's launch scripts in (OA-22).
extern const char kPortsSystem[];
// One file per installed core, named as the core, holding the upstream commit it was built from.
// TODO(BMAP build step): linux/package/libretro/libretro.mk writes <core> with the package's
// _VERSION when the cores are pinned (decision I10; the versions are TODO there today). Until the
// files exist, the "Made for an earlier version of this core" note is never shown on Linux.
extern const char kCoreCommitDir[];
// RetroArch's udev joypad driver, which Buildroot's RetroArch (--enable-udev) uses on KMS.
extern const char kJoypadDriver[];

// The pad RetroArch's udev driver and SDL read as player 1: Thimsy Gamepad.
struct PadCodes {
    std::vector<int> keys;   // EV_KEY codes it declares, ascending
    std::vector<int> abs;    // EV_ABS codes it declares, ascending
    android::bmap::DeviceId dev;
};
// What Thimsy Gamepad declares when its node can't be read (docs/linux/controls.md "Merge room":
// every gamepad.rst button, both sticks and the hat; no trigger axes on the shipped devices, so
// L2 and R2 are keys).
PadCodes defaultPadCodes();

// The event node in a sys.thimsy.padd.player.<N> value ("<event node> <vendor>:<product> <name>"):
// "/dev/input/event7" for "event7" or "/dev/input/event7"; "" when there is none or it is not a
// /dev/input/event node.
std::string eventNodeOf(const std::string& playerValue);
// Reads a node's keys, axes and identity (EVIOCGBIT, EVIOCGID, EVIOCGNAME). False when it can't be
// opened.
bool padCodesAt(const std::string& node, PadCodes* out);

// The event node of the pad sys.gammaos.nano.bmap_dev names ("vid:pid::name", as padd writes it),
// among padd's player values ("<event node> <vid>:<pid> <name>", sys.thimsy.padd.player.<N> in
// order); "" when it names no padd device, or that device has no node (a merged pad). The name
// padd writes may be cut short, so a player value whose name starts with it matches.
std::string nodeForBmapDev(const std::string& bmapDev, const std::vector<std::string>& playerValues);

// The key thimsy-prop boot writes the printed name of the handheld's button under (device.json's
// pad.labels, by the button's gamepad.rst name); "" for a code that is none of a pad's 13 buttons.
std::string buttonLabelKey(int evdev);

// The readers' places from RetroArch's files (Launcher::retroarchFiles), the pad in hand and the
// emulator definitions (emulatorDefinitions(); empty: the constants alone). coreDir: the folder
// the launcher loads cores from (Launcher Options::coreDir).
android::bmap::ReaderPaths pathsFor(
    const nanoplat::RetroArchFiles& ra, const PadCodes& pad, const std::string& coreDir,
    const std::vector<android::nanoemudefs::Definition>& defs =
        std::vector<android::nanoemudefs::Definition>());

}  // namespace buttonmap
}  // namespace nanolinux
