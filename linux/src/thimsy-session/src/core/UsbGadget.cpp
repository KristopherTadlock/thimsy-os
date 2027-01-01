// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/UsbGadget.h"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace thimsy {
namespace session {
namespace usb {

Ms retryDelay(int failures) {
    static const Ms kSteps[] = {1000, 2000, 5000, 10000};
    if (failures <= 1) return kSteps[0];
    if (failures <= 4) return kSteps[failures - 1];
    return 30000;
}

std::string ffsMountData(bool asNano, uid_t uid, gid_t gid) {
    if (!asNano) return "";
    return "uid=" + std::to_string(uid) + ",gid=" + std::to_string(gid);
}

const char* toString(Cable c) {
    switch (c) {
        case Cable::None: return "none";
        case Cable::Sdp: return "sdp";
        case Cable::Cdp: return "cdp";
        case Cable::Dcp: return "dcp";
    }
    return "none";
}

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

bool plainName(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                        c == '_' || c == ':' || c == '-';
        if (!ok) return false;
    }
    return true;
}

}  // namespace

bool extconCable(std::string_view text, Cable* out) {
    bool usbLine = false, usb = false, sdp = false, cdp = false, dcp = false;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        std::string_view line = trim(text.substr(0, nl));
        text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view name = trim(line.substr(0, eq));
        const bool on = trim(line.substr(eq + 1)) == "1";
        if (name == "USB") { usbLine = true; usb = on; }
        else if (name == "SDP") { usbLine = true; sdp = on; }
        else if (name == "CDP") { usbLine = true; cdp = on; }
        else if (name == "DCP") { usbLine = true; dcp = on; }
    }
    if (!usbLine) return false;
    if (dcp) *out = Cable::Dcp;
    else if (cdp) *out = Cable::Cdp;
    else if (sdp || usb) *out = Cable::Sdp;
    else *out = Cable::None;
    return true;
}

std::string pickExtcon(const std::vector<std::string>& stateTexts) {
    const std::string* first = nullptr;
    for (const std::string& text : stateTexts) {
        Cable c = Cable::None;
        if (!extconCable(text, &c)) continue;
        if (c != Cable::None) return text;
        if (!first) first = &text;
    }
    return first ? *first : std::string();
}

Cable udcCable(std::string_view state) {
    state = trim(state);
    if (state.empty() || state == "not attached") return Cable::None;
    return Cable::Sdp;
}

bool gadgetFrom(const json::Value& device, Gadget* out, std::string* why) {
    const json::Value& g = device["usb"]["gadget"];
    if (!g.isObject()) {
        *why = "device.json has no usb.gadget block";
        return false;
    }
    Gadget r;
    r.udc = g["udc"].asString();
    if (!plainName(r.udc)) {
        *why = "usb.gadget.udc is missing or not a plain name";
        return false;
    }
    const std::string role = g["role"].asString("peripheral");
    if (role != "peripheral") {
        *why = "usb.gadget.role " + role + " is not built (only peripheral)";
        return false;
    }
    r.cable = g["cable"].asString("extcon");
    if (r.cable != "extcon" && r.cable != "udc") {
        *why = "usb.gadget.cable " + r.cable + " is not known";
        return false;
    }
    r.maxSpeed = g["max_speed"].asString("high-speed");
    if (r.maxSpeed != "full-speed" && r.maxSpeed != "high-speed" && r.maxSpeed != "super-speed") {
        *why = "usb.gadget.max_speed " + r.maxSpeed + " is not known";
        return false;
    }
    *out = r;
    return true;
}

const std::array<SlotDef, kSlotCount>& slots() {
    static const std::array<SlotDef, kSlotCount> s = {{
        {"game", "Game card", SlotKind::Game},
        {"sd", "SD card", SlotKind::Sd},
        {"sd2", "SD card 2", SlotKind::Sd},
        {"sd3", "SD card 3", SlotKind::Sd},
        {"sd4", "SD card 4", SlotKind::Sd},
        {"usb1", "USB drive 1", SlotKind::Usb},
        {"usb2", "USB drive 2", SlotKind::Usb},
        {"usb3", "USB drive 3", SlotKind::Usb},
        {"usb4", "USB drive 4", SlotKind::Usb},
        {"usb5", "USB drive 5", SlotKind::Usb},
        {"usb6", "USB drive 6", SlotKind::Usb},
        {"usb7", "USB drive 7", SlotKind::Usb},
        {"usb8", "USB drive 8", SlotKind::Usb},
        {"usb9", "USB drive 9", SlotKind::Usb},
        {"usb10", "USB drive 10", SlotKind::Usb},
        {"usb11", "USB drive 11", SlotKind::Usb},
    }};
    return s;
}

