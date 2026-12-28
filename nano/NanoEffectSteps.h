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

// How far the particle wallpapers (NanoMenu::updateEffect: snow, rain, leaves ...) move in one frame. No Android
// code: host tested.
#pragma once

#include <math.h>

namespace android {
namespace effectsteps {

// The effects are written as steps of 1/60 s.
constexpr float kStepsPerSecond = 60.0f;
constexpr int kMost = 6;   // the longest frame time counted, 0.1 s

// The steps for a frame that took dt seconds: 1 at 60 fps, 2 at the settled menu's 30 fps, so the snow falls as fast.
// Whole ones, because gravity, fading and the random drift do not scale with the time.
inline int stepsFor(float dt) {
    const long n = lroundf(dt * kStepsPerSecond);
    return n < 1 ? 1 : n > kMost ? kMost : static_cast<int>(n);
}

}  // namespace effectsteps
}  // namespace android
