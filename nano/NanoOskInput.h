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

// Concrete per-script OskInputMethod implementations. Header-only; included by
// the single OSK TU (NanoOsk.cpp).

#ifndef GAMMAOS_NANO_OSK_INPUT_H
#define GAMMAOS_NANO_OSK_INPUT_H

#include <string>
#include <vector>

#include <cstring>

#include "NanoOsk.h"        // OskInputMethod, OskBuffer
#include "NanoOskText.h"    // insertAtCaret
#include "NanoOskHangul.h"  // hangul::Composer
#include "NanoOskPinyin.h"  // kPySyl / kPyHanzi pinyin -> Hanzi table
#include "NanoOskKana.h"    // kOskKana romaji -> hiragana table
#include "NanoOskKanji.h"   // kKjEntry hiragana-reading -> kanji candidates

namespace android {

// The engines put text in as the keyboard does: at the caret, and never past the length limit.
inline void insertAtCaret(OskBuffer& buf, const std::string& s) { nanoosk::insertAtCaret(*buf.text, *buf.caret, s); }

// Korean Hangul (dubeolsik). Composes jamo into precomposed syllables via the
// algorithmic automaton. Deterministic: no candidate list.
class HangulInput : public OskInputMethod {
public:
    OskScriptDir direction() const override { return OSK_LTR; }
    bool wantsCandidates() const override { return false; }

    bool onCodepoint(uint32_t cp, OskBuffer& buf) override {
        std::string committed = composer_.input(cp);
        if (!committed.empty()) insertAtCaret(buf, committed);
        return true;  // always consumed (still composing, or just committed)
    }
    bool onBackspace(OskBuffer& /*buf*/) override {
        if (composer_.isComposing()) { composer_.backspace(); return true; }
        return false; // nothing composing -> keyboard deletes from the buffer
    }
    const std::vector<std::string>& candidates() const override { return empty_; }
    void chooseCandidate(int, OskBuffer&) override {}
    std::string composingText() const override { return composer_.composing(); }
    void commitComposing(OskBuffer& buf) override {
        std::string c = composer_.flush();
        if (!c.empty()) insertAtCaret(buf, c);
    }
    void reset() override { composer_.reset(); }

private:
    hangul::Composer composer_;
    std::vector<std::string> empty_;
};

// Chinese Pinyin. The user types toneless pinyin on a Latin QWERTY; letters
// accumulate into a composing string and we surface Hanzi candidates from the
// generated NanoOskPinyin.h table (longest valid syllable that is a prefix of
// what has been typed). Choosing a candidate commits that Hanzi and consumes
// just its syllable's letters, so multi-syllable input flows naturally
// (e.g. "nihao" -> pick 你 -> remaining "hao" -> pick 好). No phrase model:
// candidates are single characters, frequency-ordered. Where the letters can be
// split in more than one way ("henan", "xian"), the characters of the longest
// first syllable come first and those of the shorter ones follow. An apostrophe
// splits by hand ("xi'an").
class PinyinInput : public OskInputMethod {
public:
    OskScriptDir direction() const override { return OSK_LTR; }
    bool wantsCandidates() const override { return true; }

