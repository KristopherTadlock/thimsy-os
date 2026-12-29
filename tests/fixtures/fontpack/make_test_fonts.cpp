// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// Writes an image's font folders for tests/unit/test_fontpack.py: made fonts under the names Nano opens
// (nano/test/unit/nano_test_font.h), so that the pack's maker is tested without a download.
//
//   make_test_fonts FONTS NANO_XMB   (folders that exist, NANO_XMB with fonts/ and nds/)

#include <stdio.h>

#include <string>

#include "test/unit/nano_test_font.h"

using namespace nanotestfont;

static bool write(const std::string& path, const Bytes& b) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(b.data(), 1, b.size(), f) == b.size();
    return fclose(f) == 0 && ok;
}

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const std::string fonts = argv[1], xmb = argv[2];
    // The four faces share the outlines; the Chinese characters are other glyphs in each, the Hangul are not.
    Font cjk;
    cjk.glyphs = 60000;
    cjk.faces.clear();
    for (uint32_t face = 0; face < 4; face++)
        cjk.faces.push_back({{0x20, 0x7E, 1},
                             {0x2010, 0x2BFF, 100},
                             {0x3000, 0x30FF, 4000},
                             {0x3130, 0x318F, 4300},
                             {0x4E00, 0x9FFF, 5000 + face * 7000},
                             {0xAC00, 0xD7A3, 47500},
                             {0xFF00, 0xFFEF, 59000}});
    Font latin;
    latin.faces = {{{0x20, 0x7E, 1}, {0xA0, 0xFF, 1}, {0x2013, 0x2014, 5}}};
    latin.trueType = true;
    Font thai = latin;
    thai.faces = {{{0x0E01, 0x0E3A, 1}}};
    Font numbers;   // the DSi theme's: large, with the key's arrow
    numbers.trueType = true;
    numbers.glyphs = 800;
    numbers.filler = 1200000;
    numbers.faces = {{{0x20, 0x7E, 1}, {0x21EA, 0x21EA, 700}}};
    return write(fonts + "/NotoSansCJK-Regular.ttc", makeFont(cjk)) && write(fonts + "/Roboto-Regular.ttf", makeFont(latin)) &&
                   write(fonts + "/NotoSansThai-Regular.ttf", makeFont(thai)) && write(xmb + "/nds/dsvecnum.ttf", makeFont(numbers))
               ? 0
               : 1;
}
