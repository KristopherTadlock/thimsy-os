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

// The firmware's HUD steps (platform/seams/Hud.h, parity-08): none. PhoneWindowManager draws its
// NanoVolume window over apps, and the brightness window for the Anbernic + Volume chord; where
// Nano is in front, Nano steps the level and draws its own slider. Nothing changes on Android:
// with take() always false the parked bar (NanoHudPark.h) never leaves its idle state, so the
// parked wait keeps its 250 ms, and hudShownTick returns on present() before reading anything.

#include "platform/seams/Hud.h"

namespace nanoseam {
namespace hud {

bool present() { return false; }

bool take(Step* /*out*/) { return false; }

}  // namespace hud
}  // namespace nanoseam
