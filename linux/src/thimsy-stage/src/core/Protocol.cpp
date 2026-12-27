// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Protocol.h"

#include <errno.h>
#include <signal.h>

#include <cstdint>
#include <vector>

#include "thimsy/users.h"

namespace thimsy {
namespace stage {
namespace {

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\0'))
        s.remove_suffix(1);
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    return s;
}

// The first word of s, and the rest after one run of spaces.
std::string_view firstWord(std::string_view s, std::string_view* rest) {
    size_t sp = s.find(' ');
    if (sp == std::string_view::npos) {
        *rest = {};
        return s;
    }
    std::string_view word = s.substr(0, sp);
    s.remove_prefix(sp);
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    *rest = s;
    return word;
}

bool hasControl(std::string_view s) {
    for (char c : s) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7f) return true;
    }
    return false;
}

// A non-negative decimal int, strictly.
bool parseInt(std::string_view s, int* out) {
    if (s.empty() || s.size() > 9) return false;
    int v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    *out = v;
    return true;
}

// A connector's name, or "-" for the built-in screen: it becomes part of a sysfs path.
bool validOutput(std::string_view s) {
    if (s.empty() || s.size() > 32) return false;
    for (char c : s) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok) return false;
    }
    return true;
}

Verb invalid(std::string why) {
    Verb v;
    v.kind = VerbKind::Invalid;
    v.arg = std::move(why);
    return v;
}

bool reasonWord(std::string_view w, unsigned* out) {
    if (w.empty() || w == "menu") {
        *out = kReasonMenu;
        return true;
    }
    if (w == "clock") {
        *out = kReasonClock;
        return true;
    }
    if (w == "rescue") {
        *out = kReasonRescue;
        return true;
    }
    return false;
}

// Both sockets' verbs; channelOnly verbs are accepted only when channel is true.
Verb parseAny(std::string_view packet, bool channel) {
    std::string_view s = trimmed(packet);
    if (s.empty()) return invalid("empty");
    if (s.size() > 256) return invalid("too long");
    if (hasControl(s)) return invalid("control characters");
    std::string_view rest;
    std::string_view word = firstWord(s, &rest);
    Verb v;
    if (word == "pause" || word == "resume") {
        if (!reasonWord(rest, &v.reason)) return invalid("unknown reason: " + std::string(rest));
        v.kind = word == "pause" ? VerbKind::Pause : VerbKind::Resume;
        return v;
    }
    if (word == "close") {
        if (rest.empty()) {
            v.kind = VerbKind::Close;
            return v;
        }
        if (rest == "now") {
            v.kind = VerbKind::CloseNow;
            return v;
        }
        if (rest == "keep" && !channel) {
            v.kind = VerbKind::CloseKeep;
            return v;
        }
        if (rest == "save" && channel) {
            v.kind = VerbKind::CloseSave;
            return v;
        }
        return invalid(channel ? "close takes nothing, \"now\" or \"save\""
                               : "close takes nothing, \"now\" or \"keep\"");
    }
    if (word == "ra") {
        if (!validRaCommand(rest)) return invalid("not a RetroArch command");
        v.kind = VerbKind::Ra;
        v.arg = std::string(rest);
        return v;
    }
    if (word == "heartbeat") {
        if (rest.empty()) {
            v.kind = VerbKind::Heartbeat;
            return v;
        }
        if (rest == "off") {
            v.kind = VerbKind::HeartbeatOff;
            return v;
        }
        return invalid("heartbeat takes nothing or \"off\"");
    }
    if (word == "card-free" && rest.empty()) {
        v.kind = VerbKind::CardFree;
        return v;
    }
    if (word == "overlay-reset" && rest.empty()) {
        v.kind = VerbKind::OverlayReset;
        return v;
    }
    if (word == "rescue-active") {
        if (rest != "0" && rest != "1") return invalid("rescue-active takes 0 or 1");
        v.kind = VerbKind::RescueActive;
        v.arg = std::string(rest);
        return v;
    }
    if (word == "path") {
        std::string_view why;
        std::string_view letter = firstWord(rest, &why);
        if (!validPath(letter)) return invalid("unknown path: " + std::string(letter));
        v.kind = VerbKind::Path;
        v.arg = std::string(letter);
        v.why = std::string(why);
        return v;
    }
    // Keep Running (parity item 19): park and lease come from stage.sock, unpark from the session.
    if (!channel && word == "park" && rest.empty()) {
        v.kind = VerbKind::Park;
        return v;
    }
    if (!channel && word == "lease") {
        if (!rest.empty() && rest != "shown" && rest != "refused")
            return invalid("lease takes nothing, \"shown\" or \"refused\"");
        v.kind = VerbKind::Lease;
        v.arg = std::string(rest);
        return v;
    }
    if (channel && word == "unpark") {
        if (!rest.empty()) {
            std::string_view turn;
            const std::string_view output = firstWord(rest, &turn);
            if (!validOutput(output) || !parseInt(turn, &v.rotation) ||
                (v.rotation != 0 && v.rotation != 90 && v.rotation != 180 && v.rotation != 270))
                return invalid("unpark takes nothing, or an output and a rotation");
            v.arg = std::string(output);
        }
        v.kind = VerbKind::Unpark;
        return v;
    }
    if (word == "status" && rest.empty()) {
        v.kind = VerbKind::Status;
        return v;
    }
    if (channel && word == "next" && rest.empty()) {
        v.kind = VerbKind::Next;
        return v;
    }
    if (channel && (word == "freeze" || word == "thaw") && rest == "sleep") {
        v.kind = word == "freeze" ? VerbKind::FreezeSleep : VerbKind::ThawSleep;
        return v;
    }
    return invalid("unknown verb: " + std::string(word));
}

}  // namespace

