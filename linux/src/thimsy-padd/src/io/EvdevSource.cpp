// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/EvdevSource.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <limits.h>
#include <stdlib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/PadSlots.h"
#include "thimsy/atomic_file.h"

namespace padd {
namespace {

constexpr size_t kBitsPerLong = sizeof(unsigned long) * 8;
constexpr size_t longsFor(size_t bits) { return (bits + kBitsPerLong - 1) / kBitsPerLong; }

bool testBit(const unsigned long* bits, size_t bit) {
    return (bits[bit / kBitsPerLong] >> (bit % kBitsPerLong)) & 1UL;
}

std::string trimmed(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

int eventNumber(const std::string& event) { return std::atoi(event.c_str() + 5); }

// The driver bound to an open event node's HID device or USB interface: the basename of
// /sys/dev/char/<major>:<minor>/device/device/driver (the input device, then its parent: xpad binds
// the USB interface, hid-microsoft and hid-playstation the HID device); "" when it cannot be read.
std::string driverOf(int fd) {
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISCHR(st.st_mode)) return "";
    char path[96];
    snprintf(path, sizeof path, "/sys/dev/char/%u:%u/device/device/driver", major(st.st_rdev), minor(st.st_rdev));
    char link[PATH_MAX];
    ssize_t n = readlink(path, link, sizeof link - 1);
    if (n <= 0) return "";
    link[n] = '\0';
    const char* base = strrchr(link, '/');
    return base ? base + 1 : link;
}

std::string ioctlString(int fd, unsigned long req) {
    char buf[256];
    memset(buf, 0, sizeof buf);
    int n = ioctl(fd, req, buf);
    if (n < 0) return "";
    buf[sizeof buf - 1] = '\0';
    return buf;
}

}  // namespace

std::vector<NodeEntry> listNodes(const std::string& sysDir) {
    std::vector<NodeEntry> out;
    std::string dir = sysDir + "/class/input";
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (struct dirent* e = readdir(d)) {
        std::string name = e->d_name;
        if (name.size() <= 5 || name.compare(0, 5, "event") != 0) continue;
        if (name.find_first_not_of("0123456789", 5) != std::string::npos) continue;
        NodeEntry n;
        n.event = name;
        std::string text;
        if (thimsy::readFile(dir + "/" + name + "/dev", &text)) {
            unsigned maj = 0, min = 0;
            if (sscanf(text.c_str(), "%u:%u", &maj, &min) == 2) {
                n.major = maj;
                n.minor = min;
            }
        }
        if (thimsy::readFile(dir + "/" + name + "/device/name", &text)) n.name = trimmed(text);
        n.cls.name = n.name;
        std::string dev = dir + "/" + name + "/device/";
        if (thimsy::readFile(dev + "phys", &text)) n.cls.phys = trimmed(text);
        if (thimsy::readFile(dev + "uniq", &text)) n.uniq = trimmed(text);
        if (thimsy::readFile(dev + "id/bustype", &text)) n.cls.bus = static_cast<int>(strtol(text.c_str(), nullptr, 16));
        if (thimsy::readFile(dev + "id/vendor", &text)) n.vendor = static_cast<int>(strtol(text.c_str(), nullptr, 16));
        if (thimsy::readFile(dev + "id/product", &text)) n.product = static_cast<int>(strtol(text.c_str(), nullptr, 16));
        if (thimsy::readFile(dev + "capabilities/ev", &text)) n.cls.ev = parseSysfsBitmap(text);
        if (thimsy::readFile(dev + "capabilities/key", &text)) n.cls.keys = parseSysfsBitmap(text);
        if (thimsy::readFile(dev + "capabilities/abs", &text)) n.cls.abs = parseSysfsBitmap(text);
        if (thimsy::readFile(dev + "properties", &text)) n.cls.props = parseSysfsBitmap(text);
        // /sys/class/input/eventN links into /sys/devices/...: uinput's devices sit under
        // /sys/devices/virtual/input/, uhid's (Bluetooth LE pads) under
        // /sys/devices/virtual/misc/uhid/, which are real pads (core/PadClass.h).
        char real[PATH_MAX];
        if (realpath((dir + "/" + name).c_str(), real)) {
            n.cls.isVirtual = isUinputPath(real);
            n.sysPath = real;
        }
        out.push_back(n);
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](const NodeEntry& a, const NodeEntry& b) {
        return eventNumber(a.event) < eventNumber(b.event);
    });
    return out;
}

