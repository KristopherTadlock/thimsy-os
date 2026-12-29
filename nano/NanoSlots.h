/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// padmerge56 phase 6 readers (player_slots_plan.md sections 7.8, 12, 13, 14,
// 15.2): the pure decisions Nano's readers and runners share, with no Android
// dependency so the host tests run them as shipped.
//
// - The slots file (/data/misc/gammapad/slots, section 7.8) parsed: which
//   slots have a member, who the members of a slot are, the session seq
//   gammapad last applied.
// - Controller Enable (Q1/Q2) and Merge Controllers (section 14) read from
//   stored values: on where unset, a stored Off kept.
// - The Quick Resume runner's port for a classified fd (section 15.2), the
//   session property's value and seq, and the libretro device types from
//   RetroArch's config/remap chain (input_libretro_device_pN).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>   // std::less<>
#include <linux/input.h>   // the ABS_* codes
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace android {
namespace nanoslots {

inline constexpr const char* kSlotsFile = "/data/misc/gammapad/slots";
inline constexpr const char* kSlotsGenProp = "sys.gammaos.gamepad.slots_gen";
inline constexpr const char* kSessionProp = "sys.gammaos.gamepad.session";
inline constexpr const char* kEnableKey = "persist.gammaos.gamepad.enable";
// The Android names above, or another platform's: Linux's thimsy-padd keeps the same players in the same
// slots file under its own names (thimsy/padd_protocol.h), so the readers ask names(). Set once by the
// platform, before Nano's first read (platform/linux/ExternalPads.cpp's useSlotNames); the session's
// property (kSessionProp) is the same on both.
struct Names {
    const char* slotsFile = kSlotsFile;
    const char* slotsGen = kSlotsGenProp;
    const char* playersFile = "/system/etc/gammapad/players.txt";
    const char* enableKey = kEnableKey;                 // Controller Enable; nullptr: the service always runs
    const char* serviceKey = "init.svc.gammapad";       // "running" while it does; nullptr: always
};
inline Names& names() {
    static Names n;
    return n;
}

inline constexpr const char* kMergeKey = "persist.gammaos.gamepad.merge_external";
inline constexpr const char* kMergeOldKey = "persist.gammaos.gamepad.merge";
inline constexpr int kMaxPlayers = 16;
inline constexpr int kRunnerPorts = 8;   // the libretro runner's limit (section 15.0)
inline constexpr unsigned kRetroPad = 1;   // RETRO_DEVICE_JOYPAD: every core's default for every port
inline constexpr unsigned kRetroAnalog = 5;   // RETRO_DEVICE_ANALOG
inline constexpr unsigned kIndexAnalogButton = 2;   // RETRO_DEVICE_INDEX_ANALOG_BUTTON (not in Nano's libretro.h)
inline constexpr unsigned kDeviceMask = 0xFF;   // RETRO_DEVICE_MASK: the type under a subclass (257 -> 1)

// A stored switch: 1/0, true/false, on/off, yes/no, y/n; anything else
// (unset) is def. The same table as padmerge::boolValue (NanoPadMerge.h).
inline bool boolValue(std::string_view v, bool def) {
    if (v == "0" || v == "n" || v == "no" || v == "false" || v == "off") return false;
    if (v == "1" || v == "y" || v == "yes" || v == "true" || v == "on") return true;
    return def;
}

// Controller Enable (Q1/Q2): on where unset (the product default writes 1;
// a reader that sees nothing stored still reads on), a stored Off kept,
// never switched back on. Writers store only "1" / "0" (section 13), and
// any stored value other than "1" is Off: that is the test gammapad.rc's
// =1 trigger and EventHub's numbering make (section 14), so a stored
// "true"/"on"/garbage must not read as on here while gammapad never runs.
inline bool enableOn(std::string_view stored) {
    return stored.empty() || stored == "1";
}

// Merge Controllers (section 14): the new key wins once stored; until then
// the older key is read, so a stored Off carries over; unset is on.
inline bool mergeOn(std::string_view storedNew, std::string_view storedOld) {
    return boolValue(storedNew.empty() ? storedOld : storedNew, true);
}

// One member of a slot (a pad line of the slots file).
struct Member {
    int id = 0;
    int player = 0;          // 0 = waiting for a number
    bool builtin = false;
    bool manual = false;     // hand-set number (auto/waiting: false)
    bool waiting = false;
    bool rumble = false;
    int vid = 0, pid = 0, version = 0;
    std::string uniq;        // percent-encoded as published, "-" when empty
    std::string name;        // the rest of the line, as published
};

// The slots file's format version (gammapad writes "format 1" as the second line; padslots::kSlotsFormat).
// A file with a higher number than this reader knows is not read (ok stays false): a field that an older
// reader would misread was added to it. No `format` line is format 1.
inline constexpr int kSlotsFormat = 1;

struct Slots {
    bool ok = false;                     // a boot line was read, and the format is one this reader knows
    int format = kSlotsFormat;
    std::string boot;
    int sessionSeq = -1;                 // last session seq gammapad applied
    bool merge = true;
    std::map<int, std::string> slotState;   // slot -> live|idle|standby
    std::vector<Member> members;            // pad lines, file order
};

inline bool parseInt(std::string_view s, int* out) {
    if (s.empty()) return false;
    long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
        if (v > 1000000000L) return false;
    }
    *out = (int)v;
    return true;
}

inline bool parseHex(std::string_view s, int* out) {
    if (s.empty() || s.size() > 8) return false;
    long v = 0;
    for (char c : s) {
        v <<= 4;
        if (c >= '0' && c <= '9') v += c - '0';
        else if (c >= 'a' && c <= 'f') v += c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v += c - 'A' + 10;
        else return false;
    }
    *out = (int)v;
    return true;
}

// The slots file (section 7.8). Unknown lines are skipped, so a newer
// gammapad's lines do not break an older reader; a pad line that does not
// parse is skipped, never guessed at.
inline Slots parseSlots(std::string_view text) {
    Slots out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        std::string_view line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        // Split off space-free tokens; the last field of a pad line (the
        // name) keeps its spaces, so tokens are taken one at a time.
        std::vector<std::string_view> tok;
        size_t rest = 0;
        for (int i = 0; i < 8; i++) {
            size_t sp = line.find(' ', rest);
            if (sp == std::string_view::npos) {
                tok.push_back(line.substr(rest));
                rest = line.size();
                break;
            }
            tok.push_back(line.substr(rest, sp - rest));
            rest = sp + 1;
        }
        if (tok.empty() || tok[0].empty()) continue;
        if (tok[0] == "boot" && tok.size() >= 2) {
            out.ok = true;
            out.boot = std::string(tok[1]);
        } else if (tok[0] == "format" && tok.size() >= 2) {
            int version;
            out.format = parseInt(tok[1], &version) ? version : kSlotsFormat + 1;
        } else if (tok[0] == "session" && tok.size() >= 2) {
            int seq;
            if (parseInt(tok[1], &seq)) out.sessionSeq = seq;
        } else if (tok[0] == "merge" && tok.size() >= 2) {
            out.merge = boolValue(tok[1], true);
        } else if (tok[0] == "slot" && tok.size() >= 3) {
            int n;
            if (parseInt(tok[1], &n) && n >= 1 && n <= kMaxPlayers &&
                (tok[2] == "live" || tok[2] == "idle" || tok[2] == "standby"))
                out.slotState[n] = std::string(tok[2]);
        } else if (tok[0] == "pad" && tok.size() >= 8) {
            Member m;
            int player;
            if (!parseInt(tok[1], &m.id) || !parseInt(tok[2], &player)) continue;
            if (player < 0 || player > kMaxPlayers) continue;
            m.player = player;
            if (tok[3] == "builtin") m.builtin = true;
            else if (tok[3] != "ext") continue;
            if (tok[4] == "manual") m.manual = true;
            else if (tok[4] == "waiting") m.waiting = true;
            else if (tok[4] != "auto") continue;
            if (tok[5] == "rumble") m.rumble = true;
            else if (tok[5] != "norumble") continue;
            // vid:pid:version, hex.
            std::string_view ids = tok[6];
            size_t c1 = ids.find(':'), c2 = c1 == std::string_view::npos
                    ? std::string_view::npos : ids.find(':', c1 + 1);
            if (c1 == std::string_view::npos || c2 == std::string_view::npos) continue;
            if (!parseHex(ids.substr(0, c1), &m.vid) ||
                !parseHex(ids.substr(c1 + 1, c2 - c1 - 1), &m.pid) ||
                !parseHex(ids.substr(c2 + 1), &m.version)) continue;
            m.uniq = std::string(tok[7]);
            m.name = rest < line.size() ? std::string(line.substr(rest)) : std::string();
            bool duplicate = false;
            for (const Member& seen : out.members)
                if (seen.id == m.id) duplicate = true;
            if (!duplicate) out.members.push_back(std::move(m));
        }
        // seen lines are gammapad's own restart record; readers ignore them.
    }
    if (out.format > kSlotsFormat) out.ok = false;   // a newer file than this reader understands
    return out;
}

