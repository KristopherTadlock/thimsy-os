// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Usb module (modules/Usb.h) over a fake system side: supported only with a gadget block and its
// UDC; nothing before Nano's first frame; a computer gets the slots bound, a config, a responder and
// a bind; the UDC's state makes it connected; drives that come and go while connected are bound and
// told to the responder, a full queue is tried again; unplug, the responder's end, sleep and
// usb:transfer:on; an eject that lets the slot go first, or finds it busy; a connection a session
// before left, adopted; a gadget that is not there yet, looked for a while and at each event; what a
// computer copied, written out when it goes, without waiting for it.
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/VolumePolicy.h"
#include "gtest/gtest.h"
#include "io/Mounter.h"
#include "modules/Usb.h"
#include "session_sys_fake.h"
#include "thimsy/boot_marks.h"

using namespace sessionsys_test;
namespace usb = thimsy::session::usb;

namespace {

constexpr const char kArc[] =
    R"({"model":"Anbernic RG ARC-D","usb":{"gadget":{"udc":"fcc00000.usb","role":"peripheral","cable":"extcon","max_speed":"high-speed"}}})";

class FakeUsbIo : public usb::UsbIo {
 public:
    explicit FakeUsbIo(FakeServices* svc) : svc_(svc) {}

    bool udcExists(const std::string& udc) override { return udcPresent && udc == "fcc00000.usb"; }
    bool prepare(const usb::Gadget& g, const std::string& model, const std::string& serial, bool debug,
                 std::string* err) override {
        prepared = g.udc + " " + model + " " + serial + (debug ? " debug" : "");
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
        boundReadOnly[slot] = f.readOnly;
        mountedAnew[slot] = false;
        return true;
    }
    bool slotIsCurrent(size_t slot, const std::string&) override { return !mountedAnew[slot]; }
    void unbindSlot(size_t slot) override { calls.push_back("unbindslot " + std::to_string(slot)); }
    usb::ReleaseResult releaseSlot(size_t slot) override {
        calls.push_back("release " + std::to_string(slot));
        if (busyReleases > 0) {
            --busyReleases;
            return usb::ReleaseResult::Busy;
        }
        return releaseResult;
    }
    void debugLink(bool up) override { calls.push_back(up ? "debuglink up" : "debuglink down"); }
    bool adoptDebugLink() override { return debugLinkLeft; }
    void pause(Ms ms) override { paused += ms; }
    pid_t writeOut(const std::string& dev, Services::ExitFn onExit) override {
        if (failWriteOut) return -1;
        writeOuts.push_back(dev);
        writeOutEnds.push_back(std::move(onExit));
        return 9000 + static_cast<pid_t>(writeOuts.size());
    }
    // The n-th write-out's child (0 first) ends.
    void endWriteOut(size_t n, int code = 0) {
        ASSERT_LT(n, writeOutEnds.size());
        ASSERT_TRUE(writeOutEnds[n] != nullptr);
        const Services::ExitFn fn = std::move(writeOutEnds[n]);
        writeOutEnds[n] = nullptr;
        fn(9001 + static_cast<pid_t>(n), exitStatus(code));
    }
    pid_t liveConnection(const std::string& u) override { return u == "fcc00000.usb" ? live : 0; }
    int watchExit(pid_t) override {
        int p[2];
        if (pipe(p) != 0) return -1;
        exitWrite = p[1];
        return p[0];
    }
    std::string readKept() override { return kept; }
    void writeKept(const std::string& text) override { kept = text; }
    pid_t startResponder(const std::string& c, Services::ExitFn onExit) override {
        conf = c;
        calls.push_back("start");
        SpawnSpec s;
        s.argv = {"umtprd", "-conf", usb::kConfFile};
        return svc_->spawn(std::move(s), std::move(onExit));
    }
    void stopResponder(pid_t pid) override { calls.push_back("stop " + std::to_string(pid)); }
    std::string responderLastLine() override { return lastLine; }
    usb::SendResult send(const std::string& text) override {
        if (sendAgain > 0) {
            --sendAgain;
            return usb::SendResult::Again;
        }
        calls.push_back("send " + text);
        return usb::SendResult::Ok;
    }
    void clearLeftover() override {
        calls.push_back("leftover");
        kept.clear();
    }
    ~FakeUsbIo() override {
        if (exitWrite >= 0) close(exitWrite);
    }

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
    int busyReleases = 0;
    usb::ReleaseResult releaseResult = usb::ReleaseResult::Ok;
    Ms paused = 0;
    pid_t live = 0;
    bool debugLinkLeft = false;   // a session before left its debug link up
    int exitWrite = -1;
    bool failWriteOut = false;
    std::vector<std::string> writeOuts;             // the devices, in order
    std::vector<Services::ExitFn> writeOutEnds;
    std::string kept;
    std::string lastLine;
    std::string prepared;
    std::string conf;
    std::vector<std::string> calls;
    std::array<bool, usb::kSlotCount> boundReadOnly{};   // as the last bindSlot of each slot asked
    std::array<bool, usb::kSlotCount> mountedAnew{};     // the drive has another mount than the slot's bind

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
    // The module on a board whose controller is not there yet (`udc` false: the port in host role, a
    // late probe) or whose gadget cannot be made yet (`prepare` false).
    void startUnsupported(bool udc = false, bool prepare = true) {
        svc.setDevice(kArc);
        std::unique_ptr<FakeUsbIo> owned(new FakeUsbIo(&svc));
        owned->udcPresent = udc;
        owned->prepareOk = prepare;
        io = owned.get();
        start(std::unique_ptr<Module>(new UsbModule(std::move(owned))));
        ASSERT_EQ(key(usb::kSupportedKey), "0");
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

// The same with its block device, as the session writes it.
std::string volOn(const std::string& dev, const std::string& id, const std::string& kind, bool boot,
                  bool readOnly = false) {
    std::string v = vol(id, kind, boot);
    v.pop_back();
    return v + ",\"dev\":\"" + dev + "\",\"read_only\":" + (readOnly ? "true" : "false") + "}";
}

constexpr const char kGames[] = "/dev/mmcblk1p6";
constexpr const char kStick[] = "/dev/sda1";
std::string gamesVol() { return volOn(kGames, "9602-C755", "sd", true); }
std::string stickVol() { return volOn(kStick, "AAAA-0001", "usb", false); }
using Devices = std::vector<std::string>;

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

// File Transfer's "supported" is not decided once (TODO.md U2): a UDC that probes late, or a
// gadget that cannot be made at the start, is looked at again -- on its uevent and on a timer --
// and the row appears without a session restart. No gadget block in device.json stays final.
TEST(UsbModule, ALateUdcBecomesSupportedOnItsUevent) {
    UsbRig r;
    r.svc.setDevice(kArc);
    std::unique_ptr<FakeUsbIo> owned(new FakeUsbIo(&r.svc));
    owned->udcPresent = false;
    r.io = owned.get();
    r.start(std::unique_ptr<Module>(new UsbModule(std::move(owned))));
    EXPECT_EQ(r.key(usb::kSupportedKey), "0");
    EXPECT_EQ(r.ask("1:usb:transfer:on"), "error:unsupported");
    r.io->udcPresent = true;   // the controller probes, in its device role
    Uevent ev;
    ev.action = "add";
    ev.subsystem = "udc";
    r.host->uevent(ev);
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
    EXPECT_TRUE(r.svc.logged("file transfer is supported now"));
    EXPECT_EQ(r.ask("2:usb:transfer:on"), "ok");
}

TEST(UsbModule, ALateUdcBecomesSupportedOnTheRetryTimer) {
    UsbRig r;
    r.svc.setDevice(kArc);
    std::unique_ptr<FakeUsbIo> owned(new FakeUsbIo(&r.svc));
    owned->prepareOk = false;   // configfs not ready at the start
    r.io = owned.get();
    r.start(std::unique_ptr<Module>(new UsbModule(std::move(owned))));
    EXPECT_EQ(r.key(usb::kSupportedKey), "0");
    r.io->prepareOk = true;
    r.advance(usb::kSupportedRetryMs - 1);
    EXPECT_EQ(r.key(usb::kSupportedKey), "0");   // not yet: no busy retry
    r.advance(1);
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
}

// The other moments the decision is made again. None of these moves the clock, so the retry timer is
// not what makes them pass.
TEST(UsbModule, ALateUdcBecomesSupportedOnNanosRequest) {
    UsbRig r;
    r.startUnsupported();
    EXPECT_EQ(r.ask("1:usb:transfer:on"), "error:unsupported");
    r.io->udcPresent = true;
    EXPECT_EQ(r.ask("2:usb:transfer:on"), "ok");
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
}

TEST(UsbModule, ALateUdcBecomesSupportedOnNanosFirstFrame) {
    UsbRig r;
    r.startUnsupported();
    r.io->udcPresent = true;
    r.volumes(vol("9602-C755", "sd", true));   // not a moment of its own: it comes often at boot
    EXPECT_EQ(r.key(usb::kSupportedKey), "0");
    r.setKey(usb::kFirstFrameKey, "1");
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
    // The frame also made the connection ready: a computer gets one, with the drive already read.
    r.cable("USB=1\nSDP=1\n");
    EXPECT_EQ(r.svc.spawned.size(), 1u);
    EXPECT_TRUE(r.io->count("bindslot 0 /storage/9602-C755"));
}

// CU-FIRST-BOOT-17: Nano never draws, and the cable still connects once the deferred services ran.
TEST(UsbModule, TheCableConnectsWithoutAFirstFrame) {
    UsbRig r;
    r.startUnsupported();
    r.io->udcPresent = true;
    r.cable("USB=1\nSDP=1\n");
    r.setKey(bootmarks::kDeferredDoneKey, "0");
    EXPECT_EQ(r.svc.spawned.size(), 0u);
    r.setKey(bootmarks::kDeferredDoneKey, "1");
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
    EXPECT_EQ(r.svc.spawned.size(), 1u);
}

// The first ARC-D: umtprd ended at once at each start, and the session's log said only "exited 1".
TEST(UsbModule, AResponderThatFailsSaysWhy) {
    UsbRig r;
    r.startModule();
    r.setKey(usb::kFirstFrameKey, "1");
    r.cable("USB=1\nSDP=1\n");
    ASSERT_EQ(r.svc.spawned.size(), 1u);
    r.io->lastLine = "mq_open error 22 (Invalid argument)";
    r.svc.finish(0, 1);
    EXPECT_TRUE(r.svc.logged("exited 1: mq_open error 22 (Invalid argument)"));
}

TEST(UsbModule, ALateUdcBecomesSupportedOnTheWake) {
    UsbRig r;
    r.startUnsupported();
    r.io->udcPresent = true;
    r.sleepSteps(SleepPhase::PreSuspend);
    EXPECT_EQ(r.key(usb::kSupportedKey), "0");
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
}

// CU-GROUP-W40-2: the timer looks for a minute after the start or an event, then the module costs
// nothing until the next event; a controller that comes later sends one.
TEST(UsbModule, AnAbsentUdcIsLookedForAMinuteThenWaitedFor) {
    UsbRig r;
    r.startUnsupported();
    for (int i = 0; i < usb::kSupportedRetries; ++i) {
        ASSERT_NE(r.host->nextDeadline(), kNever) << i;
        r.advance(usb::kSupportedRetryMs);
    }
    EXPECT_EQ(r.host->nextDeadline(), kNever);
    r.io->udcPresent = true;
    r.advance(usb::kSupportedRetryMs * 10);
    EXPECT_EQ(r.key(usb::kSupportedKey), "0");
    Uevent ev;
    ev.action = "add";
    ev.subsystem = "udc";
    r.host->uevent(ev);
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
}

TEST(UsbModule, AnEventOpensANewMinuteOfLooks) {
    UsbRig r;
    r.startUnsupported(true, false);
    r.advance(usb::kSupportedRetryMs);
    for (int i = 0; i < usb::kSupportedRetries; ++i) r.advance(usb::kSupportedRetryMs);
    ASSERT_EQ(r.host->nextDeadline(), kNever);
    EXPECT_EQ(r.ask("1:usb:transfer:on"), "error:unsupported");
    r.io->prepareOk = true;   // the gadget can be made a moment after the request: no uevent says so
    EXPECT_NE(r.host->nextDeadline(), kNever);
    r.advance(usb::kSupportedRetryMs);
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
}

// A look that finds nothing new writes nothing: each write wakes every reader of the props folder.
TEST(UsbModule, ALookThatFindsNothingNewWritesNoKey) {
    UsbRig r;
    r.startUnsupported();
    const std::string file = r.svc.root() + "/run/thimsy/props/" + usb::kSupportedKey;
    struct stat before, after;
    ASSERT_EQ(stat(file.c_str(), &before), 0);
    r.advance(usb::kSupportedRetryMs);
    ASSERT_EQ(stat(file.c_str(), &after), 0);
    EXPECT_EQ(before.st_ino, after.st_ino);   // a write is a new file renamed over the old one
}

// USB Debugging turned on while there is no gadget: kept for when there is one, and the timer that
// looks for it stays armed (run() would find no deadline and cancel it).
TEST(UsbModule, UsbDebuggingWhileUnsupportedKeepsTheLooks) {
    UsbRig r;
    r.startUnsupported();
    r.setKey(usb::kDebugKey, "1");
    EXPECT_EQ(r.key(usb::kDebugStateKey), "off");
    r.io->udcPresent = true;
    r.advance(usb::kSupportedRetryMs);
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
    EXPECT_EQ(r.key(usb::kDebugStateKey), "waiting");
}

TEST(UsbModule, NoGadgetBlockIsNotRetried) {
    UsbRig r;
    r.startModule("{}");
    r.advance(usb::kSupportedRetryMs * 2);
    Uevent ev;
    ev.action = "add";
    ev.subsystem = "udc";
    r.host->uevent(ev);
    EXPECT_EQ(r.key(usb::kSupportedKey), "0");
    EXPECT_TRUE(r.io->prepared.empty());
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

// U1: a drive mounted read-only for nano (OA-29) is bound read-only and offered read-only, and
// taking ownership of it during the connection binds it again writable.
TEST(UsbModule, ADriveReadOnlyForNanoIsBoundAndOfferedReadOnly) {
    UsbRig r;
    r.startModule();
    const std::string foreign =
        "{\"id\":\"ext4-1\",\"state\":\"mounted\",\"path\":\"/storage/ext4-1\",\"kind\":\"usb\",\"boot_disk\":false,"
        "\"read_only\":false,\"ownership\":\"";
    r.volumes(vol("9602-C755", "sd", true) + "," + foreign + "needs_decision\"}");
    r.connect();
    EXPECT_TRUE(r.io->count("bindslot 5 /storage/ext4-1"));
    EXPECT_FALSE(r.io->boundReadOnly[0]);
    EXPECT_TRUE(r.io->boundReadOnly[5]);
    EXPECT_NE(r.io->conf.find("\"Game card\" \"rw,removable\"\n"), std::string::npos);
    EXPECT_NE(r.io->conf.find("\"USB drive 1\" \"ro,removable\"\n"), std::string::npos);

    r.io->calls.clear();
    r.volumes(vol("9602-C755", "sd", true) + "," + foreign + "nano\"}");
    EXPECT_TRUE(r.io->count("bindslot 5 /storage/ext4-1"));
    EXPECT_FALSE(r.io->boundReadOnly[5]);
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

// A card pulled and put in again while the session was busy: volumes.json reads as before, but the slot
// shows the card that was pulled, and what the computer copied to it was lost without an error.
TEST(UsbModule, ACardPutInAgainUnseenIsBoundAgain) {
    UsbRig r;
    r.startModule();
    const std::string list = vol("9602-C755", "sd", true) + "," + vol("1234-ABCD", "sd", false);
    r.volumes(list);
    r.connect();
    r.io->calls.clear();
    r.volumes(list);
    EXPECT_TRUE(r.io->calls.empty());   // the same mounts: a copy goes on undisturbed
    r.io->mountedAnew[1] = true;
    r.volumes(list);
    EXPECT_EQ(r.io->calls, (std::vector<std::string>{"send unmount:SD card", "unbindslot 1",
                                                     "bindslot 1 /storage/1234-ABCD", "send mount:SD card"}));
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
    r.advance(usb::kUnplugHoldMs);   // the hold's end, the one timer left
    EXPECT_EQ(r.host->nextDeadline(), kNever);
}

// ---- A computer keeps the device from suspending (mtp_plan.md 4.6) ----------------------------------

TEST(UsbModule, AConnectedComputerThatStaysIdleHoldsTheDevice) {
    UsbRig r;
    r.startModule();
    EXPECT_EQ(r.host->dozeReason(), "");
    EXPECT_FALSE(r.host->dozeParksNano());
    r.connect();
    EXPECT_EQ(r.host->dozeReason(), "Usb: a computer is connected over USB");
    EXPECT_TRUE(r.host->dozeParksNano());
    const int changes = r.svc.dozeChanges;
    for (int i = 0; i < 3600; ++i) r.advance(usb::kPollMs);   // an hour with nothing moving
    EXPECT_NE(r.host->dozeReason(), "");
    EXPECT_EQ(r.svc.dozeChanges, changes);
}

TEST(UsbModule, AnUnplugLetsTheDeviceGoAfterAMomentForTheChargersEvent) {
    UsbRig r;
    r.startModule();
    r.connect();
    const int changes = r.svc.dozeChanges;
    r.cable("USB=0\n");
    r.advance(usb::kUnplugHoldMs - 1);
    EXPECT_NE(r.host->dozeReason(), "");
    r.advance(1);
    EXPECT_EQ(r.host->dozeReason(), "");
    EXPECT_EQ(r.svc.dozeChanges, changes + 1);
}

TEST(UsbModule, AChargerNeverHoldsTheDevice) {
    UsbRig r;
    r.startModule();
    r.setKey(usb::kFirstFrameKey, "1");
    r.cable("USB=0\nDCP=1\n");
    EXPECT_EQ(r.host->dozeReason(), "");
    EXPECT_EQ(r.host->nextDeadline(), kNever);
}

// A charger that reads as a computer's port, with no data lines: held only while it might still come up.
TEST(UsbModule, AChargerThatReadsAsAPortIsLetGo) {
    UsbRig r;
    r.startModule();
    r.setKey(usb::kFirstFrameKey, "1");
    r.cable("USB=1\nSDP=1\n");
    EXPECT_NE(r.host->dozeReason(), "");
    for (Ms t = 0; t < usb::kHostGoneHoldMs; t += usb::kPollMs) r.advance(usb::kPollMs);
    EXPECT_EQ(r.host->dozeReason(), "");
    r.advance(usb::kPollMs);   // and it does not come back while the cable stays
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, AComputerThatGoesToSleepWithTheCableInIsLetGo) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.io->udc = "suspended";
    r.advance(usb::kPollMs);
    EXPECT_NE(r.host->dozeReason(), "");   // a moment: a bus reset looks the same
    for (Ms t = 0; t < usb::kHostGoneHoldMs; t += usb::kPollMs) r.advance(usb::kPollMs);
    EXPECT_EQ(r.host->dozeReason(), "");
    r.io->udc = "configured";   // the computer is back before the device slept
    r.advance(usb::kPollMs);
    EXPECT_NE(r.host->dozeReason(), "");
}

TEST(UsbModule, AResponderThatCrashesIsStartedAgainWithTheDeviceStillHeld) {
    UsbRig r;
    r.startModule();
    r.connect();
    const int changes = r.svc.dozeChanges;
    ASSERT_TRUE(r.svc.finish(0, 1));
    EXPECT_NE(r.host->dozeReason(), "");
    r.advance(usb::retryDelay(1));
    r.advance(usb::kBindFirstMs);
    r.advance(usb::kPollMs);
    ASSERT_EQ(r.key(usb::kStateKey), "connected");
    r.advance(usb::kHostGoneHoldMs);
    EXPECT_NE(r.host->dozeReason(), "");
    EXPECT_EQ(r.svc.dozeChanges, changes);
}

TEST(UsbModule, AResponderThatStaysDownLetsTheDeviceGo) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.svc.failSpawn = true;
    ASSERT_TRUE(r.svc.finish(0, 1));
    for (Ms t = 0; t <= usb::kHostGoneHoldMs; t += usb::kPollMs) r.advance(usb::kPollMs);
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, TheSleepStepEndsTheHoldAndTheWakeHoldsWhileItComesUp) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.sleepSteps(SleepPhase::PreSuspend);
    EXPECT_EQ(r.host->dozeReason(), "");
    // Woken (a computer plugged into a sleeping device, a dark wake too): not configured yet.
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_NE(r.host->dozeReason(), "");
}

TEST(UsbModule, ABoardThatReadsItsUdcHoldsOnlyForAHostThatWasSeen) {
    UsbRig r;
    r.startModule(
        R"({"model":"x","usb":{"gadget":{"udc":"fcc00000.usb","role":"peripheral","cable":"udc"}}})");
    r.setKey(usb::kFirstFrameKey, "1");
    r.advance(usb::kBindFirstMs);
    r.advance(usb::kPollMs);
    EXPECT_EQ(r.host->dozeReason(), "");   // bound and waiting for a cable
    r.io->udc = "configured";
    r.advance(usb::kPollMs);
    EXPECT_NE(r.host->dozeReason(), "");
    r.io->udc = "not attached";
    for (Ms t = 0; t <= usb::kHostGoneHoldMs; t += usb::kPollMs) r.advance(usb::kPollMs);
    EXPECT_EQ(r.host->dozeReason(), "");
}

// ---- Once the computer has gone behind a dark screen: the screen timeout ----------------------------

namespace {

constexpr const char kState[] = "sys.thimsy.power.state";
constexpr const char kTimeout[] = "persist.thimsy.system.screen_off_timeout";
constexpr const char kWaiting[] = "Usb: the computer is gone: the screen timeout runs";

// A computer connected, the screen off (Power, or Nano's timeout).
void sleepConnected(UsbRig& r) {
    r.startModule();
    r.connect();
    r.setKey(kState, "sleeping");
}

// The cable pulled, and the hold's short time over.
void pull(UsbRig& r) {
    r.cable("USB=0\n");
    r.advance(usb::kUnplugHoldMs);
}

}  // namespace

TEST(UsbModule, AnUnplugBehindADarkScreenWaitsTheScreenTimeoutFromTheUnplug) {
    UsbRig r;
    sleepConnected(r);
    const int changes = r.svc.dozeChanges;
    pull(r);
    EXPECT_EQ(r.host->dozeReason(), kWaiting);
    r.advance(60000 - usb::kUnplugHoldMs - 1);
    EXPECT_EQ(r.host->dozeReason(), kWaiting);
    const int before = r.svc.dozeChanges;
    r.advance(1);
    EXPECT_EQ(r.host->dozeReason(), "");
    EXPECT_GT(before, changes);
    EXPECT_EQ(r.svc.dozeChanges, before + 1);   // the doze ends
    EXPECT_EQ(r.host->nextDeadline(), kNever);
}

TEST(UsbModule, TheWaitIsTheUsersScreenTimeout) {
    UsbRig r;
    sleepConnected(r);
    r.setKey(kTimeout, "300000");
    pull(r);
    r.advance(300000 - usb::kUnplugHoldMs - 1);
    EXPECT_EQ(r.host->dozeReason(), kWaiting);
    r.advance(1);
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, WithScreenTimeoutNeverTheDeviceStaysUpAfterTheUnplug) {
    UsbRig r;
    sleepConnected(r);
    r.setKey(kTimeout, "-1");
    pull(r);
    r.advance(24 * 3600 * 1000);
    EXPECT_EQ(r.host->dozeReason(), kWaiting);
}

TEST(UsbModule, AnUnplugWithTheScreenOnLeavesTheTimeoutToNano) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.setKey(kState, "awake");
    pull(r);
    EXPECT_EQ(r.host->dozeReason(), "");
    r.setKey(kState, "sleeping");   // nothing left to wait for
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, AComputerBackInsideTheWaitHoldsAgain) {
    UsbRig r;
    sleepConnected(r);
    pull(r);
    r.advance(30000);
    r.connect();
    EXPECT_EQ(r.host->dozeReason(), "Usb: a computer is connected over USB");
    r.advance(120000);
    EXPECT_NE(r.host->dozeReason(), "");
    pull(r);   // and pulled again: the whole timeout from this pull
    r.advance(60000 - usb::kUnplugHoldMs - 1);
    EXPECT_EQ(r.host->dozeReason(), kWaiting);
}

TEST(UsbModule, AWakeEndsTheWaitAndTheNextSleepSuspends) {
    UsbRig r;
    sleepConnected(r);
    pull(r);
    r.setKey(kState, "awake");
    EXPECT_EQ(r.host->dozeReason(), "");
    r.setKey(kState, "sleeping");
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, ASleepAskedBeforeTheWakeIsHeardDoesNotWait) {
    UsbRig r;
    sleepConnected(r);
    pull(r);
    r.svc.store().set(kState, "awake");   // the module's key watch not yet told
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, AClosedLidSuspendsOnceTheComputerIsGone) {
    UsbRig r;
    r.svc.lidIsClosed = true;
    sleepConnected(r);
    EXPECT_NE(r.host->dozeReason(), "");   // connected: held, lid closed or not
    pull(r);
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, ALidClosedDuringTheWaitEndsIt) {
    UsbRig r;
    sleepConnected(r);
    pull(r);
    r.svc.lidIsClosed = true;
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, AComputerThatGoesWithTheCableInStartsTheWaitAtTheHoldsEnd) {
    UsbRig r;
    sleepConnected(r);
    r.io->udc = "suspended";
    r.advance(usb::kPollMs);
    for (Ms t = 0; t < usb::kHostGoneHoldMs; t += usb::kPollMs) r.advance(usb::kPollMs);
    EXPECT_EQ(r.host->dozeReason(), kWaiting);
    r.advance(60000 - 1);
    EXPECT_EQ(r.host->dozeReason(), kWaiting);
    r.advance(1);
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, AResponderThatStaysDownBehindADarkScreenStartsTheWait) {
    UsbRig r;
    sleepConnected(r);
    r.svc.failSpawn = true;
    ASSERT_TRUE(r.svc.finish(0, 1));
    for (Ms t = 0; t <= usb::kHostGoneHoldMs; t += usb::kPollMs) r.advance(usb::kPollMs);
    EXPECT_EQ(r.host->dozeReason(), kWaiting);
}

// A PC port that is off or asleep at the wake (the dark wake of an unplug or a plug-in): no computer
// was there, so there is nothing to wait out, with Never too.
TEST(UsbModule, AWakeOnAPortNoComputerAnswersSuspendsWhenTheHoldEnds) {
    UsbRig r;
    sleepConnected(r);
    r.setKey(kTimeout, "-1");
    r.sleepSteps(SleepPhase::PreSuspend);
    r.io->udc = "powered";
    r.sleepSteps(SleepPhase::PostWake);
    EXPECT_NE(r.host->dozeReason(), "");
    for (Ms t = 0; t <= usb::kHostGoneHoldMs; t += usb::kPollMs) r.advance(usb::kPollMs);
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, ADeadPortAfterAComputerUsedWithTheScreenOnDoesNotWait) {
    UsbRig r;
    r.startModule();
    r.connect();
    pull(r);
    r.io->udc = "not attached";
    r.cable("USB=1\nSDP=1\n");
    r.setKey(kState, "sleeping");
    for (Ms t = 0; t <= usb::kHostGoneHoldMs; t += usb::kPollMs) r.advance(usb::kPollMs);
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, PowerAfterThePullInsideTheHoldDoesNotWait) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.cable("USB=0\n");
    r.setKey(kState, "sleeping");
    EXPECT_NE(r.host->dozeReason(), "");   // PlugWake's 2 s
    r.advance(usb::kUnplugHoldMs);
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(UsbModule, PowerAfterTheComputerWentWithTheCableInDoesNotWait) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.io->udc = "suspended";
    r.advance(usb::kPollMs);
    r.setKey(kState, "sleeping");
    for (Ms t = 0; t < usb::kHostGoneHoldMs; t += usb::kPollMs) r.advance(usb::kPollMs);
    EXPECT_EQ(r.host->dozeReason(), "");
}

