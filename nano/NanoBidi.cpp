/*
 * Copyright (C) 2026 GammaOS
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

// Logical-to-visual bidi transform and Arabic contextual shaping shared by
// gammaos-nano. Must stay free of NanoMenu dependencies.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "NanoBidi.h"
#include "NanoOskArabic.h"        // native Arabic contextual-shaping table
#include "NanoTextDirection.h"

namespace android {

namespace {

// --- UTF-8 ---

std::string utf8Encode(uint32_t cp) {
    std::string s;
    if (cp < 0x80) {
        s += (char)cp;
    } else if (cp < 0x800) {
        s += (char)(0xC0 | (cp >> 6));
        s += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        s += (char)(0xE0 | (cp >> 12));
        s += (char)(0x80 | ((cp >> 6) & 0x3F));
        s += (char)(0x80 | (cp & 0x3F));
    } else {
        s += (char)(0xF0 | (cp >> 18));
        s += (char)(0x80 | ((cp >> 12) & 0x3F));
        s += (char)(0x80 | ((cp >> 6) & 0x3F));
        s += (char)(0x80 | (cp & 0x3F));
    }
    return s;
}

// The character at s[pos], pos < n. advance is at least 1.
uint32_t utf8DecodeAt(const char* s, int n, int pos, int& advance) {
    unsigned char c = (unsigned char)s[pos];
    uint32_t cp; int len;
    if (c < 0x80) { cp = c; len = 1; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
    else { advance = 1; return 0xFFFD; }
    // A truncated or broken sequence is one replacement character, so it cannot swallow the
    // character after it.
    if (pos + len > n) { advance = 1; return 0xFFFD; }
    for (int k = 1; k < len; k++) {
        const unsigned char b = (unsigned char)s[pos + k];
        if ((b & 0xC0) != 0x80) { advance = 1; return 0xFFFD; }
        cp = (cp << 6) | (b & 0x3F);
    }
    // Neither is a character written longer than it is, a surrogate or a value past the last one.
    static const uint32_t kFirst[] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < kFirst[len] || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) { advance = 1; return 0xFFFD; }
    advance = len;
    return cp;
}

// --- Native Arabic contextual shaping (replaces ICU u_shapeArabic) ---
// Table-driven: each Arabic letter resolves to one of four presentation forms
// (isolated/final/initial/medial) based on whether it connects to its logical
// neighbours, plus the lam-alef ligature. Data lives in NanoOskArabic.h; the
// shaping itself (arShapeVector) lives with the bidi engine below, which the
// glyph renderer runs on every drawn string via textForDisplay.

const OskArShape* arShapeFor(uint32_t cp) {
    int lo = 0, hi = kOskArShapeCount - 1;     // table is sorted by base
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (kOskArShape[m].base == cp) return &kOskArShape[m];
        if (kOskArShape[m].base < cp) lo = m + 1; else hi = m - 1;
    }
    return nullptr;
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// UBA-lite bidirectional layout for the glyph renderer (see NanoBidi.h).
//
// drawText/measureText walk the string in order and advance the pen along +x,
// so RTL scripts need a logical-to-visual transform up front: Arabic letters
// substitute their contextual presentation forms and RTL runs reverse, while
// embedded Latin/digit runs keep flowing left-to-right. This is the small
// subset of UAX #9 the nano UI needs, without embedding controls:
//  - the paragraph's direction comes from bidiParagraphRtl;
//  - combining marks take their base letter's direction and travel with it;
//  - a number keeps the percent, currency or degree sign that touches it, in
//    the order it was written, in Arabic too, and is one number across the dot,
//    comma, colon, slash or hyphen between two digits (rule W4);
//  - a pair of brackets takes one direction for both of its ends (rule N0);
//  - a neutral span between two runs of the same direction joins them and
//    otherwise takes the paragraph's direction;
//  - brackets mirror inside reversed runs.
// Where the full algorithm would tear apart what Nano writes, this keeps it
// together on purpose: a number and the Latin unit or name after it ("1.5 GB",
// "1920 x 1080", "1 / 3"), the dot or slash a file type or a path starts with
// (".m3u"), and the fields of a legend, which '|' or two spaces separate.
// ZWJ/ZWNJ are honoured by the shaper and then stripped along with the
// other zero-width direction marks: no bundled font has glyphs for them, so
// left in the stream they surface as '?' fallback boxes.
// ---------------------------------------------------------------------------

namespace {

enum BidiClass : uint8_t { BC_L = 0, BC_R, BC_NUM, BC_SIGN, BC_NEU, BC_MARK };

// Zero-width format codepoints stripped from the visual stream (ZWSP..RLM,
// embedding controls, word joiner + invisible operators, isolates, variation
// selectors, BOM/ZWNBSP, the Arabic letter mark, and the tag characters that
// spell the flags of England, Scotland and Wales).
bool bidiIsZeroWidth(uint32_t cp) {
    return cp == 0x061C
        || (cp >= 0x200B && cp <= 0x200F)
        || (cp >= 0x202A && cp <= 0x202E)
        || (cp >= 0x2060 && cp <= 0x2064)
        || (cp >= 0x2066 && cp <= 0x206F)
        || (cp >= 0xFE00 && cp <= 0xFE0F)
        || cp == 0xFEFF
        || (cp >= 0xE0000 && cp <= 0xE007F);
}

// Combining marks that overlay the preceding base glyph (zero advance in the
// Noto faces): they must stay directly after their base in the visual stream
// and are transparent for Arabic join context.
bool bidiIsCombining(uint32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036F)                                  // Latin/Greek/Cyrillic
        || (cp >= 0x0591 && cp <= 0x05C7)                                  // Hebrew points
        || (cp >= 0x0610 && cp <= 0x061A)                                  // Arabic honorific signs
        || (cp >= 0x064B && cp <= 0x065F) || cp == 0x0670                  // harakat + superscript alef
        || (cp >= 0x06D6 && cp <= 0x06DC) || (cp >= 0x06DF && cp <= 0x06E4)
        || (cp >= 0x06E7 && cp <= 0x06E8) || (cp >= 0x06EA && cp <= 0x06ED)
        || (cp >= 0x08D3 && cp <= 0x08FF);                                 // Arabic Extended-A marks
}

// Strong right-to-left letters (Hebrew + Arabic blocks and their presentation
// forms). Combining marks and digits from these blocks are classified before
// this test, so the broad ranges are safe.
bool bidiIsRtlLetter(uint32_t cp) {
    return (cp >= 0x0590 && cp <= 0x05FF) || (cp >= 0xFB1D && cp <= 0xFB4F)
        || (cp >= 0x0600 && cp <= 0x06FF) || (cp >= 0x0750 && cp <= 0x077F)
        || (cp >= 0x08A0 && cp <= 0x08D2)
        || (cp >= 0xFB50 && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFE);
}

bool bidiIsDigit(uint32_t cp) {
    return (cp >= '0' && cp <= '9')
        || (cp >= 0x0660 && cp <= 0x066C)    // Arabic-Indic digits, percent sign and separators
        || (cp >= 0x06F0 && cp <= 0x06F9);   // extended Arabic-Indic digits
}

// Signs that belong to the number they touch: # $ %, currency, degree, plus-minus, per mille, primes.
bool bidiIsNumberSign(uint32_t cp) {
    return (cp >= 0x23 && cp <= 0x25) || (cp >= 0x00A2 && cp <= 0x00A5)
        || cp == 0x00B0 || cp == 0x00B1
        || (cp >= 0x2030 && cp <= 0x2034) || (cp >= 0x20A0 && cp <= 0x20CF);
}

// Direction-neutral codepoints: spacing, ASCII/Latin-1 punctuation and
// symbols, general punctuation, arrows/math/misc symbols, CJK and fullwidth
// punctuation. Anything unlisted that is not a digit/mark/RTL letter counts
// as strong LTR, which keeps unknown scripts in logical order.
bool bidiIsNeutral(uint32_t cp) {
    return cp == ' ' || cp == '\t' || cp == '\n'
        || (cp >= 0x21 && cp <= 0x2F) || (cp >= 0x3A && cp <= 0x40)
        || (cp >= 0x5B && cp <= 0x60) || (cp >= 0x7B && cp <= 0x7E)
        || (cp >= 0x00A0 && cp <= 0x00BF) || cp == 0x00D7 || cp == 0x00F7
        || (cp >= 0x2000 && cp <= 0x2BFF)
        || (cp >= 0x3000 && cp <= 0x3020)
        || (cp >= 0xFE30 && cp <= 0xFE6F)
        || (cp >= 0xFF01 && cp <= 0xFF0F) || (cp >= 0xFF1A && cp <= 0xFF20)
        || (cp >= 0xFF3B && cp <= 0xFF40) || (cp >= 0xFF5B && cp <= 0xFF65);
}

// Opening and closing halves of the brackets that pair up and mirror inside a reversed run: ASCII,
// angle quotes, mathematical angles, and the CJK and fullwidth ones a Japanese title has.
struct BidiBracket { uint32_t open, close; };
const BidiBracket kBidiBrackets[] = {
    {'(', ')'}, {'[', ']'}, {'{', '}'}, {'<', '>'},
    {0x00AB, 0x00BB}, {0x2039, 0x203A}, {0x27E8, 0x27E9},
    {0x3008, 0x3009}, {0x300A, 0x300B}, {0x300C, 0x300D}, {0x300E, 0x300F}, {0x3010, 0x3011},
    {0xFF08, 0xFF09}, {0xFF3B, 0xFF3D}, {0xFF5B, 0xFF5D},
};

uint32_t bidiMirror(uint32_t cp) {
    for (const BidiBracket& b : kBidiBrackets) {
        if (cp == b.open) return b.close;
        if (cp == b.close) return b.open;
    }
    return cp;
}

bool bidiIsOpening(uint32_t cp) {
    for (const BidiBracket& b : kBidiBrackets)
        if (cp == b.open) return true;
    return false;
}

// Does the nearest non-transparent logical neighbour of cps[i] (step = -1
// toward the string start, +1 toward the end) join across the boundary?
// Combining marks and zero-width formats (except ZWNJ/ZWJ) are transparent;
// ZWJ forces the join, ZWNJ blocks it. A letter neighbour joins when the
// facing side of its shape entry connects: the left neighbour must join left
// (toward its follower), the right neighbour must join right (toward its
// predecessor).
bool arNeighbourJoins(const std::vector<uint32_t>& cps, int i, int step) {
    for (int j = i + step; j >= 0 && j < (int)cps.size(); j += step) {
        uint32_t cp = cps[j];
        if (cp == 0x200D) return true;    // zero-width joiner
        if (cp == 0x200C) return false;   // zero-width non-joiner
        if (bidiIsCombining(cp) || bidiIsZeroWidth(cp)) continue;
        const OskArShape* sh = arShapeFor(cp);
        if (!sh) return false;
        return (step < 0) ? (sh->joinsLeft != 0) : (sh->joinsRight != 0);
    }
    return false;
}

// Codepoint-level Arabic contextual shaping: resolves each letter to its
// isolated/final/initial/medial presentation form, ligates lam+alef (the marks
// written between them follow the ligature), and looks THROUGH combining marks
// and zero-width formats for join context so harakat do not break the join
// between their neighbours.
void arShapeVector(std::vector<uint32_t>& cps) {
    const int n = (int)cps.size();
    std::vector<uint32_t> out;
    out.reserve(n);
    for (int i = 0; i < n; i++) {
        uint32_t cp = cps[i];
        if (cp == 0x0644) {   // lam + alef variant -> ligature
            int a = i + 1;
            while (a < n && bidiIsCombining(cps[a])) a++;
            const OskArLamAlef* lig = nullptr;
            for (int k = 0; a < n && k < kOskArLamAlefCount; k++)
                if (kOskArLamAlef[k].alef == cps[a]) { lig = &kOskArLamAlef[k]; break; }
            if (lig) {
                bool joinPrev = arNeighbourJoins(cps, i, -1);
                uint32_t g = joinPrev ? lig->fin : lig->iso;
                out.push_back(g ? g : cp);
                for (int k = i + 1; k < a; k++) out.push_back(cps[k]);
                i = a;               // consume the alef
                continue;
            }
        }
        const OskArShape* sh = arShapeFor(cp);
        if (!sh) { out.push_back(cp); continue; }
        bool joinPrev = sh->joinsRight && arNeighbourJoins(cps, i, -1);
        bool joinNext = sh->joinsLeft  && arNeighbourJoins(cps, i, +1);
        uint32_t g;
        if (joinPrev && joinNext) g = sh->med ? sh->med : (sh->fin ? sh->fin : sh->iso);
        else if (joinPrev)        g = sh->fin ? sh->fin : sh->iso;
        else if (joinNext)        g = sh->ini ? sh->ini : sh->iso;
        else                      g = sh->iso;
        out.push_back(g ? g : cp);
    }
    cps.swap(out);
}

uint8_t bidiClassOf(uint32_t cp) {
    if (bidiIsCombining(cp))  return BC_MARK;
    if (bidiIsDigit(cp))      return BC_NUM;
    if (bidiIsNumberSign(cp)) return BC_SIGN;
    if (bidiIsRtlLetter(cp))  return BC_R;
    if (bidiIsNeutral(cp))    return BC_NEU;
    return BC_L;
}

const char kLrm[] = "\xe2\x80\x8e";   // U+200E, the left-to-right mark

// A path or an address reads from its first letter in every language, folder by folder.
bool bidiIsPath(const char* s, int n) {
    if (n > 0 && s[0] == '/') return true;
    for (int i = 0; i + 2 < n && s[i] != ' '; i++)
        if (s[i] == ':' && s[i + 1] == '/' && s[i + 2] == '/') return true;
    return false;
}

// Does the text read right-to-left as a whole? In an Arabic or Hebrew Nano every text with a letter
// of these scripts does, also one that starts with a Latin name or a size ("1.5 GB free of 100 GB");
// elsewhere, and for a path, the first letter decides. A text that starts with the left-to-right mark
// (nanoBidiLtr) never does. Allocates nothing: some lines ask every frame.
bool bidiParagraphRtl(const char* s, int n) {
    if (n >= 3 && memcmp(s, kLrm, 3) == 0) return false;
    const bool any = nanoLanguageIsRtl() && !bidiIsPath(s, n);
    for (int i = 0, adv = 0; i < n; i += adv) {
        const uint32_t cp = utf8DecodeAt(s, n, i, adv);
        if (bidiIsZeroWidth(cp)) continue;
        const uint8_t c = bidiClassOf(cp);
        if (c == BC_R) return true;
        if (c == BC_L && !any) return false;
    }
    return false;
}

// A number counts as right-to-left context for the brackets around it (rule N0).
uint8_t bidiStrongOf(uint8_t c) { return c == BC_NUM ? (uint8_t)BC_R : c; }

// Rule N0: both ends of a bracket pair take one direction, so "(USA)" after a Latin name in a Hebrew
// line keeps its closing bracket. Text of the paragraph's direction inside decides; with only the
// other direction inside, the text before the pair does.
void bidiPairBrackets(const std::vector<uint32_t>& cps, uint8_t para, std::vector<uint8_t>& cls) {
    const int n = (int)cps.size();
    std::vector<int> open;
    std::vector<std::pair<int, int>> pairs;
    for (int i = 0; i < n; i++) {
        if (cls[i] != BC_NEU) continue;
        if (bidiIsOpening(cps[i])) {
            if (open.size() >= 63) break;   // the standard's limit
            open.push_back(i);
            continue;
        }
        const uint32_t want = bidiMirror(cps[i]);
        if (want == cps[i]) continue;       // not a bracket
        for (int k = (int)open.size() - 1; k >= 0; k--) {
            if (cps[open[k]] != want) continue;
            pairs.push_back({open[k], i});
            open.resize(k);
            break;
        }
    }
    std::sort(pairs.begin(), pairs.end());
    for (const auto& p : pairs) {
        bool same = false, other = false;
        for (int i = p.first + 1; i < p.second; i++) {
            if (cls[i] == BC_NEU) continue;
            if (bidiStrongOf(cls[i]) == para) same = true; else other = true;
        }
        if (!same && !other) continue;      // nothing inside: neutral like the rest
        uint8_t dir = para;
        if (!same) {
            int i = p.first - 1;
            while (i >= 0 && cls[i] == BC_NEU) i--;
            if (i >= 0) dir = bidiStrongOf(cls[i]);
        }
        cls[p.first] = cls[p.second] = dir;
    }
}

// Resolves every codepoint to BC_L, BC_R or BC_NUM.
std::vector<uint8_t> bidiResolve(const std::vector<uint32_t>& cps, uint8_t para) {
    const int n = (int)cps.size();
    std::vector<uint8_t> cls(n);
    for (int i = 0; i < n; i++) {
        cls[i] = bidiClassOf(cps[i]);
        // Combining marks take their base's class (marks with no base act neutral).
        if (cls[i] == BC_MARK) cls[i] = (i > 0) ? cls[i - 1] : (uint8_t)BC_NEU;
    }
    // Signs touching a digit are part of the number, others are neutral.
    for (int i = 0; i < n; ) {
        if (cls[i] != BC_SIGN) { i++; continue; }
        int j = i;
        while (j < n && cls[j] == BC_SIGN) j++;
        const bool num = (i > 0 && cls[i - 1] == BC_NUM) || (j < n && cls[j] == BC_NUM);
        std::fill(cls.begin() + i, cls.begin() + j, (uint8_t)(num ? BC_NUM : BC_NEU));
        i = j;
    }
    // Field separators ('|', two spaces and more) keep the paragraph's order of the fields.
    auto isSpace = [&](int i) { return i >= 0 && i < n && cps[i] == ' '; };
    for (int i = 0; i < n; i++) {
        if (cps[i] == '|' || cps[i] == '\t' || cps[i] == '\n'
                || (isSpace(i) && (isSpace(i - 1) || isSpace(i + 1))))
            cls[i] = para;
    }
    // What a file type, a path or a signed number starts with belongs to it.
    auto isLead = [&](int i) {
        return cps[i] == '/' || cps[i] == '.' || cps[i] == '*' || cps[i] == '+' || cps[i] == '-'
            || cps[i] == 0x2212;
    };
    for (int i = 0; i < n; ) {
        if (!isLead(i)) { i++; continue; }
        int j = i;
        while (j < n && isLead(j)) j++;
        const bool starts = i == 0 || cps[i - 1] == ' ' || cps[i - 1] == '"' || bidiIsOpening(cps[i - 1]);
        if (starts && j < n && (cls[j] == BC_L || cls[j] == BC_NUM))
            std::fill(cls.begin() + i, cls.begin() + j, cls[j]);
        i = j;
    }
    // "91.8", "10:30": one number, so that the unit after it moves all of it and not its last digits.
    auto isSeparator = [&](int i) {
        return cps[i] == '.' || cps[i] == ',' || cps[i] == ':' || cps[i] == '/' || cps[i] == '-';
    };
    for (int i = 1; i + 1 < n; i++)
        if (cls[i] == BC_NEU && isSeparator(i) && cls[i - 1] == BC_NUM && cls[i + 1] == BC_NUM) cls[i] = BC_NUM;
    // A number after Latin text, or right before it ("1.5 GB"), is part of that text.
    uint8_t last = para;
    for (int i = 0; i < n; ) {
        if (cls[i] == BC_L || cls[i] == BC_R) last = cls[i];
        if (cls[i] != BC_NUM) { i++; continue; }
        int j = i;
        while (j < n && cls[j] == BC_NUM) j++;
        const int unit = isSpace(j) ? j + 1 : j;
        if (last == BC_L || (unit < n && cls[unit] == BC_L)) {
            std::fill(cls.begin() + i, cls.begin() + j, (uint8_t)BC_L);
            last = BC_L;
        }
        i = j;
    }
    bidiPairBrackets(cps, para, cls);
    // Neutral spans join the two sides when these agree. Next to a number, the side that differs from
    // the paragraph wins: a number between Latin parts stays with them in a right-to-left line, and
    // one after a Hebrew word follows it in a left-to-right line. Otherwise the paragraph decides.
    uint8_t prev = para;
    for (int i = 0; i < n; ) {
        if (cls[i] != BC_NEU) { prev = cls[i]; i++; continue; }
        int j = i;
        while (j < n && cls[j] == BC_NEU) j++;
        const uint8_t next = (j < n) ? cls[j] : para;
        uint8_t fill = para;
        if (prev == next) fill = prev;
        else if (prev == BC_NUM) fill = next;
        else if (next == BC_NUM) fill = prev;
        std::fill(cls.begin() + i, cls.begin() + j, fill);
        i = j;
    }
    return cls;
}

} // namespace

bool nanoTextIsRtl(const char* s) {
    return s && bidiParagraphRtl(s, (int)strlen(s));
}

bool nanoTextHasRtl(const char* s) {
    if (!s) return false;
    const int n = (int)strlen(s);
    for (int i = 0, adv = 0; i < n; i += adv) {
        const uint32_t cp = utf8DecodeAt(s, n, i, adv);
        if (!bidiIsZeroWidth(cp) && bidiClassOf(cp) == BC_R) return true;
    }
    return false;
}

std::string nanoBidiLtr(const std::string& s) {
    return nanoTextHasRtl(s.c_str()) ? kLrm + s : s;
}

std::string nanoBidiVisual(const std::string& s) {
    if (s.empty()) return s;
    // Decode, noting whether any work is needed at all.
    const int len = (int)s.size();
    std::vector<uint32_t> cps;
    cps.reserve(s.size());
    bool hasRtl = false, hasZw = false;
    for (int i = 0, adv = 0; i < len; i += adv) {
        const uint32_t cp = utf8DecodeAt(s.data(), len, i, adv);
        cps.push_back(cp);
        if (bidiIsZeroWidth(cp)) hasZw = true;
        else if (bidiClassOf(cp) == BC_R) hasRtl = true;
    }
    if (!hasRtl && !hasZw) return s;

    const uint8_t para = bidiParagraphRtl(s.data(), len) ? BC_R : BC_L;
    if (hasRtl) arShapeVector(cps);   // ZWJ/ZWNJ still present for join context

    if (hasZw) {
        std::vector<uint32_t> kept;
        kept.reserve(cps.size());
        for (uint32_t cp : cps)
            if (!bidiIsZeroWidth(cp)) kept.push_back(cp);
        cps.swap(kept);
    }
    if (!hasRtl) {   // only stripped zero-width marks: logical order stands
        std::string out;
        out.reserve(s.size());
        for (uint32_t cp : cps) out += utf8Encode(cp);
        return out;
    }

    // Levels as in rule I1/I2 (odd = right-to-left), one per cluster: a base and its combining marks.
    const int n = (int)cps.size();
    const std::vector<uint8_t> cls = bidiResolve(cps, para);
    struct Cluster { int a, b; uint8_t level; };   // [a, b)
    std::vector<Cluster> order;
    order.reserve(n);
    for (int i = 0; i < n; i++) {
        if (i > 0 && bidiIsCombining(cps[i])) { order.back().b = i + 1; continue; }
        const uint8_t level = cls[i] == BC_R ? 1 : (para == BC_R || cls[i] == BC_NUM) ? 2 : 0;
        order.push_back({i, i + 1, level});
    }
    // Rule L2: reverse every run of level 2, then every run of level 1 and up.
    for (int level = 2; level >= 1; level--) {
        auto in = [level](const Cluster& c) { return c.level >= level; };
        for (auto from = order.begin(); from != order.end(); ) {
            from = std::find_if(from, order.end(), in);
            const auto to = std::find_if_not(from, order.end(), in);
            std::reverse(from, to);
            from = to;
        }
    }
    std::string out;
    out.reserve(s.size() + s.size() / 2);   // the Arabic presentation forms are a byte longer
    for (const Cluster& c : order) {
        out += utf8Encode(c.level == 1 ? bidiMirror(cps[c.a]) : cps[c.a]);
        for (int i = c.a + 1; i < c.b; i++) out += utf8Encode(cps[i]);
    }
    return out;
}

} // namespace android
