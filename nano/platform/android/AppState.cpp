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

// The AppState seam and the system's side of it (AppGate.h).
#include "platform/android/AppState.h"

#include "platform/android/AppGate.h"
#include "platform/seams/AppState.h"

namespace nanoapp {
namespace {

// Never destroyed: the system may still call while the process ends.
AppGate& gate() {
    static AppGate& gate = *new AppGate;
    return gate;
}

// An emulator's first screen is there well within this, also on a slow device with a cold storage: the
// start screen that Android itself shows for an app comes first.
constexpr std::chrono::seconds kPatience(10);

}  // namespace

void appAway() { gate().away(); }
void appFront() { gate().front(); }
void appLowMemory() { gate().lowMemory(); }

}  // namespace nanoapp

namespace nanoseam {
namespace appstate {

void expectAway() { nanoapp::gate().expectAway(nanoapp::kPatience); }
Event wait(int ms) { return nanoapp::gate().wait(std::chrono::milliseconds(ms)); }

}  // namespace appstate
}  // namespace nanoseam