// The computer back behind that dark screen is connected with the screen off again: its unplug waits.
TEST(UsbModule, AComputerBackAfterAnExplicitSleepWaitsAtItsUnplug) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.cable("USB=0\n");
    r.setKey(kState, "sleeping");
    r.connect();
    pull(r);
    EXPECT_EQ(r.host->dozeReason(), kWaiting);
}

// ---- Eject (W40-D8d) --------------------------------------------------------------------------------

TEST(UsbModule, AnEjectTellsTheComputerThenLetsTheSlotGo) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("AAAA-0001", "usb", false));
    r.connect();
    r.io->calls.clear();
    EXPECT_EQ(r.host->releaseDrive("AAAA-0001"), "");
    EXPECT_EQ(r.io->calls, (std::vector<std::string>{"send unmount:USB drive 1", "release 5"}));
    // The eject's volumes.json (the drive ejected) changes nothing more.
    r.io->calls.clear();
    r.volumes("");
    EXPECT_TRUE(r.io->calls.empty());
    EXPECT_EQ(r.io->kept, "");
    // Another drive, or none in a slot, is none of this module's business.
    EXPECT_EQ(r.host->releaseDrive("9602-C755"), "");
    EXPECT_TRUE(r.io->calls.empty());
}

TEST(UsbModule, AnEjectWhileAFileIsCopiedIsBusyAndTheComputerGetsTheDriveBack) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("AAAA-0001", "usb", false));
    r.connect();
    r.io->calls.clear();
    r.io->busyReleases = 1000;
    EXPECT_EQ(r.host->releaseDrive("AAAA-0001"), "busy: a computer is copying a file on it");
    EXPECT_EQ(r.io->paused, usb::kReleaseWindowMs);
    ASSERT_GE(r.io->calls.size(), 3u);
    EXPECT_EQ(r.io->calls.front(), "send unmount:USB drive 1");
    EXPECT_EQ(r.io->calls.back(), "send mount:USB drive 1");
    EXPECT_FALSE(r.io->count("unbindslot 5"));
    EXPECT_NE(r.io->kept.find("5\t1\tsame\t0\tAAAA-0001\t/storage/AAAA-0001\n"), std::string::npos);
    // The file ends within the window: the eject goes on.
    r.io->calls.clear();
    r.io->paused = 0;
    r.io->busyReleases = 3;
    EXPECT_EQ(r.host->releaseDrive("AAAA-0001"), "");
    EXPECT_EQ(r.io->paused, 3 * usb::kReleaseRetryMs);
    EXPECT_FALSE(r.io->count("send mount:USB drive 1"));
}

