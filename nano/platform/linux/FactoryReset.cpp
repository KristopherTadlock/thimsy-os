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

// Linux's factory reset (platform/seams/FactoryReset.h): the thimsy-session request factory-reset.
// The session (SESSION-SYS's FactoryReset module, as root) marks the data partition for wiping and
// reboots; S00base wipes it before any service starts. The games drive is kept (OQ-RESET).

#define LOG_TAG "ThimsyFactoryReset"

#include "platform/seams/FactoryReset.h"

#include <log/log.h>

#include "SysSeams.h"

namespace nanoseam {
namespace factoryreset {

void request() {
    ALOGI("factory reset requested");
    nanolinux::sysseams::request(nanolinux::sysseams::kFactoryResetVerb);
}

bool restoreDefaultsErases() {
    return true;
}

}  // namespace factoryreset
}  // namespace nanoseam
