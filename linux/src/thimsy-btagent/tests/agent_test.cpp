// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The pairing agent's decisions (core/Agent.h) over a fake bus: BlueZ's agent requests come in as
// calls, the agent's answers and BlueZ calls are recorded, the store is a map and the clock a
// number. The wizard's side is played by writing the keys Nano's NanoMenuPS3Menu.cpp and
// NanoMenuSettings.cpp write, then keysChanged(), as the store's watcher would.
#include <map>
#include <string>
#include <vector>

#include "core/Agent.h"
#include "core/Protocol.h"
#include "gtest/gtest.h"

using namespace thimsy::btagent;

namespace {

const std::string kPad = "/org/bluez/hci0/dev_11_22_33_44_55_66";
const std::string kPadMac = "11:22:33:44:55:66";
const std::string kPhone = "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF";
const std::string kPhoneMac = "AA:BB:CC:DD:EE:FF";

class FakeBus : public Bus {
 public:
    void replyPin(uint64_t call, const std::string& pin) override { record(call, "pin " + pin); }
    void replyPasskey(uint64_t call, uint32_t passkey) override { record(call, "passkey " + std::to_string(passkey)); }
    void replyOk(uint64_t call) override { record(call, "ok"); }
    void reject(uint64_t call, const std::string&, bool canceled) override {
        record(call, canceled ? "canceled" : "rejected");
    }
    DeviceInfo device(const std::string& path) override {
        auto it = devices.find(path);
        return it == devices.end() ? DeviceInfo() : it->second;
    }
    bool listDevices(std::vector<DeviceInfo>* out) override {
        if (silent) return false;
        for (const auto& d : devices) {
            out->push_back(d.second);
            out->back().path = d.first;
        }
        return true;
    }
    void pair(const std::string& path, int timeoutMs) override {
        calls.push_back("pair " + path);
        pairTimeout = timeoutMs;
    }
    void cancelPairing(const std::string& path) override { calls.push_back("cancel " + path); }
    void setTrusted(const std::string& path) override { calls.push_back("trust " + path); }
    void connect(const std::string& path, int) override { calls.push_back("connect " + path); }
    void powerOn(int) override { calls.push_back("power on"); }

    void record(uint64_t call, const std::string& what) {
        if (answers.count(call)) answers[call] += " TWICE";   // a request answered twice is a bug
        else answers[call] = what;
    }
    std::string answer(uint64_t call) const {
        auto it = answers.find(call);
        return it == answers.end() ? "" : it->second;
    }

    std::map<std::string, DeviceInfo> devices;
    std::map<uint64_t, std::string> answers;
    std::vector<std::string> calls;
    int pairTimeout = 0;
    bool silent = false;   // BlueZ does not answer
};

class MapKeys : public Keys {
 public:
    std::string get(const std::string& key) override {
        auto it = values.find(key);
        return it == values.end() ? "" : it->second;
    }
    void set(const std::string& key, const std::string& value) override {
        values[key] = value;
        writes.push_back(key + "=" + value);
    }
    std::map<std::string, std::string> values;
    std::vector<std::string> writes;
};

DeviceInfo dev(const std::string& mac, const std::string& name, bool paired = false, bool trusted = false,
               bool input = false, bool connected = false) {
    DeviceInfo d;
    d.known = true;
    d.mac = mac;
    d.name = name;
    d.paired = paired;
    d.trusted = trusted;
    d.input = input;
    d.connected = connected;
    return d;
}

class AgentTest : public ::testing::Test {
 protected:
    AgentTest() : agent(bus, keys, [this] { return now; }) {
        bus.devices[kPad] = dev(kPadMac, "Pad Pro");
        bus.devices[kPhone] = dev(kPhoneMac, "Phone");
    }
    // Nano writes a key; the store's watcher wakes the agent.
    void nano(const char* key, const std::string& value) {
        keys.values[key] = value;
        agent.keysChanged();
    }
    std::string key(const char* k) { return keys.get(k); }
    // Nano's Linux btWizPair: pair_cmd.
    void startPairing(const std::string& mode, const std::string& pin = "", uint64_t seq = 1) {
        PairCmd c;
        c.seq = seq;
        c.mac = kPadMac;
        c.mode = mode;
        c.pin = pin;
        nano(keys::kPairCmd, formatPairCmd(c));
    }

    FakeBus bus;
    MapKeys keys;
    Ms now = 1000;
    Agent agent;
};

}  // namespace

TEST_F(AgentTest, StartIgnoresAnOldCommandAndClearsAStaleQuestion) {
    keys.values[keys::kPairCmd] = "4\t" + kPadMac + "\task";   // from before a restart
    keys.values[keys::kPairRequest] = "9\t2\t123456";
    keys.values[keys::kReady] = "1";
    agent.start();
    agent.keysChanged();
    EXPECT_TRUE(bus.calls.empty());
    EXPECT_FALSE(agent.pairing());
    EXPECT_EQ(key(keys::kPairRequest), "");
    EXPECT_EQ(key(keys::kReady), "");
    agent.setRegistered(true);
    EXPECT_EQ(key(keys::kReady), "1");
    agent.released();
    EXPECT_EQ(key(keys::kReady), "");
}

