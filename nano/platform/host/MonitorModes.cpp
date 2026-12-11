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

// The host's MonitorModes (platform/seams/MonitorModes.h): no monitor, so every command fails as the
// firmware's does without one (the headless scenarios never dock). NanoMonitorHolder_test and
// platform/linux/tests/monitormodes_test.cpp test the Holder and Linux's side.

#include "platform/seams/MonitorModes.h"

#include <string>

namespace nanoseam {
namespace monitormodes {

bool displayCommand(const char* verb, const std::string& args, std::string* out) {
    (void)args;
    *out = std::string(verb) == "gammaos-monitor-mode" ? "Error: no monitor\n" : "Error: no second screen\n";
    return false;
}

bool renderTick() { return false; }

bool busy() { return false; }

}  // namespace monitormodes
}  // namespace nanoseam
