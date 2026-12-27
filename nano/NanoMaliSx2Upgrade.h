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

// The MaliSX2 Vulkan driver an earlier build put in the emulators, moved to the release this system
// image ships (owner 2026-12-16: "update to the latest MaliSX2"). First-boot setup puts the image's
// release in place on a fresh install (mods/45-dolphin-malisx2.sh, 45-armsx2-malisx2.sh,
// 47-hakux-folder.sh, 40-added-apps.sh); an install updated from an earlier build keeps what that
// build unpacked, as setup changes nothing an app already has. This does it for them, in place:
//
//   Dolphin  files/GPUDrivers/Extracted (its one custom driver): the library and meta.json replaced.
//            GFX.ini's DriverLibName stays as it is (every release's library is libvulkan_malisx2.so).
//   ARMSX2   files/drivers/<id>, the folder named for a release Thimsy shipped: its library and
//            meta.json replaced, the folder name kept, so the global and per-game customDriverId that
//            name it (and their copies on the card, NanoEmuSync) keep working with no settings edit.
//   hakuX    the package in its GPU driver list (Android/data/<pkg>/files/gpu_drivers) replaced by the
//            new zip; the driver in use (files/gpu_driver) moved too when it came from that package
//            (.hakux_package names it), its .hakux_package then naming the new zip.
//   /sdcard/GPU Drivers   Thimsy's copy of the earlier zip replaced by the new one.
//
// Only what is exactly a release Thimsy shipped is changed: a driver unpacked in place by its
// meta.json's packageVersion (with MaliSX2's vendor and library) and its library's CRC-32 (a build of the
// user's own from the same source has the same meta.json), a zip by its two members' CRC-32s.
// Anything else is the user's choice (another driver, a MaliSX2 release they added themselves, the
// system driver: no driver unpacked, or one unpacked but not picked) and is left as it is; a driver
// the user picked stays picked, as no setting is written. An app that is running is left until the
// next run (it may hold the driver open, and writes its own settings when it closes); so is the rest
// once a game starts (Env::stop), so nothing is written while a game is starting or running. Each file
// is written to a temp file and renamed over the old one, the library before meta.json and the hakuX
// marker last, so a run cut off part way is finished by the next; a temp file such a run left
// (appFileWrite's <name>.<pid>-<tid>.nanotmp, up to 13 MB) is removed by the next.
//
// No Android code: host tested (test/unit/NanoMaliSx2Upgrade_test.cpp). Nano runs it when the home
// starts and each time it is back at the home after a game (maliSx2UpgradeFollow, NanoMenuMaliSx2.cpp).
// Not in Android mode (Nano does not run there): such an install moves at its first start in Nano mode.
#pragma once

#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

#include "NanoBiosCatalog.h"   // ZipEntry
#include "NanoBiosUtil.h"

namespace android {
namespace malisx2up {

inline constexpr const char* kLib = "libvulkan_malisx2.so";   // every release's libraryName
inline constexpr const char* kMeta = "meta.json";
inline constexpr const char* kDolphin = "org.dolphinemu.dolphinemu";
inline constexpr const char* kArmsx2 = "com.armsx2";
inline constexpr const char* kHakux = "com.rfandango.haku_x";
inline constexpr const char* kHakuxMarker = ".hakux_package";   // hakuX's GpuDriverHelper PACKAGE_MARKER

// A MaliSX2 release an earlier Thimsy build shipped (mods/added-apps.txt's file line and
// 45-armsx2-malisx2.sh's DRIVER_ID of that build).
struct Release {
    const char* version;    // meta.json's packageVersion
    const char* zip;        // the zip's name in /system/etc, /sdcard/GPU Drivers and hakuX's list
    const char* armsx2Id;   // the folder ARMSX2 gives it (CustomDriver.makeId), under files/drivers
    uint32_t metaCrc;       // the CRC-32 of the zip's meta.json
    uint32_t libCrc;        // and of its library
};
const std::vector<Release>& earlierReleases();   // oldest first
const Release* releaseByVersion(const std::string& version);
const Release* releaseByZip(const std::string& zipName);

// The packageVersion a meta.json names when it is MaliSX2's (vendor "malisx2", library kLib); "" else.
std::string metaVersion(const std::string& metaJson);

// The release the image ships: the one malisx2-*.zip in etcDir that is not an earlier release, with a
// MaliSX2 meta.json and its library (ok false when there is none, or more than one).
struct Package {
    bool ok = false;
    std::string path, name, version, meta;
    uint32_t metaCrc = 0, libCrc = 0;
    nanobios::ZipEntry lib;
};
Package findPackage(const std::string& etcDir);

// Whether the zip at path holds exactly meta.json and kLib with these CRC-32s (from its directory).
bool zipIs(const std::string& path, uint32_t metaCrc, uint32_t libCrc);

struct Env {
    std::string root;                          // every fixed path is taken under it: "" on the device
    std::string etc = "/system/etc";           // under root
    std::function<bool(const std::string& pkg)> running;   // the app has a process
    nanobios::RunFn run;                       // restorecon after each write (unset: none)
    std::function<bool()> stop;                // a game is starting or running: write nothing more (kWaiting)
};

enum class Outcome {
    kNothing,   // nothing of an earlier release is left (or the image ships none to move to)
    kDone,      // moved what there was
    kWaiting,   // an app that has some is running: tried again at the next run
    kFailed,    // a write failed: tried again at the next run
};
struct Result {
    Outcome outcome = Outcome::kNothing;
    std::vector<std::string> changed;   // what was moved (the folder or zip, under root)
    std::vector<std::string> notes;     // why something was left
};
Result upgrade(const Env& env);

// Whether a leftover temp file of appFileWrite's for one of the driver's files (libvulkan_malisx2.so,
// meta.json, .hakux_package): <name>.<digits>-<digits>.nanotmp.
bool isLeftoverTemp(const std::string& fileName);

// On the device (NanoMenuMaliSx2.cpp): upgrade() in a thread, once storage is up, when the home starts
// with no game starting, and each time the overlay home is back at the home after a game, until a run
// finds nothing left or moves it all.
void maliSx2UpgradeFollow();

}  // namespace malisx2up
}  // namespace android