TEST(UsbModule, AFailedEjectBringsTheDriveBackWithTheNextVolumesJson) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("AAAA-0001", "usb", false));
    r.connect();
    EXPECT_EQ(r.host->releaseDrive("AAAA-0001"), "");
    r.io->calls.clear();
    r.volumes(vol("AAAA-0001", "usb", false));   // still mounted: the drive's own umount failed
    EXPECT_EQ(r.io->calls, (std::vector<std::string>{"bindslot 5 /storage/AAAA-0001", "send mount:USB drive 1"}));
}

TEST(UsbModule, AnEjectWithNoComputerHasNothingToLetGo) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("AAAA-0001", "usb", false));
    r.setKey(usb::kFirstFrameKey, "1");
    r.io->calls.clear();
    EXPECT_EQ(r.host->releaseDrive("AAAA-0001"), "");
    EXPECT_TRUE(r.io->calls.empty());
}

TEST(UsbModule, ASlotThatCannotBeUnmountedRefusesTheEject) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("AAAA-0001", "usb", false));
    r.connect();
    r.io->releaseResult = usb::ReleaseResult::Error;
    EXPECT_EQ(r.host->releaseDrive("AAAA-0001"), "its file transfer slot could not be detached");
    EXPECT_TRUE(r.io->count("send mount:USB drive 1"));
}

