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

// Linux's Keyboards (platform/seams/Keyboards.h; CU-W40-C1). Linux has no input-method service: Nano
// draws its own keyboard (NanoOsk) over a field of its own, and a game's text entry is the game's. So
// there is no keyboard to switch: select answers true at once, so its caller does not try again, and
// the current keyboard and the list are empty, which makes the second screen's fallback (imeFallbackTick)
// find nothing to do.

#include "platform/seams/Keyboards.h"

#include <string>

namespace nanoseam {
namespace keyboards {

bool select(const std::string& /*id*/) { return true; }

std::string currentLine() { return std::string(); }

std::string enabledList() { return std::string(); }

void reset() {}

std::string defaultId() { return std::string(); }

bool hasClipboard() { return false; }

}  // namespace keyboards
}  // namespace nanoseam
