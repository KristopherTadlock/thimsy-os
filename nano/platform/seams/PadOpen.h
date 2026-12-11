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

// PadOpen: an app a Custom Button Action asked the home to start (PADD-ACTIONS, W40-D5c;
// DECISIONS.md CU-W40-D5-9). Launch App's rule names what to start; Nano builds every launch
// (Launcher planFor), so the home takes the request and launches it as its own Apps grid would
// (NanoMenu::launchInstalledApp).
//
// Each platform:
//   Android (platform/firmware/PadOpen.cpp): nothing. gammapad starts the app itself (am start), so
//     the home is never asked; take() is always empty and Android's behaviour is unchanged.
//   Linux (platform/linux/PadOpen.cpp): thimsy-padd writes sys.thimsy.padd.open, "<ms> <id>" with
//     its CLOCK_MONOTONIC milliseconds (libthimsy's padd_protocol.h, kPadOpenKey). Over a game padd
//     closes the game first, and Nano takes the request when it is home again. take() clears the key
//     and gives the id only while the request is at most kPadOpenFreshMs old, so a press long gone (a
//     game that took a minute to save, a home that was busy) never starts something unasked.
//   The host (platform/host/PadOpen.cpp): Linux's rule over the host's property store, so a headless
//     scenario can press the button.
//
// The id is a Linux emulator definition's or an Android package (Launcher planFor matches either);
// the caller resolves it. Threads: the UI thread; take() reads and clears one key and never blocks.
#pragma once

#include <optional>
#include <string>

namespace nanoseam {
namespace padopen {

// The app a button asked for since the last call, once; nullopt for none.
std::optional<std::string> take();

}  // namespace padopen
}  // namespace nanoseam