// The players with a member connected, ascending: a standby or idle slot
// with nobody in it is not a player (section 12), and a waiting pad (player
// 0) is not one either.
inline std::vector<int> playersWithMember(const Slots& s) {
    std::vector<int> out;
    for (const Member& m : s.members)
        if (m.player >= 1 && std::find(out.begin(), out.end(), m.player) == out.end())
            out.push_back(m.player);
    std::sort(out.begin(), out.end());
    return out;
}

inline std::vector<Member> membersOf(const Slots& s, int player) {
    std::vector<Member> out;
    for (const Member& m : s.members)
        if (m.player == player) out.push_back(m);
    return out;
}

// The Quick Resume runner's port for a classified fd (NanoAbxy's classes:
// slot N, -1 a raw gamepad node, 0 anything else), section 15.2. Slot N
// (N <= 8) is port N-1; a slot above the runner's limit sends no game
// input. With no slot at all (Controller Enable off, Q18) every fd is
// port 0, as today. With a slot, a raw pad and a non-gamepad node send no
// game input: the slots carry the game.
inline int runnerPort(int player, bool anySlot) {
    if (!anySlot) return 0;
    if (player >= 1 && player <= kRunnerPorts) return player - 1;
    return -1;
}

// Back, the Back hold and Nano's chords in the runner: player 1's only
// (slot 1 and non-gamepad nodes; a raw pad only while no slot exists, and
// then only player 1's: NanoFirstPad.h).
inline bool runnerBackAllowed(int player, bool anySlot) {
    if (player >= 2) return false;
    if (player == -1) return !anySlot;
    return true;
}

