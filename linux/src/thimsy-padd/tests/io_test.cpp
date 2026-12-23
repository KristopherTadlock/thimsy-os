// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The I/O layer as far as it runs without a device: sysfs listing, event reading from a socket,
// the uinput setup sequence and force-feedback handshake through a recording ioctl, the control
// key through a real config store, and the tap socket. Grabbing, hiding and real uinput need root
// on a device (Phase 0 (c)).
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoPadActions.h"
#include "core/BrowserMode.h"
#include "gtest/gtest.h"
#include "io/Control.h"
#include "io/EvdevSource.h"
#include "io/UinputSink.h"
#include "padd_test_util.h"
#include "thimsy/atomic_file.h"
#include "thimsy/config.h"
#include "thimsy/watch.h"

using namespace padd;

namespace {

std::string scratch() {
    std::string tmpl = ::testing::TempDir() + "padd-io-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

void writeFile(const std::string& path, const std::string& text) {
    std::string dir = path.substr(0, path.rfind('/'));
    thimsy::makeDirs(dir);
    ASSERT_TRUE(thimsy::writeFileAtomic(path, text)) << path;
}

void removeTree(const std::string& p) {
    std::string cmd = "rm -rf '" + p + "'";
    int rc = system(cmd.c_str());
    (void)rc;
}

input_event ev(uint16_t type, uint16_t code, int32_t value) {
    input_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.code = code;
    e.value = value;
    return e;
}

}  // namespace

TEST(Io, ListNodesReadsSysfs) {
    std::string d = scratch();
    ASSERT_FALSE(d.empty());
    writeFile(d + "/class/input/event10/dev", "13:74\n");
    writeFile(d + "/class/input/event10/device/name", "adc-keys-home\n");
    writeFile(d + "/class/input/event2/dev", "13:66\n");
    writeFile(d + "/class/input/event2/device/name", "gpio-keys-control\n");
    writeFile(d + "/class/input/input2/name", "not an event node\n");
    writeFile(d + "/class/input/mouse0/dev", "13:32\n");
    // What core/PadClass.h decides on: bus, capabilities, properties.
    writeFile(d + "/class/input/event10/device/id/bustype", "0003\n");
    writeFile(d + "/class/input/event10/device/capabilities/ev", "20000b\n");
    writeFile(d + "/class/input/event10/device/capabilities/key", "7fdb000000000000 0 0 0 0\n");
    writeFile(d + "/class/input/event10/device/capabilities/abs", "3003f\n");
    writeFile(d + "/class/input/event10/device/properties", "0\n");
    std::vector<NodeEntry> n = listNodes(d);
    ASSERT_EQ(n.size(), 2u);
    EXPECT_EQ(n[0].event, "event2");
    EXPECT_EQ(n[0].name, "gpio-keys-control");
    EXPECT_EQ(n[0].major, 13u);
    EXPECT_EQ(n[0].minor, 66u);
    EXPECT_EQ(n[0].cls.bus, 0);
    EXPECT_TRUE(n[0].cls.keys.empty());
    EXPECT_EQ(n[1].event, "event10");  // numeric order, not text order
    EXPECT_EQ(n[1].name, "adc-keys-home");
    EXPECT_EQ(n[1].cls.name, "adc-keys-home");
    EXPECT_EQ(n[1].cls.bus, BUS_USB);
    EXPECT_FALSE(n[1].cls.isVirtual);
    EXPECT_EQ(n[1].cls.ev, (std::set<uint16_t>{EV_SYN, EV_KEY, EV_ABS, EV_FF}));
    EXPECT_TRUE(n[1].cls.keys.count(BTN_SOUTH));
    EXPECT_TRUE(n[1].cls.keys.count(BTN_THUMBR));
    EXPECT_FALSE(n[1].cls.keys.count(BTN_C));
    EXPECT_EQ(n[1].cls.abs, (std::set<uint16_t>{ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ, ABS_HAT0X, ABS_HAT0Y}));
    EXPECT_TRUE(n[1].cls.props.empty());
    EXPECT_EQ(classifyNode(n[1].cls, {}).cls, NodeClass::External);
    EXPECT_TRUE(listNodes(d + "/nothing").empty());
    removeTree(d);
}

TEST(Io, ListNodesTellsUinputFromUhid) {
    // /sys/class/input/eventN is a link into /sys/devices: a Bluetooth LE pad's runs through uhid
    // and is taken; a uinput device's is not; a mirror whose path says nothing is known by its phys.
    std::string d = scratch();
    ASSERT_FALSE(d.empty());
    const std::string uhid = d + "/devices/virtual/misc/uhid/0005:045E:0B13.0001/input/input20/event11";
    const std::string uinput = d + "/devices/virtual/input/input31/event13";
    const std::string plain = d + "/devices/platform/usb1/1-1/input/input32/event14";
    for (const std::string& node : {uhid, uinput, plain}) {
        std::string dev = node.substr(0, node.rfind('/')) + "/";
        writeFile(node + "/dev", "13:75\n");
        writeFile(dev + "name", "Xbox Wireless Controller\n");
        writeFile(dev + "capabilities/ev", "20000b\n");
        writeFile(dev + "capabilities/key", "7fdb000000000000 0 0 0 0\n");
        writeFile(dev + "capabilities/abs", "3003f\n");
        // The node's device link, as the kernel makes it.
        ASSERT_EQ(symlink(dev.c_str(), (node + "/device").c_str()), 0) << strerror(errno);
    }
    writeFile(uhid.substr(0, uhid.rfind('/')) + "/id/bustype", "0005\n");
    writeFile(uhid.substr(0, uhid.rfind('/')) + "/phys", "a0:b1:c2:d3:e4:f5\n");
    writeFile(uinput.substr(0, uinput.rfind('/')) + "/id/bustype", "0003\n");
    writeFile(plain.substr(0, plain.rfind('/')) + "/id/bustype", "0003\n");
    writeFile(plain.substr(0, plain.rfind('/')) + "/phys", "thimsy-padd/p2/usb-xhci-hcd.0.auto-1/input0\n");
    thimsy::makeDirs(d + "/class/input");
    ASSERT_EQ(symlink(uhid.c_str(), (d + "/class/input/event11").c_str()), 0);
    ASSERT_EQ(symlink(uinput.c_str(), (d + "/class/input/event13").c_str()), 0);
    ASSERT_EQ(symlink(plain.c_str(), (d + "/class/input/event14").c_str()), 0);
    std::vector<NodeEntry> n = listNodes(d);
    ASSERT_EQ(n.size(), 3u);
    EXPECT_EQ(n[0].event, "event11");
    EXPECT_FALSE(n[0].cls.isVirtual);
    EXPECT_EQ(n[0].cls.bus, BUS_BLUETOOTH);
    EXPECT_EQ(n[0].cls.phys, "a0:b1:c2:d3:e4:f5");
    EXPECT_EQ(classifyNode(n[0].cls, {}).cls, NodeClass::External);
    EXPECT_EQ(n[1].event, "event13");
    EXPECT_TRUE(n[1].cls.isVirtual);
    EXPECT_EQ(classifyNode(n[1].cls, {}).cls, NodeClass::Ignore);
    EXPECT_EQ(n[2].event, "event14");
    EXPECT_FALSE(n[2].cls.isVirtual);
    EXPECT_EQ(n[2].cls.phys, "thimsy-padd/p2/usb-xhci-hcd.0.auto-1/input0");
    EXPECT_EQ(classifyNode(n[2].cls, {}).cls, NodeClass::Ignore);
    removeTree(d);
}

TEST(Io, OpenRefusesWhatIsNotEvdev) {
    std::string d = scratch();
    writeFile(d + "/input/event3", "plain file");
    NodeEntry e;
    e.event = "event3";
    EvdevSource::Paths p;
    p.devInputDir = d + "/input";
    p.privateDir = d + "/private";
    std::string err;
    EXPECT_EQ(EvdevSource::open(e, p, &err), nullptr);
    EXPECT_NE(err.find("not an evdev node"), std::string::npos) << err;
    e.event = "event4";  // missing, and no device number to recreate it with
    EXPECT_EQ(EvdevSource::open(e, p, &err), nullptr);
    EXPECT_NE(err.find("No such file"), std::string::npos) << err;
    removeTree(d);
}

TEST(Io, ReadEventsFromAStream) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv), 0);
    std::unique_ptr<EvdevSource> s = EvdevSource::adopt(sv[0], "test", NodeInfo{}, SourceCaps{});
    std::vector<input_event> in = {ev(EV_KEY, BTN_SOUTH, 1), ev(EV_SYN, SYN_REPORT, 0)};
    in[0].input_event_sec = 3;
    in[0].input_event_usec = 250;
    ASSERT_EQ(write(sv[1], in.data(), in.size() * sizeof in[0]), static_cast<ssize_t>(in.size() * sizeof in[0]));
    std::vector<SourceEvent> out;
    EXPECT_EQ(s->readEvents(2, &out), EvdevSource::Read::Ok);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].source, 2);
    EXPECT_EQ(out[0].type, EV_KEY);
    EXPECT_EQ(out[0].code, BTN_SOUTH);
    EXPECT_EQ(out[0].value, 1);
    EXPECT_EQ(out[0].timeNs, 3000250000LL);
    out.clear();
    EXPECT_EQ(s->readEvents(2, &out), EvdevSource::Read::Ok);  // nothing queued
    EXPECT_TRUE(out.empty());
    close(sv[1]);
    EXPECT_EQ(s->readEvents(2, &out), EvdevSource::Read::Gone);
    EXPECT_TRUE(s->hide());  // adopted: nothing to unlink
}

