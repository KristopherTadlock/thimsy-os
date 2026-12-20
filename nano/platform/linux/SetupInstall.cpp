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

// See SetupInstall.h. Nothing here writes a persist.gammaos.setupwizard_* key or runs a
// command: those are Android's setup.sh contract, and ControlKeys refuses a stray
// setupwizard_run=1 so it is logged rather than passing silently (controlkeys.d/setup.inc).

#include "SetupInstall.h"

#include <utility>

#include "BootMarks.h"
#include "platform/seams/SetupInstall.h"

namespace nanolinux {

bool SetupInstall::ready() const { return readDeferredMarks(bootDir_, 0).done; }

}  // namespace nanolinux

namespace nanoseam {
namespace setupinstall {

namespace {
nanolinux::SetupInstall& install() {
    static nanolinux::SetupInstall one;
    return one;
}
}  // namespace

void reset() {}
bool ready() { return install().ready(); }
void start() { install().start(); }
bool done() { return install().done(); }
std::string logPath() { return install().logPath(); }
void markProvisioned() {}
void markProvisionedEarly() {}

}  // namespace setupinstall
}  // namespace nanoseam
