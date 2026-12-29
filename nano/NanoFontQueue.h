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

// What of the fonts is wanted and not here yet: the order it is read in, what is read together, when a failed
// read is tried again, how long a text waits for its letters, and what is let go of when it is too much. All
// decisions, no thread, no file and no clock: the background reader (NanoFontWorker.h) and the menu's drawing
// give the time in (host-tested).
#pragma once

#include <stdint.h>

#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace android {
namespace nanofont {

// One thing to be read.
struct Ask {
    enum class Kind : uint8_t {
        Open = 0,    // a font's face, made ready to draw with; a: the face, b: 1 for the whole file (Mode::Recorded)
        Part = 1,    // a part of the pack; a: its number in the index
        Bytes = 2,   // bytes of the font file; a: where, b: how many
    };
    Kind kind = Kind::Bytes;
    int file = 0;   // the background reader's number for the font file
    uint32_t a = 0, b = 0;

    static Ask open(int file, int face, bool whole = false) { return {Kind::Open, file, (uint32_t)face, whole ? 1u : 0u}; }
    static Ask part(int file, int part) { return {Kind::Part, file, (uint32_t)part, 0}; }
    static Ask bytes(int file, uint32_t off, uint32_t len) { return {Kind::Bytes, file, off, len}; }

    std::tuple<uint8_t, int, uint32_t, uint32_t> key() const { return {(uint8_t)kind, file, a, b}; }
    bool operator<(const Ask& o) const { return key() < o.key(); }
    bool operator==(const Ask& o) const { return key() == o.key(); }
};

// What it is for, the most urgent first.
enum class Want : uint8_t {
    Screen = 0,     // a text on the screen waits for it
    Language = 1,   // the menu's own language
    Ahead = 2,      // a text that is likely to be drawn soon
};

class FontQueue {
 public:
    static constexpr size_t kMaxRanges = 4096;       // Kind::Bytes waiting at most
    static constexpr uint32_t kGap = 32 * 1024;      // places nearer than this are read together: the card's time
    static constexpr uint32_t kReadAtMost = 256 * 1024;   // goes into finding a place, not into 32 KB more
    static constexpr int64_t kRetryMs[] = {5000, 15000, 60000};   // the last one from then on

    enum class Answer {
        Queued,
        Already,   // waiting to be read or being read; it moves up when it is wanted sooner now
        Later,     // failed a moment ago: ask again after nextTry()
        Full,
        Gone,      // it never comes: there is no such file, or the pack's part is damaged
    };
    enum class Outcome { Ok, Failed, Gone };

    Answer ask(const Ask& a, Want want, int64_t nowMs) {
        if (auto r = mRunning.find(a); r != mRunning.end()) {
            r->second = std::min(r->second, want);   // should it fail, it is tried again for whoever wants it now
            return Answer::Already;
        }
        if (mGone.count(a)) return Answer::Gone;
        auto q = mWaiting.find(a);
        if (q != mWaiting.end()) {
            q->second.want = std::min(q->second.want, want);
            return Answer::Already;
        }
        auto f = mFailed.find(a);
        if (f != mFailed.end() && nowMs < f->second.againMs) {
            f->second.wanted = f->second.wanted || want != Want::Ahead;
            return Answer::Later;
        }
        if (want == Want::Ahead && mNoneAhead) return Answer::Full;
        if (a.kind == Ask::Kind::Bytes && mRanges >= kMaxRanges && (want == Want::Ahead || !dropOneAhead()))
            return Answer::Full;
        if (a.kind == Ask::Kind::Bytes) mRanges++;
        mWaiting[a] = Item{want, mNext++};
        return Answer::Queued;
    }

    // What to read next: one font to open, one part, or ranges of one file that lie near each other, in rising
    // order. Empty: nothing is wanted. It is being read until done().
    std::vector<Ask> take() {
        auto best = mWaiting.end();
        for (auto it = mWaiting.begin(); it != mWaiting.end(); ++it)
            if (best == mWaiting.end() ||
                std::tie(it->second.want, it->second.order) < std::tie(best->second.want, best->second.order))
                best = it;
        std::vector<Ask> out;
        if (best == mWaiting.end()) return out;
        auto first = best, last = best;
        if (best->first.kind == Ask::Kind::Bytes) {
            auto near = [&](const Ask& a) { return a.kind == Ask::Kind::Bytes && a.file == best->first.file; };
            uint64_t from = best->first.a, to = end(best->first);
            // Forwards first: a file is read that way.
            for (auto it = std::next(last); it != mWaiting.end() && near(it->first); ++it) {
                if (it->first.a > to + kGap || std::max(to, end(it->first)) - from > kReadAtMost) break;
                to = std::max(to, end(it->first));
                last = it;
            }
            while (first != mWaiting.begin()) {
                auto it = std::prev(first);
                if (!near(it->first) || end(it->first) + kGap < from || to - it->first.a > kReadAtMost) break;
                from = it->first.a;
                to = std::max(to, end(it->first));
                first = it;
            }
            mRanges -= (size_t)std::distance(first, last) + 1;
        }
        const auto stop = std::next(last);
        for (auto it = first; it != stop; it = mWaiting.erase(it)) {
            out.push_back(it->first);
            mRunning[it->first] = it->second.want;
        }
        return out;
    }

