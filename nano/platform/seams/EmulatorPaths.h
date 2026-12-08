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

// The EmulatorPaths seam (CU-EMU-DEFS; nano/platform/seams/README.md): where an emulator's files are
// on this platform, for the shared code that reads or writes them. The firmware's answers are the
// Android constants the shared code used before, moved here verbatim (platform/firmware/
// EmulatorPaths.cpp); Linux's come from the emulator definitions (NanoEmuDefs.h) and the Linux
// layout (LIBRARY-FORMAT.md 4.15 to 4.19; platform/linux/EmulatorPaths.cpp); the host's are the
// firmware's (platform/host/EmulatorPaths.cpp).
//
// Every function may be called from any thread. None blocks for long: the Linux answers read the
// definitions once per process (at the first call) and a property, never per frame.
#pragma once

#include <string>

namespace android {
namespace nanobios {
struct Layout;   // NanoBiosWorker.h
}  // namespace nanobios
}  // namespace android

namespace nanoseam {

// ---- ScummVM's games (NanoScummvmList.h, E-24) ----

// `package` (a system's launch package) is the ScummVM whose game list Nano shows: the firmware's
// ScummVM app or its debug build; on Linux any package of a definition whose game_list is
// scummvm_ini.
bool scummvmListsGames(const std::string& package);
// Its settings file, which holds the game list: the firmware's /data/data/<package>/files/
// scummvm.ini; Linux's the definition's config.main (/storage/.config/scummvm/scummvm.ini,
// LIBRARY-FORMAT.md 4.19).
std::string scummvmIniPath(const std::string& package);
// The emulator is gone from this device, so its game list is emptied: the firmware's app data
// folder is missing; on Linux the definition is missing or not installed.
bool scummvmGone(const std::string& package);

// ---- DraStic's folders (S-1/drastic: the DraStic Data Folder and DraStic Cheats Folder rows) ----

// The rows are shown: on the firmware only with drastic-nano (the caller's existing gate), so
// false here; on Linux while a DraStic definition is installed and shown on this device.
bool drasticFolderRows();
// The folders a DS launch uses: the row's choice (persist.gammaos.drastic.data_dir, .cheats_dir),
// else the default: the firmware's drastic-nano folders, Linux's DraStic definition's folders. No
// caller yet: they are for LAUNCH-NANO. Linux's drastic-run keeps its own copy of the same defaults
// (CU-EMU-DEFS-7; test_emulator_defs.py checks the two agree).
std::string drasticDataDir();
std::string drasticCheatsDir();
// The rows' descriptions (NanoMenuPS3Data.h): the firmware's text unchanged, Linux's naming its own
// default folder. Address constants, so the static row tables take them.
extern const char kDrasticDataFolderDesc[];
extern const char kDrasticCheatsFolderDesc[];

// ---- Content extensions (C-7d/m3u: the multi-disc rule) ----

// The file types the emulator that runs `coreSo` (a RetroArch core, Nano's name for it) or
// `package` opens, as NanoDiscs' extsAccept reads them (".cue,.m3u"); "" when this platform leaves
// the choice to the system's and the catalog's lists (the firmware). Linux: the definitions'
// extensions, a core's from its core info file (read once per core).
std::string contentExtensions(const std::string& coreSo, const std::string& package);

// ---- The BIOS installer (S-29) ----

// Fills *layout (NanoBiosWorker.h) with this platform's places: the manifest's folder, how an
// emulator counts as installed, each slot's folder where it is fixed (Linux: under the card in use,
// nanoplat::Volumes::cardRoot), ScummVM's settings file and extra folder, and the folders installs
// may go to. The firmware leaves the defaults, which are Android's, and reads nothing.
void biosLayout(android::nanobios::Layout* layout);
// Where the BIOS installer's manifest (installed.json) and its reinstall marker are.
std::string biosManifestDir();

}  // namespace nanoseam
