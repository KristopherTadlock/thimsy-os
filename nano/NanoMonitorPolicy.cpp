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

#include "NanoMonitorPolicy.h"
#include "NanoJson.h"   // njson::nonFinite

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <cmath>
#include <sstream>

namespace android {
namespace monpolicy {

namespace {

// Auto's steps are this far apart in autoRank; each is ordered within (AUTO_STEP).
constexpr int64_t kAutoStep = 10000000000000000LL;
// Within autoRank's last two steps: 1080p, then lower resolutions, then higher ones (AUTO_SIDE).
constexpr int64_t kAutoSide = 1000000000000000LL;

// Java's Math.round(float): the nearest whole number, halves up.
int64_t roundHalfUp(float v) {
    return static_cast<int64_t>(std::floor(v + 0.5f));
}

// How near hz is to a nominal rate, for autoRank: in hundredths of a Hz, the higher rate first on a
// tie (60 before 59.94 and 60.06, 120 before 119.88). Below 200,000.
int64_t nearest(float hz, float nominal) {
    return std::min<int64_t>(roundHalfUp(std::fabs(hz - nominal) * 100.0f), 99999) * 2 +
           (hz >= nominal ? 0 : 1);
}

// A whole number as Integer.parseInt takes it (an optional sign, then digits); false otherwise.
bool parseInt(const std::string& s, long* out) {
    if (s.empty() || s.size() > 11) return false;
    size_t i = (s[0] == '+' || s[0] == '-') ? 1 : 0;
    if (i == s.size()) return false;
    for (size_t k = i; k < s.size(); k++)
        if (s[k] < '0' || s[k] > '9') return false;
    *out = strtol(s.c_str(), nullptr, 10);
    return true;
}

// A rate: the whole string a finite number (no spaces); false otherwise. "nan" and "inf" are told on the
// bits: Nano is built with -ffast-math, under which a range check may let a NaN through.
bool parseFloat(const std::string& s, float* out) {
    if (s.empty() || s.size() > 32 || s.find_first_of(" \t\n") != std::string::npos) return false;
    char* end = nullptr;
    errno = 0;
    const float v = strtof(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0' || njson::nonFinite(v)) return false;
    *out = v;
    return true;
}

std::vector<std::string> words(const std::string& line) {
    std::vector<std::string> out;
    std::istringstream in(line);
    std::string w;
    while (in >> w) out.push_back(w);
    return out;
}

// --- SHA-256 (FIPS 180-4) -------------------------------------------------------------------------

constexpr uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void sha256Block(uint32_t h[8], const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const uint32_t ch = (e & f) ^ (~e & g);
        const uint32_t t1 = k + s1 + ch + kK[i] + w[i];
        const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = s0 + maj;
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}

}  // namespace

// --- Modes ----------------------------------------------------------------------------------------

bool Mode::matches(int w, int h, float r) const {
    return w == width && h == height && std::fabs(r - hz) < 0.5f;
}

std::string text(const Mode& m) {
    const int64_t whole = roundHalfUp(m.hz);
    std::string rate = std::to_string(whole);
    if (std::fabs(m.hz - (float)whole) >= 0.005f) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.2f", (double)m.hz);
        rate = buf;
        if (!rate.empty() && rate.back() == '0') rate.pop_back();
    }
    return std::to_string(m.width) + "x" + std::to_string(m.height) + "@" + rate;
}

bool of(const std::string& width, const std::string& height, const std::string& hz, Mode* out) {
    long w = 0, h = 0;
    float r = 0.0f;
    if (!parseInt(width, &w) || !parseInt(height, &h) || !parseFloat(hz, &r)) return false;
    if (w < 1 || w > 16384 || h < 1 || h > 16384 || !(r >= 1.0f && r <= 1000.0f)) return false;
    out->width = (int)w;
    out->height = (int)h;
    out->hz = r;
    return true;
}

bool parse(const std::string& value, Mode* out) {
    const size_t x = value.find('x');
    const size_t at = value.find('@');
    if (x == std::string::npos || x == 0 || at == std::string::npos || at <= x + 1) return false;
    return of(value.substr(0, x), value.substr(x + 1, at - x - 1), value.substr(at + 1), out);
}

bool listed(int width, int height, bool uhd) {
    if (width > 3840 || width < 640 || height < 480) return false;
    return uhd || width < 3840;
}

bool offered(int width, int height, float hz, bool dual, bool uhd) {
    return listed(width, height, uhd) && (!dual || hz >= kMinDualHz - 0.5f);
}

int find(const std::vector<Mode>& modes, const Mode& m) {
    int best = -1;
    for (size_t i = 0; i < modes.size(); i++) {
        if (!m.matches(modes[i].width, modes[i].height, modes[i].hz)) continue;
        if (best < 0 || std::fabs(modes[i].hz - m.hz) < std::fabs(modes[(size_t)best].hz - m.hz)) best = (int)i;
    }
    return best;
}

// --- Auto -----------------------------------------------------------------------------------------

int64_t autoRank(int width, int height, float hz) {
    const float off60 = std::fabs(hz - 60.0f);
    const bool near60 = off60 <= kNear60Hz;
    const bool at50 = std::fabs(hz - 50.0f) <= kNominalHz;
    const bool at120 = std::fabs(hz - 120.0f) <= kNominalHz;
    const bool slow = hz < 50.0f - kNominalHz;   // under about 50 Hz: 30, 25 or 24
    // Nearest 60 Hz first (in hundredths of a Hz), the higher rate on a tie: below 200,000.
    const int64_t rate = nearest(hz, 60.0f);
    // A size is smaller or larger by its lines, then by its width; within a step the size nearest
    // 1080p comes first (720p before 480p, 1440p before 4K). Below 2^28.
    const int64_t fhd = 1080LL * 16384 + 1920;
    const int64_t size = (int64_t)std::min(height, 16383) * 16384 + std::min(width, 16383);
    const int64_t distance = size > fhd ? size - fhd : fhd - size;
    const bool lower = size < fhd;
    if (size == fhd && near60) return rate;
    // Steps 2 and 3: the rate nearest 50 or 120 Hz first (120 before 119.88, 50 before 49.5).
    if (size == fhd && at50) return kAutoStep + nearest(hz, 50.0f);
    if (size == fhd && at120) return 2 * kAutoStep + nearest(hz, 120.0f);
    if (size == fhd && !slow) return 3 * kAutoStep + rate;
    // Steps 5 and 6 put the rate below the size, as the other steps do: at one size the rate
    // nearest 60 Hz first.
    if (lower && near60) return 4 * kAutoStep + distance * 200000 + rate;
    if (size > fhd && (near60 || at50)) return 5 * kAutoStep + (distance * 2 + (near60 ? 0 : 1)) * 200000 + rate;
    const int64_t side = size == fhd ? 0 : lower ? kAutoSide : 2 * kAutoSide;
    return (slow ? 7 : 6) * kAutoStep + side + distance * 1000000 + rate;
}

int autoMode(const std::vector<Mode>& modes, int atConnect, bool dual, bool uhd) {
    int best = -1;
    int64_t bestRank = 0;
    for (size_t i = 0; i < modes.size(); i++) {
        const Mode& m = modes[i];
        if (!offered(m.width, m.height, m.hz, dual, uhd)) continue;
        const int64_t rank = autoRank(m.width, m.height, m.hz);
        if (best < 0 || rank < bestRank) {
            best = (int)i;
            bestRank = rank;
        }
    }
    if (best >= 0) return best;
    if (atConnect >= 0 && atConnect < (int)modes.size()) return atConnect;
    return modes.empty() ? -1 : 0;
}

bool nativeSize(int width, int height, int* outWidth, int* outHeight) {
    if (width <= 0 || height <= 0) return false;
    if ((int64_t)width * 9 > (int64_t)height * 16) width = height * 16 / 9;
    *outWidth = width;
    *outHeight = height;
    return true;
}

void autoSize(int* width, int* height) {
    if (*width == 3840 && *height == 2160) {
        *width = 1920;
        *height = 1080;
    }
}

// The native step's pick at w x h: the offered mode nearest 60 Hz of 49 Hz or more, -1 for none.
static int nativeStep(const std::vector<Mode>& modes, int w, int h, bool dual, bool uhd) {
    int best = -1;
    for (size_t i = 0; i < modes.size(); i++) {
        const Mode& m = modes[i];
        if (m.width != w || m.height != h) continue;
        if (m.hz < 50.0f - kNominalHz) continue;
        if (!offered(m.width, m.height, m.hz, dual, uhd)) continue;
        if (best < 0 || nearest(m.hz, 60.0f) < nearest(modes[(size_t)best].hz, 60.0f)) best = (int)i;
    }
    return best;
}

int autoMode(const std::vector<Mode>& modes, int atConnect, bool dual, bool uhd, int nativeWidth,
             int nativeHeight) {
    int w = 0, h = 0;
    if (nativeSize(nativeWidth, nativeHeight, &w, &h)) {
        autoSize(&w, &h);
        const int best = nativeStep(modes, w, h, dual, uhd);
        if (best >= 0) return best;
    }
    return autoMode(modes, atConnect, dual, uhd);
}

int roundedNativeMode(const std::vector<Mode>& modes, bool dual, bool uhd, int nativeWidth, int nativeHeight) {
    constexpr int kRounding = 8;   // a timing's width is often a multiple of 8 (1368 x 768)
    int w = 0, h = 0;
    if (!nativeSize(nativeWidth, nativeHeight, &w, &h)) return -1;
    if (nativeWidth == w || nativeWidth - w >= kRounding) return -1;
    return nativeStep(modes, nativeWidth, nativeHeight, dual, uhd);
}

Choice monitorMode(const std::vector<Mode>& modes, int atConnect, const Mode* trial, const Mode* stored,
                   bool dual, bool uhd, int nativeWidth, int nativeHeight) {
    Choice c;
    if (trial != nullptr && offered(trial->width, trial->height, trial->hz, dual, uhd)) {
        const int i = find(modes, *trial);
        if (i >= 0) {
            c.index = i;
            c.why = kWhyTrial;
            return c;
        }
    }
    if (stored != nullptr && offered(stored->width, stored->height, stored->hz, dual, uhd)) {
        const int i = find(modes, *stored);
        if (i >= 0) {
            c.index = i;
            c.why = kWhyUser;
            return c;
        }
    }
    c.index = autoMode(modes, atConnect, dual, uhd, nativeWidth, nativeHeight);
    c.why = kWhyAuto;
    return c;
}

std::string tryRefusal(const std::vector<Mode>& modes, const Mode& m, bool dual, bool uhd) {
    if (m.width > 3840) return "wider than 3840";
    if (m.width < 640 || m.height < 480) return "smaller than 640x480";
    if (!listed(m.width, m.height, uhd))
        return "3840 wide needs a build that composes it into one layer (ro.gammaos.display.uhd)";
    if (!offered(m.width, m.height, m.hz, dual, uhd))
        return "below " + std::to_string((int)roundHalfUp(kMinDualHz)) + " Hz in Dual Screen";
    if (find(modes, m) < 0) return "not one of the monitor's modes";
    return std::string();
}

std::vector<int> listOrder(const std::vector<Mode>& modes, bool dual, bool uhd) {
    std::vector<int> order;
    for (size_t i = 0; i < modes.size(); i++)
        if (offered(modes[i].width, modes[i].height, modes[i].hz, dual, uhd)) order.push_back((int)i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const Mode& ma = modes[(size_t)a];
        const Mode& mb = modes[(size_t)b];
        const int64_t areaA = (int64_t)ma.width * ma.height, areaB = (int64_t)mb.width * mb.height;
        if (areaA != areaB) return areaA > areaB;
        if (ma.width != mb.width) return ma.width > mb.width;
        return ma.hz > mb.hz;
    });
    return order;
}

std::string propValue(const Mode* held, const std::string& why) {
    return held == nullptr ? std::string() : text(*held) + ";" + why;
}

// --- The key and the store ------------------------------------------------------------------------

std::vector<uint8_t> sha256(const std::string& data) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::string msg = data;
    const uint64_t bits = (uint64_t)data.size() * 8;
    msg.push_back((char)0x80);
    while (msg.size() % 64 != 56) msg.push_back('\0');
    for (int i = 7; i >= 0; i--) msg.push_back((char)((bits >> (i * 8)) & 0xff));
    for (size_t off = 0; off < msg.size(); off += 64)
        sha256Block(h, reinterpret_cast<const uint8_t*>(msg.data()) + off);
    std::vector<uint8_t> out(32);
    for (int i = 0; i < 8; i++) {
        out[(size_t)i * 4] = (uint8_t)(h[i] >> 24);
        out[(size_t)i * 4 + 1] = (uint8_t)(h[i] >> 16);
        out[(size_t)i * 4 + 2] = (uint8_t)(h[i] >> 8);
        out[(size_t)i * 4 + 3] = (uint8_t)h[i];
    }
    return out;
}

