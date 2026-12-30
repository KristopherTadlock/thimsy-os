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

// Linux's Updater (platform/seams/Updater.h; CU-UPDATER, linux/docs/update.md): the pieces of
// platform/linux/Updater.cpp its test drives without a device (tests/updater_test.cpp).
//
// The update file is thimsy-update's (linux/src/thimsy-update, MIT): a ustar archive whose first
// member, "manifest", holds key=value lines. This side reads only that member, from the format the
// docs give (I5: no code of thimsy-update is copied or linked), to show the confirm; thimsy-update
// checks everything again, and every image, when it installs.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "NanoOtaCheck.h"
#include "platform/seams/Updater.h"

namespace nanolinux {
namespace updater {

constexpr const char* kSuffix = ".update.tar";
constexpr const char* kPackageDir = "/run/thimsy/update";
constexpr const char* kStateKey = "sys.thimsy.update.state";
constexpr const char* kProgressKey = "sys.thimsy.update.progress";
constexpr const char* kPackageKey = "sys.gammaos.ota.package";
constexpr const char* kPrestageKey = "sys.gammaos.ota.prestage";
constexpr const char* kNoBackupKey = "sys.thimsy.update.nobackup";
constexpr const char* kCardLayout = "/usr/share/thimsy/card-layout";
constexpr const char* kResultKey = "sys.thimsy.update.result";
// In kPackageDir (nano's, on /run, so it goes at the next boot): the result whose notice was shown.
constexpr const char* kNoticedFile = "noticed";
// How long "queued" may stay before Nano says the session never took the update.
constexpr long long kQueuedTimeoutMs = 20000;

// The folders the browser scans under storage (normally /storage): the data partition's emulated/0
// and its Download, then each drive mounted at storage/<id> (every folder there but .config,
// emulated, self and the names starting with '.'), sorted.
std::vector<std::string> scanDirs(const std::string& storage);

// The manifest of an update file: the first member of its archive, which must be named
// "manifest" (a checked ustar header, at most 64 KiB). False with *err otherwise.
bool readManifest(const std::string& file, std::map<std::string, std::string>* kv, std::string* err);

// The confirm's manifest.json (the format NanoMenu::peekOtaManifest reads): the version and one
// partition per image, with its size.
std::string confirmJson(const std::map<std::string, std::string>& kv);

// Reads file's manifest, checks it is format 2 for this device, family and card layout, and writes dir's
// manifest.json and its "source" (the file's path, then its size and time). Invalid when it is
// not, with thimsy-update's reason in *reason ("" when the file cannot be read as an update file);
// Failed when dir cannot be written.
nano::OtaUnpackResult prepare(const std::string& file, const std::string& dir, const std::string& device,
                              const std::string& family, const std::string& layout, std::string* reason = nullptr);

// The file the prepared folder names ("" when none).
std::string preparedSource(const std::string& dir);
// Whether another file is at that path now than when it was prepared (its size or time differs). False
// when there is none: the session says that.
bool sourceChanged(const std::string& dir);

// Whether thimsy-update is writing another file than this one: state and package are
// sys.thimsy.update.state and sys.gammaos.ota.package as they are before file is staged.
bool otherBeingWritten(const std::string& state, const std::string& package, const std::string& file);

// The install's progress from the session's keys. queuedForMs: how long ago Nano asked.
nanoseam::UpdateStageState stageState(const std::string& state, const std::string& progress, long long queuedForMs,
                                      int* percent, std::string* error);

// The sentence for one of thimsy-update's reasons (linux/docs/update.md, "Reasons"): English, for trDyn,
// but in the player's language already where it has numbers or a version in it (space, start).
std::string reasonText(const std::string& reason);

// sys.thimsy.update.result's value as the seam's result: "installed:<version>", "rolled-back:<version>" or
// "not-installed:<version>". A version that is not 1 to 32 printable characters is left out ("").
nanoseam::UpdateResult parseResult(const std::string& value, std::string* version);
// Whether dir's noticed file holds value (its notice was shown this boot), and writing it there.
bool resultNoticed(const std::string& dir, const std::string& value);
void markResultNoticed(const std::string& dir, const std::string& value);

}  // namespace updater
}  // namespace nanolinux
