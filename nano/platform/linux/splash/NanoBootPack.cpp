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
#include "splash/NanoBootPack.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <utility>

namespace nanoboot {

namespace {

constexpr size_t kHeader = 28, kEntry = 44, kName = 16;
constexpr char kMagic[4] = {'T', 'H', 'B', 'P'};

uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
void wr16(std::vector<uint8_t>* o, int v) {
    o->push_back((uint8_t)(v & 0xFF));
    o->push_back((uint8_t)((v >> 8) & 0xFF));
}
void wr32(std::vector<uint8_t>* o, uint32_t v) {
    for (int i = 0; i < 4; i++) o->push_back((uint8_t)(v >> (8 * i)));
}
void wrName(std::vector<uint8_t>* o, const std::string& s) {
    for (size_t i = 0; i < kName; i++) o->push_back(i < s.size() ? (uint8_t)s[i] : 0);
}
std::string rdName(const uint8_t* p) { return std::string((const char*)p, strnlen((const char*)p, kName)); }

Box rdBox(const uint8_t* p) { return Box{rd16(p), rd16(p + 2), rd16(p + 4), rd16(p + 6)}; }
bool inside(const Box& b, int w, int h) { return b.x + b.w <= w && b.y + b.h <= h; }

Box unite(const Box& a, const Box& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    Box u;
    u.x = std::min(a.x, b.x);
    u.y = std::min(a.y, b.y);
    u.w = std::max(a.x + a.w, b.x + b.w) - u.x;
    u.h = std::max(a.y + a.h, b.y + b.h) - u.y;
    return u;
}

int turnOf(int rotation) { return rotation == 90 || rotation == 180 || rotation == 270 ? rotation : 0; }

// A canvas box as the turned buffer holds it: the picture turned clockwise, so at 90 its left edge is
// the buffer's top and its top the buffer's right.
Box turned(const Box& b, int rotation, int bufW, int bufH) {
    switch (rotation) {
        case 90: return Box{bufW - b.y - b.h, b.x, b.h, b.w};
        case 180: return Box{bufW - b.x - b.w, bufH - b.y - b.h, b.w, b.h};
        case 270: return Box{b.y, bufH - b.x - b.w, b.h, b.w};
        default: return b;
    }
}

}  // namespace

bool BootPack::parse(std::vector<uint8_t> bytes) {
    *this = BootPack();
    const size_t n = bytes.size();
    if (n < kHeader || n > kMaxBytes || memcmp(bytes.data(), kMagic, 4) != 0 || rd16(&bytes[4]) != 1) return false;
    const size_t count = rd16(&bytes[6]);
    const int w = rd16(&bytes[8]), h = rd16(&bytes[10]);
    if (w <= 0 || h <= 0 || count > (n - kHeader) / kEntry) return false;
    const size_t bodyAt = kHeader + count * kEntry;
    auto holds = [&](uint32_t offset, const Box& b, size_t bytesPerPixel) {
        const size_t need = (size_t)b.w * (size_t)b.h * bytesPerPixel;
        return offset >= bodyAt && offset <= n && need <= n - offset;
    };
    const Box base = rdBox(&bytes[16]);
    const uint32_t baseOffset = rd32(&bytes[24]);
    if (!inside(base, w, h) || (!base.empty() && !holds(baseOffset, base, 3))) return false;
    std::vector<Strip> strips;
    Box band;
    for (size_t i = 0; i < count; i++) {
        const uint8_t* e = &bytes[kHeader + i * kEntry];
        Strip s;
        s.key = rdName(e);
        s.lang = rdName(e + kName);
        s.box = rdBox(e + 2 * kName);
        s.offset = rd32(e + 2 * kName + 8);
        if (s.key.empty() || s.box.empty() || !inside(s.box, w, h) || !holds(s.offset, s.box, 1)) return false;
        band = unite(band, s.box);
        strips.push_back(std::move(s));
    }
    memcpy(bg_, &bytes[12], 3);
    w_ = w;
    h_ = h;
    base_ = base;
    baseOffset_ = baseOffset;
    band_ = band;
    strips_ = std::move(strips);
    data_ = std::move(bytes);
    return true;
}

bool BootPack::load(const std::string& path) {
    *this = BootPack();
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    std::vector<uint8_t> bytes;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && (uint64_t)st.st_size <= kMaxBytes;
    if (ok) bytes.resize((size_t)st.st_size);
    for (size_t at = 0; ok && at < bytes.size();) {
        const ssize_t n = ::read(fd, bytes.data() + at, bytes.size() - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) ok = false;
        else at += (size_t)n;
    }
    ::close(fd);
    return ok && parse(std::move(bytes));
}

const BootPack::Strip* BootPack::find(const std::string& key, const std::string& lang) const {
    const Strip* english = nullptr;
    for (const Strip& s : strips_) {
        if (s.key != key) continue;
        if (s.lang == lang) return &s;
        if (s.lang == "en") english = &s;
    }
    return english;
}

bool BootPack::has(const std::string& key, const std::string& lang) const {
    const Strip* s = find(key, lang);
    return s != nullptr && s->lang == lang;
}

// Every pixel of `area`, in the picture's coordinates: the background, the base picture over it and
// the status line over that (NanoBootArt's blend). The picture is centred on the surface; what falls
// outside the surface is left out.
void BootPack::compose(const Surface& s, int rotation, const Box& area, const Strip* strip) const {
    const bool side = rotation == 90 || rotation == 270;
    const int canvasW = side ? s.h : s.w, canvasH = side ? s.w : s.h;
    const int ox = (canvasW - w_) / 2, oy = (canvasH - h_) / 2;
    const uint8_t* basePx = data_.data() + baseOffset_;
    const uint8_t* cover = strip != nullptr ? data_.data() + strip->offset : nullptr;
    // One step right in the picture, as bytes in the buffer.
    const ptrdiff_t pitch = (ptrdiff_t)s.pitch;
    const ptrdiff_t step = rotation == 90 ? pitch : rotation == 180 ? -4 : rotation == 270 ? -pitch : 4;
    const int x0 = std::max(area.x, -ox), x1 = std::min(area.x + area.w, canvasW - ox);
    if (x0 >= x1) return;
    for (int y = std::max(area.y, -oy); y < std::min(area.y + area.h, canvasH - oy); y++) {
        const int cx = x0 + ox, cy = y + oy;
        int bx = cx, by = cy;
        if (rotation == 90) bx = s.w - 1 - cy, by = cx;
        else if (rotation == 180) bx = s.w - 1 - cx, by = s.h - 1 - cy;
        else if (rotation == 270) bx = cy, by = s.h - 1 - cx;
        uint8_t* out = (uint8_t*)s.pixels + (ptrdiff_t)by * pitch + (ptrdiff_t)bx * 4;
        const bool baseRow = y >= base_.y && y < base_.y + base_.h;
        const bool textRow = cover != nullptr && y >= strip->box.y && y < strip->box.y + strip->box.h;
        for (int x = x0; x < x1; x++, out += step) {
            const uint8_t* rgb = bg_;
            if (baseRow && x >= base_.x && x < base_.x + base_.w)
                rgb = basePx + ((size_t)(y - base_.y) * base_.w + (x - base_.x)) * 3;
            int a = 0;
            if (textRow && x >= strip->box.x && x < strip->box.x + strip->box.w)
                a = cover[(size_t)(y - strip->box.y) * strip->box.w + (x - strip->box.x)];
            for (int k = 0; k < 3; k++) out[2 - k] = (uint8_t)((255 * a + rgb[k] * (255 - a) + 127) / 255);
            out[3] = 0xFF;
        }
    }
}

void BootPack::paint(const Surface& s, int rotation, const std::string& key, const std::string& lang) const {
    if (s.pixels == nullptr || s.w <= 0 || s.h <= 0) return;
    const uint32_t bg = ok() ? 0xFF000000u | ((uint32_t)bg_[0] << 16) | ((uint32_t)bg_[1] << 8) | bg_[2] : kBackground;
    for (int y = 0; y < s.h; y++) {
        uint32_t* row = (uint32_t*)((uint8_t*)s.pixels + (size_t)y * s.pitch);
        std::fill(row, row + s.w, bg);
    }
    if (!ok()) return;
    const Strip* strip = find(key, lang);
    const int turn = turnOf(rotation);
    compose(s, turn, base_, strip);
    if (strip != nullptr) compose(s, turn, strip->box, strip);
}

Box BootPack::paintStatus(const Surface& s, int rotation, const std::string& key, const std::string& lang) const {
    if (!ok() || s.pixels == nullptr || s.w <= 0 || s.h <= 0 || band_.empty()) return Box();
    const int turn = turnOf(rotation);
    compose(s, turn, band_, find(key, lang));
    // The band in the buffer, kept inside it.
    const bool side = turn == 90 || turn == 270;
    const int canvasW = side ? s.h : s.w, canvasH = side ? s.w : s.h;
    Box b = band_;
    b.x += (canvasW - w_) / 2;
    b.y += (canvasH - h_) / 2;
    b = turned(b, turn, s.w, s.h);
    const int x0 = std::max(b.x, 0), y0 = std::max(b.y, 0);
    const int x1 = std::min(b.x + b.w, s.w), y1 = std::min(b.y + b.h, s.h);
    if (x1 <= x0 || y1 <= y0) return Box();
    return Box{x0, y0, x1 - x0, y1 - y0};
}

Box BootPack::boxOf(const std::string& key, const std::string& lang) const {
    const Strip* s = find(key, lang);
    return s != nullptr ? s->box : Box();
}

namespace {

// The buffer's pixel for one of the centred picture's, or nullptr outside the surface.
uint8_t* pixelAt(const Surface& s, int turn, int packW, int packH, int x, int y) {
    const bool side = turn == 90 || turn == 270;
    const int canvasW = side ? s.h : s.w, canvasH = side ? s.w : s.h;
    const int cx = x + (canvasW - packW) / 2, cy = y + (canvasH - packH) / 2;
    if (cx < 0 || cy < 0 || cx >= canvasW || cy >= canvasH) return nullptr;
    int bx = cx, by = cy;
    if (turn == 90) bx = s.w - 1 - cy, by = cx;
    else if (turn == 180) bx = s.w - 1 - cx, by = s.h - 1 - cy;
    else if (turn == 270) bx = cy, by = s.h - 1 - cx;
    return (uint8_t*)s.pixels + (size_t)by * s.pitch + (size_t)bx * 4;
}

}  // namespace

void BootPack::overlay(const Surface& s, int rotation, const std::string& key, const std::string& lang, int dx,
                       int dy) const {
    const Strip* strip = find(key, lang);
    if (strip == nullptr || s.pixels == nullptr) return;
    const uint8_t* cover = data_.data() + strip->offset;
    for (int y = 0; y < strip->box.h; y++)
        for (int x = 0; x < strip->box.w; x++) {
            const int a = cover[(size_t)y * strip->box.w + x];
            uint8_t* p = a ? pixelAt(s, turnOf(rotation), w_, h_, strip->box.x + dx + x, strip->box.y + dy + y) : nullptr;
            if (p == nullptr) continue;
            for (int k = 0; k < 3; k++) p[k] = (uint8_t)((255 * a + p[k] * (255 - a) + 127) / 255);
        }
}

void BootPack::fill(const Surface& s, int rotation, const Box& area, const uint8_t rgb[3]) const {
    if (s.pixels == nullptr) return;
    for (int y = area.y; y < area.y + area.h; y++)
        for (int x = area.x; x < area.x + area.w; x++) {
            uint8_t* p = pixelAt(s, turnOf(rotation), w_, h_, x, y);
            if (p == nullptr) continue;
            for (int k = 0; k < 3; k++) p[2 - k] = rgb[k];
            p[3] = 0xFF;
        }
}

BootPackWriter::BootPackWriter(int w, int h, const uint8_t background[3]) : w_(w), h_(h) { memcpy(bg_, background, 3); }

void BootPackWriter::base(const std::vector<uint8_t>& rgba) {
    int x0 = w_, y0 = h_, x1 = 0, y1 = 0;
    for (int y = 0; y < h_; y++)
        for (int x = 0; x < w_; x++) {
            if (memcmp(&rgba[((size_t)y * w_ + x) * 4], bg_, 3) == 0) continue;
            x0 = std::min(x0, x); y0 = std::min(y0, y);
            x1 = std::max(x1, x + 1); y1 = std::max(y1, y + 1);
        }
    base_ = Box();
    baseRgb_.clear();
    if (x1 <= x0) return;
    base_ = Box{x0, y0, x1 - x0, y1 - y0};
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            const uint8_t* p = &rgba[((size_t)y * w_ + x) * 4];
            baseRgb_.insert(baseRgb_.end(), p, p + 3);
        }
}

