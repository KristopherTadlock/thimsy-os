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

// Linux's Follow Screen parts (platform/seams/RgbFollow.h; W40-D12, docs/linux/DECISIONS.md
// CU-W40-D12): the colour goes to thimsy-session's Leds module through sys.thimsy.leds.follow, which
// it ramps itself (CU-RGB-LED-9); the gate's keys unset read as on and Follow Screen (OQ-RGBFOLLOW).

#include "platform/seams/RgbFollow.h"

#include <cutils/properties.h>

namespace nanoseam {
namespace rgbfollow {

nanorgbfollow::GateDefaults gateDefaults() { return nanorgbfollow::GateDefaults{true, "follow"}; }

// The session writes "sleeping" just before the device sleeps or dozes and "awake" after it wakes;
// unset or any other value reads as on (as thimsy-rescue's screenOnFrom).
bool screenOn() { return nanorgbfollow::propStr(kPowerStateKey, "") != "sleeping"; }

// Nano's own level, 1-255 (the Linux Power seam keeps it in this key); unset 128 (LedEffects.h).
float screenLevel() {
    const int level = nanorgbfollow::propInt(kScreenLevelKey, 128);
    return (float)(level < 0 ? 0 : level > 255 ? 255 : level) / 255.0f;
}

bool rampHere() { return false; }

void publish(const std::string& hex) { property_set(kFollowKey, hex.c_str()); }

}  // namespace rgbfollow
}  // namespace nanoseam
