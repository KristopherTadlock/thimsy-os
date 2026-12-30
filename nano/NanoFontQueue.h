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
// give the time in (host-tested). The code is Rust: rust/crates/nano-core/src/font_queue.rs. What is asked for each
// letter of each frame stays here (FontHolds).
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

#include "NanoFfiCall.h"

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
template <class W>
void wire(W& w, Ask& a) { w(a.kind, a.file, a.a, a.b); }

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

    FontQueue() : mSelf(nano_ffi_font_queue_new, nano_ffi_font_queue_free, nullptr, Rules()) {}

    Answer ask(const Ask& a, Want want, int64_t nowMs) {
        return mSelf.call<Answer>(nano_ffi_font_queue_ask, a, want, nowMs);
    }
    // What to read next: one font to open, one part, or ranges of one file that lie near each other, in rising
    // order. Empty: nothing is wanted. It is being read until done().
    std::vector<Ask> take() { return mSelf.call<std::vector<Ask>>(nano_ffi_font_queue_take); }
    // A read has ended.
    void done(const Ask& a, Outcome how, int64_t nowMs) { mSelf.call<void>(nano_ffi_font_queue_done, a, how, nowMs); }
    // When a failed read may be tried again: a menu at rest draws a picture then, whose texts ask for what they
    // still lack. What no text has asked for since is not tried again, and wakes nothing. INT64_MAX: nothing.
    int64_t nextTry(int64_t nowMs) const { return mSelf.call<int64_t>(nano_ffi_font_queue_next_try, nowMs); }
    // Too much memory is held: nothing more is read ahead.
    void refuseAhead(bool refuse) { mSelf.call<void>(nano_ffi_font_queue_refuse_ahead, refuse); }
    size_t waiting() const { return mSelf.call<size_t>(nano_ffi_font_queue_waiting); }
    bool idle() const { return waiting() == 0; }

 private:
    // The numbers above, for the Rust.
    struct Rules {
        size_t maxRanges = kMaxRanges;
        uint32_t gap = kGap, readAtMost = kReadAtMost;
        std::vector<int64_t> retryMs{std::begin(kRetryMs), std::end(kRetryMs)};
    };
    template <class W>
    friend void wire(W& w, Rules& r) { w(r.maxRanges, r.gap, r.readAtMost, r.retryMs); }

    nanoffi::Object mSelf;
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

    template <class W>
    friend void wire(W& w, Holding& h) { w(h.what, h.bytes, h.usedMs); }

    // The numbers of what is to go, in that order.
    static std::vector<size_t> toLetGo(const std::vector<Holding>& held, int64_t nowMs, size_t limit = kLimit) {
        return nanoffi::call<std::vector<size_t>>(nano_ffi_font_to_let_go, held, nowMs, limit, kInUseMs);
    }
};

}  // namespace nanofont
}  // namespace android
