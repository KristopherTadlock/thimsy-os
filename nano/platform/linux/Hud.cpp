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

// Linux's HUD steps (platform/seams/Hud.h, parity-08): thimsy-session's sys.thimsy.hud.* keys,
// read by the rule platform/linux/HudKeys.h holds (the host's Hud.cpp uses the same): each step
// once, volume first; the first call only records, so a level an earlier game left shows no bar.

#include "platform/seams/Hud.h"

#include <stdio.h>

#include <cutils/properties.h>

#include "platform/linux/HudKeys.h"

namespace nanoseam {
namespace hud {
namespace {

nanolinux::hud::Tracker gTracker;

}  // namespace

bool present() { return true; }

bool take(Step* out) {
    return gTracker.take([](const char* key, char* buf, size_t size) {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(key, v, "");
        snprintf(buf, size, "%s", v);
    }, out);
}

}  // namespace hud
}  // namespace nanoseam