namespace {

struct Recorder {
    std::vector<std::string> calls;
    std::map<int, int> absValue;  // UI_ABS_SETUP's value per axis
    uinput_ff_upload upload;
    uinput_ff_erase erase;
    int fail = 0;  // the request that fails, if any
    UinputSink::IoctlFn fn() {
        return [this](int, unsigned long req, void* arg) -> int {
            if (fail != 0 && req == static_cast<unsigned long>(fail)) {
                errno = EINVAL;
                return -1;
            }
            uintptr_t v = reinterpret_cast<uintptr_t>(arg);
            if (req == UI_GET_VERSION) {
                *static_cast<unsigned*>(arg) = 5;
                calls.push_back("version");
            } else if (req == UI_SET_EVBIT) {
                calls.push_back("evbit " + eventTypeName(static_cast<int>(v)));
            } else if (req == UI_SET_KEYBIT) {
                calls.push_back("keybit " + eventCodeName(EV_KEY, static_cast<int>(v)));
            } else if (req == UI_SET_ABSBIT) {
                calls.push_back("absbit " + eventCodeName(EV_ABS, static_cast<int>(v)));
            } else if (req == UI_SET_FFBIT) {
                calls.push_back("ffbit " + std::to_string(v));
            } else if (req == UI_SET_MSCBIT) {
                calls.push_back("mscbit " + eventCodeName(EV_MSC, static_cast<int>(v)));
            } else if (req == UI_SET_PROPBIT) {
                calls.push_back("propbit " + std::to_string(v));
            } else if (req == UI_SET_PHYS) {
                calls.push_back(std::string("phys ") + static_cast<const char*>(arg));
            } else if (req == UI_ABS_SETUP) {
                auto* a = static_cast<uinput_abs_setup*>(arg);
                absValue[a->code] = a->absinfo.value;
                calls.push_back("abs " + eventCodeName(EV_ABS, a->code) + " " + std::to_string(a->absinfo.minimum) +
                                " " + std::to_string(a->absinfo.maximum));
            } else if (req == UI_DEV_SETUP) {
                auto* u = static_cast<uinput_setup*>(arg);
                char buf[160];
                snprintf(buf, sizeof buf, "setup %s %04x:%04x:%04x v%u ff%u", u->name, u->id.bustype, u->id.vendor,
                         u->id.product, u->id.version, u->ff_effects_max);
                calls.push_back(buf);
            } else if (req == UI_DEV_CREATE) {
                calls.push_back("create");
            } else if (req == UI_DEV_DESTROY) {
                calls.push_back("destroy");
            } else if (req == UI_BEGIN_FF_UPLOAD) {
                auto* u = static_cast<uinput_ff_upload*>(arg);
                uint32_t id = u->request_id;
                *u = upload;
                u->request_id = id;
                calls.push_back("begin-upload " + std::to_string(id));
            } else if (req == UI_END_FF_UPLOAD) {
                auto* u = static_cast<uinput_ff_upload*>(arg);
                calls.push_back("end-upload " + std::to_string(u->request_id) + " " + std::to_string(u->retval));
            } else if (req == UI_BEGIN_FF_ERASE) {
                auto* u = static_cast<uinput_ff_erase*>(arg);
                uint32_t id = u->request_id;
                *u = erase;
                u->request_id = id;
                calls.push_back("begin-erase " + std::to_string(id));
            } else if (req == UI_END_FF_ERASE) {
                auto* u = static_cast<uinput_ff_erase*>(arg);
                calls.push_back("end-erase " + std::to_string(u->request_id) + " " + std::to_string(u->retval));
            } else {
                calls.push_back("other");
            }
            return 0;
        };
    }
};

struct Handler : UinputSink::FfHandler {
    std::vector<std::string> log;
    int upload(const RumbleEffect& e) override {
        log.push_back("upload " + std::to_string(e.id) + " " + std::to_string(e.strong) + " " +
                      std::to_string(e.weak) + " " + std::to_string(e.lengthMs));
        return 0;
    }
    int erase(int id) override {
        log.push_back("erase " + std::to_string(id));
        return -EINVAL;
    }
    void play(int id, int count) override { log.push_back("play " + std::to_string(id) + " " + std::to_string(count)); }
    void gain(uint16_t g) override { log.push_back("gain " + std::to_string(g)); }
};

Layout arcLikeLayout() {
    Layout l;
    l.padKeys = {BTN_SOUTH, BTN_MODE};
    l.padAbs[ABS_X] = AbsInfo{0, kStickMin, kStickMax, 0, 0, 0};
    l.padAbs[ABS_HAT0X] = AbsInfo{0, -1, 1, 0, 0, 0};
    l.ff = true;
    return l;
}

}  // namespace

