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

// Small fonts made in memory for the tests of the fonts' reading (NanoFontStream_test.cpp, and
// tests/unit/test_fontpack.py through its own program): OpenType with CFF outlines, as Noto Sans CJK has them,
// one face or a collection whose faces share the outlines and differ in which character is which glyph; and
// TrueType. Every glyph is a different few boxes, so that no two have the same picture or the same bytes.
#pragma once

#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

namespace nanotestfont {

using Bytes = std::vector<uint8_t>;

struct Group {   // characters first..last are the glyphs from `glyph` on
    uint32_t first, last, glyph;
};

struct Font {
    std::vector<std::vector<Group>> faces = {{{0x20, 0x7E, 1}}};
    int glyphs = 100;
    bool trueType = false;
    int filler = 0;   // bytes of a table nothing reads, to make the file larger
};

inline void put(Bytes* b, uint32_t v, int n) {
    while (n-- > 0) b->push_back((uint8_t)(v >> (8 * n)));
}
inline void add(Bytes* b, const Bytes& more) { b->insert(b->end(), more.begin(), more.end()); }

inline int advanceOf(int glyph) { return glyph % 3 == 0 ? 500 : glyph % 7 == 0 ? 613 : 1000; }
// The glyph's boxes: x, y, width, height.
inline std::vector<std::array<int, 4>> boxesOf(int glyph) {
    std::vector<std::array<int, 4>> out;
    for (int i = 0; i <= glyph % 4; i++)
        out.push_back({40 + 97 * i, (glyph * 37 + i * 191) % 500, 60 + glyph % 90, 80 + (glyph * 13) % 240});
    return out;
}

inline Bytes cffIndex(const std::vector<Bytes>& items) {
    Bytes b;
    put(&b, (uint32_t)items.size(), 2);
    if (items.empty()) return b;
    b.push_back(3);
    uint32_t at = 1;
    put(&b, at, 3);
    for (const Bytes& i : items) put(&b, at += (uint32_t)i.size(), 3);
    for (const Bytes& i : items) add(&b, i);
    return b;
}
inline void cffNumber(Bytes* b, int v) {
    b->push_back(28);
    put(b, (uint32_t)(uint16_t)(int16_t)v, 2);
}
inline void cffPlace(Bytes* b, uint32_t v) {
    b->push_back(29);
    put(b, v, 4);
}

inline Bytes cffTable(int glyphs) {
    std::vector<Bytes> outlines;
    for (int g = 0; g < glyphs; g++) {
        Bytes o;
        int x = 0, y = 0;
        for (const auto& [bx, by, w, h] : boxesOf(g)) {
            cffNumber(&o, bx - x), cffNumber(&o, by - y), o.push_back(21);   // rmoveto
            cffNumber(&o, w), o.push_back(6);                               // hlineto
            cffNumber(&o, h), o.push_back(7);                               // vlineto
            cffNumber(&o, -w), o.push_back(6);
            x = bx, y = by + h;
        }
        o.push_back(14);   // endchar
        outlines.push_back(o);
    }
    const std::string name = "ThimsyTest";
    const Bytes nameIndex = cffIndex({Bytes(name.begin(), name.end())});
    Bytes charset = {2};
    put(&charset, 1, 2), put(&charset, (uint32_t)glyphs - 2, 2);
    const Bytes outlineIndex = cffIndex(outlines);
    Bytes dict;
    for (int round = 0; round < 2; round++) {   // the places are always five bytes long
        const uint32_t charsetAt = 4 + (uint32_t)nameIndex.size() + 9 + (uint32_t)dict.size() + 2 + 2;
        const uint32_t outlinesAt = charsetAt + (uint32_t)charset.size();
        Bytes d;
        cffPlace(&d, charsetAt), d.push_back(15);
        cffPlace(&d, outlinesAt), d.push_back(17);
        cffPlace(&d, 0), cffPlace(&d, outlinesAt + (uint32_t)outlineIndex.size()), d.push_back(18);
        dict = d;
    }
    Bytes b = {1, 0, 4, 3};
    add(&b, nameIndex);
    add(&b, cffIndex({dict}));
    add(&b, cffIndex({}));   // strings
    add(&b, cffIndex({}));   // global subroutines
    add(&b, charset);
    add(&b, outlineIndex);
    return b;
}

inline Bytes cmapTable(const std::vector<Group>& groups) {
    Bytes b;
    put(&b, 0, 2), put(&b, 1, 2), put(&b, 3, 2), put(&b, 10, 2), put(&b, 12, 4);
    put(&b, 12, 2), put(&b, 0, 2), put(&b, 16 + 12 * (uint32_t)groups.size(), 4), put(&b, 0, 4);
    put(&b, (uint32_t)groups.size(), 4);
    for (const Group& g : groups) put(&b, g.first, 4), put(&b, g.last, 4), put(&b, g.glyph, 4);
    return b;
}

inline Bytes makeFont(const Font& f) {
    using Tables = std::vector<std::pair<std::string, Bytes>>;
    Tables shared;
    if (f.trueType) {
        Bytes glyf, loca;
        for (int g = 0; g < f.glyphs; g++) {
            put(&loca, (uint32_t)glyf.size(), 4);
            const auto boxes = boxesOf(g);
            put(&glyf, (uint32_t)boxes.size(), 2);
            put(&glyf, 0, 2), put(&glyf, 0, 2), put(&glyf, 1000, 2), put(&glyf, 1000, 2);
            for (size_t i = 0; i < boxes.size(); i++) put(&glyf, (uint32_t)i * 4 + 3, 2);
            put(&glyf, 0, 2);   // no instructions
            for (size_t i = 0; i < boxes.size() * 4; i++) glyf.push_back(1);
            Bytes xs, ys;
            int x = 0, y = 0;
            for (const auto& [bx, by, w, h] : boxes)
                for (const auto& [px, py] : {std::pair<int, int>{bx, by}, {bx, by + h}, {bx + w, by + h}, {bx + w, by}}) {
                    put(&xs, (uint32_t)(uint16_t)(px - x), 2), put(&ys, (uint32_t)(uint16_t)(py - y), 2);
                    x = px, y = py;
                }
            add(&glyf, xs), add(&glyf, ys);
            while (glyf.size() % 4) glyf.push_back(0);
        }
        put(&loca, (uint32_t)glyf.size(), 4);
        shared.emplace_back("glyf", glyf);
        shared.emplace_back("loca", loca);
    } else {
        shared.emplace_back("CFF ", cffTable(f.glyphs));
    }
    Bytes hhea, hmtx, maxp, vhea, vmtx;
    put(&hhea, 0x00010000, 4), put(&hhea, 880, 2), put(&hhea, (uint32_t)(uint16_t)-120, 2);
    put(&hhea, 0, 2), put(&hhea, 1000, 2);
    for (int i = 0; i < 11; i++) put(&hhea, 0, 2);
    vhea = hhea;
    put(&hhea, (uint32_t)f.glyphs, 2), put(&vhea, 1, 2);
    for (int g = 0; g < f.glyphs; g++) put(&hmtx, (uint32_t)advanceOf(g), 2), put(&hmtx, 0, 2);
    put(&vmtx, 1000, 2), put(&vmtx, 0, 2);
    for (int g = 1; g < f.glyphs; g++) put(&vmtx, (uint32_t)g % 50, 2);
    if (f.trueType) {
        put(&maxp, 0x00010000, 4), put(&maxp, (uint32_t)f.glyphs, 2);
        for (const int v : {64, 16, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0}) put(&maxp, (uint32_t)v, 2);
    } else {
        put(&maxp, 0x00005000, 4), put(&maxp, (uint32_t)f.glyphs, 2);
    }
    shared.emplace_back("hhea", hhea), shared.emplace_back("hmtx", hmtx), shared.emplace_back("maxp", maxp);
    if (!f.trueType) shared.emplace_back("vhea", vhea), shared.emplace_back("vmtx", vmtx);
    if (f.filler) shared.emplace_back("zzzz", Bytes((size_t)f.filler, 0x5A));

    const size_t faces = f.faces.size();
    Bytes out;
    if (faces > 1) {
        put(&out, 0x74746366, 4), put(&out, 0x00010000, 4), put(&out, (uint32_t)faces, 4);
        out.resize(12 + 4 * faces);
    }
    // Every directory first, then the tables, as the CJK collection has them.
    const size_t each = 12 + 16 * (shared.size() + 2);
    const size_t dirs = out.size();
    out.resize(dirs + each * faces);
    auto place = [&out](const Bytes& t) {
        const uint32_t at = (uint32_t)out.size();
        add(&out, t);
        while (out.size() % 4) out.push_back(0);
        return at;
    };
    std::vector<std::array<uint32_t, 3>> sharedAt;   // the tag, the place and the length
    auto tagOf = [](const std::string& t) {
        return (uint32_t)(uint8_t)t[0] << 24 | (uint32_t)(uint8_t)t[1] << 16 | (uint32_t)(uint8_t)t[2] << 8 | (uint8_t)t[3];
    };
    for (const auto& [name, t] : shared) sharedAt.push_back({tagOf(name), place(t), (uint32_t)t.size()});
    for (size_t i = 0; i < faces; i++) {
        Bytes head;
        put(&head, 0x00010000, 4), put(&head, 0x00010000, 4), put(&head, 0, 4), put(&head, 0x5F0F3CF5, 4);
        put(&head, 0, 2), put(&head, 1000, 2);
        head.resize(head.size() + 16);
        put(&head, 0, 2), put(&head, 0, 2), put(&head, 1000, 2), put(&head, 1000, 2), put(&head, 0, 2);
        put(&head, 6, 2), put(&head, 2, 2), put(&head, 1, 2), put(&head, 0, 2);
        std::vector<std::array<uint32_t, 3>> list = sharedAt;
        const Bytes cmap = cmapTable(f.faces[i]);
        list.push_back({tagOf("cmap"), place(cmap), (uint32_t)cmap.size()});
        list.push_back({tagOf("head"), place(head), (uint32_t)head.size()});
        std::sort(list.begin(), list.end());
        Bytes dir;
        put(&dir, f.trueType ? 0x00010000 : 0x4F54544F, 4), put(&dir, (uint32_t)list.size(), 2);
        put(&dir, 0, 2), put(&dir, 0, 2), put(&dir, 0, 2);
        for (const auto& [t, at, len] : list) {
            uint32_t sum = 0;   // the tables' own sums, by which another version of a font is told
            for (uint32_t k = 0; k < (len + 3) / 4; k++) {
                uint32_t w = 0;
                for (int n = 0; n < 4; n++) w = w << 8 | (at + k * 4 + (uint32_t)n < out.size() ? out[at + k * 4 + (uint32_t)n] : 0);
                sum += w;
            }
            put(&dir, t, 4), put(&dir, sum, 4), put(&dir, at, 4), put(&dir, len, 4);
        }
        const size_t at = dirs + each * i;
        memcpy(&out[at], dir.data(), dir.size());
        if (faces > 1)
            for (int n = 0; n < 4; n++) out[12 + 4 * i + (size_t)n] = (uint8_t)(at >> (8 * (3 - n)));
    }
    return out;
}

}  // namespace nanotestfont
