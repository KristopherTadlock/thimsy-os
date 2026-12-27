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

// See MediaCsd.h. Written, not compiled yet (decision OA-36).

#include "MediaCsd.h"

#include <string.h>

#include <vector>

namespace nanolinux {
namespace media {

namespace {

const uint8_t kStartCode[4] = {0, 0, 0, 1};

void appendNal(Bytes* out, const uint8_t* nal, size_t size) {
    out->insert(out->end(), kStartCode, kStartCode + 4);
    out->insert(out->end(), nal, nal + size);
}

bool same(const char* a, const char* b) {
    return a && b && strcmp(a, b) == 0;
}

// The bytes after each 00 00 01 start code, with the code value (the byte after it) at [0].
struct StartCode {
    size_t at;   // the first byte after 00 00 01
};

std::vector<StartCode> startCodes(const uint8_t* d, size_t n) {
    std::vector<StartCode> out;
    for (size_t i = 0; i + 3 <= n; i++) {
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
            out.push_back({i + 3});
            i += 2;
        }
    }
    return out;
}

int mpegVideoKey(const uint8_t* d, size_t n) {
    for (const StartCode& s : startCodes(d, n)) {
        if (s.at >= n) break;
        const uint8_t code = d[s.at];
        if (code == 0xB3) return 1;                 // sequence header
        if (code == 0x00 && s.at + 2 < n) {         // picture header
            const int type = (d[s.at + 2] >> 3) & 7;
            return type == 1 ? 1 : 0;
        }
    }
    return -1;
}

int mpeg4Key(const uint8_t* d, size_t n) {
    for (const StartCode& s : startCodes(d, n)) {
        if (s.at + 1 >= n) break;
        if (d[s.at] == 0xB6) return (d[s.at + 1] >> 6) == 0 ? 1 : 0;   // VOP: vop_coding_type I
    }
    return -1;
}

int vp9Key(const uint8_t* d, size_t n) {
    if (n < 1) return -1;
    int bit = 7;
    auto next = [&]() -> int {
        const int v = (d[0] >> bit) & 1;
        bit--;
        return v;
    };
    const int marker = (next() << 1) | next();
    if (marker != 2) return -1;
    const int low = next();
    const int high = next();
    const int profile = (high << 1) | low;
    if (profile == 3) next();                       // reserved_zero
    if (bit < 1) return -1;
    if (next()) return 0;                           // show_existing_frame
    return next() == 0 ? 1 : 0;                     // frame_type: 0 is KEY_FRAME
}

}  // namespace

std::vector<NalSpan> annexbNals(const uint8_t* data, size_t size) {
    std::vector<NalSpan> out;
    if (!data) return out;
    const std::vector<StartCode> codes = startCodes(data, size);
    for (size_t k = 0; k < codes.size(); k++) {
        const size_t begin = codes[k].at;
        size_t end = k + 1 < codes.size() ? codes[k + 1].at - 3 : size;
        while (end > begin && data[end - 1] == 0) end--;   // a 4-byte start code's zero, trailing zeros
        if (end > begin) out.push_back({begin, end - begin});
    }
    return out;
}

bool h264Csd(const uint8_t* data, size_t size, Bytes* sps, Bytes* pps) {
    Bytes s, p;
    for (const NalSpan& n : annexbNals(data, size)) {
        const int type = data[n.offset] & 0x1f;
        if (type == 7) appendNal(&s, data + n.offset, n.size);
        if (type == 8) appendNal(&p, data + n.offset, n.size);
    }
    if (s.empty() || p.empty()) return false;
    if (sps) *sps = s;
    if (pps) *pps = p;
    return true;
}

Bytes hevcCsd(const uint8_t* data, size_t size) {
    Bytes out;
    bool haveSps = false;
    for (const NalSpan& n : annexbNals(data, size)) {
        const int type = (data[n.offset] >> 1) & 0x3f;
        if (type == 32 || type == 33 || type == 34) appendNal(&out, data + n.offset, n.size);
        if (type == 33) haveSps = true;
    }
    if (!haveSps) out.clear();
    return out;
}

bool splitXiph(const uint8_t* data, size_t size, std::vector<Bytes>* headers) {
    if (!data || !headers) return false;
    std::vector<Bytes> out;
    if (size >= 6 && ((data[0] << 8) | data[1]) == 30) {
        // Three times: a 16-bit big-endian size, then the header.
        size_t pos = 0;
        for (int i = 0; i < 3; i++) {
            if (pos + 2 > size) return false;
            const size_t len = ((size_t)data[pos] << 8) | data[pos + 1];
            pos += 2;
            if (pos + len > size) return false;
            out.emplace_back(data + pos, data + pos + len);
            pos += len;
        }
    } else if (size >= 3 && data[0] == 2) {
        // "2", the laced sizes of the first two headers, then the three headers.
        size_t pos = 1;
        size_t lens[2] = {0, 0};
        for (int i = 0; i < 2; i++) {
            while (pos < size && data[pos] == 0xff) {
                lens[i] += 0xff;
                pos++;
            }
            if (pos >= size) return false;
            lens[i] += data[pos++];
        }
        if (pos + lens[0] + lens[1] > size) return false;
        out.emplace_back(data + pos, data + pos + lens[0]);
        pos += lens[0];
        out.emplace_back(data + pos, data + pos + lens[1]);
        pos += lens[1];
        out.emplace_back(data + pos, data + size);
    } else {
        return false;
    }
    for (const Bytes& h : out)
        if (h.empty()) return false;
    *headers = out;
    return true;
}

Bytes joinXiph(const std::vector<Bytes>& headers) {
    Bytes out;
    if (headers.size() != 3) return out;
    out.push_back(2);
    for (int i = 0; i < 2; i++) {
        size_t len = headers[i].size();
        while (len >= 0xff) {
            out.push_back(0xff);
            len -= 0xff;
        }
        out.push_back((uint8_t)len);
    }
    for (const Bytes& h : headers) out.insert(out.end(), h.begin(), h.end());
    return out;
}

Bytes vorbisEmptyComment() {
    // packet type 3, "vorbis", vendor length 0, comment count 0, framing bit.
    return Bytes{0x03, 'v', 'o', 'r', 'b', 'i', 's', 0, 0, 0, 0, 0, 0, 0, 0, 0x01};
}

size_t vorbisPacketSize(const uint8_t* data, size_t size) {
    if (size <= 4) return size;
    for (size_t i = size - 4; i < size; i++)
        if (data[i] != 0xFF) return size;
    return size - 4;
}

Bytes flacCsd(const uint8_t* streaminfo, size_t size) {
    Bytes out;
    if (!streaminfo || size != 34) return out;
    out = {'f', 'L', 'a', 'C', 0x80, 0x00, 0x00, 0x22};   // last block, type 0 (STREAMINFO), 34 bytes
    out.insert(out.end(), streaminfo, streaminfo + size);
    return out;
}

int aacRateIndex(int sampleRate) {
    static const int kRates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                   22050, 16000, 12000, 11025, 8000,  7350};
    for (int i = 0; i < 13; i++)
        if (kRates[i] == sampleRate) return i;
    return 15;
}

