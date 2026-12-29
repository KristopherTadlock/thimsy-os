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

// NanoVidContainer: the bounds of the video library's own MP4 and Matroska reading (NanoMenuVideo.cpp:
// chapters and embedded subtitles). The files come from cards, shares and downloads, and a damaged or
// made-up one must end the reading early, never hold the player's open worker or fill the memory.
// Header only, host-tested (test/unit/NanoVidContainer_test.cpp).
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <string>
#include <utility>
#include <vector>

namespace vidbox {

constexpr uint32_t kMaxTableEntries = 100000;            // one MP4 sample table
constexpr size_t kMaxTraks = 256;                        // tracks of one MP4
constexpr size_t kMaxChapters = 200;                     // chapters the player lists
constexpr size_t kMaxChapterItems = 5000;                // read before they are sorted and cut to the above
constexpr size_t kMaxSubTracks = 64;                     // embedded subtitle tracks
constexpr size_t kMaxCues = 50000;                       // cues of one subtitle track
constexpr size_t kMaxCueBytes = 32u * 1024 * 1024;       // text held for one file's subtitles
constexpr int64_t kMaxCueRaw = 256 * 1024;               // one block (typeset signs carry long drawings)
constexpr size_t kMaxCueText = 4096;                     // what of one cue is shown: it is wrapped on each frame

inline bool readAt(int fd, int64_t off, void* buf, size_t len) {
    uint8_t* p = (uint8_t*)buf;
    size_t got = 0;
    while (got < len) {
        const ssize_t n = pread(fd, p + got, len - got, off + (int64_t)got);
        if (n <= 0) return false;
        got += (size_t)n;
    }
    return true;
}
inline uint16_t rdU16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
inline uint32_t rdU32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
inline uint64_t rdU64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
    return v;
}

// The MP4 box at `o` within [o, end): its header's length and its whole size, or false at the end of
// the boxes or at one that does not fit (a 64-bit size may be anything, so it is compared unsigned).
inline bool boxAt(int fd, int64_t o, int64_t end, uint8_t type[4], int& hdrLen, int64_t& size) {
    if (end - o < 8) return false;
    uint8_t hdr[16];
    if (!readAt(fd, o, hdr, 8)) return false;
    uint64_t sz = rdU32(hdr);
    hdrLen = 8;
    if (sz == 1) {
        if (!readAt(fd, o + 8, hdr + 8, 8)) return false;
        sz = rdU64(hdr + 8);
        hdrLen = 16;
    } else if (sz == 0) {
        sz = (uint64_t)(end - o);
    }
    if (sz < (uint64_t)hdrLen || sz > (uint64_t)(end - o)) return false;
    memcpy(type, hdr + 4, 4);
    size = (int64_t)sz;
    return true;
}

// The payload of the first child box of `fourcc` within [start, end).
inline bool findBox(int fd, int64_t start, int64_t end, const char* fourcc, int64_t& payOff, int64_t& payLen) {
    uint8_t type[4];
    int hdrLen = 0;
    int64_t size = 0;
    for (int64_t o = start; boxAt(fd, o, end, type, hdrLen, size); o += size) {
        if (memcmp(type, fourcc, 4) != 0) continue;
        payOff = o + hdrLen;
        payLen = size - hdrLen;
        return true;
    }
    return false;
}

// The payloads of the child boxes of `fourcc` within [start, end), at most `cap`.
inline void eachBox(int fd, int64_t start, int64_t end, const char* fourcc, size_t cap,
                    std::vector<std::pair<int64_t, int64_t>>& out) {
    uint8_t type[4];
    int hdrLen = 0;
    int64_t size = 0;
    for (int64_t o = start; out.size() < cap && boxAt(fd, o, end, type, hdrLen, size); o += size)
        if (memcmp(type, fourcc, 4) == 0) out.push_back({o + hdrLen, size - hdrLen});
}

// How many of a table's `count` entries to read: those its box holds after `head` bytes, capped.
inline uint32_t tableEntries(uint32_t count, int64_t boxLen, int64_t head, int64_t entrySize) {
    if (boxLen <= head || entrySize <= 0) return 0;
    uint64_t n = (uint64_t)(boxLen - head) / (uint64_t)entrySize;
    if (n > count) n = count;
    if (n > kMaxTableEntries) n = kMaxTableEntries;
    return (uint32_t)n;
}

struct ChunkRun { uint32_t first, samples; };            // stsc: from chunk `first` (1-based) on

// Each sample's place in the file, from the chunks' places, the samples per chunk and the sizes;
// -1 for a sample that is not wholly inside the file. One pass over all three.
inline std::vector<int64_t> sampleOffsets(const std::vector<uint64_t>& chunks, const std::vector<ChunkRun>& runs,
                                          const std::vector<uint32_t>& sizes, int64_t fileSize) {
    std::vector<int64_t> out;
    if (runs.empty() || fileSize <= 0) return out;
    size_t run = 0, si = 0;
    for (size_t ci = 0; ci < chunks.size() && si < sizes.size(); ci++) {
        while (run + 1 < runs.size() && runs[run + 1].first <= ci + 1) run++;
        uint64_t o = chunks[ci];
        for (uint32_t s = 0; s < runs[run].samples && si < sizes.size(); s++, si++) {
            const bool inside = o <= (uint64_t)fileSize && sizes[si] <= (uint64_t)fileSize - o;
            out.push_back(inside ? (int64_t)o : -1);
            if (inside) o += sizes[si];
            else o = UINT64_MAX;                         // and so is the rest of the chunk
        }
    }
    return out;
}

// A Matroska time in nanoseconds: (cluster + block) ticks of `scale`; -1 when it does not fit.
inline int64_t ticksToNs(int64_t cluster, int64_t block, int64_t scale) {
    int64_t t = 0, ns = 0;
    if (__builtin_add_overflow(cluster, block, &t) || __builtin_mul_overflow(t, scale, &ns) || ns < 0) return -1;
    return ns;
}

// A time the file stores, in seconds, as the player's position counts it: from `zeroUs`, the file's own time
// at which the position is 0 (NanoMenu::mVidZeroUs).
inline double playerSec(double fileSec, int64_t zeroUs) { return fileSec - (double)zeroUs / 1e6; }

// Cuts shown text to kMaxCueText bytes, at a whole UTF-8 character. The room of the long block it came
// from is given back too: kMaxCueBytes counts the text only, and resize() or an assignment would keep it.
inline void cutCueText(std::string& s) {
    size_t n = s.size();
    if (n > kMaxCueText) {
        n = kMaxCueText;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    }
    if (n < s.capacity()) s.substr(0, n).swap(s);
}

// A number of a subtitle style, held within [lo, hi]. "inf" and "nan" are not numbers here: Nano is
// built with -ffast-math, where comparing a NaN says nothing.
inline bool startsNumber(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) i++;
    return i < s.size() && (s[i] == '.' || (s[i] >= '0' && s[i] <= '9'));
}
inline int styleInt(const std::string& s, int lo, int hi) {
    const long v = strtol(s.c_str(), nullptr, 10);
    return v < lo ? lo : v > hi ? hi : (int)v;
}
inline float styleFloat(const std::string& s, float lo, float hi) {
    const double v = startsNumber(s) ? strtod(s.c_str(), nullptr) : 0.0;
    return v < (double)lo ? lo : v > (double)hi ? hi : (float)v;
}

}  // namespace vidbox