bool BootPackWriter::strip(const std::string& key, const std::string& lang, const Box& box,
                           const std::vector<uint8_t>& coverage) {
    if (key.empty() || key.size() > kName || lang.empty() || lang.size() > kName || box.empty() || box.x < 0 ||
        box.y < 0 || !inside(box, w_, h_) || coverage.size() != (size_t)box.w * box.h)
        return false;
    strips_.push_back(Entry{key, lang, box, coverage});
    return true;
}

std::vector<uint8_t> BootPackWriter::bytes() const {
    std::vector<uint8_t> o(kMagic, kMagic + 4);
    wr16(&o, 1);
    wr16(&o, (int)strips_.size());
    wr16(&o, w_);
    wr16(&o, h_);
    o.insert(o.end(), bg_, bg_ + 3);
    o.push_back(0);
    auto box = [&o](const Box& b) { wr16(&o, b.x); wr16(&o, b.y); wr16(&o, b.w); wr16(&o, b.h); };
    uint32_t at = (uint32_t)(kHeader + strips_.size() * kEntry);
    box(base_);
    wr32(&o, at);
    at += (uint32_t)baseRgb_.size();
    for (const Entry& e : strips_) {
        wrName(&o, e.key);
        wrName(&o, e.lang);
        box(e.box);
        wr32(&o, at);
        at += (uint32_t)e.a.size();
    }
    o.insert(o.end(), baseRgb_.begin(), baseRgb_.end());
    for (const Entry& e : strips_) o.insert(o.end(), e.a.begin(), e.a.end());
    return o;
}

}  // namespace nanoboot