bool companionOf(const NodeEntry& n, const NodeInfo& pad) {
    if (n.cls.isVirtual || n.cls.bus == BUS_VIRTUAL || n.cls.props.count(INPUT_PROP_ACCELEROMETER)) return false;
    if (!n.cls.ev.count(EV_KEY) && !n.cls.ev.count(EV_ABS)) return false;
    if (classifyNode(n.cls, {}).cls == NodeClass::External) return false;
    return android::padslots::isCompanionNode(static_cast<uint16_t>(n.vendor), static_cast<uint16_t>(n.product),
                                              n.uniq, n.cls.phys, static_cast<uint16_t>(pad.vendor),
                                              static_cast<uint16_t>(pad.product), pad.uniq, pad.phys);
}

bool bootsBefore(const NodeEntry& a, const NodeEntry& b) {
    auto rank = [](int bus) { return bus == BUS_USB ? 0 : bus == BUS_BLUETOOTH ? 1 : 2; };
    if (rank(a.cls.bus) != rank(b.cls.bus)) return rank(a.cls.bus) < rank(b.cls.bus);
    if (a.cls.phys != b.cls.phys) return a.cls.phys < b.cls.phys;
    return a.uniq < b.uniq;
}

int usbInterfaceOf(const std::string& sysDir, const std::string& event) {
    return android::padslots::usbInterfaceNumber(event, sysDir + "/class/input");
}

bool queryNode(int fd, NodeInfo* info, SourceCaps* caps) {
    struct input_id id;
    if (ioctl(fd, EVIOCGID, &id) < 0) return false;
    info->name = ioctlString(fd, EVIOCGNAME(256));
    info->phys = ioctlString(fd, EVIOCGPHYS(256));
    info->uniq = ioctlString(fd, EVIOCGUNIQ(256));
    info->bus = id.bustype;
    info->vendor = id.vendor;
    info->product = id.product;
    info->version = id.version;
    info->driver = driverOf(fd);

    unsigned long evBits[longsFor(EV_CNT)] = {};
    if (ioctl(fd, EVIOCGBIT(0, sizeof evBits), evBits) < 0) return false;
    caps->keys.clear();
    caps->abs.clear();
    caps->ff.clear();
    if (testBit(evBits, EV_KEY)) {
        unsigned long bits[longsFor(KEY_CNT)] = {};
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits) >= 0) {
            for (size_t k = 0; k < KEY_CNT; ++k) {
                if (testBit(bits, k)) caps->keys.insert(static_cast<uint16_t>(k));
            }
        }
    }
    if (testBit(evBits, EV_ABS)) {
        unsigned long bits[longsFor(ABS_CNT)] = {};
        if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof bits), bits) >= 0) {
            for (size_t a = 0; a < ABS_CNT; ++a) {
                if (!testBit(bits, a)) continue;
                struct input_absinfo ai;
                if (ioctl(fd, EVIOCGABS(a), &ai) < 0) continue;
                AbsInfo x;
                x.value = ai.value;
                x.min = ai.minimum;
                x.max = ai.maximum;
                x.fuzz = ai.fuzz;
                x.flat = ai.flat;
                x.resolution = ai.resolution;
                caps->abs[static_cast<uint16_t>(a)] = x;
            }
        }
    }
    if (testBit(evBits, EV_FF)) {
        unsigned long bits[longsFor(FF_CNT)] = {};
        if (ioctl(fd, EVIOCGBIT(EV_FF, sizeof bits), bits) >= 0) {
            for (size_t f = 0; f < FF_CNT; ++f) {
                if (testBit(bits, f)) caps->ff.insert(static_cast<uint16_t>(f));
            }
        }
        int effects = 0;
        if (ioctl(fd, EVIOCGEFFECTS, &effects) >= 0) caps->ffEffectsMax = effects;
    }
    caps->props.clear();
    unsigned long props[longsFor(INPUT_PROP_CNT)] = {};
    if (ioctl(fd, EVIOCGPROP(sizeof props), props) >= 0) {
        for (size_t p = 0; p < INPUT_PROP_CNT; ++p) {
            if (testBit(props, p)) caps->props.insert(static_cast<uint16_t>(p));
        }
    }
    return true;
}

