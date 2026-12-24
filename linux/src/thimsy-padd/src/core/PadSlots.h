// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Thimsy OS contributors
//
// gammapad's player-slot rules, for thimsy-padd (player_slots_plan.md sections 5, 7 and 19;
// docs/linux/DECISIONS.md OA-85). Everything below the line that says so is copied word for word from
// Android's frameworks/native/services/gammapad/PadSlots.h (patches/thimsy/0016-frameworks-native.patch),
// whose tests are gammapad's PadSlots_test.cpp: the players.txt grammar, when players 2 to 16 may send
// (decideGate), which devices exist (SlotLifecycle), which of several pads has an axis (axisWins), a controller's key and the nodes that belong to it,
// Nano's commands and the reports back, which events are a command's echo (outputEcho), the Vibrate rule
// and the slots file. padd uses it as it is, so
// Linux decides as Android does. Do not edit it here: change gammapad's and copy the piece again;
// tests/unit/test_padd_slots_parity.py compares the two and names the piece that differs.
//
// What it leaves out is gammapad's own: its device's identity and descriptors, its write-through merger
// (padd's is core/Merger.h), its fixed key set, its built-in pad's detection (device.json names it here).
#pragma once

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace android::padslots {

// ==== copied word for word from gammapad's PadSlots.h (see above) ====

inline constexpr int kMaxPlayers = 16;

inline bool validSlot(int n) { return n >= 1 && n <= kMaxPlayers; }
inline std::string slotName(int n) { return "Thimsy Player " + std::to_string(n); }

// Linux input codes used by the gate (linux/input-event-codes.h values).
namespace key {
inline constexpr int kBack = 158, kHome = 102, kMenu = 139, kMode = 0x13c, kF10 = 68,
                     kDashboard = 204, kHomepage = 172, kF9 = 67, kPower = 116,
                     kVolumeUp = 115, kVolumeDown = 114, kMute = 113, kRecord = 167, kSelect = 0x13a;
}  // namespace key

// §7.5 rule 1: system/function keys only ever come from slot 1. The whole
// set, iterated by T-G7 from this one table: every kFunctionKeys entry
// (TriggerGate.h; KEY_F9 only on the RG Rotate, f9Function), KEY_BACK,
// KEY_HOME, KEY_MENU, KEY_POWER, the volume keys, KEY_RECORD, and (in
// keyPassesGate) every keyboard-routed remap target.
inline bool playerOneOnlyKey(int code, bool f9Function = false) {
    switch (code) {
        case key::kBack: case key::kHome: case key::kMenu: case key::kMode:
        case key::kF10: case key::kDashboard: case key::kHomepage:
        case key::kPower: case key::kVolumeUp: case key::kVolumeDown:
        case key::kMute: case key::kRecord:
            return true;
        case key::kF9:
            return f9Function;
        default: return false;
    }
}

// §15.0 players.txt: "<package> <limit> [standby=<n>] [menu] [# comment]"
// One strict grammar, shared with scripts/check_player_provisioning.py:
// blank and full-comment lines are not rows; a trailing comment starts at a
// '#' that begins a token (whitespace before it), never glued to a token.
// Package/runner: [A-Za-z0-9] then [A-Za-z0-9_.:-]*, no empty dot segment,
// no trailing '.'/'-'/'_'/':' and at most one ':'. Limit: decimal 1..16, no
// sign, no leading zero. Options at most once each; standby is decimal
// 1..limit; menu only with limit 1 and no standby. Anything else is not a
// row (the caller keeps the default limit and logs the line).
struct PlayerLimit { int limit = kMaxPlayers; int standby = 0; bool menu = false; };
inline bool parsePlayersLine(const std::string& line, std::string& pkg, PlayerLimit& out) {
    std::vector<std::string> tok;
    for (size_t i = 0; i < line.size();) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
        if (i >= line.size()) break;
        if (line[i] == '#') break;  // comment to end of line
        size_t j = i;
        while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r') ++j;
        tok.push_back(line.substr(i, j - i));
        i = j;
    }
    if (tok.empty()) return false;
    if (tok.size() < 2) return false;
    const std::string& name = tok[0];
    auto alnum = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    };
    if (!alnum(name[0])) return false;
    int colons = 0;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (alnum(c)) continue;
        if (c == ':' && ++colons == 1 && i + 1 < name.size() && alnum(name[i + 1])) continue;
        if ((c == '.' || c == '_' || c == '-') && i + 1 < name.size() && alnum(name[i + 1])) continue;
        return false;
    }
    auto decimal = [](const std::string& t, int lo, int hi, int* v) {
        if (t.empty() || t.size() > 2 || (t.size() > 1 && t[0] == '0')) return false;
        int n = 0;
        for (char c : t) {
            if (c < '0' || c > '9') return false;
            n = n * 10 + (c - '0');
        }
        if (n < lo || n > hi) return false;
        *v = n;
        return true;
    };
    PlayerLimit r;
    if (!decimal(tok[1], 1, kMaxPlayers, &r.limit)) return false;
    bool seenStandby = false, seenMenu = false;
    for (size_t i = 2; i < tok.size(); ++i) {
        if (tok[i] == "menu") {
            if (seenMenu) return false;
            seenMenu = true;
            r.menu = true;
        } else if (tok[i].rfind("standby=", 0) == 0) {
            if (seenStandby) return false;
            seenStandby = true;
            if (!decimal(tok[i].substr(8), 1, r.limit, &r.standby)) return false;
        } else {
            return false;
        }
    }
    if (r.menu && (r.limit != 1 || seenStandby)) return false;
    pkg = name;
    out = r;
    return true;
}

