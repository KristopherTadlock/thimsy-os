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

#include "NanoFontSet.h"

#include <algorithm>
#include <utility>

#include "NanoCjkFace.h"

namespace android {
namespace nanofont {

namespace {

constexpr int64_t kLookAgainMs = 10 * 1000;   // while more is held than FontBudget allows
constexpr size_t kOpenCjk = 2400 * 1000;      // FreeType's own memory for the CJK file's open face [measured]
constexpr int64_t kNever = INT64_MAX;

PartKind partOfFace(int face) {
    switch (face) {
        case nanocjk::kKorean: return PartKind::Korean;
        case nanocjk::kSimplified: return PartKind::Simplified;
        case nanocjk::kTraditional: return PartKind::Traditional;
        default: return PartKind::Japanese;
    }
}

bool coming(FontQueue::Answer a) { return a == FontQueue::Answer::Queued || a == FontQueue::Answer::Already; }

}  // namespace

FontSet::FontSet(FontWorker::Setup setup) : mIndex(setup.index), mReader(setup.reader), mWorker(std::move(setup)) {}

int FontSet::add(const std::string& path, Script script, int face) {
    const int64_t size = mReader->size(path);   // before anything is asked for: no other thread uses the reader yet
    if (size == FontReader::kNoFile) return -1;
    Font f;
    f.path = path;
    f.script = script;
    f.face = face;
    f.file = mWorker.file(path);
    f.inIndex = mIndex ? mIndex->fontNamed(path) : -1;
    if (f.inIndex >= 0 && (int64_t)mIndex->fonts()[(size_t)f.inIndex].size != size) f.inIndex = -1;
    mFonts.push_back(std::move(f));
    return (int)mFonts.size() - 1;
}

int FontSet::find(const std::string& path) const {
    for (size_t i = 0; i < mFonts.size(); i++)
        if (mFonts[i].path == path) return (int)i;
    return -1;
}

FontSet::Described FontSet::described(const Font& f) const {
    Described d;
    const OpenedFont* open = f.font ? f.font.get() : f.before.get();
    if (open && open->ownIndex()) {
        d.index = open->ownIndex().get();
        d.face = FontIndex::faceOf(d.index->fonts()[0], open->faceNumber());
    } else if (f.inIndex >= 0) {
        d.index = mIndex.get();
        d.face = FontIndex::faceOf(mIndex->fonts()[(size_t)f.inIndex], f.font ? f.font->faceNumber() : f.face);
    }
    return d;
}

FontSet::Has FontSet::has(int font, uint32_t cp) const {
    const Font& f = mFonts[(size_t)font];
    if (f.font) return FT_Get_Char_Index(f.font->face(), cp) != 0 ? Has::Yes : Has::No;
    if (f.gone) return Has::No;
    const Described d = described(f);
    if (!d.face) return Has::Unknown;
    return FontIndex::find(*d.face, cp) ? Has::Yes : Has::No;
}

int FontSet::width(int font, uint32_t cp, int size) const {
    const Described d = described(mFonts[(size_t)font]);
    int advance = 0;
    if (!d.face || d.face->unitsPerEm == 0 || !FontIndex::find(*d.face, cp, &advance)) return -1;
    return widthAt(advance, scaleFor(size, d.face->unitsPerEm));
}

// The pack's part to read for a letter, or -1. A symbol is in every language's part too, and only of the owner's
// language is it taken from there: a star in an English menu is no reason to read the Japanese letters.
int FontSet::partFor(const Font& f, uint32_t cp) const {
    const int face = f.font ? f.font->faceNumber() : f.face;
    const int part = mIndex->partFor(f.inIndex, face, cp);
    if (part < 0 || (f.font && f.font->store().hasPart(part)) || mIndex->parts()[(size_t)part].kind == mLanguagePart) return part;
    const int symbols = mIndex->partOf(f.inIndex, PartKind::Symbols);
    if (symbols < 0 || f.badParts.count(symbols)) return part;
    const FontIndex::Part& p = mIndex->parts()[(size_t)symbols];
    return (p.faces >> face & 1) && p.has(cp) ? symbols : part;
}

bool FontSet::here(int font, uint32_t cp) const {
    const Font& f = mFonts[(size_t)font];
    if (!f.font) return false;
    if (f.font->whole()) return true;
    if (f.font->ownIndex() || f.inIndex < 0) return false;
    const int part = partFor(f, cp);
    return part >= 0 && f.font->store().hasPart(part);
}

void FontSet::use(int font, int64_t nowMs) {
    Font& f = mFonts[(size_t)font];
    f.usedMs = nowMs;
    if (f.font) f.font->setNow(nowMs);
}

bool FontSet::wait(int font, uint64_t key, uint32_t cp, int64_t nowMs) {
    Font& f = mFonts[(size_t)font];
    if (f.gone) return false;
    f.usedMs = nowMs;
    int part = -1;
    if (f.inIndex >= 0 && !(f.font && f.font->ownIndex()) && mIndex->fonts()[(size_t)f.inIndex].mode == Mode::Ranges)
        part = partFor(f, cp);
    if (part >= 0 && (f.badParts.count(part) || (f.font && f.font->store().hasPart(part)))) part = -1;

    Ask ask = openAsk(f);
    if (f.font) {
        Range missing;
        if (!f.font->takeMissing(&missing)) return false;
        if (f.font->recorded()) {   // what the hinter made of the gap would stay: the whole file, in a new face
            f.font.reset();
            f.whole = true;
            ask = openAsk(f);
        } else {
            ask = part >= 0 ? Ask::part(f.file, part) : Ask::bytes(f.file, missing.off, missing.len);
        }
    }
    FontQueue::Answer a = mWorker.ask(ask, Want::Screen);
    if (a == FontQueue::Answer::Gone && ask.kind == Ask::Kind::Open) {
        f.gone = true;
        return false;
    }
    if (ask.kind == Ask::Kind::Open && coming(a) && part >= 0) {
        // Its letters right behind it, so that the text needs one more picture and not two.
        const Ask letters = Ask::part(f.file, part);
        if (coming(mWorker.ask(letters, Want::Screen))) ask = letters;
    }
    if (coming(a)) {
        mWaiting.emplace(ask, key);
        return true;
    }
    if (a == FontQueue::Answer::Later) mHolds.giveUp(key);   // it has just failed; Full: as soon as something has come
    mLater.insert(key);
    plan();
    return true;
}

bool FontSet::held(uint64_t key, int64_t nowMs) {
    if (!mHolds.hold(key, nowMs)) return false;
    if (nowMs + FontHolds::kHoldMs < mHoldMs) {
        mHoldMs = nowMs + FontHolds::kHoldMs;
        plan();
    }
    return true;
}

void FontSet::drawn(uint64_t key) {
    mHolds.arrived(key);
    if (mHoldMs == kNever || mHolds.size() > 0) return;
    mHoldMs = kNever;   // the menu need not wake for it
    plan();
}

void FontSet::openAhead(int font, bool whole) {
    Font& f = mFonts[(size_t)font];
    if (whole && !f.whole && !(f.font && f.font->whole())) {
        f.whole = true;
        f.font.reset();
    }
    if (!f.font && !f.gone) mWorker.ask(openAsk(f), Want::Language);
}

void FontSet::readAhead(int font, PartKind kind, Want want) {
    Font& f = mFonts[(size_t)font];
    if (f.gone) return;
    if (!f.font) mWorker.ask(openAsk(f), want);
    const int part = f.inIndex >= 0 && !(f.font && f.font->ownIndex()) ? mIndex->partOf(f.inIndex, kind) : -1;
    if (part >= 0 && !f.badParts.count(part) && !(f.font && f.font->store().hasPart(part)))
        mWorker.ask(Ask::part(f.file, part), want);
}

void FontSet::setLanguage(const std::string& code, int64_t nowMs) {
    const Script script = code == "ar" ? Script::Arabic : code == "th" ? Script::Thai : code == "he" ? Script::Hebrew
                        : code == "ja" || code == "ko" || code == "zh-cn" || code == "zh-tw" ? Script::Cjk : Script::Other;
    mLanguageFont = -1;
    mLanguagePart = PartKind::Symbols;
    for (size_t i = 0; i < mFonts.size(); i++) {
        Font& f = mFonts[i];
        if (script != Script::Other && f.script == script && mLanguageFont < 0) mLanguageFont = (int)i;
        if (f.script != Script::Cjk) continue;
        const int want = nanocjk::menuFaceFor(code);
        if (want == f.face) continue;
        if (f.inIndex >= 0) {   // a file without that face has one for both
            const FontIndex::Font& file = mIndex->fonts()[(size_t)f.inIndex];
            if (FontIndex::faceOf(file, want) == FontIndex::faceOf(file, f.face)) continue;
        }
        f.face = want;
        if (f.font) {
            f.before = std::move(f.font);
            f.changedMs = nowMs;
        }
        if (!f.before) continue;   // it was never opened, or is on its way: the next letter asks for the right one
        f.changing = f.before->faceNumber() != want;
        if (f.changing) mWorker.ask(openAsk(f), Want::Language);
        else f.font = std::move(f.before);   // back again before the other one came
    }
    if (mLanguageFont >= 0) {
        if (script == Script::Cjk) mLanguagePart = partOfFace(nanocjk::faceFor(code));
        readAhead(mLanguageFont, mLanguagePart, Want::Language);
    }
    plan();
}

int FontSet::languagePart(const Font& f) const {
    return pinned(f) && f.inIndex >= 0 && f.script == Script::Cjk ? mIndex->partOf(f.inIndex, mLanguagePart) : -1;
}

bool FontSet::languageReady() const {
    if (mLanguageFont < 0) return true;
    const Font& f = mFonts[(size_t)mLanguageFont];
    if (f.gone) return true;
    if (!f.font) return false;
    const int part = f.font->ownIndex() ? -1 : languagePart(f);
    return part < 0 || f.badParts.count(part) || f.font->store().hasPart(part);
}

FontSet::Font* FontSet::ofFile(int file) {
    for (Font& f : mFonts)
        if (f.file == file) return &f;
    return nullptr;
}

// The letters that waited for it are to be tried again.
void FontSet::release(const Ask& ask, News* news) {
    const auto from = mWaiting.lower_bound({ask, 0});
    auto to = from;
    for (; to != mWaiting.end() && to->first == ask; ++to) news->letters.push_back(to->second);
    mWaiting.erase(from, to);
}

// Every letter that waits for anything of the font: another face of it draws them now.
void FontSet::releaseAll(const Font& f, News* news) {
    for (auto it = mWaiting.begin(); it != mWaiting.end();) {
        if (it->first.file != f.file) {
            ++it;
            continue;
        }
        news->letters.push_back(it->second);
        it = mWaiting.erase(it);
    }
}

// Its read has failed: the texts are drawn without those letters, which are tried again later.
void FontSet::later(const Ask& ask, News* news) {
    const auto from = mWaiting.lower_bound({ask, 0});
    auto to = from;
    for (; to != mWaiting.end() && to->first == ask; ++to) {
        mHolds.giveUp(to->second);
        mLater.insert(to->second);
        news->redraw = true;
    }
    mWaiting.erase(from, to);
}

void FontSet::opened(Font* f, const Ask& ask, FontWorker::Result* r, News* news) {
    if (!(ask == openAsk(*f))) return;   // for a language that is another by now, or before the whole file was wanted
    if (r->how == FontQueue::Outcome::Ok) {
        if (f->font && !f->changing) return;
        const std::shared_ptr<OpenedFont> last = f->font ? std::move(f->font) : std::move(f->before);
        f->font = std::move(r->font);
        f->before.reset();
        f->changing = false;
        if (last) {
            last->store().shareTo(&f->font->store(), f->usedMs);   // the same file: its parts serve every face
            news->forms = f->font->faceNumber() != last->faceNumber();
        }
        return;
    }
    if (f->before) {   // the last language's forms, and not no text
        f->font = std::move(f->before);
        releaseAll(*f, news);
    }
    if (r->how == FontQueue::Outcome::Gone) {
        f->changing = false;
        f->gone = !f->font;
    }
}

FontSet::News FontSet::take(int64_t nowMs) {
    News news;
    bool retry = nowMs >= mRetryMs;
    if (mWorker.arrived()) {
        if (mWorker.nextTry() == kNever) retry = true;   // the queue had no room for them
        for (FontWorker::Result& r : mWorker.take()) {
            Font* f = r.asks.empty() ? nullptr : ofFile(r.asks[0].file);
            if (!f) continue;
            const Ask first = r.asks[0];
            OpenedFont* into = f->font ? f->font.get() : f->before.get();
            if (first.kind == Ask::Kind::Open) {
                opened(f, first, &r, &news);
            } else if (first.kind == Ask::Kind::Part) {
                if (r.how == FontQueue::Outcome::Gone) f->badParts.insert((int)first.a);
                if (r.block && into) into->store().add(std::move(r.block), FontStore::Kind::Part, (int)first.a, nowMs);
            } else if (r.block && into) {
                into->store().add(std::move(r.block), FontStore::Kind::Single, 0, nowMs);
            }
            for (const Ask& a : r.asks) {
                if (r.how == FontQueue::Outcome::Failed) later(a, &news);
                else release(a, &news);
            }
        }
        letGo(nowMs);
    }
    if (const uint32_t seen = mForeseen.exchange(0, std::memory_order_relaxed)) {
        for (size_t i = 0; i < mFonts.size(); i++) {
            const Font& f = mFonts[i];
            if (f.script == Script::Cjk && (seen & kTextHan)) readAhead((int)i, partOfFace(f.face), Want::Ahead);
            if (f.script == Script::Cjk && (seen & kTextHangul)) readAhead((int)i, PartKind::Korean, Want::Ahead);
            if ((f.script == Script::Arabic && (seen & kTextArabic)) || (f.script == Script::Thai && (seen & kTextThai)) ||
                (f.script == Script::Hebrew && (seen & kTextHebrew)) || (f.script == Script::Emoji && (seen & kTextEmoji)))
                if (!f.font && !f.gone) mWorker.ask(openAsk(f), Want::Ahead);
        }
    }
    if (retry) {
        news.letters.insert(news.letters.end(), mLater.begin(), mLater.end());
        mLater.clear();
    }
    for (Font& f : mFonts) {
        if (!f.changing) continue;
        if (f.before && nowMs - f.changedMs >= FontHolds::kHoldMs) {   // it takes over whenever it comes
            f.font = std::move(f.before);
            releaseAll(f, &news);
            news.redraw = true;
        }
        if (retry) mWorker.ask(openAsk(f), Want::Language);
    }
    if (nowMs >= mHoldMs) news.redraw = true;   // texts that waited long enough are drawn with what there is
    if (mHoldMs != kNever) mHoldMs = mHolds.nextDeadline(nowMs);
    if (nowMs >= mLetGoMs) letGo(nowMs);
    if (mWaiting.empty() && mLater.empty() && news.letters.empty()) {
        mHolds.clear();
        mHoldMs = kNever;
    }
    news.redraw = news.redraw || news.forms || !news.letters.empty();
    plan();
    return news;
}

// When take() has something to do although nothing has come.
void FontSet::plan() {
    bool failed = !mLater.empty();
    mWakeMs = mHoldMs;
    for (const Font& f : mFonts) {
        if (f.changing && f.before) mWakeMs = std::min(mWakeMs, f.changedMs + FontHolds::kHoldMs);
        failed = failed || (f.changing && f.font);
    }
    mRetryMs = failed ? mWorker.nextTry() : kNever;
    mWakeMs = std::min(mWakeMs, mRetryMs);
    mDueMs = std::min(mWakeMs, mLetGoMs);
}

size_t FontSet::bytes() const {
    size_t n = 0;
    for (const Font& f : mFonts)
        for (const OpenedFont* o : {f.font.get(), f.before.get()})
            if (o) n += o->bytes();
    return n;
}

// Lets go of what no letter was drawn from lately, when the fonts take too much. The letters already drawn stay
// in the menu's cache.
void FontSet::letGo(int64_t nowMs) {
    enum class Of { Singles, Part, Font };
    struct Item {
        Font* font;
        Of of;
        int part;
    };
    std::vector<FontBudget::Holding> held;
    std::vector<Item> items;
    size_t total = 0, listed = 0;
    const auto put = [&](Font* f, Of of, int part, FontBudget::What what, size_t bytes, int64_t usedMs) {
        items.push_back({f, of, part});
        held.push_back({what, bytes, usedMs});
        listed += bytes;
        total += bytes;
    };
    for (Font& f : mFonts) {
        if (!f.font) continue;
        if (f.script != Script::Cjk) {
            if (!pinned(f))
                put(&f, Of::Font, 0, f.script == Script::Emoji ? FontBudget::What::Emoji : FontBudget::What::Script,
                    f.font->bytes(), f.usedMs);
            continue;
        }
        FontStore& s = f.font->store();
        const size_t idle = s.idleSingles(nowMs - FontBudget::kInUseMs);
        put(&f, Of::Singles, 0, FontBudget::What::Singles, idle, nowMs - FontBudget::kInUseMs);
        total += s.bytes(FontStore::Kind::Single) - idle;
        for (const FontStore::PartHeld& p : s.parts())
            if (p.part != languagePart(f)) put(&f, Of::Part, p.part, FontBudget::What::OtherPart, p.bytes, p.usedMs);
        if (!pinned(f))
            put(&f, Of::Font, 0, FontBudget::What::CjkFace,
                kOpenCjk + (f.font->whole() ? f.font->bytes() : s.bytes(FontStore::Kind::Kept)), f.usedMs);
    }
    const size_t rest = total - listed;   // in use, and not listed: it counts against the limit here
    for (const size_t i : FontBudget::toLetGo(held, nowMs, rest < FontBudget::kLimit ? FontBudget::kLimit - rest : 0)) {
        Font* f = items[i].font;
        if (items[i].of == Of::Singles) f->font->store().letGoSingles(nowMs - FontBudget::kInUseMs);
        else if (items[i].of == Of::Part) f->font->store().letGoPart(items[i].part);
        else f->font.reset();   // the last in the order, so none of its other items follows
        total -= held[i].bytes;
    }
    mWorker.refuseAhead(total >= FontBudget::kNoneAhead);
    mLetGoMs = total > FontBudget::kLimit ? nowMs + kLookAgainMs : kNever;
}

}  // namespace nanofont
}  // namespace android
