// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Usb module (modules/Usb.h) over a fake system side: supported only with a gadget block and its
// UDC; nothing before Nano's first frame; a computer gets the slots bound, a config, a responder and
// a bind; the UDC's state makes it connected; drives that come and go while connected are bound and
// told to the responder, a full queue is tried again; unplug, the responder's end, sleep and
// usb:transfer:on.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "modules/Usb.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;
namespace usb = thimsy::session::usb;

namespace {

constexpr const char kArc[] =
    R"({"model":"Anbernic RG ARC-D","usb":{"gadget":{"udc":"fcc00000.usb","role":"peripheral","cable":"extcon","max_speed":"high-speed"}}})";

class FakeUsbIo : public usb::UsbIo {
 public:
    explicit FakeUsbIo(FakeServices* svc) : svc_(svc) {}

    bool udcExists(const std::string& udc) override { return udcPresent && udc == "fcc00000.usb"; }
    bool prepare(const usb::Gadget& g, const std::string& model, const std::string& serial, std::string* err) override {
        prepared = g.udc + " " + model + " " + serial;
        if (!prepareOk) *err = "configfs has no usb_gadget";
        return prepareOk;
    }
    std::string udcState(const std::string&) override { return udc; }
    std::string extconState() override { return extcon; }
    std::string unitSerial() override { return "c3d9b8674f4b94f6"; }
    usb::BindResult bind(const std::string& u) override {
        calls.push_back("bind " + u);
        return bindResult;
    }
    void unbind() override { calls.push_back("unbind"); }
    bool bindSlot(size_t slot, const usb::SlotFill& f, std::string*) override {
        calls.push_back("bindslot " + std::to_string(slot) + " " + f.path);
        return true;
    }
    void unbindSlot(size_t slot) override { calls.push_back("unbindslot " + std::to_string(slot)); }
    pid_t startResponder(const std::string& c, Services::ExitFn onExit) override {
        conf = c;
        calls.push_back("start");
        SpawnSpec s;
        s.argv = {"umtprd", "-conf", usb::kConfFile};
        return svc_->spawn(std::move(s), std::move(onExit));
    }
    void stopResponder(pid_t pid) override { calls.push_back("stop " + std::to_string(pid)); }
    usb::SendResult send(const std::string& text) override {
        if (sendAgain > 0) {
            --sendAgain;
            return usb::SendResult::Again;
        }
        calls.push_back("send " + text);
        return usb::SendResult::Ok;
    }
    void clearLeftover() override { calls.push_back("leftover"); }

    bool count(const std::string& c) const {
        for (const std::string& s : calls) {
            if (s == c) return true;
        }
        return false;
    }

    bool udcPresent = true;
    bool prepareOk = true;
    std::string udc = "not attached";
    std::string extcon = "USB=0\nUSB-HOST=0\nSDP=0\nCDP=0\nDCP=0\n";
    usb::BindResult bindResult = usb::BindResult::Ok;
    int sendAgain = 0;
    std::string prepared;
    std::string conf;
    std::vector<std::string> calls;

 private:
    FakeServices* svc_;
};

struct UsbRig : Rig {
    FakeUsbIo* io = nullptr;
    UsbModule* mod = nullptr;

    void startModule(const char* device = kArc) {
        svc.setDevice(device);
        std::unique_ptr<FakeUsbIo> owned(new FakeUsbIo(&svc));
        io = owned.get();
        std::unique_ptr<UsbModule> m(new UsbModule(std::move(owned)));
        mod = m.get();
        start(std::move(m));
    }
    std::string key(const char* k) { return svc.store().get(k); }
    void volumes(const std::string& list) {
        svc.write(usb::kVolumesJson, "{\"version\":1,\"volumes\":[" + list + "]}");
        setKey(usb::kVolumesSerialKey, std::to_string(++serial));
    }
    void cable(const std::string& extcon) {
        io->extcon = extcon;
        Uevent ev;
        ev.action = "change";
        ev.subsystem = "extcon";
        host->uevent(ev);
    }
    void sleepSteps(SleepPhase phase) {
        for (const ModuleStep& s : host->sleepSteps()) {
            if (s.phase == phase) host->runSleepStep(s.hook);
        }
    }
    // Plug a computer in after Nano's first frame, and bring the connection up to "connected".
    void connect() {
        setKey(usb::kFirstFrameKey, "1");
        cable("USB=1\nSDP=1\n");
        advance(usb::kBindFirstMs);
        io->udc = "configured";
        advance(usb::kPollMs);
        ASSERT_EQ(key(usb::kStateKey), "connected");
    }
    int serial = 0;
};

std::string vol(const std::string& id, const std::string& kind, bool boot) {
    return "{\"id\":\"" + id + "\",\"state\":\"mounted\",\"path\":\"/storage/" + id + "\",\"kind\":\"" + kind +
           "\",\"boot_disk\":" + (boot ? "true" : "false") + "}";
}

}  // namespace

