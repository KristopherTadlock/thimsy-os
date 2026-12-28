// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The cause of a failed Wi-Fi join on Linux (nano-144 wifipw-7), from wpa_supplicant's events. The
// shared watch (NanoMenu::wifiAwaitOutcome, NanoWifiResult.h) reads the cause through
// Network::wifiNetState, as it reads Android's disable reason from `dumpsys wifi`: a cause ends the
// wait at once. So a cause is taken only when it is what Android would say at that point:
//   - wpa_supplicant disabling the network (CTRL-EVENT-SSID-TEMP-DISABLED) is Android's disable: a
//     refused key (WRONG_KEY, AUTH_FAILED) is the wrong password, NO_IP no address, and any other
//     reason the last refusal seen (an access point's rejection, or "not found"), else unknown;
//   - an access point refusing the key itself (a CTRL-EVENT-AUTH-REJECT that proves it wrong,
//     nanowifi::authRejectProvesWrongKey) is the wrong password at once;
//   - "not found" (each scan without the network) and an access point turning the device away (an
//     association rejection, or any other AUTH-REJECT) count only from the third in a row, as Android
//     disables a network only after repeated ones: one scan that missed a network just turned on must
//     not end the wait. Fewer before the time runs out is a timeout.
// A wrong password stays the cause: wpa_supplicant keeps trying, and after some more refusals disables the
// network with CONN_FAILED. A connection to the network clears it. Pure: the Linux network test runs it as it is.
#pragma once

#include <string>
#include <utility>

#include "NanoWifiResult.h"

namespace nanolinux {
namespace net {

class WpaJoinTally {
 public:
    static constexpr int kRepeats = 3;

    // ssid: the network being joined (as wpa_supplicant's TEMP-DISABLED event spells it, decoded).
    explicit WpaJoinTally(std::string ssid = std::string()) : ssid_(std::move(ssid)) {}

    // One event line ("<3>CTRL-EVENT-..." or without its level). eventSsid: the decoded ssid="..."
    // of a TEMP-DISABLED event ("" when the line has none).
    void add(const std::string& line, const std::string& eventSsid) {
        auto has = [&](const char* s) { return line.find(s) != std::string::npos; };
        if (has("CTRL-EVENT-CONNECTED")) {
            *this = WpaJoinTally(ssid_);
            return;
        }
        const nanowifi::Fail f = nanowifi::failFromWpaEvent(line);
        if (f == nanowifi::Fail::None || fail_ == nanowifi::Fail::WrongPassword) return;
        if (has("CTRL-EVENT-SSID-TEMP-DISABLED")) {
            if (!eventSsid.empty() && eventSsid != ssid_) return;   // another network's
            if (f == nanowifi::Fail::Unknown && last_ != nanowifi::Fail::None) fail_ = last_;
            else fail_ = f;
            return;
        }
        if (f == nanowifi::Fail::NotFound || f == nanowifi::Fail::AssocRejected) {
            repeats_ = f == last_ ? repeats_ + 1 : 1;
            last_ = f;
            if (repeats_ >= kRepeats && fail_ == nanowifi::Fail::None) fail_ = f;
            return;
        }
        fail_ = f;   // the access point refused the key
    }

    nanowifi::Fail fail() const { return fail_; }
    const std::string& ssid() const { return ssid_; }

 private:
    std::string ssid_;
    nanowifi::Fail fail_ = nanowifi::Fail::None;
    nanowifi::Fail last_ = nanowifi::Fail::None;
    int repeats_ = 0;
};

}  // namespace net
}  // namespace nanolinux
