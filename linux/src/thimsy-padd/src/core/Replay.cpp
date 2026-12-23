// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Replay.h"

#include <linux/input.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <istream>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <vector>

#include "NanoPadLights.h"
#include "core/Chords.h"
#include "core/HotkeyRouter.h"
#include "core/InputCodes.h"
#include "core/Mappings.h"
#include "core/Merger.h"
#include "core/PadClass.h"
#include "core/PadSpec.h"
#include "core/Players.h"
#include "core/Router.h"
#include "core/Rumble.h"
#include "thimsy/padd_protocol.h"

namespace padd {
namespace {

constexpr int64_t kMs = 1000000;
constexpr int64_t kMaxMs = INT64_MAX / kMs / 2;  // a line's time: with what is timed from it, still in ns
constexpr int kMaxWakes = 10000;                 // timers that may run out between two lines

// Splits on blanks; "double quotes" group words (also inside key="a b"); quotes are removed.
std::vector<std::string> tokenize(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool inQuote = false, have = false;
    for (char c : line) {
        if (c == '"') {
            inQuote = !inQuote;
            have = true;
        } else if (!inQuote && (c == ' ' || c == '\t' || c == '\r')) {
            if (have) out.push_back(cur);
            cur.clear();
            have = false;
        } else {
            cur += c;
            have = true;
        }
    }
    if (have) out.push_back(cur);
    return out;
}

// A whole number from lo to hi. One that does not fit is refused: cut to its field it would be another one.
bool parseInt(const std::string& s, int64_t* v, int64_t lo = INT32_MIN, int64_t hi = INT32_MAX) {
    if (s.empty()) return false;
    char* end = nullptr;
    long long x = std::strtoll(s.c_str(), &end, 0);
    if (!end || *end || x < lo || x > hi) return false;
    *v = x;
    return true;
}

std::string hex(int v, int width) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%0*x", width, v);
    return buf;
}

// Whether a change to key wakes padd (thimsy/padd_protocol.h's kWatchedKeys: a key, or a prefix
// ending in '.'), as the daemon's Control hears it.
bool watched(const std::string& key) {
    for (const char* w : thimsy::padd::kWatchedKeys) {
        const std::string ws = w;
        if (key == ws || (!ws.empty() && ws.back() == '.' && key.compare(0, ws.size(), ws) == 0)) return true;
    }
    return false;
}

// The trace's side of the daemon: nodes come from the trace, the store is a map, and what the
// router sends to a device or writes to the store is printed. The router (core/Router.h) is the
// daemon's own.
class Replayer : public RouterHost {
 public:
    Replayer(const std::string& dir, std::ostream& out, const std::string& deviceOverride)
        : dir_(dir), out_(out), device_(deviceOverride), deviceFixed_(!deviceOverride.empty()) {}

    bool line(const std::string& text, std::string* err);
    bool finish(std::string* err);

    // RouterHost.
    void padEvents(const std::vector<OutEvent>& evs) override { print(curMs_, evs); }
    void playerEvents(int player, const std::vector<OutEvent>& evs) override;
    std::string get(const std::string& key) override {
        auto it = store_.find(key);
        return it == store_.end() ? std::string() : it->second;
    }
    void set(const std::string& key, const std::string& value) override;
    void summonTap(int player, int which, int32_t seq) override {
        out_ << stamp() << "tap summon " << which << " player " << player << " seq " << seq << "\n";
    }
    void chord(const ChordAction& a, int player) override;
    // A stage socket stands while the store says a stage runs.
    bool stage(const std::string& verb) override {
        out_ << stamp() << "stage " << verb << "\n";
        return !get(thimsy::padd::kStagePidKey).empty();
    }
    void route(const std::string& what) override { out_ << stamp() << "route " << what << "\n"; }
    void mouseDevice(bool on) override { out_ << stamp() << "mouse device " << (on ? "made" : "gone") << "\n"; }
    bool hotkeyProfiles(bool safeMode, HotkeyProfiles* out) override {
        (void)safeMode;  // one folder in a replay
        if (profilesDir_.empty()) return false;
        std::vector<std::string> warnings;
        *out = loadHotkeyProfiles({profilesDir_}, &warnings);
        for (const std::string& w : warnings) out_ << "# warning: " << w << "\n";
        return true;
    }
    bool createPlayer(int player, const Layout& layout, std::string* eventNode) override;
    void destroyPlayer(int player) override;
    void padMoved(int id, int player) override;
    bool buzz(int id) override {
        out_ << stamp() << "buzz " << labelOf(id) << "\n";
        return true;
    }
    void lights(int id, int player) override;
    // The pad's state as the trace's events and sync lines left it (EVIOCGKEY and EVIOCGABS on the
    // device): what it joins a player's device with.
    bool padState(int id, std::set<uint16_t>* keys, std::map<uint16_t, int32_t>* abs) override;

