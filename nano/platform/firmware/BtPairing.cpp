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

// The firmware's Bluetooth pairing (platform/seams/BtPairing.h): the commands the Bluetooth wizard
// ran (NanoMenuPS3Menu.cpp's btWizStartReceive, btWizStopReceive and its Receive Registration
// Request No), as they were, and the platform Network's pairing and accept. gammaos-nano runs as
// root, so gammaos-net reaches the Bluetooth service.

#include <cstdio>
#include <cstdlib>
#include <string>

#include "NanoLaunch.h"   // shellQuote
#include "NanoPlatform.h"
#include "platform/seams/BtPairing.h"

namespace nanoseam {
namespace btpair {

bool setDiscoverable(int seconds) {
    char cmd[64];
    snprintf(cmd, sizeof cmd, "gammaos-net bt discoverable %d 2>/dev/null", seconds);
    return system(cmd) == 0;
}

bool confirmInbound(const std::string& mac, int variant, bool accept) {
    if (accept) {
        nanoplat::get().net->btConfirmInbound(mac, variant);
        return true;
    }
    return system(("gammaos-net bt confirm " + nanolaunch::shellQuote(mac) + " reject 2>/dev/null").c_str()) == 0;
}

bool pairWithPin(const std::string& mac, const std::string& pin) {
    return nanoplat::get().net->btWizPair(mac, pin);
}

}  // namespace btpair
}  // namespace nanoseam
