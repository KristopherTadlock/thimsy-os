// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// How the search finds and ranks names, and how its list keeps its place (NanoMenuSearch.cpp). A name is
// found when it holds every word typed, in any order, whatever the case and the accents ("pokemon" finds
// the name with an accent on its e). The best hits are chosen before a row is made for any of them, so a long library costs one
// pass over its names. Plain C++ only: Android's Nano and the Linux build share it, and the host tests
// read it (test/unit/NanoSearchMatch_test.cpp).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#include "NanoSearchHome.h"   // compareNames

namespace nanosearchmatch {

// Each letter of U+00C0 to U+017F without its accent, in small letters; '.' is none of these.
constexpr char kLatin[] =
        "aaaaaa.ceeeeiiiidnooooo.ouuuuy.." "aaaaaa.ceeeeiiiidnooooo.ouuuuy.y"   // U+00C0, U+00E0
        "aaaaaa" "cccccccc" "dddd" "eeeeeeeeee" "gggggggg" "hhhh" "iiiiiiiiii"  // U+0100 to U+0131
        ".." "jj" "kkk" "llllllllll" "nnnnnnnnn" "oooooo" ".." "rrrrrr"         // U+0132 to U+0159
        "ssssssss" "tttttt" "uuuuuuuuuuuu" "ww" "yyy" "zzzzzz" "s";             // U+015A to U+017F
static_assert(sizeof(kLatin) == 0x180 - 0xC0 + 1, "one letter for each of U+00C0 to U+017F");

// The two-byte character C (U+0080 to U+07FF) as it is compared; 0: it is left out (an accent of its own).
inline uint32_t foldChar(uint32_t c) {
    if (c == 0xDE) return 0xFE;   // thorn: no plain letter
    if (c >= 0xC0 && c < 0x180) return kLatin[c - 0xC0] == '.' ? c : (uint32_t)(unsigned char)kLatin[c - 0xC0];
    if (c >= 0x218 && c <= 0x21B) return c < 0x21A ? 's' : 't';   // Romanian
    if (c >= 0x300 && c <= 0x36F) return 0;
    switch (c) {   // Greek with its accent, and the s that ends a word
        case 0x386: case 0x3AC: return 0x3B1;
        case 0x388: case 0x3AD: return 0x3B5;
        case 0x389: case 0x3AE: return 0x3B7;
        case 0x38A: case 0x3AF: return 0x3B9;
        case 0x38C: case 0x3CC: return 0x3BF;
        case 0x38E: case 0x3CD: return 0x3C5;
        case 0x38F: case 0x3CE: return 0x3C9;
        case 0x3C2: return 0x3C3;
        case 0x401: case 0x451: return 0x435;   // Cyrillic yo is typed as ye
        default: break;
    }
    if (c >= 0x391 && c <= 0x3A9) return c + 0x20;
    if (c >= 0x410 && c <= 0x42F) return c + 0x20;
    if (c >= 0x400 && c <= 0x40F) return c + 0x50;
    return c;
}

// NAME (UTF-8) as it is compared, into OUT, whose room is used again. Never longer than NAME.
inline void fold(const std::string& name, std::string* out) {
    out->resize(name.size());
    size_t n = 0;
    auto put = [&](char c) { (*out)[n++] = c; };
    for (size_t i = 0; i < name.size(); i++) {
        const unsigned char c = (unsigned char)name[i];
        if (c < 0x80) {
            put(c >= 'A' && c <= 'Z' ? (char)(c + 32) : c == '\t' ? ' ' : (char)c);
            continue;
        }
        const unsigned char d = i + 1 < name.size() ? (unsigned char)name[i + 1] : 0;
        if (c < 0xC2 || c > 0xDF || (d & 0xC0) != 0x80) { put((char)c); continue; }   // three bytes and more: as it is
        i++;
        const uint32_t u = ((uint32_t)(c & 0x1F) << 6) | (d & 0x3F), f = foldChar(u);
        if (f == 0) continue;
        if (u == 0xC6 || u == 0xE6) { put('a'); put('e'); }
        else if (u == 0x152 || u == 0x153) { put('o'); put('e'); }
        else if (u == 0xDF) { put('s'); put('s'); }
        else if (f < 0x80) put((char)f);
        else { put((char)(0xC0 | (f >> 6))); put((char)(0x80 | (f & 0x3F))); }
    }
    out->resize(n);
}

// How well a name matches, best first.
enum Rank { kNone = -1, kStart = 0, kPhrase = 1, kWords = 2 };

// What was typed. One is made for a search and asked about every name.
class Query {
public:
    explicit Query(const std::string& typed) {
        std::string f;
        fold(typed, &f);
        for (size_t i = 0; i < f.size();) {
            if (f[i] == ' ') { i++; continue; }
            size_t end = f.find(' ', i);
            if (end == std::string::npos) end = f.size();
            mWords.push_back(f.substr(i, end - i));
            i = end;
        }
        for (const std::string& w : mWords) mPhrase += (mPhrase.empty() ? "" : " ") + w;
    }
    bool empty() const { return mWords.empty(); }