TEST_F(AgentTest, AskModeSendsEachQuestionToTheWizard) {
    agent.start();
    startPairing("ask");
    EXPECT_EQ(bus.calls, (std::vector<std::string>{"pair " + kPad}));
    EXPECT_EQ(bus.pairTimeout, Agent::kPairAskTimeoutMs);
    EXPECT_LT(bus.pairTimeout, 320000);   // Nano's kBtAskPairMs: the result comes before it gives up
    EXPECT_EQ(key(keys::kPairResult), "1 pairing");

    // Numeric comparison: the wizard's WS_BT_PAIR_CONFIRM, answered "<seq> confirm".
    agent.requestConfirmation(10, kPad, 4321);
    EXPECT_EQ(key(keys::kPairRequest), "1\t2\t004321");
    EXPECT_EQ(bus.answer(10), "");
    nano(keys::kPairReply, "1 confirm");
    EXPECT_EQ(bus.answer(10), "ok");
    EXPECT_EQ(key(keys::kPairRequest), "");
    EXPECT_EQ(key(keys::kPairReply), "");

    // A PIN (WS_BT_PASSKEY with its 0000 default) and a pass key (WS_BT_PASSKEY_ENTRY).
    agent.requestPinCode(11, kPad);
    EXPECT_EQ(key(keys::kPairRequest), "2\t0\t");
    nano(keys::kPairReply, "2 pin 1234");
    EXPECT_EQ(bus.answer(11), "pin 1234");
    agent.requestPasskey(12, kPad);
    EXPECT_EQ(key(keys::kPairRequest), "3\t1\t");
    nano(keys::kPairReply, "3 pin 012345");
    EXPECT_EQ(bus.answer(12), "passkey 12345");

    // A code to type on the device: shown on "Registering...", nothing asked.
    agent.displayPasskey(kPad, 77);
    EXPECT_EQ(key(keys::kPasskey), "000077");
    EXPECT_EQ(key(keys::kPkVariant), "4");
    EXPECT_TRUE(agent.displayPinCode(kPad, "471100"));   // an old keyboard
    EXPECT_EQ(key(keys::kPasskey), "471100");
    EXPECT_EQ(key(keys::kPkVariant), "5");

    agent.pairDone(kPad, true, "");
    EXPECT_EQ(key(keys::kPairResult), "1 ok");
    EXPECT_EQ(key(keys::kPasskey), "");
    EXPECT_FALSE(agent.pairing());
}

TEST_F(AgentTest, AnAnswerToAnOldQuestionIsDropped) {
    agent.start();
    startPairing("ask");
    agent.requestConfirmation(10, kPad, 1);
    nano(keys::kPairReply, "7 confirm");   // not this question's number
    EXPECT_EQ(bus.answer(10), "");
    EXPECT_EQ(key(keys::kPairReply), "");
    EXPECT_TRUE(agent.asking());
    nano(keys::kPairReply, "1 pin 1234");  // the wrong kind of answer refuses
    EXPECT_EQ(bus.answer(10), "rejected");
}

TEST_F(AgentTest, BackCancelsThePairing) {
    agent.start();
    startPairing("ask");
    agent.requestConfirmation(10, kPad, 1);
    nano(keys::kPairReply, "cancel");   // Back on WS_BT_REGISTERING
    EXPECT_EQ(bus.answer(10), "canceled");
    EXPECT_EQ(bus.calls.back(), "cancel " + kPad);
    EXPECT_EQ(key(keys::kPairRequest), "");
    EXPECT_EQ(key(keys::kPairReply), "");
    // A question after Back is refused at once.
    agent.requestPinCode(11, kPad);
    EXPECT_EQ(bus.answer(11), "canceled");
    agent.pairDone(kPad, false, "org.bluez.Error.AuthenticationCanceled");
    EXPECT_EQ(key(keys::kPairResult), "1 error:AuthenticationCanceled");
}

TEST_F(AgentTest, BackBeforeTheFirstQuestion) {
    agent.start();
    startPairing("ask");
    nano(keys::kPairReply, "cancel");
    EXPECT_EQ(bus.calls.back(), "cancel " + kPad);
    agent.requestConfirmation(10, kPad, 1);
    EXPECT_EQ(bus.answer(10), "canceled");
    EXPECT_EQ(key(keys::kPairRequest), "");
}

TEST_F(AgentTest, AQuestionNobodyAnswersIsRefusedAfterAMinute) {
    agent.start();
    startPairing("ask");
    agent.requestConfirmation(10, kPad, 1);
    EXPECT_EQ(agent.nextDeadline(), now + Agent::kAskTimeoutMs);
    now += Agent::kAskTimeoutMs - 1;
    agent.tick();
    EXPECT_EQ(bus.answer(10), "");
    now += 1;
    agent.tick();
    EXPECT_EQ(bus.answer(10), "rejected");
    EXPECT_EQ(key(keys::kPairRequest), "");
    EXPECT_EQ(agent.nextDeadline(), -1);
}

