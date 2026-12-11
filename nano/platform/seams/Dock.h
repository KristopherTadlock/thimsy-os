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

// Dock: whether the platform keeps the device up on a dock while Nano's home sleeps, so a controller's
// button wakes the home (nano-144's DockWake; OWNER_DECISIONS_43 fix-nanousb-6; docs/linux/DECISIONS.md
// CU-W40-D7-4). enterDrmSleep's wait loop wakes on a pad's press (usbguard::dockWakeInput) when Nano's
// own dockedNow() says docked (the firmware's USB-C dock and DisplayPort monitor, with its nano_dock
// wakelock) or this says the platform holds the device up for a dock.
//
//   firmware  false: dockedNow() and the nano_dock wakelock already do it, unchanged.
//   linux     the session holds the device up while it is docked on outside power and asleep (its
//             Doze module's docked doze), and says so in sys.thimsy.dock.idle ("1").
//   host      false: nothing docks.
//
// heldAwakeForDock: the render thread, from the sleep loop, once per press while asleep; reads a key,
// does not block.
#pragma once

namespace nanoseam {
namespace dock {

bool heldAwakeForDock();

}  // namespace dock
}  // namespace nanoseam