// The session property (section 7.8): "<seq>;<package or runner>", "<seq>;"
// when a runner ends. The seq moves on every write, so gammapad applies
// each once; it is read back from the current value, so a Nano restart
// does not reuse one gammapad already applied.
inline int sessionSeqOf(std::string_view value) {
    size_t semi = value.find(';');
    int seq;
    if (semi == std::string_view::npos || !parseInt(value.substr(0, semi), &seq)) return 0;
    return seq;
}

inline std::string sessionValue(int seq, std::string_view what) {
    return std::to_string(seq) + ";" + std::string(what);
}

inline std::string nextSessionValue(std::string_view current, std::string_view what) {
    return sessionValue(sessionSeqOf(current) + 1, what);
}

// What a session value names: the package or "runner:...", "" for an end (or no value).
inline std::string sessionTarget(std::string_view value) {
    const size_t semi = value.find(';');
    return semi == std::string_view::npos ? std::string() : std::string(value.substr(semi + 1));
}

inline bool isRunnerTarget(std::string_view target) {
    return target.size() >= 7 && target.substr(0, 7) == "runner:";
}

// ---- Nano's own app launches (review X1; sections 7.8, 7.9) ----
//
// Nano writes "<seq>;<package>" before it starts an app, so the limit and a standby app's slots
// (Joey64) are in place before the app reads its pads, and "<seq>;" when it becomes the home with no
// app left. gammapad's own start from fg_pkg stays the fallback for apps Nano did not launch (ES-DE).

// Whether players.txt has a row for PKG that is a menu app (the row's `menu` option): gammapad never
// starts a session for one (slotTick), so Nano does not either, or a Settings window opened over a
// suspended game would end that game's session and its idle slots.
inline bool playersRowIsMenu(std::string_view text, std::string_view pkg) {
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        std::string_view line = text.substr(pos, eol - pos);
        pos = eol + 1;
        std::vector<std::string_view> tok;
        size_t i = 0;
        while (i < line.size()) {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) i++;
            if (i >= line.size() || line[i] == '#') break;
            size_t j = i;
            while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r') j++;
            tok.push_back(line.substr(i, j - i));
            i = j;
        }
        if (tok.size() < 2 || tok[0] != pkg) continue;
        for (size_t k = 2; k < tok.size(); k++)
            if (tok[k] == "menu") return true;
        return false;
    }
    return false;
}

// The session target for a launch of PKG, "" when Nano writes none: not a plain package name (the
// value is "<seq>;<pkg>", and a property holds 91 bytes), or a menu app (above).
// "emu:<definition id>" is a Linux program with no Android package (the emulator definitions'), which
// players.txt may have a row for too; no package can look like one. PLAYERSTEXT is players.txt.
inline std::string launchSessionTarget(std::string_view pkg, std::string_view playersText) {
    if (pkg.empty() || pkg.size() > 64) return std::string();
    const bool definition = pkg.size() > 4 && pkg.substr(0, 4) == "emu:";
    for (char c : definition ? pkg.substr(4) : pkg) {
        if (definition && c == '-') continue;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '.' || c == '_';
        if (!ok) return std::string();
    }
    if (playersRowIsMenu(playersText, pkg)) return std::string();
    return std::string(pkg);
}

// Whether Nano becoming the home ends the session CUR now: it names an app (a runner ends through
// its own path), no app is launched (app_launched 0), and that app is not one a quit kept running
// behind the home (left_pkg): a game suspended there keeps its session, and its idle slots, for
// the resume (section 7.9).
inline bool appSessionEndWanted(std::string_view cur, bool appLaunched, std::string_view leftPkg) {
    if (appLaunched) return false;
    const std::string target = sessionTarget(cur);
    if (target.empty() || isRunnerTarget(target)) return false;
    return target != leftPkg;
}

// Whether the slots file TEXT shows gammapad has applied session SEQ (its `session` line reached it).
inline bool slotsAckedSession(std::string_view slotsText, int seq) {
    const Slots s = parseSlots(slotsText);
    return s.ok && s.sessionSeq >= seq;
}