TEST_F(AgentTest, BlueZWithdrawingAQuestionClearsIt) {
    agent.start();
    startPairing("ask");
    agent.requestConfirmation(10, kPad, 1);
    agent.cancel();
    EXPECT_EQ(bus.answer(10), "");   // no reply is due
    EXPECT_EQ(key(keys::kPairRequest), "");
    EXPECT_FALSE(agent.asking());
}

TEST_F(AgentTest, PinAndAutoModesAnswerThemselves) {
    agent.start();
    startPairing("pin", "8888");
    EXPECT_EQ(bus.pairTimeout, Agent::kPairTimeoutMs);
    EXPECT_LT(bus.pairTimeout, 60000);   // Nano's kBtPairMs
    agent.requestPinCode(1, kPad);
    EXPECT_EQ(bus.answer(1), "pin 8888");
    agent.requestPasskey(2, kPad);
    EXPECT_EQ(bus.answer(2), "passkey 8888");
    agent.requestConfirmation(3, kPad, 5);
    EXPECT_EQ(bus.answer(3), "ok");
    EXPECT_EQ(key(keys::kPairRequest), "");   // nothing asked
    agent.pairDone(kPad, false, "org.bluez.Error.AlreadyExists");
    EXPECT_EQ(key(keys::kPairResult), "1 ok");

    startPairing("auto", "", 2);
    agent.requestPinCode(4, kPad);
    EXPECT_EQ(bus.answer(4), "pin 0000");
    agent.requestPasskey(5, kPad);
    EXPECT_EQ(bus.answer(5), "rejected");   // no pass key to give
    agent.requestAuthorization(6, kPad);
    EXPECT_EQ(bus.answer(6), "ok");
}

TEST_F(AgentTest, PairCommandsTheAgentCannotRun) {
    agent.start();
    PairCmd c;
    c.seq = 5;
    c.mac = "00:00:00:00:00:01";
    c.mode = "auto";
    nano(keys::kPairCmd, formatPairCmd(c));   // BlueZ does not know it
    EXPECT_EQ(key(keys::kPairResult), "5 error:unknown device");
    startPairing("auto", "", 6);
    startPairing("auto", "", 7);              // one at a time
    EXPECT_EQ(key(keys::kPairResult), "7 error:busy");
    nano(keys::kPairCmd, "8\tnot a mac\tauto");
    EXPECT_EQ(key(keys::kPairResult), "7 error:busy");   // ignored
}

TEST_F(AgentTest, InboundOnlyWhileReceiving) {
    agent.start();
    agent.requestConfirmation(1, kPhone, 123456);
    EXPECT_EQ(bus.answer(1), "rejected");
    EXPECT_EQ(key(keys::kInbound), "");
    agent.requestAuthorization(2, kPhone);
    EXPECT_EQ(bus.answer(2), "rejected");
    EXPECT_FALSE(agent.displayPinCode(kPhone, "1234"));
}

TEST_F(AgentTest, InboundAcceptedThroughTheWizard) {
    agent.start();
    nano(keys::kInboundOpen, "1");   // btWizStartReceive
    agent.requestConfirmation(1, kPhone, 123456);
    EXPECT_EQ(key(keys::kInbound), kPhoneMac + "\tPhone\t2\t123456");
    EXPECT_EQ(bus.answer(1), "");
    // A second device meanwhile: busy.
    agent.requestAuthorization(2, kPad);
    EXPECT_EQ(bus.answer(2), "rejected");
    // The wizard reads and clears the key, then the user says Yes (btConfirmInbound).
    keys.values[keys::kInbound] = "";
    nano(keys::kInboundReply, kPhoneMac + " accept");
    EXPECT_EQ(bus.answer(1), "ok");
    EXPECT_EQ(bus.calls.back(), "trust " + kPhone);
    EXPECT_EQ(key(keys::kInboundReply), "");
    EXPECT_FALSE(agent.asking());
    // Its profiles may connect now.
    agent.authorizeService(3, kPhone, "0000110a-0000-1000-8000-00805f9b34fb");
    EXPECT_EQ(bus.answer(3), "ok");
}

// The wizard's Yes: WS_BT_INBOUND_PAIRING runs btWizStopReceive (inbound_open=0, inbound cleared),
// then btWizInboundAcceptAsync sends the accept from its worker.
TEST_F(AgentTest, InboundYesClosesTheScreenBeforeTheAccept) {
    agent.start();
    nano(keys::kInboundOpen, "1");
    agent.requestConfirmation(1, kPhone, 123456);
    keys.values[keys::kInbound] = "";
    nano(keys::kInboundOpen, "0");
    now += 200;
    agent.tick();
    nano(keys::kInboundReply, kPhoneMac + " accept");
    EXPECT_EQ(bus.answer(1), "ok");
    EXPECT_EQ(agent.nextDeadline(), now + Agent::kAskTimeoutMs);   // the acceptance ends by itself
}

TEST_F(AgentTest, InboundPinIsTheDefault0000) {
    agent.start();
    nano(keys::kInboundOpen, "1");
    agent.requestPinCode(1, kPhone);
    EXPECT_EQ(key(keys::kInbound), kPhoneMac + "\tPhone\t0\t");
    nano(keys::kInboundReply, kPhoneMac + " accept");
    EXPECT_EQ(bus.answer(1), "pin 0000");
}

