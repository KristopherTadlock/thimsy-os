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

// Linux's built-in panels seam (platform/seams/Panels.h, DUAL-PANEL, CU-DUAL-PANEL-2): device.json's
// panels.count, which thimsy-prop writes as ro.thimsy.device.panels; 1 when the device names none.

#include "platform/seams/Panels.h"

#include <stdlib.h>

#include <cutils/properties.h>

namespace nanoseam {
namespace panels {

int builtIn() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("ro.thimsy.device.panels", v, "");
    const int n = atoi(v);
    return n >= 1 && n <= 2 ? n : 1;
}

}  // namespace panels
}  // namespace nanoseam
