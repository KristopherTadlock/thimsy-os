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

// The firmware's Follow Screen parts (platform/seams/RgbFollow.h), moved from NanoMenuRgbFollow.cpp
// unchanged: the keys it read and the key it wrote.

#include "platform/seams/RgbFollow.h"

#include <cutils/properties.h>
#include <stdlib.h>
#include <string.h>

namespace nanoseam {
namespace rgbfollow {

nanorgbfollow::GateDefaults gateDefaults() { return nanorgbfollow::GateDefaults{false, ""}; }

bool screenOn() {
    char v[PROPERTY_VALUE_MAX];
    property_get("sys.screen.state", v, "");
    return !strcmp(v, "on");
}

// The framework publishes the panel brightness as a 0..1 float here.
float screenLevel() {
    char v[PROPERTY_VALUE_MAX];
    return (property_get("debug.tracing.screen_brightness", v, "") > 0 && v[0]) ? strtof(v, nullptr) : -1.0f;
}

// GammaRGB reads persist.gammaos.primary.rgb_hex on its own ~12 Hz loop and expects the ramp in it.
bool rampHere() { return true; }

void publish(const std::string& hex) { property_set("persist.gammaos.primary.rgb_hex", hex.c_str()); }

}  // namespace rgbfollow
}  // namespace nanoseam