TEST_F(AgentTest, InboundRejectedOrLeft) {
    agent.start();
    nano(keys::kInboundOpen, "1");
    agent.requestAuthorization(1, kPhone);
    nano(keys::kInboundReply, kPhoneMac + " reject");
    EXPECT_EQ(bus.answer(1), "rejected");
    EXPECT_EQ(key(keys::kInbound), "");   // the agent takes back what the wizard did not read

    agent.requestAuthorization(2, kPhone);
    nano(keys::kInboundReply, kPadMac + " accept");   // another device: nothing
    EXPECT_EQ(bus.answer(2), "");
    nano(keys::kInboundOpen, "0");                     // btWizStopReceive (Back)
    EXPECT_EQ(bus.answer(2), "");                      // the Yes path leaves the screen first
    EXPECT_EQ(agent.nextDeadline(), now + Agent::kLeaveGraceMs);
    now += Agent::kLeaveGraceMs;
    agent.tick();
    EXPECT_EQ(bus.answer(2), "rejected");

    // A code shown for a device the user then refuses: the pairing is cancelled.
    nano(keys::kInboundOpen, "1");
    agent.displayPasskey(kPhone, 42);
    EXPECT_EQ(key(keys::kInbound), kPhoneMac + "\tPhone\t4\t000042");
    EXPECT_EQ(key(keys::kPasskey), "000042");
    nano(keys::kInboundReply, kPhoneMac + " reject");
    EXPECT_EQ(bus.calls.back(), "cancel " + kPhone);
}

TEST_F(AgentTest, InboundPasskeyEntryCannotBeAnswered) {
    agent.start();
    nano(keys::kInboundOpen, "1");
    agent.requestPasskey(1, kPhone);
    EXPECT_EQ(key(keys::kInbound), kPhoneMac + "\tPhone\t1\t");
    nano(keys::kInboundReply, kPhoneMac + " accept");
    EXPECT_EQ(bus.answer(1), "rejected");
}

TEST_F(AgentTest, ServicesOfRegisteredDevicesOnly) {
    agent.start();
    agent.authorizeService(1, kPhone, "x");
    EXPECT_EQ(bus.answer(1), "rejected");
    bus.devices[kPhone].paired = true;
    agent.authorizeService(2, kPhone, "x");
    EXPECT_EQ(bus.answer(2), "ok");
    startPairing("auto");
    agent.authorizeService(3, kPad, "x");   // the device being paired
    EXPECT_EQ(bus.answer(3), "ok");
}

TEST_F(AgentTest, WakeReconnectsTrustedInputDevices) {
    agent.start();
    bus.devices[kPad] = dev(kPadMac, "Pad", true, true, true, false);
    bus.devices["/org/bluez/hci0/dev_11_22_33_44_55_77"] = dev("11:22:33:44:55:77", "Pad 2", true, true, true, false);
    bus.devices["/org/bluez/hci0/dev_11_22_33_44_55_88"] = dev("11:22:33:44:55:88", "Connected", true, true, true, true);
    bus.devices["/org/bluez/hci0/dev_11_22_33_44_55_99"] = dev("11:22:33:44:55:99", "Untrusted", true, false, true);
    // Accepted in Receive (so trusted), but its pairing did not go through.
    bus.devices["/org/bluez/hci0/dev_11_22_33_44_55_AA"] = dev("11:22:33:44:55:AA", "Unpaired", false, true, true);
    bus.devices[kPhone] = dev(kPhoneMac, "Speaker", true, true, false);   // not an input device
    nano(keys::kResume, "1");
    EXPECT_EQ(bus.calls, (std::vector<std::string>{"power on"}));
    agent.poweredDone(true);
    EXPECT_EQ(bus.calls.back(), "connect " + kPad);
    agent.connectDone(kPad, false);
    EXPECT_EQ(bus.calls.back(), "connect /org/bluez/hci0/dev_11_22_33_44_55_77");
    agent.connectDone("/org/bluez/hci0/dev_11_22_33_44_55_77", true);
    EXPECT_EQ(bus.calls.size(), 3u);   // nothing else to connect
    EXPECT_EQ(agent.nextDeadline(), -1);
}

// Sixteen players' pads: every one is tried, not the first four, for as long as the 40 s last.
TEST_F(AgentTest, WakeReconnectsEveryPlayersPad) {
    agent.start();
    bus.devices.clear();
    std::vector<std::string> pads;
    for (int i = 10; i < 26; ++i) {
        pads.push_back("/org/bluez/hci0/dev_02_00_00_00_00_" + std::to_string(i));
        bus.devices[pads.back()] = dev("02:00:00:00:00:" + std::to_string(i), "Pad", true, true, true, false);
    }
    nano(keys::kResume, "1");
    agent.poweredDone(true);
    for (size_t i = 0; i < pads.size(); ++i) {
        ASSERT_EQ(bus.calls.back(), "connect " + pads[i]);
        agent.connectDone(pads[i], i % 2 == 0);   // one that is off does not hold up the next
    }
    EXPECT_EQ(bus.calls.size(), 17u);
    EXPECT_EQ(agent.nextDeadline(), -1);
    // The time still ends it: no connect after the 40 s, however many are left.
    nano(keys::kResume, "2");
    agent.poweredDone(true);
    ASSERT_EQ(bus.calls.back(), "connect " + pads[0]);
    now += Agent::kResumeMaxMs;
    agent.tick();
    agent.connectDone(pads[0], true);
    EXPECT_EQ(bus.calls.back(), "connect " + pads[0]);
    EXPECT_EQ(agent.nextDeadline(), -1);
}