    Rank rank(const std::string& name) { return rankAny({&name}); }
    // A track: its title, artist and album. Each word is in one of them.
    Rank rankAny(std::initializer_list<const std::string*> names) {
        if (mWords.empty()) return kNone;
        Rank best = kNone;
        mFound.assign(mWords.size(), 0);
        size_t left = mWords.size();
        for (const std::string* name : names) {
            fold(*name, &mName);
            const size_t at = mName.find(mPhrase);
            if (at == 0) return kStart;
            if (at != std::string::npos) best = kPhrase;
            for (size_t w = 0; w < mWords.size() && left > 0; w++)
                if (!mFound[w] && mName.find(mWords[w]) != std::string::npos) { mFound[w] = 1; left--; }
        }
        return best != kNone ? best : left == 0 ? kWords : kNone;
    }

private:
    std::vector<std::string> mWords;
    std::string mPhrase;            // the words with one space between them
    std::string mName;              // the name being looked at
    std::vector<char> mFound;       // the words it holds
};

// A match before its row is made: NAME is what its section is sorted by, LIST and AT where it is.
struct Hit {
    Rank rank = kNone;
    const std::string* name = nullptr;
    int list = 0, at = 0;
};

// Leaves the CAP best of HITS: by rank, then by name, then as found. They keep the order they were found
// in. True when some were left out.
inline bool keepBest(std::vector<Hit>* hits, size_t cap) {
    if (hits->size() <= cap) return false;
    std::vector<size_t> order(hits->size());
    for (size_t i = 0; i < order.size(); i++) order[i] = i;
    std::nth_element(order.begin(), order.begin() + (std::ptrdiff_t)cap, order.end(), [&](size_t a, size_t b) {
        const Hit &x = (*hits)[a], &y = (*hits)[b];
        if (x.rank != y.rank) return x.rank < y.rank;
        const int c = nanosearchhome::compareNames(*x.name, *y.name);
        return c != 0 ? c < 0 : a < b;
    });
    order.resize(cap);
    std::sort(order.begin(), order.end());
    std::vector<Hit> best;
    best.reserve(cap);
    for (size_t i : order) best.push_back((*hits)[i]);
    hits->swap(best);
    return true;
}

// Where the highlight goes when the list was made again: the row that opens what WAS opened, in its
// section, else the place it had (PLACE), or the last row. A row is its section, its kind, the system it is
// in and what it opens (payload), never its place in a list.
template <class Row>
int samePlace(const std::vector<Row>& rows, const Row& was, int place) {
    for (size_t i = 0; i < rows.size(); i++)
        if (rows[i].section == was.section && rows[i].kind == was.kind && rows[i].payload == was.payload
            && rows[i].sysId == was.sysId)
            return (int)i;
    return std::max(0, std::min(place, (int)rows.size() - 1));
}

// A row's name and the text on its right share WIDTH, GAP apart. When both do not fit, the text on the right
// gets what the name leaves it, or half, and the name gets the rest; whichever is wider than its share is
// drawn smaller. Never zero or less.
struct Fit {
    float name = 1.0f, sub = 1.0f;   // what each is scaled by
};
inline Fit fitRow(float width, float gap, float nameW, float subW) {
    Fit f;
    const float least = 0.2f;   // smaller than this nobody reads it
    if (subW > 0.0f && nameW + gap + subW > width && subW > width * 0.5f)
        f.sub = std::max(least, std::max(width - gap - nameW, width * 0.5f) / subW);
    const float room = subW > 0.0f ? width - gap - subW * f.sub : width;
    if (nameW > room && nameW > 0.0f) f.name = std::max(least, room / nameW);
    return f;
}

}  // namespace nanosearchmatch