std::unique_ptr<EvdevSource> EvdevSource::open(const NodeEntry& entry, const Paths& paths,
                                               std::string* err) {
    std::string path = paths.devInputDir + "/" + entry.event;
    int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0 && (errno == EACCES || errno == EPERM || errno == EROFS)) {
        fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    }
    bool viaPrivate = false;
    if (fd < 0 && errno == ENOENT && entry.major != 0) {
        // Unlinked by an earlier padd: make our own node for the same device, open, remove.
        if (!thimsy::makeDirs(paths.privateDir, 0700)) {
            if (err) *err = paths.privateDir + ": " + strerror(errno);
            return nullptr;
        }
        std::string tmp = paths.privateDir + "/" + entry.event;
        unlink(tmp.c_str());
        if (mknod(tmp.c_str(), S_IFCHR | 0600, makedev(entry.major, entry.minor)) != 0) {
            if (err) *err = tmp + ": mknod: " + strerror(errno);
            return nullptr;
        }
        fd = ::open(tmp.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        int saved = errno;
        unlink(tmp.c_str());
        if (fd < 0) path = tmp;   // the error names the node that did not open
        errno = saved;
        viaPrivate = true;
    }
    if (fd < 0) {
        if (err) *err = path + ": " + strerror(errno);
        return nullptr;
    }
    std::unique_ptr<EvdevSource> s(new EvdevSource(fd, path));
    s->hidden_ = viaPrivate;
    if (!queryNode(fd, &s->info_, &s->caps_)) {
        if (err) *err = path + ": not an evdev node";
        return nullptr;
    }
    return s;
}

std::unique_ptr<EvdevSource> EvdevSource::adopt(int fd, const std::string& path, const NodeInfo& info,
                                                const SourceCaps& caps) {
    std::unique_ptr<EvdevSource> s(new EvdevSource(fd, path));
    s->info_ = info;
    s->caps_ = caps;
    s->hidden_ = true;  // nothing to unlink
    return s;
}

EvdevSource::~EvdevSource() {
    if (fd_ < 0) return;
    endRumble();
    endBuzz();
    close(fd_);  // also ends the grab
}

bool EvdevSource::connected() const {
    int version = 0;
    return ioctl(fd_, EVIOCGVERSION, &version) == 0;
}

bool EvdevSource::grab() { return ioctl(fd_, EVIOCGRAB, 1) == 0; }

int EvdevSource::releaseHeld() {
    unsigned long bits[longsFor(KEY_CNT)] = {};
    if (ioctl(fd_, EVIOCGKEY(sizeof bits), bits) < 0) return 0;
    std::vector<struct input_event> evs;
    for (uint16_t k : caps_.keys) {
        if (!testBit(bits, k)) continue;
        struct input_event e;
        memset(&e, 0, sizeof e);
        e.type = EV_KEY;
        e.code = k;
        e.value = 0;
        evs.push_back(e);
    }
    if (evs.empty()) return 0;
    struct input_event syn;
    memset(&syn, 0, sizeof syn);
    syn.type = EV_SYN;
    syn.code = SYN_REPORT;
    evs.push_back(syn);
    const char* p = reinterpret_cast<const char*>(evs.data());
    size_t left = evs.size() * sizeof evs[0];
    while (left > 0) {
        ssize_t n = write(fd_, p, left);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            // A node opened read-only (EvdevSource::open's fallback) gives EBADF; a short write let
            // only some go. Either way the game may still hold the keys: no count is claimed.
            if (n == 0) errno = EIO;
            return -1;
        }
        p += n;
        left -= static_cast<size_t>(n);
    }
    return static_cast<int>(evs.size() - 1);
}

bool isKeyboardNode(const NodeClassInput& n) {
    if (n.isVirtual || n.bus == BUS_VIRTUAL) return false;
    if (n.phys.compare(0, std::strlen(kPhysPrefix), kPhysPrefix) == 0) return false;
    if (!n.ev.count(EV_KEY)) return false;
    for (uint16_t k = KEY_ESC; k <= KEY_S; ++k) {
        if (!n.keys.count(k)) return false;
    }
    return true;
}

bool EvdevSource::hide() {
    if (hidden_) return true;
    if (unlink(path_.c_str()) == 0 || errno == ENOENT) hidden_ = true;
    return hidden_;
}

