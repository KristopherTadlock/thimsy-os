// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Debug module (parity-14; FEATURE-GAPS S-21): USB Debugging and Wireless
// Debugging on Linux are SSH. It owns D50ssh at runtime (start while either
// persist.thimsy.usb.debug or persist.thimsy.ssh.enabled is on, stop when both
// are off), answers Nano's debug:password-set without Nano reading the hash
// file, and asks Android's per-network question (NanoPrompt adb_wifi) when
// Wireless Debugging is on and the joined network is not trusted. Deny turns
// Wireless Debugging off; "Always allow" adds the BSSID to
// persist.thimsy.ssh.wifi_trusted; leaving the network turns it off. It
// publishes sys.thimsy.ssh.wifi_trusted_now for ssh-gate. The one difference
// from Android: no per-computer RSA question on USB; the password or key the
// user set is the authorization (PARITY).
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace debug {

constexpr const char kUsbDebugKey[] = "persist.thimsy.usb.debug";
constexpr const char kSshEnabledKey[] = "persist.thimsy.ssh.enabled";
constexpr const char kTrustedKey[] = "persist.thimsy.ssh.wifi_trusted";
constexpr const char kTrustedNowKey[] = "sys.thimsy.ssh.wifi_trusted_now";
// D50ssh's public default password hash (its DEFAULT_HASH; test_rcs.py pins it).
constexpr const char kDefaultHash[] =
    "$6$ThimsyDefault$HvvFMeHJl6X.ngQJ2.fYnAJiy/MIecv8PGnn/4p.5aAHxhy.QBMOSlNQaDhaRzchIaXO1YtP4D5fKhrMHDNcN.";

// The credential rule: the user's own password (a hash that is not the public
// default) or an authorized key. Empty hash text reads as the default.
bool credentialSet(const std::string& hashText, const std::string& authorizedKeys);
// The trusted list: comma-separated BSSIDs, case-insensitive.
bool trustedContains(const std::string& list, const std::string& bssid);
std::string trustedAdd(const std::string& list, const std::string& bssid);
// NanoPrompt's adb_wifi request file and its reply (nano/NanoPrompt.h's format,
// written from its documented shape as Battery's notices are).
std::string promptRequestJson(long long id, const std::string& nonce, const std::string& ssid,
                              const std::string& bssid);
struct PromptReply {
    bool answered = false;
    bool allow = false;
    bool always = false;
};
PromptReply parsePromptReply(const std::string& value, long long id, const std::string& nonce);

// What the tests replace.
struct Hooks {
    // Runs D50ssh with an action ("start", "stop", "password"); returns its exit code.
    std::function<int(const std::string& action)> runSsh;
    // The joined Wi-Fi network (ssid, bssid); empty bssid when none.
    std::function<std::pair<std::string, std::string>()> wifiNow;
    // root.hash and authorized_keys as text ("" when absent).
    std::function<std::string()> hashText;
    std::function<std::string()> authorizedKeys;
};
void setHooksForTest(Hooks hooks);

}  // namespace debug

std::unique_ptr<Module> makeDebugModule();

}  // namespace session
}  // namespace thimsy