// ---- §7.5 gate context: menu context, app limit, runner sessions (§8.1) ----
// The players.txt table, by package or runner name.
using PlayersTable = std::map<std::string, PlayerLimit>;

inline PlayerLimit limitFor(const PlayersTable& table, const std::string& pkg) {
    auto it = table.find(pkg);
    return it == table.end() ? PlayerLimit{} : it->second;
}

struct GateInputs {
    std::string fgPkg;        // sys.gammaos.gamepad.fg_pkg ("" = none)
    std::string session;      // Nano's session package/runner ("" = none)
    bool appFocus = false;    // an app/game has the pad (appHasFocus, TriggerGate.h)
    bool overlayTakesPad = false;  // show_overlay (not touch-only) / drop_input / rescue
};

struct GateDecision {
    bool menuContext = true;
    int appLimit = kMaxPlayers;
    int standby = 0;
    bool runner = false;
};

// §7.5 rules 2-3 and §8.1: a Nano runner session is a game (its limit applies,
// slots 2..limit send) unless an overlay takes the pad; a menu package is menu
// context; otherwise an app in front applies its limit and no app is menu.
inline GateDecision decideGate(const PlayersTable& table, const GateInputs& in) {
    GateDecision d;
    d.runner = in.session.rfind("runner:", 0) == 0;
    const PlayerLimit sessionRow = limitFor(table, in.session);
    const PlayerLimit fgRow = limitFor(table, in.fgPkg);
    d.standby = !in.session.empty() ? sessionRow.standby : fgRow.standby;
    if (in.overlayTakesPad) {
        d.menuContext = true;
        d.appLimit = 1;
        return d;
    }
    if (d.runner) {
        d.menuContext = false;
        d.appLimit = sessionRow.limit;
        return d;
    }
    if (fgRow.menu) {
        d.menuContext = true;
        d.appLimit = 1;
        return d;
    }
    if (in.appFocus) {
        d.menuContext = false;
        // The app in front decides, not a Nano session that is still the
        // earlier game's (Nano or ES-DE started another app meanwhile). Only
        // with no package published for the front app does the session's
        // limit stand in for it.
        d.appLimit = !in.fgPkg.empty() ? fgRow.limit
                                       : !in.session.empty() ? sessionRow.limit : fgRow.limit;
        return d;
    }
    d.menuContext = true;
    d.appLimit = 1;
    return d;
}

// ---- §7.9 slot lifecycle: live / idle (session) / standby / gone ----
enum class SlotLife { Gone, Live, Idle, Standby };

inline const char* slotLifeName(SlotLife life) {
    switch (life) {
        case SlotLife::Live: return "live";
        case SlotLife::Idle: return "idle";
        case SlotLife::Standby: return "standby";
        case SlotLife::Gone: return "gone";
    }
    return "gone";
}

// Which slot devices exist. Slot 1 always exists while gammapad runs (§7.9).
// A slot with a member is live; emptied during a session it stays idle until
// the session ends; standby slots (Joey64) exist for the session's app.
// Starting a session for another package ends the old one first (its idle and
// standby slots go); the same package continues it (T-G1/T-G2).
class SlotLifecycle {
  public:
    SlotLifecycle() { mLife[1] = SlotLife::Live; }

    SlotLife life(int n) const { return validSlot(n) ? mLife[n] : SlotLife::Gone; }
    bool exists(int n) const { return life(n) != SlotLife::Gone; }
    const std::string& session() const { return mSession; }
    bool inSession() const { return !mSession.empty(); }

    // Members of live slots only: standby slots are not players (T-G2).
    int livePlayers() const {
        int count = 0;
        for (int n = 1; n <= kMaxPlayers; ++n)
            if (mLife[n] == SlotLife::Live) ++count;
        return count;
    }