// ---- What a session that restarts finds (W40-D8d) ------------------------------------------------

TEST(UsbModule, TheSlotsAreKeptForASessionThatRestarts) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("9602-C755", "sd", true) + "," + vol("AAAA-0001", "usb", false));
    r.connect();
    EXPECT_EQ(r.io->kept,
              "0\t1\tsame\t0\t9602-C755\t/storage/9602-C755\n"
              "5\t1\tsame\t0\tAAAA-0001\t/storage/AAAA-0001\n");
    r.cable("USB=0\n");
    EXPECT_EQ(r.io->kept, "");
}

struct AdoptRig : UsbRig {
    bool debugLinkLeft = false;
    void startAdopting(const std::string& kept, const std::string& udc, const std::string& extcon) {
        svc.setDevice(kArc);
        std::unique_ptr<FakeUsbIo> owned(new FakeUsbIo(&svc));
        io = owned.get();
        io->live = 4242;
        io->debugLinkLeft = debugLinkLeft;
        io->kept = kept;
        io->udc = udc;
        io->extcon = extcon;
        svc.store().set(usb::kFirstFrameKey, "1");
        start(std::unique_ptr<Module>(new UsbModule(std::move(owned))));
    }
};

TEST(UsbModule, ALiveConnectionIsAdopted) {
    AdoptRig r;
    r.svc.write(usb::kVolumesJson, "{\"version\":1,\"volumes\":[" + vol("AAAA-0001", "usb", false) + "," +
                                       vol("1234-ABCD", "sd", false) + "]}");
    r.startAdopting("5\t1\tsame\t0\tAAAA-0001\t/storage/AAAA-0001\n", "configured", "USB=1\nSDP=1\n");
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
    EXPECT_EQ(r.key(usb::kStateKey), "connected");
    EXPECT_EQ(r.key(usb::kResponderKey), "4242");
    EXPECT_TRUE(r.io->prepared.empty());   // the gadget is bound: left as it is
    EXPECT_FALSE(r.io->count("leftover"));
    EXPECT_FALSE(r.io->count("start"));
    EXPECT_FALSE(r.io->count("bindslot 5 /storage/AAAA-0001"));
    // The card that came while no session ran is added as for any insert.
    EXPECT_TRUE(r.io->count("bindslot 1 /storage/1234-ABCD"));
    EXPECT_TRUE(r.io->count("send mount:SD card"));
    EXPECT_FALSE(r.io->count("send mount:USB drive 1"));
    EXPECT_EQ(r.svc.watched.size(), 1u);
    EXPECT_TRUE(r.svc.logged("adopted umtprd 4242"));
    // Its end comes through the pidfd: a fresh connection after the back-off.
    const int fd = *r.svc.watched.begin();
    r.host->fdReady(fd);
    EXPECT_EQ(r.key(usb::kStateKey), "failed:responder");
    EXPECT_TRUE(r.svc.watched.empty());
    EXPECT_TRUE(r.io->count("unbindslot 5"));
    r.advance(usb::retryDelay(1));
    EXPECT_EQ(r.svc.spawned.size(), 1u);
}

