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

// Updater: the platform's half of System Update (NanoMenuOta.cpp; CU-UPDATER,
// docs/linux/DECISIONS.md, linux/docs/update.md). The flow and its dialogs are shared; where the
// update files are, how one is made safe to confirm, how it is installed and what happens once it
// is ready are the platform's.
//
//   Android (platform/firmware/Updater.cpp): what NanoMenuOta.cpp did before. *.zip in
//     /sdcard, /sdcard/Download and /data/gammaos_ota; the chosen zip unpacked into the private
//     kOtaPackageDir (NanoOtaCheck.cpp); the gammaos-ota hand-off (sys.gammaos.ota.theme, .package,
//     .autoinstall, .stageprog, .staged, then .prestage=1, which starts the flasher from init);
//     progress from sys.gammaos.ota.stageprog until sys.gammaos.ota.staged=1, then Nano releases
//     the panel and exits so the flasher can draw (Failed when the flasher ends before that); the
//     nano_ota wakelock.
//   Linux (platform/linux/Updater.cpp): *.update.tar on the data partition's emulated/0 (and its
//     Download) and at the top of every drive under /storage; "prepare" reads the file's manifest
//     only and writes the confirm's manifest.json into /run/thimsy/update (thimsy-update checks
//     every image as it writes it, so Nano copies nothing); staging writes sys.gammaos.ota.package and
//     the same sys.gammaos.ota.prestage=1, which Linux's control keys turn into thimsy-session's
//     "update" request (controlkeys.d/ota.inc); progress and refusals come from
//     sys.thimsy.update.state and .progress; once ready Nano restarts the device through its own
//     power-off path, and the start system installs it on the way (CU-ONE-COPY). No wakelock: the session dozes instead of
//     sleeping while it writes.
//   The host (platform/host/Updater.cpp): a fake with no update files that stages at once.
//
// The online check stays off on both builds (nano::kOnlineOtaEnabled, OA-16); its two calls are
// here so the shared flow names no platform's code.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "NanoOtaCheck.h"

namespace nanoseam {

// Where the storage-media browser looks (each folder's own files, not its subfolders) and the
// ending an update file's name has. Any thread; reads nothing.
struct UpdateSource {
    std::vector<std::string> dirs;
    std::string suffix;
};
UpdateSource updateSource();
// The message when the browser finds no update file: it names the platform's files and where to
// put them (Android's names a .zip).
const char* updateNotFoundText();

// The folder whose manifest.json the confirm reads once updatePrepare returned Ok (and that
// updateStage is given).
const char* updatePackageDir();

// Makes the chosen file safe to confirm and install (worker thread; blocks for as long as it
// takes, polling cancelled). Android unpacks it into updatePackageDir(); Linux reads its manifest
// and writes updatePackageDir()'s manifest.json. On anything but Ok the folder is left empty; Invalid
// may come with the sentence to show (OtaUnpackStatus::error).
nano::OtaUnpackStatus updatePrepare(const std::string& file, const std::function<bool()>& cancelled,
                                    const std::function<void(int)>& progress);
// Empties updatePackageDir() (a worker thread; NanoMenuOta.cpp serialises it with updatePrepare).
void updateDropPrepared();
// Startup: drops what a failed or abandoned update left in updatePackageDir().
void updateDropStale();

// The online check and download (worker thread). Off on both builds today.
bool updateCheckOnline(nano::OtaUpdateInfo& info);
bool updateDownload(const nano::OtaUpdateInfo& info, const std::function<void(int, const char*)>& progress);
// Where updateDownload leaves the package for updateStage.
const char* updateDownloadedPackage();

// Starts installing the prepared package (render thread; does not block). theme is "ps3", "dsi" or
// "" (Android's flasher draws in it). withoutWayBack: updateStageState asked, and the answer was yes.
void updateStage(const char* theme, const char* package, bool withoutWayBack = false);

// Ask: nothing was changed yet, and going on needs a yes (Linux: no room for a copy of the old system).
enum class UpdateStageState { Running, Ready, Failed, Ask };
// How the install goes (render thread, every frame of the "Preparing" screen; reads two or three keys).
// Running: percent is 0 to 100. Failed: error is the sentence to show. Ask: error is
// the question; a yes calls updateStage again.
UpdateStageState updateStageState(int* percent, std::string* error);

// The install is ready: true when Nano must release the panel and exit now (Android: the flasher
// takes over and restarts the device); false when Nano restarts the device itself (Linux).
bool updateFinish();

// Keeps the device from suspending while an update is checked, downloaded or prepared (render
// thread, on change only). False when the hold could not be taken.
bool updateHoldAwake(bool hold);

// What came of an update after the restart into it, until its notice is shown (render thread,
// polled every few seconds; reads a key and a file). Linux: sys.thimsy.update.result, which
// thimsy-session writes at Nano's first frame (installed:<version>; rolled-back:<version> when
// the new system did not start and the old one was put back; not-installed:<version> when the start
// system found the update's files changed and left the system as it was, and with no version when the
// start system never got to work); version is "" when the key names none. Android and the host: None, as before (the flasher's own screens say how it went).
// W40-D15d, CU-W40-D15-4.
enum class UpdateResult { None, Installed, RolledBack, NotInstalled };
UpdateResult updateResult(std::string* version);
// Its notice was shown: updateResult says None for the rest of this boot (Nano restarts after
// every game, so it is shown once, not at each return).
void updateResultShown();

}  // namespace nanoseam
