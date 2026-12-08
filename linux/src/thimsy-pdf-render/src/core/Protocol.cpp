// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

#include "core/Protocol.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace thimsy {
namespace pdfrender {

namespace {

// The words of s split at single spaces; false for an empty word (two spaces, a leading or a
// trailing one) or any byte that is not printable ASCII.
bool splitWords(const std::string& s, std::vector<std::string>* out) {
    out->clear();
    std::string cur;
    for (char c : s) {
        if (c == ' ') {
            if (cur.empty()) return false;
            out->push_back(cur);
            cur.clear();
        } else if (c > ' ' && c < 0x7f) {
            cur.push_back(c);
        } else {
            return false;
        }
    }
    if (cur.empty()) return false;
    out->push_back(cur);
    return true;
}

// A decimal number from lo to hi, digits only (no sign, no leading zero but "0" itself).
bool parseInt(const std::string& s, int lo, int hi, int* v) {
    if (s.empty() || s.size() > 9) return false;
    if (s.size() > 1 && s[0] == '0') return false;
    long n = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + (c - '0');
    }
    if (n < lo || n > hi) return false;
    *v = (int)n;
    return true;
}

}  // namespace

Request parseRequest(const std::string& line) {
    Request r;
    std::vector<std::string> w;
    if (line.size() > kMaxLine || !splitWords(line, &w)) return r;
    if (w[0] == "quit" && w.size() == 1) {
        r.kind = Request::Quit;
    } else if (w[0] == "size" && w.size() == 2 && parseInt(w[1], 0, kMaxPage, &r.page)) {
        r.kind = Request::Size;
    } else if (w[0] == "render" && w.size() == 4 && parseInt(w[1], 0, kMaxPage, &r.page) &&
               parseInt(w[2], 1, kMaxDim, &r.w) && parseInt(w[3], 1, kMaxDim, &r.h)) {
        r.kind = Request::Render;
    } else {
        r = Request();
    }
    return r;
}

std::string openOkReply(int pages) { return "ok " + std::to_string(pages) + "\n"; }

std::string sizeReply(double widthPt, double heightPt) {
    char buf[64];
    snprintf(buf, sizeof buf, "ok %.3f %.3f\n", widthPt, heightPt);
    return buf;
}

std::string renderHeader(int w, int h) { return "ok " + std::to_string(w) + " " + std::to_string(h) + "\n"; }

std::string errorReply(const char* why) { return std::string("error ") + why + "\n"; }

void shownSize(double boxW, double boxH, int rotate, double* w, double* h) {
    if (!(boxW >= 1.0)) boxW = 1.0;   // also NaN
    if (!(boxH >= 1.0)) boxH = 1.0;
    const bool quarter = rotate == 90 || rotate == 270;
    *w = quarter ? boxH : boxW;
    *h = quarter ? boxW : boxH;
}

void resolutionFor(double shownW, double shownH, int w, int h, double* xres, double* yres) {
    if (!(shownW >= 1.0)) shownW = 1.0;
    if (!(shownH >= 1.0)) shownH = 1.0;
    *xres = 72.0 * w / shownW;
    *yres = 72.0 * h / shownH;
}

void argb32ToRgba(const uint8_t* src, int srcW, int srcH, int srcStride, int w, int h, uint8_t* dst) {
    memset(dst, 0xFF, (size_t)w * (size_t)h * 4);
    if (!src || srcW <= 0 || srcH <= 0 || srcStride < srcW * 4) return;
    const int cw = srcW < w ? srcW : w, ch = srcH < h ? srcH : h;
    for (int y = 0; y < ch; y++) {
        const uint8_t* s = src + (size_t)y * srcStride;
        uint8_t* d = dst + (size_t)y * w * 4;
        for (int x = 0; x < cw; x++) {
            uint32_t v;
            memcpy(&v, s + (size_t)x * 4, 4);
            d[x * 4 + 0] = (uint8_t)(v >> 16);
            d[x * 4 + 1] = (uint8_t)(v >> 8);
            d[x * 4 + 2] = (uint8_t)v;
            d[x * 4 + 3] = 0xFF;
        }
    }
}

}  // namespace pdfrender
}  // namespace thimsy
