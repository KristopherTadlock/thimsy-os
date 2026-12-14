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

// The built-in panels (DUAL-PANEL, CU-DUAL-PANEL-2): how many the device has, where shared code asks
// whether it is a two-panel device such as the RG DS (NanoMenu::hasSecondaryDisplay: the bottom
// panel's touch, its rows, the Control Center). The firmware: -1, SurfaceFlinger says (its internal
// displays, as before the seam). Linux: device.json's panels.count (ro.thimsy.device.panels, which
// thimsy-prop writes; 1 without it). The host: -1. Any thread; reads one key, never blocks.
#pragma once

namespace nanoseam {
namespace panels {

// How many built-in panels the device has, or -1 when the platform's compositor answers.
int builtIn();

}  // namespace panels
}  // namespace nanoseam