 private:
    // An external pad: its router id, its node, and what it holds now.
    struct PadNode {
        int id = -1;
        NodeInfo info;
        SourceCaps caps;
        std::set<uint16_t> keys;
        std::map<uint16_t, int32_t> abs;
    };

    bool header(const std::vector<std::string>& t, std::string* err);
    bool start(std::string* err);
    bool timed(int64_t ms, const std::vector<std::string>& t, std::string* err);
    int sourceOf(const std::string& label, int64_t ms);
    // An external node classified; true when it is an external pad (recorded in pads_ with its id).
    bool classify(const std::string& label, const NodeInfo& info, const SourceCaps& caps, const std::string& why);
    // The label of an external pad's id; "" when none.
    std::string labelOf(int id) const;
    void print(int64_t ms, const std::vector<OutEvent>& evs);
    void printVib(int64_t ms, const std::vector<VibCommand>& cmds);
    void printPlayerVib(int64_t ms, int player, const std::vector<VibCommand>& cmds);
    // Runs the timers that run out until then, rumble's and the router's, the soonest first.
    bool drain(int64_t uptoMs, std::string* err);
    // A store write to a watched key wakes the daemon's loop, which applies the settings again;
    // the replay does it once the router's call is over.
    void settle();
    // "<ms> " for a timed line, "" before the first.
    std::string stamp() const { return timed_ ? std::to_string(curMs_) + " " : std::string(); }

    std::string dir_;
    std::ostream& out_;
    std::string device_;
    bool deviceFixed_;

    std::vector<std::pair<std::string, NodeInfo>> nodes_;
    std::map<std::string, SourceCaps> caps_;
    std::set<std::string> virtual_;  // labels with virtual=1, or a path= that isUinputPath
    std::set<std::string> late_;     // labels with late=1: not there until a plug line
    std::map<std::string, std::vector<std::string>> leds_;  // label -> its leds line's LED names
    std::string profilesDir_;  // the profiles line's folder; "" for none
    int nextId_ = 0;
    long assignSeq_ = 0;  // the last request the trace's assign lines wrote

    bool started_ = false;
    bool timed_ = false;
    PadSpec spec_;
    std::unique_ptr<Router> router_;
    Rumble rumble_;
    bool vibOn_ = false;  // whether the last command printed left the motor running (the daemon's rumbleOn_)
    std::map<std::string, int> bound_;          // label -> source
    std::set<std::string> ignored_;
    std::vector<bool> taken_;
    int64_t lastMs_ = 0;
    int64_t curMs_ = 0;

