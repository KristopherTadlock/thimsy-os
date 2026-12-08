// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Record.h"

#include <cstring>

namespace thimsy {
namespace update {
namespace {

constexpr size_t kVersionOffset = 32;
constexpr size_t kVersionBytes = 64;
constexpr size_t kBootIdOffset = 96;
constexpr size_t kBootIdBytes = 40;

std::string text(const uint8_t* p, size_t max) {
    std::string out;
    for (size_t i = 0; i < max; i++) {
        const char c = (char)p[i];
        if (c == '\0') break;
        out.push_back(c >= 0x20 && c < 0x7f ? c : '?');
    }
    return out;
}

uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

}  // namespace

std::vector<uint8_t> Record::encode() const {
    std::vector<uint8_t> s(kRecordBytes, 0);
    const uint32_t st = (uint32_t)state;
    put32(&s[0], kRecordMagic0);
    put32(&s[4], kRecordMagic1);
    put32(&s[8], st);
    put32(&s[12], tries);
    put32(&s[16], kRecordFormat);
    put32(&s[20], flags);
    put32(&s[24], st ^ tries ^ kRecordCheckXor);
    const size_t n = version.size() < kVersionBytes - 1 ? version.size() : kVersionBytes - 1;
    memcpy(&s[kVersionOffset], version.data(), n);
    const size_t b = bootId.size() < kBootIdBytes - 1 ? bootId.size() : kBootIdBytes - 1;
    memcpy(&s[kBootIdOffset], bootId.data(), b);
    return s;
}

bool Record::decode(const uint8_t* sector, size_t len, Record* out) {
    if (len < kBootIdOffset + kBootIdBytes) return false;
    if (get32(sector) != kRecordMagic0 || get32(sector + 4) != kRecordMagic1) return false;
    const uint32_t st = get32(sector + 8), tries = get32(sector + 12);
    if (get32(sector + 24) != (st ^ tries ^ kRecordCheckXor)) return false;
    if (get32(sector + 16) != kRecordFormat) return false;
    if (st > (uint32_t)RecordState::Failed) return false;
    Record r;
    r.state = (RecordState)st;
    r.tries = tries;
    r.flags = get32(sector + 20);
    r.version = text(sector + kVersionOffset, kVersionBytes - 1);
    r.bootId = text(sector + kBootIdOffset, kBootIdBytes - 1);
    *out = r;
    return true;
}

}  // namespace update
}  // namespace thimsy
