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

// The firmware's Keyboards (platform/seams/Keyboards.h; CU-W40-C1): the `ime` and `dumpsys
// input_method` commands NanoMenuOverlay.cpp (selectImeNow, imeFallbackTick) and the setup wizard ran
// before the seam, moved here unchanged, and its RetroArch launch's `settings get secure
// default_input_method` (CU-W40-C1-5), whose trailing-blank trim and "null" reading are
// overlayShellCapture's and its caller's, as they were.

#define LOG_TAG "NanoKeyboards"

#include "platform/seams/Keyboards.h"

#include <stdio.h>
#include <stdlib.h>

#include <string>

#include <log/log.h>

#include "NanoLaunch.h"   // shellQuote

namespace nanoseam {
namespace keyboards {

namespace {

// The command's standard output, up to `cap` bytes.
std::string capture(const std::string& cmd, size_t cap) {
    std::string out;
    if (FILE* f = popen(cmd.c_str(), "r")) {
        char buf[256];
        while (fgets(buf, sizeof(buf), f) && out.size() < cap) out += buf;
        pclose(f);
    }
    return out;
}

}  // namespace

bool select(const std::string& id) {
    const std::string q = nanolaunch::shellQuote(id);
    std::string out = capture("ime enable " + q + " 2>&1; ime set " + q + " 2>&1", 1024);
    for (char& c : out) if (c == '\n') c = ' ';
    ALOGI("keyboard %s: %s", id.c_str(), out.c_str());
    // "cmd: Can't find service: input_method": asked before system_server had it, so not chosen.
    return out.find("Unknown input method") == std::string::npos &&
           out.find("Can't find service") == std::string::npos;
}

std::string currentLine() {
    return capture("dumpsys input_method 2>/dev/null | grep -m1 mCurMethodId", 512);
}

std::string enabledList() {
    return capture("ime list -s 2>/dev/null", 4096);
}

void reset() {
    (void)system("ime reset 2>/dev/null");
}

std::string defaultId() {
    std::string out = capture("settings get secure default_input_method 2>/dev/null", 512);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' '))
        out.pop_back();
    return out == "null" ? std::string() : out;
}

bool hasClipboard() { return true; }

}  // namespace keyboards
}  // namespace nanoseam