TEST(UsbModule, NoGadgetBlockNoTransfer) {
    UsbRig r;
    r.startModule("{}");
    EXPECT_TRUE(r.running("Usb"));
    EXPECT_EQ(r.key(usb::kSupportedKey), "0");
    EXPECT_EQ(r.key(usb::kStateKey), "");
    EXPECT_EQ(r.ask("1:usb:transfer:on"), "error:unsupported");
    EXPECT_TRUE(r.io->prepared.empty());
    EXPECT_TRUE(r.svc.logged("no usb.gadget block"));
}

TEST(UsbModule, NoUdcOrNoConfigfsNoTransfer) {
    {
        UsbRig r;
        r.svc.setDevice(kArc);
        std::unique_ptr<FakeUsbIo> io(new FakeUsbIo(&r.svc));
        io->udcPresent = false;
        r.start(std::unique_ptr<Module>(new UsbModule(std::move(io))));
        EXPECT_EQ(r.key(usb::kSupportedKey), "0");
        EXPECT_TRUE(r.svc.logged("no UDC fcc00000.usb"));
    }
    {
        UsbRig r;
        r.svc.setDevice(kArc);
        std::unique_ptr<FakeUsbIo> io(new FakeUsbIo(&r.svc));
        io->prepareOk = false;
        r.start(std::unique_ptr<Module>(new UsbModule(std::move(io))));
        EXPECT_EQ(r.key(usb::kSupportedKey), "0");
        EXPECT_TRUE(r.svc.logged("kmsg Usb: no file transfer: configfs has no usb_gadget"));
    }
}

TEST(UsbModule, TheGadgetIsMadeAtStartAndNothingRunsUntilNanoHasDrawn) {
    UsbRig r;
    r.startModule();
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
    EXPECT_EQ(r.io->prepared, "fcc00000.usb Anbernic RG ARC-D " + usb::serialFor("c3d9b8674f4b94f6"));
    EXPECT_TRUE(r.io->count("leftover"));
    EXPECT_EQ(r.key(usb::kStateKey), "unplugged");
    r.cable("USB=1\nSDP=1\n");
    EXPECT_TRUE(r.svc.spawned.empty());
    EXPECT_EQ(r.key(usb::kStateKey), "connecting");
    r.setKey(usb::kFirstFrameKey, "1");
    ASSERT_EQ(r.svc.spawned.size(), 1u);
    EXPECT_EQ(r.key(usb::kResponderKey), std::to_string(r.svc.pids[0]));
}

TEST(UsbModule, AComputerGetsTheDrivesAResponderAndABind) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("9602-C755", "sd", true) + "," + vol("1234-ABCD", "sd", false));
    r.connect();
    // The slots were bound before the responder started, and its config says which are filled.
    const std::vector<std::string> want = {"bindslot 0 /storage/9602-C755", "bindslot 1 /storage/1234-ABCD", "start",
                                           "bind fcc00000.usb"};
    ASSERT_GE(r.io->calls.size(), want.size() + 1);
    EXPECT_EQ(std::vector<std::string>(r.io->calls.begin() + 1, r.io->calls.begin() + 1 + want.size()), want);
    EXPECT_NE(r.io->conf.find("\"Game card\" \"rw,removable\"\n"), std::string::npos);
    EXPECT_NE(r.io->conf.find("\"SD card\" \"rw,removable\"\n"), std::string::npos);
    EXPECT_NE(r.io->conf.find("\"SD card 2\" \"rw,removable,notmounted\"\n"), std::string::npos);
    // The product is the device's name, Thimsy without one.
    EXPECT_NE(r.io->conf.find("product \"Thimsy\""), std::string::npos);
    // Nothing to tell the responder: its config has it all.
    for (const std::string& c : r.io->calls) EXPECT_EQ(c.find("send"), std::string::npos) << c;
}

TEST(UsbModule, TheSystemNameIsWhatTheComputerShows) {
    UsbRig r;
    r.startModule();
    r.svc.store().set(usb::kSystemNameKey, "Kris's ARC");
    r.connect();
    EXPECT_NE(r.io->conf.find("product \"Kris's ARC\""), std::string::npos);
}

TEST(UsbModule, ABusyBindIsRetried) {
    UsbRig r;
    r.startModule();
    r.io->bindResult = usb::BindResult::Busy;
    r.setKey(usb::kFirstFrameKey, "1");
    r.cable("SDP=1\n");
    r.advance(usb::kBindFirstMs);
    r.advance(usb::kBindRetryMs);
    r.io->bindResult = usb::BindResult::Ok;
    r.advance(usb::kBindRetryMs);
    int binds = 0;
    for (const std::string& c : r.io->calls) binds += c == "bind fcc00000.usb";
    EXPECT_EQ(binds, 3);
    EXPECT_EQ(r.key(usb::kStateKey), "connecting");
}

