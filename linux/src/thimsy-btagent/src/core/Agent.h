// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The pairing agent's decisions (linux/docs/bluetooth.md; DECISIONS.md CU-BT-AGENT). Pure: BlueZ is
// the Bus interface (io/DbusBus.h on the device, a fake in tests/agent_test.cpp), the store is the
// Keys interface, the clock a function. One thread calls everything (the main loop's).
//
// BlueZ asks the default agent (org.bluez.Agent1) about every pairing that needs an answer. The
// agent tells them apart:
//   - Nano's own pairing: the device the agent was asked to pair (sys.thimsy.bt.pair_cmd), which
//     the agent pairs itself (Device1.Pair on its own connection, so BlueZ asks this agent, not
//     another one). In mode "ask" each question goes to the wizard (sys.gammaos.bt.pair_request,
//     answered through pair_reply), as gammaos-net bt pair --ask does on Android; in mode "pin" the
//     PIN answers PIN and pass-key questions; in mode "auto" the agent answers what it can (PIN
//     0000, codes confirmed) as gammaos-net's pair without --ask does.
//   - Another device asking to pair (inbound): only while Receive Registration Request is open
//     (sys.gammaos.bt.inbound_open=1). The request goes to the wizard (sys.gammaos.bt.inbound) and
//     waits for its accept or reject (sys.thimsy.bt.inbound_reply); otherwise it is refused at once,
//     as nothing on screen could answer it. The wizard's Yes leaves the receive screen
//     (inbound_open=0) just before it sends the accept, so a request still waiting when the screen
//     closes gets kLeaveGraceMs more for its answer, then is refused.
//   - A profile of a device (AuthorizeService): allowed for a paired device, the one being paired
//     and one the user accepted, until BlueZ says it is paired, Receive is opened again or
//     kAskTimeoutMs have passed since the Yes or the last key typed on it; refused otherwise.
// A question nobody answers within kAskTimeoutMs is refused, as Android's prompt gives up after a
// minute. One question at a time: a second device asking meanwhile is refused ("busy"). After Back,
// every later question of Nano's pairing is refused, in each mode.
//
// After a wake, thimsy-session's BtSleep module writes sys.thimsy.bt.resume: the agent powers the
// controllers on and connects the paired, trusted input devices that are not connected, one at a
// time, at most kMaxReconnect, then the headphones or speaker that were connected when the device
// went to sleep; each bounded by kConnectTimeoutMs and all by kResumeMaxMs, of which the headphones'
// own try is kept for them. A pad that is not reached in that time still comes back when it is
// switched on: BlueZ lets a paired pad connect. A Bluetooth
// controller of the device's own that is not back yet (one that starts again after a suspend is gone
// for a moment) is asked again every kPowerRetryMs, kPowerTries times in all. An answer that was still
// due when a wake ended is not taken for the next wake's.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace thimsy {
namespace btagent {

using Ms = int64_t;

// What the agent knows of a device (org.bluez.Device1's properties).
struct DeviceInfo {
    bool known = false;   // BlueZ has the object
    std::string path;     // its object path, under the controller that knows it
    std::string mac;
    std::string name;     // Alias (BlueZ's Name, else the address with dashes)
    bool paired = false;
    bool trusted = false;
    bool connected = false;
    bool input = false;   // a HID device: Class's major class 0x05, or an Icon of "input-*"
    bool audio = false;   // headphones or a speaker: major class 0x04, or an Icon of "audio-*"
};

// The path of the device with that address among BlueZ's devices, for a pairing; "" for none. With
// two controllers (a USB stick beside the built-in one) both may know the device: the one it is not
// paired with yet is where the user found it (bluetoothctl's scan runs on one of them, and not
// always on the first), so that one is taken first.
std::string deviceToPair(const std::vector<DeviceInfo>& devices, const std::string& mac);

// How long to wait before a registration with BlueZ that failed is tried again, given the wait
// before that try (0: the first failure): kRetryFirstMs, then twice as long each time, at most
// kRetryMaxMs.
constexpr Ms kRetryFirstMs = 2000;
constexpr Ms kRetryMaxMs = 30000;
Ms nextRetryMs(Ms last);

// BlueZ, as the agent uses it. Calls that BlueZ answers later report back through the Agent's
// pairDone, poweredDone and connectDone; the others are short (D-Bus calls of under a second).
class Bus {
 public:
    virtual ~Bus() = default;

