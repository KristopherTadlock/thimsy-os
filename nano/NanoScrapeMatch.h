// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// Which of a scrape service's answers is the game that was asked for, and in which order its pictures are
// tried (NanoScraper.cpp). A search returns a list whose first game is often another one (Doom II for Doom),
// so the names are compared: the same name first, then the closest. Plain C++ only: Android's Nano, the
// Linux build and both scrape services share it, and the host tests read it
// (test/unit/NanoScrapeMatch_test.cpp).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "NanoEsdeSystemName.h"   // secondSystemOf
#include "NanoSearchMatch.h"   // fold: letters without case and accents

namespace nanoscrapematch {

// A file's name or a typed title as a service is asked about it: without the region and version tags in
// brackets, "_" and "." as spaces. A bracket that never closes is a space, and a name that is all brackets
// keeps what they hold.
inline std::string cleanName(const std::string& in) {
    auto closing = [&in](size_t open) {
        const char o = in[open], c = o == '(' ? ')' : ']';
        int depth = 0;
        for (size_t i = open; i < in.size(); i++) {
            if (in[i] == o) depth++;
            else if (in[i] == c && --depth == 0) return i;
        }
        return std::string::npos;
    };
    auto spaced = [](const std::string& s) {   // one space between words, none at the ends
        std::string t;
        bool gap = false;
        for (char c : s) {
            if (c == ' ' || c == '_' || c == '.') { gap = true; continue; }
            if (gap && !t.empty()) t += ' ';
            gap = false;
            t += c;
        }
        return t;
    };
    std::string out, all;
    for (size_t i = 0; i < in.size(); i++) {
        const char c = in[i];
        if (c == '(' || c == '[') {
            const size_t end = closing(i);
            if (end != std::string::npos) i = end;
            else out += ' ';
        } else if (c != ')' && c != ']') {
            out += c;
        }
    }
    out = spaced(out);
    if (!out.empty()) return out;
    for (char c : in) all += c == '(' || c == ')' || c == '[' || c == ']' ? ' ' : c;
    return spaced(all);
}

// The character at S[I], and how many bytes it takes; a broken one is one byte and U+FFFD.
inline size_t decode(const std::string& s, size_t i, uint32_t* c) {
    const unsigned char b = (unsigned char)s[i];
    *c = b;
    if (b < 0x80) return 1;
    *c = 0xFFFD;
    const size_t n = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC2 ? 2 : 0;
    if (n == 0 || i + n > s.size()) return 1;
    uint32_t v = b & (0xFFu >> (n + 1));
    for (size_t k = 1; k < n; k++) {
        const unsigned char d = (unsigned char)s[i + k];
        if ((d & 0xC0) != 0x80) return 1;
        v = (v << 6) | (d & 0x3Fu);
    }
    *c = v;
    return n;
}

struct Word {
    std::string text;
    bool hyphen;   // a hyphen follows it: the X of X-Men is no number
};

// The words of a title, folded. A new one starts at a space or sign, at a number after a letter (Tekken3),
// at a capital after a small letter (SimCity), and where Japanese or Chinese meets anything else.
inline std::vector<Word> splitWords(const std::string& s) {
    enum Kind { kGap, kLower, kUpper, kDigit, kLetter, kWide };
    std::vector<Word> out;
    std::string word;
    Kind last = kGap;
    auto end = [&](bool hyphen) {
        std::string f;
        nanosearchmatch::fold(word, &f);
        if (!f.empty()) out.push_back(Word{f, hyphen});
        word.clear();
    };
    for (size_t i = 0; i < s.size();) {
        uint32_t c = 0;
        const size_t at = i, n = decode(s, i, &c);
        i += n;
        if (c >= 0xFF01 && c <= 0xFF5E) c -= 0xFEE0;   // full-width letters, digits and signs
        if (c == '\'' || c == '`' || c == 0xB4 || c == 0x2018 || c == 0x2019) continue;   // Diddy's is diddys
        if ((c >= 0x2160 && c <= 0x216B) || (c >= 0x2170 && c <= 0x217B)) {   // a Roman number in one character
            end(false);
            out.push_back(Word{std::to_string((c - 0x2160) % 16 + 1), false});
            last = kGap;
            continue;
        }
        Kind k = kGap;
        if (c >= 'a' && c <= 'z') k = kLower;
        else if (c >= 'A' && c <= 'Z') k = kUpper;
        else if (c >= '0' && c <= '9') k = kDigit;
        else if (c >= 0xC0 && c < 0x2000 && c != 0xD7 && c != 0xF7) k = kLetter;
        else if (c >= 0x2C00 && c != 0xFFFD && c != 0x30FB && !(c >= 0x3000 && c <= 0x3004) &&
                 !(c >= 0x3008 && c <= 0x3020)) k = kWide;
        if (k == kGap) {
            end(c == '-');
            last = kGap;
            continue;
        }
        if (last != kGap && ((k == kDigit && last != kDigit) || (k == kUpper && last == kLower) ||
                             (k == kWide) != (last == kWide))) end(false);
        if (c < 0x80) word += (char)c;
        else word.append(s, at, n);
        last = k;
    }
    end(false);
    return out;
}

// The number a word is, in digits or in Roman ones up to 39; 0: none. A first word is never a Roman number
// (X-COM, V-Rally), and 007 is a name.
inline int numberOf(const Word& w, bool first) {
    const std::string& t = w.text;
    if (t.empty()) return 0;
    if (t.find_first_not_of("0123456789") == std::string::npos)
        return t.size() > 4 || (t.size() > 2 && t[0] == '0') ? 0 : std::stoi(t);
    if (first || (t.size() == 1 && w.hyphen) || t.find_first_not_of("ivx") != std::string::npos) return 0;
    static const char* const kOnes[] = {"", "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix"};
    size_t tens = 0;
    while (tens < t.size() && t[tens] == 'x') tens++;
    if (tens > 3) return 0;
    for (int ones = 0; ones < 10; ones++)
        if (t.compare(tens, std::string::npos, kOnes[ones]) == 0) return (int)tens * 10 + ones;
    return 0;
}

// A title made ready to be compared.
struct Name {
    std::string raw;                  // its words run together, as they are written
    std::string key;                  // the same with every number in digits
    std::vector<size_t> marks;        // where a word of key starts, and its end
    std::vector<std::string> words;   // key's, sorted
    std::set<int> sequels;            // 2 to 39: Doom and Doom II are two games
    bool atWord(size_t p) const { return std::find(marks.begin(), marks.end(), p) != marks.end(); }
};

inline Name makeName(const std::string& title) {
    Name n;
    std::vector<Word> words = splitWords(cleanName(title)), kept;
    // "Legend of Zelda, The" is "The Legend of Zelda", and "&" is "and".
    for (const Word& w : words)
        if (w.text != "the" && w.text != "a" && w.text != "an" && w.text != "and") kept.push_back(w);
    if (kept.empty()) kept = words;
    bool disc = false;   // the number of a disc is not the game's
    for (const Word& w : kept) {
        const int v = numberOf(w, n.raw.empty());
        const std::string text = v > 0 ? std::to_string(v) : w.text;
        n.marks.push_back(n.key.size());
        n.raw += w.text;
        n.key += text;
        n.words.push_back(text);
        if (v >= 2 && v <= 39 && !disc) n.sequels.insert(v);
        disc = w.text == "disc" || w.text == "disk" || w.text == "cd";
    }
    n.marks.push_back(n.key.size());
    std::sort(n.words.begin(), n.words.end());
    return n;
}

// How well a title is the wanted one, best first.
enum Rank { kSame, kSameNumbers, kSameWords, kStart, kInside, kAllWords, kNone };

// kSameNumbers: Final Fantasy VII and 7. kStart, kInside: one title holds the other whole, at its start (a
// subtitle) or further in (The Legend of Zelda: ...), and never a part of a word (Doom in Doomsday).
// kAllWords, only when allWords is set: HAVE holds every word of WANT somewhere. Two titles with other
// numbers are other games.
inline Rank rankName(const Name& want, const Name& have, bool allWords) {
    if (want.raw.empty() || have.raw.empty()) return kNone;
    if (want.raw == have.raw) return kSame;
    if (want.key == have.key) return kSameNumbers;
    if (want.sequels != have.sequels) return kNone;
    if (want.words == have.words) return kSameWords;
    const bool longer = have.key.size() > want.key.size();
    const Name &part = longer ? want : have, &whole = longer ? have : want;
    Rank best = kNone;
    if (part.raw.size() >= 4)
        for (size_t p = whole.key.find(part.key); p != std::string::npos; p = whole.key.find(part.key, p + 1))
            if (whole.atWord(p) && whole.atWord(p + part.key.size())) best = std::min(best, p == 0 ? kStart : kInside);
    if (best == kNone && allWords && want.words.size() >= 2 &&
        std::includes(have.words.begin(), have.words.end(), want.words.begin(), want.words.end())) best = kAllWords;
    return best;
}

// One game of a service's answer: every name it has there, and whether it is of the system asked for.
struct Listed {
    std::vector<std::string> names;
    bool system = true;
};

// The game of the list that is WANTED: of its system first, then by rank, then the nearest in length, then as
// listed. -1: none of them is it.
inline int closestGame(const std::string& wanted, const std::vector<Listed>& games, bool allWords) {
    const Name want = makeName(wanted);
    int found = -1;
    std::tuple<bool, int, size_t> best;
    for (size_t i = 0; i < games.size(); i++)
        for (const std::string& name : games[i].names) {
            const Name have = makeName(name);
            const Rank r = rankName(want, have, allWords);
            if (r == kNone) continue;
            const size_t a = want.key.size(), b = have.key.size();
            const std::tuple<bool, int, size_t> score(!games[i].system, (int)r, a > b ? a - b : b - a);
            if (found >= 0 && !(score < best)) continue;
            best = score;
            found = (int)i;
        }
    return found;
}

// One picture, manual or video of a game's answer.
struct Medium {
    std::string type, region, url, format;
};

// The places in ALL to try for one of TYPES (best first), best first: a wanted region's, in the order of
// REGIONS, then any other region's. At most MOST, each address once.
inline std::vector<size_t> mediaOrder(const std::vector<Medium>& all, const std::vector<std::string>& types,
                                      const std::vector<std::string>& regions, size_t most = 4) {
    std::vector<size_t> out;
    auto add = [&](size_t i) {
        if (all[i].url.empty() || out.size() >= most) return;
        for (size_t o : out)
            if (all[o].url == all[i].url) return;
        out.push_back(i);
    };
    for (const std::string& region : regions)
        for (const std::string& type : types)
            for (size_t i = 0; i < all.size(); i++)
                if (all[i].type == type && all[i].region == region) add(i);
    for (const std::string& type : types)
        for (size_t i = 0; i < all.size(); i++)
            if (all[i].type == type) add(i);
    return out;
}

// The text of the most wanted region among (region, text) pairs, else the first there is.
inline std::string textByRegion(const std::vector<std::pair<std::string, std::string>>& texts,
                                const std::vector<std::string>& regions) {
    for (const std::string& region : regions)
        for (const auto& t : texts)
            if (t.first == region && !t.second.empty()) return t.second;
    for (const auto& t : texts)
        if (!t.second.empty()) return t.second;
    return std::string();
}

// A row of the platform table: the ids of one system at ScreenScraper and at TheGamesDB (-1: not there).
struct PlatformRow {
    const char* key;   // small letters and digits
    int ss;
    int tgdb;
};

// The row of a system: of the first of its NAMES (its folder, its short name, its name) that the table has,
// whole, so both ids are always one system's. nullptr: none.
template <size_t N>
const PlatformRow* platformRow(const PlatformRow (&rows)[N], const std::vector<std::string>& names) {
    for (const std::string& name : names) {
        std::string key;
        for (char c : name) {
            if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) key += c;
        }
        if (key.empty()) continue;
        for (const PlatformRow& r : rows)
            if (key == r.key) return &r;
    }
    return nullptr;
}

// The row of a Nano system. A second system of a platform ("msx_2") is asked by the first's name before its
// own, which without its "_" is another platform's (the MSX2).
template <size_t N>
const PlatformRow* systemRow(const PlatformRow (&rows)[N], const std::string& romDir, const std::string& shortname,
                             const std::string& name) {
    return platformRow(rows, {android::esdesys::secondSystemOf(romDir), romDir, shortname, name});
}

// A platform id the user typed: a whole number above 0, else -1 (no id: the table's counts).
inline int typedPlatformId(const std::string& typed) {
    const size_t a = typed.find_first_not_of(' '), b = typed.find_last_not_of(' ');
    if (a == std::string::npos) return -1;
    const std::string t = typed.substr(a, b - a + 1);
    if (t.size() > 6 || t.find_first_not_of("0123456789") != std::string::npos) return -1;
    const int v = std::stoi(t);
    return v > 0 ? v : -1;
}

}  // namespace nanoscrapematch