std::string monitorKey(const std::string& pnpId, const std::string& productId, int modelYear,
                       const std::string& name) {
    if (pnpId.empty() && productId.empty()) return std::string();
    const std::string id = pnpId + "\n" + productId + "\n" + std::to_string(modelYear) + "\n" + name;
    const std::vector<uint8_t> digest = sha256(id);
    std::string key;
    char buf[3];
    for (int i = 0; i < 8; i++) {
        snprintf(buf, sizeof(buf), "%02x", digest[(size_t)i]);
        key += buf;
    }
    return key;
}

bool Store::isKey(const std::string& key) {
    if (key.empty() || key.size() > 64) return false;
    for (char c : key)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

Store Store::parse(const std::string& text) {
    Store store;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const std::vector<std::string> f = words(line);
        if (f.size() == 3 && f[0] == "mode" && isKey(f[1])) {
            Mode m;
            if (monpolicy::parse(f[2], &m)) store.modes[f[1]] = m;
        } else if (f.size() == 2 && f[0] == "applying" && isKey(f[1])) {
            store.applying.insert(f[1]);
        } else if (f.size() == 2 && f[0] == "nonative" && isKey(f[1])) {
            store.noNative.insert(f[1]);
        } else if (f.size() == 3 && f[0] == "crashkeep" && isKey(f[1])) {
            long n = 0;
            if (parseInt(f[2], &n) && n > 0 && n < 1000000) store.crashKept[f[1]] = (int)n;
        }
    }
    return store;
}