TEST(UsbModule, AnAdoptedConnectionWhoseDriveWentIsToldSo) {
    AdoptRig r;
    r.svc.write(usb::kVolumesJson, "{\"version\":1,\"volumes\":[]}");
    r.startAdopting("5\t1\tsame\t0\tAAAA-0001\t/storage/AAAA-0001\n3\t0\tstale\t0\t-\t-\n", "configured",
                    "SDP=1\n");
    EXPECT_TRUE(r.io->count("send unmount:USB drive 1"));
    EXPECT_TRUE(r.io->count("unbindslot 5"));
    EXPECT_TRUE(r.io->count("send unmount:SD card 3"));
    EXPECT_EQ(r.io->kept, "");
}

// The card was pulled and put in again while no session ran: the kept slot names it, but its bind is of
// the card that was pulled.
TEST(UsbModule, AnAdoptedConnectionWhoseCardWasPutInAgainIsBoundAgain) {
    AdoptRig r;
    const std::string list = vol("1234-ABCD", "sd", false);
    r.svc.write(usb::kVolumesJson, "{\"version\":1,\"volumes\":[" + list + "]}");
    r.startAdopting("1\t1\tsame\t0\t1234-ABCD\t/storage/1234-ABCD\n", "configured", "SDP=1\n");
    EXPECT_FALSE(r.io->count("unbindslot 1"));
    r.io->calls.clear();
    r.io->mountedAnew[1] = true;   // the session has looked at the drives: the card has its new mount
    r.volumes(list);
    EXPECT_EQ(r.io->calls, (std::vector<std::string>{"send unmount:SD card", "unbindslot 1",
                                                     "bindslot 1 /storage/1234-ABCD", "send mount:SD card"}));
    EXPECT_EQ(r.key(usb::kResponderKey), "4242");   // the computer's connection stays
}

