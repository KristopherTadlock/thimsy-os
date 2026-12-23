// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/UinputSink.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>

#include "core/BrowserMode.h"
#include "core/ButtonActions.h"
#include "core/HotkeyRouter.h"
#include "core/Mirror.h"
#include "core/PadClass.h"
#include "core/PadSpec.h"
#include "core/Players.h"

namespace padd {
namespace {

void* intArg(unsigned long v) { return reinterpret_cast<void*>(static_cast<uintptr_t>(v)); }

int realIoctl(int fd, unsigned long req, void* arg) { return ioctl(fd, req, arg); }

// The built-in pad's handler seen as a pass-through one: FF_RUMBLE effects become RumbleEffects,
// any other type is refused, and FF_AUTOCENTER is ignored.
class RumbleAdapter : public UinputSink::FfPassHandler {
 public:
    explicit RumbleAdapter(UinputSink::FfHandler* h) : h_(h) {}
    int upload(const struct ff_effect& effect) override {
        if (effect.type != FF_RUMBLE) return -EINVAL;
        RumbleEffect e;
        e.id = effect.id;
        e.strong = effect.u.rumble.strong_magnitude;
        e.weak = effect.u.rumble.weak_magnitude;
        e.lengthMs = effect.replay.length;
        e.delayMs = effect.replay.delay;
        return h_->upload(e);
    }
    int erase(int id) override { return h_->erase(id); }
    void play(int id, int count) override { h_->play(id, count); }
    void gain(uint16_t g) override { h_->gain(g); }
    void autocenter(uint16_t) override {}