    void join(int n) {
        if (validSlot(n)) mLife[n] = SlotLife::Live;
    }
    // The slot's last member left (membersLeft == 0).
    void part(int n, int membersLeft) {
        if (!validSlot(n) || membersLeft > 0) return;
        if (n == 1) { mLife[n] = SlotLife::Live; return; }  // never empty (§5.10)
        if (n <= mStandby) { mLife[n] = SlotLife::Standby; return; }
        mLife[n] = inSession() ? SlotLife::Idle : SlotLife::Gone;
    }
    // A session starts for pkg (standby slots 1..standby). Returns the slots
    // whose existence changed, so the caller creates/destroys devices.
    std::vector<int> startSession(const std::string& pkg, int standby) {
        std::vector<int> changed;
        if (pkg.empty()) return endSession();
        if (pkg == mSession && standby == mStandby) return changed;
        if (!mSession.empty() && pkg != mSession) changed = endSession();
        mSession = pkg;
        mStandby = standby;
        for (int n = 1; n <= kMaxPlayers; ++n) {
            if (n <= standby && mLife[n] == SlotLife::Gone) {
                mLife[n] = SlotLife::Standby;
                changed.push_back(n);
            } else if (n > standby && mLife[n] == SlotLife::Standby) {
                mLife[n] = SlotLife::Gone;
                changed.push_back(n);
            }
        }
        return changed;
    }
    std::vector<int> endSession() {
        std::vector<int> changed;
        mSession.clear();
        mStandby = 0;
        for (int n = 2; n <= kMaxPlayers; ++n) {
            if (mLife[n] == SlotLife::Idle || mLife[n] == SlotLife::Standby) {
                mLife[n] = SlotLife::Gone;
                changed.push_back(n);
            }
        }
        return changed;
    }

  private:
    SlotLife mLife[kMaxPlayers + 1] = {};
    std::string mSession;
    int mStandby = 0;
};

// §7.4 axes: where several members drive one axis, the one that moved it last wins, among those off their
// rest while there is one. An axis has moved once it is more than 1/16 of its travel from where it last
// counted: sticks do not rest at exactly 0 and they tremble, so a controller lying on the table would
// otherwise take the stick from the one being played, with every event it sends.
inline constexpr int kAxisMovePart = 16;
inline bool axisPast(int value, int from, int travel) {
    return std::abs(value - from) > travel / kAxisMovePart;
}
// Whether a member with `value`, which moved at `moved` (0: never), goes before the best one so far.
inline bool axisWins(int value, uint64_t moved, int bestValue, uint64_t bestMoved, int travel) {
    const bool off = axisPast(value, 0, travel);
    if (off != axisPast(bestValue, 0, travel)) return off;
    if (moved != bestMoved) return moved > bestMoved;
    return value != 0;
}

// ---- §5.4 controller key and §5.9 companion matching ----
inline std::string usbPathPrefix(const std::string& phys) {
    const size_t pos = phys.rfind("/input");
    return pos == std::string::npos ? phys : phys.substr(0, pos);
}
// Two nodes of one USB device (or, off USB, with the same phys).
inline bool samePath(const std::string& a, const std::string& b) {
    return !a.empty() && usbPathPrefix(a) == usbPathPrefix(b);
}
inline std::string controllerKey(const std::string& uniq, uint16_t vid, uint16_t pid,
                                 const std::string& name, const std::string& phys) {
    if (!uniq.empty()) return uniq;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04x:%04x:", vid, pid);
    return std::string(buf) + name + ":" + usbPathPrefix(phys);
}

// Several pads behind one USB device (an Xbox 360 wireless receiver, a two-pad adapter) are controllers of
// their own, but with no uniq their controller keys are all equal: the same vid:pid, name and USB path (xpad
// even writes "/input0" on every interface). So a full pad node with no uniq adds its place to the key. A USB
// uniq is the serial the maker put in, and two pads may carry the same one: there the place is added only
// while another pad has the plain uniq, so a pad keeps its key on its cable, on Bluetooth and in any port.

