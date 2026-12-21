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

// The firmware's EmulatorPaths (nano/platform/seams/EmulatorPaths.h, CU-EMU-DEFS): the Android
// constants and checks the shared code used before, moved here verbatim. Nothing here changes what
// Android does.

#include "platform/seams/EmulatorPaths.h"

#include <errno.h>
#include <sys/stat.h>

#include <string>

#include <cutils/properties.h>

#include "NanoBiosWorker.h"
#include "NanoMenuUtils.h"      // isPrimaryStorageReady, readSelfMounts (romSeedReady)
#include "NanoScummvmList.h"
#include "NanoSystemsHeal.h"    // nanosys::drivesServed (romSeedReady)

namespace android {
bool nanoNetBridgeUp();   // NanoMenuSettings.cpp
}  // namespace android

namespace nanoseam {

namespace {

// drastic-nano's own data folder (NanoSdMove.cpp kDrasticNanoDefDir, NanoButtonMapReaders.cpp).
constexpr const char* kDrasticNanoDefDir = "/storage/emulated/0/drastic-nano";

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

}  // namespace

// NanoMenuPS3Data.h's text, unchanged (the translations key on it).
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

bool drasticFolderRows() { return false; }   // drastic-nano's gate (drasticNanoAvailable) decides alone

std::string drasticDataDir() {
    const std::string v = prop("persist.gammaos.drastic.data_dir");
    return !v.empty() && v[0] == '/' ? v : std::string(kDrasticNanoDefDir);
}

std::string drasticCheatsDir() {
    const std::string v = prop("persist.gammaos.drastic.cheats_dir");
    return !v.empty() && v[0] == '/' ? v : drasticDataDir() + "/cheats";
}

std::string contentExtensions(const std::string& /*coreSo*/, const std::string& /*package*/) {
    return std::string();   // the system's and the emulator catalog's lists decide, as before
}

void biosLayout(android::nanobios::Layout* /*layout*/) {}   // Android's places: the defaults

std::string biosManifestDir() { return android::nanobios::Layout().manifestDir; }

// NanoMenuRomSeed.cpp's install check and NanoRomSeed.cpp's writer files, before the seam (CU-W40-C1).
bool romSeedInstalled(const std::string& package) {
    struct stat st;
    return stat(("/data/data/" + package).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// NanoMenuRomSeed.cpp's readyForSeeding test, before the seam, unchanged: storage, the drives apps
// see and the bridge are up (a cold boot: the home starts before them).
bool romSeedReady() {
    return property_get_bool("sys.boot_completed", false) && android::isPrimaryStorageReady()
            && android::nanosys::drivesServed("/mnt/media_rw", android::readSelfMounts()) && android::nanoNetBridgeUp();
}

std::string romSeedSettingsFile(const std::string& package) {
    static const struct {
        const char* package;
        const char* file;
    } kFiles[] = {
        {"com.armsx2", "/data/data/com.armsx2/shared_prefs/ARMSX2.xml"},
        {"org.dolphinemu.dolphinemu",
         "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/Dolphin.ini"},
        {"org.azahar_emu.azahar",
         "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml"},
        {"me.magnum.melondualds",
         "/data/data/me.magnum.melondualds/shared_prefs/me.magnum.melondualds_preferences.xml"},
        {"com.seedlessds.app", "/data/data/com.seedlessds.app/shared_prefs/rom_library.xml"},
        {"com.joeysretro.joey64",
         "/data/data/com.joeysretro.joey64/files/datastore/launcher_settings.preferences_pb"},
        {"org.mupen64plusae.v3.fzurita", "/data/data/org.mupen64plusae.v3.fzurita/files/romInfoCache.cfg"},
        {"org.devmiyax.yabasanshioro2",
         "/data/data/org.devmiyax.yabasanshioro2/shared_prefs/org.devmiyax.yabasanshioro2_preferences.xml"},
    };
    for (const auto& f : kFiles)
        if (package == f.package) return f.file;
    return std::string();
}

// Android's apps read folders through grants: every writer keeps its Android form (CU-JOEY64-LINUX-5).
bool romSeedPlainFolders(const std::string& /*package*/) { return false; }

std::string romSeedVersionNoteFile(const std::string& package) {
    // YabaSanshiro 2's app_metadata.xml (NanoRomSeed.h mergeVersionNote; SYNC54 slice 2).
    return package == "org.devmiyax.yabasanshioro2"
               ? "/data/data/org.devmiyax.yabasanshioro2/shared_prefs/app_metadata.xml"
               : std::string();
}

// NanoMenuXmb.cpp's discLdciPath and discStatePath, before the seam: the Cube's RetroArch defaults.
std::string retroarchDefaultSaveDir() { return "/storage/emulated/0/RetroArch/saves"; }
std::string retroarchDefaultStateDir() { return "/storage/emulated/0/RetroArch/states"; }

}  // namespace nanoseam