std::string Store::format() const {
    std::string out;
    for (const auto& e : modes) out += "mode " + e.first + " " + text(e.second) + "\n";
    for (const std::string& k : applying) out += "applying " + k + "\n";
    for (const std::string& k : noNative) out += "nonative " + k + "\n";
    for (const auto& e : crashKept) out += "crashkeep " + e.first + " " + std::to_string(e.second) + "\n";
    return out;
}

std::vector<std::string> Store::settle(bool cleanEnd, bool frameworkCrash) {
    std::vector<std::string> dropped;
    for (auto it = crashKept.begin(); it != crashKept.end();) {
        if (applying.count(it->first) == 0) {
            it = crashKept.erase(it);
        } else {
            ++it;
        }
    }
    if (cleanEnd) {
        applying.clear();
        crashKept.clear();
        return dropped;
    }
    const std::vector<std::string> keys(applying.begin(), applying.end());
    for (const std::string& key : keys) {
        const auto kept = crashKept.find(key);
        const int n = kept == crashKept.end() ? 0 : kept->second;
        if (frameworkCrash && n < kCrashKeeps) {
            applying.erase(key);
            crashKept[key] = n + 1;
        } else {
            crashKept.erase(key);
            if (dropIfApplying(key)) dropped.push_back(key);
        }
    }
    return dropped;
}

