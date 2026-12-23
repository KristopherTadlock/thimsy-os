// GammaOS Nano: line breaking for wrapped text, without ICU.
//
// Lines break at spaces. Chinese and Japanese have no spaces between words, so a line may also break
// between two of their characters, except before closing punctuation, a small kana or the long vowel
// mark, and after an opening bracket (the basic kinsoku rules). Thai has no spaces between words
// either, and finding its word breaks needs a dictionary; Thai text puts spaces between phrases, so a
// phrase is kept whole when it fits a line and is broken between its characters only when it is wider
// than a line on its own (never inside a character cluster or next to a leading or following vowel:
// clusterBreak). A long word in any script is broken the same way, so no line runs past its width
// unless one character is wider than it.

#include "NanoTextWrap.h"

namespace android {
namespace textwrap {

namespace {

// One character of a UTF-8 text: its code point and its bytes [off, off + len).
struct Ch {
    uint32_t cp;
    size_t off, len;
};

std::vector<Ch> decode(const std::string& s) {
    std::vector<Ch> out;
    for (size_t k = 0; k < s.size();) {
        const unsigned char b = (unsigned char)s[k];
        size_t len = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        if (k + len > s.size()) len = s.size() - k;
        uint32_t cp = len == 1 ? b : (uint32_t)(b & (0x7F >> len));
        for (size_t j = 1; j < len; j++) cp = (cp << 6) | ((unsigned char)s[k + j] & 0x3F);
        out.push_back({cp, k, len});
        k += len;
    }
    return out;
}

bool combining(uint32_t c) {
    return (c >= 0x300 && c <= 0x36F) || (c >= 0x591 && c <= 0x5C7) || (c >= 0x610 && c <= 0x61A) ||
           (c >= 0x64B && c <= 0x65F) || c == 0x670 || (c >= 0x6D6 && c <= 0x6ED) ||
           c == 0xE31 || (c >= 0xE34 && c <= 0xE3A) || (c >= 0xE47 && c <= 0xE4E) ||
           (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x20D0 && c <= 0x20FF) || (c >= 0xFE00 && c <= 0xFE0F) ||
           (c >= 0xFE20 && c <= 0xFE2F) || c == 0x200C || c == 0x200D || (c >= 0x3099 && c <= 0x309A);
}

bool among(uint32_t cp, const char32_t* set) {
    for (; *set; set++)
        if ((uint32_t)*set == cp) return true;
    return false;
}

// Characters a line may not start with: closing punctuation, small kana, iteration marks and the
// long vowel mark, full-width and half-width.
bool noLineStart(uint32_t cp) {
    static const char32_t kSet[] =
        U")]},.!?:;%’”…、。，．・：；？！ー～"
        U"〜」』）】〕〉》］｝〙〗〟々〻"
        U"ゝゞヽヾぁぃぅぇぉっゃゅょゎゕ"
        U"ゖァィゥェォッャュョヮヵヶ"
        U"｡｣､･ｧｨｩｪｫｬｭｮｯｰﾞﾟ";
    return among(cp, kSet) || (cp >= 0x31F0 && cp <= 0x31FF);
}

// Characters a line may not end with: opening brackets and quotes.
bool noLineEnd(uint32_t cp) {
    static const char32_t kSet[] =
        U"([{‘“「『（【〔〈《［｛〘〖〝｢";
    return among(cp, kSet);
}

// A run of text between two break opportunities, and whether a space came before it.
struct Atom {
    std::string text;
    bool spaced;
};

}  // namespace

bool clusterBreak(uint32_t prev, uint32_t cp) {
    if (combining(cp) || prev == 0x200D) return false;
    if (prev >= 0xE40 && prev <= 0xE44) return false;                             // Thai leading vowel
    if (cp == 0xE30 || cp == 0xE32 || cp == 0xE33 || cp == 0xE45) return false;   // Thai following vowel
    return true;
}

bool cjk(uint32_t cp) {
    return (cp >= 0x2E80 && cp <= 0x312F) ||     // radicals, CJK punctuation, kana, bopomofo
           (cp >= 0x3190 && cp <= 0x9FFF) ||     // kanbun .. CJK ideographs (not Hangul jamo)
           (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F) ||
           (cp >= 0xFF00 && cp <= 0xFF9F) ||     // full-width forms, half-width kana
           (cp >= 0x20000 && cp <= 0x3FFFF);
}

bool cjkBreak(uint32_t prev, uint32_t cp) {
    return (cjk(prev) || cjk(cp)) && clusterBreak(prev, cp) && !noLineStart(cp) && !noLineEnd(prev);
}

std::vector<std::string> wrap(const std::string& text, float maxW, const Measure& meas) {
    std::vector<std::string> out;
    if (text.empty()) return out;
    size_t from = 0;
    while (true) {
        const size_t nl = text.find('\n', from);
        const std::string para = text.substr(from, nl == std::string::npos ? std::string::npos : nl - from);
        // The paragraph's atoms: split at spaces, and between CJK characters.
        std::vector<Atom> atoms;
        bool spaced = false;
        uint32_t prev = 0;
        for (const Ch& c : decode(para)) {
            if (c.cp == ' ') {
                spaced = true;
                continue;
            }
            if (atoms.empty() || spaced || cjkBreak(prev, c.cp)) atoms.push_back({std::string(), spaced});
            atoms.back().text.append(para, c.off, c.len);
            spaced = false;
            prev = c.cp;
        }
        const size_t first = out.size();
        std::string cur;
        for (const Atom& a : atoms) {
            if (meas(a.text) > maxW) {
                // Wider than a line on its own: on lines of its own, broken between its characters.
                if (!cur.empty()) out.push_back(cur);
                cur.clear();
                const std::vector<Ch> cs = decode(a.text);
                for (size_t i = 0; i < cs.size();) {
                    // A character and what stays with it (its marks, a Thai vowel) are measured together.
                    size_t next = i + 1;
                    while (next < cs.size() && !clusterBreak(cs[next - 1].cp, cs[next].cp)) next++;
                    const size_t end = next < cs.size() ? cs[next].off : a.text.size();
                    const std::string piece = a.text.substr(cs[i].off, end - cs[i].off);
                    if (!cur.empty() && meas(cur + piece) > maxW) {
                        out.push_back(cur);
                        cur.clear();
                    }
                    cur += piece;
                    i = next;
                }
                continue;
            }
            const std::string trial = cur.empty() ? a.text : cur + (a.spaced ? " " : "") + a.text;
            if (!cur.empty() && meas(trial) > maxW) {
                out.push_back(cur);
                cur = a.text;
            } else {
                cur = trial;
            }
        }
        if (!cur.empty() || out.size() == first) out.push_back(cur);
        if (nl == std::string::npos) break;
        from = nl + 1;
    }
    return out;
}

std::vector<std::string> clip(std::vector<std::string> lines, size_t maxLines, float maxW,
                              const Measure& meas) {
    if (lines.size() <= maxLines) return lines;
    lines.resize(maxLines);
    if (lines.empty()) return lines;
    std::string last = lines.back();
    while (!last.empty() && meas(last + "...") > maxW) {
        // Drop the last word (at a space or a CJK break), else the last character.
        const std::vector<Ch> cs = decode(last);
        size_t cut = 0, charCut = 0;
        for (size_t i = cs.size(); i-- > 1;) {
            if (cs[i].cp == ' ' || cjkBreak(cs[i - 1].cp, cs[i].cp)) {
                cut = cs[i].off;
                break;
            }
            if (!charCut && clusterBreak(cs[i - 1].cp, cs[i].cp)) charCut = cs[i].off;
        }
        if (!cut) cut = charCut;
        last.erase(cut);
        while (!last.empty() && last.back() == ' ') last.pop_back();
    }
    lines.back() = last + "...";
    return lines;
}

int descLineCap(float screenW, float screenH, float firstBaseline, float lineH, float descent) {
    int n = kDescLines;
    if (!(screenH > screenW)) return n;
    while (n < kDescLinesTall && firstBaseline + (float)n * lineH + descent <= kDescTallBottom * screenH) n++;
    return n;
}

}  // namespace textwrap
}  // namespace android