    bool onCodepoint(uint32_t cp, OskBuffer& buf) override {
        if (cp >= 'A' && cp <= 'Z') cp += 32;          // fold to lowercase
        if (cp >= 'a' && cp <= 'z') {
            if (composing_.size() >= 24) commitFirst(buf);   // no key is lost in a long line
            composing_ += (char)cp;
            recompute();
            return true;                               // consumed into composing
        }
        if (cp == '\'' && !composing_.empty()) {       // the next letters start a new syllable
            if (composing_.back() != '\'') composing_ += '\'';
            recompute();
            return true;
        }
        // Another non-letter while composing: commit all of it first, then let the
        // keyboard insert the non-letter (digit / punctuation / space) after it.
        if (!composing_.empty()) commitComposing(buf);
        return false;
    }
    bool onBackspace(OskBuffer& /*buf*/) override {
        if (composing_.empty()) return false;          // keyboard deletes buffer
        composing_.pop_back();
        recompute();
        return true;
    }
    const std::vector<std::string>& candidates() const override { return candidates_; }
    void chooseCandidate(int index, OskBuffer& buf) override {
        if (index < 0 || index >= (int)candidates_.size()) return;
        insertAtCaret(buf, candidates_[(size_t)index]);
        consume(candLens_[(size_t)index]);             // that syllable's letters
        recompute();
    }
    std::string composingText() const override { return composing_; }
    void commitComposing(OskBuffer& buf) override {
        // The top candidate of each syllable; a remainder that is none goes in as
        // the letters it is, so nothing is silently lost.
        while (!composing_.empty()) commitFirst(buf);
        recompute();
    }
    void reset() override { composing_.clear(); recompute(); }

private:
    static std::string hanziUtf8(uint32_t cp) {        // BMP CJK -> 3-byte UTF-8
        std::string s;
        s += (char)(0xE0 | (cp >> 12));
        s += (char)(0x80 | ((cp >> 6) & 0x3F));
        s += (char)(0x80 | (cp & 0x3F));
        return s;
    }
    // Exact-match binary search for the first `len` chars of `s` in kPySyl
    // (which is sorted by syllable).
    static const OskPySyl* findSyl(const char* s, size_t len) {
        int lo = 0, hi = kPySylCount - 1;
        while (lo <= hi) {
            int m = (lo + hi) / 2;
            int c = std::strncmp(kPySyl[m].syl, s, len);
            if (c == 0) {
                size_t mlen = std::strlen(kPySyl[m].syl);
                if (mlen == len) return &kPySyl[m];
                c = (mlen < len) ? -1 : 1;             // shorter sorts first
            }
            if (c < 0) lo = m + 1; else hi = m - 1;
        }
        return nullptr;
    }
    // True when some syllable starts with the `len` letters at `s`: one still being typed.
    static bool startsSyl(const char* s, size_t len) {
        for (int i = 0; i < kPySylCount; i++)
            if (std::strncmp(kPySyl[i].syl, s, len) == 0) return true;
        return false;
    }
    // The syllables (6 letters at most) the composing letters can start with, the
    // best first: those that leave only whole syllables behind them, the longest
    // first ("fanguan" is fan + guan, as fang leaves "uan"). After them the longest
    // one that leaves the start of a syllable at the end, as "bier" is bi + er but
    // may become bie + ren. With neither, just the longest.
    std::vector<size_t> firstSyllables() const {
        const std::string& py = composing_;
        const size_t n = py.size();
        std::vector<char> whole(n + 1, 0), begun(n + 1, 0);   // how the letters from i on split up
        whole[n] = begun[n] = 1;
        std::vector<size_t> lens;
        size_t longest = 0, longestBegun = 0;
        for (size_t i = n; i-- > 0; ) {
            if (py[i] == '\'') { whole[i] = whole[i + 1]; begun[i] = begun[i + 1]; continue; }
            size_t end = i;                            // a syllable stays before an apostrophe
            while (end < n && end - i < 6 && py[end] != '\'') end++;
            for (size_t to = end; to > i; to--) {
                if (!findSyl(py.c_str() + i, to - i)) continue;
                if (i == 0) {
                    if (longest == 0) longest = to;
                    if (longestBegun == 0 && begun[to]) longestBegun = to;
                    if (whole[to]) lens.push_back(to);
                }
                if (whole[to]) whole[i] = 1;
                if (begun[to]) begun[i] = 1;
            }
            if (!begun[i] && end == n && startsSyl(py.c_str() + i, n - i)) begun[i] = 1;
        }
        if (longestBegun > 0 && !whole[longestBegun]) lens.push_back(longestBegun);
        if (lens.empty() && longest > 0) lens.push_back(longest);
        return lens;
    }
    void recompute() {
        candidates_.clear();
        candLens_.clear();
        for (size_t len : firstSyllables()) {
            const OskPySyl* s = findSyl(composing_.c_str(), len);
            for (int i = 0; s && i < s->count; i++) {
                candidates_.push_back(hanziUtf8(kPyHanzi[s->off + i]));
                candLens_.push_back(len);
            }
        }
    }
    // Takes the first `len` letters away, and the apostrophe that ended them.
    void consume(size_t len) {
        composing_.erase(0, len);
        if (!composing_.empty() && composing_[0] == '\'') composing_.erase(0, 1);
    }
    // The first syllable's top candidate, or all the letters when they start with no syllable.
    void commitFirst(OskBuffer& buf) {
        const std::vector<size_t> lens = firstSyllables();
        const OskPySyl* s = lens.empty() ? nullptr : findSyl(composing_.c_str(), lens[0]);
        if (!s) { insertAtCaret(buf, composing_); composing_.clear(); return; }
        insertAtCaret(buf, hanziUtf8(kPyHanzi[s->off]));
        consume(lens[0]);
    }
    std::string composing_;                // letters, and apostrophes between them
    std::vector<std::string> candidates_;
    std::vector<size_t> candLens_;         // the letters each candidate stands for
};

// Japanese romaji -> hiragana -> kanji. The romaji is converted to a hiragana
// READING (wapuro rules: sokuon from a doubled consonant; "nn", "n'" and an n
// before a consonant are ん, and a vowel right after "nn" takes its second n, so
// "konnichiha" and "konnnichiha" are both こんにちは); that
// reading stays in the composing region and the candidate bar offers its kanji
// conversions (from the SKK-derived kKjEntry table) plus the plain hiragana and
// its katakana. Choosing a candidate commits it; committing without choosing
// (space/enter) commits the plain hiragana. No morphological analysis: lookup
// is whole-reading. "-" after kana is ー, and "," and "." after Japanese text are
// 、 and 。; after anything else (an address, a number) they stay as they are,
// and so does every "." in a file's name.
class JapaneseInput : public OskInputMethod {
public:
    OskScriptDir direction() const override { return OSK_LTR; }
    bool wantsCandidates() const override { return true; }