 private:
    UinputSink::FfHandler* h_;
};

}  // namespace

DeviceSetup padSetup(const Layout& l, int ffEffectsMax) {
    DeviceSetup s;
    s.name = kPadName;
    s.bus = kBusVirtual;
    s.vendor = kVendor;
    s.product = kPadProduct;
    s.version = kVersion;
    s.keys = l.padKeys;
    s.abs = l.padAbs;
    s.phys = mirrorPhys(Players::kBuiltIn, "");
    s.msc = l.msc;
    s.ff = l.ff;
    s.ffEffectsMax = ffEffectsMax;
    return s;
}

DeviceSetup keysSetup(const Layout& l) {
    DeviceSetup s;
    s.name = kKeysName;
    s.bus = kBusVirtual;
    s.vendor = kVendor;
    s.product = kKeysProduct;
    s.version = kVersion;
    s.phys = std::string(kPhysPrefix) + "keys";
    s.keys = l.keysKeys;
    return s;
}

DeviceSetup thimsyKeysSetup(const Layout& l) {
    DeviceSetup s = keysSetup(l);
    const std::set<uint16_t>& tap = ButtonActions::tapKeys();  // the router's keys and the actions'
    s.keys.insert(tap.begin(), tap.end());
    // Browser Mode's shortcuts, KEY_F13 (Cog's tab bar while Select is held) among them.
    const std::set<uint16_t>& browser = BrowserMode::outputKeys();
    s.keys.insert(browser.begin(), browser.end());
    return s;
}

DeviceSetup mouseSetup() {
    DeviceSetup s;
    s.name = kMouseName;
    s.bus = kBusVirtual;
    s.vendor = kVendor;
    s.product = kMouseProduct;
    s.version = kVersion;
    s.phys = std::string(kPhysPrefix) + "mouse";
    s.keys = {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE};
    s.rels = {REL_X, REL_Y, REL_WHEEL, REL_HWHEEL};
    return s;
}

DeviceSetup mirrorSetup(const NodeInfo& info, const SourceCaps& caps, int player, int tag, int ffEffectsMax) {
    DeviceSetup s;
    s.name = info.name;
    s.bus = static_cast<uint16_t>(info.bus);
    s.vendor = static_cast<uint16_t>(info.vendor);
    s.product = static_cast<uint16_t>(info.product);
    s.version = static_cast<uint16_t>(info.version);
    s.phys = mirrorPhys(player, info.phys, padCodesOf(info));
    s.keys = caps.keys;
    for (const auto& a : caps.abs) {
        AbsInfo x = a.second;
        x.value = restValue(a.first, a.second, caps);
        s.abs[a.first] = x;
    }
    s.props = caps.props;
    s.msc = tag != 0;
    s.ffBits = caps.ff;
    s.ffEffectsMax = ffEffectsMax;
    return s;
}

std::unique_ptr<UinputSink> UinputSink::create(const std::string& uinputPath, const DeviceSetup& setup,
                                               std::string* err) {
    int fd = open(uinputPath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        if (err) *err = uinputPath + ": " + strerror(errno);
        return nullptr;
    }
    return createOnFd(fd, setup, realIoctl, err);
}

std::unique_ptr<UinputSink> UinputSink::createOnFd(int fd, const DeviceSetup& setup, IoctlFn fn,
                                                   std::string* err) {
    std::unique_ptr<UinputSink> s(new UinputSink(fd, fn ? std::move(fn) : IoctlFn(realIoctl)));
    auto io = [&](unsigned long req, void* arg, const char* what) {
        if (s->ioctl_(fd, req, arg) < 0) {
            if (err) *err = std::string(what) + ": " + strerror(errno);
            return false;
        }
        return true;
    };
    int version = 0;
    if (s->ioctl_(fd, UI_GET_VERSION, &version) == 0 && version < 5) {
        if (err) *err = "uinput version " + std::to_string(version) + " is older than 5";
        return nullptr;
    }
    if (!setup.keys.empty()) {
        if (!io(UI_SET_EVBIT, intArg(EV_KEY), "UI_SET_EVBIT EV_KEY")) return nullptr;
        for (uint16_t k : setup.keys) {
            if (!io(UI_SET_KEYBIT, intArg(k), "UI_SET_KEYBIT")) return nullptr;
        }
    }
    if (!setup.abs.empty()) {
        if (!io(UI_SET_EVBIT, intArg(EV_ABS), "UI_SET_EVBIT EV_ABS")) return nullptr;
        for (const auto& a : setup.abs) {
            if (!io(UI_SET_ABSBIT, intArg(a.first), "UI_SET_ABSBIT")) return nullptr;
            struct uinput_abs_setup as;
            memset(&as, 0, sizeof as);
            as.code = a.first;
            as.absinfo.minimum = a.second.min;
            as.absinfo.maximum = a.second.max;
            as.absinfo.fuzz = a.second.fuzz;
            as.absinfo.flat = a.second.flat;
            as.absinfo.resolution = a.second.resolution;
            as.absinfo.value = a.second.value;
            if (!io(UI_ABS_SETUP, &as, "UI_ABS_SETUP")) return nullptr;
        }
    }
    if (!setup.rels.empty()) {
        if (!io(UI_SET_EVBIT, intArg(EV_REL), "UI_SET_EVBIT EV_REL")) return nullptr;
        for (uint16_t r : setup.rels) {
            if (!io(UI_SET_RELBIT, intArg(r), "UI_SET_RELBIT")) return nullptr;
        }
    }
    if (setup.msc) {
        if (!io(UI_SET_EVBIT, intArg(EV_MSC), "UI_SET_EVBIT EV_MSC")) return nullptr;
        if (!io(UI_SET_MSCBIT, intArg(MSC_SERIAL), "UI_SET_MSCBIT MSC_SERIAL")) return nullptr;
    }
    for (uint16_t p : setup.props) {
        if (!io(UI_SET_PROPBIT, intArg(p), "UI_SET_PROPBIT")) return nullptr;
    }
    const bool ff = setup.ff || !setup.ffBits.empty();
    if (!setup.ffBits.empty()) {
        if (!io(UI_SET_EVBIT, intArg(EV_FF), "UI_SET_EVBIT EV_FF")) return nullptr;
        for (uint16_t f : setup.ffBits) {
            if (!io(UI_SET_FFBIT, intArg(f), "UI_SET_FFBIT")) return nullptr;
        }
    } else if (setup.ff) {
        if (!io(UI_SET_EVBIT, intArg(EV_FF), "UI_SET_EVBIT EV_FF")) return nullptr;
        if (!io(UI_SET_FFBIT, intArg(FF_RUMBLE), "UI_SET_FFBIT FF_RUMBLE")) return nullptr;
        if (!io(UI_SET_FFBIT, intArg(FF_GAIN), "UI_SET_FFBIT FF_GAIN")) return nullptr;
    }
    if (!setup.phys.empty()) {
        // uinput copies the string (strndup_user) before the call returns.
        if (!io(UI_SET_PHYS, const_cast<char*>(setup.phys.c_str()), "UI_SET_PHYS")) return nullptr;
    }
    struct uinput_setup us;
    memset(&us, 0, sizeof us);
    us.id.bustype = setup.bus;
    us.id.vendor = setup.vendor;
    us.id.product = setup.product;
    us.id.version = setup.version;
    memcpy(us.name, setup.name.data(), std::min(setup.name.size(), sizeof us.name - 1));
    us.ff_effects_max = ff ? static_cast<uint32_t>(setup.ffEffectsMax) : 0;
    if (!io(UI_DEV_SETUP, &us, "UI_DEV_SETUP")) return nullptr;
    if (!io(UI_DEV_CREATE, nullptr, "UI_DEV_CREATE")) return nullptr;
    s->created_ = true;
    return s;
}

UinputSink::~UinputSink() {
    if (fd_ < 0) return;
    if (created_) ioctl_(fd_, UI_DEV_DESTROY, nullptr);
    close(fd_);
}

bool UinputSink::write(const std::vector<OutEvent>& events, Dev dev) {
    std::vector<struct input_event> buf;
    for (const OutEvent& e : events) {
        if (e.dev != dev) continue;
        struct input_event ie;
        memset(&ie, 0, sizeof ie);
        ie.type = e.type;
        ie.code = e.code;
        ie.value = e.value;
        buf.push_back(ie);
    }
    if (buf.empty()) return true;
    const char* p = reinterpret_cast<const char*>(buf.data());
    size_t left = buf.size() * sizeof buf[0];
    while (left > 0) {
        ssize_t n = ::write(fd_, p, left);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        left -= static_cast<size_t>(n);
    }
    return true;
}

bool UinputSink::handleRequests(FfHandler* h) {
    RumbleAdapter a(h);
    return handleRequests(&a);
}

std::string UinputSink::sysName() {
    char buf[64];
    memset(buf, 0, sizeof buf);
    if (ioctl_(fd_, UI_GET_SYSNAME(sizeof buf - 1), buf) < 0) return "";
    return buf;
}

bool UinputSink::handleRequests(FfPassHandler* h) {
    struct input_event ev;
    // At most this many in one call, so a game that floods the pad with effects does not keep the loop
    // from the buttons; what is left keeps the fd readable.
    for (int i = 0; i < 64; ++i) {
        ssize_t n = read(fd_, &ev, sizeof ev);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
        if (n != static_cast<ssize_t>(sizeof ev)) return false;
        if (ev.type == EV_UINPUT && ev.code == UI_FF_UPLOAD) {
            struct uinput_ff_upload up;
            memset(&up, 0, sizeof up);
            up.request_id = static_cast<uint32_t>(ev.value);
            if (ioctl_(fd_, UI_BEGIN_FF_UPLOAD, &up) < 0) continue;
            up.retval = h->upload(up.effect);
            ioctl_(fd_, UI_END_FF_UPLOAD, &up);
        } else if (ev.type == EV_UINPUT && ev.code == UI_FF_ERASE) {
            struct uinput_ff_erase er;
            memset(&er, 0, sizeof er);
            er.request_id = static_cast<uint32_t>(ev.value);
            if (ioctl_(fd_, UI_BEGIN_FF_ERASE, &er) < 0) continue;
            er.retval = h->erase(static_cast<int>(er.effect_id));
            ioctl_(fd_, UI_END_FF_ERASE, &er);
        } else if (ev.type == EV_FF && ev.code == FF_GAIN) {
            h->gain(static_cast<uint16_t>(ev.value));
        } else if (ev.type == EV_FF && ev.code == FF_AUTOCENTER) {
            h->autocenter(static_cast<uint16_t>(ev.value));
        } else if (ev.type == EV_FF && ev.code < FF_EFFECT_MIN) {
            h->play(ev.code, ev.value);  // the code is the effect id
        }
    }
    return true;
}

}  // namespace padd