bool Store::dropIfApplying(const std::string& key) {
    if (key.empty() || applying.erase(key) == 0) return false;
    modes.erase(key);
    noNative.insert(key);
    return true;
}

bool Store::unplugged(const std::string& key) {
    return !key.empty() && applying.erase(key) > 0;
}

int64_t Applying::update(bool atMode, int64_t nowMs) {
    if (!atMode) {
        activeSince = -1;
        return -1;
    }
    if (activeSince < 0) activeSince = nowMs;
    return std::max<int64_t>(0, activeSince + kApplyingMs - nowMs);
}

// --- EDID -----------------------------------------------------------------------------------------

bool parseEdid(const uint8_t* d, size_t size, Edid* out) {
    constexpr size_t kBlock = 128, kDescriptors = 54, kDescriptor = 18;
    if (d == nullptr || size < kBlock) return false;
    if (d[0] != 0 || d[7] != 0) return false;
    for (int i = 1; i < 7; i++)
        if (d[i] != 0xff) return false;
    unsigned sum = 0;
    for (size_t i = 0; i < kBlock; i++) sum += d[i];
    if ((sum & 0xff) != 0) return false;
    const int maker = d[8] << 8 | d[9];
    std::string pnp;
    for (int shift = 10; shift >= 0; shift -= 5) {
        const int letter = (maker >> shift) & 0x1f;
        if (letter < 1 || letter > 26) return false;
        pnp.push_back((char)('A' + letter - 1));
    }
    Edid e;
    e.pnpId = pnp;
    e.productId = d[10] | d[11] << 8;
    e.modelYear = d[16] == 0xff ? 1990 + d[17] : -1;
    bool timing = false;
    // The first descriptor is the preferred timing; look further only in an EDID that broke that
    // rule. A display descriptor (name, range limits) has a pixel clock of 0.
    for (size_t at = kDescriptors; at < kDescriptors + 4 * kDescriptor; at += kDescriptor) {
        const int clock = d[at] | d[at + 1] << 8;   // 10 kHz units
        if (clock == 0) {
            if (d[at + 3] == 0xfc && e.name.empty()) {   // the display name: up to 13 bytes, 0x0a ends it
                std::string name;
                for (size_t k = at + 5; k < at + kDescriptor; k++) {
                    if (d[k] == 0x0a) break;
                    name.push_back(d[k] >= 0x20 && d[k] < 0x7f ? (char)d[k] : '?');
                }
                while (!name.empty() && name.back() == ' ') name.pop_back();
                e.name = name;
            }
            continue;
        }
        if (timing) continue;
        const int hActive = d[at + 2] | (d[at + 4] & 0xf0) << 4;
        const int hBlank = d[at + 3] | (d[at + 4] & 0x0f) << 8;
        int vActive = d[at + 5] | (d[at + 7] & 0xf0) << 4;
        const int vBlank = d[at + 6] | (d[at + 7] & 0x0f) << 8;
        if (hActive == 0 || vActive == 0) return false;
        const bool interlaced = (d[at + 17] & 0x80) != 0;
        const int64_t total = (int64_t)(hActive + hBlank) * (vActive + vBlank);
        float hz = total > 0 ? (float)(clock * 10000.0 / (double)total) : 0.0f;
        if (interlaced) {
            vActive *= 2;
            hz /= 2.0f;
        }
        e.width = hActive;
        e.height = vActive;
        e.hz = hz;
        timing = true;
    }
    if (!timing) return false;
    *out = e;
    return true;
}

