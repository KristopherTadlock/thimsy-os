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

// The firmware's MonitorModes (platform/seams/MonitorModes.h): system_server holds the monitor's
// mode; the command is NanoMenuMonitorMode.cpp's runDisplayCmd, moved here unchanged.

#include "platform/seams/MonitorModes.h"

#include <stdio.h>
#include <sys/wait.h>

#include <string>

namespace nanoseam {
namespace monitormodes {

bool displayCommand(const char* verb, const std::string& args, std::string* out) {
    const std::string cmd = std::string("timeout -s KILL 10 cmd display ") + verb + " " + args + " 2>&1";
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) return false;
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), p)) > 0) out->append(buf, n);
    const int status = pclose(p);
    return status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// SurfaceFlinger changes the mode; followDisplay0 resizes the home.
bool renderTick() { return false; }

bool busy() { return false; }

}  // namespace monitormodes
}  // namespace nanoseam
