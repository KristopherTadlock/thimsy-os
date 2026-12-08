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

// The host's Bluetooth pairing (platform/seams/BtPairing.h): each call is an event,
// {"ev":"bt","call":"discoverable 120"}, "confirm <mac> <variant> accept|reject", "pair <mac>" (a
// PIN is never written down), so a scenario can assert what the wizard asked. The accept and the
// pairing also go to the host's fake Network (FakeNetwork.cpp), which records them and bonds an
// in-range device.

#include <string>

#include "NanoPlatform.h"
#include "platform/host/HostControl.h"
#include "platform/seams/BtPairing.h"

namespace nanoseam {
namespace btpair {

namespace {

void note(const std::string& call) {
    nanohost::event("bt", "\"call\":" + nanohost::jsonQuote(call));
}

}  // namespace

bool setDiscoverable(int seconds) {
    note("discoverable " + std::to_string(seconds));
    return true;
}

bool confirmInbound(const std::string& mac, int variant, bool accept) {
    note("confirm " + mac + " " + std::to_string(variant) + (accept ? " accept" : " reject"));
    if (accept) nanoplat::get().net->btConfirmInbound(mac, variant);
    return true;
}

bool pairWithPin(const std::string& mac, const std::string& pin) {
    note("pair " + mac + (pin == "--ask" ? " --ask" : ""));
    return nanoplat::get().net->btWizPair(mac, pin);
}

}  // namespace btpair
}  // namespace nanoseam