    std::map<std::string, PadNode> pads_;  // label -> an external pad
    std::map<int, Rumble> playerRumble_;        // what games play on the other players' devices
    std::map<std::string, std::string> store_;  // the config store
    bool dirty_ = false;
};

void Replayer::set(const std::string& key, const std::string& value) {
    out_ << stamp() << "set " << key << "=\"" << value << "\"\n";
    store_[key] = value;
    if (watched(key)) dirty_ = true;
}

std::string Replayer::labelOf(int id) const {
    for (const auto& m : pads_) {
        if (m.second.id == id) return m.first;
    }
    return "";
}

bool Replayer::createPlayer(int player, const Layout& layout, std::string* eventNode) {
    eventNode->clear();  // no event node in a replay: "-"
    // Its keys and axes are the pad's (the setup pad lines): the counts say so.
    out_ << stamp() << "setup p" << player << " name=\"" << playerDeviceName(player) << "\" phys=\""
         << playerPhys(player) << "\" version=" << playerVersion(player) << " keys=" << layout.padKeys.size() << " abs=" << layout.padAbs.size() << "\n";
    playerRumble_[player] = Rumble();
    return true;
}

void Replayer::destroyPlayer(int player) {
    out_ << stamp() << "gone p" << player << "\n";
    playerRumble_.erase(player);
}

void Replayer::padMoved(int id, int player) {
    out_ << stamp() << "place " << labelOf(id);
    if (player > 0) out_ << " -> p" << player << "\n";
    else out_ << " waits\n";
}

bool Replayer::padState(int id, std::set<uint16_t>* keys, std::map<uint16_t, int32_t>* abs) {
    for (const auto& m : pads_) {
        if (m.second.id != id) continue;
        *keys = m.second.keys;
        *abs = m.second.abs;
        return true;
    }
    return false;
}

void Replayer::lights(int id, int player) {
    const std::string label = labelOf(id);
    auto it = leds_.find(label);
    if (it == leds_.end()) return;  // no leds line: not printed
    namespace pl = android::padlights;
    const std::vector<pl::LedWrite> w = pl::ledWrites(pl::classifyLeds(it->second), player);
    out_ << stamp() << "led " << label << " -> p" << player << ":";
    if (w.empty()) out_ << " none";
    for (size_t i = 0; i < w.size(); ++i) {
        out_ << (i ? "; " : " ") << w[i].led << "/" << w[i].file << "=\"" << w[i].value << "\"";
    }
    out_ << "\n";
}

void Replayer::chord(const ChordAction& a, int player) {
    // The function button's state and its clean hold show as their store writes
    // (sys.thimsy.padd.fn, sys.thimsy.padd.fn_hold) alone.
    if (a.kind == ChordAction::Kind::Function || a.kind == ChordAction::Kind::FunctionHold) return;
    out_ << stamp() << "chord ";
    switch (a.kind) {
        case ChordAction::Kind::Summon: out_ << "summon " << a.summon; break;
        case ChordAction::Kind::Hotkey: out_ << "hotkey " << a.hotkey; break;
        case ChordAction::Kind::Quit: out_ << "quit"; break;
        case ChordAction::Kind::Emergency: out_ << "emergency"; break;
        case ChordAction::Kind::Shader: out_ << "shader"; break;
        case ChordAction::Kind::Back: out_ << "back"; break;
        case ChordAction::Kind::Function: break;
        case ChordAction::Kind::FunctionHold: break;
        case ChordAction::Kind::Menu: out_ << "menu"; break;
        case ChordAction::Kind::GoHome: out_ << "go-home" << (a.quitSent ? " quit-sent" : ""); break;
    }
    out_ << " player " << player << "\n";
}

void Replayer::settle() {
    for (int guard = 0; dirty_ && guard < 16; ++guard) {
        dirty_ = false;
        router_->applySettings(curMs_ * kMs);
    }
}

bool Replayer::line(const std::string& text, std::string* err) {
    std::vector<std::string> t = tokenize(text);
    if (t.empty() || t[0][0] == '#') return true;
    int64_t ms;
    if (parseInt(t[0], &ms, 0, kMaxMs)) {
        if (!started_ && !start(err)) return false;
        if (ms < lastMs_) {
            *err = "time goes backwards";
            return false;
        }
        if (!drain(ms, err)) return false;
        lastMs_ = ms;
        curMs_ = ms;
        timed_ = true;
        t.erase(t.begin());
        bool ok = timed(ms, t, err);
        settle();
        return ok;
    }
    if (started_) {
        *err = "'" + t[0] + "' must come before the first timed line";
        return false;
    }
    return header(t, err);
}

bool Replayer::header(const std::vector<std::string>& t, std::string* err) {
    if (t[0] == "device" && t.size() == 2) {
        if (!deviceFixed_) device_ = t[1][0] == '/' ? t[1] : dir_ + "/" + t[1];
        return true;
    }
    if (t[0] == "node" && t.size() >= 3) {
        NodeInfo n;
        bool named = false;
        for (size_t i = 2; i < t.size(); ++i) {
            size_t eq = t[i].find('=');
            if (eq == std::string::npos) {
                *err = "node: expected key=value, got '" + t[i] + "'";
                return false;
            }
            std::string k = t[i].substr(0, eq), v = t[i].substr(eq + 1);
            int64_t num = 0;
            if (k == "name") {
                n.name = v;
                named = true;
            } else if (k == "phys") {
                n.phys = v;
            } else if (k == "uniq") {
                n.uniq = v;
            } else if (k == "driver") {
                n.driver = v;
            } else if ((k == "bus" || k == "vendor" || k == "product" || k == "version") &&
                       parseInt(v, &num, 0, 0xffff)) {
                (k == "bus" ? n.bus : k == "vendor" ? n.vendor : k == "product" ? n.product : n.version) =
                    static_cast<int>(num);
            } else if (k == "iface" && parseInt(v, &num)) {
                n.usbInterface = static_cast<int>(num);
            } else if (k == "virtual" && (v == "1" || v == "0")) {
                if (v == "1") virtual_.insert(t[1]);
            } else if (k == "path" && !v.empty()) {
                if (isUinputPath(v)) virtual_.insert(t[1]);
            } else if (k == "late" && (v == "1" || v == "0")) {
                if (v == "1") late_.insert(t[1]);
            } else {
                *err = "node: bad '" + t[i] + "'";
                return false;
            }
        }
        if (!named) {
            *err = "node: name= is needed";
            return false;
        }
        for (const auto& o : nodes_) {
            if (o.first != t[1]) continue;
            *err = "node: '" + t[1] + "' is there already";
            return false;
        }
        nodes_.push_back({t[1], n});
        return true;
    }
    if (t[0] == "set" && t.size() == 2 && t[1].find('=') != std::string::npos) {
        const size_t eq = t[1].find('=');
        store_[t[1].substr(0, eq)] = t[1].substr(eq + 1);
        return true;
    }
    if (t[0] == "profiles" && t.size() == 2) {
        profilesDir_ = t[1][0] == '/' ? t[1] : dir_ + "/" + t[1];
        return true;
    }
    if (t[0] == "leds" && t.size() >= 2) {
        leds_[t[1]] = std::vector<std::string>(t.begin() + 2, t.end());
        return true;
    }
    if (t[0] == "caps" && t.size() >= 3) {
        SourceCaps& c = caps_[t[1]];
        if (t[2] == "keys") {
            for (size_t i = 3; i < t.size(); ++i) {
                int code = eventCodeByName(EV_KEY, t[i]);
                if (code < 0) {
                    *err = "caps: unknown key '" + t[i] + "'";
                    return false;
                }
                c.keys.insert(static_cast<uint16_t>(code));
            }
            return true;
        }
        if (t[2] == "abs" && (t.size() == 6 || t.size() == 8)) {
            int code = eventCodeByName(EV_ABS, t[3]);
            int64_t v[4] = {0, 0, 0, 0};
            bool ok = code >= 0;
            for (size_t i = 4; i < t.size() && ok; ++i) ok = parseInt(t[i], &v[i - 4]);
            if (!ok) {
                *err = "caps: bad abs line";
                return false;
            }
            AbsInfo a;
            a.min = static_cast<int32_t>(v[0]);
            a.max = static_cast<int32_t>(v[1]);
            a.fuzz = static_cast<int32_t>(v[2]);
            a.flat = static_cast<int32_t>(v[3]);
            c.abs[static_cast<uint16_t>(code)] = a;
            return true;
        }
        if (t[2] == "ff" && t.size() == 4 && t[3] == "FF_RUMBLE") {
            c.ff.insert(FF_RUMBLE);
            return true;
        }
        if (t[2] == "props" && t.size() >= 4) {
            for (size_t i = 3; i < t.size(); ++i) {
                int64_t p;
                if (!parseInt(t[i], &p) || p < 0 || p > INPUT_PROP_MAX) {
                    *err = "caps: bad property '" + t[i] + "'";
                    return false;
                }
                c.props.insert(static_cast<uint16_t>(p));
            }
            return true;
        }
    }
    *err = "unknown statement '" + t[0] + "'";
    return false;
}

bool Replayer::start(std::string* err) {
    started_ = true;
    if (device_.empty()) {
        *err = "no device line";
        return false;
    }
    std::vector<std::string> warnings;
    if (!loadPadSpec(device_, &spec_, err, &warnings)) return false;
    for (const std::string& w : warnings) out_ << "# warning: " << w << "\n";
    taken_.assign(spec_.sources.size(), false);
    std::vector<std::optional<SourceCaps>> caps(spec_.sources.size());
    std::vector<std::string> externals;  // in node order, as the daemon finds them
    for (const auto& n : nodes_) {
        if (late_.count(n.first)) continue;
        auto c = caps_.find(n.first);
        SourceCaps sc = c == caps_.end() ? SourceCaps{} : c->second;
        std::string why;
        int s = pickSource(spec_, n.second, sc, taken_, &why);
        if (s >= 0) {
            taken_[s] = true;
            bound_[n.first] = s;
            caps[s] = sc;
            out_ << "bind " << n.first << " -> " << spec_.sources[s].id << "\n";
            continue;
        }
        if (classify(n.first, n.second, sc, why)) externals.push_back(n.first);
    }
    // Labels with caps but no node line are sources by id.
    for (const auto& c : caps_) {
        if (bound_.count(c.first) || ignored_.count(c.first) || pads_.count(c.first)) continue;
        int s = spec_.sourceIndex(c.first);
        if (s >= 0 && !taken_[s]) caps[s] = c.second;
    }
    router_.reset(new Router(spec_, this));
    // Merge Controllers before any pad is placed, as the daemon reads it before its first scan.
    router_->begin(0, /*scanning=*/true);
    const Layout& l = router_->attachPad(caps);
    rumble_ = Rumble();

    auto ident = [&](const char* dev, const char* name, uint16_t product) {
        out_ << "setup " << dev << " name=\"" << name << "\" bus=" << hex(kBusVirtual, 2)
             << " vendor=" << hex(kVendor, 4) << " product=" << hex(product, 4) << " version=" << kVersion
             << "\n";
    };
    ident("pad", kPadName, kPadProduct);
    out_ << "setup pad phys=\"" << playerPhys(Players::kBuiltIn) << "\"\n";
    out_ << "setup pad keys";
    for (uint16_t k : l.padKeys) out_ << " " << eventCodeName(EV_KEY, k);
    out_ << "\n";
    for (const auto& a : l.padAbs) {
        out_ << "setup pad abs " << eventCodeName(EV_ABS, a.first) << " " << a.second.min << " "
             << a.second.max << "\n";
    }
    if (l.msc) out_ << "setup pad msc MSC_SERIAL tag=" << router_->merger()->faceTag() << "\n";
    if (l.ff) out_ << "setup pad ff FF_RUMBLE FF_GAIN effects=" << rumble_.maxEffects() << "\n";
    if (!l.keysKeys.empty()) {
        ident("keys", kKeysName, kKeysProduct);
        out_ << "setup keys phys=\"" << kPhysPrefix << "keys\"\n";
        out_ << "setup keys keys";
        for (uint16_t k : l.keysKeys) out_ << " " << eventCodeName(EV_KEY, k);
        out_ << "\n";
    }
    // As the daemon: the pad stands (settings applied, players published), then the first scan's external
    // pads are placed together. No event node in a replay: "-".
    router_->padReady("", 0);
    for (const std::string& label : externals) {
        const PadNode& m = pads_.at(label);
        router_->padArrived(m.id, m.info, m.caps, 0);
    }
    router_->settled(0);
    settle();
    return true;
}

bool Replayer::classify(const std::string& label, const NodeInfo& info, const SourceCaps& sc, const std::string& why) {
    // Not a source: an external pad, or left alone (controls.md 4.1).
    NodeClassInput in;
    in.name = info.name;
    in.phys = info.phys;
    in.bus = info.bus;
    in.isVirtual = virtual_.count(label) > 0;
    in.keys = sc.keys;
    for (const auto& a : sc.abs) in.abs.insert(a.first);
    if (!in.keys.empty()) in.ev.insert(EV_KEY);
    if (!in.abs.empty()) in.ev.insert(EV_ABS);
    in.props = sc.props;
    Classified cls = classifyNode(in, parseDeviceList(get(thimsy::padd::kDevicesKey)));
    if (cls.cls != NodeClass::External) {
        out_ << stamp() << "ignore " << label << ": " << why << "; " << cls.why << "\n";
        ignored_.insert(label);
        return false;
    }
    PadNode m;
    m.id = nextId_++;
    m.info = info;
    m.caps = sc;
    pads_[label] = std::move(m);
    return true;
}

int Replayer::sourceOf(const std::string& label, int64_t ms) {
    auto it = bound_.find(label);
    if (it != bound_.end()) return it->second;
    if (ignored_.count(label)) return -1;
    int s = spec_.sourceIndex(label);
    bool declared = false;
    for (const auto& n : nodes_) declared |= n.first == label;
    if (s >= 0 && !taken_[s] && !declared) {
        taken_[s] = true;
        bound_[label] = s;
        out_ << ms << " bind " << label << " -> " << spec_.sources[s].id << "\n";
        return s;
    }
    out_ << ms << " ignore " << label << ": matches no source\n";
    ignored_.insert(label);
    return -1;
}

void Replayer::print(int64_t ms, const std::vector<OutEvent>& evs) {
    for (const OutEvent& e : evs) {
        const char* dev = e.dev == Dev::Pad    ? "pad"
                          : e.dev == Dev::Keys ? "keys"
                          : e.dev == Dev::Tap  ? "tap"
                                               : "mouse";
        out_ << ms << " " << dev << " " << eventTypeName(e.type) << " " << eventCodeName(e.type, e.code)
             << " " << e.value << "\n";
    }
}

void Replayer::playerEvents(int player, const std::vector<OutEvent>& evs) {
    for (const OutEvent& e : evs) {
        out_ << curMs_ << " p" << player << (e.dev == Dev::Pad ? "" : "-?") << " " << eventTypeName(e.type) << " "
             << eventCodeName(e.type, e.code) << " " << e.value << "\n";
    }
}

void Replayer::printPlayerVib(int64_t ms, int player, const std::vector<VibCommand>& cmds) {
    for (const VibCommand& c : cmds) {
        const std::vector<int> pads = router_->rumblePads(player);
        if (pads.empty()) out_ << ms << " vib p" << player << ":none " << (c.on ? "on" : "off") << "\n";
        for (int id : pads) {
            out_ << ms << " vib p" << player << ":" << labelOf(id);
            if (c.on) {
                out_ << " on strong=" << hex(c.strong, 4) << " weak=" << hex(c.weak, 4) << " for=" << c.durationMs << "\n";
            } else {
                out_ << " off\n";
            }
        }
    }
}

void Replayer::printVib(int64_t ms, const std::vector<VibCommand>& cmds) {
    if (cmds.empty()) return;
    // Where it goes (core/Router.h's rumbleTarget). A device found by name: the rumble source's node,
    // or an external pad's with FF_RUMBLE.
    const std::string motorLabel = spec_.rumbleSource >= 0 ? spec_.sources[spec_.rumbleSource].id : "";
    auto found = [&](const std::string& name) {
        for (const auto& n : nodes_) {
            if (n.second.name != name) continue;
            auto b = bound_.find(n.first);
            if (b != bound_.end() && b->second == spec_.rumbleSource) return true;
            auto m = pads_.find(n.first);
            if (m != pads_.end() && m->second.caps.ff.count(FF_RUMBLE)) return true;
        }
        return false;
    };
    const Router::RumbleTarget t = router_->rumbleTarget(found);
    std::string src = spec_.rumbleSource >= 0 ? motorLabel : "-";
    if (t.kind == Router::RumbleTarget::Kind::Pad) src = "pad:" + labelOf(t.id);
    else if (t.kind == Router::RumbleTarget::Kind::Direct) src = "direct:" + t.name;
    else if (t.kind == Router::RumbleTarget::Kind::None) src = "none";
    for (const VibCommand& sent : cmds) {
        // PWM Enable and Intensity act on the built-in motor's path only, as in the daemon.
        const VibCommand c = t.motor() ? motorCommand(sent, router_->motorLevel()) : sent;
        if (c.on) {
            out_ << ms << " vib " << src << " on strong=" << hex(c.strong, 4) << " weak=" << hex(c.weak, 4)
                 << " for=" << c.durationMs << "\n";
        } else {
            out_ << ms << " vib " << src << " off\n";
        }
        vibOn_ = c.on;
    }
}

bool Replayer::drain(int64_t uptoMs, std::string* err) {
    for (int wakes = 0;; ++wakes) {
        // Rumble on Thimsy Gamepad (player 1) or on another player's device, or the router.
        int player = 1;
        int64_t d = rumble_.nextDeadlineNs();
        for (const auto& r : playerRumble_) {
            const int64_t at = r.second.nextDeadlineNs();
            if (at >= 0 && (d < 0 || at < d)) {
                d = at;
                player = r.first;
            }
        }
        const int64_t routerAt = router_->nextDeadlineNs();
        const bool router = routerAt >= 0 && (d < 0 || routerAt < d);
        if (router) d = routerAt;
        if (d < 0 || d > uptoMs * kMs) return true;
        if (wakes == kMaxWakes) {
            // On the device it would keep the loop awake.
            *err = "the timers do not come to rest: one is never done, or a stick or an effect is left on";
            return false;
        }
        if (router) {
            curMs_ = d / kMs;
            router_->tick(d);
            settle();
            continue;
        }
        std::vector<VibCommand> cmds;
        if (player == 1) {
            rumble_.tick(d, &cmds);
            printVib(d / kMs, cmds);
        } else {
            playerRumble_.at(player).tick(d, &cmds);
            printPlayerVib(d / kMs, player, cmds);
        }
    }
}

bool Replayer::timed(int64_t ms, const std::vector<std::string>& t, std::string* err) {
    if (t.empty()) {
        *err = "nothing after the time";
        return false;
    }
    // A late node before its plug line, or after its gone line: nothing there to read.
    const auto absent = [&](const std::string& label) {
        if (!late_.count(label) || pads_.count(label) || bound_.count(label) || ignored_.count(label)) return false;
        *err = "'" + label + "' has not been plugged in";
        return true;
    };
    if (t[0] == "assign" && t.size() == 3) {
        auto mi = pads_.find(t[1]);
        int64_t player = 0;
        if (mi == pads_.end() || !parseInt(t[2], &player)) {
            *err = "assign: '" + t[1] + "' is no external pad here, or '" + t[2] + "' no number";
            return false;
        }
        out_ << ms << " assign " << t[1] << " -> p" << player << "\n";
        // What Nano's External Controllers sub-section writes, for the pad's handle; the store change
        // wakes the daemon.
        store_[thimsy::padd::kAssignKey] = thimsy::padd::assignValue(
                ++assignSeq_, router_->handleOf(mi->second.id), static_cast<int>(player));
        router_->applySettings(ms * kMs);
        return true;
    }
    if (t[0] == "plug" && t.size() == 2) {
        if (!late_.count(t[1]) || pads_.count(t[1]) || bound_.count(t[1]) || ignored_.count(t[1])) {
            *err = "plug: '" + t[1] + "' is no late node, or it came already";
            return false;
        }
        for (const auto& n : nodes_) {
            if (n.first != t[1]) continue;
            auto c = caps_.find(n.first);
            const SourceCaps sc = c == caps_.end() ? SourceCaps{} : c->second;
            out_ << ms << " plug " << t[1] << "\n";
            // One of the handheld's own nodes first, as the daemon's scan does.
            std::string why;
            const int s = pickSource(spec_, n.second, sc, taken_, &why);
            if (s >= 0) {
                taken_[s] = true;
                bound_[n.first] = s;
                out_ << ms << " bind " << n.first << " -> " << spec_.sources[s].id << "\n";
                router_->attachSource(s, sc);
                router_->syncSource(s, {}, {}, ms * kMs);
            } else if (classify(n.first, n.second, sc, why)) {
                const PadNode& m = pads_.at(n.first);
                router_->padArrived(m.id, m.info, m.caps, ms * kMs);
            }
        }
        return true;
    }
    if (t[0] == "intercept" && t.size() == 2 && (t[1] == "1" || t[1] == "0")) {
        bool on = t[1] == "1";
        out_ << ms << " intercept " << (on ? "on" : "off") << "\n";
        // Intercept is a lease (core/Router.h): tap client 0, the overlay, asks or gives it back.
        router_->tapRequest(0, on ? thimsy::padd::kTapLeaseOn : thimsy::padd::kTapLeaseOff, ms * kMs);
        return true;
    }
    if (t[0] == "tap" && t.size() >= 3) {
        int64_t client = 0;
        if (!parseInt(t[1], &client, 0)) {
            *err = "tap: '" + t[1] + "' is no client number";
            return false;
        }
        std::string words;
        for (size_t i = 2; i < t.size(); ++i) words += (i > 2 ? " " : "") + t[i];
        out_ << ms << " tap " << client << " " << words << "\n";
        if (words == "connect") router_->tapConnected(static_cast<int>(client), ms * kMs);
        else if (words == "close") router_->tapGone(static_cast<int>(client), ms * kMs);
        else router_->tapRequest(static_cast<int>(client), words, ms * kMs);
        return true;
    }
    if ((t[0] == "swap" || t[0] == "game") && t.size() == 2 && (t[1] == "1" || t[1] == "0")) {
        bool on = t[1] == "1";
        out_ << ms << " " << t[0] << " " << (on ? "on" : "off") << "\n";
        // The keys the daemon's store holds them in; any change wakes it, and it applies them all.
        if (t[0] == "swap") store_[thimsy::padd::kSwapKey] = on ? "1" : "0";
        else store_[thimsy::padd::kStagePidKey] = on ? "1" : "";
        router_->applySettings(ms * kMs);
        return true;
    }
    if (t[0] == "set" && t.size() == 2 && t[1].find('=') != std::string::npos) {
        size_t eq = t[1].find('=');
        const MotorLevel motor = router_->motorLevel();
        store_[t[1].substr(0, eq)] = t[1].substr(eq + 1);
        router_->applySettings(ms * kMs);
        // PWM Enable or Intensity changed during a rumble: what plays now, again, as the daemon does.
        const VibCommand now = rumble_.current(ms * kMs);
        if (resendOnLevelChange(motor, router_->motorLevel(), now, vibOn_)) printVib(ms, {now});
        return true;
    }
    if (t[0] == "sync" && t.size() >= 2) {
        if (absent(t[1])) return false;
        std::set<uint16_t> keys;
        std::map<uint16_t, int32_t> abs;
        for (size_t i = 2; i < t.size(); ++i) {
            size_t eq = t[i].find('=');
            if (eq == std::string::npos) {
                int code = eventCodeByName(EV_KEY, t[i]);
                if (code < 0) {
                    *err = "sync: unknown key '" + t[i] + "'";
                    return false;
                }
                keys.insert(static_cast<uint16_t>(code));
            } else {
                int code = eventCodeByName(EV_ABS, t[i].substr(0, eq));
                int64_t v;
                if (code < 0 || !parseInt(t[i].substr(eq + 1), &v)) {
                    *err = "sync: bad '" + t[i] + "'";
                    return false;
                }
                abs[static_cast<uint16_t>(code)] = static_cast<int32_t>(v);
            }
        }
        auto mi = pads_.find(t[1]);
        if (mi != pads_.end()) {
            mi->second.keys = keys;
            for (const auto& a : abs) mi->second.abs[a.first] = a.second;
            router_->syncExternal(mi->second.id, keys, abs, ms * kMs);
        } else {
            int s = sourceOf(t[1], ms);
            if (s >= 0) router_->syncSource(s, keys, abs, ms * kMs);
        }
        return true;
    }
    if (t[0] == "gone" && t.size() == 2) {
        if (absent(t[1])) return false;
        auto mi = pads_.find(t[1]);
        if (mi != pads_.end()) {
            // Its number is free. A late node may be plugged in again: a new arrival, as on the device.
            router_->padLeft(mi->second.id, ms * kMs);
            pads_.erase(t[1]);
            return true;
        }
        int s = sourceOf(t[1], ms);
        if (s >= 0) {
            router_->dropSource(s, ms * kMs);
            for (auto it = bound_.begin(); it != bound_.end();) {
                it = it->second == s ? bound_.erase(it) : std::next(it);
            }
            taken_[s] = false;
        }
        return true;
    }
    if (t[0] == "ff" && t.size() >= 3) {
        // "ff pN ...": on another player's device; else on Thimsy Gamepad, which always has FF_RUMBLE.
        std::vector<std::string> w(t.begin() + 1, t.end());
        int64_t player = 1;
        if (w[0].size() > 1 && w[0][0] == 'p' && parseInt(w[0].substr(1), &player)) w.erase(w.begin());
        if (w.empty() || (player != 1 && !playerRumble_.count(static_cast<int>(player)))) {
            *err = "ff: no form, or no device of player " + std::to_string(player);
            return false;
        }
        Rumble& rumble = player == 1 ? rumble_ : playerRumble_.at(static_cast<int>(player));
        const std::string form = w[0];
        std::vector<int64_t> n;
        for (size_t i = 1; i < w.size(); ++i) {
            int64_t v;
            // Magnitudes, times and the gain are 16 bits wide in the kernel.
            const bool word = form == "gain" || (form == "upload" && i > 1);
            if (!(word ? parseInt(w[i], &v, 0, 0xffff) : parseInt(w[i], &v))) {
                *err = "ff: bad number '" + w[i] + "'";
                return false;
            }
            n.push_back(v);
        }
        std::vector<VibCommand> cmds;
        int64_t now = ms * kMs;
        int rc = 0;
        if (form == "upload" && (n.size() == 4 || n.size() == 5)) {
            RumbleEffect e;
            e.id = static_cast<int>(n[0]);
            e.strong = static_cast<uint16_t>(n[1]);
            e.weak = static_cast<uint16_t>(n[2]);
            e.lengthMs = static_cast<uint32_t>(n[3]);
            e.delayMs = n.size() == 5 ? static_cast<uint32_t>(n[4]) : 0;
            rc = rumble.upload(e, now, &cmds);
        } else if (form == "play" && n.size() == 2) {
            rumble.play(static_cast<int>(n[0]), static_cast<int>(n[1]), now, &cmds);
        } else if (form == "stop" && n.size() == 1) {
            rumble.play(static_cast<int>(n[0]), 0, now, &cmds);
        } else if (form == "erase" && n.size() == 1) {
            rc = rumble.erase(static_cast<int>(n[0]), now, &cmds);
        } else if (form == "gain" && n.size() == 1) {
            rumble.setGain(static_cast<uint16_t>(n[0]), now, &cmds);
        } else {
            *err = "ff: unknown form";
            return false;
        }
        if (rc != 0) out_ << ms << " ff " << form << " " << n[0] << " -> " << rc << "\n";
        if (player == 1) printVib(ms, cmds);
        else printPlayerVib(ms, static_cast<int>(player), cmds);
        return true;
    }
    if (t.size() == 4) {
        int type = eventTypeByName(t[1]);
        int code = type < 0 ? -1 : eventCodeByName(type, t[2]);
        int64_t value;
        if (type < 0 || code < 0 || !parseInt(t[3], &value)) {
            *err = "bad event '" + t[1] + " " + t[2] + " " + t[3] + "'";
            return false;
        }
        SourceEvent e;
        e.type = static_cast<uint16_t>(type);
        e.code = static_cast<uint16_t>(code);
        e.value = static_cast<int32_t>(value);
        e.timeNs = ms * kMs;
        auto mi = pads_.find(t[0]);
        if (mi != pads_.end()) {
            // The node's state moves with each event, as the kernel's does.
            if (e.type == EV_KEY && e.value == 1) mi->second.keys.insert(e.code);
            if (e.type == EV_KEY && e.value == 0) mi->second.keys.erase(e.code);
            if (e.type == EV_ABS) mi->second.abs[e.code] = e.value;
            router_->externalEvent(mi->second.id, e, ms * kMs);
            if (router_->externalNeedsSync(mi->second.id)) out_ << ms << " needs-sync " << t[0] << "\n";
            return true;
        }
        if (absent(t[0])) return false;
        int s = sourceOf(t[0], ms);
        if (s >= 0) {
            e.source = s;
            router_->padEvent(e, ms * kMs);
            if (router_->padNeedsSync(s)) out_ << ms << " needs-sync " << t[0] << "\n";
        }
        return true;
    }
    *err = "unknown statement '" + t[0] + "'";
    return false;
}

bool Replayer::finish(std::string* err) {
    if (!started_ && !start(err)) return false;
    return drain(INT64_MAX / kMs, err);
}

}  // namespace

bool runReplay(std::istream& trace, const std::string& traceDir, std::ostream& out, std::string* err,
               const std::string& deviceOverride) {
    Replayer r(traceDir.empty() ? "." : traceDir, out, deviceOverride);
    std::string text;
    int n = 0;
    std::string why;
    while (std::getline(trace, text)) {
        ++n;
        if (!r.line(text, &why)) {
            if (err) *err = "line " + std::to_string(n) + ": " + why;
            return false;
        }
    }
    if (!r.finish(&why)) {
        if (err) *err = "end: " + why;
        return false;
    }
    return true;
}

}  // namespace padd
