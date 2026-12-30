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
// Host-tested (test/unit/NanoVidContainer_test.cpp). The code is Rust: rust/crates/nano-core/src/vid_container.rs.
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "NanoFfiCall.h"

namespace vidbox {

namespace nanoffi = android::nanoffi;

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
    return nanoffi::fill(nano_ffi_vid_read_at, buf, len, fd, off) != 0;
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
    const auto box = nanoffi::call<std::optional<std::tuple<std::string, int, int64_t>>>(nano_ffi_vid_box_at, fd, o, end);
    if (!box) return false;
    memcpy(type, std::get<0>(*box).data(), 4);
    hdrLen = std::get<1>(*box);
    size = std::get<2>(*box);
    return true;
}

// The payload of the first child box of `fourcc` within [start, end).
inline bool findBox(int fd, int64_t start, int64_t end, const char* fourcc, int64_t& payOff, int64_t& payLen) {
    const auto found = nanoffi::call<std::vector<std::pair<int64_t, int64_t>>>(nano_ffi_vid_boxes, fd, start, end,
                                                                               fourcc, 1);
    if (found.empty()) return false;
    std::tie(payOff, payLen) = found[0];
    return true;
}

// The payloads of the child boxes of `fourcc` within [start, end), at most `cap`.
inline void eachBox(int fd, int64_t start, int64_t end, const char* fourcc, size_t cap,
                    std::vector<std::pair<int64_t, int64_t>>& out) {
    if (out.size() >= cap) return;
    const auto found = nanoffi::call<std::vector<std::pair<int64_t, int64_t>>>(nano_ffi_vid_boxes, fd, start, end,
                                                                               fourcc, cap - out.size());
    out.insert(out.end(), found.begin(), found.end());
}

// How many of a table's `count` entries to read: those its box holds after `head` bytes, capped.
inline uint32_t tableEntries(uint32_t count, int64_t boxLen, int64_t head, int64_t entrySize) {
    return nanoffi::call<uint32_t>(nano_ffi_vid_table_entries, count, boxLen, head, entrySize);
}

struct ChunkRun { uint32_t first, samples; };            // stsc: from chunk `first` (1-based) on
template <class W>
void wire(W& w, ChunkRun& r) { w(r.first, r.samples); }

// Each sample's place in the file, from the chunks' places, the samples per chunk and the sizes;
// -1 for a sample that is not wholly inside the file. One pass over all three.
inline std::vector<int64_t> sampleOffsets(const std::vector<uint64_t>& chunks, const std::vector<ChunkRun>& runs,
                                          const std::vector<uint32_t>& sizes, int64_t fileSize) {
    return nanoffi::call<std::vector<int64_t>>(nano_ffi_vid_sample_offsets, chunks, runs, sizes, fileSize);
}

// A Matroska time in nanoseconds: (cluster + block) ticks of `scale`; -1 when it does not fit.
inline int64_t ticksToNs(int64_t cluster, int64_t block, int64_t scale) {
    return nanoffi::call<int64_t>(nano_ffi_vid_ticks_to_ns, cluster, block, scale);
}

// A time the file stores, in seconds, as the player's position counts it: from `zeroUs`, the file's own time
// at which the position is 0 (NanoMenu::mVidZeroUs).
inline double playerSec(double fileSec, int64_t zeroUs) { return fileSec - (double)zeroUs / 1e6; }

// Cuts shown text to kMaxCueText bytes, at a whole UTF-8 character. The room of the long block it came
// from is given back too: kMaxCueBytes counts the text only, and resize() or an assignment would keep it.
inline void cutCueText(std::string& s) {
    if (s.size() > kMaxCueText) nanoffi::call<std::string>(nano_ffi_vid_cut_cue_text, s).swap(s);
    else if (s.size() < s.capacity()) std::string(s).swap(s);
}

// A number of a subtitle style, held within [lo, hi]. "inf" and "nan" are not numbers here: Nano is
// built with -ffast-math, where comparing a NaN says nothing.
inline bool startsNumber(const std::string& s) { return nanoffi::call<bool>(nano_ffi_vid_starts_number, s); }
inline int styleInt(const std::string& s, int lo, int hi) {
    return nanoffi::call<int>(nano_ffi_vid_style_int, s, lo, hi);
}
inline float styleFloat(const std::string& s, float lo, float hi) {
    return nanoffi::call<float>(nano_ffi_vid_style_float, s, lo, hi);
}

}  // namespace vidbox
