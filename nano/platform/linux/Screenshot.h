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
// Android's tile saves it -- Pictures/Screenshots/Screenshot_YYYYMMDD_HHMMSS.png, no sound, no
// banner, failures logged only. On the card, as saves are (CU-CARD-FILES-17); in internal storage with none.
#pragma once

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

namespace nanolinux {
namespace screenshot {

// Linux's internal storage, the stand-in for Android's /sdcard (DECISIONS.md CU-SESSION-SYS-6).
constexpr const char* kDefaultDir = "/storage/emulated/0/Pictures/Screenshots";

// Android's `Screenshot_$(date +%Y%m%d_%H%M%S).png`, local time. Pure.
std::string fileName(std::time_t when);

// Writes the fd's w x h RGBA8888 picture (stride bytes a row) as an opaque RGB PNG in dir (made
// if missing; the 4th byte of each pixel is dropped, as Android's screencap of the display is
// opaque), atomically: a dot-prefixed temporary name of this call's own (O_EXCL), fsync, rename; a
// file of the same name is replaced, as `screencap -p` replaces it, and two calls of the same
// second each leave a whole file. The file and the folders it made are given uid 1000 where the
// process may, as Nano's files are (CU-W40-D14-4). `when` names the file. false (logged) on any
// failure; the fd stays the caller's.
bool save(int fd, uint32_t w, uint32_t h, uint32_t stride, const std::string& dir, std::time_t when);

// Where a picture goes on the card (Volumes::emulatorCard()'s path): Pictures/Screenshots; "" for none, or
// where one of the two is a link, which on an ext4 card a game could have made to lead root elsewhere.
std::string cardDir(const std::string& card);

// save() into the first of the folders that takes it (a full card, one that has just gone).
bool saveInFirst(int fd, uint32_t w, uint32_t h, uint32_t stride, const std::vector<std::string>& dirs, std::time_t when);

// saveInFirst() on the card, else in kDefaultDir, on a worker thread, taking ownership of fd: the tap that asked for the
// shot never waits on the encode. The writers run one at a time: the plane's pending shot ends
// when the hook answers, before the PNG is written, so a quick second tap's writer waits for the
// first's.
void saveAsync(int fd, uint32_t w, uint32_t h, uint32_t stride);

}  // namespace screenshot
}  // namespace nanolinux