    bool onCodepoint(uint32_t cp, OskBuffer& buf) override {
        if (cp >= 'A' && cp <= 'Z') cp += 32;
        if (cp >= 'a' && cp <= 'z') {
            const char c = (char)cp;
            limitReading(buf);
            if (extraN_ && pending_ == "n" && !isVowel(c) && c != 'y') {   // "nn" was the ん
                pending_.clear();
                extraN_ = false;
            }
            pending_ += c;
            processKana();
            recompute();
            return true;
        }
        if (cp == '\'' && pending_ == "n") {           // "n'" is ん, whatever follows
            flushPending();
            recompute();
            return true;
        }
        const char c = cp < 0x80 ? (char)cp : '\0';
        const bool japaneseMark = c == ',' || c == '-' || (c == '.' && !buf.fileName);
        const char* mark = japaneseMark ? exactKana(&c, 1) : nullptr;
        flushPending();
        if (mark && c == '-' && endsJapanese(reading_, reading_.size(), true)) {   // ー is part of a reading
            limitReading(buf);
            reading_ += mark;
            recompute();
            return true;
        }
        // Another non-letter: commit the plain reading first, then the mark, or
        // the keyboard inserts cp.
        commitComposing(buf);
        if (!mark || !endsJapanese(*buf.text, (size_t)*buf.caret, c == '-')) return false;
        insertAtCaret(buf, mark);
        return true;
    }
    bool onBackspace(OskBuffer& /*buf*/) override {
        if (extraN_ && pending_ == "n") { extraN_ = false; pending_.clear(); }   // not shown: the ん before it goes
        if (!pending_.empty()) { pending_.pop_back(); recompute(); return true; }
        if (!reading_.empty()) { popLastUtf8(reading_); recompute(); return true; }
        return false;
    }
    const std::vector<std::string>& candidates() const override { return candidates_; }
    void chooseCandidate(int index, OskBuffer& buf) override {
        if (index < 0 || index >= (int)candidates_.size()) return;
        insertAtCaret(buf, candidates_[(size_t)index]);
        // A lone n, or the second one of an "nn", was the candidate's last ん; other letters start the
        // next kana and stay.
        if (extraN_ || pending_ == "n") pending_.erase(0, 1);
        extraN_ = false;
        reading_.clear();
        recompute();
    }
    std::string composingText() const override {
        // Un-converted romaji shows as-is, but for a lone 'n'.
        return pending_ == "n" ? effectiveReading() : reading_ + pending_;
    }
    void commitComposing(OskBuffer& buf) override {
        flushPending();
        if (!reading_.empty()) insertAtCaret(buf, reading_);   // plain hiragana
        reading_.clear(); candidates_.clear();
    }
    void reset() override { reading_.clear(); pending_.clear(); extraN_ = false; candidates_.clear(); }

private:
    static bool isVowel(char c) { return c=='a'||c=='i'||c=='u'||c=='e'||c=='o'; }
    static bool isCons(char c)  { return c>='a' && c<='z' && !isVowel(c); }
    static const char* exactKana(const char* s, size_t len) {
        int lo = 0, hi = kOskKanaCount - 1;
        while (lo <= hi) {
            int m = (lo + hi) / 2;
            int c = std::strncmp(kOskKana[m].romaji, s, len);
            if (c == 0) {
                size_t ml = std::strlen(kOskKana[m].romaji);
                if (ml == len) return kOskKana[m].kana;
                c = (ml < len) ? -1 : 1;
            }
            if (c < 0) lo = m + 1; else hi = m - 1;
        }
        return nullptr;
    }
    static bool isPrefixOfLonger(const std::string& r) {
        for (int i = 0; i < kOskKanaCount; i++) {
            const char* k = kOskKana[i].romaji;
            if (std::strlen(k) > r.size() &&
                std::strncmp(k, r.c_str(), r.size()) == 0) return true;
        }
        return false;
    }
    // Convert as much of pending_ as is unambiguous into hiragana appended to
    // reading_. (Same wapuro state machine as before, output redirected.)
    void processKana() {
        for (;;) {
            if (pending_.empty()) return;
            if (pending_.size() >= 2 && pending_[0] == pending_[1] &&
                isCons(pending_[0]) && pending_[0] != 'n') {
                reading_ += "\xe3\x81\xa3";              // っ
                pending_.erase(0, 1); continue;
            }
            if (pending_[0] == 'n' && pending_.size() >= 2) {
                char b = pending_[1];
                if (isCons(b) && b != 'y') {
                    reading_ += "\xe3\x82\x93";          // ん
                    pending_.erase(0, 1);
                    extraN_ = b == 'n';
                    if (extraN_) return;
                    continue;
                }
            }
            if (isPrefixOfLonger(pending_)) return;
            extraN_ = false;                             // the first letter goes into the reading now
            int maxL = (int)pending_.size(); if (maxL > 4) maxL = 4;
            bool conv = false;
            for (int L = maxL; L >= 1; L--) {
                const char* k = exactKana(pending_.c_str(), (size_t)L);
                if (k) { reading_ += k; pending_.erase(0, (size_t)L); conv = true; break; }
            }
            if (conv) continue;
            reading_ += pending_[0];                     // no kana starts like this: a plain letter
            pending_.erase(0, 1);
        }
    }
    // The letters that wait for more go into the reading as they stand.
    void flushPending() {
        reading_ = composingText();
        pending_.clear();
        extraN_ = false;
    }
    // A reading far past any phrase the table has goes into the text, so no key is lost.
    void limitReading(OskBuffer& buf) {
        if (reading_.size() < 128) return;
        insertAtCaret(buf, reading_);
        reading_.clear();
    }
    // The reading with a trailing lone 'n' as a provisional ん (it resolves if a
    // vowel follows), so words like "nihon" (にほん) convert before that.
    std::string effectiveReading() const {
        return pending_ == "n" && !extraN_ ? reading_ + "\xe3\x82\x93" : reading_;
    }
    // True when the character that ends at `end` is kana, or with kanaOnly false
    // also kanji or Japanese punctuation.
    static bool endsJapanese(const std::string& s, size_t end, bool kanaOnly) {
        if (end < 3 || end > s.size() || ((unsigned char)s[end - 3] & 0xF0) != 0xE0) return false;
        const uint32_t cp = (((unsigned char)s[end - 3] & 0x0Fu) << 12) |
                            (((unsigned char)s[end - 2] & 0x3Fu) << 6) |
                            ((unsigned char)s[end - 1] & 0x3Fu);
        if (cp >= 0x3041 && cp <= 0x30FF) return true;
        return !kanaOnly && ((cp >= 0x3001 && cp <= 0x3040) || (cp >= 0x3400 && cp <= 0x9FFF));
    }
    // "nn" before a vowel or y may also be a whole ん with a vowel after it: げんにん
    // for げんいん. Returns the reading taken that way.
    static std::string withWholeN(std::string s) {
        static const char* const kPairs[][2] = {
            { "\xe3\x82\x93\xe3\x81\xab\xe3\x82\x83", "\xe3\x82\x93\xe3\x82\x84" },   // んにゃ んや
            { "\xe3\x82\x93\xe3\x81\xab\xe3\x82\x85", "\xe3\x82\x93\xe3\x82\x86" },   // んにゅ んゆ
            { "\xe3\x82\x93\xe3\x81\xab\xe3\x82\x87", "\xe3\x82\x93\xe3\x82\x88" },   // んにょ んよ
            { "\xe3\x82\x93\xe3\x81\xaa", "\xe3\x82\x93\xe3\x81\x82" },               // んな んあ
            { "\xe3\x82\x93\xe3\x81\xab", "\xe3\x82\x93\xe3\x81\x84" },               // んに んい
            { "\xe3\x82\x93\xe3\x81\xac", "\xe3\x82\x93\xe3\x81\x86" },               // んぬ んう
            { "\xe3\x82\x93\xe3\x81\xad", "\xe3\x82\x93\xe3\x81\x88" },               // んね んえ
            { "\xe3\x82\x93\xe3\x81\xae", "\xe3\x82\x93\xe3\x81\x8a" },               // んの んお
        };
        for (const auto& p : kPairs)
            for (size_t at = s.find(p[0]); at != std::string::npos; at = s.find(p[0], at + 1))
                s.replace(at, std::strlen(p[0]), p[1]);
        return s;
    }
    // hiragana reading -> katakana (U+3041..3096 shift +0x60; pass others through).
    static std::string toKatakana(const std::string& s) {
        std::string out; out.reserve(s.size());
        for (size_t i = 0; i < s.size(); ) {
            unsigned char c0 = (unsigned char)s[i];
            if ((c0 & 0xF0) == 0xE0 && i + 2 < s.size()) {
                uint32_t cp = ((c0 & 0x0F) << 12) |
                              (((unsigned char)s[i+1] & 0x3F) << 6) |
                              ((unsigned char)s[i+2] & 0x3F);
                if (cp >= 0x3041 && cp <= 0x3096) cp += 0x60;
                out += (char)(0xE0 | (cp >> 12));
                out += (char)(0x80 | ((cp >> 6) & 0x3F));
                out += (char)(0x80 | (cp & 0x3F));
                i += 3;
            } else { out += s[i]; i++; }
        }
        return out;
    }
    static const OskKjEntry* findReading(const std::string& r) {
        int lo = 0, hi = kKjEntryCount - 1;
        while (lo <= hi) {
            int m = (lo + hi) / 2;
            int c = std::strcmp(kKjEntry[m].reading, r.c_str());
            if (c == 0) return &kKjEntry[m];
            if (c < 0) lo = m + 1; else hi = m - 1;
        }
        return nullptr;
    }
    void addKanji(const std::string& reading) {
        const OskKjEntry* e = findReading(reading);
        for (int k = 0; e && k < e->candCount; k++)
            candidates_.push_back(kKjCand[e->candOff + (uint32_t)k]);
    }
    void recompute() {
        candidates_.clear();
        const std::string eff = effectiveReading();
        if (eff.empty()) return;
        addKanji(eff);                                  // kanji conversions first
        const std::string other = withWholeN(eff);
        if (other != eff) addKanji(other);
        candidates_.push_back(eff);                     // plain hiragana
        std::string kata = toKatakana(eff);             // katakana
        if (kata != eff) candidates_.push_back(kata);
    }
    static void popLastUtf8(std::string& s) {
        int i = (int)s.size() - 1;
        while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
        if (i >= 0) s.erase((size_t)i);
    }
    std::string reading_;     // confirmed hiragana (the reading being converted)
    std::string pending_;     // un-converted romaji tail
    bool extraN_ = false;     // pending_ starts with the second n of an "nn" that already gave its ん
    std::vector<std::string> candidates_;
};

} // namespace android

#endif // GAMMAOS_NANO_OSK_INPUT_H
