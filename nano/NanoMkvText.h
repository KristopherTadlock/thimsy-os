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
// Host-tested (test/unit/NanoMkvText_test.cpp). The code is Rust: rust/crates/nano-core/src/mkv_text.rs.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <string>
#include <utility>

#include <zlib.h>

#include "NanoFfiCall.h"

namespace mkvtext {

enum class Kind { None, Srt, Ass, Vtt };   // None: pictures (VobSub, PGS), or text not read here

// The kind of a track by its CodecID.
inline Kind kindOf(const std::string& codec) {
    return android::nanoffi::call<Kind>(nano_ffi_mkv_kind, codec);
}

// How a track's blocks are packed.
struct Packing {
    bool known = true;    // false: encrypted, or packed in a way that is not read here
    bool zlib = false;
    std::string front;    // the bytes every block begins with, stored once for the track
};

template <class W>
void wire(W& w, Packing& p) { w(p.known, p.zlib, p.front); }

// The payload of a track's ContentEncodings, read.
inline Packing packingOf(const std::string& s) {
    return android::nanoffi::call<Packing>(nano_ffi_mkv_packing, s);
}

// One block unpacked in place; false when it is damaged or longer than `max`.
inline bool unpack(const Packing& p, std::string& block, size_t max) {
    auto [whole, text] = android::nanoffi::call<std::pair<bool, std::string>>(nano_ffi_mkv_unpack, p, block, max);
    block = std::move(text);
    return whole;
}

// The cue in an unpacked block. WebM's D_WEBVTT puts two lines before the text: the cue's name and its
// settings, mostly empty. S_TEXT/WEBVTT and the others have the text only.
inline std::string cueOf(const std::string& codec, const std::string& block) {
    return android::nanoffi::call<std::string>(nano_ffi_mkv_cue, codec, block);
}

// WebVTT text with its character references read, each once: "&amp;lt;" is the text "&lt;". SubRip has none.
inline std::string vttText(const std::string& s) {
    return android::nanoffi::call<std::string>(nano_ffi_mkv_vtt_text, s);
}

// Whether an element ends a cluster written without a size, as a muxer that cannot seek back does: such a
// cluster goes on to the next element of the level above. Those all have four-byte ids, a cluster's own
// elements never.
inline bool endsCluster(int64_t id) { return id >= 0x10000000 && id <= 0x1FFFFFFF; }

}  // namespace mkvtext