TEST(UsbModule, DrivesThatComeAndGoWhileConnected) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("9602-C755", "sd", true));
    r.connect();
    r.io->calls.clear();
    r.volumes(vol("9602-C755", "sd", true) + "," + vol("AAAA-0001", "usb", false));
    EXPECT_EQ(r.io->calls, (std::vector<std::string>{"bindslot 5 /storage/AAAA-0001", "send mount:USB drive 1"}));
    r.io->calls.clear();
    r.volumes(vol("9602-C755", "sd", true));
    // The computer is told first, then the bind is detached.
    EXPECT_EQ(r.io->calls, (std::vector<std::string>{"send unmount:USB drive 1", "unbindslot 5"}));
}

TEST(UsbModule, AFullQueueIsTriedAgainAtTheNextLook) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.io->sendAgain = 1;
    r.volumes(vol("AAAA-0001", "usb", false));
    EXPECT_FALSE(r.io->count("send mount:USB drive 1"));
    r.advance(usb::kPollMs);
    EXPECT_TRUE(r.io->count("send mount:USB drive 1"));
}

TEST(UsbModule, NothingIsSentUntilTheUdcIsConfigured) {
    UsbRig r;
    r.startModule();
    r.setKey(usb::kFirstFrameKey, "1");
    r.cable("SDP=1\n");
    r.advance(usb::kBindFirstMs);   // bound, not configured yet
    r.volumes(vol("AAAA-0001", "usb", false));
    EXPECT_TRUE(r.io->count("bindslot 5 /storage/AAAA-0001"));
    EXPECT_FALSE(r.io->count("send mount:USB drive 1"));
    r.io->udc = "configured";
    r.advance(usb::kPollMs);
    EXPECT_TRUE(r.io->count("send mount:USB drive 1"));
    EXPECT_EQ(r.key(usb::kStateKey), "connected");
}

TEST(UsbModule, UnplugEndsTheConnection) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("AAAA-0001", "usb", false));
    r.connect();
    const pid_t pid = r.svc.pids[0];
    r.io->calls.clear();
    r.cable("USB=0\nSDP=0\n");
    EXPECT_EQ(r.io->calls, (std::vector<std::string>{"unbind", "stop " + std::to_string(pid), "unbindslot 5"}));
    EXPECT_EQ(r.key(usb::kStateKey), "unplugged");
    EXPECT_EQ(r.key(usb::kResponderKey), "");
    EXPECT_EQ(r.key(usb::kSerialKey), "1");
    r.svc.finish(0, 143);   // the SIGTERM'd responder is reaped: nothing more happens
    EXPECT_EQ(r.key(usb::kStateKey), "unplugged");
    EXPECT_EQ(r.svc.spawned.size(), 1u);
    // A charger is not a computer.
    r.cable("USB=0\nDCP=1\n");
    EXPECT_EQ(r.key(usb::kStateKey), "charger");
    EXPECT_EQ(r.svc.spawned.size(), 1u);
}

TEST(UsbModule, AResponderThatEndsIsStartedAgainAfterABackOff) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.svc.finish(0, 1);
    EXPECT_EQ(r.key(usb::kStateKey), "failed:responder");
    EXPECT_EQ(r.key(usb::kSerialKey), "1");
    r.advance(usb::retryDelay(1));
    EXPECT_EQ(r.svc.spawned.size(), 2u);
    EXPECT_EQ(r.key(usb::kStateKey), "connecting");
}

TEST(UsbModule, TransferOnTriesAFailureAgainNow) {
    UsbRig r;
    r.startModule();
    r.connect();
    EXPECT_EQ(r.ask("4:usb:transfer:on"), "ok");   // up: kept
    EXPECT_EQ(r.svc.spawned.size(), 1u);
    r.svc.finish(0, 1);
    EXPECT_EQ(r.ask("5:usb:transfer:on"), "ok");
    EXPECT_EQ(r.svc.spawned.size(), 2u);
    EXPECT_EQ(r.ask("6:usb:transfer:off"), "error:unknown request usb:transfer:off");
}

TEST(UsbModule, SleepEndsTheConnectionAndWakeStartsAFreshOne) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.sleepSteps(SleepPhase::PreSuspend);
    EXPECT_EQ(r.key(usb::kStateKey), "connecting");   // a computer is still on the cable, nothing runs
    EXPECT_EQ(r.key(usb::kResponderKey), "");
    EXPECT_TRUE(r.io->count("stop " + std::to_string(r.svc.pids[0])));
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_EQ(r.svc.spawned.size(), 2u);
}

TEST(UsbModule, TheSessionsStopEndsTheConnection) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.host->stop();
    EXPECT_TRUE(r.io->count("unbind"));
    EXPECT_TRUE(r.io->count("stop " + std::to_string(r.svc.pids[0])));
    r.host.reset();
}

TEST(UsbModule, NoTimerWhileUnplugged) {
    UsbRig r;
    r.startModule();
    r.setKey(usb::kFirstFrameKey, "1");
    EXPECT_EQ(r.host->nextDeadline(), kNever);
    r.connect();
    EXPECT_NE(r.host->nextDeadline(), kNever);   // the UDC's state, once a second
    r.cable("USB=0\n");
    EXPECT_EQ(r.host->nextDeadline(), kNever);
}