    // The pending agent request `call` (a token the glue gave) is answered.
    virtual void replyPin(uint64_t call, const std::string& pin) = 0;
    virtual void replyPasskey(uint64_t call, uint32_t passkey) = 0;
    virtual void replyOk(uint64_t call) = 0;
    // org.bluez.Error.Rejected (why is for the log), or org.bluez.Error.Canceled when canceled.
    virtual void reject(uint64_t call, const std::string& why, bool canceled = false) = 0;

    virtual DeviceInfo device(const std::string& path) = 0;
    // Every device BlueZ knows, on every controller. False: BlueZ did not answer.
    virtual bool listDevices(std::vector<DeviceInfo>* out) = 0;

    // Device1.Pair (answer: Agent::pairDone), Device1.CancelPairing, Trusted=true, Device1.Connect
    // (answer: Agent::connectDone), Adapter1.Powered=true on every controller (answer:
    // Agent::poweredDone, ok when one took it). Each answer always comes, also when the call could
    // not be sent, and never from inside the call.
    virtual void pair(const std::string& path, int timeoutMs) = 0;
    virtual void cancelPairing(const std::string& path) = 0;
    virtual void setTrusted(const std::string& path) = 0;
    virtual void connect(const std::string& path, int timeoutMs) = 0;
    virtual void powerOn(int timeoutMs) = 0;
};

// The store (thimsy::ConfigStore on the device).
class Keys {
 public:
    virtual ~Keys() = default;
    virtual std::string get(const std::string& key) = 0;
    virtual void set(const std::string& key, const std::string& value) = 0;
};

class Agent {
 public:
    static constexpr Ms kAskTimeoutMs = 60000;         // a question waits this long for its answer
    static constexpr Ms kLeaveGraceMs = 3000;          // an answer after the wizard left Receive
    static constexpr int kPairAskTimeoutMs = 310000;   // Device1.Pair in mode ask (Nano waits 320 s)
    static constexpr int kPairTimeoutMs = 55000;       // Device1.Pair otherwise (Nano waits 60 s)
    static constexpr int kMaxReconnect = 16;           // input devices tried after a wake: one per player
    static constexpr int kConnectTimeoutMs = 8000;     // each
    static constexpr int kPowerTimeoutMs = 5000;
    static constexpr int kPowerTries = 5;              // after a wake, while no controller powers on
    static constexpr Ms kPowerRetryMs = 2000;
    static constexpr Ms kResumeMaxMs = 40000;          // the whole reconnect
    static constexpr const char* kAutoPin = "0000";    // gammaos-net's and Android's default PIN

    Agent(Bus& bus, Keys& keys, std::function<Ms()> now, std::function<void(const std::string&)> log = nullptr);

    // Reads the keys as they are now without acting on them (a pair_cmd left from before the agent
    // started is not a request), clears a question or a code a previous agent left on screen, and fails
    // the pairing it was killed in.
    void start();
    // BlueZ took (true) or dropped (false) this agent as its default: sys.thimsy.btagent.ready.
    void setRegistered(bool registered);