std::string reasonsText(unsigned reasons) {
    std::string out;
    auto add = [&](unsigned bit, const char* name) {
        if (!(reasons & bit)) return;
        if (!out.empty()) out += ',';
        out += name;
    };
    add(kReasonMenu, "menu");
    add(kReasonClock, "clock");
    add(kReasonSleep, "sleep");
    add(kReasonRescue, "rescue");
    add(kReasonPark, "park");
    return out.empty() ? std::string("none") : out;
}

const char* toString(VerbKind k) {
    switch (k) {
        case VerbKind::Pause: return "pause";
        case VerbKind::Resume: return "resume";
        case VerbKind::Close: return "close";
        case VerbKind::CloseNow: return "close now";
        case VerbKind::CloseSave: return "close save";
        case VerbKind::CloseKeep: return "close keep";
        case VerbKind::Next: return "next";
        case VerbKind::Ra: return "ra";
        case VerbKind::Heartbeat: return "heartbeat";
        case VerbKind::HeartbeatOff: return "heartbeat off";
        case VerbKind::CardFree: return "card-free";
        case VerbKind::OverlayReset: return "overlay-reset";
        case VerbKind::RescueActive: return "rescue-active";
        case VerbKind::Path: return "path";
        case VerbKind::Status: return "status";
        case VerbKind::Park: return "park";
        case VerbKind::Lease: return "lease";
        case VerbKind::Unpark: return "unpark";
        case VerbKind::FreezeSleep: return "freeze sleep";
        case VerbKind::ThawSleep: return "thaw sleep";
        case VerbKind::Invalid: return "invalid";
    }
    return "?";
}

Verb parseVerb(std::string_view packet) { return parseAny(packet, false); }

bool validRaCommand(std::string_view cmd) {
    if (cmd.empty() || cmd.size() > 96 || hasControl(cmd)) return false;
    std::string_view args;
    std::string_view name = firstWord(cmd, &args);
    if (name.empty()) return false;
    for (char c : name) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
    }
    for (char c : args) {
        if (static_cast<unsigned char>(c) > 0x7e) return false;
    }
    return true;
}

bool validPath(std::string_view path) {
    return path == "a" || path == "b" || path == "c" || path == "d" || path == "none";
}

ChanMsg parseChannel(std::string_view packet) {
    ChanMsg m;
    std::string_view s = trimmed(packet);
    if (hasControl(s)) {
        m.text = "control characters";
        return m;
    }
    std::string_view rest;
    std::string_view word = firstWord(s, &rest);
    if (word == "spawned") {
        if (!parseInt(rest, &m.pid) || m.pid <= 0) {
            m.text = "bad pid";
            return m;
        }
        m.kind = ChanKind::Spawned;
        return m;
    }
    if (word == "spawn-failed") {
        m.kind = ChanKind::SpawnFailed;
        m.text = rest.empty() ? std::string("no reason given") : std::string(rest);
        return m;
    }
    if (word == "exited") {
        std::string_view r2, r3;
        std::string_view pid = firstWord(rest, &r2);
        std::string_view how = firstWord(r2, &r3);
        if (!parseInt(pid, &m.pid) || m.pid <= 0 || (how != "code" && how != "signal") ||
            !parseInt(r3, &m.code)) {
            m.text = "bad exited";
            m.pid = 0;
            return m;
        }
        m.signaled = how == "signal";
        m.kind = ChanKind::Exited;
        return m;
    }
    Verb v = parseAny(s, true);
    switch (v.kind) {
        case VerbKind::Close:
        case VerbKind::CloseNow:
        case VerbKind::CloseSave:
        case VerbKind::Unpark:
        case VerbKind::FreezeSleep:
        case VerbKind::ThawSleep:
        case VerbKind::Next:
            m.kind = ChanKind::Verb;
            m.verb = v;
            return m;
        default:
            m.text = v.kind == VerbKind::Invalid ? v.arg : std::string("not a channel verb");
            return m;
    }
}

std::string closedMessage(std::string_view how, bool saved) {
    if (how != "graceful" && how != "term" && how != "killed") return std::string();
    return "closed " + std::string(how) + (saved ? " saved" : "");
}

std::string signalMessage(int sig) {
    switch (sig) {
        case SIGTERM: return "signal term";
        case SIGCONT: return "signal cont";
        case SIGKILL: return "signal kill";
        default: return "";
    }
}

SignalRoute routeSignal(int err, int sig, bool channelOpen) {
    if (err != EPERM) return SignalRoute::Done;
    if (channelOpen && !signalMessage(sig).empty()) return SignalRoute::AskSession;
    return sig == SIGTERM || sig == SIGKILL ? SignalRoute::KillCgroup : SignalRoute::GiveUp;
}

PeerClass classifyPeer(uid_t uid, uid_t self) {
    if (uid == 0 || uid == self) return PeerClass::Trusted;
    return thimsy_is_launch_uid(uid) ? PeerClass::Launch : PeerClass::Refused;
}

bool launchMaySend(VerbKind k) { return k == VerbKind::Lease; }

std::string spawnMessage(bool stdinPipe, bool stdoutPipe, bool stderrPipe) {
    std::string out = "spawn";
    if (stdinPipe) out += " stdin";
    if (stdoutPipe) out += " stdout";
    if (stderrPipe) out += " stderr";
    return out;
}

}  // namespace stage
}  // namespace thimsy
