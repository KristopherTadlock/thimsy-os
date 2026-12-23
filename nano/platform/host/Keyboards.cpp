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

// The host's Keyboards (platform/seams/Keyboards.h; CU-W40-C1): answers as Linux (no input-method
// service) and records "keyboard select <id>" and "keyboard reset" in the system seams' record
// (FakeSys.h), so a scenario can see which keyboard the shared code asked for.

#include "platform/seams/Keyboards.h"

#include <string>

#include "FakeSys.h"

namespace nanoseam {
namespace keyboards {

bool select(const std::string& id) {
    nanohost::recordSys("keyboard select " + id);
    return true;
}

std::string currentLine() { return std::string(); }

std::string enabledList() { return std::string(); }

void reset() { nanohost::recordSys("keyboard reset"); }

std::string defaultId() { return std::string(); }

bool hasClipboard() { return false; }

}  // namespace keyboards
}  // namespace nanoseam