    // A read has ended.
    void done(const Ask& a, Outcome how, int64_t nowMs) {
        auto r = mRunning.find(a);
        const Want want = r == mRunning.end() ? Want::Ahead : r->second;
        if (r != mRunning.end()) mRunning.erase(r);
        if (how != Outcome::Failed) {
            mFailed.erase(a);
            if (how == Outcome::Gone) mGone.insert(a);
            return;
        }
        if (mFailed.size() >= kMaxRanges && !mFailed.count(a)) {
            for (auto it = mFailed.begin(); it != mFailed.end();)
                it = it->second.againMs <= nowMs ? mFailed.erase(it) : std::next(it);
            if (mFailed.size() >= kMaxRanges) mFailed.erase(mFailed.begin());
        }
        Failure& f = mFailed[a];
        const size_t last = std::size(kRetryMs) - 1;
        f.againMs = nowMs + kRetryMs[std::min((size_t)f.tries, last)];
        f.tries = std::min(f.tries + 1, (int)last);
        f.wanted = want != Want::Ahead;
    }

    // When a failed read may be tried again: a menu at rest draws a picture then, whose texts ask for what they
    // still lack. What no text has asked for since is not tried again, and wakes nothing. INT64_MAX: nothing.
    int64_t nextTry(int64_t nowMs) const {
        int64_t t = INT64_MAX;
        for (const auto& [a, f] : mFailed)
            if (f.wanted && f.againMs > nowMs) t = std::min(t, f.againMs);
        return t;
    }

    // Too much memory is held: nothing more is read ahead.
    void refuseAhead(bool refuse) { mNoneAhead = refuse; }
    bool idle() const { return mWaiting.empty(); }
    size_t waiting() const { return mWaiting.size(); }

 private:
    struct Item {
        Want want;
        uint64_t order;
    };
    struct Failure {
        int tries = 0;
        int64_t againMs = 0;
        bool wanted = false;   // by a text on the screen, or the menu's language, since it failed
    };
    static uint64_t end(const Ask& a) { return (uint64_t)a.a + a.b; }

    // The one asked for last goes: what was asked for first is likely to be nearer to the selection.
    bool dropOneAhead() {
        auto last = mWaiting.end();
        for (auto it = mWaiting.begin(); it != mWaiting.end(); ++it)
            if (it->second.want == Want::Ahead && it->first.kind == Ask::Kind::Bytes &&
                (last == mWaiting.end() || it->second.order > last->second.order))
                last = it;
        if (last == mWaiting.end()) return false;
        mWaiting.erase(last);
        mRanges--;
        return true;
    }

    std::map<Ask, Item> mWaiting;
    std::map<Ask, Want> mRunning;
    std::map<Ask, Failure> mFailed;
    std::set<Ask> mGone;   // files and parts, so a handful
    uint64_t mNext = 0;
    size_t mRanges = 0;   // of mWaiting, those of Kind::Bytes
    bool mNoneAhead = false;
};

// How long a text keeps its place empty while letters of it are being read. The key: the letter, as the menu's
// cache of drawn letters names it.
class FontHolds {
 public:
    static constexpr int64_t kHoldMs = 3000;

    // A text with this letter is about to be drawn. true: leave the text out, the letter may still come.
    // false: draw it with an empty space for the letter, which has been waited for long enough.
    bool hold(uint64_t key, int64_t nowMs) {
        const auto [it, fresh] = mSince.emplace(key, nowMs);
        (void)fresh;
        return it->second != kGivenUp && nowMs - it->second < kHoldMs;
    }
    // Its read has failed: nothing is gained by waiting on.
    void giveUp(uint64_t key) { mSince[key] = kGivenUp; }
    void arrived(uint64_t key) { mSince.erase(key); }
    void clear() { mSince.clear(); }

    // When a text that waits is to be drawn with what there is; a menu at rest wakes for it. INT64_MAX: never.
    int64_t nextDeadline(int64_t nowMs) const {
        int64_t t = INT64_MAX;
        for (const auto& [key, since] : mSince)
            if (since != kGivenUp && since + kHoldMs > nowMs) t = std::min(t, since + kHoldMs);
        return t;
    }
    size_t size() const { return mSince.size(); }

 private:
    static constexpr int64_t kGivenUp = INT64_MIN;
    std::unordered_map<uint64_t, int64_t> mSince;
};

// What the fonts beyond the Latin ones and the menu's own language may take, and what goes when they take more.
struct FontBudget {
    static constexpr size_t kLimit = 8 * 1000 * 1000;
    static constexpr size_t kNoneAhead = 16 * 1000 * 1000;   // FontQueue::refuseAhead from here on
    static constexpr int64_t kInUseMs = 60 * 1000;           // drawn from within this time: it stays

    // In the order they go.
    enum class What : uint8_t { Singles = 0, Emoji = 1, OtherPart = 2, Script = 3, CjkFace = 4 };
    struct Holding {
        What what;
        size_t bytes;
        int64_t usedMs;
    };

    // The numbers of what is to go, in that order.
    static std::vector<size_t> toLetGo(const std::vector<Holding>& held, int64_t nowMs, size_t limit = kLimit) {
        size_t total = 0;
        std::vector<size_t> order;
        for (size_t i = 0; i < held.size(); i++) {
            total += held[i].bytes;
            if (held[i].bytes > 0 && nowMs - held[i].usedMs >= kInUseMs) order.push_back(i);
        }
        std::stable_sort(order.begin(), order.end(), [&held](size_t a, size_t b) {
            return std::tie(held[a].what, held[a].usedMs) < std::tie(held[b].what, held[b].usedMs);
        });
        std::vector<size_t> go;
        for (const size_t i : order) {
            if (total <= limit) break;
            total -= held[i].bytes;
            go.push_back(i);
        }
        return go;
    }
};

}  // namespace nanofont
}  // namespace android