std::string monitorKey(const Edid& edid) {
    return monitorKey(edid.pnpId, std::to_string(edid.productId), edid.modelYear, edid.name);
}

// --- What `list` and `try` print ------------------------------------------------------------------

std::string listText(const ListFacts& f) {
    std::string out;
    out += "monitor " + f.monitor + "\n";
    out += "key " + (f.key.empty() ? std::string("none") : f.key) + "\n";
    out += "held " + text(f.held) + " " + f.why + "\n";
    out += "active " + (f.active.width > 0 ? text(f.active) : std::string("none")) + "\n";
    out += "auto " + text(f.autoMode) + "\n";
    out += "native " + (f.nativeWidth > 0 && f.nativeHeight > 0
                                ? std::to_string(f.nativeWidth) + "x" + std::to_string(f.nativeHeight)
                                : std::string("none")) + "\n";
    out += std::string("nativeauto ") + (f.nativeAuto ? "on" : "off") + "\n";
    out += "stored " + (f.stored != nullptr ? text(*f.stored) : std::string("none")) + "\n";
    out += "revert " + text(f.revert) + "\n";
    if (f.trial == nullptr) {
        out += "trial none\n";
    } else {
        out += "trial " + text(*f.trial) + " " + std::to_string((std::max<int64_t>(0, f.trialLeftMs) + 999) / 1000) + "\n";
    }
    for (const Mode& m : f.modes) out += "mode " + text(m) + "\n";
    return out;
}

std::string trialText(const Mode& trial, int64_t leftMs, const Mode& revert) {
    return "trial " + text(trial) + " " + std::to_string((std::max<int64_t>(0, leftMs) + 999) / 1000) + " " +
           text(revert);
}

}  // namespace monpolicy
}  // namespace android
