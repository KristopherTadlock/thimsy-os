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

// The on-screen keyboard's text rules (NanoOsk.cpp), without the drawing: stepping over UTF-8
// characters, the typed text's length limit, what a paste may bring in, wiping a password, and which
// part of a long text or of the candidates is on screen. Tested by test/unit/NanoOskText_test.cpp.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace nanoosk {

constexpr size_t kTextCap = 4096;   // the typed text's limit, in bytes: room for a pasted key or address

// The start of the character that ends at byte `pos`.
inline int prevStart(const std::string& s, int pos) {
    if (pos > (int)s.size()) pos = (int)s.size();
    if (pos <= 0) return 0;
    int i = pos - 1;
    while (i > 0 && ((unsigned char)s[(size_t)i] & 0xC0) == 0x80) i--;
    return i;
}

// The byte after the character that starts at byte `pos`.
inline int nextStart(const std::string& s, int pos) {
    const int n = (int)s.size();
    if (pos >= n) return n;
    if (pos < 0) pos = 0;
    int i = pos + 1;
    while (i < n && ((unsigned char)s[(size_t)i] & 0xC0) == 0x80) i++;
    return i;
}

// The character at byte `pos` and its length; U+FFFD with a length of 1 for a malformed one, and
// 0 with a length of 0 at the end.
inline uint32_t decodeAt(const std::string& s, int pos, int& advance) {
    const int n = (int)s.size();
    if (pos < 0 || pos >= n) { advance = 0; return 0; }
    const unsigned char c = (unsigned char)s[(size_t)pos];
    uint32_t cp;
    int len;
    if (c < 0x80) { cp = c; len = 1; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1Fu; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0Fu; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07u; len = 4; }
    else { advance = 1; return 0xFFFD; }
    if (pos + len > n) { advance = 1; return 0xFFFD; }
    for (int k = 1; k < len; k++) {
        const unsigned char b = (unsigned char)s[(size_t)(pos + k)];
        if ((b & 0xC0) != 0x80) { advance = 1; return 0xFFFD; }
        cp = (cp << 6) | (b & 0x3Fu);
    }
    static const uint32_t kMin[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < kMin[len] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) { advance = 1; return 0xFFFD; }
    advance = len;
    return cp;
}

// Puts `add` in at the caret and moves the caret behind it. Text over kTextCap is cut, never inside
// a character.
inline void insertAtCaret(std::string& text, int& caret, const std::string& add) {
    if (caret < 0) caret = 0;
    if (caret > (int)text.size()) caret = (int)text.size();
    const size_t room = text.size() < kTextCap ? kTextCap - text.size() : 0;
    size_t take = add.size();
    if (take > room) {
        take = room;
        while (take > 0 && ((unsigned char)add[take] & 0xC0) == 0x80) take--;
    }
    text.insert((size_t)caret, add, 0, take);
    caret += (int)take;
}

// What a paste brings into a one-line field: up to `max` bytes of well-formed text. It ends at a
// NUL; line breaks and tabs inside it become one space, and those around it go (a password copied
// with its line's end); control characters and the invisible direction marks go.
inline std::string cleanPaste(const std::string& raw, size_t max) {
    std::string out;
    bool gap = false;   // line breaks since the last character
    int len = 0;
    for (int i = 0; i < (int)raw.size(); i += len) {
        const uint32_t cp = decodeAt(raw, i, len);
        if (cp == 0) break;
        if (cp == '\n' || cp == '\r' || cp == '\t') { gap = true; continue; }
        if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0xFFFD || cp == 0x200B || cp == 0x200E ||
            cp == 0x200F || (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069) || cp == 0xFEFF)
            continue;
        const bool space = gap && !out.empty();
        if (out.size() + (space ? 1u : 0u) + (size_t)len > max) break;
        if (space) out += ' ';
        gap = false;
        out.append(raw, (size_t)i, (size_t)len);
    }
    return out;
}

// Empties `s` and overwrites what it held: it may be a password.
inline void wipe(std::string& s) {
    s.resize(s.capacity());
    volatile char* p = &s[0];
    for (size_t i = 0; i < s.size(); i++) p[i] = 0;
    s.clear();
}

// Which part [*start, *end) of `s` is shown in `avail` pixels, always with the caret in it, and the
// width of what is left of the caret. `width(from, to)` is the width of the character s[from, to).
// Measured outwards from the caret, so a long text costs no more than what is shown of it.
template <typename Width>
void visibleText(const std::string& s, int caret, float avail, Width width, int* start, int* end, float* before) {
    const int n = (int)s.size();
    if (caret < 0) caret = 0;
    if (caret > n) caret = n;
    int a = caret, b = caret;
    float left = 0.0f, right = 0.0f;
    while (a > 0) {
        const int p = prevStart(s, a);
        const float w = width(p, a);
        if (left + w > avail * 0.8f) break;
        left += w;
        a = p;
    }
    while (b < n) {
        const int q = nextStart(s, b);
        const float w = width(b, q);
        if (left + right + w > avail) break;
        right += w;
        b = q;
    }
    while (b == n && a > 0) {   // all of the text's end is shown: the rest of the room goes to its start
        const int p = prevStart(s, a);
        const float w = width(p, a);
        if (left + right + w > avail) break;
        left += w;
        a = p;
    }
    *start = a;
    *end = b;
    *before = left;
}

// The first candidate drawn when the bar holds `count` of them in `avail` pixels: `first`, moved
// only as far as the focused one (`focus`, or -1) needs to be in view. `width(i)` is one's width.
template <typename Width>
int firstCandidate(int first, int focus, int count, float avail, Width width) {
    if (first < 0 || first >= count) first = 0;
    if (focus < 0 || focus >= count) return first;
    if (focus <= first) return focus;
    float w = width(focus);
    int low = focus;   // the lowest one that can be first with the focused one still shown
    while (low > first) {
        w += width(low - 1);
        if (w > avail) break;
        low--;
    }
    return low;
}

}  // namespace nanoosk
