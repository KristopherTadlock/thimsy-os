// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Replay.h"

#include <linux/input.h>

#include <cstdio>
#include <cstdlib>
#include <istream>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <vector>

#include "core/Chords.h"
#include "core/InputCodes.h"
#include "core/Merger.h"
#include "core/Mirror.h"
#include "core/PadClass.h"
#include "core/PadSpec.h"
#include "core/Players.h"
#include "core/Router.h"
#include "core/Rumble.h"
#include "thimsy/padd_protocol.h"

namespace padd {
namespace {

constexpr int64_t kMs = 1000000;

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

bool parseInt(const std::string& s, int64_t* v) {
    if (s.empty()) return false;
    char* end = nullptr;
    long long x = std::strtoll(s.c_str(), &end, 0);
    if (!end || *end) return false;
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
    void mirrorEvents(int player, const std::vector<OutEvent>& evs) override { printMirror(curMs_, player, evs); }
    std::string get(const std::string& key) override {
        auto it = store_.find(key);
        return it == store_.end() ? std::string() : it->second;
    }
    void set(const std::string& key, const std::string& value) override;
    void summonTap(int player, int which, int32_t seq) override {
        out_ << stamp() << "tap summon " << which << " player " << player << " seq " << seq << "\n";
    }
    void chord(const ChordAction& a, int player) override;

 private:
    // An external pad: its node and its player number.
    struct MirrorRec {
        int player = 0;
        NodeInfo info;
        SourceCaps caps;
    };

    bool header(const std::vector<std::string>& t, std::string* err);
    bool start(std::string* err);
    bool timed(int64_t ms, const std::vector<std::string>& t, std::string* err);
    int sourceOf(const std::string& label, int64_t ms);
    void print(int64_t ms, const std::vector<OutEvent>& evs);
    void printMirror(int64_t ms, int player, const std::vector<OutEvent>& evs);
    void printVib(int64_t ms, const std::vector<VibCommand>& cmds);
    void printMirrorSetup(const MirrorRec& m);
    void drainRumble(int64_t uptoMs);
    void drainChords(int64_t uptoMs);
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

    bool started_ = false;
    bool timed_ = false;
    PadSpec spec_;
    std::unique_ptr<Router> router_;
    Rumble rumble_;
    std::map<std::string, int> bound_;          // label -> source
    std::set<std::string> ignored_;
    std::vector<bool> taken_;
    int64_t lastMs_ = 0;
    int64_t curMs_ = 0;

    std::map<std::string, MirrorRec> mirrors_;  // label -> mirror
    std::map<std::string, std::string> store_;  // the config store
    bool dirty_ = false;
};

void Replayer::set(const std::string& key, const std::string& value) {
    out_ << stamp() << "set " << key << "=\"" << value << "\"\n";
    store_[key] = value;
    if (watched(key)) dirty_ = true;
}

void Replayer::chord(const ChordAction& a, int player) {
    out_ << stamp() << "chord ";
    switch (a.kind) {
        case ChordAction::Kind::Summon: out_ << "summon " << a.summon; break;
        case ChordAction::Kind::Hotkey: out_ << "hotkey " << a.hotkey; break;
        case ChordAction::Kind::Quit: out_ << "quit"; break;
        case ChordAction::Kind::Emergency: out_ << "emergency"; break;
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
    if (parseInt(t[0], &ms)) {
        if (!started_ && !start(err)) return false;
        if (ms < lastMs_) {
            *err = "time goes backwards";
            return false;
        }
        drainRumble(ms);
        drainChords(ms);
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
            } else if ((k == "bus" || k == "vendor" || k == "product" || k == "version") && parseInt(v, &num)) {
                (k == "bus" ? n.bus : k == "vendor" ? n.vendor : k == "product" ? n.product : n.version) =
                    static_cast<int>(num);
            } else if (k == "virtual" && (v == "1" || v == "0")) {
                if (v == "1") virtual_.insert(t[1]);
            } else if (k == "path" && !v.empty()) {
                if (isUinputPath(v)) virtual_.insert(t[1]);
            } else {
                *err = "node: bad '" + t[i] + "'";
                return false;
            }
        }
        if (!named) {
            *err = "node: name= is needed";
            return false;
        }
        nodes_.push_back({t[1], n});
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
    for (const auto& n : nodes_) {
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
        // Not a source: an external pad, or left alone (controls.md 4.1).
        NodeClassInput in;
        in.name = n.second.name;
        in.phys = n.second.phys;
        in.bus = n.second.bus;
        in.isVirtual = virtual_.count(n.first) > 0;
        in.keys = sc.keys;
        for (const auto& a : sc.abs) in.abs.insert(a.first);
        if (!in.keys.empty()) in.ev.insert(EV_KEY);
        if (!in.abs.empty()) in.ev.insert(EV_ABS);
        in.props = sc.props;
        Classified cls = classifyNode(in, {});
        if (cls.cls != NodeClass::External) {
            out_ << "ignore " << n.first << ": " << why << "; " << cls.why << "\n";
            ignored_.insert(n.first);
            continue;
        }
        if (!router_) router_.reset(new Router(spec_, this));
        MirrorRec m;
        m.player = router_->reservePlayer();
        m.info = n.second;
        m.caps = sc;
        out_ << "mirror " << n.first << " -> p" << m.player << "\n";
        mirrors_[n.first] = std::move(m);
    }
    // Labels with caps but no node line are sources by id.
    for (const auto& c : caps_) {
        if (bound_.count(c.first) || ignored_.count(c.first) || mirrors_.count(c.first)) continue;
        int s = spec_.sourceIndex(c.first);
        if (s >= 0 && !taken_[s]) caps[s] = c.second;
    }
    if (!router_) router_.reset(new Router(spec_, this));
    const Layout& l = router_->attachPad(caps);
    rumble_ = Rumble();

    auto ident = [&](const char* dev, const char* name, uint16_t product) {
        out_ << "setup " << dev << " name=\"" << name << "\" bus=" << hex(kBusVirtual, 2)
             << " vendor=" << hex(kVendor, 4) << " product=" << hex(product, 4) << " version=" << kVersion
             << "\n";
    };
    ident("pad", kPadName, kPadProduct);
    out_ << "setup pad phys=\"" << mirrorPhys(Players::kBuiltIn, "") << "\"\n";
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
    // As the daemon: the pad stands (settings applied, players published), then each mirror, in
    // player order, once its device stands. No event node in a replay: "-".
    router_->padReady("", 0);
    std::map<int, const MirrorRec*> byPlayer;
    for (const auto& m : mirrors_) byPlayer[m.second.player] = &m.second;
    for (const auto& p : byPlayer) {
        printMirrorSetup(*p.second);
        router_->addMirror(p.first, p.second->info, p.second->caps, "", 0);
    }
    settle();
    return true;
}

void Replayer::printMirrorSetup(const MirrorRec& m) {
    const std::string dev = "setup p" + std::to_string(m.player);
    out_ << dev << " name=\"" << m.info.name << "\" bus=" << hex(m.info.bus, 2) << " vendor=" << hex(m.info.vendor, 4)
         << " product=" << hex(m.info.product, 4) << " version=" << m.info.version << "\n";
    out_ << dev << " phys=\"" << mirrorPhys(m.player, m.info.phys) << "\"\n";
    out_ << dev << " keys";
    for (uint16_t k : m.caps.keys) out_ << " " << eventCodeName(EV_KEY, k);
    out_ << "\n";
    for (const auto& a : m.caps.abs) {
        out_ << dev << " abs " << eventCodeName(EV_ABS, a.first) << " " << a.second.min << " " << a.second.max
             << " rest=" << restValue(a.first, a.second, m.caps) << "\n";
    }
    if (!m.caps.props.empty()) {
        out_ << dev << " props";
        for (uint16_t p : m.caps.props) out_ << " " << p;
        out_ << "\n";
    }
    const int tag = faceTagForExternal(m.info);  // the router's mirror takes the same
    if (tag != 0) out_ << dev << " msc MSC_SERIAL tag=" << tag << "\n";
    if (!m.caps.ff.empty()) {
        out_ << dev << " ff";
        for (uint16_t f : m.caps.ff) out_ << " " << (f == FF_RUMBLE ? std::string("FF_RUMBLE") : std::to_string(f));
        out_ << " effects=" << (m.caps.ffEffectsMax > 0 ? m.caps.ffEffectsMax : 16) << "\n";
    }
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
        const char* dev = e.dev == Dev::Pad ? "pad" : e.dev == Dev::Keys ? "keys" : "tap";
        out_ << ms << " " << dev << " " << eventTypeName(e.type) << " " << eventCodeName(e.type, e.code)
             << " " << e.value << "\n";
    }
}

void Replayer::printMirror(int64_t ms, int player, const std::vector<OutEvent>& evs) {
    const std::string p = "p" + std::to_string(player);
    for (const OutEvent& e : evs) {
        out_ << ms << " " << (e.dev == Dev::Tap ? p + "-tap" : p) << " " << eventTypeName(e.type) << " "
             << eventCodeName(e.type, e.code) << " " << e.value << "\n";
    }
}

void Replayer::printVib(int64_t ms, const std::vector<VibCommand>& cmds) {
    std::string src = spec_.rumbleSource >= 0 ? spec_.sources[spec_.rumbleSource].id : "-";
    for (const VibCommand& c : cmds) {
        if (c.on) {
            out_ << ms << " vib " << src << " on strong=" << hex(c.strong, 4) << " weak=" << hex(c.weak, 4)
                 << " for=" << c.durationMs << "\n";
        } else {
            out_ << ms << " vib " << src << " off\n";
        }
    }
}

void Replayer::drainRumble(int64_t uptoMs) {
    for (int guard = 0; guard < 10000; ++guard) {
        int64_t d = rumble_.nextDeadlineNs();
        if (d < 0 || d > uptoMs * kMs) return;
        std::vector<VibCommand> cmds;
        rumble_.tick(d, &cmds);
        printVib(d / kMs, cmds);
    }
}

void Replayer::drainChords(int64_t uptoMs) {
    for (int guard = 0; guard < 10000; ++guard) {
        int64_t d = router_ ? router_->nextDeadlineNs() : -1;
        if (d < 0 || d > uptoMs * kMs) return;
        curMs_ = d / kMs;
        router_->tick(d);
        settle();
    }
}

bool Replayer::timed(int64_t ms, const std::vector<std::string>& t, std::string* err) {
    if (t.empty()) {
        *err = "nothing after the time";
        return false;
    }
    if ((t[0] == "intercept" || t[0] == "swap" || t[0] == "game") && t.size() == 2 && (t[1] == "1" || t[1] == "0")) {
        bool on = t[1] == "1";
        out_ << ms << " " << t[0] << " " << (on ? "on" : "off") << "\n";
        // The keys the daemon's store holds them in; any change wakes it, and it applies them all.
        if (t[0] == "intercept") store_[thimsy::padd::kInterceptKey] = on ? "1" : "";
        else if (t[0] == "swap") store_[thimsy::padd::kSwapKey] = on ? "1" : "0";
        else store_[thimsy::padd::kStagePidKey] = on ? "1" : "";
        router_->applySettings(ms * kMs);
        return true;
    }
    if (t[0] == "set" && t.size() == 2 && t[1].find('=') != std::string::npos) {
        size_t eq = t[1].find('=');
        store_[t[1].substr(0, eq)] = t[1].substr(eq + 1);
        router_->applySettings(ms * kMs);
        return true;
    }
    if (t[0] == "sync" && t.size() >= 2) {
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
        auto mi = mirrors_.find(t[1]);
        if (mi != mirrors_.end()) {
            router_->syncMirror(mi->second.player, keys, abs, ms * kMs);
        } else {
            int s = sourceOf(t[1], ms);
            if (s >= 0) router_->syncSource(s, keys, abs, ms * kMs);
        }
        return true;
    }
    if (t[0] == "gone" && t.size() == 2) {
        auto mi = mirrors_.find(t[1]);
        if (mi != mirrors_.end()) {
            int player = mi->second.player;
            router_->removeMirror(player, ms * kMs);
            out_ << ms << " unmirror " << t[1] << " (p" << player << ")\n";
            mirrors_.erase(mi);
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
        if (spec_.rumbleSource < 0) {
            *err = "ff: this pad has no rumble";
            return false;
        }
        std::vector<int64_t> n;
        for (size_t i = 2; i < t.size(); ++i) {
            int64_t v;
            if (!parseInt(t[i], &v)) {
                *err = "ff: bad number '" + t[i] + "'";
                return false;
            }
            n.push_back(v);
        }
        std::vector<VibCommand> cmds;
        int64_t now = ms * kMs;
        int rc = 0;
        if (t[1] == "upload" && (n.size() == 4 || n.size() == 5)) {
            RumbleEffect e;
            e.id = static_cast<int>(n[0]);
            e.strong = static_cast<uint16_t>(n[1]);
            e.weak = static_cast<uint16_t>(n[2]);
            e.lengthMs = static_cast<uint32_t>(n[3]);
            e.delayMs = n.size() == 5 ? static_cast<uint32_t>(n[4]) : 0;
            rc = rumble_.upload(e, now, &cmds);
        } else if (t[1] == "play" && n.size() == 2) {
            rumble_.play(static_cast<int>(n[0]), static_cast<int>(n[1]), now, &cmds);
        } else if (t[1] == "stop" && n.size() == 1) {
            rumble_.play(static_cast<int>(n[0]), 0, now, &cmds);
        } else if (t[1] == "erase" && n.size() == 1) {
            rc = rumble_.erase(static_cast<int>(n[0]), now, &cmds);
        } else if (t[1] == "gain" && n.size() == 1) {
            rumble_.setGain(static_cast<uint16_t>(n[0]), now, &cmds);
        } else {
            *err = "ff: unknown form";
            return false;
        }
        if (rc != 0) out_ << ms << " ff " << t[1] << " " << n[0] << " -> " << rc << "\n";
        printVib(ms, cmds);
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
        auto mi = mirrors_.find(t[0]);
        if (mi != mirrors_.end()) {
            router_->mirrorEvent(mi->second.player, e, ms * kMs);
            if (router_->mirrorNeedsSync(mi->second.player)) out_ << ms << " needs-sync " << t[0] << "\n";
            return true;
        }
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
    drainRumble(INT64_MAX / kMs);
    drainChords(INT64_MAX / kMs);
    return true;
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