TEST(Io, UinputSetupSequence) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv), 0);
    Recorder rec;
    std::string err;
    {
        std::unique_ptr<UinputSink> s = UinputSink::createOnFd(sv[0], padSetup(arcLikeLayout(), 16), rec.fn(), &err);
        ASSERT_NE(s, nullptr) << err;
    }
    EXPECT_EQ(rec.calls, (std::vector<std::string>{
                             "version", "evbit EV_KEY", "keybit BTN_SOUTH", "keybit BTN_MODE", "evbit EV_ABS",
                             "absbit ABS_X", "abs ABS_X -32768 32767", "absbit ABS_HAT0X", "abs ABS_HAT0X -1 1",
                             "evbit EV_FF", "ffbit 80", "ffbit 96", "phys thimsy-padd/p1",
                             "setup Thimsy Gamepad 0006:5448:0001 v1 ff16", "create", "destroy"}));
    close(sv[1]);
}

TEST(Io, UinputKeyboardHasNoAxesOrFf) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv), 0);
    Layout l;
    l.keysKeys = {KEY_VOLUMEUP};
    Recorder rec;
    std::string err;
    std::unique_ptr<UinputSink> s = UinputSink::createOnFd(sv[0], keysSetup(l), rec.fn(), &err);
    ASSERT_NE(s, nullptr) << err;
    EXPECT_EQ(rec.calls, (std::vector<std::string>{"version", "evbit EV_KEY", "keybit KEY_VOLUMEUP",
                                                   "phys thimsy-padd/keys", "setup Thimsy Keys 0006:5448:0002 v1 ff0",
                                                   "create"}));
    close(sv[1]);
}

TEST(Io, UinputSetupFailureIsReported) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv), 0);
    Recorder rec;
    rec.fail = static_cast<int>(UI_DEV_CREATE);
    std::string err;
    EXPECT_EQ(UinputSink::createOnFd(sv[0], padSetup(arcLikeLayout(), 16), rec.fn(), &err), nullptr);
    EXPECT_NE(err.find("UI_DEV_CREATE"), std::string::npos) << err;
    close(sv[1]);
}