TEST_F(AgentTest, WakeStopsOnSleepOrTimeout) {
    agent.start();
    bus.devices[kPad] = dev(kPadMac, "Pad", true, true, true, false);
    nano(keys::kResume, "1");
    agent.poweredDone(true);
    EXPECT_EQ(bus.calls.back(), "connect " + kPad);
    nano(keys::kPowerState, "sleeping");
    agent.connectDone(kPad, true);
    EXPECT_EQ(bus.calls.size(), 2u);

    // The next wake's resume comes while the session still says "sleeping" (BtSleep runs before
    // power.state=awake): it powers on all the same.
    nano(keys::kResume, "2");
    EXPECT_EQ(bus.calls.size(), 3u);
    EXPECT_EQ(bus.calls.back(), "power on");
    agent.poweredDone(false);
    nano(keys::kPowerState, "awake");
    nano(keys::kResume, "3");
    EXPECT_EQ(bus.calls.back(), "power on");
    EXPECT_EQ(agent.nextDeadline(), now + Agent::kResumeMaxMs);
    now += Agent::kResumeMaxMs;
    agent.tick();
    agent.poweredDone(true);   // too late: ignored
    EXPECT_EQ(bus.calls.back(), "power on");
    // A controller that did not power on connects nothing.
    nano(keys::kResume, "4");
    agent.poweredDone(false);
    EXPECT_EQ(bus.calls.back(), "power on");
}

// PR 160: a Bluetooth stick beside the built-in controller. bluetoothctl scans with whichever one
// BlueZ lists first, so the device Nano asks for may be known to the other one only, or to both.
TEST(Devices, TheControllerThatFoundTheDevicePairsIt) {
    const std::string onStick = "/org/bluez/hci1/dev_11_22_33_44_55_66";
    DeviceInfo built = dev(kPadMac, "Pad");
    built.path = kPad;
    DeviceInfo stick = dev(kPadMac, "Pad");
    stick.path = onStick;
    DeviceInfo phone = dev(kPhoneMac, "Phone");
    phone.path = kPhone;
    EXPECT_EQ(deviceToPair({phone, stick}, kPadMac), onStick);
    EXPECT_EQ(deviceToPair({phone, stick}, "aa:bb:cc:dd:ee:ff"), kPhone);
    built.paired = true;   // registered with the built-in one before
    EXPECT_EQ(deviceToPair({built, stick}, kPadMac), onStick);
    stick.paired = true;
    EXPECT_EQ(deviceToPair({built, stick}, kPadMac), kPad);
    EXPECT_EQ(deviceToPair({phone}, kPadMac), "");
    EXPECT_EQ(deviceToPair({}, kPadMac), "");
}

TEST(Devices, AFailedRegistrationWaitsLongerEachTime) {
    EXPECT_EQ(nextRetryMs(0), 2000);
    EXPECT_EQ(nextRetryMs(2000), 4000);
    EXPECT_EQ(nextRetryMs(8000), 16000);
    EXPECT_EQ(nextRetryMs(16000), 30000);
    EXPECT_EQ(nextRetryMs(30000), 30000);
}

TEST_F(AgentTest, APairCommandWhileBlueZIsSilentIsAnswered) {
    agent.start();
    bus.silent = true;
    startPairing("ask");
    EXPECT_EQ(key(keys::kPairResult), "1 error:no answer");
    EXPECT_FALSE(agent.pairing());
    bus.silent = false;
    startPairing("ask", "", 2);
    EXPECT_EQ(key(keys::kPairResult), "2 pairing");
}

TEST_F(AgentTest, AControllerThatComesBackLateAfterAWakeIsAskedAgain) {
    agent.start();
    bus.devices[kPad] = dev(kPadMac, "Pad", true, true, true, false);
    nano(keys::kResume, "1");
    agent.poweredDone(false);   // the controller is not there yet
    EXPECT_EQ(agent.nextDeadline(), now + Agent::kPowerRetryMs);
    agent.tick();
    EXPECT_EQ(bus.calls.size(), 1u);
    now += Agent::kPowerRetryMs;
    agent.tick();
    EXPECT_EQ(bus.calls, (std::vector<std::string>{"power on", "power on"}));
    bus.silent = true;          // on, but the list of devices does not come: the same again
    agent.poweredDone(true);
    bus.silent = false;
    now += Agent::kPowerRetryMs;
    agent.tick();
    agent.poweredDone(true);
    EXPECT_EQ(bus.calls.back(), "connect " + kPad);
    agent.connectDone(kPad, true);
    EXPECT_EQ(agent.nextDeadline(), -1);

    // A controller that never comes back: kPowerTries, then nothing more.
    bus.calls.clear();
    nano(keys::kResume, "2");
    for (int i = 0; i < Agent::kPowerTries; i++) {
        agent.poweredDone(false);
        now += Agent::kPowerRetryMs;
        agent.tick();
    }
    EXPECT_EQ(bus.calls.size(), (size_t)Agent::kPowerTries);
    EXPECT_EQ(agent.nextDeadline(), -1);
}

