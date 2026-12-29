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

// Linux's Programs seam (platform/seams/Programs.h): the pieces its test drives without a device
// (tests/programs_menu_test.cpp).
#pragma once

#include <map>
#include <string>
#include <vector>

#include "Programs.h"
#include "platform/seams/Programs.h"

namespace nanolinux {
namespace programs {

constexpr const char* kStateKey = "sys.thimsy.programs.state";   // thimsy-update's, while it gets programs back
constexpr const char* kSourceFile = "programs-source";           // in updater::kPackageDir: the file they come from
constexpr const char* kNoticedFile = "programs-noticed";         // there too: emptyNotice was shown this start
// How long the copying may take to say its first word before it counts as not started.
constexpr int kStartTimeoutMs = 20000;

// Settings > Programs' rows of a look.
std::vector<nanoseam::programs::Row> rowsOf(const Snapshot& snap);

// The update files (their folders' own, newest first) to look in, and of those the one to take: a whole file of
// this version for this device, else the newest for this device that has programs in it, which thimsy-update then
// looks for by content. "" for none.
std::string pickSource(const std::vector<std::string>& dirs, const std::string& device, const std::string& version);

// The file that has every program of this system: "thimsy-linux-<version>-full-<device>.update.tar".
std::string fullFileName(const std::string& version, const std::string& device);

// The sentence for a program's `why` (programs.md 4.4), and for a reason the copying failed for (6.5), both in the
// player's language.
std::string whyText(const std::string& why, const std::string& name);
std::string failedText(const std::string& reason);

// Tests: other places than updater::kPackageDir and /storage, and another kStartTimeoutMs.
void usePlacesForTest(const std::string& packageDir, const std::string& storage, int startTimeoutMs);

}  // namespace programs
}  // namespace nanolinux
