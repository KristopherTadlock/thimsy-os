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

// The host's fake Programs (platform/seams/Programs.h). Not listed, as on Android, unless the scripted key
// sys.thimsy.host.programs is "1" when Nano starts: then two programs, one of them removed, which a headless
// scenario can remove and get back at once. sys.thimsy.host.programs_asked has the last request ("remove:ppsspp",
// "get:*"). No file is touched.

#include "platform/seams/Programs.h"

#include <atomic>
#include <mutex>

#include <cutils/properties.h>

#include "NanoFrameFlag.h"

namespace nanoseam {
namespace programs {

namespace {

std::mutex gMu;
bool gHere[2] = {true, false};
std::string gDone;   // the group whose copying ended, until takeResult
std::atomic<unsigned> gChanges{0};

constexpr const char* kGroups[2] = {"ppsspp", "scummvm"};
constexpr const char* kNames[2] = {"PPSSPP", "ScummVM"};

void asked(const char* what, const std::string& group) {
    property_set("sys.thimsy.host.programs_asked", (what + group).c_str());
    gChanges.fetch_add(1);
    android::FrameFlag::wake();
}

}  // namespace

bool listed() {
    static const bool on = property_get_bool("sys.thimsy.host.programs", false);
    return on;
}

unsigned changes() { return gChanges.load(); }
unsigned installs() { return gChanges.load(); }

View view() {
    View v;
    if (!listed()) return v;
    v.drive = Drive::Ready;
    std::lock_guard<std::mutex> lock(gMu);
    for (int i = 0; i < 2; i++)
        v.rows.push_back({kGroups[i], kNames[i], "1.0", 24ll * (i + 1) * 1024 * 1024,
                          gHere[i] ? State::Installed : State::Missing});
    return v;
}

std::string refusal(const std::string&, const std::string&) { return {}; }
std::string troubleText(const std::string&) { return {}; }
std::string driveProblem(const std::string&) { return {}; }

std::string remove(const std::string& group) {
    {
        std::lock_guard<std::mutex> lock(gMu);
        for (int i = 0; i < 2; i++)
            if (group == kGroups[i]) gHere[i] = false;
    }
    asked("remove:", group);
    return {};
}

std::string get(const std::string& group) {
    {
        std::lock_guard<std::mutex> lock(gMu);
        for (int i = 0; i < 2; i++)
            if (group == "*" || group == kGroups[i]) gHere[i] = true;
        gDone = group;
    }
    asked("get:", group);
    return {};
}

bool takeResult(std::string* group, std::string* error) {
    std::lock_guard<std::mutex> lock(gMu);
    if (gDone.empty()) return false;
    group->swap(gDone);
    gDone.clear();
    error->clear();
    return true;
}

std::string emptyNotice() { return {}; }
void emptyNoticeShown() {}

}  // namespace programs
}  // namespace nanoseam
