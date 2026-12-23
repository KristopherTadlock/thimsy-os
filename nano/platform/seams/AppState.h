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

// Whether the app is the one in front, for a Nano that stays open behind the game it started (AL-06,
// docs/android-launcher/06-stay-open.md). The feature is stays-open (nano/features.json).
//
//   - The Android app and the host share platform/android/AppState.cpp. The system's side is
//     platform/android/AppState.h: the app's Kotlin side calls it, on the host a control line does.
//   - The firmware and Linux end Nano when a game starts and have no implementation.
//
// Both functions are called on the render thread.
#pragma once

namespace nanoseam {
namespace appstate {

enum class Event {
    None,
    Front,       // the app was away since expectAway() and is in front again
    LowMemory,   // the system is short of memory; said once for each time it said so
    NeverLeft,   // nothing came in front of the app within ten seconds of expectAway()
};

// A game was just started: what happened before does not count.
void expectAway();
// The next event, or None after `ms`.
Event wait(int ms);

}  // namespace appstate
}  // namespace nanoseam
