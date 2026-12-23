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

// The host's EmulatorPaths (nano/platform/seams/EmulatorPaths.h, CU-EMU-DEFS): the firmware's answers,
// so the headless scenarios see Android's paths and rows as the shared code saw them before the seam.
// The host runs no emulator: no DraStic rows, and no extension list of its own.

#include "platform/seams/EmulatorPaths.h"

#include <errno.h>
#include <sys/stat.h>

#include <string>

#include <cutils/properties.h>

#include "NanoBiosWorker.h"
#include "NanoScummvmList.h"

namespace nanoseam {

namespace {

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

}  // namespace

const char kDrasticDataFolderDesc[] =
    "Where the DS core keeps your saves, save states and shader overrides. Default is drastic-nano on internal "
    "storage; pick any folder on internal storage, the SD card, removable media or a network share and DS games "
    "will read and write there. Existing files are not moved. Applies to the next game launch. Pick Use Default "
    "Folder to reset.";
const char kDrasticCheatsFolderDesc[] =
    "Where you can add your own DS cheat databases (usrcheat.dat files). Every file in this folder is merged with "
    "the built-in cheats when a DS game starts, and the in-game Cheats page can show built-in and custom cheats "
    "separately. Default is the cheats folder inside the DraStic data folder. Pick Use Default Folder to reset.";

bool scummvmListsGames(const std::string& package) { return android::nanoscummvm::isScummvmPkg(package); }

std::string scummvmIniPath(const std::string& package) { return android::nanoscummvm::iniPath(package); }

bool scummvmGone(const std::string& package) {
    struct stat st;
    return stat(("/data/data/" + package).c_str(), &st) != 0 && errno == ENOENT;
}

bool drasticFolderRows() { return false; }

std::string drasticDataDir() {
    const std::string v = prop("persist.gammaos.drastic.data_dir");
    return !v.empty() && v[0] == '/' ? v : std::string("/storage/emulated/0/drastic-nano");
}

std::string drasticCheatsDir() {
    const std::string v = prop("persist.gammaos.drastic.cheats_dir");
    return !v.empty() && v[0] == '/' ? v : drasticDataDir() + "/cheats";
}

std::string contentExtensions(const std::string& /*coreSo*/, const std::string& /*package*/) { return std::string(); }

void biosLayout(android::nanobios::Layout* /*layout*/) {}

std::string biosManifestDir() { return android::nanobios::Layout().manifestDir; }

// As Linux: the host seeds nothing, and RetroArch's "default" folders put files beside the content.
bool romSeedInstalled(const std::string& /*package*/) { return false; }
bool romSeedWriterOnPlatform(const std::string& /*package*/) { return true; }
// Never ready: the firmware's test (Android's storage and bridge keys) never passed on a host either.
bool romSeedReady() { return false; }
// The jail's drives are there from the start. The heal that asks waits for choicesReady() too, which
// only a scenario that wants it turns on (FakeEmulators.h).
bool romFoldersReady() { return true; }
std::string romSeedSettingsFile(const std::string& /*package*/) { return std::string(); }
bool romSeedPlainFolders(const std::string& /*package*/) { return false; }
std::string romSeedVersionNoteFile(const std::string& /*package*/) { return std::string(); }
std::string retroarchDefaultSaveDir() { return std::string(); }
std::string retroarchDefaultStateDir() { return std::string(); }

// SeedlessDS's folder as the firmware names it; the host lays out no DS app: no Io, nothing written.
std::string seedlessDataDir() { return "/data/data/com.seedlessds.app"; }
void dsLayoutPlaces(const std::string& /*pkg*/, android::nanodsl::Places* /*p*/) {}

}  // namespace nanoseam