std::string slotPath(size_t slot) { return std::string(kSlotRoot) + "/" + slots()[slot].dir; }

std::vector<Drive> mountedDrives(const json::Value& volumes) {
    std::vector<Drive> out;
    for (const json::Value& v : volumes["volumes"].elements()) {
        if (v["state"].asString() != "mounted") continue;
        Drive d;
        d.id = v["id"].asString();
        d.path = v["path"].asString();
        if (d.id.empty() || d.path.compare(0, 9, "/storage/") != 0 || d.path.find("..") != std::string::npos) continue;
        d.kind = v["kind"].asString();
        d.bootDisk = v["boot_disk"].asBool();
        // Read-only for Nano is read-only for the computer: the device itself (a card's lock
        // switch), or an ext4 drive the session mounted read-only for nano (OA-29: no decision yet,
        // declined, or a filesystem that went read-only). The slot's bind takes its flags from this,
        // not from the mount it binds, so a drive left out here would be writable through MTP.
        const std::string own = v["ownership"].asString();
        d.readOnly = v["read_only"].asBool() || own == "needs_decision" || own == "declined" || own == "fs_error";
        d.dev = v["dev"].asString();
        if (d.dev.compare(0, 5, "/dev/") != 0 || d.dev.find("..") != std::string::npos) d.dev.clear();
        out.push_back(d);
    }
    return out;
}

SlotKind slotKindFor(const Drive& d) {
    if (d.bootDisk) return SlotKind::Game;
    if (d.kind == "sd") return SlotKind::Sd;
    return SlotKind::Usb;
}

std::vector<SlotTable::Change> SlotTable::update(const std::vector<Drive>& drives, std::vector<std::string>* unplaced,
                                                 const std::array<bool, kSlotCount>& replaced) {
    std::vector<Change> gone, added;
    std::vector<bool> placed(drives.size(), false);
    // Keep what stays; empty what went (or changed path, read-only flag or mount: a new filling).
    for (size_t s = 0; s < kSlotCount; ++s) {
        if (fill_[s].empty()) continue;
        bool kept = false;
        for (size_t i = 0; i < drives.size() && !replaced[s]; ++i) {
            const Drive& d = drives[i];
            if (!placed[i] && d.id == fill_[s].id && d.path == fill_[s].path && d.readOnly == fill_[s].readOnly &&
                slotKindFor(d) == slots()[s].kind) {
                placed[i] = kept = true;
                break;
            }
        }
        if (!kept) {
            gone.push_back(Change{s, fill_[s], SlotFill()});
            fill_[s] = SlotFill();
        }
    }
    // Place the new ones, the lowest free slot of their kind first.
    for (size_t i = 0; i < drives.size(); ++i) {
        if (placed[i]) continue;
        const SlotKind k = slotKindFor(drives[i]);
        bool done = false;
        for (size_t s = 0; s < kSlotCount && !done; ++s) {
            if (slots()[s].kind != k || !fill_[s].empty()) continue;
            fill_[s].id = drives[i].id;
            fill_[s].path = drives[i].path;
            fill_[s].readOnly = drives[i].readOnly;
            fill_[s].gen = nextGen_++;
            SlotFill before;
            for (auto it = gone.begin(); it != gone.end(); ++it) {
                if (it->slot == s) {   // the slot changed drive: one change, from the old to the new
                    before = it->before;
                    gone.erase(it);
                    break;
                }
            }
            added.push_back(Change{s, before, fill_[s]});
            done = true;
        }
        if (!done && unplaced) unplaced->push_back(drives[i].id);
    }
    std::vector<Change> out;
    for (const Change& c : gone) out.push_back(c);
    for (const Change& c : added) out.push_back(c);
    return out;
}

