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

#include "NanoM64Library.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>

#include "platform/seams/StorageNames.h"

namespace android {
namespace nanom64 {

namespace {

const char kTree[] = "content://com.android.externalstorage.documents/tree/";

std::string lower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// String.trim(): the characters up to U+0020 cut at both ends (UTF-8 bytes of other characters are all
// above 0x7F, so a byte test is the same).
std::string javaTrim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= 0x20) a++;
    while (b > a && (unsigned char)s[b - 1] <= 0x20) b--;
    return s.substr(a, b - a);
}

// As Uri.encode: everything but letters, digits and _-!.~'()* as %XX of its UTF-8 bytes.
std::string uriEncode(const std::string& s) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string u;
    for (unsigned char c : s) {
        if (isalnum(c) || strchr("_-!.~'()*", c)) u += (char)c;
        else { u += '%'; u += kHex[c >> 4]; u += kHex[c & 15]; }
    }
    return u;
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string pctDecode(const std::string& s, bool plus) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && hexVal(s[i + 1]) >= 0 && hexVal(s[i + 2]) >= 0) {
            out += (char)(hexVal(s[i + 1]) * 16 + hexVal(s[i + 2]));
            i += 2;
        } else if (plus && s[i] == '+') {
            out += ' ';
        } else {
            out += s[i];
        }
    }
    return out;
}

std::string toHex(const std::string& s) {
    static const char kHex[] = "0123456789abcdef";
    std::string h;
    for (unsigned char c : s) { h += kHex[c >> 4]; h += kHex[c & 15]; }
    return h;
}

bool fromHex(const std::string& h, std::string* out) {
    if (h.size() % 2) return false;
    out->clear();
    for (size_t i = 0; i < h.size(); i += 2) {
        const int a = hexVal(h[i]), b = hexVal(h[i + 1]);
        if (a < 0 || b < 0) return false;
        *out += (char)(a * 16 + b);
    }
    return true;
}