TEST(UsbModule, AnAdoptedConnectionWithNoComputerEnds) {
    AdoptRig r;
    r.startAdopting("", "configured", "USB=0\n");
    EXPECT_TRUE(r.io->count("unbind"));
    EXPECT_TRUE(r.io->count("stop 4242"));
    EXPECT_EQ(r.key(usb::kStateKey), "unplugged");
    EXPECT_TRUE(r.svc.watched.empty());
}

TEST(UsbModule, NoLiveConnectionMeansTheLeftoverIsCleared) {
    UsbRig r;
    r.startModule();
    EXPECT_TRUE(r.io->count("leftover"));
    EXPECT_FALSE(r.io->prepared.empty());
}

TEST(UsbModule, ADeviceThatReadsItsUdcBindsFirstAndSeesTheComputerAfter) {
    UsbRig r;
    r.startModule(
        R"({"model":"Some Unit","usb":{"gadget":{"udc":"fcc00000.usb","role":"peripheral","cable":"udc","max_speed":"high-speed"}}})");
    EXPECT_EQ(r.key(usb::kSupportedKey), "1");
    EXPECT_EQ(r.key(usb::kStateKey), "unplugged");
    EXPECT_TRUE(r.svc.spawned.empty());
    // Nothing is bound, so the UDC reads "not attached": the gadget must still come up.
    r.setKey(usb::kFirstFrameKey, "1");
    ASSERT_EQ(r.svc.spawned.size(), 1u);
    r.advance(usb::kBindFirstMs);
    EXPECT_TRUE(r.io->count("bind fcc00000.usb"));
    r.advance(5 * usb::kPollMs);
    EXPECT_EQ(r.key(usb::kStateKey), "unplugged");
    EXPECT_FALSE(r.io->count("unbind"));
    r.io->udc = "configured";
    r.advance(usb::kPollMs);
    EXPECT_EQ(r.key(usb::kStateKey), "connected");
    // The computer goes: that connection ends, and a fresh one waits for the next.
    r.io->udc = "not attached";
    r.advance(usb::kPollMs);
    EXPECT_TRUE(r.io->count("unbind"));
    EXPECT_TRUE(r.io->count("stop " + std::to_string(r.svc.pids[0])));
    EXPECT_EQ(r.key(usb::kStateKey), "unplugged");
    r.advance(2 * usb::kPollMs);
    EXPECT_EQ(r.svc.spawned.size(), 2u);
    EXPECT_EQ(r.key(usb::kStateKey), "unplugged");
}

// USB Debugging (parity-14): the debug link (the NCM device's address and udhcpd) follows a
// configured gadget with NCM linked and goes at unplug; sys.thimsy.usb.debug says where it is.
TEST(UsbModule, TheDebugLinkFollowsAConfiguredGadget) {
    UsbRig r;
    r.startModule();
    EXPECT_EQ(r.key(usb::kDebugStateKey), "off");
    r.setKey(usb::kDebugKey, "1");
    EXPECT_EQ(r.key(usb::kDebugStateKey), "waiting");
    EXPECT_FALSE(r.io->count("debuglink up"));
    r.connect();
    // The responder started on a gadget with NCM linked.
    EXPECT_NE(r.io->prepared.find(" debug"), std::string::npos);
    EXPECT_TRUE(r.io->count("debuglink up"));
    EXPECT_EQ(r.key(usb::kDebugStateKey), "up");
    r.io->calls.clear();
    r.cable("USB=0\nSDP=0\n");
    EXPECT_TRUE(r.io->count("debuglink down"));
    EXPECT_EQ(r.key(usb::kDebugStateKey), "waiting");
    // Off: no link, whatever the cable does.
    r.setKey(usb::kDebugKey, "0");
    EXPECT_EQ(r.key(usb::kDebugStateKey), "off");
    r.io->calls.clear();
    r.connect();
    EXPECT_FALSE(r.io->count("debuglink up"));
    EXPECT_EQ(r.io->prepared.find(" debug"), std::string::npos);
}

// The gadget's shape changes with USB Debugging, so a connection that is up ends and a new one
// starts on the new gadget (unbind, stop, prepare, start, bind), as a responder restart does.
TEST(UsbModule, TogglingUsbDebuggingWhileConnectedStartsAFreshConnection) {
    UsbRig r;
    r.startModule();
    r.connect();
    const pid_t first = r.svc.pids[0];
    EXPECT_EQ(r.io->prepared.find(" debug"), std::string::npos);
    r.io->calls.clear();
    r.setKey(usb::kDebugKey, "1");
    EXPECT_TRUE(r.io->count("unbind"));
    EXPECT_TRUE(r.io->count("stop " + std::to_string(first)));
    ASSERT_GE(r.svc.spawned.size(), 2u);
    EXPECT_NE(r.io->prepared.find(" debug"), std::string::npos);
    r.advance(usb::kBindFirstMs);
    r.advance(usb::kPollMs);
    EXPECT_EQ(r.key(usb::kStateKey), "connected");
    EXPECT_TRUE(r.io->count("debuglink up"));
    EXPECT_EQ(r.key(usb::kDebugStateKey), "up");
}

// The restart is one step on a unit with extcon: the old connection's binds go before the new ones are
// made. A bind over a bind left the first one after an eject, and the card stayed mounted.
TEST(UsbModule, TogglingUsbDebuggingBindsEachDriveOnce) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("AAAA-0001", "usb", false));
    r.connect();
    const pid_t first = r.svc.pids[0];
    r.io->calls.clear();
    r.setKey(usb::kDebugKey, "1");
    EXPECT_EQ(r.io->calls, (std::vector<std::string>{"unbind", "stop " + std::to_string(first), "unbindslot 5",
                                                     "bindslot 5 /storage/AAAA-0001", "start"}));
}

// A session that starts again takes over the debug link with the connection: no second udhcpd while
// USB Debugging is on, and the link goes when it was turned off meanwhile.
TEST(UsbModule, TheDebugLinkIsAdoptedWithItsConnection) {
    AdoptRig on;
    on.debugLinkLeft = true;
    on.svc.store().set(usb::kDebugKey, "1");
    on.startAdopting("", "configured", "USB=1\nSDP=1\n");
    EXPECT_FALSE(on.io->count("debuglink up"));
    EXPECT_FALSE(on.io->count("debuglink down"));
    EXPECT_EQ(on.key(usb::kDebugStateKey), "up");

    AdoptRig off;
    off.debugLinkLeft = true;
    off.startAdopting("", "configured", "USB=1\nSDP=1\n");
    EXPECT_TRUE(off.io->count("debuglink down"));
    EXPECT_EQ(off.key(usb::kDebugStateKey), "off");

    // None was left (the crash came before it): brought up as for a new connection.
    AdoptRig none;
    none.svc.store().set(usb::kDebugKey, "1");
    none.startAdopting("", "configured", "USB=1\nSDP=1\n");
    EXPECT_TRUE(none.io->count("debuglink up"));
}