std::array<uint64_t, kSlotCount> SlotTable::gens() const {
    std::array<uint64_t, kSlotCount> g{};
    for (size_t s = 0; s < kSlotCount; ++s) g[s] = fill_[s].gen;
    return g;
}

uint64_t SlotTable::seed(size_t slot, const std::string& id, const std::string& path, bool readOnly) {
    if (slot >= kSlotCount) return 0;
    fill_[slot].id = id;
    fill_[slot].path = path;
    fill_[slot].readOnly = readOnly;
    fill_[slot].gen = nextGen_++;
    return fill_[slot].gen;
}

size_t SlotTable::slotOf(const std::string& id) const {
    for (size_t s = 0; s < kSlotCount; ++s) {
        if (!fill_[s].empty() && fill_[s].id == id) return s;
    }
    return kSlotCount;
}

std::string renderKept(const SlotTable& table, const std::array<uint64_t, kSlotCount>& bound,
                       const std::array<uint64_t, kSlotCount>& have) {
    std::string out;
    for (size_t s = 0; s < kSlotCount; ++s) {
        const bool isBound = bound[s] != 0 && table.at(s).gen == bound[s];
        const char* shown = have[s] == 0 ? "none" : (isBound && have[s] == bound[s] ? "same" : "stale");
        if (!isBound && have[s] == 0) continue;
        const SlotFill& f = table.at(s);
        out += std::to_string(s) + "\t" + (isBound ? "1" : "0") + "\t" + shown + "\t" +
               (isBound && f.readOnly ? "1" : "0") + "\t" + (isBound ? f.id : "-") + "\t" + (isBound ? f.path : "-") + "\n";
    }
    return out;
}

std::vector<KeptSlot> parseKept(const std::string& text) {
    std::vector<KeptSlot> out;
    size_t at = 0;
    while (at < text.size()) {
        size_t nl = text.find('\n', at);
        if (nl == std::string::npos) nl = text.size();
        const std::string line = text.substr(at, nl - at);
        at = nl + 1;
        std::vector<std::string> f;
        size_t p = 0;
        for (;;) {
            const size_t t = line.find('\t', p);
            f.push_back(line.substr(p, t == std::string::npos ? std::string::npos : t - p));
            if (t == std::string::npos) break;
            p = t + 1;
        }
        if (f.size() != 6) continue;
        if (f[0].empty() || f[0].size() > 2 || f[0].find_first_not_of("0123456789") != std::string::npos) continue;
        const size_t slot = static_cast<size_t>(std::stoul(f[0]));
        if (slot >= kSlotCount) continue;
        KeptSlot k;
        k.slot = slot;
        if (f[1] != "0" && f[1] != "1") continue;
        k.bound = f[1] == "1";
        if (f[2] == "none") {
            k.shown = KeptSlot::Shown::None;
        } else if (f[2] == "same") {
            k.shown = KeptSlot::Shown::Same;
        } else if (f[2] == "stale") {
            k.shown = KeptSlot::Shown::Stale;
        } else {
            continue;
        }
        k.readOnly = f[3] == "1";
        if (k.bound) {
            if (f[4].empty() || f[4] == "-" || f[5].compare(0, 9, "/storage/") != 0 || f[5].find("..") != std::string::npos) continue;
            k.id = f[4];
            k.path = f[5];
        } else if (k.shown != KeptSlot::Shown::Stale) {
            continue;   // unbound and not shown: nothing to keep
        }
        out.push_back(k);
    }
    return out;
}

std::vector<SlotSync::Message> SlotSync::pending() const {
    std::vector<Message> out;
    for (size_t s = 0; s < kSlotCount; ++s) {
        if (have_[s] == want_[s]) continue;
        if (have_[s] != 0) {
            out.push_back(Message{s, std::string("unmount:") + slots()[s].name, 0});
        } else {
            out.push_back(Message{s, std::string("mount:") + slots()[s].name, want_[s]});
        }
    }
    return out;
}

std::string confString(std::string_view s) {
    std::string out;
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '"' || c == '#' || u < 0x20 || u == 0x7f) continue;
        out += c;
    }
    if (out.size() > 126) {
        size_t n = 126;
        while (n > 0 && (static_cast<unsigned char>(out[n]) & 0xC0) == 0x80) --n;   // not inside a character
        out.resize(n);
    }
    return out;
}