std::vector<std::string> splitTabs(const std::string& line) {
    std::vector<std::string> f;
    size_t a = 0;
    for (;;) {
        const size_t b = line.find('\t', a);
        f.push_back(line.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return f;
}

std::vector<std::string> splitBy(const std::string& s, char sep) {
    std::vector<std::string> f;
    size_t a = 0;
    for (;;) {
        const size_t b = s.find(sep, a);
        f.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return f;
}

std::vector<std::string> splitLines(const std::string& t) {
    std::vector<std::string> v;
    size_t a = 0;
    while (a < t.size()) {
        const size_t b = t.find('\n', a);
        if (b == std::string::npos) { v.push_back(t.substr(a)); break; }
        v.push_back(t.substr(a, b - a));
        a = b + 1;
    }
    return v;
}

// The 20 country codes CountryCode.java knows; any other byte is UNKNOWN (-1).
int countryOf(uint8_t b) {
    static const uint8_t kKnown[] = {0xFF, 0x00, 0x07, 0x41, 0x44, 0x45, 0x46, 0x49, 0x4a, 0x4b,
                                     0x51, 0x53, 0x55, 0x59, 0x50, 0x58, 0x20, 0x21, 0x38, 0x70};
    for (uint8_t k : kKnown)
        if (k == b) return (int)(int8_t)b;
    return -1;
}

uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

void putUtf8(std::string* out, uint32_t cp) {
    if (cp < 0x80) *out += (char)cp;
    else if (cp < 0x800) { *out += (char)(0xC0 | cp >> 6); *out += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        *out += (char)(0xE0 | cp >> 12); *out += (char)(0x80 | ((cp >> 6) & 0x3F)); *out += (char)(0x80 | (cp & 0x3F));
    } else {
        *out += (char)(0xF0 | cp >> 18); *out += (char)(0x80 | ((cp >> 12) & 0x3F));
        *out += (char)(0x80 | ((cp >> 6) & 0x3F)); *out += (char)(0x80 | (cp & 0x3F));
    }
}

bool readFull(int fd, uint8_t* buf, size_t n, off_t at, size_t* got) {
    size_t total = 0;
    while (total < n) {
        const ssize_t r = pread(fd, buf + total, n - total, at + (off_t)total);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return false;
        if (r == 0) break;
        total += (size_t)r;
    }
    *got = total;
    return true;
}

std::string baseName(const std::string& p) {
    const size_t sl = p.find_last_of('/');
    return sl == std::string::npos ? p : p.substr(sl + 1);
}

// A control character (a line break above all) would break the one line a value has in romInfoCache.cfg.
bool hasControl(const std::string& s) {
    return std::any_of(s.begin(), s.end(), [](char c) { return (unsigned char)c < 0x20 || c == 0x7f; });
}

}  // namespace

// ---- header ----

std::string javaString(const uint8_t* b, size_t n) {
    std::string out;
    size_t i = 0;
    while (i < n) {
        const uint8_t c = b[i];
        if (c < 0x80) { out += (char)c; i++; continue; }
        int need = 0;
        uint32_t cp = 0;
        uint8_t lo = 0x80, hi = 0xBF;
        if (c >= 0xC2 && c <= 0xDF) { need = 1; cp = c & 0x1F; }
        else if (c >= 0xE0 && c <= 0xEF) {
            need = 2; cp = c & 0x0F;
            if (c == 0xE0) lo = 0xA0;
            if (c == 0xED) hi = 0x9F;
        } else if (c >= 0xF0 && c <= 0xF4) {
            need = 3; cp = c & 0x07;
            if (c == 0xF0) lo = 0x90;
            if (c == 0xF4) hi = 0x8F;
        } else {
            putUtf8(&out, 0xFFFD);   // a byte no sequence starts with
            i++;
            continue;
        }
        size_t j = i + 1;
        bool ok = true;
        for (int k = 0; k < need; k++, j++) {
            const uint8_t lim0 = k == 0 ? lo : 0x80, lim1 = k == 0 ? hi : 0xBF;
            if (j >= n || b[j] < lim0 || b[j] > lim1) { ok = false; break; }
            cp = cp << 6 | (b[j] & 0x3F);
        }
        // An ill-formed sequence: one U+FFFD for its longest valid start, the next byte read again.
        putUtf8(&out, ok ? cp : 0xFFFD);
        i = j;
    }
    return javaTrim(out);
}

Header parseHeader(const uint8_t* buf, size_t n) {
    Header h;
    if (!buf || n < kHeaderSize) return h;   // RomHeader reads none from a file shorter than its header
    uint8_t b[kHeaderSize];
    memcpy(b, buf, kHeaderSize);
    if (b[0] == 0x37) {   // .v64: byte-swapped
        for (size_t i = 0; i < kHeaderSize; i += 2) std::swap(b[i], b[i + 1]);
    } else if (b[0] == 0x40) {   // .n64: word-swapped
        for (size_t i = 0; i < kHeaderSize; i += 4) { std::swap(b[i], b[i + 3]); std::swap(b[i + 1], b[i + 2]); }
    }
    char crc[24];
    snprintf(crc, sizeof(crc), "%08X %08X", be32(b + 0x10), be32(b + 0x14));
    h.crc = crc;
    h.name = javaString(b + 0x20, 0x14);
    h.country = countryOf(b[0x3E]);
    h.valid = b[0] == 0x80 && b[1] == 0x37 && b[2] == 0x12 && b[3] == 0x40;
    if (b[4] == 0x10 && b[0x18] == 0xff && b[0x19] == 0xff && b[0x1a] == 0xff && b[0x1b] == 0xff &&
        b[0xe6] == 0xff && b[0xe7] == 0xff) {
        const uint32_t id = be32(b);
        h.ndd = true;
        if (id == 0xe848d316u) h.country = 0x4a;        // Japan
        else if (id == 0x2263ee56u) h.country = 0x45;   // USA
        else if (id == 0) h.country = 0x07;             // development (BETA)
        else { h.country = -1; h.ndd = false; }
        h.name.clear();   // RomHeader: tempName = "" for the disk pattern, even for an ID it does not know
    }
    return h;
}

// ---- MD5 (RFC 1321), fed as computeMd5 reads: 1 MiB at a time, each read swapped in place ----

namespace {
const uint32_t kK[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
const int kS[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                    14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                    4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
}  // namespace

// 4 spare bytes: the app's swap loops of a last read that is not a whole number of words touch up to
// 3 bytes past it, inside its array.
RomMd5::RomMd5() : mBuf(kMd5Chunk + 4, 0) {
    mState[0] = 0x67452301; mState[1] = 0xefcdab89; mState[2] = 0x98badcfe; mState[3] = 0x10325476;
}

void RomMd5::md5Block(const uint8_t* p) {
    uint32_t m[16];
    for (int i = 0; i < 16; i++) m[i] = le32(p + 4 * i);
    uint32_t a = mState[0], b = mState[1], c = mState[2], d = mState[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f;
        int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
        else { f = c ^ (b | ~d); g = (7 * i) % 16; }
        const uint32_t t = d;
        d = c;
        c = b;
        const uint32_t x = a + f + kK[i] + m[g];
        b = b + (x << kS[i] | x >> (32 - kS[i]));
        a = t;
    }
    mState[0] += a; mState[1] += b; mState[2] += c; mState[3] += d;
}

void RomMd5::md5Update(const uint8_t* d, size_t n) {
    mLen += n;
    while (n > 0) {
        const size_t take = std::min(n, (size_t)64 - mBlockFill);
        memcpy(mBlock + mBlockFill, d, take);
        mBlockFill += take;
        d += take;
        n -= take;
        if (mBlockFill == 64) { md5Block(mBlock); mBlockFill = 0; }
    }
}

void RomMd5::chunk(size_t count) {
    uint8_t* b = mBuf.data();
    if (mFirst == 0x37) {
        for (size_t i = 0; i < count; i += 2) std::swap(b[i], b[i + 1]);
    } else if (mFirst == 0x40) {
        for (size_t i = 0; i < count; i += 4) { std::swap(b[i], b[i + 3]); std::swap(b[i + 1], b[i + 2]); }
    }
    md5Update(b, count);
}

void RomMd5::update(const uint8_t* data, size_t n) {
    if (n > 0 && mFirst < 0) mFirst = data[0];
    while (n > 0) {
        const size_t take = std::min(n, kMd5Chunk - mFill);
        memcpy(mBuf.data() + mFill, data, take);
        mFill += take;
        data += take;
        n -= take;
        if (mFill == kMd5Chunk) { chunk(kMd5Chunk); mFill = 0; }
    }
}

std::string RomMd5::finish() {
    if (mFill > 0) chunk(mFill);
    mFill = 0;
    const uint64_t bits = mLen * 8;
    const uint8_t pad = 0x80;
    md5Update(&pad, 1);
    const uint8_t zero = 0;
    while (mBlockFill != 56) md5Update(&zero, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (8 * i));
    md5Update(len, 8);
    static const char kHex[] = "0123456789ABCDEF";
    std::string h;
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 4; k++) {
            const uint8_t v = (uint8_t)(mState[i] >> (8 * k));
            h += kHex[v >> 4];
            h += kHex[v & 15];
        }
    return h;
}

std::string RomMd5::plain(const std::string& bytes) {
    RomMd5 m;
    m.mFirst = 0;   // no byte order
    m.update((const uint8_t*)bytes.data(), bytes.size());
    return lower(m.finish());
}

// ---- files ----

namespace {

// A zip's members as its central directory lists them.
struct ZipEntry {
    std::string name;
    uint16_t flags = 0, method = 0;
    uint32_t crc = 0, csize = 0, usize = 0, local = 0;
};

// kBad: the zip is damaged or of a kind not read here (the same next time). kUnread: the drive did not answer
// (nothing is known about the file: read again next time).
enum class Feed { kDone, kStopped, kBad, kUnread };

Feed zipDirectory(int fd, off_t size, std::vector<ZipEntry>* out) {
    const size_t tail = (size_t)std::min<off_t>(size, 65535 + 22);
    std::vector<uint8_t> t(tail);
    size_t got = 0;
    if (!readFull(fd, t.data(), tail, size - (off_t)tail, &got)) return Feed::kUnread;
    if (got != tail || tail < 22) return Feed::kBad;
    size_t eocd = std::string::npos;
    for (size_t i = tail - 22 + 1; i-- > 0;)
        if (le32(&t[i]) == 0x06054b50) { eocd = i; break; }
    if (eocd == std::string::npos) return Feed::kBad;
    const uint16_t count = le16(&t[eocd + 10]);
    const uint32_t cdSize = le32(&t[eocd + 12]), cdOff = le32(&t[eocd + 16]);
    if (count == 0xFFFF || cdSize == 0xFFFFFFFFu || cdOff == 0xFFFFFFFFu) return Feed::kBad;   // zip64
    if ((off_t)cdOff + (off_t)cdSize > size || cdSize > (64u << 20)) return Feed::kBad;
    std::vector<uint8_t> cd(cdSize);
    if (!readFull(fd, cd.data(), cdSize, cdOff, &got)) return Feed::kUnread;
    if (got != cdSize) return Feed::kBad;
    size_t p = 0;
    for (uint16_t i = 0; i < count; i++) {
        if (p + 46 > cd.size() || le32(&cd[p]) != 0x02014b50) return Feed::kBad;
        ZipEntry e;
        e.flags = le16(&cd[p + 8]);
        e.method = le16(&cd[p + 10]);
        e.crc = le32(&cd[p + 16]);
        e.csize = le32(&cd[p + 20]);
        e.usize = le32(&cd[p + 24]);
        const uint16_t nl = le16(&cd[p + 28]), xl = le16(&cd[p + 30]), cl = le16(&cd[p + 32]);
        e.local = le32(&cd[p + 42]);
        if (p + 46 + nl > cd.size()) return Feed::kBad;
        e.name.assign((const char*)&cd[p + 46], nl);
        if (e.csize == 0xFFFFFFFFu || e.usize == 0xFFFFFFFFu || e.local == 0xFFFFFFFFu) return Feed::kBad;
        out->push_back(e);
        p += 46 + (size_t)nl + xl + cl;
    }
    return Feed::kDone;
}

// The entry's bytes to sink, until sink says enough (false).
Feed zipRead(int fd, off_t size, const ZipEntry& e, const std::function<bool()>& stop,
             const std::function<bool(const uint8_t*, size_t)>& sink) {
    uint8_t lh[30];
    size_t got = 0;
    if (!readFull(fd, lh, 30, e.local, &got)) return Feed::kUnread;
    if (got != 30 || le32(lh) != 0x04034b50) return Feed::kBad;
    const off_t data = (off_t)e.local + 30 + le16(lh + 26) + le16(lh + 28);
    if (data + (off_t)e.csize > size) return Feed::kBad;
    std::vector<uint8_t> in(256u << 10), outb(256u << 10);
    off_t at = data;
    uint64_t left = e.csize;
    if (e.method == 0) {
        while (left > 0) {
            if (stop && stop()) return Feed::kStopped;
            const size_t n = (size_t)std::min<uint64_t>(left, in.size());
            if (!readFull(fd, in.data(), n, at, &got)) return Feed::kUnread;
            if (got != n) return Feed::kBad;
            at += (off_t)n;
            left -= n;
            if (!sink(in.data(), n)) return Feed::kDone;
        }
        return Feed::kDone;
    }
    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return Feed::kBad;
    Feed res = Feed::kDone;
    bool end = false;
    while (!end) {
        if (stop && stop()) { res = Feed::kStopped; break; }
        if (zs.avail_in == 0) {
            if (left == 0) { res = Feed::kBad; break; }   // the data ended before the stream did
            const size_t n = (size_t)std::min<uint64_t>(left, in.size());
            if (!readFull(fd, in.data(), n, at, &got)) { res = Feed::kUnread; break; }
            if (got != n) { res = Feed::kBad; break; }
            at += (off_t)n;
            left -= n;
            zs.next_in = in.data();
            zs.avail_in = (uInt)n;
        }
        zs.next_out = outb.data();
        zs.avail_out = (uInt)outb.size();
        const int r = inflate(&zs, Z_NO_FLUSH);
        if (r != Z_OK && r != Z_STREAM_END && r != Z_BUF_ERROR) { res = Feed::kBad; break; }
        const size_t produced = outb.size() - zs.avail_out;
        if (produced > 0 && !sink(outb.data(), produced)) break;
        if (r == Z_STREAM_END) end = true;
        else if (r == Z_BUF_ERROR && produced == 0 && zs.avail_in != 0) { res = Feed::kBad; break; }
    }
    inflateEnd(&zs);
    return res;
}

// The largest N64 cartridge is 64 MB (a 64DD disk is about as big): twice that is no game, whatever its first
// bytes say, and Nano's own start refuses it too (mupenRomMeta).
constexpr uint64_t kMaxRomBytes = 128ull << 20;

}  // namespace

bool scanFile(const std::string& path, const std::function<bool()>& stop, Scan* out) {
    *out = Scan();
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { close(fd); return false; }
    uint8_t head[kHeaderSize];
    size_t got = 0;
    if (!readFull(fd, head, kHeaderSize, 0, &got)) { close(fd); return false; }
    bool ok = true;
    if (got == kHeaderSize) {
        const Header h = parseHeader(head, got);
        if ((h.valid || h.ndd) && (uint64_t)st.st_size > kMaxRomBytes) {
            out->kind = 'U';   // not read to its end: a stop would start it again from the first byte at every run
        } else if (h.valid || h.ndd) {
            RomMd5 md5;
            std::vector<uint8_t> buf(kMd5Chunk);
            off_t at = 0;
            for (;;) {
                if (stop && stop()) { ok = false; break; }
                size_t n = 0;
                if (!readFull(fd, buf.data(), buf.size(), at, &n)) { ok = false; break; }
                if (n == 0) break;
                md5.update(buf.data(), n);
                at += (off_t)n;
            }
            if (ok) {
                out->kind = 'R';
                out->items.push_back(Item{std::string(), md5.finish(), h});
            }
        } else if (head[0] == 0x50 && head[1] == 0x4b && head[2] == 0x03 && head[3] == 0x04) {
            std::vector<ZipEntry> entries;
            const Feed listed = zipDirectory(fd, st.st_size, &entries);
            if (listed == Feed::kUnread) {
                ok = false;
            } else if (listed != Feed::kDone) {
                out->kind = 'U';
            } else {
                out->kind = 'Z';
                int misses = 0;
                // Bounds (review54): an entry inflating past kMaxRomBytes, or a zip past 1 GB in all, is not a
                // ROM collection (entries can share one deflate bomb): listed by the app's own scan only, and
                // cached, so it is not read again at every run.
                constexpr uint64_t kMaxZipBytes = 1ull << 30;
                uint64_t zipBytes = 0;
                bool tooBig = false;
                bool unnamed = false;   // a ROM left out for its name
                // The look ends early: the ROMs before stand, what the rest holds is not known.
                auto cutShort = [out] { out->kind = out->items.empty() ? 'U' : 'z'; };
                for (const auto& e : entries) {
                    if (misses >= 10) break;   // cacheZipFast's maxChances
                    if ((e.flags & 1) || (e.method != 0 && e.method != 8)) {
                        // The app's reader throws on it and gives up on the rest of the zip.
                        cutShort();
                        break;
                    }
                    std::string first;   // the entry's first bytes, up to a header's worth
                    Header hdr;
                    RomMd5 md5;
                    bool rom = false, decided = false;
                    uint64_t entryBytes = 0;
                    uLong crc = crc32(0, nullptr, 0);
                    const Feed f = zipRead(fd, st.st_size, e, stop, [&](const uint8_t* d, size_t n) {
                        entryBytes += n;
                        zipBytes += n;
                        crc = crc32(crc, d, (uInt)n);
                        if (entryBytes > kMaxRomBytes || zipBytes > kMaxZipBytes) {
                            tooBig = true;
                            return false;
                        }
                        if (!decided) {
                            const size_t take = std::min(n, kHeaderSize - first.size());
                            first.append((const char*)d, take);
                            if (first.size() < kHeaderSize) return true;
                            decided = true;
                            hdr = parseHeader((const uint8_t*)first.data(), first.size());
                            rom = hdr.valid || hdr.ndd;
                            if (!rom) return false;   // only its header is read, as the app does
                            md5.update((const uint8_t*)first.data(), first.size());
                            if (n > take) md5.update(d + take, n - take);
                            return true;
                        }
                        md5.update(d, n);
                        return true;
                    });
                    if (f == Feed::kStopped || f == Feed::kUnread) { ok = false; break; }
                    if (tooBig) {
                        out->items.clear();
                        out->kind = 'U';
                        break;
                    }
                    if (f == Feed::kBad) {
                        cutShort();
                        break;
                    }
                    if (!decided && first.size() >= 4) {
                        // A short entry: extractRomHeader keeps zeros after what it read; the MD5 is of
                        // the bytes there are.
                        std::string padded = first;
                        padded.resize(kHeaderSize, '\0');
                        hdr = parseHeader((const uint8_t*)padded.data(), padded.size());
                        rom = hdr.valid || hdr.ndd;
                        if (rom) md5.update((const uint8_t*)first.data(), first.size());
                    }
                    if (!rom) { misses++; continue; }
                    // Read whole, but not what was packed: a damaged ROM, listed under an MD5 no game has.
                    if (entryBytes != e.usize || (uint32_t)crc != e.crc) {
                        cutShort();
                        break;
                    }
                    // The entry's name goes into romInfoCache.cfg as a value on one line: a name with a
                    // line break or another control character would break the file (review54). An empty name,
                    // one with spaces at its ends, or one that is not UTF-8 is read back as another name, and
                    // the app would look for that one in the zip.
                    Item it;
                    it.entry = baseName(e.name);
                    if (it.entry.empty() || hasControl(e.name) ||
                        javaString((const uint8_t*)it.entry.data(), it.entry.size()) != it.entry) {
                        unnamed = true;
                        misses++;
                        continue;
                    }
                    misses = 0;
                    it.header = hdr;
                    it.md5 = md5.finish();
                    out->items.push_back(it);
                }
                if (unnamed && out->items.empty()) out->kind = 'U';   // it holds a ROM: left to the app
            }
        } else if (head[0] == 0x7a && head[1] == 0x37 && head[2] == 0xaf && head[3] == 0xbc) {
            out->kind = 'U';   // a 7z: listed by the app's own scan only
        }
    }
    close(fd);
    return ok;
}

Cache parseCache(const std::string& text) {
    Cache c;
    for (const auto& line : splitLines(text)) {
        const auto f = splitTabs(line);
        if (f.size() < 4 || f[3].size() != 1 || (f.size() - 4) % 6 != 0) continue;
        CacheEntry e;
        char* end = nullptr;
        e.size = strtoll(f[1].c_str(), &end, 10);
        if (!end || *end) continue;
        e.mtime = strtoll(f[2].c_str(), &end, 10);
        if (!end || *end) continue;
        e.scan.kind = f[3][0];
        bool good = std::string("RZzNU").find(e.scan.kind) != std::string::npos;
        for (size_t i = 4; good && i < f.size(); i += 6) {
            Item it;
            std::string name;
            good = fromHex(f[i], &it.entry) && f[i + 1].size() == 32 && fromHex(f[i + 5], &name) &&
                   (f[i + 4] == "V" || f[i + 4] == "D");
            // A cache from before review54 can hold an entry with a line break in its name: read again.
            good = good && !hasControl(it.entry);
            if (!good) break;
            it.md5 = f[i + 1];
            it.header.crc = f[i + 2];
            it.header.country = atoi(f[i + 3].c_str());
            it.header.valid = f[i + 4] == "V";
            it.header.ndd = f[i + 4] == "D";
            it.header.name = name;
            e.scan.items.push_back(it);
        }
        if (good) c[f[0]] = e;
    }
    return c;
}

std::string cacheText(const Cache& cache) {
    std::string t;
    for (const auto& kv : cache) {
        if (kv.first.find_first_of("\t\n") != std::string::npos) continue;
        t += kv.first + "\t" + std::to_string(kv.second.size) + "\t" + std::to_string(kv.second.mtime) + "\t" +
             kv.second.scan.kind;
        for (const auto& it : kv.second.scan.items)
            t += "\t" + toHex(it.entry) + "\t" + it.md5 + "\t" + it.header.crc + "\t" + std::to_string(it.header.country) +
                 "\t" + (it.header.ndd ? "D" : "V") + "\t" + toHex(it.header.name);
        t += "\n";
    }
    return t;
}

// ---- romInfoCache.cfg ----

namespace {

enum class LineKind { kGarbage, kParam, kSection, kStop };

// One line as ConfigSection's reader takes it: key and value of a parameter (value "" = an empty
// assignment, ignored), the name of a section.
LineKind classify(const std::string& raw, std::string* key, std::string* value) {
    std::string s = javaTrim(raw);
    if (s.empty() || s[0] == '#' || s[0] == ';' || (s.size() > 1 && s.compare(0, 2, "//") == 0)) return LineKind::kGarbage;
    const size_t eq = s.find('=');
    if (eq != std::string::npos) {
        if (eq < 1) return LineKind::kStop;
        if (eq < s.size() - 1) {
            *key = javaTrim(s.substr(0, eq));
            if (key->empty()) return LineKind::kStop;
            *value = javaTrim(s.substr(eq + 1));
        } else {
            key->clear();
            value->clear();
        }
        return LineKind::kParam;
    }
    if (s.find('[') != std::string::npos) {
        if (s.size() < 3 || s.find(']') == std::string::npos) return LineKind::kStop;
        const size_t x = s.find('['), y = s.find(']');
        if (y <= x + 1) return LineKind::kStop;
        *key = javaTrim(s.substr(x + 1, y - x - 1));
        // An empty name ends the reader's loop (TextUtils.isEmpty(nextName)).
        return key->empty() ? LineKind::kStop : LineKind::kSection;
    }
    return LineKind::kStop;
}

}  // namespace

bool parseCfg(const std::string& text, std::vector<Section>* out, std::string* why) {
    out->clear();
    out->push_back(Section());
    size_t n = 0;
    for (const auto& raw : splitLines(text)) {
        n++;
        std::string line = raw;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find('\r') != std::string::npos) {
            *why = "line " + std::to_string(n) + " has a line end M64Plus FZ reads differently";
            return false;
        }
        std::string k, v;
        switch (classify(line, &k, &v)) {
            case LineKind::kStop:
                *why = "M64Plus FZ stops reading romInfoCache.cfg at line " + std::to_string(n);
                return false;
            case LineKind::kSection: {
                Section s;
                s.name = k;
                s.lines.push_back(raw);
                out->push_back(s);
                break;
            }
            default:
                out->back().lines.push_back(raw);
        }
    }
    return true;
}

std::string cfgValue(const Section& s, const std::string& key) {
    std::string v;
    for (size_t i = s.name.empty() ? 0 : 1; i < s.lines.size(); i++) {
        std::string k, val;
        std::string line = s.lines[i];
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (classify(line, &k, &val) == LineKind::kParam && k == key && !val.empty()) v = val;
    }
    return v;
}

std::string cfgText(const std::vector<Section>& sections) {
    std::string t;
    for (const auto& s : sections)
        for (const auto& l : s.lines) t += l + "\n";
    return t;
}

// ---- one save folder however the game is started ----

std::string listCountry(const Item& it) {
    if (it.entry.empty() && it.header.valid) return "0";   // started by Nano directly: the app reads 0
    return std::to_string(it.header.country);
}

std::string launchHeaderName(const std::string& cfgText, const std::string& md5, const std::string& header) {
    std::vector<Section> secs;
    std::string why;
    parseCfg(cfgText, &secs, &why);   // as far as the app reads it
    const Section* last = nullptr;
    for (size_t i = 1; i < secs.size(); i++)
        if (secs[i].name == md5) last = &secs[i];
    if (!last) return header;
    const std::string h = cfgValue(*last, "headerName");
    return h.empty() ? cfgValue(*last, "goodName") : h;
}

std::string gameDataName(const std::string& headerName, int country, const std::string& md5) {
    std::string h;
    for (char c : headerName)
        if (!strchr("/\\*?|<>\":", c) || c == '\0') h += c;
    static const struct { int code; const char* text; } kText[] = {
        {0x00, "(Demo)"}, {0x07, "(Beta)"}, {0x41, "(JU)"}, {0x44, "(G)"}, {0x45, "(U)"}, {0x46, "(F)"},
        {0x49, "(I)"}, {0x4a, "(J)"}, {0x4b, "(K)"}, {0x51, "(JK)"}, {0x53, "(S)"}, {0x55, "(A)"}, {0x59, "(A)"},
        {0x50, "(E)"}, {0x58, "(E)"}, {0x20, "(E)"}, {0x21, "(E)"}, {0x38, "(E)"}, {0x70, "(E)"}};
    const char* sym = "(Unknown)";
    for (const auto& k : kText)
        if ((int)(int8_t)k.code == (int)(int8_t)country) sym = k.text;
    return h + " " + sym + " " + md5;
}

// ---- what Nano writes ----

std::string documentUri(const nanoromseed::Folder& tree, const std::string& rel) {
    return nanoromseed::folderUri(tree) + "/document/" + uriEncode(tree.volume + ":" + tree.rel + "/" + rel);
}

bool documentOf(const std::string& uri, nanoromseed::Folder* file) {
    if (uri.compare(0, strlen(kTree), kTree) != 0) return false;
    const size_t d = uri.find("/document/", strlen(kTree));
    if (d == std::string::npos) return false;
    const std::string id = pctDecode(uri.substr(d + 10), false);
    const size_t colon = id.find(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= id.size()) return false;
    file->volume = id.substr(0, colon);
    file->rel = id.substr(colon + 1);
    return true;
}

std::string urlDecode(const std::string& s) { return pctDecode(s, true); }

std::string gameKey(const nanoromseed::Folder& file) {
    std::string rel = file.rel;
    while (!rel.empty() && rel.front() == '/') rel.erase(0, 1);
    while (!rel.empty() && rel.back() == '/') rel.pop_back();
    if (file.volume.empty() || rel.empty()) return std::string();
    return lower(file.volume) + ":" + lower(rel);
}

std::string gameKey(const std::string& path) {
    const std::string volume = nanoromseed::volumeOf(path);
    if (volume.empty()) return std::string();
    const nanoseam::storage::Names& names = nanoseam::storage::names();
    std::string rest;
    if (volume == "primary") {
        for (const char* pre : names.internalWithSelf)
            if (path.compare(0, strlen(pre), pre) == 0) { rest = path.substr(strlen(pre)); break; }
    } else {
        const char* pre = path.compare(0, strlen(names.volumesRaw), names.volumesRaw) == 0 ? names.volumesRaw
                                                                                          : names.volumes;
        const size_t sl = path.find('/', strlen(pre));
        if (sl != std::string::npos) rest = path.substr(sl + 1);
    }
    if (rest.find("/../") != std::string::npos || rest.compare(0, 3, "../") == 0) return std::string();
    return gameKey(nanoromseed::Folder{volume, rest});
}

namespace {

// Control characters out (a value is one line), the ends trimmed as the app's reader trims them.
std::string oneLine(const std::string& s) {
    std::string o;
    for (unsigned char c : s) o += (char)(c < 0x20 || c == 0x7f ? ' ' : c);
    return javaTrim(o);
}

// The groups "(...)" (when tags) and "[...]" out, spaces collapsed.
std::string dropGroups(const std::string& s, bool round) {
    std::string o;
    int depthRound = 0, depthSquare = 0;
    for (char c : s) {
        if (c == '[') { depthSquare++; continue; }
        if (c == ']' && depthSquare > 0) { depthSquare--; continue; }
        if (round && c == '(') { depthRound++; continue; }
        if (round && c == ')' && depthRound > 0) { depthRound--; continue; }
        if (depthSquare == 0 && depthRound == 0) o += c;
    }
    std::string t;
    for (char c : o) {
        if (c == ' ' && (t.empty() || t.back() == ' ')) continue;
        t += c;
    }
    return javaTrim(t);
}

}  // namespace

void namesFor(const std::string& title, const std::string& fileName, std::string* goodName, std::string* baseName) {
    const std::string t = oneLine(title);
    if (!t.empty()) {
        *goodName = t;
        *baseName = dropGroups(t, true);
        if (baseName->empty()) *baseName = t;
        return;
    }
    std::string stem = fileName;
    const size_t dot = stem.find_last_of('.');
    if (dot != std::string::npos && dot > 0) stem = stem.substr(0, dot);
    stem = oneLine(stem);
    *goodName = dropGroups(stem, false);
    if (goodName->empty()) *goodName = stem;
    *baseName = dropGroups(stem, true);
    if (baseName->empty()) *baseName = *goodName;
}

const std::vector<std::string>& ownedKeys() {
    static const std::vector<std::string> kKeys = {"goodName", "baseName", "romPathUri", "zipPathUri", "artPath",
                                                   "crc", "headerName", "countryCode"};
    return kKeys;
}

std::string wantValue(const Want& w, const std::string& key, const std::string& appArtDir) {
    if (key == "goodName") return w.goodName;
    if (key == "baseName") return w.baseName;
    if (key == "romPathUri") return w.romPathUri;
    if (key == "zipPathUri") return w.zipPathUri;
    if (key == "artPath") return w.artName.empty() ? std::string() : appArtDir + "/" + w.artName;
    if (key == "crc") return w.crc;
    if (key == "headerName") return w.headerName;
    if (key == "countryCode") return w.countryCode;
    return std::string();
}

std::string fingerprint(const Section& s) {
    uint64_t h = 1469598103934665603ull;
    for (const auto& k : ownedKeys()) {
        const std::string part = k + "\x1f" + cfgValue(s, k) + "\n";
        for (unsigned char c : part) { h ^= c; h *= 1099511628211ull; }
    }
    char b[20];
    snprintf(b, sizeof(b), "%016llx", (unsigned long long)h);
    return b;
}

Record parseRecord(const std::string& text) {
    Record r;
    for (const auto& line : splitLines(text)) {
        const auto f = splitTabs(line);
        if (f.size() != 5 || f[0].size() != 32 || f[1].size() != 1 || !strchr("WRXPUA", f[1][0])) continue;
        Owned o;
        o.again = f[1][0] == 'R';
        o.state = o.again ? 'W' : f[1][0];
        o.fp = f[2];
        o.artName = f[3];
        o.artSig = f[4];
        r[f[0]] = o;
    }
    return r;
}

std::string recordText(const Record& record) {
    std::string t;
    for (const auto& kv : record) {
        const Owned& o = kv.second;
        if ((o.fp + o.artName + o.artSig).find_first_of("\t\n") != std::string::npos) continue;
        t += kv.first + "\t" + (o.state == 'W' && o.again ? 'R' : o.state) + "\t" + o.fp + "\t" + o.artName + "\t" + o.artSig + "\n";
    }
    return t;
}

namespace {

void setOwned(Section* s, const Want& w, const std::string& appArtDir) {
    for (const auto& key : ownedKeys()) {
        const std::string v = wantValue(w, key, appArtDir);
        bool placed = false;
        // One pass, the lines kept moved into a new list: erasing each extra copy in place was quadratic
        // in a section padded with copies of a key (review54: minutes of the seeding worker per run).
        std::vector<std::string> kept;
        kept.reserve(s->lines.size());
        for (size_t i = 0; i < s->lines.size(); i++) {
            std::string k, val;
            std::string line = s->lines[i];
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (i > 0 && classify(line, &k, &val) == LineKind::kParam && k == key) {
                if (!placed && !v.empty()) {
                    kept.push_back(key + "=" + v);
                    placed = true;
                }
                continue;
            }
            kept.push_back(std::move(s->lines[i]));
        }
        s->lines.swap(kept);
        if (!placed && !v.empty()) {
            // Before the blank lines at the section's end, if any.
            size_t at = s->lines.size();
            while (at > 1 && javaTrim(s->lines[at - 1]).empty()) at--;
            s->lines.insert(s->lines.begin() + (long)at, key + "=" + v);
        }
    }
}

// One file, whichever folder's grant its URI goes through (the app may hold one for a folder above Nano's); a
// zipped ROM's entry name, and any other URI, as text.
std::string sameFile(const std::string& uri) {
    nanoromseed::Folder f;
    return documentOf(uri, &f) ? gameKey(f) : urlDecode(uri);
}
std::string fileOf(const std::string& zipPathUri, const std::string& romPathUri) {
    return sameFile(zipPathUri) + "\n" + sameFile(romPathUri);
}
std::string fileOf(const Section& s) { return fileOf(cfgValue(s, "zipPathUri"), cfgValue(s, "romPathUri")); }

}  // namespace

MergeOut merge(const std::string& text, bool fresh, const std::vector<Want>& wants, const Record& record,
               const std::function<bool(const Section&)>& gone, const std::string& appArtDir) {
    MergeOut out;
    std::vector<Section> secs;
    std::string why;
    if (!parseCfg(text, &secs, &why)) {
        out.text = text;
        out.record = record;
        return out;
    }
    if (!fresh) out.record = record;
    bool changed = false;
    // The sections by name; a name twice is the app's (its reader keeps the last one's values).
    std::map<std::string, size_t> at;
    std::set<std::string> twice;
    for (size_t i = 1; i < secs.size(); i++)
        if (!at.emplace(secs[i].name, i).second) twice.insert(secs[i].name);
    std::set<std::string> wanted;
    for (const auto& w : wants) wanted.insert(w.md5);
    // Still Nano's: written by Nano and as written (one of its fingerprints). Another fingerprint: the app or
    // the user changed it (a cover picked, the app's single-file scan): theirs from now on.
    std::set<std::string> owned;
    std::map<std::string, Owned> forgot;   // pending ones not there, and a reset's: added again if wanted
    std::vector<std::string> vanished;     // known ones ('W', 'U', a wanted 'A') not there
    bool someLeft = false;                 // one of the known ones still is
    for (auto it = out.record.begin(); it != out.record.end();) {
        if (it->second.state == 'X') { ++it; continue; }
        const auto s = at.find(it->first);
        if (s != at.end()) someLeft = true;
        if (s != at.end() && it->second.state == 'A') { ++it; continue; }
        if (s == at.end()) {
            if (it->second.state == 'A' && !wanted.count(it->first)) {
                it = out.record.erase(it);   // theirs, and no file of it now: nothing to keep out
            } else if (it->second.state == 'P') {
                forgot[it->first] = it->second;
                it = out.record.erase(it);
            } else {
                vanished.push_back(it->first);
                ++it;
            }
            continue;
        }
        const Section& sec = secs[s->second];
        const std::string fp = fingerprint(sec);
        bool mine = false;
        for (const auto& f : splitBy(it->second.fp, ',')) mine = mine || f == fp;
        if (twice.count(it->first) || !mine) {
            // Theirs now. Nano's copy of the cover goes once no section names it (below).
            if (!it->second.artSig.empty()) out.artGone.push_back(it->second.artName);
            it = out.record.erase(it);
            continue;
        }
        it->second.state = 'W';
        it->second.fp = fp;
        owned.insert(it->first);
        ++it;
    }
    for (const auto& md5 : vanished) {
        Owned& o = out.record[md5];
        // Several at once: not the user's "Remove from library" one game at a time, but a stale save by the
        // app, its "clear gallery", its own scan while the grant was missing, or a save cut short. Added again;
        // but some of them gone a second time while others stay were removed by the user, between two runs.
        if (vanished.size() >= 2 && !(someLeft && o.again)) {
            out.reset = true;
            o.again = someLeft;
            forgot[md5] = o;
            out.record.erase(md5);
            continue;
        }
        // Removed by the app (its Remove from library): never added again.
        if (!o.artSig.empty()) out.artGone.push_back(o.artName);
        o = Owned{'X', std::string(), std::string(), std::string(), false};
    }
    std::set<std::string> appFiles;
    for (size_t i = 1; i < secs.size(); i++)
        if (!owned.count(secs[i].name)) appFiles.insert(fileOf(secs[i]));
    std::set<std::string> seen;
    for (const auto& w : wants) {
        if (w.md5.empty() || !seen.insert(w.md5).second) continue;
        const auto rec = out.record.find(w.md5);
        if (rec != out.record.end() && rec->second.state == 'X') continue;
        const auto s = at.find(w.md5);
        if (s != at.end()) {
            if (!owned.count(w.md5)) {
                // The app's own: noted, so that it stays out when the user removes it there.
                out.record[w.md5] = Owned{'A', std::string(), std::string(), std::string(), false};
                continue;
            }
            Section& sec = secs[s->second];
            const std::string before = fingerprint(sec);
            setOwned(&sec, w, appArtDir);
            Owned& o = out.record[w.md5];
            o.fp = fingerprint(sec);
            if (o.artName != w.artName) {
                if (!o.artSig.empty()) out.artGone.push_back(o.artName);
                o.artSig.clear();
                o.artName = w.artName;
            }
            if (o.fp != before) {
                out.updated++;
                changed = true;
            }
            continue;
        }
        if (appFiles.count(fileOf(w.zipPathUri, w.romPathUri))) continue;   // the app lists it
        Section sec;
        sec.name = w.md5;
        sec.lines.push_back("[" + w.md5 + "]");
        setOwned(&sec, w, appArtDir);
        secs.push_back(sec);
        at[w.md5] = secs.size() - 1;
        owned.insert(w.md5);
        Owned o{'W', fingerprint(sec), w.artName, std::string(), false};
        const auto f = forgot.find(w.md5);
        if (f != forgot.end()) {
            o.again = f->second.again;
            if (f->second.artName == w.artName) o.artSig = f->second.artSig;   // Nano's cover there already
            else if (!f->second.artSig.empty()) out.artGone.push_back(f->second.artName);
            forgot.erase(f);
        }
        out.record[w.md5] = o;
        out.added++;
        changed = true;
    }
    for (const auto& f : forgot)
        if (!f.second.artSig.empty()) out.artGone.push_back(f.second.artName);
    // Sections Nano wrote that no file holds now: out, when their file is gone.
    std::vector<Section> kept;
    for (size_t i = 0; i < secs.size(); i++) {
        if (i > 0 && owned.count(secs[i].name) && !seen.count(secs[i].name) && gone && gone(secs[i])) {
            const auto rec = out.record.find(secs[i].name);
            if (rec != out.record.end()) {
                if (!rec->second.artSig.empty()) out.artGone.push_back(rec->second.artName);
                out.record.erase(rec);
            }
            out.removed++;
            changed = true;
            continue;
        }
        kept.push_back(secs[i]);
    }
    if (!out.artGone.empty()) {
        // Never a cover a section still names, whoever's it is (a game listed twice: the app reads the last one).
        std::set<std::string> named;
        for (const auto& s : kept) named.insert(baseName(cfgValue(s, "artPath")));
        out.artGone.erase(std::remove_if(out.artGone.begin(), out.artGone.end(),
                                         [&](const std::string& a) { return named.count(a) > 0; }),
                          out.artGone.end());
    }
    out.text = changed ? cfgText(kept) : text;
    return out;
}

namespace {

// The record saved just before the library's write: what changes is pending ('P', or 'U' for a section the
// file has already). secs: the file as it is before the write.
Record pendingRecord(const Record& before, const Record& after, const std::vector<Section>& secs) {
    std::set<std::string> listed;
    for (size_t i = 1; i < secs.size(); i++) listed.insert(secs[i].name);
    Record j = after;
    for (auto& kv : j) {
        if (kv.second.state != 'W') continue;
        const bool in = listed.count(kv.first) > 0;
        const auto b = before.find(kv.first);
        if (in && b != before.end() && b->second.state == 'W' && b->second.fp == kv.second.fp) continue;
        kv.second.state = in ? 'U' : 'P';
        if (b != before.end() && b->second.state != 'X' && !b->second.fp.empty()) kv.second.fp += "," + b->second.fp;
    }
    // Sections the write takes out: Nano's still if the write does not happen.
    for (const auto& kv : before)
        if (kv.second.state != 'X' && !j.count(kv.first)) {
            j[kv.first] = kv.second;
            j[kv.first].state = 'P';
        }
    return j;
}

}  // namespace

// ---- the run ----

namespace {

struct Found {
    nanoromseed::Folder tree;
    std::string rel;    // below tree
    std::string path;
    std::string key;
    Scan scan;
};

struct Walk {
    const LibEnv* env;
    const Cache* cache;
    Cache next;
    std::vector<Found> found;
    std::set<std::string> paths, keys;
    std::vector<std::string> unread;   // folders ("<path>/") and files that did not answer: unknown, not gone
    bool stopped = false;

    void dir(const nanoromseed::Folder& tree, const std::string& path, const std::string& rel, int depth) {
        DIR* d = opendir(path.c_str());
        if (!d) {
            if (errno != ENOENT && errno != ENOTDIR) unread.push_back(path + "/");
            return;
        }
        std::vector<std::string> names;
        for (;;) {
            errno = 0;
            const dirent* e = readdir(d);
            if (!e) {
                if (errno != 0) unread.push_back(path + "/");   // the rest of it is not known
                break;
            }
            const std::string n = e->d_name;
            if (n.empty() || n[0] == '.') continue;
            names.push_back(n);
        }
        closedir(d);
        std::sort(names.begin(), names.end());
        for (const auto& n : names) {
            if (stopped) return;
            const std::string p = path + "/" + n, r = rel.empty() ? n : rel + "/" + n;
            struct stat st;
            if (lstat(p.c_str(), &st) != 0) {
                if (errno != ENOENT) unread.push_back(p);
                continue;
            }
            if (S_ISDIR(st.st_mode)) {
                if (depth < kMaxDepth) dir(tree, p, r, depth + 1);
                continue;
            }
            if (!S_ISREG(st.st_mode) || p.find_first_of("\t\n") != std::string::npos || !paths.insert(p).second) continue;
            const std::string key = gameKey(nanoromseed::Folder{tree.volume, tree.rel + "/" + r});
            const long long mtime = (long long)st.st_mtim.tv_sec * 1000000000ll + st.st_mtim.tv_nsec;
            CacheEntry ce;
            const auto c = cache->find(p);
            if (c != cache->end() && c->second.size == (long long)st.st_size && c->second.mtime == mtime) {
                ce = c->second;
            } else {
                if (env->stop && env->stop()) { stopped = true; return; }
                Scan s;
                if (!(env->scan ? env->scan(p, env->stop, &s) : scanFile(p, env->stop, &s))) {
                    if (env->stop && env->stop()) { stopped = true; return; }
                    // Not readable now (a slow card, a file still being copied): unknown, so its section
                    // stays (not in keys); looked at again next time.
                    continue;
                }
                ce.size = (long long)st.st_size;
                ce.mtime = mtime;
                ce.scan = s;
            }
            next[p] = ce;
            const char kind = ce.scan.kind;
            if (kind != 'U' && kind != 'z') keys.insert(key);   // looked at: all it holds is known
            if (kind == 'R' || kind == 'Z' || kind == 'z') found.push_back(Found{tree, r, p, key, ce.scan});
        }
    }
};

// The drive answers in the folder apps see: mounted, and its top folder lists something. A card's own mount
// can be up while that folder is still (or again) missing or empty.
bool volumeThere(const LibEnv& env, const std::string& volume) {
    if (!env.mounted(volume)) return false;
    DIR* d = opendir(env.pathOf(nanoromseed::Folder{volume, std::string()}).c_str());
    if (!d) return false;
    bool any = false;
    while (const dirent* e = readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        any = true;
        break;
    }
    closedir(d);
    return any;
}

// A cover the app can show: a PNG, JPEG or WebP file of a sane size.
bool imageFile(const std::string& path, std::string* ext, std::string* sig) {
    if (path.find_first_of("\t\n") != std::string::npos) return false;   // Nano's record could not name it
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 12 || (size_t)st.st_size > kMaxArtBytes)
        return false;
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    uint8_t m[12];
    size_t got = 0;
    const bool read = readFull(fd, m, 12, 0, &got) && got == 12;
    close(fd);
    if (!read) return false;
    if (m[0] == 0x89 && m[1] == 'P' && m[2] == 'N' && m[3] == 'G') *ext = ".png";
    else if (m[0] == 0xFF && m[1] == 0xD8 && m[2] == 0xFF) *ext = ".jpg";
    else if (!memcmp(m, "RIFF", 4) && !memcmp(m + 8, "WEBP", 4)) *ext = ".webp";
    else return false;
    *sig = path + "|" + std::to_string((long long)st.st_size) + "|" +
           std::to_string((long long)st.st_mtim.tv_sec * 1000000000ll + st.st_mtim.tv_nsec);
    return true;
}

bool readAll(const std::string& path, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    out->clear();
    char buf[65536];
    ssize_t n;
    bool ok = true;
    while ((n = read(fd, buf, sizeof(buf))) != 0) {
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || out->size() > kMaxArtBytes) { ok = false; break; }
        out->append(buf, (size_t)n);
    }
    close(fd);
    return ok;
}

long long sizeOf(const std::string& path) {   // -1: not there
    struct stat st;
    return lstat(path.c_str(), &st) == 0 ? (long long)st.st_size : -1;
}

// The size in a cover's signature ("<path>|<size>|<mtime>"), so of Nano's copy of it; -2: none.
long long sigSize(const std::string& sig) {
    const size_t b = sig.rfind('|');
    const size_t a = b == std::string::npos || b == 0 ? std::string::npos : sig.rfind('|', b - 1);
    if (a == std::string::npos || a + 1 == b) return -2;
    const std::string n = sig.substr(a + 1, b - a - 1);
    char* end = nullptr;
    const long long v = strtoll(n.c_str(), &end, 10);
    return end && !*end && v >= 0 ? v : -2;
}

std::string extOf(const std::string& name) {
    const size_t dot = name.find_last_of('.');
    return dot == std::string::npos ? std::string(".png") : name.substr(dot);
}

}  // namespace