// Whether a gammapad runs that will answer a session write: it has published slots since the boot
// (SLOTSGENEXISTS: slots_gen is a property, which is never removed again) and Controller Enable, stored
// as ENABLE, is not Off now (Off stops the service, and its last slots file stays behind unanswered).
inline bool sessionAnswerExpected(bool slotsGenExists, std::string_view enable) {
    return slotsGenExists && enableOn(enable);
}

// gammapad's acknowledgement of a session write (section 7.8: its slots file's `session`
// line reaching our seq), waited for without blocking: the runner loop feeds the line when
// slots_gen moves (an event) and the clock, and gets told once when the answer came or the
// 300 ms passed (review XM5: the start used to poll the file on the render thread, the whole
// 300 ms whenever gammapad did not answer). Pure: no I/O, no clock of its own.
inline constexpr int64_t kSessionAckMs = 300;

class SessionAck {
 public:
    enum class Result { None, Acked, TimedOut };

    // A session write with this seq was made at nowMs (seq 0 starts nothing).
    void start(int seq, int64_t nowMs) {
        seq_ = seq > 0 ? seq : 0;
        deadlineMs_ = nowMs + kSessionAckMs;
    }
    void cancel() { seq_ = 0; }
    bool pending() const { return seq_ != 0; }
    int seq() const { return seq_; }

    // slotsSeq: the slots file's session line as just read, -1 when it was not read (nothing
    // moved, or no file). Acked once the line reaches our seq (a later one means another
    // session was applied after ours: also an answer); TimedOut once, when the deadline passes
    // without it. Each result ends the wait.
    Result step(int slotsSeq, int64_t nowMs) {
        if (seq_ == 0) return Result::None;
        if (slotsSeq >= seq_) {
            seq_ = 0;
            return Result::Acked;
        }
        if (nowMs >= deadlineMs_) {
            seq_ = 0;
            return Result::TimedOut;
        }
        return Result::None;
    }

 private:
    int seq_ = 0;
    int64_t deadlineMs_ = 0;
};

// A runner session that outlives gammapad's start or restart (review NR-1). gammapad treats a
// `session` value already set when it starts as an earlier run's and never acts on it (section 7.8),
// and Quick Resume starts at about T+3.5 s, so on a boot where gammapad comes up after it, or after a
// gammapad restart during the preview, the write is ignored and the runner would sit in menu context
// (players 2..8 gated). So once the answer window of the write is over, a read of the slots file that
// shows gammapad running (a boot line) with a `session` line behind ours means: write again, with the
// next seq (gammapad then acts on it). At most kMaxRewrites times. Pure: no I/O, no clock of its own.
class SessionRetry {
 public:
    static constexpr int kMaxRewrites = 3;

    // A session write with this seq was made at nowMs (not a rewrite: the count starts over).
    void begin(int seq, int64_t nowMs) {
        rewrites_ = 0;
        wrote(seq, nowMs);
    }
    // A rewrite (or the first write) was made: the answer window starts again.
    void wrote(int seq, int64_t nowMs) {
        seq_ = seq > 0 ? seq : 0;
        deadlineMs_ = nowMs + kSessionAckMs;
        checked_ = false;
    }
    void end() { seq_ = 0; }
    bool active() const { return seq_ != 0; }
    int seq() const { return seq_; }

    // The window is over and the slots file was not looked at since: true once, so the caller reads
    // it then (gammapad that came up inside the window raises no later slots_gen move). Costs a
    // clock read only until it has fired.
    bool needsDeadlineCheck() const { return seq_ != 0 && !checked_; }
    bool deadlineDue(int64_t nowMs) {
        if (seq_ == 0 || checked_ || nowMs < deadlineMs_) return false;
        checked_ = true;
        return true;
    }

    // The slots file as just read: SLOTSOK a boot line was read (gammapad has run), SLOTSSEQ its
    // `session` line. True when the session must be written again.
    bool rewrite(bool slotsOk, int slotsSeq, int64_t nowMs) {
        if (seq_ == 0 || !slotsOk || slotsSeq >= seq_) return false;
        if (nowMs < deadlineMs_) return false;   // gammapad may still be about to answer
        if (rewrites_ >= kMaxRewrites) return false;
        rewrites_++;
        return true;
    }
    int rewrites() const { return rewrites_; }

 private:
    int seq_ = 0;
    int64_t deadlineMs_ = 0;
    int rewrites_ = 0;
    bool checked_ = true;
};

// One RetroArch config value: `key = "value"` (quotes optional), the last
// line for the key wins, as RetroArch reads it. "" when absent.
inline std::string raConfigValue(std::string_view text, std::string_view key) {
    std::string out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        std::string_view line = text.substr(pos, eol - pos);
        pos = eol + 1;
        size_t b = line.find_first_not_of(" \t\r");
        if (b == std::string_view::npos || line[b] == '#') continue;
        line = line.substr(b);
        if (line.size() <= key.size() || line.compare(0, key.size(), key) != 0) continue;
        std::string_view rest = line.substr(key.size());
        size_t eq = rest.find_first_not_of(" \t");
        if (eq == std::string_view::npos || rest[eq] != '=') continue;
        rest = rest.substr(eq + 1);
        size_t vb = rest.find_first_not_of(" \t");
        if (vb == std::string_view::npos) { out.clear(); continue; }
        rest = rest.substr(vb);
        if (!rest.empty() && rest.front() == '"') {
            size_t ve = rest.find('"', 1);
            out = std::string(ve == std::string_view::npos ? rest.substr(1)
                                                           : rest.substr(1, ve - 1));
        } else {
            size_t ve = rest.find_first_of(" \t\r#");
            out = std::string(rest.substr(0, ve));
        }
    }
    return out;
}