std::string renderConf(const ConfInfo& info, const std::array<bool, kSlotCount>& filled,
                       const std::array<bool, kSlotCount>& readOnly) {
    std::string c;
    c += "# Written by thimsy-session for one connection (linux/docs/session.md, Usb).\n";
    c += "loop_on_disconnect 0\n";
    for (size_t s = 0; s < kSlotCount; ++s) {
        c += "storage \"" + slotPath(s) + "\" \"" + slots()[s].name + "\" \"";
        c += filled[s] && readOnly[s] ? "ro,removable" : "rw,removable";
        if (!filled[s]) c += ",notmounted";
        c += "\"\n";
    }
    const std::string product = confString(info.product);
    c += std::string("manufacturer \"") + kManufacturer + "\"\n";
    c += "product \"" + (product.empty() ? std::string(kFallbackName) : product) + "\"\n";
    const std::string serial = confString(info.serial);
    if (!serial.empty()) c += "serial \"" + serial + "\"\n";
    const std::string version = confString(info.version);
    c += "firmware_version \"" + (version.empty() ? std::string(kFallbackName) : version) + "\"\n";
    c += "mtp_extensions \"microsoft.com: 1.0; android.com: 1.0;\"\n";
    c += "interface \"MTP\"\n";
    char ids[160];
    snprintf(ids, sizeof ids, "usb_vendor_id 0x%04X\nusb_product_id 0x%04X\nusb_class 0x6\nusb_subclass 0x1\nusb_protocol 0x1\n",
             kVendorId, kProductId);
    c += ids;
    c += "usb_functionfs_mode 0x1\n";
    const std::string ffs = kFfsDir;
    c += "usb_dev_path \"" + ffs + "/ep0\"\n";
    c += "usb_epin_path \"" + ffs + "/ep1\"\n";
    c += "usb_epout_path \"" + ffs + "/ep2\"\n";
    c += "usb_epint_path \"" + ffs + "/ep3\"\n";
    c += "usb_max_packet_size 0x200\n";
    return c;
}

std::string serialFor(std::string_view unitSerial) {
    unitSerial = trim(unitSerial);
    // The device tree's serial-number ends in a NUL.
    while (!unitSerial.empty() && unitSerial.back() == '\0') unitSerial.remove_suffix(1);
    if (unitSerial.empty()) return "";
    // Not FNV's own offset (14695981039346656037): a digit was lost. It stays, since a computer knows
    // the unit by the result.
    uint64_t h = 1469598103934665603ULL;
    for (char c : std::string("thimsy-usb:") + std::string(unitSerial)) {
        h ^= static_cast<unsigned char>(c);
        h *= 1099511628211ULL;
    }
    char buf[17];
    snprintf(buf, sizeof buf, "%016llX", static_cast<unsigned long long>(h));
    return buf;
}

// ---- USB Debugging's gadget plan (parity-14) -----------------------------------------------------

GadgetPlan gadgetPlan(bool debug) {
    GadgetPlan p;
    p.functions.push_back(std::string("ffs.") + kFfsName);
    if (debug) {
        p.functions.push_back(std::string("ncm.") + kNcmName);
        p.productId = kCompositeProductId;   // so a computer does not reuse the MTP-only binding
        p.configuration = "MTP + Debug";
        p.deviceClass = 0xEF;   // Miscellaneous
        p.deviceSubClass = 0x02;   // Common Class
        p.deviceProtocol = 0x01;   // Interface Association Descriptor
    }
    return p;
}

const char* debugState(bool debug, bool configured) {
    if (!debug) return "off";
    return configured ? "up" : "waiting";
}

std::string renderUdhcpdConf(const std::string& ifname) {
    // The cable is the whole network: a /30, serving the one computer only, with no router or DNS
    // (the computer keeps its own Internet route). Its leases and pid stay in the run folder.
    return std::string("start ") + kDebugPeer + "\nend " + kDebugPeer + "\ninterface " +
           (ifname.empty() ? std::string(kNcmName) : ifname) +
           "\noption subnet 255.255.255.252\nmax_leases 1\nlease_file " + kUdhcpdLeases + "\n";
}

