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

// The host's SetupInstall (platform/seams/SetupInstall.h; parity-01): ready and done at once,
// so a scenario can press through the whole wizard, with the step log at the jail's
// /run/thimsy/boot/setup.log (a scenario's boot files write its lines there, as D60firstboot
// does on Linux; $NANO_HOST_SETUP_LOG names another file). Every call is recorded (FakeSys.h)
// as "setup reset", "setup start", "setup provisioned" or "setup provisioned-early".

#include "platform/seams/SetupInstall.h"

#include <stdlib.h>

#include <string>

#include "FakeSys.h"

namespace nanoseam {
namespace setupinstall {

void reset() { nanohost::recordSys("setup reset"); }
bool ready() { return true; }
void start() { nanohost::recordSys("setup start"); }
Result result() { return Result::Done; }
std::string logPath() {
    const char* p = getenv("NANO_HOST_SETUP_LOG");
    return p && *p ? p : "/run/thimsy/boot/setup.log";
}
bool scanGamesAhead() { return true; }
bool markProvisioned() {
    nanohost::recordSys("setup provisioned");
    return true;
}
void markProvisionedEarly() { nanohost::recordSys("setup provisioned-early"); }

}  // namespace setupinstall
}  // namespace nanoseam