TEST(Io, UinputWritesOnlyItsDevice) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv), 0);
    Recorder rec;
    std::string err;
    std::unique_ptr<UinputSink> s = UinputSink::createOnFd(sv[0], padSetup(arcLikeLayout(), 16), rec.fn(), &err);
    ASSERT_NE(s, nullptr);
    std::vector<OutEvent> evs = {{Dev::Pad, EV_KEY, BTN_SOUTH, 1}, {Dev::Keys, EV_KEY, KEY_VOLUMEUP, 1},
                                 {Dev::Tap, EV_KEY, BTN_MODE, 1}, {Dev::Pad, EV_SYN, SYN_REPORT, 0}};
    ASSERT_TRUE(s->write(evs, Dev::Pad));
    input_event got[4];
    ssize_t n = read(sv[1], got, sizeof got);
    ASSERT_EQ(n, static_cast<ssize_t>(2 * sizeof(input_event)));
    EXPECT_EQ(got[0].code, BTN_SOUTH);
    EXPECT_EQ(got[0].value, 1);
    EXPECT_EQ(got[1].type, EV_SYN);
    close(sv[1]);
}

TEST(Io, UinputForceFeedbackHandshake) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv), 0);
    Recorder rec;
    std::string err;
    std::unique_ptr<UinputSink> s = UinputSink::createOnFd(sv[0], padSetup(arcLikeLayout(), 16), rec.fn(), &err);
    ASSERT_NE(s, nullptr);
    rec.calls.clear();
    memset(&rec.upload, 0, sizeof rec.upload);
    rec.upload.effect.type = FF_RUMBLE;
    rec.upload.effect.id = 3;
    rec.upload.effect.u.rumble.strong_magnitude = 0x8000;
    rec.upload.effect.u.rumble.weak_magnitude = 0x100;
    rec.upload.effect.replay.length = 250;
    memset(&rec.erase, 0, sizeof rec.erase);
    rec.erase.effect_id = 3;
    std::vector<input_event> in = {ev(EV_UINPUT, UI_FF_UPLOAD, 7), ev(EV_FF, 3, 1), ev(EV_FF, FF_GAIN, 0x4000),
                                   ev(EV_FF, FF_AUTOCENTER, 1), ev(EV_UINPUT, UI_FF_ERASE, 8)};
    ASSERT_EQ(write(sv[1], in.data(), in.size() * sizeof in[0]), static_cast<ssize_t>(in.size() * sizeof in[0]));
    Handler h;
    EXPECT_TRUE(s->handleRequests(&h));
    EXPECT_EQ(h.log, (std::vector<std::string>{"upload 3 32768 256 250", "play 3 1", "gain 16384", "erase 3"}));
    EXPECT_EQ(rec.calls, (std::vector<std::string>{"begin-upload 7", "end-upload 7 0", "begin-erase 8",
                                                   "end-erase 8 -22"}));
    // A periodic effect is refused: the pad only advertises FF_RUMBLE.
    rec.calls.clear();
    rec.upload.effect.type = FF_PERIODIC;
    in = {ev(EV_UINPUT, UI_FF_UPLOAD, 9)};
    ASSERT_EQ(write(sv[1], in.data(), sizeof in[0]), static_cast<ssize_t>(sizeof in[0]));
    EXPECT_TRUE(s->handleRequests(&h));
    EXPECT_EQ(rec.calls, (std::vector<std::string>{"begin-upload 9", "end-upload 9 -22"}));
    close(sv[1]);
}

TEST(Io, MirrorSetupKeepsThePadsIdentity) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv), 0);
    NodeInfo info;
    info.name = "Sony Interactive Entertainment Wireless Controller";
    info.phys = "usb-xhci-hcd.0.auto-1/input3";
    info.bus = BUS_USB;
    info.vendor = 0x054c;
    info.product = 0x09cc;
    info.version = 0x8111;
    SourceCaps caps;
    caps.keys = {BTN_SOUTH, BTN_MODE};
    caps.abs[ABS_X] = AbsInfo{0, 0, 255, 0, 15, 0};
    caps.abs[ABS_HAT0X] = AbsInfo{0, -1, 1, 0, 0, 0};
    caps.ff = {FF_RUMBLE, FF_PERIODIC, FF_GAIN};
    caps.props = {INPUT_PROP_DIRECT};
    Recorder rec;
    std::string err;
    std::unique_ptr<UinputSink> s =
        UinputSink::createOnFd(sv[0], mirrorSetup(info, caps, 2, kTagXbox, 10), rec.fn(), &err);
    ASSERT_NE(s, nullptr) << err;
    EXPECT_EQ(rec.calls, (std::vector<std::string>{
                             "version", "evbit EV_KEY", "keybit BTN_SOUTH", "keybit BTN_MODE", "evbit EV_ABS",
                             "absbit ABS_X", "abs ABS_X 0 255", "absbit ABS_HAT0X", "abs ABS_HAT0X -1 1",
                             "evbit EV_MSC", "mscbit MSC_SERIAL", "propbit 1", "evbit EV_FF", "ffbit 80", "ffbit 81",
                             "ffbit 96", "phys thimsy-padd/p2/usb-xhci-hcd.0.auto-1/input3",
                             "setup Sony Interactive Entertainment Wireless Controller 0003:054c:09cc v33041 ff10",
                             "create"}));
    EXPECT_EQ(rec.absValue[ABS_X], 128);  // created at rest (core/Mirror.h restValue)
    EXPECT_EQ(rec.absValue[ABS_HAT0X], 0);
    close(sv[1]);
}