// The headphones that played when the device went to sleep come back after the pads, as Android's
// stack brings back the last ones when it turns Bluetooth on. Others that are registered do not.
TEST_F(AgentTest, WakeReconnectsTheHeadphonesConnectedAtTheSleep) {
    const std::string kBuds = "/org/bluez/hci0/dev_00_00_00_00_00_01";
    const std::string kSpeaker = "/org/bluez/hci0/dev_00_00_00_00_00_02";
    agent.start();
    bus.devices[kPad] = dev(kPadMac, "Pad", true, true, true, false);
    bus.devices[kSpeaker] = dev("00:00:00:00:00:02", "Speaker", true, true);
    bus.devices[kSpeaker].audio = true;
    bus.devices[kBuds] = dev("00:00:00:00:00:01", "Buds", true, true, false, true);
    bus.devices[kBuds].audio = true;
    nano(keys::kPowerState, "sleeping");
    EXPECT_TRUE(bus.calls.empty());
    bus.devices[kBuds].connected = false;
    nano(keys::kResume, "1");
    agent.poweredDone(true);
    nano(keys::kPowerState, "awake");
    EXPECT_EQ(bus.calls.back(), "connect " + kPad);
    // Asleep again before their turn: they are still the ones to bring back.
    nano(keys::kPowerState, "sleeping");
    agent.connectDone(kPad, false);   // the first wake's try, ended by the sleep
    nano(keys::kResume, "2");
    agent.poweredDone(true);
    nano(keys::kPowerState, "awake");
    agent.connectDone(kPad, false);
    EXPECT_EQ(bus.calls.back(), "connect " + kBuds);
    agent.connectDone(kBuds, true);
    EXPECT_EQ(agent.nextDeadline(), -1);

    // Switched off by the user since: a sleep with none connected brings none back.
    nano(keys::kPowerState, "sleeping");
    nano(keys::kResume, "3");
    agent.poweredDone(true);
    agent.connectDone(kPad, false);
    EXPECT_EQ(bus.calls.back(), "connect " + kPad);
    EXPECT_EQ(agent.nextDeadline(), -1);
}

// Sixteen registered pads that are all switched off take 8 s each: the headphones still get their try within
// the 40 s. Without headphones to bring back, the pads have all of the time.
TEST_F(AgentTest, WakeKeepsTimeForTheHeadphones) {
    const std::string kBuds = "/org/bluez/hci0/dev_00_00_00_00_00_01";
    agent.start();
    bus.devices.clear();
    for (int i = 10; i < 26; ++i)
        bus.devices["/org/bluez/hci0/dev_02_00_00_00_00_" + std::to_string(i)] =
            dev("02:00:00:00:00:" + std::to_string(i), "Pad", true, true, true, false);
    bus.devices[kBuds] = dev("00:00:00:00:00:01", "Buds", true, true, false, true);
    bus.devices[kBuds].audio = true;
    // Every try takes its whole time; what was tried until the agent stops.
    auto wake = [&](const std::string& value) {
        bus.calls.clear();
        nano(keys::kResume, value);
        agent.poweredDone(true);
        nano(keys::kPowerState, "awake");
        std::vector<std::string> tried;
        while (agent.nextDeadline() >= 0 && tried.size() < 20) {
            tried.push_back(bus.calls.back().substr(std::string("connect ").size()));
            now += Agent::kConnectTimeoutMs;
            agent.connectDone(tried.back(), false);
            agent.tick();
        }
        return tried;
    };
    nano(keys::kPowerState, "sleeping");
    bus.devices[kBuds].connected = false;
    std::vector<std::string> tried = wake("1");
    ASSERT_EQ(tried.size(), 5u);
    EXPECT_EQ(tried.back(), kBuds);

    nano(keys::kPowerState, "sleeping");   // nothing connected now, so no headphones to bring back
    tried = wake("2");
    EXPECT_EQ(tried.size(), 5u);
    for (const std::string& path : tried) EXPECT_NE(path, kBuds);
}

// Registering a pad was left running (Home held), Receive was opened and shows a phone's question when the
// pad asks: the phone keeps its question, and each of the two calls gets one answer.
TEST_F(AgentTest, APadsQuestionDoesNotReplaceThePhonesOnScreen) {
    agent.start();
    startPairing("ask");
    nano(keys::kInboundOpen, "1");
    agent.requestConfirmation(1, kPhone, 123456);
    agent.requestConfirmation(2, kPad, 5);
    EXPECT_EQ(bus.answer(2), "rejected");
    EXPECT_EQ(key(keys::kPairRequest), "");
    nano(keys::kInboundReply, kPhoneMac + " accept");
    EXPECT_EQ(bus.answer(1), "ok");
}

