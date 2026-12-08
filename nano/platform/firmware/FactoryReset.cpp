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

// The firmware's factory reset (platform/seams/FactoryReset.h): the property the Settings tree's
// Factory Reset wrote (NanoMenuSettingsTree.cpp), which Android's framework acts on.

#include <cutils/properties.h>

#include "platform/seams/FactoryReset.h"

namespace nanoseam {
namespace factoryreset {

namespace {

// OQ-RESET (answered 2026-12-07, OA-83): the XMB's Restore Default Settings confirm is wired on
// Android too, after a Cube check of the legacy Factory Reset path (that sys.gammaos.nano.factory_reset=1
// still wipes userdata and comes back to the setup wizard on the current build). Until then the row
// does what it did: nothing.
// TODO(OQ-RESET Cube check): set to true once the check passes (TODO.md, SEAM-SYS).
constexpr bool kRestoreDefaultsWired = false;

}  // namespace

void request() {
    property_set("sys.gammaos.nano.factory_reset", "1");
}

bool restoreDefaultsErases() {
    return kRestoreDefaultsWired;
}

}  // namespace factoryreset
}  // namespace nanoseam