namespace {

struct PassHandler : UinputSink::FfPassHandler {
    std::vector<std::string> log;
    int upload(const struct ff_effect& e) override {
        log.push_back("upload " + std::to_string(e.id) + " type " + std::to_string(e.type));
        return 0;
    }
    int erase(int id) override {
        log.push_back("erase " + std::to_string(id));
        return 0;
    }
    void play(int id, int count) override { log.push_back("play " + std::to_string(id) + " " + std::to_string(count)); }
    void gain(uint16_t g) override { log.push_back("gain " + std::to_string(g)); }
    void autocenter(uint16_t v) override { log.push_back("autocenter " + std::to_string(v)); }
};

}  // namespace

TEST(Io, MirrorForceFeedbackPassesEveryEffectType) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv), 0);
    Recorder rec;
    std::string err;
    SourceCaps caps;
    caps.ff = {FF_RUMBLE, FF_PERIODIC};
    std::unique_ptr<UinputSink> s =
        UinputSink::createOnFd(sv[0], mirrorSetup(NodeInfo{}, caps, 2, 0, 16), rec.fn(), &err);
    ASSERT_NE(s, nullptr) << err;
    rec.calls.clear();
    memset(&rec.upload, 0, sizeof rec.upload);
    rec.upload.effect.type = FF_PERIODIC;
    rec.upload.effect.id = 4;
    memset(&rec.erase, 0, sizeof rec.erase);
    rec.erase.effect_id = 4;
    std::vector<input_event> in = {ev(EV_UINPUT, UI_FF_UPLOAD, 7), ev(EV_FF, 4, 2), ev(EV_FF, FF_GAIN, 0x8000),
                                   ev(EV_FF, FF_AUTOCENTER, 0x1000), ev(EV_UINPUT, UI_FF_ERASE, 8)};
    ASSERT_EQ(write(sv[1], in.data(), in.size() * sizeof in[0]), static_cast<ssize_t>(in.size() * sizeof in[0]));
    PassHandler h;
    EXPECT_TRUE(s->handleRequests(&h));
    EXPECT_EQ(h.log, (std::vector<std::string>{"upload 4 type " + std::to_string(FF_PERIODIC), "play 4 2",
                                               "gain 32768", "autocenter 4096", "erase 4"}));
    EXPECT_EQ(rec.calls, (std::vector<std::string>{"begin-upload 7", "end-upload 7 0", "begin-erase 8",
                                                   "end-erase 8 0"}));
    close(sv[1]);
}

TEST(Io, ForceFeedbackPassThroughNeedsAMappedId) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv), 0);
    std::unique_ptr<EvdevSource> s = EvdevSource::adopt(sv[0], "test", NodeInfo{}, SourceCaps{});
    EXPECT_EQ(s->ffErase(3), -EINVAL);  // never uploaded
    EXPECT_FALSE(s->ffPlay(3, 1));
    char buf[64];
    EXPECT_LT(read(sv[1], buf, sizeof buf), 0);  // nothing uploaded: nothing written
    EXPECT_TRUE(s->ffWrite(FF_GAIN, 0x4000));
    input_event got;
    ASSERT_EQ(read(sv[1], &got, sizeof got), static_cast<ssize_t>(sizeof got));
    EXPECT_EQ(got.type, EV_FF);
    EXPECT_EQ(got.code, FF_GAIN);
    EXPECT_EQ(got.value, 0x4000);
    close(sv[1]);
}

TEST(Io, ControlFollowsSwapAndTheStage) {
    std::string d = scratch();
    thimsy::ConfigStore::Roots roots;
    roots.persistFile = d + "/persist.props";
    roots.runDir = d + "/run";
    std::string err;
    std::unique_ptr<Control> c = Control::create(roots, nullptr, &err);
    ASSERT_NE(c, nullptr) << err;
    EXPECT_FALSE(c->swap());
    EXPECT_FALSE(c->gameRunning());
    std::unique_ptr<thimsy::ConfigStore> other = thimsy::ConfigStore::open(roots, &err);
    ASSERT_NE(other, nullptr) << err;
    pollfd p = {c->fd(), POLLIN, 0};
    for (const char* key : {kSwapKey, "persist.gammaos.hotkeys.save", "sys.thimsy.stage.pid"}) {
        SCOPED_TRACE(key);
        ASSERT_TRUE(other->set(key, std::string(key) == kSwapKey ? "1" : "1234"));
        ASSERT_EQ(poll(&p, 1, 5000), 1);  // each wakes the loop
        c->drain();
    }
    EXPECT_TRUE(c->swap());
    EXPECT_TRUE(c->gameRunning());
    EXPECT_EQ(c->get("persist.gammaos.hotkeys.save"), "1234");
    EXPECT_TRUE(c->set("sys.thimsy.padd.player.2", "event9 045e:028e pad"));
    EXPECT_EQ(other->get("sys.thimsy.padd.player.2"), "event9 045e:028e pad");
    c->drain();
    ASSERT_TRUE(other->set("persist.example.other", "x"));  // not watched
    EXPECT_EQ(poll(&p, 1, 300), 0);
    c.reset();
    other.reset();
    removeTree(d);
}

