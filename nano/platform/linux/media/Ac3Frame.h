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

// AC-3 and E-AC-3 sync frame headers (ATSC A/52 sections 5.3 and E.1.2), for the Linux NanoAc3
// (NanoAc3Ffmpeg.cpp): NanoAc3::decode takes whole frames only and leaves a partial one for the next
// call, as the liba52 one does with a52_syncinfo, so it needs each frame's length before FFmpeg's
// decoder sees it.
//
// No FFmpeg header here: the host tests build this file alone (tests/ac3frame_test.cpp).
#pragma once

#include <stdint.h>

namespace nanolinux {
namespace media {

struct Ac3Header {
    int frameBytes = 0;     // the whole sync frame, header included
    int sampleRate = 0;
    bool eac3 = false;      // bsid 11 to 16
    bool dependent = false; // an E-AC-3 dependent substream (strmtyp 1), part of the frame before it
};

// The smallest buffer parseAc3Header reads.
constexpr int kAc3HeaderBytes = 6;
// The largest AC-3 frame (640 kbit/s at 44.1 kHz: 1394 words) and E-AC-3 frame (frmsiz 2047).
constexpr int kAc3MaxFrameBytes = 4096;

// The header at data (size bytes there); false when data does not start with a valid AC-3 or
// E-AC-3 sync frame header (no 0x0B77 sync word, a reserved rate or size code, or a bsid above 16).
// AC-3's bsid 9 and 10 are its half and quarter rates, as FFmpeg's decoder takes them.
bool parseAc3Header(const uint8_t* data, int size, Ac3Header* out);

}  // namespace media
}  // namespace nanolinux