// The libretro device type of each runner port (section 15.2):
// input_libretro_device_pN from RetroArch's chain, the texts in rising
// precedence (retroarch.cfg, core override, folder override, game
// override, the remap file in force); a later text's value wins per port.
// 1 (RetroPad) where nothing sets one, and for a value that is not a
// device type RetroArch would take (0..65535, not negative).
inline std::vector<unsigned> deviceTypesFromChain(const std::vector<std::string>& texts,
                                                  int ports = kRunnerPorts) {
    std::vector<unsigned> out(ports, 1);
    for (const std::string& text : texts) {
        for (int p = 1; p <= ports; p++) {
            std::string v = raConfigValue(text, "input_libretro_device_p" + std::to_string(p));
            int n;
            if (parseInt(v, &n) && n >= 0 && n <= 65535) out[p - 1] = (unsigned)n;
        }
    }
    return out;
}

inline std::string readTextFile(const std::string& path, size_t maxBytes = 256u << 10) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return std::string();
    std::string out;
    char buf[4096];
    size_t n;
    while (out.size() < maxBytes && (n = fread(buf, 1, sizeof(buf), f)) > 0)
        out.append(buf, std::min(n, maxBytes - out.size()));
    fclose(f);
    return out;
}

inline std::string baseName(const std::string& path) {
    size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

inline std::string dirName(const std::string& path) {
    size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

inline std::string stemOf(const std::string& name) {
    size_t dot = name.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
}

// A name that may become a path component (the other Nano readers' rule).
inline bool raSafeName(const std::string& n) {
    return !n.empty() && n != "." && n != ".." && n.find('/') == std::string::npos &&
           n.size() < 256;
}
inline std::string trimSlash(std::string d) {
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    return d;
}
// RetroArch's bool keys: absent is the default (on for these two), and
// only "true" is on, as the other Nano readers read them.
inline bool raBoolOn(const std::string& cfg, const char* key) {
    const std::string v = raConfigValue(cfg, key);
    return v.empty() || v == "true";
}

// rgui_config_directory of a retroarch.cfg text, RetroArch's default folder where it is unset.
inline std::string raConfigDir(const std::string& cfg) {
    std::string cfgDir = raConfigValue(cfg, "rgui_config_directory");
    if (cfgDir.empty() || cfgDir == "default") cfgDir = "/storage/emulated/0/RetroArch/config";
    return trimSlash(cfgDir);
}

// The runner's device types from RetroArch's chain (section 15.2): the
// config Nano launches RetroArch with, its core/folder/game overrides
// (auto_overrides_enable), then the first remap file of game, content
// folder, core (auto_remaps_enable; remaps do not stack). Missing files
// and an unreadable config give RetroPad on every port, as today.
//
// `library` is the core's library_name as the core reports it in
// retro_get_system_info ("Genesis Plus GX", "Beetle PSX HW"): RetroArch
// names the core's override and remap folders by it, and so does the
// multitap table. It is NOT the .so's name ("genesis_plus_gx",
// "mednafen_psx_hw"): a lookup by that finds no folder (review XM2).
// `raw` maps an app-visible path to one Nano's process can open without
// FUSE (nanora::raRawPath); null reads the paths as they are (host tests).
// `romPath` is the content path RetroArch itself would be given (only its
// file and folder names are used), not the cache copy the runner loads.
inline std::vector<unsigned> runnerDeviceTypes(const std::string& cfgPath,
                                               const std::string& library,
                                               const std::string& romPath,
                                               std::string (*raw)(const std::string&) = nullptr) {
    const auto read = [&](const std::string& path) {
        return readTextFile(raw ? raw(path) : path);
    };
    const std::string cfg = read(cfgPath);
    if (cfg.empty()) return std::vector<unsigned>(kRunnerPorts, kRetroPad);
    // Overrides and remaps live under rgui_config_directory, not beside
    // retroarch.cfg (the multitap writer writes them there too).
    const std::string cfgDir = raConfigDir(cfg);
    const std::string romBase = stemOf(baseName(romPath));
    const std::string contentDir = baseName(dirName(romPath));
    std::vector<std::string> texts{cfg};
    auto addFile = [&](const std::string& path) {
        std::string t = read(path);
        if (!t.empty()) texts.push_back(std::move(t));
    };
    if (raSafeName(library) && raBoolOn(cfg, "auto_overrides_enable")) {
        const std::string base = cfgDir + "/" + library + "/";
        addFile(base + library + ".cfg");
        if (raSafeName(contentDir)) addFile(base + contentDir + ".cfg");
        if (raSafeName(romBase)) addFile(base + romBase + ".cfg");
    }
    if (raSafeName(library) && raBoolOn(cfg, "auto_remaps_enable")) {
        std::string remapDir = raConfigValue(cfg, "input_remapping_directory");
        if (remapDir.empty() || remapDir == "default") remapDir = cfgDir + "/remaps";
        remapDir = trimSlash(remapDir);
        for (const std::string& name : {romBase, contentDir, library}) {
            if (!raSafeName(name)) continue;
            std::string t = read(remapDir + "/" + library + "/" + name + ".rmp");
            if (!t.empty()) { texts.push_back(std::move(t)); break; }
        }
    }
    return deviceTypesFromChain(texts);
}

// The core options the multitap table writes (mods/retroarch-multitap/games.json: the PlayStation
// cores' and PicoDrive's adapter options). The runner serves these from the game's options file and
// nothing else (review NR-8): serving a user's whole options file would apply settings the runner
// cannot honour (a Vulkan renderer, a dynarec the bootanim domain may not map) to a preview that
// works today. Every key the table writes must be listed (a test reads the table).
inline constexpr const char* kRunnerOptionKeys[] = {
    "beetle_psx_hw_enable_multitap_port1",
    "beetle_psx_hw_enable_multitap_port2",
    "pcsx_rearmed_multitap",
    "swanstation_ControllerPorts_MultitapMode",
    "picodrive_input1",
};

// The core options file RetroArch reads for this game (section 15.1.3: only the most specific file
// is read, they do not stack): game (config/<library>/<game>.opt), then the content's folder
// (<folder>.opt), then the core's (<library>.opt); the first two only while game_specific_options is
// on (RetroArch's default). Same folders and names as runnerDeviceTypes. "" when none is there.
inline std::string runnerOptionsText(const std::string& cfgPath, const std::string& library,
                                     const std::string& romPath,
                                     std::string (*raw)(const std::string&) = nullptr) {
    const auto read = [&](const std::string& path) {
        return readTextFile(raw ? raw(path) : path);
    };
    const std::string cfg = read(cfgPath);
    if (cfg.empty() || !raSafeName(library)) return std::string();
    const std::string base = raConfigDir(cfg) + "/" + library + "/";
    const std::string romBase = stemOf(baseName(romPath));
    const std::string contentDir = baseName(dirName(romPath));
    std::vector<std::string> names;
    if (raBoolOn(cfg, "game_specific_options")) {
        if (raSafeName(romBase)) names.push_back(romBase);
        if (raSafeName(contentDir)) names.push_back(contentDir);
    }
    names.push_back(library);
    for (const std::string& n : names) {
        std::string t = read(base + n + ".opt");
        if (!t.empty()) return t;
    }
    return std::string();
}

// The served options: TEXT's value for each key of kRunnerOptionKeys it sets.
// (std::less<>: the core's key is looked up as a string_view, no allocation per GET_VARIABLE.)
using RunnerOptions = std::map<std::string, std::string, std::less<>>;
inline RunnerOptions runnerOptionValues(const std::string& text) {
    RunnerOptions out;
    for (const char* key : kRunnerOptionKeys) {
        const std::string v = raConfigValue(text, key);
        if (!v.empty()) out[key] = v;
    }
    return out;
}

// retro_set_controller_port_device for every port whose type is not the
// RetroPad every core starts with (libretro.h: "By default,
// RETRO_DEVICE_JOYPAD is assumed to be plugged into all available
// ports"); returns how many calls it made. A port left at the default is
// not touched: a call a core does not expect (a port it does not have)
// is the one risk this feature adds, and only the games with an adapter
// or a hand-set type pay it. Pure so the host test runs it with a fake core.
inline size_t applyDeviceTypes(const std::vector<unsigned>& types,
                               void (*setDevice)(unsigned port, unsigned device)) {
    size_t calls = 0;
    if (!setDevice) return 0;
    for (size_t port = 0; port < types.size() && port < (size_t)kRunnerPorts; port++) {
        if (types[port] == kRetroPad) continue;
        setDevice((unsigned)port, types[port]);
        calls++;
    }
    return calls;
}

// The Quick Resume runner's input state (section 15.2): 8 ports, the
// libretro pad's 16 buttons as a bit field, two sticks, and the analog
// buttons' pull (the triggers' axes). The loop drains one fd at a time and
// calls the setters with port 0 as it always did; setWritePort(N-1) sends
// those writes to port N-1 (slot N's fd). Only the WRITES are redirected:
// the core's own reads (port, device, index, id) are never, so a redirect
// left set cannot make the core read another player's pad.
class RunnerInput {
public:
    // The port a write to port 0 goes to; -1 (or 0) writes port 0 as itself.
    void setWritePort(int port) { mWritePort = port > 0 && port < kRunnerPorts ? port : -1; }

    void setButton(unsigned port, unsigned id, bool pressed) {
        if (port >= (unsigned)kRunnerPorts || id > 15) return;
        uint16_t& bits = mButtons[target(port)];
        if (pressed) bits = (uint16_t)(bits | (1u << id));
        else bits = (uint16_t)(bits & ~(1u << id));
    }
    void setAnalog(unsigned port, unsigned index, unsigned id, int16_t value) {
        if (port >= (unsigned)kRunnerPorts || index > 1 || id > 1) return;
        mAnalog[target(port)][index][id] = value;
    }
    void setAnalogButton(unsigned port, unsigned id, int16_t value) {
        if (port >= (unsigned)kRunnerPorts || id > 15) return;
        mAnalogButtons[target(port)][id] = value < 0 ? 0 : value;
    }

    // Nothing held on any port (the devices are then read again, quickResumeReadInput).
    void releaseAll() {
        const int port = mWritePort;
        *this = RunnerInput();
        mWritePort = port;
    }

    // What the core reads. Anything outside the 8 ports / 16 buttons is 0.
    int16_t button(unsigned port, unsigned id) const {
        if (port >= (unsigned)kRunnerPorts || id > 15) return 0;
        return (mButtons[port] >> id) & 1;
    }
    int16_t analog(unsigned port, unsigned index, unsigned id) const {
        if (port >= (unsigned)kRunnerPorts || index > 1 || id > 1) return 0;
        return mAnalog[port][index][id];
    }
    // RETRO_DEVICE_INDEX_ANALOG_BUTTON: the axis's pull, or the digital
    // state at full scale for a button with no axis (as RetroArch gives it).
    int16_t analogButton(unsigned port, unsigned id) const {
        if (port >= (unsigned)kRunnerPorts || id > 15) return 0;
        const int16_t v = mAnalogButtons[port][id];
        if (v > 0) return v;
        return button(port, id) ? 0x7fff : 0;
    }

    // The core's input_state(port, device, index, id) (libretro.h): the one place the runner answers
    // it, so the host test runs what ships. The device is taken as RetroArch takes it, without the
    // subclass (review NR-6): a core asking with the type its port was set to (257, 513, 1793 ...)
    // gets the RetroPad underneath. RETRO_DEVICE_ANALOG's index 2 is the analog button.
    int16_t state(unsigned port, unsigned device, unsigned index, unsigned id) const {
        if (port >= (unsigned)kRunnerPorts) return 0;
        device &= kDeviceMask;
        if (device == kRetroPad) return button(port, id);
        if (device == kRetroAnalog) {
            if (index <= 1 && id <= 1) return analog(port, index, id);
            if (index == kIndexAnalogButton) return analogButton(port, id);
        }
        return 0;
    }

private:
    unsigned target(unsigned port) const {
        return port == 0 && mWritePort > 0 ? (unsigned)mWritePort : port;
    }
    int mWritePort = -1;
    uint16_t mButtons[kRunnerPorts] = {};
    int16_t mAnalog[kRunnerPorts][2][2] = {};
    int16_t mAnalogButtons[kRunnerPorts][16] = {};
};

// ---- The runner's sticks (review NR-5, NM-9) ----
//
// A stick axis event to libretro's -32768..32767, from the axis's own range (EVIOCGABS, read once per
// fd by the caller). The runner used to take every pad's sticks as 0..255 ((v - 128) * 256), which is
// right for the built-in pad but wraps and pins on a slot device: gammapad's virtual pad reports
// -32768..32767 with the right stick on ABS_Z/ABS_RZ (and no ABS_RX/ABS_RY). Rest is the middle of
// the range, so a 0..255 pad's 128 and a bipolar pad's 0 both read 0.
struct AbsRange {
    int min = 0, max = 255;
};

inline int16_t scaleStick(int value, int min, int max) {
    if (max <= min) return 0;
    const int64_t centre = (int64_t)min + ((int64_t)max - min + 1) / 2;
    int64_t v = value;
    if (v < min) v = min;
    if (v > max) v = max;
    const int64_t d = v - centre;
    int64_t out;
    if (d >= 0) out = max > centre ? d * 32767 / (max - centre) : 0;
    else out = centre > min ? d * 32768 / (centre - min) : 0;
    if (out > 32767) out = 32767;
    if (out < -32768) out = -32768;
    return (int16_t)out;
}

// The ranges of a device's stick axes, read once per fd. Unread axes keep the 0..255 default (the
// built-in pad's, as before).
struct StickRanges {
    bool read = false;
    bool stick = true;   // false: ABS_X and ABS_Y are a touch panel's, a tablet's or a motion sensor's (nanoabxy::isStickFd)
    AbsRange x, y, z, rx, ry, rz;
    uint8_t sent = 0;    // 1 << code for each stick axis (ABS_X..ABS_RZ) an event came from in the preview (padAxesNow)
    bool pushedX = false, pushedY = false;   // the menus' state of this device's left stick (menuStickStep)
};

// Where a stick axis event goes: index 0 left / 1 right (RETRO_DEVICE_INDEX_ANALOG_*), id 0 X / 1 Y.
struct StickTarget {
    unsigned index = 0, id = 0;
    int16_t value = 0;
};

// False when CODE is not a stick axis of the device. ABS_Z/ABS_RZ are the right stick only where
// they are bipolar (minimum below 0: the virtual pad's); unipolar they are triggers (NanoTriggerKeys
// has taken those before this). ABS_RX/ABS_RY are the right stick of the pads that have them.
inline bool stickEvent(const StickRanges& r, int code, int value, StickTarget* out) {
    if (!r.stick) return false;
    const AbsRange* range = nullptr;
    switch (code) {
        case ABS_X:  range = &r.x;  out->index = 0; out->id = 0; break;
        case ABS_Y:  range = &r.y;  out->index = 0; out->id = 1; break;
        case ABS_RX: range = &r.rx; out->index = 1; out->id = 0; break;
        case ABS_RY: range = &r.ry; out->index = 1; out->id = 1; break;
        case ABS_Z:  range = &r.z;  out->index = 1; out->id = 0; break;
        case ABS_RZ: range = &r.rz; out->index = 1; out->id = 1; break;
        default: return false;
    }
    if ((code == ABS_Z || code == ABS_RZ) && range->min >= 0) return false;
    out->value = scaleStick(value, range->min, range->max);
    return true;
}

// ---- The preview's controls read from the devices (events lost, devices that came or went) ----

// The RetroPad button (RETRO_DEVICE_ID_JOYPAD_*, pinned in LibretroRunner.cpp) of a pad's key, by position
// (nanoabxy::gameCode); -1 for a key the game does not get.
constexpr int retroPadButton(int code) {
    switch (code) {
        case BTN_B:      return 0;
        case BTN_Y:      return 1;
        case BTN_SELECT: return 2;
        case BTN_START:  return 3;
        case KEY_UP:     return 4;
        case KEY_DOWN:   return 5;
        case KEY_LEFT:   return 6;
        case KEY_RIGHT:  return 7;
        case BTN_A:      return 8;
        case BTN_X:      return 9;
        case BTN_TL:     return 10;
        case BTN_TR:     return 11;
        case BTN_TL2:    return 12;
        case BTN_TR2:    return 13;
        case BTN_THUMBL: return 14;
        case BTN_THUMBR: return 15;
        default:         return -1;
    }
}

// A device's D-pad axes and sticks as they are now, into PAD (the runner, or a RunnerInput) after its
// releaseAll. absNow(code, &value) reads an axis, false when it cannot. A stick axis no event came from is
// left alone: a cheap pad's unused axis stays at 0, which its range calls full left. Only what is held is
// set: with no player slots every pad writes port 0, and one at rest lets go of nothing.
template <typename Pad, typename AbsNow>
inline void padAxesNow(const StickRanges& r, AbsNow absNow, Pad& pad) {
    int value = 0;
    if (absNow(ABS_HAT0X, &value) && value != 0) pad.setButton(0, (unsigned)retroPadButton(value < 0 ? KEY_LEFT : KEY_RIGHT), true);
    value = 0;
    if (absNow(ABS_HAT0Y, &value) && value != 0) pad.setButton(0, (unsigned)retroPadButton(value < 0 ? KEY_UP : KEY_DOWN), true);
    for (int code = ABS_X; code <= ABS_RZ; code++) {
        if (!(r.sent & (1u << code)) || !absNow(code, &value)) continue;
        StickTarget t;
        if (stickEvent(r, code, value, &t) && t.value != 0) pad.setAnalog(0, t.index, t.id, t.value);
    }
}

// Back in the preview after the devices were read: DOWN is whether one has it down. One let go meanwhile is
// let go (no short press: how long it was held is not known), one held all along keeps its start, and one
// pressed meanwhile starts its hold now.
inline void backNow(bool down, int64_t nowMs, bool* wasDown, int64_t* pressStartMs) {
    if (!down) *pressStartMs = 0;
    else if (!*wasDown) *pressStartMs = nowMs;
    *wasDown = down;
}

// ---- The left stick in the menus ----
//
// One step as an axis passes 90% of its throw, then none until it is back under it; the hold repeats
// like a D-pad's until then. VALUE is stickEvent's, so a pad read directly (0..255, 0..65535) steps at
// the same point as the virtual pad. PUSHED is that axis of that device: a second pad's stick at rest
// neither ends nor repeats this one's push.
constexpr int kMenuStickPush = 29490;   // 90% of 32767

enum class StickStep { None, Minus, Plus, LetGo };

inline StickStep menuStickStep(int16_t value, bool* pushed) {
    if (value < -kMenuStickPush || value > kMenuStickPush) {
        if (*pushed) return StickStep::None;
        *pushed = true;
        return value < 0 ? StickStep::Minus : StickStep::Plus;
    }
    if (!*pushed || value == kMenuStickPush || value == -kMenuStickPush) return StickStep::None;
    *pushed = false;
    return StickStep::LetGo;
}

}  // namespace nanoslots
}  // namespace android