TEST(Io, ControlSeesAnotherWritersIntercept) {
    std::string d = scratch();
    thimsy::ConfigStore::Roots roots;
    roots.persistFile = d + "/persist.props";
    roots.runDir = d + "/run";
    std::string err;
    std::unique_ptr<Control> c = Control::create(roots, nullptr, &err);
    ASSERT_NE(c, nullptr) << err;
    EXPECT_FALSE(c->intercept());
    c->setReady(true);
    std::unique_ptr<thimsy::ConfigStore> other = thimsy::ConfigStore::open(roots, &err);
    ASSERT_NE(other, nullptr) << err;
    EXPECT_EQ(other->get(kReadyKey), "1");
    ASSERT_TRUE(other->set(kInterceptKey, "1"));
    pollfd p = {c->fd(), POLLIN, 0};
    ASSERT_EQ(poll(&p, 1, 5000), 1);  // the watcher thread woke the loop
    c->drain();
    EXPECT_TRUE(c->intercept());
    EXPECT_EQ(poll(&p, 1, 0), 0);  // drained
    ASSERT_TRUE(other->set(kInterceptKey, "0"));
    ASSERT_EQ(poll(&p, 1, 5000), 1);
    c->drain();
    EXPECT_FALSE(c->intercept());
    c->setReady(false);
    EXPECT_EQ(other->get(kReadyKey), "");
    c.reset();
    other.reset();
    removeTree(d);
}

// OA-27: the tap socket takes the group padd is given (nano on a device), mode 0660.
TEST(Io, TapSocketGroup) {
    std::string d = scratch();
    std::string path = d + "/tap.sock";
    std::string err, warn;
    std::unique_ptr<TapServer> t = TapServer::create(path, &err, getgid(), &warn);
    ASSERT_NE(t, nullptr) << err;
    EXPECT_EQ(warn, "");
    struct stat st;
    ASSERT_EQ(stat(path.c_str(), &st), 0);
    EXPECT_EQ(st.st_gid, getgid());
    EXPECT_EQ(st.st_mode & 0777, 0660u);
    t.reset();
    removeTree(d);
}

TEST(Io, TapSendsOnePacketPerBatch) {
    std::string d = scratch();
    std::string path = d + "/tap.sock";
    std::string err;
    std::unique_ptr<TapServer> t = TapServer::create(path, &err);
    ASSERT_NE(t, nullptr) << err;
    int c = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    strncpy(a.sun_path, path.c_str(), sizeof a.sun_path - 1);
    ASSERT_EQ(connect(c, reinterpret_cast<sockaddr*>(&a), sizeof a), 0);
    t->acceptClients();
    EXPECT_EQ(t->clients(), 1u);
    t->send({{Dev::Pad, EV_KEY, BTN_SOUTH, 1}, {Dev::Tap, EV_KEY, BTN_SOUTH, 1}, {Dev::Tap, EV_SYN, SYN_REPORT, 0},
             {Dev::Tap, EV_ABS, ABS_HAT0Y, -1}, {Dev::Tap, EV_SYN, SYN_REPORT, 0}});
    TapRecord r[8];
    ssize_t n = recv(c, r, sizeof r, 0);
    ASSERT_EQ(n, 24);  // the pad record (player 1, the built-in pad), the event, SYN_REPORT
    EXPECT_EQ(r[0].type, kTapPadRecord);
    EXPECT_EQ(r[0].code, 1);
    EXPECT_EQ(r[1].code, BTN_SOUTH);
    EXPECT_EQ(r[1].value, 1);
    EXPECT_EQ(r[2].code, SYN_REPORT);
    n = recv(c, r, sizeof r, 0);
    ASSERT_EQ(n, 24);
    EXPECT_EQ(r[1].code, ABS_HAT0Y);
    EXPECT_EQ(r[1].value, -1);
    // A mirror's batch names its player and its pad's code family (an xpad pad's: 1, XInput); a
    // summon is a batch of its own.
    t->send({{Dev::Tap, EV_KEY, BTN_EAST, 1}, {Dev::Tap, EV_SYN, SYN_REPORT, 0}}, 3, 1);
    n = recv(c, r, sizeof r, 0);
    ASSERT_EQ(n, 24);
    EXPECT_EQ(r[0].type, kTapPadRecord);
    EXPECT_EQ(r[0].code, 3);
    EXPECT_EQ(r[0].value, 1);
    t->sendSummon(2, 3, 41);
    n = recv(c, r, sizeof r, 0);
    ASSERT_EQ(n, 24);
    EXPECT_EQ(r[0].type, kTapPadRecord);
    EXPECT_EQ(r[0].code, 2);
    EXPECT_EQ(r[1].type, kTapSummonRecord);
    EXPECT_EQ(r[1].code, 3);
    EXPECT_EQ(r[1].value, 41);
    EXPECT_EQ(r[2].type, EV_SYN);
    close(c);
    t->send({{Dev::Tap, EV_KEY, BTN_SOUTH, 0}, {Dev::Tap, EV_SYN, SYN_REPORT, 0}});
    EXPECT_EQ(t->clients(), 0u);  // the closed client is dropped
    t.reset();
    struct stat st;
    EXPECT_NE(stat(path.c_str(), &st), 0);  // the socket file is removed
    removeTree(d);
}

TEST(Io, NodeWatchSeesNewNodes) {
    std::string d = scratch();
    std::unique_ptr<NodeWatch> w = NodeWatch::create(d);
    ASSERT_NE(w, nullptr);
    EXPECT_FALSE(w->drain());
    writeFile(d + "/js0", "x");
    EXPECT_FALSE(w->drain());
    writeFile(d + "/event5", "x");
    EXPECT_TRUE(w->drain());
    w.reset();
    removeTree(d);
}

// ---- PADD-ROUTER: the tap's requests, stage.sock, keyboards, Thimsy Keys ----