// ---- Connection ----------------------------------------------------------------------------------

void HostHold::update(bool configured, bool computer, bool udcCable, bool asleep, Ms now) {
    if (asleep) {
        *this = HostHold();
        return;
    }
    const bool gone = !computer && !udcCable;
    if (configured || (computer && !computer_)) lostAt_ = kNever;
    if (!configured && (configured_ || (computer_ && !computer))) lostAt_ = now;
    if (configured) {
        used_ = true;
        holds_ = true;
        until_ = kNever;
    } else if (configured_) {
        until_ = now + (gone ? kUnplugHoldMs : kHostGoneHoldMs);
    } else if (computer && !computer_) {
        // Also while the unplug's short time still runs: back on the cable, it comes up again.
        holds_ = true;
        until_ = now + kHostGoneHoldMs;
    } else if (holds_ && gone && computer_) {
        until_ = std::min(until_, now + kUnplugHoldMs);
    }
    configured_ = configured;
    computer_ = computer;
    if (!configured && holds_ && now >= until_) {
        holds_ = false;
        until_ = kNever;
    }
}

Ms screenTimeoutMs(const std::string& setting) {
    if (setting.empty()) return 60000;
    const long long ms = std::strtoll(setting.c_str(), nullptr, 10);
    return ms <= 0 || ms >= INT_MAX ? kNever : static_cast<Ms>(ms);
}

void Connection::setReady(Ms now) {
    ready_ = true;
    evaluate(now);
}

void Connection::setCable(Cable c, Ms now) {
    cable_ = c;
    if (cableFromUdc_) {
        // The gadget is bound before any cable (the header says why): only a host that was seen
        // and went ends the connection; a failed one keeps its back-off.
        if (isComputer(c)) {
            if (phase_ == Phase::Up) hostSeen_ = true;
        } else if (phase_ == Phase::Up && hostSeen_) {
            end(true);
            startAt_ = now + kUdcRestartMs;
        }
        evaluate(now);
        return;
    }
    if (!isComputer(c)) {
        if (active()) end(true);
        if (phase_ == Phase::Backoff) phase_ = Phase::Down;
        failures_ = 0;
        return;
    }
    evaluate(now);
}

void Connection::setUdcState(const std::string& state, Ms) {
    if (phase_ != Phase::Up) return;
    configured_ = trim(state) == "configured";
}

void Connection::started(pid_t pid, Ms now) {
    if (phase_ != Phase::Starting) return;
    if (pid <= 0) {
        fail("start", now);
        return;
    }
    responder_ = pid;
    phase_ = Phase::Binding;
    bindAt_ = now + kBindFirstMs;
    bindUntil_ = now + kBindWindowMs;
}

void Connection::exited(pid_t pid, Ms now) {
    if (pid <= 0 || pid != responder_) return;
    responder_ = 0;
    if (phase_ == Phase::Up && now - upSince_ >= kSteadyMs) failures_ = 0;
    // Closing its ep0 has made FunctionFS unbind the gadget; unbind anyway, so the next bind is clean.
    if (bound_) {
        acts_.push_back(Act::Unbind);
        bound_ = false;
    }
    const bool wasUp = phase_ == Phase::Up;
    configured_ = false;
    if (wasUp && (!cableFromUdc_ || hostSeen_)) acts_.push_back(Act::BumpSerial);
    if ((cableFromUdc_ || isComputer(cable_)) && !asleep_) {
        fail("responder", now);
    } else {
        hostSeen_ = false;
        phase_ = Phase::Down;
    }
}

void Connection::bindDone(BindResult r, Ms now) {
    if (phase_ != Phase::Binding) return;
    switch (r) {
        case BindResult::Ok:
            bound_ = true;
            phase_ = Phase::Up;
            configured_ = false;
            upSince_ = now;
            bindAt_ = bindUntil_ = kNever;
            break;
        case BindResult::Busy:
            if (now >= bindUntil_) {
                fail("bind", now);
            } else {
                bindAt_ = now + kBindRetryMs;
            }
            break;
        case BindResult::Error: fail("bind", now); break;
    }
}