bool stillAsRead(const std::string& path, const std::string& original,
                 const std::function<bool(const std::string& path, std::string* out)>& read) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return errno == ENOENT && original.empty();
    std::string cur;
    return read && read(path, &cur) && cur == original;
}

nanoromseed::Report syncLibrary(const LibEnv& env, const std::vector<nanoromseed::Folder>& folders,
                                const std::map<std::string, Game>& games) {
    nanoromseed::Report r;
    r.pkg = kPkg;
    auto done = [&](nanoromseed::Outcome o, const std::string& note) {
        r.outcome = o;
        r.note = note;
        return r;
    };
    if (env.running(kPkg)) return done(nanoromseed::Outcome::kLater, "running");
    const Cache cache = parseCache(env.readCache ? env.readCache() : std::string());
    Walk walk;
    walk.env = &env;
    walk.cache = &cache;
    for (const auto& tree : folders) {
        if (!env.mounted(tree.volume)) continue;
        walk.dir(tree, env.pathOf(tree), std::string(), 0);
        if (walk.stopped) break;
    }
    // What did not answer, and folders on a volume that is not there (any more): their cache is kept.
    std::vector<std::string> away = walk.unread;
    for (const auto& tree : folders)
        if (!volumeThere(env, tree.volume)) away.push_back(env.pathOf(tree) + "/");
    for (const auto& kv : cache) {
        if (walk.next.count(kv.first)) continue;
        bool keep = walk.stopped;   // stopped part way: what was not looked at yet stays
        for (const auto& a : away) keep = keep || kv.first.compare(0, a.size(), a) == 0;
        if (keep) walk.next[kv.first] = kv.second;
    }
    if (env.writeCache) env.writeCache(cacheText(walk.next));
    if (walk.stopped) return done(nanoromseed::Outcome::kLater, kStopped);

    std::string cfg;
    const bool have = env.readApp(env.cfgFile, &cfg);
    if (!have) {
        // Absent (a fresh install, the app's data cleared) only when lstat says so: a file there that could
        // not be read (EIO, a short read, too big) is never taken as no library.
        struct stat st;
        if (lstat(env.cfgFile.c_str(), &st) == 0 || errno != ENOENT)
            return done(nanoromseed::Outcome::kLater, "romInfoCache.cfg cannot be read");
        cfg.clear();
    }
    if (cfg.size() > kMaxCfgBytes) return done(nanoromseed::Outcome::kSkipped, "romInfoCache.cfg is too big");
    std::vector<Section> secs;
    std::string why;
    if (!parseCfg(cfg, &secs, &why)) return done(nanoromseed::Outcome::kSkipped, why);
    const Record record = have ? parseRecord(env.readRecord ? env.readRecord() : std::string()) : Record();

    // What each file holds, named, with its cover's file name.
    struct Art { std::string src, sig; };
    std::vector<Want> wants;
    std::map<std::string, size_t> place;   // by md5: its want
    std::map<std::string, Art> art;        // by md5: the cover to copy
    // The covers in place, by file name: their size, -1 = none (each looked at once).
    std::map<std::string, long long> covers;
    auto coverSize = [&](const std::string& name) {
        const auto c = covers.find(name);
        if (c != covers.end()) return c->second;
        const long long size = sizeOf(env.artDir + "/" + name);
        covers[name] = size;
        return size;
    };
    // The game's section as the app reads it (of two, the last); null when it is not listed.
    auto listed = [&](const std::string& md5) -> const Section* {
        for (size_t i = secs.size(); i-- > 1;)
            if (secs[i].name == md5) return &secs[i];
        return nullptr;
    };
    // The same game in two files (a copy, a ROM and its zip): the one its section names already, so a copy added
    // later moves nothing (a zip's section has another region than a ROM file's, and so another save folder);
    // else a ROM file, which Nano starts directly, before a zip; else the first.
    auto rank = [&](const Want& w) {
        const Section* s = listed(w.md5);
        if (s && fileOf(*s) == fileOf(w.zipPathUri, w.romPathUri)) return 2;
        return w.zipPathUri.empty() ? 1 : 0;
    };
    for (const auto& f : walk.found) {
        const auto g = games.find(f.key);
        const std::string title = g == games.end() ? std::string() : g->second.title;
        const std::string uri = documentUri(f.tree, f.rel);
        for (const auto& it : f.scan.items) {
            Want w;
            w.md5 = it.md5;
            w.romPathUri = it.entry.empty() ? uri : it.entry;
            w.zipPathUri = it.entry.empty() ? std::string() : uri;
            const auto had = place.emplace(w.md5, wants.size());
            if (!had.second && rank(w) <= rank(wants[had.first->second])) continue;
            // The title Nano shows is the file's: a zip of several ROMs names each by its own file name.
            const bool one = it.entry.empty() || f.scan.items.size() == 1;
            namesFor(one ? title : std::string(), one ? baseName(f.rel) : it.entry, &w.goodName, &w.baseName);
            w.crc = it.header.crc;
            w.headerName = oneLine(it.header.name) == it.header.name ? it.header.name : std::string();
            if (w.headerName.empty()) {
                // No name in the ROM (homebrew, a 64DD disk): the app names the save folder by the section's goodName
                // then, so a title scraped or changed later would leave the saves behind. The name the folder has now
                // is written as the header's, and stays.
                if (const Section* s = listed(w.md5)) {
                    w.headerName = cfgValue(*s, "headerName");
                    if (w.headerName.empty()) w.headerName = cfgValue(*s, "goodName");
                }
                if (w.headerName.empty()) w.headerName = w.goodName;
            }
            w.countryCode = listCountry(it);
            Art a;
            std::string ext;
            if (g != games.end())
                for (const auto& cand : g->second.art)
                    if (imageFile(cand, &ext, &a.sig)) { a.src = cand; break; }
            const auto rec = record.find(w.md5);
            const Owned* o = rec == record.end() || rec->second.state == 'X' ? nullptr : &rec->second;
            const long long inPlace = o && !o->artName.empty() ? coverSize(o->artName) : -1;
            const bool theirs = inPlace >= 0 && (o->artSig.empty() || inPlace != sigSize(o->artSig));
            if (theirs || (o && !o->artName.empty() && !o->artSig.empty() && a.src.empty())) {
                // A cover in place that Nano did not copy (the app's download, one the user picked, also over
                // Nano's copy), or Nano's with no source now: kept.
                w.artName = o->artName;
            } else {
                w.artName = "thimsy_" + w.md5 + (a.src.empty() ? (o && !o->artName.empty() ? extOf(o->artName) : ".png") : ext);
            }
            if (a.src.empty()) art.erase(w.md5);
            else art[w.md5] = a;
            if (had.second) wants.push_back(w);
            else wants[had.first->second] = w;
        }
    }

    auto gone = [&](const Section& s) {
        std::string uri = cfgValue(s, "zipPathUri");
        if (uri.empty()) uri = cfgValue(s, "romPathUri");
        nanoromseed::Folder file;
        if (!documentOf(uri, &file) || !env.mounted(file.volume)) return false;
        if (walk.keys.count(gameKey(file))) return true;   // looked at: it holds another game now
        const std::string p = env.pathOf(file);
        for (const auto& u : walk.unread)
            if (p.compare(0, u.size(), u) == 0) return false;
        struct stat st;
        if (lstat(p.c_str(), &st) == 0 || (errno != ENOENT && errno != ENOTDIR)) return false;
        return volumeThere(env, file.volume);   // a drive that shows nothing now: its games are not gone
    };
    MergeOut m = merge(cfg, !have, wants, record, gone, env.appArtDir);
    const bool changed = m.text != cfg || (!have && m.added > 0);
    if (changed) {
        if (env.running(kPkg)) return done(nanoromseed::Outcome::kLater, "running");
        if (env.stop && env.stop()) return done(nanoromseed::Outcome::kLater, kStopped);
        if (have && env.backup && !env.backup(kPkg, env.cfgFile, cfg)) return done(nanoromseed::Outcome::kLater, "no backup copy");
    }

    // Covers: copied for the sections Nano writes, when the place is free or holds Nano's earlier copy.
    std::vector<std::string> retry;   // md5s not written: no files/ yet (read again then, not held: review54)
    bool stopped = false;
    for (const auto& w : wants) {
        // No work during a game (review54): the covers stop with the rest; the next run copies them.
        if (env.stop && env.stop()) { stopped = true; break; }
        const auto rec = m.record.find(w.md5);
        const auto a = art.find(w.md5);
        if (rec == m.record.end() || rec->second.state != 'W' || a == art.end() || rec->second.artName != w.artName) continue;
        const std::string dest = env.artDir + "/" + w.artName;
        const long long inPlace = coverSize(w.artName);
        std::string& sig = rec->second.artSig;
        if (inPlace >= 0 && !sig.empty() && inPlace != sigSize(sig)) sig.clear();   // another one put there: theirs
        if (inPlace >= 0 && (sig.empty() || sig == a->second.sig)) continue;
        std::string bytes;
        if (!readAll(a->second.src, &bytes)) continue;
        if (env.writeArt(dest, bytes)) sig = a->second.sig;
        else retry.push_back(w.md5);
    }

    if (changed || !m.artGone.empty()) {
        // The record first, pending: whatever happens to the write (it fails, Nano stops before the
        // record's final write), the next run knows which sections and covers are Nano's.
        if (env.writeRecord) env.writeRecord(recordText(pendingRecord(record, m.record, secs)));
        // Asked again: the covers can take minutes, and the app saves the library it holds over this one.
        if (env.running(kPkg)) return done(nanoromseed::Outcome::kLater, "running");
    }
    if (changed) {
        if (!env.writeApp(env.cfgFile, have ? cfg : std::string(), m.text))
            return done(nanoromseed::Outcome::kLater, "write failed");
        // Started just now: it may have read the old library and save it over this one. The record stays
        // pending, so a game lost that way is added again, not taken as removed by the user.
        if (env.running(kPkg)) return done(nanoromseed::Outcome::kLater, "running");
    }
    for (const auto& md5 : retry) {
        if (stopped || (env.stop && env.stop())) { stopped = true; break; }
        auto rec = m.record.find(md5);
        const auto a = art.find(md5);
        std::string bytes;
        if (rec != m.record.end() && a != art.end() && readAll(a->second.src, &bytes)
            && env.writeArt(env.artDir + "/" + rec->second.artName, bytes))
            rec->second.artSig = a->second.sig;
    }
    for (const auto& g : m.artGone) {
        if (g.empty() || g.find('/') != std::string::npos || !env.removeArt) continue;
        // Only Nano's copy: not one the app or the user put in its place since.
        std::string sig;
        for (const auto& kv : record)
            if (kv.second.artName == g) sig = kv.second.artSig;
        if (sizeOf(env.artDir + "/" + g) == sigSize(sig)) env.removeArt(env.artDir + "/" + g);
    }
    if (env.writeRecord) env.writeRecord(recordText(m.record));
    // Stopped among the covers: the rest is written; "later", so the run is made again at the home and
    // copies the covers left (their record has no signature yet; review54).
    if (stopped) return done(nanoromseed::Outcome::kLater, kStopped);
    if (!changed) return done(nanoromseed::Outcome::kUnchanged, "");
    std::string again;
    const bool verified = env.readApp(env.cfgFile, &again) && again == m.text;
    return done(nanoromseed::Outcome::kSeeded,
                std::to_string(m.added) + " added, " + std::to_string(m.updated) + " updated, " +
                    std::to_string(m.removed) + " removed" + (verified ? "" : ", not verified"));
}

}  // namespace nanom64
}  // namespace android