namespace {

int connectSeqpacket(const std::string& path) {
    int c = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    strncpy(a.sun_path, path.c_str(), sizeof a.sun_path - 1);
    if (connect(c, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        close(c);
        return -1;
    }
    return c;
}

}  // namespace

TEST(Io, TapReadsAClientsRequestsAndItsClose) {
    std::string d = scratch();
    std::string path = d + "/tap.sock";
    std::string err;
    std::unique_ptr<TapServer> t = TapServer::create(path, &err);
    ASSERT_NE(t, nullptr) << err;
    int c = connectSeqpacket(path);
    ASSERT_GE(c, 0);
    std::vector<int> added = t->acceptClients();
    ASSERT_EQ(added.size(), 1u);
    // One request per packet, as Nano sends them (padd_settings.d/router.inc).
    ASSERT_EQ(send(c, kTapLeaseOn, strlen(kTapLeaseOn), 0), static_cast<ssize_t>(strlen(kTapLeaseOn)));
    const std::string key = std::string(kTapKeyRequest) + "59";
    ASSERT_EQ(send(c, key.data(), key.size(), 0), static_cast<ssize_t>(key.size()));
    std::vector<std::string> got;
    EXPECT_TRUE(t->readRequests(added[0], &got));
    EXPECT_EQ(got, (std::vector<std::string>{"intercept on", "key 59"}));
    got.clear();
    EXPECT_TRUE(t->readRequests(added[0], &got));  // nothing more: still open
    EXPECT_TRUE(got.empty());
    close(c);
    EXPECT_FALSE(t->readRequests(added[0], &got));  // closed: the caller drops it, its lease goes
    t->dropClient(added[0]);
    EXPECT_EQ(t->clients(), 0u);
    t.reset();
    removeTree(d);
}

TEST(Io, TapTellsOfAClientASendFoundGone) {
    std::string d = scratch();
    std::string path = d + "/tap.sock";
    std::string err;
    std::unique_ptr<TapServer> t = TapServer::create(path, &err);
    ASSERT_NE(t, nullptr) << err;
    int c = connectSeqpacket(path);
    ASSERT_GE(c, 0);
    std::vector<int> added = t->acceptClients();
    ASSERT_EQ(added.size(), 1u);
    close(c);
    t->send({{Dev::Tap, EV_KEY, BTN_SOUTH, 1}, {Dev::Tap, EV_SYN, SYN_REPORT, 0}});
    EXPECT_EQ(t->clients(), 0u);
    EXPECT_EQ(t->takeGone(), added);  // once, for its lease
    EXPECT_TRUE(t->takeGone().empty());
    t.reset();
    removeTree(d);
}

TEST(Io, TheTapServesOnlySoManyClients) {
    std::string d = scratch();
    std::string path = d + "/tap.sock";
    std::string err;
    std::unique_ptr<TapServer> t = TapServer::create(path, &err);
    ASSERT_NE(t, nullptr) << err;
    std::vector<int> mine, theirs;
    for (size_t i = 0; i < TapServer::kMaxClients; ++i) {
        mine.push_back(connectSeqpacket(path));
        ASSERT_GE(mine.back(), 0);
        std::vector<int> added = t->acceptClients();  // one by one: the backlog is short
        ASSERT_EQ(added.size(), 1u);
        theirs.push_back(added[0]);
    }
    // One more is closed as it comes, and those served stay.
    int more = connectSeqpacket(path);
    ASSERT_GE(more, 0);
    EXPECT_TRUE(t->acceptClients().empty());
    EXPECT_EQ(t->clients(), TapServer::kMaxClients);
    char c;
    EXPECT_EQ(recv(more, &c, 1, MSG_DONTWAIT), 0);
    close(more);
    // A place given back is taken again.
    t->dropClient(theirs[0]);
    more = connectSeqpacket(path);
    ASSERT_GE(more, 0);
    EXPECT_EQ(t->acceptClients().size(), 1u);
    close(more);
    for (int fd : mine) close(fd);
    t.reset();
    removeTree(d);
}

TEST(Io, TheTapTurnsAClientAwayWithNoDescriptorLeft) {
    // The listening socket must not stay readable: the loop would spin on it.
    std::string d = scratch();
    std::string path = d + "/tap.sock";
    std::string err;
    std::unique_ptr<TapServer> t = TapServer::create(path, &err);
    ASSERT_NE(t, nullptr) << err;
    int c = connectSeqpacket(path);
    ASSERT_GE(c, 0);
    struct rlimit was;
    ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &was), 0);
    struct rlimit few = was;
    few.rlim_cur = 64;
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &few), 0);
    std::vector<int> fill;
    for (int fd = dup(c); fd >= 0; fd = dup(c)) fill.push_back(fd);
    const size_t accepted = t->acceptClients().size();
    struct pollfd p;
    p.fd = t->listenFd();
    p.events = POLLIN;
    p.revents = 0;
    const int readable = poll(&p, 1, 0);
    for (int fd : fill) close(fd);
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &was), 0);
    EXPECT_EQ(accepted, 0u);
    EXPECT_EQ(readable, 0);
    char b;
    EXPECT_EQ(recv(c, &b, 1, MSG_DONTWAIT), 0);  // turned away, not left waiting
    close(c);
    // Descriptors again: the next client is served.
    c = connectSeqpacket(path);
    ASSERT_GE(c, 0);
    EXPECT_EQ(t->acceptClients().size(), 1u);
    close(c);
    t.reset();
    removeTree(d);
}

