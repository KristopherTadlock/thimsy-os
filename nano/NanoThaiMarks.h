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

// Where Thai's marks go. Nano draws a line glyph by glyph, with no shaping engine, and a Thai font's
// default marks all sit in one place over the consonant: a tone mark after an upper vowel (ที่), or
// before sara am's ring (น้ำ), is printed on top of it, and a mark after a tall consonant (ปี, ป่า) on
// its stem. The fonts mend that in their layout tables (GSUB, GPOS); this is the same rule on the
// glyphs' own boxes, so it holds for any font and size: the upper of two marks goes up until it clears
// the lower one, and a mark that meets a tall consonant's stem goes left of it. No advance changes, so
// widths, wrapping and the caret stay as they are, and every other script is left alone.
// Pure: no FreeType, no GL (host-tested). Every place that draws a line of text calls it.
#pragma once

#include <algorithm>
#include <cstdint>

namespace android {
namespace nanothai {

// How far above a line's y a raised mark reaches, for a clip that starts there. Its top is up to 1.15 em over
// the baseline, which drawText puts 0.8 em under y; in small text the whole pixels of the size, the boxes and
// the baseline add up to two more.
constexpr float aboveLine(float em) { return 0.35f * em + 2.0f; }

// How far a glyph moves from where its font puts it, in pixels: to the right, and up.
struct Move {
    int dx = 0, up = 0;
};

// A glyph's bitmap as FreeType gives it (bitmap_left, bitmap_top, width, rows) and its advance, in pixels.
struct Box {
    int left, top, w, h, advance;
};

// One line's glyphs in drawing order. A new line starts with a new Marks.
class Marks {
public:
    // The move of the glyph for cp, drawn at em pixels.
    Move next(uint32_t cp, const Box& b, int em) {
        mBefore = 0;
        if (cp - 0x0E01u <= 0x0E4Eu - 0x0E01u) return thai(cp, b, em);
        mStacked = mTone = mTall = false;
        return Move();
    }
    // How much further up the glyph before it goes: a tone mark is written before sara am, whose ring it
    // belongs over. 0 but for that.
    int before() const { return mBefore; }

private:
    Move thai(uint32_t cp, const Box& b, int em) {
        const int gap = std::max(1, (em + 8) / 16);
        const bool under = cp >= 0x0E38 && cp <= 0x0E3A;
        const bool over = cp == 0x0E31 || (cp >= 0x0E34 && cp <= 0x0E37) || cp >= 0x0E47;
        // A mark has no advance; one that has is no mark of the font's (the box of a missing glyph).
        if (under && b.advance == 0) return Move();
        if (over && b.advance == 0) {
            Move m;
            if (b.h <= 0) return m;
            const int foot = b.top - b.h;
            if (mTall && foot < mTallTop) m.dx = std::min(0, mStem - (b.left + b.w));
            if (mStacked && cp >= 0x0E47) m.up = std::max(0, mTop + gap - foot);   // not a vowel
            mTop = mStacked ? std::max(mTop, b.top + m.up) : b.top + m.up;
            mStacked = true;
            mTone = cp >= 0x0E48 && cp <= 0x0E4C;
            mFoot = foot + m.up;
            return m;
        }
        if (cp == 0x0E33 && mTone) mBefore = std::max(0, b.top + gap - mFoot);   // its box ends at the ring
        mStacked = mTone = false;
        // Po pla, fo fa, fo fan and lo chula: a stem 0.09 em wide at the right, above the marks' foot. A
        // mark ends 0.04 em left of it.
        mTall = cp == 0x0E1B || cp == 0x0E1D || cp == 0x0E1F || cp == 0x0E2C;
        mTallTop = b.top;
        mStem = b.left + b.w - b.advance - (em * 13 + 50) / 100;
        return Move();
    }

    int mBefore = 0;
    bool mStacked = false, mTone = false, mTall = false;
    int mTop = 0;       // the top of the marks so far
    int mFoot = 0;      // the last mark's foot
    int mTallTop = 0;   // the tall consonant's top
    int mStem = 0;      // where a mark ends beside its stem, from the pen after it
};

// Whether s has a tone mark or thanthakhat (U+0E48..0E4C), the marks that can stand above a line's box.
inline bool hasToneMark(const char* s) {
    for (; *s; s++)
        if ((unsigned char)s[0] == 0xE0 && (unsigned char)s[1] == 0xB9 && (unsigned char)s[2] >= 0x88 &&
            (unsigned char)s[2] <= 0x8C)
            return true;
    return false;
}

}  // namespace nanothai
}  // namespace android
