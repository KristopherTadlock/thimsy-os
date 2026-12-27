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

// WiredNet: whether the platform brings up a wired (USB Ethernet) adapter by itself, so that Internet
// Connection Settings can offer Wired Connection. Nothing sets one up by hand on either platform.
//
//   Android (platform/firmware/WiredNet.cpp): true. Android gives an adapter an automatic address.
//   Linux (platform/linux/WiredNet.cpp): true. thimsy-session's Wired module gives an adapter an
//   automatic address while its cable is in (docs/linux/DECISIONS.md CU-FIRST-BOOT-9 to 12).
//   The host (platform/host/WiredNet.cpp): true, as Android.
//
// A constant of the platform: any thread, never blocks.
#pragma once

namespace nanoseam {
namespace wirednet {

bool automatic();

}  // namespace wirednet
}  // namespace nanoseam
