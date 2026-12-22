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

// Show Touches and Pointer Location (parity-13; FEATURE-GAPS S-21): who draws
// them. On Android the framework's input pointer controller draws both above
// every window, so Nano must never draw them there. On Linux there is no
// framework, so Nano draws them itself (NanoTouchViz.h): at the home, in its
// menus and, through the parked overlay layer, over a running game. The host's
// answer is settable, for the headless scenarios. Called on the render thread;
// never blocks.
#pragma once

namespace nanoseam {
namespace touchviz {

// Nano draws Show Touches / Pointer Location itself (Linux, the host when set).
bool nanoDraws();

// The host's switch (a no-op on firmware and Linux).
void setNanoDrawsForTest(bool on);

}  // namespace touchviz
}  // namespace nanoseam