EvdevSource::Read EvdevSource::readEvents(int source, std::vector<SourceEvent>* out) {
    struct input_event buf[64];
    for (;;) {
        ssize_t n = read(fd_, buf, sizeof buf);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return Read::Ok;
            if (errno == ENODEV) return Read::Gone;
            return Read::Error;
        }
        if (n == 0) return Read::Gone;
        size_t count = static_cast<size_t>(n) / sizeof buf[0];
        for (size_t i = 0; i < count; ++i) {
            SourceEvent e;
            e.source = source;
            e.type = buf[i].type;
            e.code = buf[i].code;
            e.value = buf[i].value;
#ifdef input_event_sec
            e.timeNs = static_cast<int64_t>(buf[i].input_event_sec) * 1000000000 +
                       static_cast<int64_t>(buf[i].input_event_usec) * 1000;
#else
            e.timeNs = static_cast<int64_t>(buf[i].time.tv_sec) * 1000000000 +
                       static_cast<int64_t>(buf[i].time.tv_usec) * 1000;
#endif
            out->push_back(e);
        }
        if (static_cast<size_t>(n) < sizeof buf) return Read::Ok;
    }
}

bool EvdevSource::currentState(std::set<uint16_t>* keysDown, std::map<uint16_t, int32_t>* abs) {
    keysDown->clear();
    abs->clear();
    if (!caps_.keys.empty()) {
        unsigned long bits[longsFor(KEY_CNT)] = {};
        if (ioctl(fd_, EVIOCGKEY(sizeof bits), bits) < 0) return false;
        for (uint16_t k : caps_.keys) {
            if (testBit(bits, k)) keysDown->insert(k);
        }
    }
    for (const auto& a : caps_.abs) {
        struct input_absinfo ai;
        if (ioctl(fd_, EVIOCGABS(a.first), &ai) < 0) return false;
        (*abs)[a.first] = ai.value;
    }
    return true;
}

namespace {

bool playEffect(int fd, int id, int32_t value) {
    struct input_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = EV_FF;
    ev.code = static_cast<uint16_t>(id);
    ev.value = value;
    return write(fd, &ev, sizeof ev) == static_cast<ssize_t>(sizeof ev);
}

// Uploads a rumble effect as *id (-1: a new one, whose id it gets) and plays it once.
bool playRumble(int fd, int* id, uint16_t strong, uint16_t weak, uint16_t lengthMs) {
    struct ff_effect e;
    memset(&e, 0, sizeof e);
    e.type = FF_RUMBLE;
    e.id = static_cast<int16_t>(*id);
    e.u.rumble.strong_magnitude = strong;
    e.u.rumble.weak_magnitude = weak;
    e.replay.length = lengthMs;
    if (ioctl(fd, EVIOCSFF, &e) < 0) return false;
    *id = e.id;
    return playEffect(fd, *id, 1);
}

void endEffect(int fd, int* id) {
    if (*id < 0) return;
    playEffect(fd, *id, 0);
    ioctl(fd, EVIOCRMFF, *id);
    *id = -1;
}

}  // namespace

bool EvdevSource::rumble(const VibCommand& c) {
    if (!c.on) return ffId_ < 0 || playEffect(fd_, ffId_, 0);
    return playRumble(fd_, &ffId_, c.strong, c.weak, c.durationMs > 0xffff ? 0 : static_cast<uint16_t>(c.durationMs));
}

bool EvdevSource::buzz() {
    namespace ps = android::padslots;
    return playRumble(fd_, &buzzId_, ps::kVibrateMagnitude, ps::kVibrateMagnitude, ps::kVibrateLengthMs);
}

void EvdevSource::endBuzz() { endEffect(fd_, &buzzId_); }

void EvdevSource::endRumble() { endEffect(fd_, &ffId_); }

std::unique_ptr<NodeWatch> NodeWatch::create(const std::string& devInputDir) {
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0) return nullptr;
    if (inotify_add_watch(fd, devInputDir.c_str(), IN_CREATE | IN_ATTRIB | IN_MOVED_TO) < 0) {
        close(fd);
        return nullptr;
    }
    std::unique_ptr<NodeWatch> w(new NodeWatch);
    w->fd_ = fd;
    return w;
}

NodeWatch::~NodeWatch() {
    if (fd_ >= 0) close(fd_);
}

bool NodeWatch::drain() {
    alignas(struct inotify_event) char buf[4096];
    bool due = false;
    for (;;) {
        ssize_t n = read(fd_, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        for (char* p = buf; p < buf + n;) {
            auto* ev = reinterpret_cast<struct inotify_event*>(p);
            if (ev->len > 0 && strncmp(ev->name, "event", 5) == 0) due = true;
            if (ev->mask & IN_Q_OVERFLOW) due = true;
            p += sizeof(struct inotify_event) + ev->len;
        }
    }
    return due;
}

}  // namespace padd
