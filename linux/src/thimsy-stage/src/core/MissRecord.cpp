// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/MissRecord.h"

#include <cstdio>

namespace thimsy {
namespace stage {
namespace {

constexpr size_t kMaxValue = 91;   // the store's limit for keys that are not ro.*

std::string hex8(uint32_t v) {
    char buf[9];
    snprintf(buf, sizeof buf, "%08x", static_cast<unsigned>(v));
    return buf;
}

}  // namespace

uint32_t fnv1a32(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

std::string keySlug(const std::string& s, size_t maxLen) {
    std::string out;
    for (char c : s) {
        if (out.size() >= maxLen) break;
        bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        out += keep ? c : '_';
    }
    return out.empty() ? std::string("x") : out;
}

std::string missKey(const LaunchInfo& launch) {
    if (launch.definition.empty()) return {};
    if (launch.port()) {
        const std::string script = launch.script();
        if (!script.empty())
            return std::string(kMissPrefix) + "port." + keySlug(baseName(script)) + "." + hex8(fnv1a32(script));
    }
    std::string key = std::string(kMissPrefix) + keySlug(launch.definition);
    if (!launch.rom.empty()) key += "." + keySlug(baseName(launch.rom)) + "." + hex8(fnv1a32(launch.rom));
    return key;
}

std::string missValue(const std::string& date, const std::string& reason) {
    std::string out = date;
    if (!reason.empty()) out += " " + reason;
    for (char& c : out) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u > 0x7e) c = '?';
    }
    if (out.size() > kMaxValue) out.resize(kMaxValue);
    return out;
}

}  // namespace stage
}  // namespace thimsy