// Nano's keys are written when they change, not at each look at the UDC (once a second while a
// connection is up): each write wakes the session itself and every program that watches the folder.
TEST(UsbModule, AConnectionThatStaysAsItIsWritesNoKey) {
    UsbRig r;
    r.startModule();
    r.connect();
    for (const char* k : {usb::kStateKey, usb::kResponderKey, usb::kDebugStateKey}) {
        const std::string file = r.svc.root() + "/run/thimsy/props/" + k;
        struct stat before, after;
        ASSERT_EQ(stat(file.c_str(), &before), 0);
        r.advance(usb::kPollMs);
        ASSERT_EQ(stat(file.c_str(), &after), 0);
        EXPECT_EQ(before.st_ino, after.st_ino);   // a write is a new file renamed over the old one
    }
}

// umtprd cannot be started (no memory for a child, /run full): nothing runs, so the drives are let go
// and an eject meets no bind, and it is tried again after the back-off.
TEST(UsbModule, AResponderThatCannotStartLetsTheDrivesGoAndIsTriedAgain) {
    UsbRig r;
    r.startModule();
    r.volumes(vol("AAAA-0001", "usb", false));
    r.setKey(usb::kFirstFrameKey, "1");
    r.svc.failSpawn = true;
    r.cable("SDP=1\n");
    EXPECT_EQ(r.key(usb::kStateKey), "failed:start");
    EXPECT_EQ(r.key(usb::kResponderKey), "");
    ASSERT_FALSE(r.io->calls.empty());
    EXPECT_EQ(r.io->calls.back(), "unbindslot 5");
    r.svc.failSpawn = false;
    r.advance(usb::retryDelay(1));
    EXPECT_EQ(r.svc.spawned.size(), 1u);
    EXPECT_EQ(r.key(usb::kStateKey), "connecting");
}

// ---- Writing out what a computer copied ----------------------------------------------------------

// The computer says a copy is done while its last files are still in memory: a card pulled soon after the
// cable came out lost them.
TEST(UsbModule, UnplugWritesOutTheDrivesTheComputerCouldWriteTo) {
    UsbRig r;
    r.startModule();
    r.volumes(gamesVol() + "," + stickVol() + "," + volOn("/dev/sdb1", "BBBB-0002", "usb", false, true));
    r.connect();
    r.advance(5 * usb::kPollMs);
    EXPECT_TRUE(r.io->writeOuts.empty());   // the copy goes on: nothing forced
    r.cable("USB=0\n");
    EXPECT_EQ(r.io->writeOuts, (Devices{kGames, kStick}));   // not the read-only one
    EXPECT_EQ(r.key(usb::kStateKey), "unplugged");           // published without waiting for them
    EXPECT_EQ(r.io->paused, 0);
    r.io->endWriteOut(0);
    r.io->endWriteOut(1);
    EXPECT_EQ(r.io->writeOuts.size(), 2u);
    r.cable("USB=0\nDCP=1\n");   // a charger after it: no computer has gone
    EXPECT_EQ(r.io->writeOuts.size(), 2u);
}

// Twelve USB drives: the last found no slot, so no computer saw it.
TEST(UsbModule, ADriveWithNoSlotIsNotWrittenOut) {
    UsbRig r;
    r.startModule();
    std::string list;
    for (char c = 'a'; c < 'm'; ++c)
        list += (list.empty() ? "" : ",") + volOn(std::string("/dev/sd") + c + "1", std::string("D-") + c, "usb", false);
    r.volumes(list);
    r.connect();
    r.cable("USB=0\n");
    EXPECT_EQ(r.io->writeOuts.size(), 11u);
    EXPECT_EQ(r.io->writeOuts.back(), "/dev/sdk1");
}

TEST(UsbModule, ACableNoComputerAnsweredOnWritesNothingOut) {
    UsbRig r;
    r.startModule();
    r.volumes(gamesVol());
    r.setKey(usb::kFirstFrameKey, "1");
    r.cable("SDP=1\n");
    r.advance(usb::kBindFirstMs);   // bound, never configured
    r.cable("USB=0\n");
    EXPECT_TRUE(r.io->count("unbind"));
    EXPECT_TRUE(r.io->writeOuts.empty());
}

// The computer was turned off or put to sleep with the cable left in: the copy is over all the same.
TEST(UsbModule, AComputerThatStopsWithTheCableInIsWrittenOutOnce) {
    UsbRig r;
    r.startModule();
    r.volumes(gamesVol());
    r.connect();
    r.io->udc = "suspended";
    r.advance(usb::kPollMs);
    EXPECT_EQ(r.io->writeOuts, (Devices{kGames}));
    r.io->endWriteOut(0);
    r.advance(usb::kPollMs);
    r.cable("USB=0\n");   // nothing copied since
    EXPECT_EQ(r.io->writeOuts.size(), 1u);
}

TEST(UsbModule, AResponderThatEndsHasTheDrivesWrittenOut) {
    UsbRig r;
    r.startModule();
    r.volumes(gamesVol());
    r.connect();
    r.svc.finish(0, 1);
    EXPECT_EQ(r.key(usb::kStateKey), "failed:responder");
    EXPECT_EQ(r.io->writeOuts, (Devices{kGames}));
}

TEST(UsbModule, TogglingUsbDebuggingWritesOutWhatWasCopied) {
    UsbRig r;
    r.startModule();
    r.volumes(gamesVol());
    r.connect();
    r.setKey(usb::kDebugKey, "1");
    EXPECT_EQ(r.io->writeOuts, (Devices{kGames}));
    EXPECT_EQ(r.svc.spawned.size(), 2u);   // the fresh connection did not wait for it
}

TEST(UsbModule, ADeviceThatReadsItsUdcWritesOutWhenTheComputerGoes) {
    UsbRig r;
    r.startModule(
        R"({"model":"Some Unit","usb":{"gadget":{"udc":"fcc00000.usb","role":"peripheral","cable":"udc","max_speed":"high-speed"}}})");
    r.volumes(gamesVol());
    r.setKey(usb::kFirstFrameKey, "1");
    r.advance(usb::kBindFirstMs);
    r.advance(usb::kPollMs);
    EXPECT_TRUE(r.io->writeOuts.empty());
    r.io->udc = "configured";
    r.advance(usb::kPollMs);
    r.io->udc = "not attached";
    r.advance(usb::kPollMs);
    EXPECT_EQ(r.io->writeOuts, (Devices{kGames}));
}

// Plugged in again, more copied, and out again while the slow card still takes the first files: one child
// at a time, and once more after it, as the first may have passed the new files.
TEST(UsbModule, ASecondUnplugDuringAWriteOutWritesOnceMoreAfterIt) {
    UsbRig r;
    r.startModule();
    r.volumes(gamesVol() + "," + stickVol());
    r.connect();
    r.cable("USB=0\n");
    ASSERT_EQ(r.io->writeOuts, (Devices{kGames, kStick}));
    r.io->endWriteOut(1);   // the stick is done, the card is not
    for (int i = 0; i < 2; ++i) {
        r.io->udc = "not attached";
        r.connect();
        r.cable("USB=0\n");
    }
    // The stick does not wait for the card.
    EXPECT_EQ(r.io->writeOuts, (Devices{kGames, kStick, kStick}));
    r.io->endWriteOut(0);
    EXPECT_EQ(r.io->writeOuts, (Devices{kGames, kStick, kStick, kGames}));
    r.io->endWriteOut(3);
    EXPECT_EQ(r.io->writeOuts.size(), 4u);
}

