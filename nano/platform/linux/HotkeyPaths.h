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

// Linux's HotkeyPaths (nano/platform/seams/HotkeyPaths.h, CU-W40-D2-2): its pure part, for the tests.
#pragma once

#include <string>
#include <vector>

namespace nanolinux {
namespace hotkeypaths {

// thimsy-padd's two folders (linux/src/thimsy-padd/src/core/HotkeyRouter.h); change them together.
inline constexpr const char* kShippedDir = "/usr/share/thimsy/hotkeys";
inline constexpr const char* kUserDir = "/storage/.config/thimsy/hotkeys";

// In Nano's order (the user's last, so it wins); the image's only in safe mode.
std::vector<std::string> dirsFor(bool safeMode);

}  // namespace hotkeypaths
}  // namespace nanolinux
