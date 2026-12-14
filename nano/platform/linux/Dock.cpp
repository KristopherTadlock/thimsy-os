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

// Linux's Dock (platform/seams/Dock.h; docs/linux/DECISIONS.md CU-W40-D7-4): the session's DockWake
// module holds the device up (a doze, not a suspend) while it is docked on outside power and asleep,
// and says so in sys.thimsy.dock.idle. Its name is libthimsy's thimsy/padd_protocol.h kDockIdleKey.

#include "platform/seams/Dock.h"

#include <string.h>

#include <cutils/properties.h>

#include "thimsy/padd_protocol.h"

namespace nanoseam {
namespace dock {

bool heldAwakeForDock() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(thimsy::padd::kDockIdleKey, v, "0");
    return strcmp(v, "1") == 0;
}

}  // namespace dock
}  // namespace nanoseam