TEST(Io, TheTapReadsAFloodInParts) {
    std::string d = scratch();
    std::string path = d + "/tap.sock";
    std::string err;
    std::unique_ptr<TapServer> t = TapServer::create(path, &err);
    ASSERT_NE(t, nullptr) << err;
    int c = connectSeqpacket(path);
    ASSERT_GE(c, 0);
    std::vector<int> added = t->acceptClients();
    ASSERT_EQ(added.size(), 1u);
    const size_t part = static_cast<size_t>(TapServer::kPerCall);
    for (size_t i = 0; i < part + 6; ++i) ASSERT_EQ(send(c, "x", 1, MSG_DONTWAIT), 1);
    std::vector<std::string> got;
    EXPECT_TRUE(t->readRequests(added[0], &got));
    EXPECT_EQ(got.size(), part);
    got.clear();
    EXPECT_TRUE(t->readRequests(added[0], &got));
    EXPECT_EQ(got.size(), 6u);
    close(c);
    t.reset();
    removeTree(d);
}

TEST(Io, AStageVerbIsOnePacket) {
    std::string d = scratch();
    std::string path = d + "/stage.sock";
    int s = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    strncpy(a.sun_path, path.c_str(), sizeof a.sun_path - 1);
    ASSERT_EQ(bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a), 0);
    ASSERT_EQ(listen(s, 4), 0);
    std::string answer = "x", err;
    EXPECT_TRUE(sendStageVerb(path, "ra SAVE_STATE", &answer, &err)) << err;
    EXPECT_EQ(answer, "");  // padd never waits for the stage's answer
    int c = accept(s, nullptr, nullptr);
    ASSERT_GE(c, 0);
    char buf[64];
    ssize_t n = recv(c, buf, sizeof buf, 0);
    ASSERT_EQ(n, 13);
    EXPECT_EQ(std::string(buf, static_cast<size_t>(n)), "ra SAVE_STATE");
    close(c);
    close(s);
    // No stage: false, with the reason.
    EXPECT_FALSE(sendStageVerb(d + "/none.sock", "close", nullptr, &err));
    EXPECT_NE(err.find("none.sock"), std::string::npos) << err;
    removeTree(d);
}

TEST(Io, KeyboardsAreTheOnesUdevCallsKeyboards) {
    NodeClassInput k;
    k.name = "USB Keyboard";
    k.bus = BUS_USB;
    k.ev = {EV_KEY, EV_MSC, EV_LED, EV_REP};
    for (uint16_t c = KEY_ESC; c <= KEY_SPACE; ++c) k.keys.insert(c);
    EXPECT_TRUE(isKeyboardNode(k));
    NodeClassInput v = k;
    v.isVirtual = true;  // a port's gptokeyb keyboard, through uinput
    EXPECT_FALSE(isKeyboardNode(v));
    NodeClassInput own = k;
    own.phys = std::string(kPhysPrefix) + "keys";  // Thimsy Keys
    EXPECT_FALSE(isKeyboardNode(own));
    NodeClassInput virt = k;
    virt.bus = BUS_VIRTUAL;
    EXPECT_FALSE(isKeyboardNode(virt));
    NodeClassInput power;
    power.name = "rk805 pwrkey";
    power.bus = BUS_HOST;
    power.ev = {EV_KEY};
    power.keys = {KEY_POWER};
    EXPECT_FALSE(isKeyboardNode(power));  // the session's
    NodeClassInput volume = power;
    volume.keys = {KEY_VOLUMEUP, KEY_VOLUMEDOWN};
    EXPECT_FALSE(isKeyboardNode(volume));
}

TEST(Io, ThimsyKeysAlwaysHasTheRoutersKeys) {
    Layout none;
    DeviceSetup s = thimsyKeysSetup(none);
    EXPECT_EQ(s.name, kKeysName);
    for (uint16_t c : {KEY_F1, KEY_F12, KEY_PAGEUP, KEY_PAGEDOWN, KEY_SPACE, KEY_A, KEY_Z, KEY_LEFTCTRL, KEY_LEFTALT}) {
        EXPECT_TRUE(s.keys.count(c)) << c;
    }
    Layout l;
    l.keysKeys = {KEY_F24};  // device.json's KEY_* button
    EXPECT_TRUE(thimsyKeysSetup(l).keys.count(KEY_F24));
    EXPECT_FALSE(s.keys.count(KEY_F24));
}

TEST(Io, ThimsyKeysCarriesEveryKeyBrowserModeSends) {
    // uinput drops a code the device did not declare: Select's tab bar (KEY_F13) among them.
    DeviceSetup s = thimsyKeysSetup(Layout());
    EXPECT_TRUE(s.keys.count(KEY_F13));
    for (uint16_t c : BrowserMode::outputKeys()) EXPECT_TRUE(s.keys.count(c)) << c;
}

TEST(Io, ThimsyKeysCarriesEveryKeyAnActionCanTap) {
    // Nano's Keys & Media list (CU-W40-D5-7): the system and media keys among the rest, with no
    // device.json KEY_* button.
    DeviceSetup s = thimsyKeysSetup(Layout());
    for (const android::padactions::ActionKey& k : android::padactions::kActionKeys) {
        EXPECT_TRUE(s.keys.count(static_cast<uint16_t>(k.code))) << k.name;
    }
    for (uint16_t c : {KEY_POWER, KEY_SLEEP, KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_MUTE, KEY_BRIGHTNESSUP,
                       KEY_BACK, KEY_HOMEPAGE, KEY_PLAYPAUSE, KEY_NEXTSONG}) {
        EXPECT_TRUE(s.keys.count(c)) << c;
    }
    EXPECT_FALSE(s.keys.count(BTN_SOUTH));
}
