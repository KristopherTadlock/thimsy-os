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

// NanoMkvText: which subtitle tracks of a Matroska or WebM file the player can show, and the text of one
// of their blocks as the file stores it (NanoMenuVideo.cpp reads the file). Blocks are often packed with
// zlib: mkvmerge does it to text subtitles unless told otherwise.
// Header only, host-tested (test/unit/NanoMkvText_test.cpp).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <string>

#include <zlib.h>

namespace mkvtext {

enum class Kind { None, Srt, Ass, Vtt };   // None: pictures (VobSub, PGS), or text not read here

// The kind of a track by its CodecID.
inline Kind kindOf(const std::string& codec) {
    auto has = [&codec](const char* part) { return codec.find(part) != std::string::npos; };
    if (has("ASS") || has("SSA")) return Kind::Ass;
    if (has("WEBVTT")) return Kind::Vtt;       // S_TEXT/WEBVTT, and D_WEBVTT/SUBTITLES or /CAPTIONS
    if (has("UTF8") || has("UTF-8")) return Kind::Srt;
    return Kind::None;
}

// How a track's blocks are packed.
struct Packing {
    bool known = true;    // false: encrypted, or packed in a way that is not read here
    bool zlib = false;
    std::string front;    // the bytes every block begins with, stored once for the track
};

struct Element {
    uint64_t id = 0;
    size_t at = 0, size = 0;   // the payload
};

// An EBML number of `s` at `pos`, within `end`. An id keeps its length bits.
inline bool ebmlNumber(const std::string& s, size_t end, size_t& pos, bool id, uint64_t& out) {
    if (pos >= end) return false;
    const unsigned first = (unsigned char)s[pos];
    size_t len = 1;
    while (len <= 8 && !(first & (0x80u >> (len - 1)))) len++;
    if (len > 8 || len > end - pos) return false;
    out = id ? first : first & (0xFFu >> len);
    for (size_t i = 1; i < len; i++) out = (out << 8) | (unsigned char)s[pos + i];
    pos += len;
    return true;
}

// The element of `s` at `pos`, and `pos` past it; false at the end or at one that does not fit.
inline bool nextElement(const std::string& s, size_t end, size_t& pos, Element& e) {
    uint64_t size = 0;
    if (!ebmlNumber(s, end, pos, true, e.id) || !ebmlNumber(s, end, pos, false, size)) return false;
    if (size > end - pos) return false;
    e.at = pos;
    e.size = (size_t)size;
    pos += e.size;
    return true;
}

inline uint64_t elementValue(const std::string& s, const Element& e) {
    uint64_t v = 0;
    for (size_t i = 0; i < e.size && i < 8; i++) v = (v << 8) | (unsigned char)s[e.at + i];
    return v;
}

// The payload of a track's ContentEncodings, read.
inline Packing packingOf(const std::string& s) {
    Packing p;
    int packings = 0;
    size_t pos = 0;
    for (Element enc; nextElement(s, s.size(), pos, enc);) {
        if (enc.id != 0x6240) continue;                  // ContentEncoding
        uint64_t scope = 1, type = 0, algo = 0;          // what an absent element means
        std::string settings;
        const size_t end = enc.at + enc.size;
        size_t at = enc.at;
        for (Element e; nextElement(s, end, at, e);) {
            if (e.id == 0x5032) scope = elementValue(s, e);
            else if (e.id == 0x5033) type = elementValue(s, e);
            else if (e.id == 0x5034) {                   // ContentCompression
                const size_t inEnd = e.at + e.size;
                size_t in = e.at;
                for (Element c; nextElement(s, inEnd, in, c);) {
                    if (c.id == 0x4254) algo = elementValue(s, c);
                    else if (c.id == 0x4255) settings = s.substr(c.at, c.size);
                }
            }
        }
        if (!(scope & 1)) continue;                      // not the blocks
        // type 1 encrypts; algo 0 is zlib, 3 leaves the same first bytes out of every block
        if (++packings > 1 || type != 0 || (algo != 0 && algo != 3)) p.known = false;
        p.zlib = algo == 0;
        if (algo == 3) p.front = settings;
    }
    return p;
}

// One block unpacked in place; false when it is damaged or longer than `max`.
inline bool unpack(const Packing& p, std::string& block, size_t max) {
    if (!p.front.empty()) block.insert(0, p.front);
    if (!p.zlib) return block.size() <= max;
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit(&zs) != Z_OK) return false;
    zs.next_in = reinterpret_cast<Bytef*>(&block[0]);
    zs.avail_in = (uInt)block.size();
    std::string out;
    char part[4096];
    int rc = Z_OK;
    while (rc == Z_OK && out.size() <= max) {            // cut short: Z_BUF_ERROR
        zs.next_out = reinterpret_cast<Bytef*>(part);
        zs.avail_out = (uInt)sizeof(part);
        rc = inflate(&zs, Z_NO_FLUSH);
        out.append(part, sizeof(part) - zs.avail_out);
    }
    inflateEnd(&zs);
    if (rc != Z_STREAM_END || out.size() > max) return false;
    block.swap(out);
    return true;
}

// The cue in an unpacked block. WebM's D_WEBVTT puts two lines before the text: the cue's name and its
// settings, mostly empty. S_TEXT/WEBVTT and the others have the text only.
inline std::string cueOf(const std::string& codec, const std::string& block) {
    if (codec.compare(0, 8, "D_WEBVTT") != 0) return block;
    size_t at = 0;
    for (int line = 0; line < 2; line++) {
        const size_t nl = block.find('\n', at);
        if (nl == std::string::npos) return std::string();
        at = nl + 1;
    }
    return block.substr(at);
}

// WebVTT text with its character references read, each once: "&amp;lt;" is the text "&lt;". SubRip has none.
inline std::string vttText(const std::string& s) {
    static const struct { const char* ref; const char* text; } kRefs[] = {
        {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"},
        {"&nbsp;", "\xC2\xA0"}, {"&lrm;", "\xE2\x80\x8E"}, {"&rlm;", "\xE2\x80\x8F"}};
    std::string out;
    out.reserve(s.size());
    for (size_t at = 0; at < s.size();) {
        size_t len = 0;
        if (s[at] == '&') {
            for (const auto& r : kRefs) {
                const size_t n = strlen(r.ref);
                if (s.compare(at, n, r.ref) != 0) continue;
                out += r.text;
                len = n;
                break;
            }
        }
        if (len == 0) {
            out += s[at];
            len = 1;
        }
        at += len;
    }
    return out;
}

// Whether an element ends a cluster written without a size, as a muxer that cannot seek back does: such a
// cluster goes on to the next element of the level above. Those all have four-byte ids, a cluster's own
// elements never.
inline bool endsCluster(int64_t id) { return id >= 0x10000000 && id <= 0x1FFFFFFF; }

}  // namespace mkvtext
