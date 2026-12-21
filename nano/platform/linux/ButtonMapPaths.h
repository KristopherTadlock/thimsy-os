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
// readers find RetroArch's, PPSSPP's, ScummVM's, DraStic's, SeedlessDS's and the ports' files on Thimsy Base, and
// the pad RetroArch, SDL and DraStic number their binds by. pathsFor is the pure part (tested by
// tests/buttonmappaths_test.cpp); padCodesAt and the seam's own function read the device.
//
// The standalones' places are the Linux layout's (HOME=/storage for every game, LIBRARY-FORMAT.md
// 4.18 and 4.19 on the EMU-DEFS branch). TODO(CU-EMU-DEFS merge): once NanoEmuDefs and the
// EmulatorPaths seam are on linux-next, take PPSSPP's config.home, ScummVM's settings file
// (nanoseam::scummvmIniPath) and DraStic's config.main from the definitions, keeping these as the
// fallback when no definition names them.
#pragma once

#include <string>
#include <vector>

#include "NanoButtonMap.h"
#include "NanoPlatform.h"

namespace nanolinux {
namespace buttonmap {

// The standalones' files with HOME=/storage (the definitions' config blocks).
extern const char kPpssppMemstick[];   // /storage/.config/ppsspp (PSP/SYSTEM/controls.ini inside)
extern const char kScummvmIni[];       // /storage/.config/scummvm/scummvm.ini
extern const char kDrasticCfg[];       // /storage/.config/drastic/config/drastic.cfg
// SeedlessDS's data folder (shared_prefs/keymap.xml, seedless_config.xml inside): its definition's
// config.home, as EmulatorPaths' seedlessDataDir gives it (parity-17).
extern const char kSeedlessData[];     // /storage/.config/seedlessds
// The system Ports shows PortMaster's launch scripts in (OA-22).
extern const char kPortsSystem[];
// One file per installed core, named as the core, holding the upstream commit it was built from.
// TODO(BMAP build step): linux/package/libretro/libretro.mk writes <core> with the package's
// _VERSION when the cores are pinned (decision I10; the versions are TODO there today). Until the
// files exist, the "Made for an earlier version of this core" note is never shown on Linux.
extern const char kCoreCommitDir[];
// RetroArch's udev joypad driver, which Buildroot's RetroArch (--enable-udev) uses on KMS.
extern const char kJoypadDriver[];

// The pad RetroArch's udev driver, SDL and DraStic read as player 1: Thimsy Gamepad.
struct PadCodes {
    std::vector<int> keys;   // EV_KEY codes it declares, ascending
    std::vector<int> abs;    // EV_ABS codes it declares, ascending
    android::bmap::DeviceId dev;
};
// What Thimsy Gamepad declares when its node can't be read (docs/linux/controls.md "Merge room":
// every gamepad.rst button, both sticks and the hat; L2 and R2 as ABS_Z and ABS_RZ and as keys).
PadCodes defaultPadCodes();

// The event node in a sys.thimsy.padd.player.<N> value ("<event node> <vendor>:<product> <name>"):
// "/dev/input/event7" for "event7" or "/dev/input/event7"; "" when there is none or it is not a
// /dev/input/event node.
std::string eventNodeOf(const std::string& playerValue);
// Reads a node's keys, axes and identity (EVIOCGBIT, EVIOCGID, EVIOCGNAME). False when it can't be
// opened.
bool padCodesAt(const std::string& node, PadCodes* out);

// The readers' places from RetroArch's files (Launcher::retroarchFiles) and player 1's pad.
// coreDir: the folder the launcher loads cores from (Launcher Options::coreDir).
android::bmap::ReaderPaths pathsFor(const nanoplat::RetroArchFiles& ra, const PadCodes& pad,
                                    const std::string& coreDir);

}  // namespace buttonmap
}  // namespace nanolinux
