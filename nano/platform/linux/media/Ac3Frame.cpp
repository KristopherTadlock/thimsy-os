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

// See Ac3Frame.h. Written, not compiled yet (decision OA-36).

#include "Ac3Frame.h"

namespace nanolinux {
namespace media {

namespace {

// A/52 table 5.18: the bit rate (kbit/s) of each pair of frmsizecod values.
const int kBitRates[19] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640};
// fscod 0, 1, 2; and E-AC-3's fscod2 when fscod is 3.
const int kRates[3] = {48000, 44100, 32000};
const int kReducedRates[3] = {24000, 22050, 16000};

}  // namespace

bool parseAc3Header(const uint8_t* d, int size, Ac3Header* out) {
    if (!d || size < kAc3HeaderBytes) return false;
    if (d[0] != 0x0B || d[1] != 0x77) return false;
    const int bsid = d[5] >> 3;
    Ac3Header h;
    if (bsid <= 10) {
        const int fscod = d[4] >> 6;
        const int frmsizecod = d[4] & 0x3f;
        if (fscod == 3 || frmsizecod >= 38) return false;
        const int kbps = kBitRates[frmsizecod >> 1];
        int words;
        if (fscod == 0) {
            words = kbps * 2;                                   // 48 kHz
        } else if (fscod == 1) {
            words = kbps * 320 / 147 + (frmsizecod & 1);        // 44.1 kHz: 1536 samples, padded
        } else {
            words = kbps * 3;                                   // 32 kHz
        }
        h.frameBytes = words * 2;
        const int shift = bsid > 8 ? bsid - 8 : 0;              // half and quarter rate
        h.sampleRate = kRates[fscod] >> shift;
    } else if (bsid <= 16) {
        const int strmtyp = d[2] >> 6;
        if (strmtyp == 3) return false;
        const int frmsiz = ((d[2] & 0x07) << 8) | d[3];
        h.frameBytes = (frmsiz + 1) * 2;
        const int fscod = d[4] >> 6;
        if (fscod == 3) {
            const int fscod2 = (d[4] >> 4) & 3;
            if (fscod2 == 3) return false;
            h.sampleRate = kReducedRates[fscod2];
        } else {
            h.sampleRate = kRates[fscod];
        }
        h.eac3 = true;
        h.dependent = strmtyp == 1;
    } else {
        return false;
    }
    if (h.frameBytes < kAc3HeaderBytes || h.frameBytes > kAc3MaxFrameBytes) return false;
    if (out) *out = h;
    return true;
}

}  // namespace media
}  // namespace nanolinux
