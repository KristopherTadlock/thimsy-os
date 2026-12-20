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

// The Control Center Screenshot tile's writer (parity-09): the plane hook's picture of the game's
// panel (RGBA8888 rows in a sealed memfd, display/DisplayOverlayPlane.h's `shot`) saved as
// Android's tile saves it -- Pictures/Screenshots/Screenshot_YYYYMMDD_HHMMSS.png in internal
// storage, no sound, no banner, failures logged only.
#pragma once

#include <cstdint>
#include <ctime>
#include <string>

namespace nanolinux {
namespace screenshot {

// Linux's internal storage, the stand-in for Android's /sdcard (DECISIONS.md CU-SESSION-SYS-6).
constexpr const char* kDefaultDir = "/storage/emulated/0/Pictures/Screenshots";

// Android's `Screenshot_$(date +%Y%m%d_%H%M%S).png`, local time. Pure.
std::string fileName(std::time_t when);

// Writes the fd's w x h RGBA8888 picture (stride bytes a row) as a PNG in dir (made if missing),
// atomically: a dot-prefixed temporary name, fsync, rename; a file of the same name is replaced,
// as `screencap -p` replaces it. Owner uid 1000 where the process may set it, as Nano's files
// are (CU-W40-D14-4). `when` names the file. false (logged) on any failure; the fd stays the
// caller's.
bool save(int fd, uint32_t w, uint32_t h, uint32_t stride, const std::string& dir, std::time_t when);

// save() into kDefaultDir on a worker thread, taking ownership of fd: the tap that asked for the
// shot never waits on the encode. One at a time is the caller's rule (the plane's pending shot).
void saveAsync(int fd, uint32_t w, uint32_t h, uint32_t stride);

}  // namespace screenshot
}  // namespace nanolinux
