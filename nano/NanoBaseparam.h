/*
 * Copyright (C) 2026 GammaOS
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

// The screen calibration's records in Rockchip's baseparameter image, in memory: NanoScreenCal.cpp reads the
// partition, calls update() and writes back the blocks that changed.
//
// The image (u-boot include/edid.h): "BASP", u16 major, u16 minor, 8 connector headers {u32 type, u32 id,
// u32 offset}, then per-connector base2_disp_info records. u-boot only uses a record whose screen_info[0]
// names the same connector type and id, and checks its CRC32 (crc over the first 36932 bytes for 2.x, crc2
// over the first 49840 bytes for 3.0). The stock RG DS image only has Rockchip's template records (HDMI plus
// an empty DSI 0), so nothing applied; update() makes real records for both DSI connectors.
//
// The factory's other records are never touched, and an image laid out in a way not known here is left as it is.

#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <string>
#include <vector>

#include <zlib.h>

namespace baseparam {

constexpr uint32_t kDsi = 16;   // DRM_MODE_CONNECTOR_DSI
constexpr int kSlots = 8;
constexpr size_t kHeaders = 8 + 12 * (size_t)kSlots;   // where the first record can start
constexpr size_t kOffScreen = 8, kScreenSize = 72, kOffBcsh = 296, kOffOverscan = 304;
constexpr size_t kOffGamma = 316, kOffCubic = 6462, kCubicCap = 4913;
constexpr size_t kV2Crc = 36932, kV3Size = 49844, kV3Crc2 = 49840;
constexpr size_t kBlock = 4096;   // what is written at a time

inline void put16(uint8_t* p, uint16_t v) { memcpy(p, &v, 2); }
inline void put32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
inline uint32_t get32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
inline uint16_t get16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }

// One panel and its calibration.
struct Screen {
    bool known = false;      // its connector and mode were found; its record is left alone otherwise
    uint32_t id = 0;         // the DSI controller
    int32_t mode[13] = {};   // the record's drm mode: clock, the h and v timings, refresh, vscan, flags, 0
    int bcsh[4] = { 50, 50, 50, 50 };       // brightness, contrast, saturation, hue; 50 = untouched
    int levels[3] = { 100, 100, 100 };      // red, green, blue in percent; 100 = untouched
    bool cubic = false;      // its levels go in the 3D LUT, not in the gamma LUT

    bool levelsNeutral() const { return levels[0] == 100 && levels[1] == 100 && levels[2] == 100; }
    bool neutral() const {
        return bcsh[0] == 50 && bcsh[1] == 50 && bcsh[2] == 50 && bcsh[3] == 50 && levelsNeutral();
    }
};

using Image = std::vector<uint8_t>;

inline uint32_t slotType(const Image& m, int i) { return get32(&m[8 + 12 * (size_t)i]); }
inline uint32_t slotId(const Image& m, int i) { return get32(&m[12 + 12 * (size_t)i]); }
inline size_t slotOffset(const Image& m, int i) { return get32(&m[16 + 12 * (size_t)i]); }

// Slot `i`'s record may be written: it lies whole behind the headers and shares no byte with the record of
// another slot in use (`taken` is one about to be).
inline bool writable(const Image& m, int i, size_t rec, int taken) {
    const size_t at = slotOffset(m, i);
    if (at < kHeaders || rec > m.size() || at > m.size() - rec) return false;
    for (int j = 0; j < kSlots; j++) {
        const size_t other = slotOffset(m, j);
        if (j == i || !other || (!slotType(m, j) && j != taken)) continue;
        if (at < other + rec && other < at + rec) return false;
    }
    return true;
}

// A DSI record holds a calibration: one made here, which may be older than the settings (a factory reset
// keeps the partition).
inline bool calibrated(const Image& m, size_t rec) {
    for (int i = 0; i < kSlots; i++) {
        const size_t at = slotOffset(m, i);
        if (slotType(m, i) != kDsi || at < kHeaders || rec > m.size() || at > m.size() - rec) continue;
        const uint8_t* r = &m[at];
        if (get32(r + kOffScreen) != kDsi) continue;
        for (size_t f = 0; f < 4; f++) if (get16(r + kOffBcsh + 2 * f) != 50) return true;
        if (get16(r + kOffGamma) || get16(r + kOffCubic)) return true;
    }
    return false;
}

inline void writeRecord(Image* m, int slot, const Screen& s, bool v3) {
    put32(&(*m)[8 + 12 * (size_t)slot], kDsi);
    put32(&(*m)[12 + 12 * (size_t)slot], s.id);
    uint8_t* r = &(*m)[slotOffset(*m, slot)];
    memcpy(r, "DISP_", 5);
    r[5] = (uint8_t)('0' + slot);
    memset(r + kOffScreen, 0, 4 * kScreenSize);
    put32(r + kOffScreen, kDsi);
    put32(r + kOffScreen + 4, s.id);
    memcpy(r + kOffScreen + 8, s.mode, sizeof s.mode);
    for (size_t f = 0; f < 4; f++) put16(r + kOffBcsh + 2 * f, (uint16_t)s.bcsh[f]);
    if (get32(r + kOffOverscan) == 0) {
        put32(r + kOffOverscan, 100);
        for (size_t k = 0; k < 4; k++) put16(r + kOffOverscan + 4 + 2 * k, 100);
    }
    // Levels, in the table this port uses; the other table stays empty so the composer never loads the
    // shared gamma LUT onto port 0 and locks port 1 out of it.
    memset(r + kOffGamma, 0, kOffCubic - kOffGamma);
    memset(r + kOffCubic, 0, 2 + 3 * 2 * kCubicCap);
    if (!s.levelsNeutral()) {
        const double gain[3] = { s.levels[0] / 100.0, s.levels[1] / 100.0, s.levels[2] / 100.0 };
        if (s.cubic) {
            put16(r + kOffCubic, 729);
            for (size_t i = 0; i < 729; i++) {
                const size_t idx[3] = { i % 9, (i / 9) % 9, i / 81 };   // red fastest
                for (size_t ch = 0; ch < 3; ch++)
                    put16(r + kOffCubic + 2 + ch * 2 * kCubicCap + 2 * i,
                          (uint16_t)lround((double)idx[ch] * 4095.0 / 8.0 * gain[ch]));
            }
        } else {
            put16(r + kOffGamma, 1024);
            for (size_t i = 0; i < 1024; i++)
                for (size_t ch = 0; ch < 3; ch++)
                    put16(r + kOffGamma + 2 + ch * 2048 + 2 * i,
                          (uint16_t)lround((double)i / 1023.0 * gain[ch] * 0xffff));
        }
    }
    put32(r + kV2Crc, (uint32_t)crc32(0, r, (uInt)kV2Crc));
    if (v3) put32(r + kV3Crc2, (uint32_t)crc32(0, r, (uInt)kV3Crc2));
}

// Puts both screens' calibration into the image. Untouched settings change it only where a calibration is
// still in it, so a stock image stays as it is. What could not be written is said in `note`, for the log.
inline void update(Image* m, const Screen screens[2], std::string* note) {
    if (m->size() < kHeaders || memcmp(m->data(), "BASP", 4)) { *note = "not a BASP image, left alone"; return; }
    const uint16_t major = get16(&(*m)[4]), minor = get16(&(*m)[6]);
    const bool v3 = major == 3 && minor == 0;
    if (major != 2 && !v3) {
        *note = "v" + std::to_string(major) + "." + std::to_string(minor) + " is not known, left alone";
        return;
    }
    const size_t rec = v3 ? kV3Size : kV2Crc + 4;
    if (screens[0].neutral() && screens[1].neutral() && !calibrated(*m, rec)) return;
    if (screens[0].known && screens[1].known && screens[0].id == screens[1].id) {
        *note = "both screens are on DSI " + std::to_string(screens[0].id) + ", left alone";
        return;
    }
    int slot[2] = { -1, -1 };
    for (int s = 0; s < 2; s++) {
        if (!screens[s].known) { *note += s ? " bottom screen not found;" : " top screen not found;"; continue; }
        const int taken = s ? slot[0] : -1;
        int found = -1;
        for (int i = 0; i < kSlots && found < 0; i++)
            if (slotType(*m, i) == kDsi && slotId(*m, i) == screens[s].id) found = i;
        if (found >= 0 && !writable(*m, found, rec, taken)) found = kSlots;   // its place is no good: no second one
        for (int i = 0; i < kSlots && found < 0; i++)
            if (!slotType(*m, i) && i != taken && writable(*m, i, rec, taken)) found = i;
        if (found >= 0 && found < kSlots) slot[s] = found;
        else *note += " no usable slot for DSI " + std::to_string(screens[s].id) + ";";
    }
    for (int s = 0; s < 2; s++) if (slot[s] >= 0) writeRecord(m, slot[s], screens[s], v3);
}

// The blocks in which `now` differs from `was` (of the same size), the headers' block last.
struct Range { size_t at, size; };
inline std::vector<Range> changedBlocks(const Image& was, const Image& now) {
    std::vector<Range> out;
    for (size_t end = now.size(); end > 0;) {
        const size_t at = (end - 1) / kBlock * kBlock;
        if (memcmp(&was[at], &now[at], end - at)) out.push_back({ at, end - at });
        end = at;
    }
    return out;
}

}  // namespace baseparam
