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

// The host's performance profiles (FakeSys.h), and the record the four system seam fakes share.

#include <mutex>
#include <string>
#include <vector>

#include "FakeSys.h"
#include "HostControl.h"
#include "platform/seams/PerfMode.h"

namespace nanohost {

namespace {

std::mutex gMu;
std::vector<std::string> gCalls;   // guarded by gMu

}  // namespace

void recordSys(const std::string& call) {
    {
        std::lock_guard<std::mutex> lock(gMu);
        gCalls.push_back(call);
    }
    event("sys", "\"call\":" + jsonQuote(call));
}

std::vector<std::string> sysRecord() {
    std::lock_guard<std::mutex> lock(gMu);
    return gCalls;
}

void clearSysRecord() {
    std::lock_guard<std::mutex> lock(gMu);
    gCalls.clear();
}

}  // namespace nanohost

namespace nanoseam {
namespace perf {

void applyMode(Mode mode) {
    nanohost::recordSys(std::string("perf ") + modeName(mode));
}

void applyModeAndWait(Mode mode) {
    nanohost::recordSys(std::string("perf ") + modeName(mode) + " wait");
}

}  // namespace perf
}  // namespace nanoseam
