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

// NanoTsPacket: the fields of an MPEG-TS packet and the times in it. Thousands of packets a second come by when a
// recording plays, so its reader (NanoTsDemux) looks at them here, without a call into the Rust, which has the same
// fields for itself (rust/crates/nano-core/src/ts_read/packet.rs; tests/ts_packet.rs there holds the two together).
// What is done with the packets is in NanoTsRead.h.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace nanots {

constexpr int kPacket = 188;
constexpr int64_t kSecond = 90000;                  // the clock's ticks
constexpr int64_t kPtsWrap = int64_t(1) << 33;      // a time has 33 bits: it starts again after 26.5 hours

// ---- packets ----

struct TsPacket {
    int pid = 0;
    bool start = false;               // a section or PES begins in it
    int cc = 0;                       // continuity counter
    const uint8_t* payload = nullptr;
    int len = 0;                      // 1 to 184
};

// The packet at `p` (188 bytes). False when it is out of step, was received with errors, or carries nothing.
inline bool readPacket(const uint8_t* p, TsPacket& out) {
    if (p[0] != 0x47 || (p[1] & 0x80)) return false;
    const int afc = (p[3] >> 4) & 0x03;
    if (!(afc & 0x01)) return false;
    const int off = afc == 0x03 ? 5 + p[4] : 4;     // p[4] may say up to 255
    if (off >= kPacket) return false;
    out.pid = ((p[1] & 0x1f) << 8) | p[2];
    out.start = (p[1] & 0x40) != 0;
    out.cc = p[3] & 0x0f;
    out.payload = p + off;
    out.len = kPacket - off;
    return true;
}

// The program clock (PCR, 90 kHz) in the packet at `p` when it is on `pid`, or -1.
inline int64_t packetPcr(const uint8_t* p, int pid) {
    if (p[0] != 0x47 || (p[1] & 0x80) || (((p[1] & 0x1f) << 8) | p[2]) != pid) return -1;
    if (!(p[3] & 0x20) || p[4] < 7 || !(p[5] & 0x10)) return -1;
    return ((int64_t)p[6] << 25) | ((int64_t)p[7] << 17) | ((int64_t)p[8] << 9) | ((int64_t)p[9] << 1) | (p[10] >> 7);
}

// ---- times ----

// a - b for two times less than 13 hours apart, whichever side of the counter's wrap each is on.
inline int64_t ptsDiff(int64_t a, int64_t b) {
    const int64_t d = (a - b) & (kPtsWrap - 1);
    return d >= kPtsWrap / 2 ? d - kPtsWrap : d;
}

// The PTS (90 kHz) of the PES that begins at `pes`; false when it is not one or has none.
inline bool pesPts(const uint8_t* pes, size_t len, int64_t& pts) {
    if (len < 14 || pes[0] != 0x00 || pes[1] != 0x00 || pes[2] != 0x01) return false;
    if ((pes[6] & 0xc0) != 0x80 || !(pes[7] & 0x80) || pes[8] < 5) return false;
    const uint8_t* p = pes + 9;
    pts = ((int64_t)(p[0] & 0x0e) << 29) | ((int64_t)p[1] << 22) | ((int64_t)(p[2] & 0xfe) << 14) |
          ((int64_t)p[3] << 7) | (int64_t)(p[4] >> 1);
    return true;
}

// What a PES carries, behind its header. False when it is not one.
inline bool pesPayload(const uint8_t* pes, size_t len, const uint8_t** es, size_t* esLen) {
    if (len < 9 || pes[0] != 0 || pes[1] != 0 || pes[2] != 1) return false;
    const size_t off = 9 + (size_t)pes[8];
    if (off > len) return false;
    *es = pes + off;
    *esLen = len - off;
    return true;
}

}  // namespace nanots
