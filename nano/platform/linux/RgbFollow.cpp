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
// it ramps itself (CU-RGB-LED-9); the gate's keys unset read as on and Follow Screen (OQ-RGBFOLLOW),
// on a device that has LEDs. On one without, the gate stays closed: the image is the same, and
// sampling the home's frames and the game's for a colour nothing shows is only cost.

#include "platform/seams/RgbFollow.h"

#include <cutils/properties.h>

namespace nanoseam {
namespace rgbfollow {

namespace {
// The device has RGB LEDs the session's Leds module drives: Cap::Leds's rule (Capabilities.cpp's
// device flag "leds": ro.thimsy.device.leds, which thimsy-prop boot writes for device.json's RGB
// leds block alone). Read as a key, as everything else here, on each call: the render thread's
// sampler and the overlay's both ask, and neither needs the platform object for it.
bool deviceHasLeds() {
    const std::string v = nanorgbfollow::propStr("ro.thimsy.device.leds", "");
    return v == "1" || v == "true" || v == "yes" || v == "on";
}
}  // namespace

nanorgbfollow::GateDefaults gateDefaults() {
    return nanorgbfollow::GateDefaults{true, "follow", deviceHasLeds()};
}

// The session writes "sleeping" just before the device sleeps or dozes and "awake" after it wakes;
// unset or any other value reads as on (as thimsy-rescue's screenOnFrom).
bool screenOn() { return nanorgbfollow::propStr(kPowerStateKey, "") != "sleeping"; }

// Nano's own level, 1-255 (the Linux Power seam keeps it in this key); unset 128 (led_effects.rs).
float screenLevel() {
    const int level = nanorgbfollow::propInt(kScreenLevelKey, 128);
    return (float)(level < 0 ? 0 : level > 255 ? 255 : level) / 255.0f;
}

bool rampHere() { return false; }

void publish(const std::string& hex) { property_set(kFollowKey, hex.c_str()); }

}  // namespace rgbfollow
}  // namespace nanoseam
