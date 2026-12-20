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

// The host's HUD steps (platform/seams/Hud.h, parity-08): thimsy-session writes the new level at each
// volume and brightness step over a game; each changed value is reported once, volume first. The
// first call only records them, so a level an earlier game left shows no bar at the next park.

#include "platform/seams/Hud.h"

#include <stdlib.h>

#include <cutils/properties.h>
#include <sys/system_properties.h>

namespace nanoseam {
namespace hud {
namespace {

// A key's last value and serial: a step at the limit rewrites the same value, and the serial is
// what shows it happened (the bar still shows, as Android's does).
struct Seen {
    int value = -1;
    uint32_t serial = 0;
};
Seen gVolume, gBrightness;
bool gPrimed = false;

Seen readLevel(const char* key, int lo, int hi) {
    Seen seen;
    const prop_info* pi = __system_property_find(key);
    if (pi != nullptr) seen.serial = __system_property_serial(pi);
    char v[PROPERTY_VALUE_MAX] = {};
    if (property_get(key, v, "") <= 0) return seen;
    char* end = nullptr;
    const long n = strtol(v, &end, 10);
    if (end == v || *end != '\0' || n < lo || n > hi) return seen;
    seen.value = static_cast<int>(n);
    return seen;
}

bool stepped(const Seen& now, Seen* seen) {
    const bool changed = now.value >= 0 && (now.value != seen->value || now.serial != seen->serial);
    *seen = now;
    return changed;
}

}  // namespace

bool present() { return true; }

bool take(Step* out) {
    const Seen volume = readLevel(kVolumeKey, 0, 100);
    const Seen brightness = readLevel(kBrightnessKey, 1, 255);
    if (!gPrimed) {
        gPrimed = true;
        gVolume = volume;
        gBrightness = brightness;
        return false;
    }
    // Volume first; a brightness step in the same breath is kept for the next call (its Seen is
    // only updated when it is reported, below).
    if (stepped(volume, &gVolume)) {
        if (out != nullptr) *out = Step{Step::Kind::Volume, volume.value};
        return true;
    }
    if (stepped(brightness, &gBrightness)) {
        if (out != nullptr) *out = Step{Step::Kind::Brightness, brightness.value};
        return true;
    }
    return false;
}

}  // namespace hud
}  // namespace nanoseam