// A node a player can hold on its own: gamepad buttons and a stick or a hat. Anything less (a user-selected
// key-only node) belongs to the pad with the same controller key.
inline bool isFullPadNode(bool padButtons, const std::set<int>& axes) {
    return padButtons && (axes.count(0x00) != 0 || axes.count(0x10) != 0);   // ABS_X, ABS_HAT0X
}
// The USB interface the node EVENT_NAME ("event12") belongs to, from sysfs: the input device's parent is the
// interface itself (xpad), or the HID device whose parent it is. -1 when it is not on USB or sysfs says nothing.
inline int usbInterfaceNumber(const std::string& eventName, const std::string& sysClassInput = "/sys/class/input") {
    if (eventName.empty() || eventName.find('/') != std::string::npos) return -1;
    for (const char* file : {"/device/device/bInterfaceNumber", "/device/device/../bInterfaceNumber"}) {
        const int fd = open((sysClassInput + "/" + eventName + file).c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        char buf[8] = {};
        const ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        char* end = nullptr;
        const long number = n > 0 ? std::strtol(buf, &end, 16) : -1;   // "%02x\n"
        if (end != nullptr && end != buf && number >= 0 && number <= 0xff) return static_cast<int>(number);
    }
    return -1;
}
// The members a node may belong to: those with its controller key.
struct MemberNodes {
    int id = 0;
    std::string key;       // the member's own key: the controller key, with the pad's place when it has one
    bool fullPad = false;  // it has a full pad node
    bool livePad = false;  // ... that is still connected (a pad that re-enumerates leaves a dead one for a moment);
                           // for a node with a uniq: connected on the node's own bus
    bool samePath = false; // a node of it is on the USB device of the node to place
};
struct NodePlace {
    int id = 0;        // the member the node joins; 0: a new one
    std::string key;   // the key of a new member, or of a joined one that had no pad yet
};
// Which member a node joins. BASE is its controller key, MEMBERS those with the same one. A full pad (FULL_PAD:
// isFullPadNode, external, and on USB or with no uniq) never joins another live one: it is told apart by its USB
// interface, which is the same at every connect, so its number is remembered for the same pad, and by its order
// ("#2") only among pads of one interface. Interface 0, which an ordinary pad is on, adds nothing. BY_UNIQ: BASE
// is a uniq, and the first pad with it has it as its key whatever its interface. Any other node joins the pad on
// its interface, else one on its USB device, else the first member there is.
inline NodePlace placeNode(const std::vector<MemberNodes>& members, const std::string& base, int usbInterface,
                           bool fullPad, bool byUniq = false) {
    auto byKey = [&members](const std::string& key) -> const MemberNodes* {
        for (const MemberNodes& m : members)
            if (m.key == key) return &m;
        return nullptr;
    };
    const std::string own = usbInterface > 0 ? base + ":if" + std::to_string(usbInterface) : base;
    if (!fullPad) {
        const MemberNodes* m = byKey(own);
        if (!m || !m->samePath) {
            for (const MemberNodes& on : members) {
                if (!on.samePath) continue;
                m = &on;
                break;
            }
        }
        if (!m && !members.empty()) m = &members.front();
        return m ? NodePlace{m->id, m->key} : NodePlace{0, base};
    }
    std::string key = byUniq ? base : own;
    const MemberNodes* same = byKey(key);
    if (byUniq && same && same->livePad) {
        key = own;
        same = byKey(key);
    }
    for (int n = 2; same && same->livePad; ++n) {
        key = own + "#" + std::to_string(n);
        same = byKey(key);
    }
    if (same) return {same->id, key};
    for (const MemberNodes& m : members)
        if (!m.fullPad) return {m.id, key};   // a key-only node was here first: the pad is its controller
    return {0, key};
}
// A companion node of a member: same vid:pid and same uniq (or, with no uniq,
// same USB path prefix) as one of the member's pad nodes (§5.9).
inline bool isCompanionNode(uint16_t vid, uint16_t pid, const std::string& uniq,
                            const std::string& phys, uint16_t memberVid, uint16_t memberPid,
                            const std::string& memberUniq, const std::string& memberPhys) {
    if (vid != memberVid || pid != memberPid) return false;
    if (!uniq.empty() || !memberUniq.empty()) return uniq == memberUniq;
    return !phys.empty() && usbPathPrefix(phys) == usbPathPrefix(memberPhys);
}
// Companion nodes are grabbed while the member is not player 1 (§5.9).
inline bool companionGrabbed(int slot) { return slot != 1; }

// ---- §7.8 commands: seq handling and parsing (T-G19/T-G21/T-G24) ----
// A command property is acted on once per new seq; the value already there
// when gammapad starts is an earlier run's and is never acted on.
class SeqTracker {
  public:
    void initFrom(const std::string& value) {
        int64_t seq = 0;
        if (parseSeq(value, &seq)) mLast = seq;
        mInit = true;
    }
    bool accept(const std::string& value, int64_t* seqOut) {
        int64_t seq = 0;
        if (!parseSeq(value, &seq)) return false;
        if (!mInit) { initFrom(value); return false; }
        if (seq == mLast) return false;
        mLast = seq;
        if (seqOut) *seqOut = seq;
        return true;
    }
    // The seq at the start of a command value: decimal digits, then the end
    // of the string or a space or ';'. Anything else ("12abc", a sign, a
    // value that would overflow) is not a seq.
    static bool parseSeq(const std::string& value, int64_t* seq) {
        if (value.empty() || value[0] < '0' || value[0] > '9') return false;
        int64_t n = 0;
        size_t i = 0;
        for (; i < value.size() && value[i] >= '0' && value[i] <= '9'; ++i) {
            if (n > (INT64_MAX - 9) / 10) return false;
            n = n * 10 + (value[i] - '0');
        }
        if (i < value.size() && value[i] != ' ' && value[i] != ';') return false;
        *seq = n;
        return true;
    }

  private:
    int64_t mLast = 0;
    bool mInit = false;
};

inline std::vector<std::string> splitSpaces(const std::string& value) {
    std::vector<std::string> out;
    for (size_t i = 0; i < value.size();) {
        while (i < value.size() && value[i] == ' ') ++i;
        if (i >= value.size()) break;
        size_t j = i;
        while (j < value.size() && value[j] != ' ') ++j;
        out.push_back(value.substr(i, j - i));
        i = j;
    }
    return out;
}
inline bool parseIntToken(const std::string& tok, int* out) {
    if (tok.empty()) return false;
    size_t i = tok[0] == '-' ? 1 : 0;
    if (i >= tok.size()) return false;
    int n = 0;
    for (; i < tok.size(); ++i) {
        if (tok[i] < '0' || tok[i] > '9') return false;
        if (n > (INT32_MAX - 9) / 10) return false;
        n = n * 10 + (tok[i] - '0');
    }
    *out = tok[0] == '-' ? -n : n;
    return true;
}
// assign: "<seq> <member id> <player 0..16>" (0 = Automatic, §5.5).
inline bool parseAssign(const std::string& value, int* memberId, int* player) {
    const auto tok = splitSpaces(value);
    return tok.size() == 3 && parseIntToken(tok[1], memberId) &&
           parseIntToken(tok[2], player) && *player >= 0 && *player <= kMaxPlayers;
}
// vibrate: "<seq> <member id>" (§7.7).
inline bool parseVibrate(const std::string& value, int* memberId) {
    const auto tok = splitSpaces(value);
    return tok.size() == 2 && parseIntToken(tok[1], memberId);
}
// identify: "<seq> on|off" (§10.4).
inline bool parseIdentify(const std::string& value, bool* on) {
    const auto tok = splitSpaces(value);
    if (tok.size() != 2) return false;
    if (tok[1] == "on") { *on = true; return true; }
    if (tok[1] == "off") { *on = false; return true; }
    return false;
}
// session: "<seq>;<package or runner>", "<seq>;" at a runner's end (§7.8).
inline bool parseSession(const std::string& value, int64_t* seq, std::string* pkg) {
    const size_t semi = value.find(';');
    if (semi == std::string::npos) return false;
    if (!SeqTracker::parseSeq(value.substr(0, semi), seq)) return false;
    *pkg = value.substr(semi + 1);
    // A package or runner name: no spaces or controls, so it can never
    // break the slots file or the players.txt lookup it feeds.
    for (char c : *pkg)
        if ((unsigned char)c <= ' ' || c == ';') return false;
    return true;
}

// ---- §10.4 identify: counted presses and the pressed report (T-G11) ----
namespace ev {
inline constexpr int kSyn = 0, kKey = 1, kAbs = 3;
inline constexpr int kHat0x = 0x10, kHat0y = 0x11, kGas = 0x09, kBrake = 0x0a;
}  // namespace ev

// A counted press, classified on the normalised code before ABXY Swap and
// remaps: face, shoulder, trigger keys, Start, Select (a View sent as
// KEY_BACK counts as Select), stick click, Guide, D-pad buttons. Never the
// function/volume/power keys, never stick movement.
inline bool countedKeyPress(int code, int value) {
    if (value != 1) return false;  // releases and autorepeat never count
    if (code == key::kBack) return true;  // View as KEY_BACK (§7.5)
    if (code >= 0x130 && code <= 0x13e) return true;   // BTN_GAMEPAD..BTN_THUMBR
    if (code >= 0x220 && code <= 0x223) return true;   // BTN_DPAD_*
    return false;
}
// D-pad hat direction 0..8 (0 = centre); a new non-centre direction counts.
inline int hatDirection(int x, int y) {
    const int sx = (x > 0) - (x < 0);
    const int sy = (y > 0) - (y < 0);
    return (sy + 1) * 3 + (sx + 1);  // 4 = centre
}
inline bool countedHat(int prevDir, int newDir) {
    return newDir != 4 && newDir != prevDir;
}
// Analog trigger crossing, on the 0..32767 scale (TriggerThreshold.h:
// press >= 16384, release < 12288), counted once per pull.
inline bool triggerCrossed(bool* held, int value) {
    if (value < 0) value = 0;
    if (value > 32767) value = 32767;
    const bool now = *held ? value >= 12288 : value >= 16384;
    const bool crossed = now && !*held;
    *held = now;
    return crossed;
}

// pressed reports: at most one write per 250 ms per member; the value lists
// the member first, then every other member reported in the last 250 ms,
// newest first, within the 91-byte property limit (§7.8).
class PressReporter {
  public:
    // Returns the property value to write, or "" when rate-limited.
    std::string report(int memberId, int64_t nowMs) {
        const auto it = mLast.find(memberId);
        if (it != mLast.end() && nowMs - it->second < 250) return "";
        mLast[memberId] = nowMs;
        mRecent.erase(std::remove_if(mRecent.begin(), mRecent.end(),
                                     [&](const auto& r) {
                                         return r.first == memberId || nowMs - r.second > 250;
                                     }),
                      mRecent.end());
        mRecent.insert(mRecent.begin(), {memberId, nowMs});
        std::string value = std::to_string(++mSeq);
        for (const auto& r : mRecent) {
            const std::string next = value + " " + std::to_string(r.first);
            if (next.size() > 91) break;
            value = next;
        }
        return value;
    }

  private:
    std::map<int, int64_t> mLast;
    std::vector<std::pair<int, int64_t>> mRecent;  // newest first
    int64_t mSeq = 0;
};

// What the pad is told, not what it says: a vibration or light command written to a node comes back on
// it as an event (seen on the Cube's kernel 5.4). Passed on to the slot's device, a vibration went
// uinput -> gammapad -> the pad and round again: the pad vibrated without end (test 57, player 2).
inline bool outputEcho(int type) {
    return type == 0x15 || type == 0x17 ||   // EV_FF, EV_FF_STATUS
           type == 0x11 || type == 0x12;     // EV_LED, EV_SND
}

// ---- §7.7 Vibrate decision (T-G22..T-G25) ----
inline constexpr int kVibrateEffectKey = -2;
inline constexpr int kVibrateMagnitude = 0xB333;  // 70%
inline constexpr int kVibrateLengthMs = 400;
inline constexpr int64_t kVibrateRateMs = 1000;

// The answer for a vibrate request, before playing: "ok" plays, the rest are
// written to vibrated as they are. Identify off is handled by the caller
// (ignored, no answer, T-G24).
inline const char* vibrateDecision(bool memberKnown, bool hasMotor, int64_t lastVibrateMs,
                                   int64_t nowMs) {
    if (!memberKnown) return "gone";
    if (!hasMotor) return "nomotor";
    if (lastVibrateMs > 0 && nowMs - lastVibrateMs < kVibrateRateMs) return "busy";
    return "ok";
}

// ---- §7.8 the slots file ----
inline std::string percentEncodeUniq(const std::string& uniq) {
    if (uniq.empty()) return "-";
    if (uniq == "-") return "%2D";  // "-" alone means empty on the wire
    std::string out;
    for (unsigned char c : uniq) {
        const bool keep = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                          (c >= 'a' && c <= 'z') || c == ':' || c == '.' || c == '_' || c == '-';
        if (keep) {
            out += static_cast<char>(c);
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}
inline std::string percentDecodeUniq(const std::string& token) {
    if (token == "-") return "";
    std::string out;
    for (size_t i = 0; i < token.size(); ++i) {
        if (token[i] == '%' && i + 2 < token.size()) {
            auto hex = [](char c) {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                return -1;
            };
            const int hi = hex(token[i + 1]), lo = hex(token[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out += static_cast<char>(hi * 16 + lo);
                i += 2;
                continue;
            }
        }
        out += token[i];
    }
    return out;
}

struct SlotPadLine {
    int memberId = -1;
    int player = 0;  // 0 = waiting
    bool builtIn = false;
    bool manual = false;
    bool waiting = false;
    bool rumble = false;
    uint16_t vid = 0, pid = 0, version = 0;
    std::string uniq;
    std::string name;
    std::string key;  // controller key, on its own `padkey` line; "" for the built-in pad
};
struct SlotSeenLine {
    int player = 0;
    bool manual = false;
    std::string key;  // controller key, to end of line
};
// The slots file's format version, written as its second line ("format 1"). A change that an older reader
// would misread (a `pad` line's positional fields, a line it must not skip) raises it; new per-controller
// data that old readers may skip goes on lines of its own (unknown lines are skipped by every reader) and
// does not. A reader refuses a file with a higher number than it knows (parseSlotsFile returns false; Nano's
// parser reads it as not ok), a file with no `format` line is format 1 (the first writers).
inline constexpr int kSlotsFormat = 1;

struct SlotsFile {
    std::string bootId;
    int format = kSlotsFormat;
    int64_t sessionSeq = 0;
    bool merge = true;
    std::map<int, SlotLife> slots;
    std::vector<SlotPadLine> pads;
    std::vector<SlotSeenLine> seen;
};

// A field that goes on one slots-file line: a device name (or a seen key)
// with a newline in it must not break or spoof lines.
inline std::string slotsLineField(const std::string& s) {
    std::string out = s;
    for (char& c : out)
        if (c == '\n' || c == '\r') c = ' ';
    return out;
}

inline std::string formatSlotsFile(const SlotsFile& f) {
    std::string out = "boot " + slotsLineField(f.bootId) + "\n";
    out += "format " + std::to_string(kSlotsFormat) + "\n";
    out += "session " + std::to_string(f.sessionSeq) + "\n";
    out += std::string("merge ") + (f.merge ? "1\n" : "0\n");
    for (const auto& [n, life] : f.slots)
        if (life != SlotLife::Gone)
            out += "slot " + std::to_string(n) + " " + slotLifeName(life) + "\n";
    for (const auto& p : f.pads) {
        char id[32];
        std::snprintf(id, sizeof(id), "%04x:%04x:%04x", p.vid, p.pid, p.version);
        out += "pad " + std::to_string(p.memberId) + " " + std::to_string(p.player) + " " +
               (p.builtIn ? "builtin" : "ext") + " " +
               (p.waiting ? "waiting" : p.manual ? "manual" : "auto") + " " +
               (p.rumble ? "rumble" : "norumble") + " " + id + " " +
               percentEncodeUniq(p.uniq) + " " + slotsLineField(p.name) + "\n";
        // A line of its own, which older readers skip: it tells identical pads apart (§5.8).
        if (!p.key.empty())
            out += "padkey " + std::to_string(p.memberId) + " " + slotsLineField(p.key) + "\n";
    }
    for (const auto& s : f.seen)
        out += "seen " + std::to_string(s.player) + " " + (s.manual ? "manual" : "auto") +
               " " + slotsLineField(s.key) + "\n";
    return out;
}

inline bool parseSlotsFile(const std::string& text, SlotsFile& out) {
    out = SlotsFile{};
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        if (line.empty()) continue;
        const auto tok = splitSpaces(line);
        if (tok.empty()) continue;
        if (tok[0] == "boot" && tok.size() >= 2) {
            out.bootId = line.substr(5);   // sanitized ids may hold spaces
        } else if (tok[0] == "format" && tok.size() == 2) {
            int version = 0;
            if (parseIntToken(tok[1], &version)) out.format = version;
            else out.format = kSlotsFormat + 1;   // not a version this reader knows: not trusted
        } else if (tok[0] == "session" && tok.size() == 2) {
            SeqTracker::parseSeq(tok[1], &out.sessionSeq);
        } else if (tok[0] == "merge" && tok.size() == 2) {
            out.merge = tok[1] == "1";
        } else if (tok[0] == "slot" && tok.size() == 3) {
            int n = 0;
            if (!parseIntToken(tok[1], &n) || !validSlot(n)) continue;
            if (tok[2] == "live") out.slots[n] = SlotLife::Live;
            else if (tok[2] == "idle") out.slots[n] = SlotLife::Idle;
            else if (tok[2] == "standby") out.slots[n] = SlotLife::Standby;
            // An unknown life word is skipped, never guessed as standby.
        } else if (tok[0] == "pad" && tok.size() >= 8) {
            SlotPadLine p;
            if (!parseIntToken(tok[1], &p.memberId) || p.memberId < 0 ||
                !parseIntToken(tok[2], &p.player) || p.player < 0 ||
                p.player > kMaxPlayers)
                continue;
            if (tok[3] == "builtin") p.builtIn = true;
            else if (tok[3] != "ext") continue;
            if (tok[4] == "manual") p.manual = true;
            else if (tok[4] == "waiting") p.waiting = true;
            else if (tok[4] != "auto") continue;
            if (tok[5] == "rumble") p.rumble = true;
            else if (tok[5] != "norumble") continue;
            unsigned vid = 0, pid = 0, ver = 0;
            if (tok[6].size() != 14 || tok[6][4] != ':' || tok[6][9] != ':' ||
                std::sscanf(tok[6].c_str(), "%4x:%4x:%4x", &vid, &pid, &ver) != 3)
                continue;
            p.vid = static_cast<uint16_t>(vid);
            p.pid = static_cast<uint16_t>(pid);
            p.version = static_cast<uint16_t>(ver);
            p.uniq = percentDecodeUniq(tok[7]);
            // The name is the rest of the line after the uniq token.
            size_t at = 0;
            for (int t = 0; t < 8; ++t) {
                at = line.find(tok[t], at);
                if (at == std::string::npos) break;
                at += tok[t].size();
            }
            if (at != std::string::npos && at < line.size() && line[at] == ' ')
                p.name = line.substr(at + 1);
            out.pads.push_back(std::move(p));
        } else if (tok[0] == "padkey" && tok.size() >= 3) {
            int id = 0;
            if (!parseIntToken(tok[1], &id)) continue;
            size_t at = line.find(tok[1], tok[0].size());
            at = at == std::string::npos ? line.size() : at + tok[1].size();
            if (at >= line.size() || line[at] != ' ') continue;
            for (auto& p : out.pads)
                if (p.memberId == id) p.key = line.substr(at + 1);
        } else if (tok[0] == "seen" && tok.size() >= 3) {
            SlotSeenLine s;
            if (!parseIntToken(tok[1], &s.player) || !validSlot(s.player)) continue;
            if (tok[2] == "manual") s.manual = true;
            else if (tok[2] != "auto") continue;
            size_t at = line.find(tok[2]);
            at = at == std::string::npos ? line.size() : at + tok[2].size();
            if (at < line.size() && line[at] == ' ') s.key = line.substr(at + 1);
            if (!s.key.empty()) out.seen.push_back(std::move(s));
        }
    }
    return !out.bootId.empty() && out.format <= kSlotsFormat;
}

// §5.8 restart restore: the member id the slots file had for this controller, or 0. The controller key
// (which holds the USB path) first, so identical pads keep their own lines whatever order they are read
// in; then uniq, or vid/pid/name for a pad that moved. `taken(id)`: the line is already a member's.
template <typename Taken>
inline int restoredMemberId(const std::vector<SlotPadLine>& pads, const std::string& key,
                            const std::string& uniq, uint16_t vid, uint16_t pid,
                            const std::string& name, Taken taken) {
    const std::string wanted = slotsLineField(key);
    for (const auto& pad : pads)
        if (!pad.builtIn && !taken(pad.memberId) && !pad.key.empty() && pad.key == wanted)
            return pad.memberId;
    for (const auto& pad : pads) {
        if (pad.builtIn || taken(pad.memberId)) continue;
        const bool same = !pad.uniq.empty() ? pad.uniq == uniq
                                            : (pad.vid == vid && pad.pid == pid && pad.name == name);
        if (same) return pad.memberId;
    }
    return 0;
}

// ---- the slots file on disk: atomic replace, and a read that is not fooled ----
// /data/misc/gammapad is 0755 system (gammapad.rc) since padmerge56 but was 0777 before, until the
// next boot applies the new mode, so another process may be able to plant the temporary name as a
// symlink or swap the file itself; neither is trusted.

// Writes `text` to `path` as a whole file or not at all: a fresh temporary
// next to it (a planted name is removed first and never followed or reused),
// written in full and checked, then renamed over `path`.
inline bool atomicWriteFile(const std::string& path, const std::string& text,
                            mode_t mode = 0644) {
    const std::string tmp = path + ".tmp";
    ::unlink(tmp.c_str());
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
    if (fd < 0) return false;
    bool ok = ::fchmod(fd, mode) == 0;  // whatever the umask said
    for (size_t off = 0; ok && off < text.size();) {
        const ssize_t n = ::write(fd, text.data() + off, text.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
        } else {
            off += static_cast<size_t>(n);
        }
    }
    if (::close(fd) != 0) ok = false;
    if (ok && ::rename(tmp.c_str(), path.c_str()) != 0) ok = false;
    if (!ok) ::unlink(tmp.c_str());
    return ok;
}

// Reads a file only if it is ours: a regular file (no symlink followed),
// owned by this process's user, writable by nobody else, at most maxBytes.
// Anything else is refused, so a forged slots file cannot move players.
inline bool readTrustedFile(const std::string& path, size_t maxBytes, std::string* out) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st = {};
    bool ok = ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == ::geteuid() &&
              (st.st_mode & (S_IWGRP | S_IWOTH)) == 0 &&
              static_cast<size_t>(st.st_size) <= maxBytes;
    std::string text;
    char buf[4096];
    while (ok) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
        } else if (n == 0) {
            break;
        } else {
            text.append(buf, static_cast<size_t>(n));
            if (text.size() > maxBytes) ok = false;
        }
    }
    ::close(fd);
    if (ok) *out = std::move(text);
    return ok;
}

}  // namespace android::padslots
