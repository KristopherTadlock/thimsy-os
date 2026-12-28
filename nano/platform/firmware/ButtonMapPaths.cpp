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

// The firmware's ButtonMapPaths (nano/platform/seams/ButtonMapPaths.h, CU-BMAP): nothing to fill.
// The readers' own constants are Android's places, so the button map reads what it read before.

#include "platform/seams/ButtonMapPaths.h"

#include "NanoButtonMap.h"

namespace nanoseam {

void buttonMapPaths(android::bmap::ReaderPaths* /*out*/) {}
bool axisTriggerHotkeys() { return false; }
std::string builtInButtonLabel(int /*evdev*/) { return std::string(); }

}  // namespace nanoseam
