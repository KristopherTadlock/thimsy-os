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

// The BIOS installer's worker (NanoMenu::biosWorker runs it): no Android UI code, everything outside
// it (programs run, the screen woken, free space) through Env, so host tests can run it on a tree
// of their own.
#pragma once

#include "NanoBiosCatalog.h"
#include "NanoBiosUtil.h"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace android {
namespace nanobios {

inline constexpr const char* kManifestPath = "/data/system/nano_bios/installed.json";
inline constexpr const char* kReinstallMarker = "/data/system/nano_bios/reinstall_pending";   // a reinstall an exit cut short
// Android's paths above; a platform's own are under Layout::manifestDir (the names below).
inline constexpr const char* kManifestName = "installed.json";
inline constexpr const char* kReinstallMarkerName = "reinstall_pending";

struct InstallProgress {
    bool running = false, done = false;
    int scanned = 0, total = 0;
    std::string current;
    int installed = 0, already = 0, unknown = 0, conflicts = 0;
    bool noneFound = false;   // nothing in the folder was recognised (not said after a cancel)
    std::vector<std::string> lines;
};

// The worker's state, shared with its thread so it outlives the menu if need be.
struct InstallShared {
    std::mutex mu;                                                    // guards the three below
    InstallProgress progress;
    bool busy = false, reinstallQueued = false;
    std::atomic<bool> running{false};                                 // launches wait; ~NanoMenu waits (bounded)
    std::atomic<bool> cancel{false};
    std::atomic<bool> closing{false};                                 // ~NanoMenu: nothing new starts
    std::string queuedRaConfig;                                       // the queued reinstall's retroarch.cfg (under mu)
};

// Where this platform keeps what the worker reads and writes (CU-EMU-DEFS; the EmulatorPaths seam's
// biosLayout fills it). The defaults are Android's, so a worker given none, and every firmware run,
// behaves as before.
struct Layout {
    std::string manifestDir = "/data/system/nano_bios";       // installed.json, reinstall_pending
    std::string packagesList = "/data/system/packages.list";  // "": installed decides
    // Whether an emulator (by its Android package, slotPackage) is on this device, when packagesList
    // is "" (Linux: its definition is there and installed). Unset there: none is. Never asked for a
    // slot with no package (the built-in DS player's): that one is never there.
    std::function<bool(const std::string& package)> installed;
    // A slot's folder where the platform fixes it, by slot name (retroarch, ppsspp_font, drastic,
    // flycast), used in place of what the app's own settings say. The RetroArch folder replaces
    // retroarch.cfg's system_directory (Linux points RetroArch there through its append config).
    std::map<std::string, std::string> slotDirs;
    std::string scummvmIni = "/data/data/org.scummvm.scummvm/files/scummvm.ini";   // appdef::kScummvmIni
    std::string scummvmExtraDefault = "/data/data/org.scummvm.scummvm/files/extra";   // extrapath when unset
    // YabaSanshiro 2's settings file, whose bios= names its BIOS (Linux: its definition's config.main,
    // from the definition its slot's folder came from). "": the Android app's SharedPreferences, and
    // where slotDirs fixes its folder, no setting at all.
    std::string yaba2Ini;
    // Folders installs may go to besides Android's (shared storage, a card that is in, the app's own
    // data): Linux's /storage.
    std::vector<std::string> allowedRoots;
    // The card in use where it is not under /mnt/media_rw (Linux: /storage/<id>): what the report calls the
    // microSD card when it is full. "": none, and on Android.
    std::string cardRoot;
};

struct Env {
    Layout layout;                         // this platform's places (Android's by default)
    std::string root;                      // every fixed path and allowed folder taken under it ("" on the device)
    RunFn run;                             // runArgv: am, restorecon, logcat, pidof
    Region region = REGION_USA;            // the recommended region for the locale
    std::function<void()> wake;            // the report is ready
    std::function<void()> wakeThrottled;   // progress
    // Free space instead of statvfs: false = not known.
    std::function<bool(const std::string& path, uint64_t* blockSize, uint64_t* avail)> freeSpace;
    // The drive a folder is on instead of stat's st_dev (tests: two drives on one file system).
    std::function<dev_t(const std::string& folder)> device;
    // Whether an emulator (its Android package) was left open behind the home, maybe with a game that is
    // not saved: it is not stopped and its settings are not written (it would write its own over them as
    // it closes). Its files still go in; the report says so and the next install sets it. Unset: none is.
    std::function<bool(const std::string& pkg)> keptOpen;
};

// One install (folder: the chosen folder) or reinstall from the manifest (raConfig: the retroarch.cfg
// launches use). True when a queued reinstall is to run next, its retroarch.cfg in *nextRaConfig.
bool runInstall(const Env& env, InstallShared& sh, const std::string& folder, bool fromManifest,
                const std::string& raConfig, std::string* nextRaConfig);

}  // namespace nanobios
}  // namespace android