    // org.bluez.Agent1, for the device at `path`. `call` is the glue's token for the pending reply.
    void requestPinCode(uint64_t call, const std::string& path);
    void requestPasskey(uint64_t call, const std::string& path);
    void requestConfirmation(uint64_t call, const std::string& path, uint32_t passkey);
    void requestAuthorization(uint64_t call, const std::string& path);
    void authorizeService(uint64_t call, const std::string& path, const std::string& uuid);
    // No reply to give (the glue answers at once); DisplayPinCode's false: refuse the pairing.
    void displayPasskey(const std::string& path, uint32_t passkey);
    bool displayPinCode(const std::string& path, const std::string& pin);
    // BlueZ withdrew its request (the device gave up, or BlueZ's own timeout): no reply is due.
    void cancel();
    // BlueZ unregistered the agent (Agent1.Release, or bluetoothd went away).
    void released();
    // The program ends (Bluetooth switched off, or the bus is gone): the answer to a pairing under way
    // will not come, so it fails now. Nano would wait its 320 s for it and start no other meanwhile.
    void stop();

    // A watched key changed (any of them: the agent compares each with what it last saw).
    void keysChanged();
    // The answers to the Bus's calls.
    void pairDone(const std::string& path, bool ok, const std::string& error);
    void poweredDone(bool ok);
    void connectDone(const std::string& path, bool ok);

    // Gives up on questions past their time.
    void tick();
    // The next tick() that matters, or -1 for none.
    Ms nextDeadline() const;

    // For tests and the log.
    bool pairing() const { return pairing_.active; }
    bool asking() const { return pending_.active; }

 private:
    enum class Kind { PinCode, Passkey, Confirm, Consent, Display };

    struct Pending {
        bool active = false;
        uint64_t call = 0;          // 0: nothing to answer (a display)
        Kind kind = Kind::Consent;
        std::string path, mac;
        bool inbound = false;
        int variant = 0;
        std::string key;
        uint64_t askSeq = 0;        // outbound: the pair_request number
        std::string published;      // inbound: the value written to sys.gammaos.bt.inbound
        Ms deadline = 0;
    };

    struct Pairing {
        bool active = false;
        uint64_t seq = 0;
        std::string mac, path, mode, pin;
        bool declined = false;
    };

    // The device the user accepted last, while its pairing goes on.
    struct Accepted {
        std::string path;           // "": none
        std::string key;            // the code shown for it, if any
        Ms until = 0;
    };

    void log(const std::string& msg);
    void setKey(const char* key, const std::string& value);
    bool ours(const std::string& path) const;
    bool accepted(const std::string& path) const;
    bool refusedByBack(uint64_t call);
    void ask(uint64_t call, const std::string& path, Kind kind, int variant, const std::string& key);
    void inbound(uint64_t call, const std::string& path, Kind kind, int variant, const std::string& key);
    void publishPasskey(int variant, const std::string& key);
    void clearPasskey();
    void clearCode(const std::string& key);     // the pass key, if it is still that one
    void dropAccepted();
    void refusePending(const std::string& why, bool canceled);
    void clearPending();

    void onPairCmd(const std::string& value);
    void onPairReply(const std::string& value);
    void onInboundOpen(const std::string& value);
    void onInboundReply(const std::string& value);
    void onResume(const std::string& value);
    void onPowerState(const std::string& value);
    void rememberSound();
    void nextConnect();
    void endResume(const std::string& why);

    Bus& bus_;
    Keys& keys_;
    std::function<Ms()> now_;
    std::function<void(const std::string&)> log_;

    std::map<std::string, std::string> seen_;   // the watched keys' values the agent last saw
    Pending pending_;
    Pairing pairing_;
    uint64_t askSeq_ = 0;
    Accepted accepted_;
    bool registered_ = false;

    bool resuming_ = false;
    bool powering_ = false;
    Ms resumeDeadline_ = 0;
    int powerTries_ = 0;                        // failed ones of this wake
    Ms powerAgainAt_ = -1;                      // the next try, or -1
    std::string soundAtSleep_;                  // address: the headphones or speaker connected at the last sleep
    std::deque<std::string> reconnect_;
    bool soundWaits_ = false;                   // reconnect_ ends with the headphones or speaker
    std::string connecting_;
    int stalePowers_ = 0;                       // answers still due from wakes that ended
    std::map<std::string, int> staleConnects_;  // the same, by path
};

}  // namespace btagent
}  // namespace thimsy
