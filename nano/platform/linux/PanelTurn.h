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

// The one place where Nano's own turn becomes the value programs are given (CU-APPS-TURN-1).
//
// Two conventions meet here, and only here:
//
//   clockwise          device.json's panel.rotation (the device tree's), ro.thimsy.device.panel.rotation,
//                      Nano's canvas and orienttoken::gameTurn: the panel's buffer is the upright
//                      picture turned CLOCKWISE by it.
//   counter-clockwise  THIMSY_PANEL_ROTATION, launch.json's rotation, RetroArch's video_rotation (in
//                      quarter turns), a definition's config rotation, overlay.sock's `rotation` and `turn`:
//                      the panel's buffer is the upright picture turned COUNTER-CLOCKWISE by it.
//
// The RG ARC's panel (480x640, device tree 90) has the picture's top along its right edge, so its
// programs are given 270: linux/src/libthimsy-plane/tests/fixtures/panel_rotation.txt, which the hook's,
// the shader's and the launcher's tests all read.
#pragma once

namespace nanolinux {

// The value programs are given for a clockwise turn of 0, 90, 180 or 270; 0 for anything else.
constexpr int programRotation(int clockwise) {
    return clockwise == 90 || clockwise == 180 || clockwise == 270 ? 360 - clockwise : 0;
}

}  // namespace nanolinux
