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

// The Linux Bluetooth pairing (platform/seams/BtPairing.h): bluetoothctl for the discoverable
// window and the pairing agent's answer key (thimsy-btagent) for a registration request, both in
// actions/Network.cpp with the platform's defaults; the pairing is the platform Network's, which
// goes through the agent.

#include <string>

#include "NanoPlatform.h"
#include "actions/Network.h"
#include "platform/seams/BtPairing.h"

namespace nanoseam {
namespace btpair {

bool setDiscoverable(int seconds) {
    return nanolinux::net::btSetDiscoverable(seconds);
}

bool confirmInbound(const std::string& mac, int variant, bool accept) {
    return nanolinux::net::btConfirmInbound(mac, variant, accept);
}

bool pairWithPin(const std::string& mac, const std::string& pin) {
    return nanoplat::get().net->btWizPair(mac, pin);
}

}  // namespace btpair
}  // namespace nanoseam
