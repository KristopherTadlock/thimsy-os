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

#include "NanoOwnedFiles.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>

#include "NanoJson.h"

namespace android {
namespace nanoowned {

namespace {

// The sidecar's text. kMissing when there is none yet; kBad when it is a link, not a file, larger
// than kMaxSidecar or unreadable.
enum class Read : uint8_t { kOk, kMissing, kBad };
Read readSidecar(const std::string& path, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? Read::kMissing : Read::kBad;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (size_t)st.st_size <= kMaxSidecar;
    if (ok) {
        out->assign((size_t)st.st_size, '\0');
        size_t got = 0;
        while (got < out->size()) {
            const ssize_t r = read(fd, &(*out)[got], out->size() - got);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            got += (size_t)r;
        }
        ok = got == out->size();
    }
    close(fd);
    return ok ? Read::kOk : Read::kBad;
}

// The sidecar as an object: an empty one when there is none yet. False when it is there but cannot
// be used (kBad above, or it does not parse as an object): *v is then empty, and the writers below
// refuse to replace it, so one bad read never loses the migrations and records it holds.
bool load(const std::string& path, njson::Value* v) {
    std::string text;
    const Read r = readSidecar(path, &text);
    *v = njson::Value::makeObject();
    if (r == Read::kMissing) return true;
    njson::Value parsed;
    if (r != Read::kOk || !njson::parse(text, &parsed) || !parsed.isObject()) return false;
    *v = std::move(parsed);
    return true;
}

njson::Value load(const std::string& path) {
    njson::Value v;
    load(path, &v);
    return v;
}

bool writeSidecar(const std::string& path, const std::string& text) {
    // Never larger than a read takes: such a sidecar would read as unusable.
    if (text.size() > kMaxSidecar) return false;
    const std::string tmp = path + ".nanotmp";
    unlink(tmp.c_str());
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    size_t done = 0;
    bool ok = true;
    while (ok && done < text.size()) {
        const ssize_t w = write(fd, text.data() + done, text.size() - done);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) ok = false;
        else done += (size_t)w;
    }
    ok = ok && fsync(fd) == 0;
    if (close(fd) != 0) ok = false;
    if (ok && rename(tmp.c_str(), path.c_str()) != 0) ok = false;
    if (!ok) unlink(tmp.c_str());
    return ok;
}

}  // namespace

bool migrationDone(const std::string& path, const std::string& id, bool* usable) {
    njson::Value v;
    if (usable) *usable = true;
    // A sidecar that is there but cannot be read may well record it: a one-time change is not
    // repeated on a guess.
    if (!load(path, &v)) {
        if (usable) *usable = false;
        return true;
    }
    const njson::Value* m = v.find("migrations");
    // A "migrations" member that is not an object cannot say what was done: the same guess.
    if (m && !m->isObject()) {
        if (usable) *usable = false;
        return true;
    }
    return m && m->find(id) != nullptr;
}

bool migrationRecords(const std::string& path, const std::string& prefix, std::vector<MigrationRecord>* out) {
    out->clear();
    njson::Value v;
    if (!load(path, &v)) return false;
    const njson::Value* m = v.find("migrations");
    if (!m) return true;
    if (!m->isObject()) return false;
    for (const auto& kv : m->obj) {
        if (kv.first.compare(0, prefix.size(), prefix) != 0) continue;
        const njson::Value* files = kv.second.find("files");
        if (!files || !files->isArray()) {
            out->clear();
            return false;
        }
        MigrationRecord rec;
        rec.id = kv.first;
        for (const auto& f : files->arr) {
            if (!f.isString()) {
                out->clear();
                return false;
            }
            rec.files.push_back(f.str);
        }
        out->push_back(std::move(rec));
    }
    return true;
}

bool migrationFiles(const std::string& path, const std::string& prefix, std::vector<std::string>* out) {
    out->clear();
    std::vector<MigrationRecord> records;
    if (!migrationRecords(path, prefix, &records)) return false;
    for (auto& rec : records)
        for (auto& f : rec.files) out->push_back(std::move(f));
    return true;
}

bool recordMigration(const std::string& path, const std::string& id, const std::vector<std::string>& files,
                     const std::vector<std::string>& superseded) {
    njson::Value v;
    if (!load(path, &v)) return false;
    // A "migrations" member that is not an object is a sidecar that cannot be read as it is: left alone.
    if (const njson::Value* cur = v.find("migrations"); cur && !cur->isObject()) return false;
    v.set("version") = njson::Value::makeNumber(1);
    njson::Value& m = v.set("migrations");
    if (!m.isObject()) m = njson::Value::makeObject();
    njson::Value rec = njson::Value::makeObject();
    njson::Value list = njson::Value::makeArray();
    for (const auto& f : files) list.arr.push_back(njson::Value::makeString(f));
    rec.set("files") = list;
    for (const auto& old : superseded)
        for (auto it = m.obj.begin(); it != m.obj.end();)
            it = it->first == old ? m.obj.erase(it) : it + 1;
    m.set(id) = rec;
    return writeSidecar(path, njson::serialize(v, true) + "\n");
}

// ---- files Nano wrote whole ----

namespace {

bool recordFrom(const std::string& file, const njson::Value& v, FileRecord* out) {
    if (!v.isObject()) return false;
    FileRecord r;
    r.file = file;
    r.owner = v.getString("owner");
    r.sha256 = v.getString("sha256");
    if (const njson::Value* k = v.find("keys"); k && k->isArray())
        for (const auto& x : k->arr) if (x.isString()) r.keys.push_back(x.str);
    if (const njson::Value* k = v.find("values"); k && k->isObject())
        for (const auto& kv : k->obj) if (kv.second.isString()) r.values[kv.first] = kv.second.str;
    if (r.sha256.size() != 64) return false;
    *out = std::move(r);
    return true;
}

}  // namespace

bool fileRecord(const std::string& sidecar, const std::string& file, FileRecord* out) {
    const njson::Value v = load(sidecar);
    const njson::Value* files = v.find("files");
    const njson::Value* rec = files ? files->find(file) : nullptr;
    return rec && recordFrom(file, *rec, out);
}

std::vector<FileRecord> fileRecords(const std::string& sidecar, const std::string& owner) {
    std::vector<FileRecord> out;
    const njson::Value v = load(sidecar);
    const njson::Value* files = v.find("files");
    if (!files || !files->isObject()) return out;
    for (const auto& kv : files->obj) {
        FileRecord r;
        if (recordFrom(kv.first, kv.second, &r) && (owner.empty() || r.owner == owner)) out.push_back(std::move(r));
    }
    std::sort(out.begin(), out.end(), [](const FileRecord& a, const FileRecord& b) { return a.file < b.file; });
    return out;
}

bool recordFile(const std::string& sidecar, const FileRecord& r) { return recordFiles(sidecar, {r}); }

bool recordFiles(const std::string& sidecar, const std::vector<FileRecord>& rs) {
    for (const auto& r : rs)
        if (r.file.empty() || r.sha256.size() != 64) return false;
    if (rs.empty()) return true;
    njson::Value v;
    if (!load(sidecar, &v)) return false;
    v.set("version") = njson::Value::makeNumber(1);
    njson::Value& files = v.set("files");
    if (!files.isObject()) files = njson::Value::makeObject();
    for (const auto& r : rs) {
        if (!files.find(r.file) && files.obj.size() >= kMaxFiles) return false;
        njson::Value rec = njson::Value::makeObject();
        rec.set("owner") = njson::Value::makeString(r.owner);
        njson::Value keys = njson::Value::makeArray();
        for (const auto& k : r.keys) keys.arr.push_back(njson::Value::makeString(k));
        rec.set("keys") = keys;
        if (!r.values.empty()) {
            njson::Value values = njson::Value::makeObject();
            for (const auto& kv : r.values) values.set(kv.first) = njson::Value::makeString(kv.second);
            rec.set("values") = values;
        }
        rec.set("sha256") = njson::Value::makeString(r.sha256);
        files.set(r.file) = rec;
    }
    return writeSidecar(sidecar, njson::serialize(v, true) + "\n");
}

bool forgetFile(const std::string& sidecar, const std::string& file) {
    njson::Value v;
    if (!load(sidecar, &v)) return false;
    njson::Value* files = nullptr;
    for (auto& kv : v.obj)
        if (kv.first == "files") files = &kv.second;
    if (!files || !files->isObject()) return true;
    const size_t before = files->obj.size();
    files->obj.erase(std::remove_if(files->obj.begin(), files->obj.end(),
                                    [&](const std::pair<std::string, njson::Value>& kv) { return kv.first == file; }),
                     files->obj.end());
    if (files->obj.size() == before) return true;
    return writeSidecar(sidecar, njson::serialize(v, true) + "\n");
}

bool ownsText(const std::string& sidecar, const std::string& file, const std::string& text) {
    FileRecord r;
    return fileRecord(sidecar, file, &r) && r.sha256 == sha256Hex(text);
}

// ---- SHA-256 (FIPS 180-4) ----

namespace {

constexpr uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void block(uint32_t h[8], const unsigned char* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t t1 = k + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK[i] + w[i];
        const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}

}  // namespace

std::string sha256Hex(const std::string& data) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const unsigned char* p = (const unsigned char*)data.data();
    const size_t n = data.size();
    size_t i = 0;
    for (; i + 64 <= n; i += 64) block(h, p + i);
    unsigned char tail[128] = {};
    const size_t rest = n - i;
    memcpy(tail, p + i, rest);
    tail[rest] = 0x80;
    const size_t len = rest + 1 + 8 <= 64 ? 64 : 128;
    const uint64_t bits = (uint64_t)n * 8;
    for (int b = 0; b < 8; b++) tail[len - 1 - b] = (unsigned char)(bits >> (8 * b));
    block(h, tail);
    if (len == 128) block(h, tail + 64);
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (uint32_t x : h)
        for (int s = 28; s >= 0; s -= 4) out += kHex[(x >> s) & 15];
    return out;
}

}  // namespace nanoowned
}  // namespace android
