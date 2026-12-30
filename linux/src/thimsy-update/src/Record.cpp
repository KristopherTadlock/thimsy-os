// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Record.h"

#include <cstring>

#include "Hash.h"

namespace thimsy {
namespace update {
namespace {

constexpr size_t kSizes = 64, kShas = 96, kFrom = 224, kTo = 272, kLang = 320, kBootId = 328;
constexpr size_t kVersionBytes = 48, kLangBytes = 8, kBootIdBytes = 40;

std::string text(const uint8_t* p, size_t max) {
    std::string out;
    for (size_t i = 0; i < max && p[i]; i++) {
        const char c = (char)p[i];
        out.push_back(c >= 0x20 && c < 0x7f ? c : '?');
    }
    return out;
}

void putText(uint8_t* p, size_t bytes, const std::string& s) { memcpy(p, s.data(), s.size() < bytes ? s.size() : bytes - 1); }

uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

uint32_t swapped(uint32_t v) { return v >> 24 | (v >> 8 & 0xff00) | (v << 8 & 0xff0000) | v << 24; }

int hexDigit(char c) { return c >= '0' && c <= '9' ? c - '0' : c - 'a' + 10; }

void putSha(uint8_t* p, const std::string& hex) {
    if (!isSha256Hex(hex)) return;
    for (size_t i = 0; i < 32; i++) p[i] = (uint8_t)(hexDigit(hex[2 * i]) << 4 | hexDigit(hex[2 * i + 1]));
}

std::string getSha(const uint8_t* p) {
    static const char kHex[] = "0123456789abcdef";
    std::string s;
    bool any = false;
    for (size_t i = 0; i < 32; i++) {
        any = any || p[i];
        s.push_back(kHex[p[i] >> 4]);
        s.push_back(kHex[p[i] & 15]);
    }
    return any ? s : std::string();
}

}  // namespace

std::vector<uint8_t> Record::encode() const {
    std::vector<uint8_t> s(kRecordBytes, 0);
    const uint32_t words[] = {kRecordMagic0, kRecordMagic1, go, tries, nonce, otherwise,
                              (uint32_t)step, (uint32_t)result, (uint32_t)reason, attempts, good, flags,
                              oldHalf, newHalf};
    for (size_t i = 0; i < sizeof words / sizeof *words; i++) put32(&s[4 * i], words[i]);
    const uint64_t sizes[] = {bakSize, newSize, rootSize, bootSize};
    const std::string* const shas[] = {&bakSha, &newSha, &rootSha, &bootSha};
    for (size_t i = 0; i < 4; i++) {
        put32(&s[kSizes + 8 * i], (uint32_t)sizes[i]);
        put32(&s[kSizes + 8 * i + 4], (uint32_t)(sizes[i] >> 32));
        putSha(&s[kShas + 32 * i], *shas[i]);
    }
    putText(&s[kFrom], kVersionBytes, fromVersion);
    putText(&s[kTo], kVersionBytes, version);
    putText(&s[kLang], kLangBytes, language);
    putText(&s[kBootId], kBootIdBytes, bootId);
    const uint32_t crc = crc32(s.data(), kRecordCrcBytes);
    put32(&s[kRecordCrcBytes], swapped(crc));
    put32(&s[kRecordCrcBytes + 4], crc);
    return s;
}

bool Record::decode(const uint8_t* s, size_t len, Record* out) {
    if (len < kRecordBytes || get32(s) != kRecordMagic0 || get32(s + 4) != kRecordMagic1) return false;
    const uint32_t crc = crc32(s, kRecordCrcBytes);
    const uint32_t a = get32(s + kRecordCrcBytes), b = get32(s + kRecordCrcBytes + 4);
    if (a != crc && a != swapped(crc) && b != crc && b != swapped(crc)) return false;
    Record r;
    r.go = get32(s + 8);
    r.tries = get32(s + 12);
    r.nonce = get32(s + 16);
    r.otherwise = get32(s + 20);
    const uint32_t step = get32(s + 24), result = get32(s + 28), reason = get32(s + 32);
    if (r.go > 2 || (r.otherwise != 0 && r.otherwise != 2) || step > (uint32_t)Step::Restoring) return false;
    r.step = (Step)step;
    r.result = result <= (uint32_t)Result::NotInstalled ? (Result)result : Result::None;
    r.reason = reason <= (uint32_t)Reason::WriteFailed ? (Reason)reason : Reason::None;
    r.attempts = get32(s + 36);
    r.good = get32(s + 40);
    r.flags = get32(s + 44);
    r.oldHalf = get32(s + 48);
    r.newHalf = get32(s + 52);
    uint64_t* const sizes[] = {&r.bakSize, &r.newSize, &r.rootSize, &r.bootSize};
    std::string* const shas[] = {&r.bakSha, &r.newSha, &r.rootSha, &r.bootSha};
    for (size_t i = 0; i < 4; i++) {
        *sizes[i] = (uint64_t)get32(s + kSizes + 8 * i) | (uint64_t)get32(s + kSizes + 8 * i + 4) << 32;
        *shas[i] = getSha(s + kShas + 32 * i);
    }
    r.fromVersion = text(s + kFrom, kVersionBytes);
    r.version = text(s + kTo, kVersionBytes);
    r.language = text(s + kLang, kLangBytes);
    r.bootId = text(s + kBootId, kBootIdBytes);
    *out = r;
    return true;
}

void Record::enter(Step s) {
    step = s;
    go = s == Step::Idle ? 0 : s == Step::Trial ? 1 : 2;
    tries = s == Step::Ready || s == Step::Trial ? kTrialBoots : 0;
    otherwise = s == Step::Idle || s == Step::Ready ? 0 : 2;
}

bool readRecords(const Disk& disk, RecordPair* out, std::string* err) {
    std::vector<uint8_t> a(kRecordBytes), b(kRecordBytes);
    if (!disk.read(kRecordOffsetA, a.data(), a.size(), err) || !disk.read(kRecordOffsetB, b.data(), b.size(), err)) return false;
    RecordPair p;
    Record rb;
    p.goodA = Record::decode(a.data(), a.size(), &p.value);
    p.goodB = Record::decode(b.data(), b.size(), &rb);
    if (!p.goodA) p.value = p.goodB ? rb : Record();
    p.same = p.goodA && p.goodB && a == b;
    *out = p;
    return true;
}

bool writeRecords(Disk& disk, const Record& r, std::string* err) {
    std::vector<uint8_t> have(kRecordBytes);
    if (!disk.read(kRecordOffsetA, have.data(), have.size(), err)) return false;
    Record ignored;
    const bool aInUse = Record::decode(have.data(), have.size(), &ignored);
    const std::vector<uint8_t> want = r.encode();
    const uint64_t order[2] = {aInUse ? kRecordOffsetB : kRecordOffsetA, aInUse ? kRecordOffsetA : kRecordOffsetB};
    for (const uint64_t at : order) {
        if (!disk.write(at, want.data(), want.size(), err) || !disk.flush(err) ||
            !disk.read(at, have.data(), have.size(), err)) {
            return false;
        }
        if (have != want) {
            if (err) *err = "the update record reads back different";
            return false;
        }
    }
    return true;
}

const char* stepName(Step s) {
    static const char* const kNames[] = {"idle", "ready", "writing", "trial", "restoring"};
    return kNames[(uint32_t)s];
}

}  // namespace update
}  // namespace thimsy
