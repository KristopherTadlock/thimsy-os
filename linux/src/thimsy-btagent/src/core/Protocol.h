// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The store keys thimsy-btagent shares with Nano and thimsy-session, and their value formats
// (linux/docs/bluetooth.md, "The agent's keys"; DECISIONS.md CU-BT-AGENT). Pure.
//
// Nano's Bluetooth wizard already speaks Android's keys (NanoMenuPS3Menu.cpp, NanoMenuSettings.cpp);
// on Linux the agent is their other end, in place of gammaos-net and the BondStateMachine patch:
//
//   sys.gammaos.bt.pair_request  agent -> Nano  "<seq>\t<variant>\t<key>": a question about the
//                                               pairing Nano started ("" once answered or gone)
//   sys.gammaos.bt.pair_reply    Nano -> agent  "<seq> pin <text>", "<seq> confirm", "<seq> cancel",
//                                               or a plain "cancel" (Back while registering)
//   sys.gammaos.bt.inbound_open  Nano -> agent  "1" while Receive Registration Request waits
//   sys.gammaos.bt.inbound       agent -> Nano  "<mac>\t<name>\t<variant>\t<key>": a device asks to
//                                               register; Nano clears it when it has read it
//   sys.gammaos.bt.passkey       agent -> Nano  a code to type on the other device (with
//   sys.gammaos.bt.pk_variant                   pk_variant 4, or 5 for a legacy PIN)
//
// and Thimsy's own, for what Android did inside gammaos-net:
//
//   sys.thimsy.btagent.ready     agent          "1" while it is BlueZ's default agent
//   sys.thimsy.bt.pair_cmd       Nano -> agent  "<seq>\t<mac>\t<mode>[\t<pin>]": pair this device;
//                                               mode ask (the user answers), pin (answer with
//                                               <pin>) or auto (as gammaos-net's pair without --ask)
//   sys.thimsy.bt.pair_result    agent -> Nano  "<seq> pairing" at once (the agent took the
//                                               command), then "<seq> ok" or "<seq> error:<why>"
//   sys.thimsy.bt.inbound_reply  Nano -> agent  "<mac> accept" or "<mac> reject"; the agent clears it
//   sys.thimsy.bt.resume         session -> agent  "<seq>": the device woke; power the controller
//                                               on and connect the trusted input devices
//   sys.thimsy.power.state       session        "sleeping" stops a reconnect under way
//
// The variants are Android's BluetoothDevice.PAIRING_VARIANT_* numbers, which the wizard reads.
// Every value fits Android's 91-byte limit (thimsy::kMaxValueLength): a device name is cut.
#pragma once

#include <cstdint>
#include <string>

namespace thimsy {
namespace btagent {

namespace keys {
constexpr const char* kPairRequest = "sys.gammaos.bt.pair_request";
constexpr const char* kPairReply = "sys.gammaos.bt.pair_reply";
constexpr const char* kInboundOpen = "sys.gammaos.bt.inbound_open";
constexpr const char* kInbound = "sys.gammaos.bt.inbound";
constexpr const char* kPasskey = "sys.gammaos.bt.passkey";
constexpr const char* kPkVariant = "sys.gammaos.bt.pk_variant";
constexpr const char* kReady = "sys.thimsy.btagent.ready";
constexpr const char* kPairCmd = "sys.thimsy.bt.pair_cmd";
constexpr const char* kPairResult = "sys.thimsy.bt.pair_result";
constexpr const char* kInboundReply = "sys.thimsy.bt.inbound_reply";
constexpr const char* kResume = "sys.thimsy.bt.resume";
constexpr const char* kPowerState = "sys.thimsy.power.state";
}  // namespace keys

// Android's pairing variants (BluetoothDevice.PAIRING_VARIANT_*).
namespace variant {
constexpr int kPin = 0;              // type a PIN (RequestPinCode)
constexpr int kPasskey = 1;          // type the pass key the device shows (RequestPasskey)
constexpr int kConfirm = 2;          // do the two codes match (RequestConfirmation)
constexpr int kConsent = 3;          // just accept (RequestAuthorization)
constexpr int kDisplayPasskey = 4;   // type this code on the device (DisplayPasskey)
constexpr int kDisplayPin = 5;       // type this PIN on the device (DisplayPinCode)
}  // namespace variant

// "AA:BB:CC:DD:EE:FF": six pairs of hex digits.
bool validMac(const std::string& mac);

// The address in a BlueZ device path ("/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF"), upper case; ""
// when the path is not a device's.
std::string macOfPath(const std::string& path);

// The BlueZ path of the device with that address on the controller at `adapter`
// ("/org/bluez/hci0" and "aa:bb:cc:dd:ee:0f" give "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_0F"): the
// address in upper case with '_' for ':', after the literal "/dev_", which stays lower case as BlueZ
// writes it. "" when the address is not one (validMac) or there is no controller.
std::string devicePathOf(const std::string& adapter, const std::string& mac);

// A pass key as the wizard shows it: six digits, zero-padded.
std::string passkeyText(uint32_t passkey);

// The digits of a reply's leading sequence number ("12 confirm" -> 12, rest "confirm"); false when
// it has none.
bool splitSeq(const std::string& value, uint64_t* seq, std::string* rest);

// sys.thimsy.bt.pair_cmd.
struct PairCmd {
    uint64_t seq = 0;
    std::string mac;
    std::string mode;   // "ask", "pin" or "auto"
    std::string pin;    // mode pin only
};
bool parsePairCmd(const std::string& value, PairCmd* out);
std::string formatPairCmd(const PairCmd& cmd);

// sys.gammaos.bt.pair_reply: "cancel" alone, or "<seq> pin <text>", "<seq> confirm", "<seq> cancel".
struct PairReply {
    bool plainCancel = false;
    uint64_t seq = 0;
    std::string verb;   // "pin", "confirm" or "cancel"
    std::string pin;    // verb pin
};
bool parsePairReply(const std::string& value, PairReply* out);

// sys.gammaos.bt.pair_request.
std::string formatPairRequest(uint64_t seq, int variant, const std::string& key);

// sys.gammaos.bt.inbound: the name has its tabs and line breaks made spaces, and is cut (at a
// UTF-8 character's start) so the value fits 91 bytes.
std::string formatInbound(const std::string& mac, const std::string& name, int variant, const std::string& key);

// sys.thimsy.bt.inbound_reply: "<mac> accept" or "<mac> reject".
bool parseInboundReply(const std::string& value, std::string* mac, bool* accept);

// A PIN Nano may give (BlueZ's RequestPinCode answer): 1 to 16 printable ASCII characters, no space.
bool validPin(const std::string& pin);

// A pass key typed in (RequestPasskey's answer): 1 to 6 digits; false otherwise.
bool parsePasskey(const std::string& text, uint32_t* out);

// "org.bluez.Error.AuthenticationFailed" -> "AuthenticationFailed": the last part of a D-Bus error
// name, for pair_result.
std::string shortError(const std::string& dbusError);

}  // namespace btagent
}  // namespace thimsy