TEST_F(AgentTest, ASecondQuestionOfOnePairingAnswersTheFirst) {
    agent.start();
    startPairing("ask");
    agent.requestPinCode(1, kPad);
    agent.requestConfirmation(2, kPad, 5);
    EXPECT_EQ(bus.answer(1), "rejected");
    EXPECT_EQ(key(keys::kPairRequest), "2\t2\t000005");
    nano(keys::kPairReply, "2 confirm");
    EXPECT_EQ(bus.answer(2), "ok");
}

// Back, then the device's next question: refused in every mode, and none of its services connects.
TEST_F(AgentTest, NothingIsAnsweredForAPairingAfterBack) {
    agent.start();
    uint64_t seq = 0;
    for (const char* mode : {"ask", "pin", "auto"}) {
        const uint64_t call = 10 * ++seq;
        startPairing(mode, std::string(mode) == "pin" ? "1234" : "", seq);
        nano(keys::kPairReply, "cancel");
        agent.requestPinCode(call, kPad);
        agent.requestPasskey(call + 1, kPad);
        agent.requestConfirmation(call + 2, kPad, 5);
        agent.requestAuthorization(call + 3, kPad);
        for (uint64_t c = call; c < call + 4; ++c) EXPECT_EQ(bus.answer(c), "canceled") << mode << " " << c;
        agent.authorizeService(call + 4, kPad, "x");
        EXPECT_EQ(bus.answer(call + 4), "rejected") << mode;
        agent.displayPasskey(kPad, 77);
        EXPECT_FALSE(agent.displayPinCode(kPad, "1234"));
        EXPECT_EQ(key(keys::kPasskey), "") << mode;
        agent.pairDone(kPad, false, "org.bluez.Error.AuthenticationCanceled");
    }
    startPairing("auto", "", 9);   // the next registration is not touched by it
    agent.requestAuthorization(90, kPad);
    EXPECT_EQ(bus.answer(90), "ok");
}

// A keyboard registered through Receive: BlueZ shows its code again for each key typed on it.
TEST_F(AgentTest, TypingTheCodeOnAnAcceptedKeyboardKeepsItsPairing) {
    agent.start();
    nano(keys::kInboundOpen, "1");
    agent.displayPasskey(kPhone, 42);
    keys.values[keys::kInbound] = "";
    nano(keys::kInboundOpen, "0");
    nano(keys::kInboundReply, kPhoneMac + " accept");
    for (int typed = 0; typed < 6; ++typed) {
        now += 20000;   // a slow typist: two minutes in all
        agent.tick();
        agent.displayPasskey(kPhone, 42);
    }
    EXPECT_EQ(bus.calls, (std::vector<std::string>{"trust " + kPhone}));   // no cancel
    EXPECT_EQ(key(keys::kPasskey), "000042");
    EXPECT_EQ(key(keys::kInbound), "");   // not asked about again
    // Over: its code does not stay for the next registration's screen.
    now += Agent::kAskTimeoutMs;
    agent.tick();
    EXPECT_EQ(key(keys::kPasskey), "");
    EXPECT_EQ(key(keys::kPkVariant), "");
    EXPECT_EQ(agent.nextDeadline(), -1);
}

// The keyboard's pairing failed and the player opens Receive again within the minute: asked about anew.
TEST_F(AgentTest, ReceiveOpenedAgainAsksAboutTheSameDevice) {
    agent.start();
    nano(keys::kInboundOpen, "1");
    agent.displayPasskey(kPhone, 42);
    nano(keys::kInboundOpen, "0");
    nano(keys::kInboundReply, kPhoneMac + " accept");
    nano(keys::kInboundOpen, "1");
    agent.displayPasskey(kPhone, 43);
    EXPECT_EQ(key(keys::kInbound), kPhoneMac + "\tPhone\t4\t000043");
    EXPECT_TRUE(agent.asking());
}

// A phone the player accepted and deleted later is not let in on the old Yes.
TEST_F(AgentTest, AnAcceptedDeviceThatWasDeletedIsRefused) {
    agent.start();
    nano(keys::kInboundOpen, "1");
    agent.requestConfirmation(1, kPhone, 123456);
    nano(keys::kInboundOpen, "0");
    nano(keys::kInboundReply, kPhoneMac + " accept");
    bus.devices[kPhone].paired = true;
    agent.authorizeService(2, kPhone, "x");
    EXPECT_EQ(bus.answer(2), "ok");
    bus.devices[kPhone].paired = false;
    agent.authorizeService(3, kPhone, "x");
    EXPECT_EQ(bus.answer(3), "rejected");

    // Accepted, but its pairing never went through: the Yes ends after a minute.
    nano(keys::kInboundOpen, "1");
    agent.requestConfirmation(4, kPhone, 123456);
    nano(keys::kInboundOpen, "0");
    nano(keys::kInboundReply, kPhoneMac + " accept");
    now += Agent::kAskTimeoutMs - 1;
    agent.tick();
    agent.authorizeService(5, kPhone, "x");
    EXPECT_EQ(bus.answer(5), "ok");
    now += 1;
    agent.tick();
    agent.authorizeService(6, kPhone, "x");
    EXPECT_EQ(bus.answer(6), "rejected");
}