TEST(UsbModule, ADrivePulledDuringItsWriteOutIsLeftAlone) {
    UsbRig r;
    r.startModule();
    r.volumes(stickVol());
    r.connect();
    r.cable("USB=0\n");
    r.connect();
    r.cable("USB=0\n");   // once more is due
    r.volumes("");        // pulled
    r.io->endWriteOut(0, 1);
    EXPECT_EQ(r.io->writeOuts.size(), 1u);
    EXPECT_TRUE(r.svc.logged("/dev/sda1 was not written out"));
}

TEST(UsbModule, AnEjectDuringAWriteOutIsNotHeldUp) {
    UsbRig r;
    r.startModule();
    r.volumes(stickVol());
    r.connect();
    r.cable("USB=0\n");
    ASSERT_EQ(r.io->writeOuts.size(), 1u);
    r.io->calls.clear();
    EXPECT_EQ(r.host->releaseDrive("AAAA-0001"), "");
    EXPECT_TRUE(r.io->calls.empty());
    EXPECT_EQ(r.io->paused, 0);
}

// The drive's own umount has written it.
TEST(UsbModule, AnEjectedDriveIsNotWrittenOutAtTheUnplug) {
    UsbRig r;
    r.startModule();
    r.volumes(gamesVol() + "," + stickVol());
    r.connect();
    EXPECT_EQ(r.host->releaseDrive("AAAA-0001"), "");
    r.volumes(gamesVol());
    r.cable("USB=0\n");
    EXPECT_EQ(r.io->writeOuts, (Devices{kGames}));
}

// The sleep's sync comes right after the step, and rcK writes everything at a power-off.
TEST(UsbModule, ASleepAndTheSessionsStopStartNoWriteOut) {
    UsbRig r;
    r.startModule();
    r.volumes(gamesVol());
    r.connect();
    r.sleepSteps(SleepPhase::PreSuspend);
    EXPECT_TRUE(r.io->count("unbind"));
    EXPECT_TRUE(r.io->writeOuts.empty());
    r.sleepSteps(SleepPhase::PostWake);
    r.advance(usb::kBindFirstMs);
    r.advance(usb::kPollMs);
    ASSERT_EQ(r.key(usb::kStateKey), "connected");
    r.host->stop();
    EXPECT_TRUE(r.io->writeOuts.empty());
    r.host.reset();
}

TEST(UsbModule, AWriteOutThatCannotStartIsTriedAtTheNextUnplug) {
    UsbRig r;
    r.startModule();
    r.volumes(gamesVol());
    r.connect();
    r.io->failWriteOut = true;
    r.cable("USB=0\n");
    EXPECT_TRUE(r.io->writeOuts.empty());
    r.io->failWriteOut = false;
    r.connect();
    r.cable("USB=0\n");
    EXPECT_EQ(r.io->writeOuts, (Devices{kGames}));
}

// The session was started again during a copy, and the cable came out before it looked.
TEST(UsbModule, AnAdoptedConnectionThatIsOverIsWrittenOut) {
    AdoptRig r;
    r.svc.write(usb::kVolumesJson, "{\"version\":1,\"volumes\":[" + gamesVol() + "]}");
    r.startAdopting("0\t1\tsame\t0\t9602-C755\t/storage/9602-C755\n", "not attached", "USB=0\n");
    EXPECT_TRUE(r.io->count("stop 4242"));
    EXPECT_EQ(r.io->writeOuts, (Devices{kGames}));
}

// Only a block device is written out: anything else at the name is refused, not waited on.
TEST(UsbWriteOut, RefusesWhatIsNoDrive) {
    std::string err;
    EXPECT_FALSE(usb::writeOutDrive("/dev/no-such-drive", &err));
    EXPECT_NE(err.find("/dev/no-such-drive: "), std::string::npos);
    EXPECT_FALSE(usb::writeOutDrive("/dev/null", &err));
    EXPECT_EQ(err, "/dev/null is not a block device");
}

TEST(UsbSlotMount, AnotherFilesystemIsToldByItsDevice) {
    EXPECT_TRUE(usb::bindIsOf("/proc", "/proc"));
    EXPECT_FALSE(usb::bindIsOf("/proc", "/"));
    EXPECT_FALSE(usb::bindIsOf("/no-such-folder", "/"));   // a slot that cannot be read is bound again
    EXPECT_TRUE(usb::bindIsOf("/proc", "/no-such-folder"));   // nothing to bind it from
}

// The slot's bind is as strict as the drive's own mount: its remount drops what it does not name, and a
// link on an ext4 card was followed off the card through File Transfer.
TEST(UsbSlotMount, IsAsStrictAsTheDrivesOwnMount) {
    const unsigned long strict = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC | kNoSymFollow;
    for (const char* fs : {"vfat", "exfat", "ext4"}) {
        for (const bool readOnly : {false, true}) {
            unsigned long flags = 0;
            std::string data;
            splitMountOptions(mountOptions(fs, readOnly), &flags, &data);
            EXPECT_EQ(flags & strict & ~usb::slotMountFlags(readOnly), 0ul) << fs;
        }
    }
    EXPECT_EQ(usb::slotMountFlags(false) & MS_RDONLY, 0ul);
}

// A game is running: Nano has exited and says nothing more. A cable pulled and put back connects
// from the extcon uevent alone.
TEST(UsbModule, AReplugNeedsNothingFromNano) {
    UsbRig r;
    r.startModule();
    r.connect();
    r.cable("USB=0\nSDP=0\n");
    r.io->udc = "not attached";
    r.advance(5 * 60 * 1000);
    r.io->calls.clear();
    r.cable("USB=1\nSDP=1\n");
    EXPECT_TRUE(r.io->count("start"));
    r.advance(usb::kBindFirstMs);
    EXPECT_TRUE(r.io->count("bind fcc00000.usb"));
}

TEST(UsbModule, AChargersNewsWithNoCableIsLoggedOnceAndChangesNothing) {
    UsbRig r;
    r.startModule();
    r.setKey(usb::kFirstFrameKey, "1");
    Uevent ev;
    ev.action = "change";
    ev.subsystem = "power_supply";
    ev.env["POWER_SUPPLY_NAME"] = "usb";
    ev.env["POWER_SUPPLY_ONLINE"] = "1";
    r.io->extcon = "USB=1\nSDP=1\n";   // changed with no extcon uevent: only noted
    r.io->calls.clear();
    r.host->uevent(ev);
    r.host->uevent(ev);
    EXPECT_TRUE(r.io->calls.empty());
    EXPECT_EQ(r.key(usb::kStateKey), "unplugged");
    size_t lines = 0;
    for (const std::string& l : r.svc.logs) {
        if (l.find("uevent power_supply usb: online=1, extcon USB=1 SDP=1") != std::string::npos) ++lines;
    }
    EXPECT_EQ(lines, 1u);
}

TEST(UsbModule, TheUdcsStatesAreLogged) {
    UsbRig r;
    r.startModule();
    r.connect();
    EXPECT_TRUE(r.svc.logged("udc configured"));
    r.io->udc = "suspended";
    r.advance(usb::kPollMs);
    EXPECT_TRUE(r.svc.logged("udc suspended"));
}
