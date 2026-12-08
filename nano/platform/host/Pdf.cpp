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

// The host's fake PDF renderer (platform/seams/Pdf.h; CU-PDF). Headless scenarios and the unit tests
// get the shared viewer with no PDF library under it:
//   - a file opens when it starts with "%PDF-"; one holding "/Encrypt" needs a password; anything
//     else, or a file that can't be read (at most kMaxFileBytes), does not open;
//   - its pages are its "/Type /Page" objects ("/Type /Pages" is not one), each US Letter (612 x 792
//     points) or, when the object says "/Rotate 90" or "/Rotate 270" right after, the other way up;
//   - a page is drawn at pdfPageFit's size, as the platforms draw it: white, a grey frame, and its
//     number (1-based) in large black digits at the top left, so a scenario's screenshot shows
//     which page is up.

#include "platform/seams/Pdf.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

namespace nanoseam {

namespace {

constexpr size_t kMaxFileBytes = 16u << 20;

// Digits 0-9 as 3 x 5 bitmaps, rows top to bottom, bit 2 the left column.
constexpr uint8_t kDigits[10][5] = {
    {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
    {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7},
};

bool readFile(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "rbe");
    if (!f) return false;
    char buf[65536];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (out->size() + n > kMaxFileBytes) { ok = false; break; }
        out->append(buf, n);
    }
    if (ferror(f)) ok = false;
    fclose(f);
    return ok;
}

void fillRect(std::vector<uint8_t>* px, int w, int h, int x0, int y0, int x1, int y1, uint8_t v) {
    for (int y = std::max(0, y0); y < std::min(h, y1); y++)
        for (int x = std::max(0, x0); x < std::min(w, x1); x++) {
            uint8_t* p = &(*px)[((size_t)y * w + x) * 4];
            p[0] = p[1] = p[2] = v;
            p[3] = 0xFF;
        }
}

}  // namespace

struct PdfDoc {
    std::vector<bool> landscape;   // one per page
};

PdfDoc* pdfDocOpen(const std::string& path, int* pageCount, PdfErr* err) {
    *pageCount = 0;
    std::string data;
    if (!readFile(path, &data) || data.compare(0, 5, "%PDF-") != 0) {
        *err = PdfErr::Open;
        return nullptr;
    }
    if (data.find("/Encrypt") != std::string::npos) {
        *err = PdfErr::Password;
        return nullptr;
    }
    PdfDoc* d = new PdfDoc();
    const std::string key = "/Type /Page";
    for (size_t at = data.find(key); at != std::string::npos; at = data.find(key, at + key.size())) {
        const size_t end = at + key.size();
        if (end < data.size() && data[end] == 's') continue;   // the page tree, not a page
        const size_t close = data.find(">>", end);
        const std::string obj = data.substr(end, close == std::string::npos ? std::string::npos : close - end);
        d->landscape.push_back(obj.find("/Rotate 90") != std::string::npos ||
                               obj.find("/Rotate 270") != std::string::npos);
    }
    *pageCount = (int)d->landscape.size();
    *err = PdfErr::None;
    return d;
}

bool pdfDocRender(PdfDoc* d, int page, int zoom, int boxW, int boxH, int* w, int* h, std::vector<uint8_t>* out) {
    out->clear();
    *w = *h = 0;
    if (!d || page < 0 || page >= (int)d->landscape.size()) return false;
    const bool land = d->landscape[(size_t)page];
    int pw = 0, ph = 0;
    pdfPageFit(land ? 792.0f : 612.0f, land ? 612.0f : 792.0f, zoom, boxW, boxH, &pw, &ph);
    out->assign((size_t)pw * ph * 4, 0xFF);
    // A frame two percent in from the edge.
    const int m = std::max(1, std::min(pw, ph) / 50), t = std::max(1, m / 2);
    fillRect(out, pw, ph, m, m, pw - m, m + t, 0x80);
    fillRect(out, pw, ph, m, ph - m - t, pw - m, ph - m, 0x80);
    fillRect(out, pw, ph, m, m, m + t, ph - m, 0x80);
    fillRect(out, pw, ph, pw - m - t, m, pw - m, ph - m, 0x80);
    // The page's number: each digit 3 x 5 cells, a cell a fortieth of the page's width.
    const std::string num = std::to_string(page + 1);
    const int cell = std::max(1, pw / 40);
    int x = m * 3;
    for (char c : num) {
        const uint8_t* rows = kDigits[c - '0'];
        for (int r = 0; r < 5; r++)
            for (int col = 0; col < 3; col++)
                if (rows[r] & (4 >> col))
                    fillRect(out, pw, ph, x + col * cell, m * 3 + r * cell, x + (col + 1) * cell, m * 3 + (r + 1) * cell, 0);
        x += cell * 4;
    }
    *w = pw;
    *h = ph;
    return true;
}

void pdfDocClose(PdfDoc* d) { delete d; }

}  // namespace nanoseam
