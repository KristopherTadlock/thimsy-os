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

// The Hud seam's rule for Linux and the host (platform/seams/Hud.h, parity-08): which of
// thimsy-session's sys.thimsy.hud.* writes is a step. Header-only: the Linux seam file and the
// host's both use it over their own property store.
//
// The session writes a kind's level, then its step count (.n) one higher. The count is the step:
// a step at a limit (Volume Up at 100) rewrites the same level, which the store does not count as
// a change in another process, so the level alone would miss it. The count is read before the
// level; the level is written first, so a count seen new always comes with its level. Where no
// count was ever written (the headless scenarios, or a session before parity-08's), a changed
// level is the step.
#pragma once

#include <stdlib.h>

#include "platform/seams/Hud.h"

namespace nanolinux {
namespace hud {

// One kind's keys as last read: the level (-1: unset or out of range) and the step count (-1:
// unset or not a number).
struct Seen {
    int value = -1;
    long long steps = -1;
};

// VALUE as a whole decimal number in [lo, hi], else -1.
inline long long parseLevel(const char* v, long long lo, long long hi) {
    if (v == nullptr || *v == '\0') return -1;
    char* end = nullptr;
    const long long n = strtoll(v, &end, 10);
    if (end == v || *end != '\0' || n < lo || n > hi) return -1;
    return n;
}

// READ(key, buf, size) fills buf with the key's value ("" when unset), as property_get does.
template <class Read>
Seen readKind(Read& read, const char* levelKey, const char* stepsKey, int lo, int hi) {
    char v[96] = {};
    Seen seen;
    read(stepsKey, v, sizeof v);   // the count first: a new count's level is already written
    seen.steps = parseLevel(v, 0, 0x7fffffffLL);
    v[0] = '\0';
    read(levelKey, v, sizeof v);
    seen.value = static_cast<int>(parseLevel(v, lo, hi));
    return seen;
}

// NOW is a step since LAST: a valid level and a new count, or, with no count at all, a new level.
inline bool stepped(const Seen& now, const Seen& last) {
    if (now.value < 0) return false;
    if (now.steps >= 0) return now.steps != last.steps;
    return now.value != last.value;
}

// take()'s state: the keys as last seen, and whether the first call (which only records) is done.
class Tracker {
public:
    template <class Read>
    bool take(Read read, nanoseam::hud::Step* out) {
        const Seen volume = readKind(read, nanoseam::hud::kVolumeKey, nanoseam::hud::kVolumeStepKey, 0, 100);
        if (!primed_) {
            primed_ = true;
            volume_ = volume;
            brightness_ = readKind(read, nanoseam::hud::kBrightnessKey, nanoseam::hud::kBrightnessStepKey, 1, 255);
            return false;
        }
        // Volume first; a brightness step in the same breath is read on the next call (its Seen
        // moves only when it is read here).
        const bool volumeStepped = stepped(volume, volume_);
        volume_ = volume;
        if (volumeStepped) {
            if (out != nullptr) *out = nanoseam::hud::Step{nanoseam::hud::Step::Kind::Volume, volume.value};
            return true;
        }
        const Seen brightness =
                readKind(read, nanoseam::hud::kBrightnessKey, nanoseam::hud::kBrightnessStepKey, 1, 255);
        const bool brightnessStepped = stepped(brightness, brightness_);
        brightness_ = brightness;
        if (brightnessStepped) {
            if (out != nullptr) *out = nanoseam::hud::Step{nanoseam::hud::Step::Kind::Brightness, brightness.value};
            return true;
        }
        return false;
    }

private:
    Seen volume_, brightness_;
    bool primed_ = false;
};

}  // namespace hud
}  // namespace nanolinux