void Connection::sleep(Ms) {
    asleep_ = true;
    if (active()) end(true);
    if (phase_ == Phase::Backoff) phase_ = Phase::Down;
}

void Connection::wake(Ms now) {
    asleep_ = false;
    failures_ = 0;
    evaluate(now);
}

void Connection::transferOn(Ms now) {
    if (phase_ == Phase::Backoff) {
        phase_ = Phase::Down;
        failures_ = 0;
        retryAt_ = kNever;
    }
    evaluate(now);
}

void Connection::restart(Ms now) {
    if (active()) end(true);
    if (phase_ == Phase::Backoff) phase_ = Phase::Down;
    failures_ = 0;
    if (cableFromUdc_) startAt_ = now + kUdcRestartMs;   // the old responder closes ep0 first
    evaluate(now);
}

void Connection::stop(Ms) {
    if (active()) end(true);
    phase_ = Phase::Down;
    supported_ = false;
}

void Connection::tick(Ms now) {
    if (phase_ == Phase::Binding && now >= bindAt_) {
        bindAt_ = kNever;
        acts_.push_back(Act::Bind);
    }
    if (phase_ == Phase::Backoff && now >= retryAt_) {
        phase_ = Phase::Down;
        retryAt_ = kNever;
        evaluate(now);
    }
    if (cableFromUdc_) evaluate(now);   // a start that waited for startAt_
}

std::vector<Act> Connection::take() {
    std::vector<Act> out;
    out.swap(acts_);
    return out;
}

std::string Connection::state() const {
    // A device that reads its UDC is bound while it waits for a cable: that is "unplugged".
    const bool waiting = cableFromUdc_ && !isComputer(cable_);
    switch (phase_) {
        case Phase::Up:
            if (configured_) return "connected";
            return waiting ? "unplugged" : "connecting";
        case Phase::Starting:
        case Phase::Binding: return waiting ? "unplugged" : "connecting";
        case Phase::Backoff: return "failed:" + why_;
        case Phase::Down: break;
    }
    if (cable_ == Cable::Dcp) return "charger";
    if (isComputer(cable_)) return "connecting";
    return "unplugged";
}

Ms Connection::nextDeadline() const {
    if (phase_ == Phase::Binding) return bindAt_;
    if (phase_ == Phase::Backoff) return retryAt_;
    if (cableFromUdc_ && phase_ == Phase::Down && supported_ && ready_ && !asleep_) return startAt_;
    return kNever;
}

void Connection::adopt(pid_t pid, Ms now) {
    if (!supported_ || pid <= 0) return;
    ready_ = true;
    asleep_ = false;
    responder_ = pid;
    bound_ = true;
    phase_ = Phase::Up;
    configured_ = false;
    upSince_ = now;
    failures_ = 0;
    bindAt_ = bindUntil_ = retryAt_ = kNever;
    hostSeen_ = false;
    startAt_ = 0;
    why_.clear();
}

void Connection::evaluate(Ms now) {
    if (!supported_ || !ready_ || asleep_ || phase_ != Phase::Down) return;
    if (cableFromUdc_ ? now < startAt_ : !isComputer(cable_)) return;
    phase_ = Phase::Starting;
    configured_ = false;
    acts_.push_back(Act::StartResponder);
}

void Connection::end(bool disconnect) {
    const bool wasConnection = phase_ == Phase::Binding || phase_ == Phase::Up;
    if (bound_) {
        acts_.push_back(Act::Unbind);
        bound_ = false;
    }
    if (responder_ > 0) {
        acts_.push_back(Act::StopResponder);
        responder_ = 0;
    }
    // A bound gadget no host has seen (cableFromUdc_) was no connection to anyone.
    if (disconnect && wasConnection && (!cableFromUdc_ || hostSeen_)) acts_.push_back(Act::BumpSerial);
    phase_ = Phase::Down;
    configured_ = false;
    hostSeen_ = false;
    bindAt_ = bindUntil_ = kNever;
}

void Connection::fail(const char* why, Ms now) {
    end(false);
    ++failures_;
    why_ = why;
    phase_ = Phase::Backoff;
    retryAt_ = now + retryDelay(failures_);
}

}  // namespace usb
}  // namespace session
}  // namespace thimsy
