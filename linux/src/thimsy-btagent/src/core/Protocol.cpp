// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The agent's key formats (Protocol.h).
#include "core/Protocol.h"

#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

namespace thimsy {
namespace btagent {

namespace {

constexpr size_t kMaxValue = 91;   // thimsy::kMaxValueLength (Android's PROP_VALUE_MAX - 1)

std::vector<std::string> splitTabs(const std::string& s) {
    std::vector<std::string> out;
    size_t p = 0;
    for (;;) {
        const size_t t = s.find('\t', p);
        out.push_back(s.substr(p, t == std::string::npos ? std::string::npos : t - p));
        if (t == std::string::npos) return out;
        p = t + 1;
    }
}

bool allDigits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

bool parseSeq(const std::string& s, uint64_t* out) {
    if (!allDigits(s) || s.size() > 18) return false;
    uint64_t v = 0;
    for (char c : s) v = v * 10 + (uint64_t)(c - '0');
    if (v == 0) return false;
    *out = v;
    return true;
}

}  // namespace

bool validMac(const std::string& mac) {
    if (mac.size() != 17) return false;
    for (size_t i = 0; i < mac.size(); i++) {
        if (i % 3 == 2) {
            if (mac[i] != ':') return false;
        } else if (!isxdigit((unsigned char)mac[i])) {
            return false;
        }
    }
    return true;
}

std::string macOfPath(const std::string& path) {
    const size_t p = path.rfind("/dev_");
    if (p == std::string::npos) return "";
    std::string mac = path.substr(p + 5);
    for (char& c : mac) {
        if (c == '_') c = ':';
        else c = (char)toupper((unsigned char)c);
    }
    return validMac(mac) ? mac : std::string();
}

std::string devicePathOf(const std::string& adapter, const std::string& mac) {
    if (adapter.empty() || !validMac(mac)) return "";
    std::string path = adapter + "/dev_";
    for (char c : mac) path += c == ':' ? '_' : (char)toupper((unsigned char)c);
    return path;
}

std::string passkeyText(uint32_t passkey) {
    char buf[16];
    snprintf(buf, sizeof buf, "%06u", (unsigned)passkey);
    return buf;
}

bool splitSeq(const std::string& value, uint64_t* seq, std::string* rest) {
    const size_t sp = value.find(' ');
    if (sp == std::string::npos) return false;
    if (!parseSeq(value.substr(0, sp), seq)) return false;
    *rest = value.substr(sp + 1);
    return true;
}

bool parsePairCmd(const std::string& value, PairCmd* out) {
    const std::vector<std::string> f = splitTabs(value);
    if (f.size() < 3 || f.size() > 4) return false;
    PairCmd c;
    if (!parseSeq(f[0], &c.seq)) return false;
    c.mac = f[1];
    for (char& ch : c.mac) ch = (char)toupper((unsigned char)ch);
    if (!validMac(c.mac)) return false;
    c.mode = f[2];
    if (c.mode == "pin") {
        if (f.size() != 4 || !validPin(f[3])) return false;
        c.pin = f[3];
    } else if (c.mode != "ask" && c.mode != "auto") {
        return false;
    } else if (f.size() == 4 && !f[3].empty()) {
        return false;
    }
    *out = c;
    return true;
}

std::string formatPairCmd(const PairCmd& cmd) {
    std::string v = std::to_string(cmd.seq) + "\t" + cmd.mac + "\t" + cmd.mode;
    if (cmd.mode == "pin") v += "\t" + cmd.pin;
    return v;
}

bool parsePairReply(const std::string& value, PairReply* out) {
    PairReply r;
    if (value == "cancel") {
        r.plainCancel = true;
        *out = r;
        return true;
    }
    std::string rest;
    if (!splitSeq(value, &r.seq, &rest)) return false;
    if (rest == "confirm" || rest == "cancel") {
        r.verb = rest;
    } else if (rest.compare(0, 4, "pin ") == 0) {
        r.verb = "pin";
        r.pin = rest.substr(4);
        // The wizard writes what was typed; surrounding blanks are not part of a PIN.
        while (!r.pin.empty() && r.pin.back() == ' ') r.pin.pop_back();
        while (!r.pin.empty() && r.pin.front() == ' ') r.pin.erase(0, 1);
    } else {
        return false;
    }
    *out = r;
    return true;
}

std::string formatPairRequest(uint64_t seq, int variant, const std::string& key) {
    return std::to_string(seq) + "\t" + std::to_string(variant) + "\t" + key;
}

std::string formatInbound(const std::string& mac, const std::string& name, int variant, const std::string& key) {
    const std::string tail = "\t" + std::to_string(variant) + "\t" + key;
    std::string clean;
    clean.reserve(name.size());
    for (char c : name) clean += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
    const size_t fixed = mac.size() + 1 + tail.size();
    size_t room = fixed < kMaxValue ? kMaxValue - fixed : 0;
    if (clean.size() > room) {
        // Not in the middle of a UTF-8 character: back up over continuation bytes.
        while (room > 0 && ((unsigned char)clean[room] & 0xC0) == 0x80) room--;
        clean.resize(room);
    }
    return mac + "\t" + clean + tail;
}

bool parseInboundReply(const std::string& value, std::string* mac, bool* accept) {
    const size_t sp = value.find(' ');
    if (sp == std::string::npos) return false;
    std::string m = value.substr(0, sp);
    for (char& c : m) c = (char)toupper((unsigned char)c);
    const std::string verb = value.substr(sp + 1);
    if (!validMac(m) || (verb != "accept" && verb != "reject")) return false;
    *mac = m;
    *accept = verb == "accept";
    return true;
}

bool validPin(const std::string& pin) {
    if (pin.empty() || pin.size() > 16) return false;
    for (char c : pin) {
        if (c < 0x21 || c > 0x7e) return false;
    }
    return true;
}

bool parsePasskey(const std::string& text, uint32_t* out) {
    if (!allDigits(text) || text.size() > 6) return false;
    uint32_t v = 0;
    for (char c : text) v = v * 10 + (uint32_t)(c - '0');
    *out = v;
    return true;
}

std::string shortError(const std::string& dbusError) {
    const size_t dot = dbusError.rfind('.');
    std::string s = dot == std::string::npos ? dbusError : dbusError.substr(dot + 1);
    if (s.empty()) s = "Failed";
    return s;
}

}  // namespace btagent
}  // namespace thimsy