Bytes aacConfig(int objectType, int sampleRate, int channels) {
    const int idx = aacRateIndex(sampleRate);
    if (idx == 15 || objectType < 1 || objectType > 30 || channels < 0 || channels > 15) return Bytes();
    return Bytes{(uint8_t)((objectType << 3) | (idx >> 1)), (uint8_t)(((idx & 1) << 7) | (channels << 3))};
}

Bytes adtsConfig(int adtsObjectType, bool sbr, bool ps, int outputRate, int channels) {
    const int config = channels >= 1 && channels <= 6 ? channels : channels == 8 ? 7 : 0;
    if (sbr || ps) {
        Bytes core = aacConfig(2, outputRate / 2, ps ? 1 : config);
        if (!core.empty()) return core;
        // No index for the core rate: plain AAC LC at the output rate.
    }
    const int objectType = adtsObjectType >= 1 && adtsObjectType <= 4 ? adtsObjectType : 2;
    return aacConfig(objectType, outputRate, config);
}

size_t adtsHeaderSize(const uint8_t* data, size_t size) {
    if (!data || size < 7) return 0;
    if (data[0] != 0xFF || (data[1] & 0xF6) != 0xF0) return 0;
    const size_t len = (data[1] & 0x01) ? 7 : 9;   // protection_absent
    return len <= size ? len : 0;
}

Bytes le64(int64_t value) {
    Bytes out(8);
    const uint64_t v = (uint64_t)value;
    for (int i = 0; i < 8; i++) out[i] = (uint8_t)(v >> (8 * i));
    return out;
}

int64_t readLe64(const uint8_t* data, size_t size) {
    if (!data || size != 8) return 0;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)data[i] << (8 * i);
    return (int64_t)v;
}

int isKeyPacket(const char* ffName, const uint8_t* data, size_t size) {
    if (!ffName || !data || size == 0) return -1;
    if (same(ffName, "h264")) {
        const std::vector<NalSpan> nals = annexbNals(data, size);
        if (nals.empty()) return -1;
        for (const NalSpan& n : nals)
            if ((data[n.offset] & 0x1f) == 5) return 1;
        return 0;
    }
    if (same(ffName, "hevc")) {
        const std::vector<NalSpan> nals = annexbNals(data, size);
        if (nals.empty()) return -1;
        for (const NalSpan& n : nals) {
            const int type = (data[n.offset] >> 1) & 0x3f;
            if (type >= 16 && type <= 23) return 1;
        }
        return 0;
    }
    if (same(ffName, "mpeg2video") || same(ffName, "mpeg1video")) return mpegVideoKey(data, size);
    if (same(ffName, "mpeg4")) return mpeg4Key(data, size);
    if (same(ffName, "vp8")) return (data[0] & 1) == 0 ? 1 : 0;
    if (same(ffName, "vp9")) return vp9Key(data, size);
    return -1;
}

}  // namespace media
}  // namespace nanolinux
