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

// The firmware's performance profiles (platform/seams/PerfMode.h): the vendor's setclock scripts, as
// NanoMenu::nanoApplyPerfClock ran them in the background ("/vendor/bin/setclock_<mode>.sh &") and
// the Quick Resume preview waited for setclock_max.sh. The mode's name comes from modeName, so the
// value can never inject into the shell command.

#include <cstdio>
#include <cstdlib>

#include "platform/seams/PerfMode.h"

namespace nanoseam {
namespace perf {

namespace {

void runScript(Mode mode, bool background) {
    char cmd[96];
    if (background) {
        snprintf(cmd, sizeof(cmd), "/vendor/bin/setclock_%s.sh &", modeName(mode));
    } else {
        snprintf(cmd, sizeof(cmd), "/vendor/bin/setclock_%s.sh", modeName(mode));
    }
    int rc = system(cmd);
    (void)rc;
}

}  // namespace

void applyMode(Mode mode) {
    runScript(mode, true);
}

void applyModeAndWait(Mode mode) {
    runScript(mode, false);
}

}  // namespace perf
}  // namespace nanoseam
