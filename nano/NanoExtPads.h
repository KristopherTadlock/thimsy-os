// External Controllers: the shared screen's rows, picker, Left/Right settle,
// row lights and the gammapad command/answer formats (player_slots_plan.md
// section 10, owner56-1 req 11/12/13). Header only and plain C++, so the
// Android screen (NanoMenuPS3Menu.cpp) and the host tests share one rule;
// the Linux screen takes the same header when phase 10 lands. Every user
// string below goes through the caller's trDyn() (section 10.3, T-N28):
// buildRows/buildPicker take it as `tr`.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoSlots.h"   // the one slots-file parser (section 7.8)

namespace android {
namespace extpads {

// GsScreenKind values (NanoMenu.h): after EXT_DISPLAY = 33.
inline constexpr int kExtPadsKind = 34;     // EXT_PADS: the controller list
inline constexpr int kExtPadPickKind = 35;  // EXT_PAD_PICK: Player Number
inline constexpr int kMaxPlayers = nanoslots::kMaxPlayers;
inline constexpr int64_t kLightMs = 1000;   // a row light's life (req 12)
inline constexpr int64_t kLightFadeMs = 250;
inline constexpr int64_t kSettleMs = 700;   // Left/Right settle (section 10.5)

// One connected controller, as gammapad's slots file lists it (section 7.8).
// The shared interface's ExternalPad (linux-next NanoPlatform.h) grows
// canVibrate the same way; on Android list() reads the `rumble` field.
struct Pad {
    int id = -1;          // member id; never reused while gammapad runs
    std::string name;     // as its driver reports it ("" = not said)
    int player = 0;       // 1..16; 0 = waiting (section 5.7)
    bool builtIn = false; // the handheld's own controls: always player 1
    bool manual = false;  // its number was set by hand (kept until restart)
    bool canVibrate = false;  // it has a motor (`rumble` in the slots file)
    int order = 0;        // connection order, for shared rows and name suffixes
    bool operator==(const Pad& o) const {
        return id == o.id && name == o.name && player == o.player &&
               builtIn == o.builtIn && manual == o.manual &&
               canVibrate == o.canVibrate && order == o.order;
    }
    bool operator!=(const Pad& o) const { return !(*this == o); }
};

struct SlotsFile {
    bool ok = false;      // the file was there and read
    bool merge = true;    // its `merge` line
    std::vector<Pad> pads;  // connected only; `seen` lines are not listed
};

// gammapad's slots file (section 7.8), parsed by nanoslots::parseSlots --
// the one parser every Nano reader shares, so the screen cannot disagree
// with the runners/button map about a pad line. Only connected controllers
// are listed; `seen` lines are not (T-N37). The built-in row is forced to
// player 1 with no Vibrate (req 13), whatever the line says.
//
// `currentBoot` is this boot's id (/proc/sys/kernel/random/boot_id, trimmed): the file lives in /data and
// outlives a reboot, and gammapad leaves it as it was when it stops, so a file whose `boot` line names
// another boot is last boot's list, not a live one (NM-3/X2): it reads as not ok and the screen shows its
// "no controllers" note. gammapad trusts the file on the same test (GamepadManager's restart restore).
// Empty = the boot id could not be read: nothing can be proven stale, so the file is taken as it is.
inline SlotsFile parseSlots(const std::string& text, const std::string& currentBoot = std::string()) {
    const nanoslots::Slots parsed = nanoslots::parseSlots(text);
    SlotsFile out;
    out.ok = parsed.ok && (currentBoot.empty() || parsed.boot == currentBoot);
    if (!out.ok) return out;   // no boot line, or another boot's file: nothing of it is shown
    out.merge = parsed.merge;
    int order = 0;
    for (const nanoslots::Member& m : parsed.members) {
        Pad pad;
        pad.id = m.id;
        pad.name = m.name;
        pad.player = m.player;
        pad.builtIn = m.builtin;
        pad.manual = m.manual;
        pad.canVibrate = m.rumble;
        pad.order = order++;
        if (pad.builtIn) {
            pad.player = 1;
            pad.manual = false;
            pad.canVibrate = false;
        }
        out.pads.push_back(pad);
    }
    return out;
}

using Tr = std::function<std::string(const char*)>;
inline std::string identityTr(const char* s) { return s; }

// Section 10.3's strings, for the translation catalogues (T-N28). The
// composed descriptions are built from these pieces, never whole.
inline constexpr const char* kStrings[] = {
    "External Controllers",
    "Player Number",
    "Merge Controllers",
    "On: the first controller you connect plays as player 1 together with the built-in controls, and later ones are players 2 and up. Off: the built-in controls are player 1 alone and the first controller you connect is player 2.",
    "Built-in controls",
    "The handheld's own controls. They are always player 1 and can't be given another player. Pressing them lights this row.",
    "Player %d",
    "Waiting",
    "Choose this controller's player with A, or change it with Left and Right. Two controllers can share a player.",
    "No vibration motor. Choose this controller's player with A, or change it with Left and Right. Two controllers can share a player.",
    "A new controller takes the lowest free player; a controller that reconnects gets its old player back if it is free.",
    "You chose this player. It is kept until the handheld restarts, even if this controller disconnects or the handheld sleeps, and it comes back to it even if another controller has it then.",
    "Waiting for a free player. You can give it a player now.",
    "Vibrate makes this controller buzz, so you can tell which one it is. A button pressed on any controller lights its row.",
    "To find it, press a button on it: its row lights up.",
    "Shares player %1$d with %2$s.",
    "Vibrate",
    "No vibration motor",
    "This controller didn't vibrate.",
    "This controller is no longer connected.",
    "Automatic",
    "The lowest free player now. If this controller disconnects and comes back, it gets its old player back only if that player is free.",
    "This controller",
    "%d controllers",
    "Plays together with the built-in controls, and can use the menus and hotkeys.",
    "All 16 players are taken. This controller waits for a free player.",
    "No external controllers connected",
    "Needs Controller Enable (Settings > Gamepad Settings).",
    "Controller",
    "With Controller Enable on, games get every controller's face buttons by position: the bottom button is A, as on an Xbox controller. ABXY Swap swaps A with B and X with Y for player 1 only: the built-in controls and any controller playing as player 1. The menus still take the printed A to confirm.",
    // Gamepad Settings > Controllers > Controller Enable (plan section 14, NM-10).
    "Off: controllers are passed to apps as they are. No players and no Merge; apps number controllers in the order they see them.",
};

// "Player %d" with the number in: substitute, never printf the translated
// string (a malformed catalogue entry must not become a format string).
inline std::string fmt1(const std::string& f, int v) {
    std::string out = f;
    const std::string num = std::to_string(v);
    for (const char* token : {"%1$d", "%d"}) {
        const size_t at = out.find(token);
        if (at != std::string::npos) {
            out.replace(at, std::string(token).size(), num);
            return out;
        }
    }
    return out;
}
inline std::string fmtShares(const std::string& f, int player, const std::string& others) {
    std::string out = fmt1(f, player);
    const size_t at = out.find("%2$s");
    if (at != std::string::npos) out.replace(at, 4, others);
    else {
        const size_t at2 = out.find("%s");
        if (at2 != std::string::npos) out.replace(at2, 2, others);
    }
    return out;
}

// Display names with same-name suffixes in connection order (section 10.2):
// the second "Xbox Wireless Controller" is "Xbox Wireless Controller (2)".
// Built-in pads are not named here (their row is "Built-in controls").
inline std::map<int, std::string> displayNames(const std::vector<Pad>& pads, const Tr& tr) {
    std::vector<const Pad*> ext;
    for (const Pad& p : pads) if (!p.builtIn) ext.push_back(&p);
    std::stable_sort(ext.begin(), ext.end(),
                     [](const Pad* a, const Pad* b) { return a->order < b->order; });
    std::map<std::string, int> seen;
    std::map<int, std::string> out;
    for (const Pad* p : ext) {
        std::string base = p->name.empty() ? tr("Controller") : p->name;
        int n = ++seen[base];
        out[p->id] = n == 1 ? base : base + " (" + std::to_string(n) + ")";
    }
    return out;
}

enum class RowKind { Merge, BuiltIn, Controller, Note };
struct Row {
    RowKind kind = RowKind::Note;
    int id = -1;              // member id (Controller/BuiltIn rows)
    std::string label;
    std::string value;        // "Player 3 *", "Waiting", "On"/"Off"
    std::string desc;
    bool canVibrate = false;  // the Y prompt shows only then (section 10.2)
    int player = 0;
    bool manual = false;
};

// The list, row by row (section 10.2): Merge Controllers; the built-in row
// (missing only in section 5.10's defensive case); controllers by player
// number, a shared player's together in connection order, waiting last; or
// the one note row. With Controller Enable off the list is the note alone
// after Merge (Q18: there are no players then).
inline std::vector<Row> buildRows(const std::vector<Pad>& pads, bool mergeOn,
                                  bool controllerEnableOn, const Tr& tr) {
    std::vector<Row> out;
    Row merge;
    merge.kind = RowKind::Merge;
    merge.label = tr("Merge Controllers");
    merge.value = tr(mergeOn ? "On" : "Off");
    merge.desc = tr("On: the first controller you connect plays as player 1 together with the built-in controls, and later ones are players 2 and up. Off: the built-in controls are player 1 alone and the first controller you connect is player 2.");
    out.push_back(merge);
    if (!controllerEnableOn) {
        Row note;
        note.label = tr("Needs Controller Enable (Settings > Gamepad Settings).");
        out.push_back(note);
        return out;
    }
    const Pad* builtIn = nullptr;
    std::vector<const Pad*> ext;
    for (const Pad& p : pads) {
        if (p.builtIn) builtIn = &p;
        else ext.push_back(&p);
    }
    if (builtIn) {
        Row r;
        r.kind = RowKind::BuiltIn;
        r.id = builtIn->id;
        r.label = tr("Built-in controls");
        r.value = fmt1(tr("Player %d"), 1);
        r.desc = tr("The handheld's own controls. They are always player 1 and can't be given another player. Pressing them lights this row.");
        r.player = 1;
        out.push_back(r);
    }
    if (ext.empty()) {
        Row note;
        note.label = tr("No external controllers connected");
        out.push_back(note);
        return out;
    }
    const std::map<int, std::string> names = displayNames(pads, tr);
    std::stable_sort(ext.begin(), ext.end(), [](const Pad* a, const Pad* b) {
        int pa = a->player == 0 ? kMaxPlayers + 1 : a->player;
        int pb = b->player == 0 ? kMaxPlayers + 1 : b->player;
        if (pa != pb) return pa < pb;
        return a->order < b->order;
    });
    for (const Pad* p : ext) {
        Row r;
        r.kind = RowKind::Controller;
        r.id = p->id;
        r.label = names.at(p->id);
        r.canVibrate = p->canVibrate;
        r.player = p->player;
        r.manual = p->manual;
        r.value = p->player == 0 ? tr("Waiting")
                                 : fmt1(tr("Player %d"), p->player) + (p->manual ? " *" : "");
        // Composed description (section 10.3): start, one of automatic /
        // hand-set / waiting, end, then the shared sentence.
        std::string desc = tr(p->canVibrate
            ? "Choose this controller's player with A, or change it with Left and Right. Two controllers can share a player."
            : "No vibration motor. Choose this controller's player with A, or change it with Left and Right. Two controllers can share a player.");
        desc += " ";
        desc += tr(p->player == 0
            ? "Waiting for a free player. You can give it a player now."
            : p->manual
            ? "You chose this player. It is kept until the handheld restarts, even if this controller disconnects or the handheld sleeps, and it comes back to it even if another controller has it then."
            : "A new controller takes the lowest free player; a controller that reconnects gets its old player back if it is free.");
        desc += " ";
        desc += tr(p->canVibrate
            ? "Vibrate makes this controller buzz, so you can tell which one it is. A button pressed on any controller lights its row."
            : "To find it, press a button on it: its row lights up.");
        if (p->player != 0) {
            std::string others;
            for (const Pad* q : ext) {
                if (q->id == p->id || q->player != p->player) continue;
                if (!others.empty()) others += ", ";
                others += names.at(q->id);
            }
            if (!others.empty()) {
                desc += " ";
                desc += fmtShares(tr("Shares player %1$d with %2$s."), p->player, others);
            }
        }
        r.desc = desc;
        out.push_back(r);
    }
    return out;
}

struct PickerRow {
    int player = 0;  // 0 = Automatic, else 1..16
    std::string label;
    std::string value;  // "This controller", a name, or "2 controllers"
    std::string desc;
    bool self = false;
};
struct Picker {
    std::vector<PickerRow> rows;
    int sel = 0;
};

// Player Number (section 10.2): Automatic, then Player 1..16 in both Merge
// modes. The cursor starts on the controller's current number, or on
// Automatic for a waiting controller.
inline Picker buildPicker(const std::vector<Pad>& pads, int id, const Tr& tr) {
    Picker out;
    const Pad* self = nullptr;
    for (const Pad& p : pads) if (p.id == id && !p.builtIn) self = &p;
    if (!self) return out;
    const std::map<int, std::string> names = displayNames(pads, tr);
    for (int n = 0; n <= kMaxPlayers; n++) {
        PickerRow r;
        r.player = n;
        r.label = n == 0 ? tr("Automatic") : fmt1(tr("Player %d"), n);
        if (n == 0) {
            r.desc = tr("The lowest free player now. If this controller disconnects and comes back, it gets its old player back only if that player is free.");
            r.self = self->player == 0;
        } else {
            std::vector<const Pad*> holders;
            for (const Pad& p : pads)
                if (!p.builtIn && p.player == n) holders.push_back(&p);
            if (holders.size() == 1 && holders[0]->id == id) {
                r.value = tr("This controller");
                r.self = true;
            } else if (holders.size() == 1) {
                r.value = names.at(holders[0]->id);
            } else if (holders.size() > 1) {
                r.value = fmt1(tr("%d controllers"), (int)holders.size());
                r.self = self->player == n;
            }
            if (n == 1)
                r.desc = tr("Plays together with the built-in controls, and can use the menus and hotkeys.");
        }
        if (r.self) out.sel = (int)out.rows.size();
        out.rows.push_back(r);
    }
    return out;
}

// Left/Right on the list (sections 5.5, 10.5): the shown number steps at
// once, the assign is sent once it settles - 700 ms without another press,
// the cursor leaving the row, or the screen closing (flush()). Stepping
// back to the number the controller already has sends nothing. A waiting
// row: Right shows 1, Left shows 16. Wraps 1<->16 in both Merge modes.
struct Stepper {
    int id = -1;
    int current = 0;   // the controller's number when stepping began (0 = waiting)
    int shown = 0;     // the number the row shows now
    int64_t lastMs = 0;
    bool active = false;
    // One Left (-1) / Right (+1) press on controller `padId` (never the
    // built-in member: the caller does not step it, req 13).
    void press(int padId, int player, int dir, int64_t nowMs) {
        if (!active || id != padId) {
            id = padId;
            current = player;
            shown = player == 0 ? (dir > 0 ? 1 : kMaxPlayers)
                                : player + dir;
        } else {
            shown += dir;
        }
        if (shown > kMaxPlayers) shown = 1;
        if (shown < 1) shown = kMaxPlayers;
        lastMs = nowMs;
        active = true;
    }
    bool due(int64_t nowMs) const { return active && nowMs - lastMs >= kSettleMs; }
    // The assign to send now, or -1 for none (nothing stepped, or stepped
    // back to the current number). Clears the stepper either way.
    int flush(int* outId) {
        if (!active) return -1;
        active = false;
        if (outId) *outId = id;
        return shown == current ? -1 : shown;
    }
};

// Row lights (req 12): a press or a buzz lights a controller's row for 1 s,
// fading over the last 250 ms. Several rows can be lit at once; a new
// report while lit starts the second again.
struct Lights {
    std::map<int, int64_t> until;  // member id -> light ends at (ms)
    void light(int id, int64_t nowMs) {
        if (id >= 0) until[id] = nowMs + kLightMs;
    }
    float alpha(int id, int64_t nowMs) const {
        auto it = until.find(id);
        if (it == until.end() || nowMs >= it->second) return 0.0f;
        int64_t left = it->second - nowMs;
        if (left >= kLightFadeMs) return 1.0f;
        return (float)left / (float)kLightFadeMs;
    }
    bool anyActive(int64_t nowMs) const {
        for (const auto& kv : until) if (nowMs < kv.second) return true;
        return false;
    }
    void prune(int64_t nowMs) {
        for (auto it = until.begin(); it != until.end();) {
            if (nowMs >= it->second) it = until.erase(it);
            else ++it;
        }
    }
};

// In the picker a press lights the number row that names that controller
// (its current player); a waiting controller and the built-in controls
// (whose number no row names) light nothing there. Returns the picker row
// index (Automatic is 0, Player N is N), or -1.
inline int pickerLightRow(const std::vector<Pad>& pads, int pressedId) {
    for (const Pad& p : pads)
        if (p.id == pressedId)
            return p.builtIn || p.player == 0 ? -1 : p.player;  // no row names the built-in pad
    return -1;
}

// The Y prompt (section 10.4): "Vibrate" only where Y buzzes a controller
// with a motor; null on Merge, the built-in row, a motorless row and notes.
inline const char* yActionLabel(int screenKind, RowKind focused, bool focusedCanVibrate,
                                bool pickerCanVibrate) {
    if (screenKind == kExtPadsKind)
        return focused == RowKind::Controller && focusedCanVibrate ? "Vibrate" : nullptr;
    if (screenKind == kExtPadPickKind)
        return pickerCanVibrate ? "Vibrate" : nullptr;
    return nullptr;
}

// The still-screen frame-tick rule (section 10.5, T-N39): redraw each frame
// only while a light is on/fading or a vibrated answer is awaited.
inline bool frameTicks(bool screenOpen, const Lights& lights, int64_t vibrateAwaitUntilMs,
                       int64_t nowMs) {
    if (!screenOpen) return false;
    return lights.anyActive(nowMs) || nowMs < vibrateAwaitUntilMs;
}

// Command/answer formats (section 7.8). seq is the last seq found in the
// property + 1, as assign has always done.
inline int nextSeq(const std::string& value) {
    char* end = nullptr;
    long seq = std::strtol(value.c_str(), &end, 10);
    if (end == value.c_str() || seq < 0 || seq >= 1000000000L) return 1;
    return (int)seq + 1;
}
inline std::string formatAssign(int seq, int id, int player) {
    return std::to_string(seq) + " " + std::to_string(id) + " " + std::to_string(player);
}
inline std::string formatVibrate(int seq, int id) {
    return std::to_string(seq) + " " + std::to_string(id);
}
inline std::string formatIdentify(int seq, bool on) {
    return std::to_string(seq) + (on ? " on" : " off");
}

// The "All 16 players are taken" notice (section 10.3, section 12 "Waiting toast", X3/NM-2): shown by
// Nano, in the language of its catalogues, when a controller starts waiting for a free player. gammapad
// no longer toasts it in English; Nano reads the slots file when slots_gen moves and asks this. Once per
// waiting controller: an id that stays waiting is not announced again, one that got a player or left and
// waits again later is. The controllers already waiting when Nano first looked (Nano started after them,
// or restarted) are taken as announced, so a Nano restart does not repeat it.
class WaitingAnnouncer {
 public:
    // One read of the slots file's controllers. True when one that is waiting (player 0, not the
    // built-in) was not waiting at the read before.
    bool update(const std::vector<Pad>& pads) {
        std::set<int> waiting;
        for (const Pad& p : pads)
            if (!p.builtIn && p.player == 0) waiting.insert(p.id);
        bool fresh = false;
        for (int id : waiting)
            if (!mWaiting.count(id)) fresh = true;
        mWaiting = std::move(waiting);
        const bool announce = fresh && mPrimed;
        mPrimed = true;
        return announce;
    }
    // Whether the first read was made (the caller reads once at start to prime it).
    bool primed() const { return mPrimed; }
 private:
    std::set<int> mWaiting;
    bool mPrimed = false;
};

// sys.gammaos.gamepad.pressed: "<seq> <member id> [<member id> ...]".
// True (with ids filled) for a seq different from lastSeq: gammapad's
// counter restarts with it, so a lower seq is a new report, not a stale
// one (the caller seeds lastSeq on screen open so the value already there
// does not light rows).
inline bool parsePressed(const std::string& value, int lastSeq, int* seq,
                         std::vector<int>* ids) {
    const char* p = value.c_str();
    char* end = nullptr;
    long s = std::strtol(p, &end, 10);
    if (end == p || s < 0 || s == lastSeq) return false;
    if (seq) *seq = (int)s;
    if (ids) {
        ids->clear();
        p = end;
        while (*p) {
            long id = std::strtol(p, &end, 10);
            if (end == p) break;
            ids->push_back((int)id);
            p = end;
        }
    }
    return true;
}

enum class Vibrated { Ignore, Ok, Busy, NoMotor, Gone, Fail };
// sys.gammaos.gamepad.vibrated: "<seq> <ok|busy|nomotor|gone|fail>", the seq
// of the request it answers; another seq is ignored (T-N32).
inline Vibrated parseVibrated(const std::string& value, int expectSeq) {
    char* end = nullptr;
    long s = std::strtol(value.c_str(), &end, 10);
    if (end == value.c_str() || s != expectSeq) return Vibrated::Ignore;
    std::string word = end;
    size_t b = word.find_first_not_of(' ');
    if (b == std::string::npos) return Vibrated::Ignore;
    word = word.substr(b);
    if (word == "ok") return Vibrated::Ok;
    if (word == "busy") return Vibrated::Busy;
    if (word == "nomotor") return Vibrated::NoMotor;
    if (word == "gone") return Vibrated::Gone;
    if (word == "fail") return Vibrated::Fail;
    return Vibrated::Ignore;
}

// Gamepad Settings' two device pickers. The controller service hides the /dev/input node of every device
// it captures (padd always, gammapad with Hide Source Device on, its default), so the nodes found there
// (`devices`, their names) are not all there is to list. Both lists are sorted, each name once.
struct CaptureRow {
    std::string name;
    bool on = false;
};
// Devices to Capture: the devices found and those the setting names (`captured`), ticked. A captured one
// has no node any more; without its row it could never be let go. Blanks around a name are dropped, as
// they are in the setting ("usb gamepad   " is one device, not two). `shown`: the rows of the list being
// refreshed at a press. They all stay: one just let go is in neither list until the service has put its
// node back, and the row below would move under the cursor.
inline std::vector<CaptureRow> captureRows(const std::vector<std::string>& devices,
                                           const std::vector<std::string>& captured,
                                           const std::vector<std::string>& shown = {}) {
    std::map<std::string, bool> names;
    auto add = [&](const std::string& name, bool on) {
        const size_t b = name.find_first_not_of(" \t");
        if (b == std::string::npos) return;
        bool& ticked = names[name.substr(b, name.find_last_not_of(" \t") - b + 1)];
        ticked = ticked || on;
    };
    for (const std::string& d : devices) add(d, false);
    for (const std::string& s : shown) add(s, false);
    for (const std::string& c : captured) add(c, true);
    std::vector<CaptureRow> out;
    for (const auto& n : names) {
        CaptureRow row;
        row.name = n.first;
        row.on = n.second;
        out.push_back(row);
    }
    return out;
}
// Vibration Device: the devices found, player 1's external controllers with a motor, and the one chosen
// now (`current`, "" for Auto) even while it is not connected. The setting is player 1's rumble: gammapad
// looks for the name among player 1's controllers only and cannot open another one's hidden node, so
// choosing player 2's would take the rumble from player 1's (the handheld's own motor would run instead).
inline std::vector<std::string> vibrationNames(const std::vector<std::string>& devices,
                                               const std::vector<Pad>& pads, const std::string& current) {
    std::set<std::string> names(devices.begin(), devices.end());
    for (const Pad& p : pads)
        if (!p.builtIn && p.canVibrate && p.player == 1) names.insert(p.name);
    names.insert(current);
    names.erase(std::string());
    return std::vector<std::string>(names.begin(), names.end());
}

}  // namespace extpads
}  // namespace android
