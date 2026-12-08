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

// Bluetooth pairing (BT-AGENT; linux/docs/bluetooth.md): the Bluetooth wizard's discoverable window
// (Receive Registration Request), the user's answer to another device's registration request, and
// a pairing with a PIN. The rest of Bluetooth stays nanoplat::Network's (scan, pair, connect, the
// radio). The wizard's questions during a pairing go through Android's keys on both platforms
// (sys.gammaos.bt.pair_request and pair_reply), and so does the request itself
// (sys.gammaos.bt.inbound, inbound_open, passkey): those are not part of this seam.
//
//   firmware  setDiscoverable: `gammaos-net bt discoverable <seconds>` (0 ends it), as the wizard's
//             btWizStartReceive and btWizStopReceive ran it. confirmInbound: accept is
//             nanoplat::Network::btConfirmInbound (gammaos-net bt confirm <mac> accept, with 0000
//             for a PIN request), reject `gammaos-net bt confirm <mac> reject`, as the wizard's No
//             ran it. pairWithPin: nanoplat::Network::btWizPair (gammaos-net bt pair <mac> <pin>).
//   linux     setDiscoverable: bluetoothctl pairable on, discoverable-timeout <seconds>,
//             discoverable on (discoverable off for 0), only while Bluetooth runs. confirmInbound:
//             the pairing agent's answer key (thimsy-btagent: sys.thimsy.bt.inbound_reply), which
//             answers BlueZ. pairWithPin: nanoplat::Network::btWizPair, which pairs through the
//             agent so the PIN answers the device (platform/linux/actions/Network.h).
//   host      recorded ({"ev":"bt","call":...}); Network calls go to the host's fake Network.
//
// Every call blocks (seconds at most: gammaos-net's commands, bluetoothctl; a pairing up to a
// minute, or the user's answers with "--ask"): call them from a worker thread, never the render
// thread. Any thread.
#pragma once

#include <string>

namespace nanoseam {
namespace btpair {

// Makes the system discoverable to other devices for `seconds` (Android's wizard asks 120), or
// ends that window (0). True when it was done.
bool setDiscoverable(int seconds);

// The user's answer to the registration request of `mac` (sys.gammaos.bt.inbound's address and
// variant, Android's PAIRING_VARIANT_* number). True when the answer was passed on.
bool confirmInbound(const std::string& mac, int variant, bool accept);

// Pairs `mac`, answering its questions with `pin` ("" none, a PIN, or "--ask": the user answers
// through sys.gammaos.bt.pair_request/pair_reply). True when paired.
bool pairWithPin(const std::string& mac, const std::string& pin);

}  // namespace btpair
}  // namespace nanoseam
