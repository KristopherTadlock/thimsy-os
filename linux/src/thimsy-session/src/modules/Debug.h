// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Debug module (parity-14; FEATURE-GAPS S-21): USB Debugging and Wireless
// Debugging on Linux are SSH. It owns D50ssh at runtime: start while either
// persist.thimsy.usb.debug or persist.thimsy.ssh.enabled is on, stop when both
// are off, one action at a time through Context::spawn (the latest wanted state
// is queued, as the Clock module does for D40time). It publishes whether root
// has a password or key of the user's own (sys.thimsy.ssh.credential, which
// Nano reads without blocking) and sets a password Nano hands over in a file of
// its own folder (debug:set-password:<nonce>, piped to thimsy-ssh-passwd as
// root; the text never reaches the store or a command line). It asks Android's
// per-network question (NanoPrompt adb_wifi) when Wireless Debugging is on and
// the joined network is not trusted: Deny turns Wireless Debugging off, "Always
// allow" adds the BSSID to the trusted file (kTrustedFile), and leaving the
// network (kLeftLooks looks without one) turns it off and takes an open
// question down. It publishes
// sys.thimsy.ssh.wifi_trusted_now for ssh-gate. Dev images keep D50ssh's
// default (an unset persist.thimsy.ssh.enabled is on, trusted, and asks
// nothing; the credential rule is not enforced there). The one difference from
// Android: no per-computer RSA question on USB; the password or key the user
// set is the authorization (PARITY).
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
// Wireless Debugging's trusted networks, one BSSID a line, in root's own SSH folder (0700, made by
// D50ssh): as many as Android keeps (a store key holds 91 bytes, five BSSIDs), and nano cannot
// write it.
constexpr const char kTrustedFile[] = "/storage/.config/thimsy/ssh/wifi_trusted";
constexpr const char kTrustedNowKey[] = "sys.thimsy.ssh.wifi_trusted_now";
// "1" while root has a password or key of the user's own, "0" otherwise (Nano's Debug seam).
constexpr const char kCredentialKey[] = "sys.thimsy.ssh.credential";
// "1" while root has a password of the user's own, whatever keys there are, "0" otherwise: Nano's
// Debugging Password row (CU-DEBUG-PASSWORD-1).
constexpr const char kPasswordKey[] = "sys.thimsy.ssh.password";
// thimsy-ssh-passwd's exit status for the published default password on a release image, and the
// answer Nano knows it by (its platform/linux/Debug.cpp).
constexpr int kPublicStatus = 3;
constexpr const char kPublicAnswer[] = "error:public password";
// NanoPrompt's keys (nano/NanoPrompt.h kReqProp, kReplyProp).
constexpr const char kReqKey[] = "sys.gammaos.prompt.req";
constexpr const char kReplyKey[] = "sys.gammaos.prompt.reply";
// Where the credentials live (D50ssh's HASH_FILE; S00base's copy of root's home).
constexpr const char kHashFile[] = "/storage/.config/thimsy/ssh/root.hash";
constexpr const char kHomeRoot[] = "/storage/.config/thimsy/home";
// Nano's own folder (the session's kNanoShmDir), where it leaves a password to set.
constexpr const char kNanoDir[] = "/run/thimsy/nano";
constexpr const char kPasswordFilePrefix[] = "sshpw.";
constexpr size_t kMaxPasswordFile = 256;
// D50ssh's public default password hash (its DEFAULT_HASH; test_rcs.py pins it).
constexpr const char kDefaultHash[] =
    "$6$ThimsyDefault$HvvFMeHJl6X.ngQJ2.fYnAJiy/MIecv8PGnn/4p.5aAHxhy.QBMOSlNQaDhaRzchIaXO1YtP4D5fKhrMHDNcN.";
// How often the joined network is read while Wireless Debugging is on.
constexpr int kWifiPollMs = 5000;
// The network is left once this many looks in a row found none: 25 to 30 s, long enough for a roam
// and for Wi-Fi to come back after a sleep. wifi_trusted_now is "0" from the first of them.
constexpr int kLeftLooks = 6;

// A crypt(3) hash D50ssh takes (its valid_hash): "$<id>$..." with nothing that could end a
// shadow field or line.
bool validHash(const std::string& text);
// Root has a password of the user's own: hashText's first line is a valid hash that is not the public
// default.
bool passwordOwn(const std::string& hashText);
// The credential rule: the user's own password (a valid hash that is not the public default) or
// an authorized key (a line that is neither blank nor a comment). Empty hash text reads as the
// default.
bool credentialSet(const std::string& hashText, const std::string& authorizedKeys);
// The trusted list: BSSIDs one a line (commas are taken too), case-insensitive; trustedAdd keeps
// one a line, lower case.
bool trustedContains(const std::string& list, const std::string& bssid);
std::string trustedAdd(const std::string& list, const std::string& bssid);
// NanoPrompt's adb_wifi request file (nano/NanoPrompt.h's documented shape, which its
// parseRequest checks: v, id, type, nonce, timeout_ms, args.ssid, args.bssid, checkbox,
// options ["deny","allow"] and default "deny"), written again here (I5).
std::string promptRequestJson(long long id, const std::string& nonce, const std::string& ssid,
                              const std::string& bssid);
struct PromptReply {
    bool answered = false;
    bool allow = false;
    bool always = false;
};
// Nano's answer in sys.gammaos.prompt.reply:
//   <id>.<seq>|<nonce, or - on a deny>|answer|<shownMs>|allow or deny|<pressMs>|always=<0|1>
// for the request id.seq. An allow must carry the nonce; anything else is not an answer.
PromptReply parsePromptReply(const std::string& value, long long id, long long seq,
                             const std::string& nonce);
// A 16-digit lower-case hex nonce (the prompt's and the password file's).
bool validNonce(const std::string& s);
// The password in the text of Nano's file: its first line, without a trailing CR. False when it is
// empty, or the file held a NUL.
bool passwordLine(const std::string& fileText, std::string* line);
// wpa_supplicant's STATUS reply: the joined network's (ssid, bssid) while wpa_state=COMPLETED,
// else empty. The ssid is as the user knows it, not as STATUS escapes it.
std::pair<std::string, std::string> parseWpaStatus(const std::string& reply);

// What the tests replace.
struct Hooks {
    // The joined Wi-Fi network (ssid, bssid); empty bssid when none. Replaces the wpa_supplicant
    // query, which then answers at once.
    std::function<std::pair<std::string, std::string>()> wifiNow;
    // A fresh nonce; empty: /dev/urandom.
    std::function<std::string()> nonce;
};
void setHooksForTest(Hooks hooks);

}  // namespace debug

std::unique_ptr<Module> makeDebugModule();

}  // namespace session
}  // namespace thimsy
