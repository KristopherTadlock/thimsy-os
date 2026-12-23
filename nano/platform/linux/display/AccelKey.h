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

// The key the session's Accel module (IIO-ACCEL) publishes the home's Auto turn in, in degrees. Its own
// header, for the units that need no other part of display/Display.h.

#pragma once

namespace nanolinux {
namespace display {

constexpr const char kAccelTurnKey[] = "sys.thimsy.accel.turn";

}  // namespace display
}  // namespace nanolinux