// "Enter this pass key on the device" must not show a refused or withdrawn device's code.
TEST_F(AgentTest, ARefusedDevicesCodeGoesWithIt) {
    agent.start();
    nano(keys::kInboundOpen, "1");
    agent.displayPasskey(kPhone, 42);
    nano(keys::kInboundReply, kPhoneMac + " reject");
    EXPECT_EQ(key(keys::kPasskey), "");
    agent.displayPasskey(kPhone, 43);
    agent.cancel();
    EXPECT_EQ(key(keys::kPasskey), "");
    agent.displayPasskey(kPhone, 44);
    now += Agent::kAskTimeoutMs;
    agent.tick();
    EXPECT_EQ(key(keys::kPasskey), "");
    EXPECT_EQ(key(keys::kPkVariant), "");
}

TEST_F(AgentTest, StartClearsWhatAKilledAgentLeftOnScreen) {
    keys.values[keys::kInbound] = kPhoneMac + "\tPhone\t4\t000042";
    keys.values[keys::kPasskey] = "000042";
    keys.values[keys::kPkVariant] = "4";
    keys.values[keys::kPairReply] = "1 confirm";
    agent.start();
    for (const char* k : {keys::kInbound, keys::kPasskey, keys::kPkVariant, keys::kPairReply}) EXPECT_EQ(key(k), "") << k;
}

// Two sleeps in quick succession: what the first wake asked for is answered during the second.
TEST_F(AgentTest, AnEarlierWakesAnswersDoNotCountForTheNext) {
    agent.start();
    bus.devices[kPad] = dev(kPadMac, "Pad", true, true, true, false);
    nano(keys::kResume, "1");
    nano(keys::kPowerState, "sleeping");
    nano(keys::kResume, "2");
    agent.poweredDone(true);    // the first wake's: the controller is not on yet
    EXPECT_EQ(bus.calls, (std::vector<std::string>{"power on", "power on"}));
    agent.poweredDone(true);
    EXPECT_EQ(bus.calls.back(), "connect " + kPad);
    nano(keys::kPowerState, "awake");
    nano(keys::kPowerState, "sleeping");
    nano(keys::kResume, "3");
    agent.poweredDone(true);
    EXPECT_EQ(bus.calls.size(), 5u);
    agent.connectDone(kPad, false);   // the second wake's: the third's try goes on
    EXPECT_NE(agent.nextDeadline(), -1);
    agent.connectDone(kPad, true);
    EXPECT_EQ(agent.nextDeadline(), -1);
}

// Bluetooth switched off while a pairing still runs (the wizard was closed on it): Nano is told at once.
// It would wait its 320 s for the result, and Register would start no other pairing until then.
TEST_F(AgentTest, AnAgentThatStopsEndsThePairing) {
    agent.start();
    agent.setRegistered(true);
    startPairing("ask", "", 3);
    agent.requestConfirmation(10, kPad, 1);
    agent.stop();
    EXPECT_EQ(key(keys::kPairResult), "3 error:Stopped");
    EXPECT_EQ(key(keys::kPairRequest), "");
    EXPECT_EQ(key(keys::kReady), "");
    EXPECT_FALSE(agent.pairing());
    EXPECT_FALSE(agent.asking());
}

TEST_F(AgentTest, AnAgentThatStopsKeepsTheLastResult) {
    agent.start();
    startPairing("ask");
    agent.pairDone(kPad, true, "");
    agent.stop();
    EXPECT_EQ(key(keys::kPairResult), "1 ok");
}

// The agent was killed in a pairing: the next one says that it failed. A pairing that ended keeps its result.
TEST_F(AgentTest, StartFailsThePairingAKilledAgentLeft) {
    keys.values[keys::kPairCmd] = "4\t" + kPadMac + "\task";
    keys.values[keys::kPairResult] = "4 pairing";
    agent.start();
    agent.keysChanged();
    EXPECT_EQ(key(keys::kPairResult), "4 error:Stopped");
    EXPECT_TRUE(bus.calls.empty());
    keys.values[keys::kPairResult] = "4 ok";
    agent.start();
    EXPECT_EQ(key(keys::kPairResult), "4 ok");
}

// Back right after Register: the agent sees the command and the "cancel" in one look.
TEST_F(AgentTest, BackSeenTogetherWithTheCommandCancelsIt) {
    agent.start();
    keys.values[keys::kPairReply] = "cancel";
    startPairing("ask");
    EXPECT_EQ(bus.calls, (std::vector<std::string>{"pair " + kPad, "cancel " + kPad}));
    agent.requestConfirmation(10, kPad, 1);
    EXPECT_EQ(bus.answer(10), "canceled");
}

// No to "Do the codes match?", or Back on a question: "<seq> cancel".
TEST_F(AgentTest, ANoToAQuestionRefusesThePairing) {
    agent.start();
    startPairing("ask");
    agent.requestConfirmation(10, kPad, 123456);
    nano(keys::kPairReply, "1 cancel");
    EXPECT_EQ(bus.answer(10), "rejected");
    EXPECT_EQ(key(keys::kPairRequest), "");
    agent.requestAuthorization(11, kPad);
    EXPECT_EQ(bus.answer(11), "canceled");
    agent.authorizeService(12, kPad, "x");
    EXPECT_EQ(bus.answer(12), "rejected");
}
