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

// NanoAudioCore: the parts of NanoAudio that need neither a decoder nor an output: which formats are
// played, sound in another format than the output's, the sample ring, the position clock, the wait for a video's first picture, the gate that keeps
// the audio callback out while they change, the menu sounds' voices, and WAV files. Header only, host-tested
// (test/unit/NanoAudioCore_test.cpp).
#pragma once

#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

namespace nanoaudio {

// The formats an output is asked for. A damaged or made-up file can name any rate and channel count,
// and the ring's size comes from them.
constexpr int kMinRate = 1000;
constexpr int kMaxRate = 768000;
constexpr int kMaxChannels = 8;

inline bool formatOk(int rate, int channels) {
    return rate >= kMinRate && rate <= kMaxRate && channels >= 1 && channels <= kMaxChannels;
}

// Three seconds of a format that formatOk() takes.
inline size_t ringSamples(int rate, int channels) { return (size_t)rate * (size_t)channels * 3; }

// ---- samples ----

// A float sample as 16-bit. Inf and NaN are told by their bits: Nano is built with -ffast-math, where a
// comparison says nothing about them.
inline int16_t pcmFromFloat(float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof bits);
    if ((bits & 0x7F800000u) == 0x7F800000u) {
        if (bits & 0x007FFFFFu) return 0;
        return (bits >> 31) ? (int16_t)-32768 : (int16_t)32767;
    }
    if (v >= 1.0f) return 32767;
    if (v <= -32768.0f / 32767.0f) return -32768;
    return (int16_t)(v * 32767.0f);
}

// One little-endian sample of 16, 24 or 32 bits (32: whole numbers, or float) as 16-bit.
inline int16_t pcmFromBytes(const uint8_t* p, int bits, bool isFloat) {
    if (bits == 16) return (int16_t)(uint16_t)(p[0] | (p[1] << 8));
    if (bits == 24) return (int16_t)(uint16_t)(p[1] | (p[2] << 8));
    if (!isFloat) return (int16_t)(uint16_t)(p[2] | (p[3] << 8));
    const uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    float v;
    memcpy(&v, &u, sizeof v);
    return pcmFromFloat(v);
}

// ---- sound in another format than the output's ----

// Turns the samples of `pcm` from index `from` to its end from `in` channels into `out` (two or more), in
// place. Mono goes to both sides. More than two are mixed: centre and surrounds at -3 dB, the bass channel
// left out, and all of it lowered so that nothing clips, as liba52 and Linux's FFmpeg mix 5.1. An output of
// more than two then has the sound in its first two. The channels are in Android's order: left, right,
// centre, bass (from six channels on), the surrounds in pairs; one that is left over is behind the listener.
inline void toChannels(std::vector<int16_t>& pcm, size_t from, int in, int out) {
    if (in == out || in < 1 || in > kMaxChannels || out < 2 || out > kMaxChannels || from >= pcm.size()) return;
    const size_t frames = (pcm.size() - from) / (size_t)in;
    size_t now = (size_t)in;
    if (in > 2) {
        constexpr float kSide = 0.70710678f;
        const int first = in >= 6 ? 4 : 3;
        const int pairs = (in - first) / 2;
        const bool behind = (in - first) % 2 != 0;
        const float whole = 1.0f + kSide + (float)pairs * kSide + (behind ? 0.5f : 0.0f);
        const int front = (int)(32768.0f / whole), side = (int)(32768.0f * kSide / whole);   // together 32768 at most
        const int half = (int)(16384.0f / whole);
        for (size_t f = 0; f < frames; f++) {
            const int16_t* s = &pcm[from + f * (size_t)in];
            int l = s[0] * front + s[2] * side, r = s[1] * front + s[2] * side;
            for (int p = 0; p < pairs; p++) {
                l += s[first + 2 * p] * side;
                r += s[first + 2 * p + 1] * side;
            }
            if (behind) {
                l += s[in - 1] * half;
                r += s[in - 1] * half;
            }
            pcm[from + f * 2] = (int16_t)((l + 16384) >> 15);
            pcm[from + f * 2 + 1] = (int16_t)((r + 16384) >> 15);
        }
        now = 2;
    }
    const size_t want = (size_t)out;
    pcm.resize(from + frames * want);
    if (now == want) return;
    for (size_t f = frames; f-- > 0;) {   // from the end: a frame only gets longer
        const int16_t l = pcm[from + f * now], r = pcm[from + f * now + now - 1];
        for (size_t c = 2; c < want; c++) pcm[from + f * want + c] = 0;
        pcm[from + f * want] = l;
        pcm[from + f * want + 1] = r;
    }
}

// Sound at another rate, in pieces: each goes on where the last one ended, so no time is lost or won over
// hours. New samples lie on straight lines between the old ones.
class RateChange {
 public:
    // `out` becomes the interleaved samples of `in` (`channels` of them), which are at `from` Hz, at `to` Hz.
    void convert(const std::vector<int16_t>& in, int channels, int from, int to, std::vector<int16_t>& out) {
        out.clear();
        if (!formatOk(from, channels) || !formatOk(to, channels)) return;
        const size_t ch = (size_t)channels, frames = in.size() / ch;
        if (frames == 0) return;
        if (from != mFrom || to != mTo || channels != mChannels) {
            mFrom = from;
            mTo = to;
            mChannels = channels;
            mAt = to;   // the first one there is
        }
        const int64_t end = (int64_t)frames * to;
        const size_t count = mAt < end ? (size_t)((end - mAt + from - 1) / from) : 0;
        out.resize(count * ch);
        for (size_t k = 0; k < count; k++, mAt += from) {
            const size_t i = (size_t)(mAt / to);
            const int64_t part = mAt % to;
            const int16_t* a = i == 0 ? mLast : &in[(i - 1) * ch];
            const int16_t* b = &in[i * ch];
            for (size_t c = 0; c < ch; c++) out[k * ch + c] = (int16_t)(a[c] + (b[c] - a[c]) * part / to);
        }
        mAt -= end;
        for (size_t c = 0; c < ch; c++) mLast[c] = in[(frames - 1) * ch + c];
    }

 private:
    int mFrom = 0, mTo = 0, mChannels = 0;
    int64_t mAt = 0;                     // the next new frame, in 1/mTo of an old one, behind mLast
    int16_t mLast[kMaxChannels] = {};    // the last piece's last frame
};

// ---- the audio callback's gate ----

// The callback reads the ring and the clock without a lock, and a paused stream may still be
// inside its last callback (AAudio's requestPause only asks). So whoever changes them holds this gate:
// once Hold exists no callback is inside, and one that comes meanwhile is turned away and plays silence.
// The menu's clips need no Hold: setClip closes the old clip's stream first, which waits for its callback.
// The callback never waits; a Hold waits for one callback at most, so well under a millisecond.
class CallbackGate {
 public:
    bool enter() {
        mInside.fetch_add(1);
        if (mHeld.load() == 0) return true;
        mInside.fetch_sub(1);
        return false;
    }
    void leave() { mInside.fetch_sub(1); }

    class Hold {
     public:
        explicit Hold(CallbackGate& gate) : mGate(gate) {
            mGate.mHeld.fetch_add(1);
            while (mGate.mInside.load() != 0) std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        ~Hold() { mGate.mHeld.fetch_sub(1); }
        Hold(const Hold&) = delete;
        Hold& operator=(const Hold&) = delete;

     private:
        CallbackGate& mGate;
    };

 private:
    std::atomic<int> mHeld{0};
    std::atomic<int> mInside{0};
};

// ---- the sample ring ----

// One writer (a decoder) and one reader (the callback). reserve(), clear() and release() are for when
// neither runs.
class PcmRing {
 public:
    // At least this many samples; what was stored goes when it grows.
    void reserve(size_t samples) {
        if (mBuf.size() >= samples) return;
        clear();
        mBuf.assign(samples, 0);
    }
    void clear() {
        mHead.store(0);
        mTail.store(0);
    }
    void release() {
        clear();
        std::vector<int16_t>().swap(mBuf);
    }

    size_t capacity() const { return mBuf.size(); }
    size_t readable() const {
        const size_t tail = mTail.load(std::memory_order_acquire);   // first: the head is never behind it
        return mHead.load(std::memory_order_acquire) - tail;
    }

    // Stores what fits of `n` samples and returns how many that was.
    size_t write(const int16_t* s, size_t n) {
        const size_t cap = mBuf.size();
        const size_t head = mHead.load(std::memory_order_relaxed);
        const size_t used = head - mTail.load(std::memory_order_acquire);
        if (used >= cap) return 0;
        const size_t count = std::min(n, cap - used);
        if (count == 0) return 0;
        const size_t at = head % cap;
        const size_t first = std::min(count, cap - at);
        memcpy(&mBuf[at], s, first * sizeof(int16_t));
        if (count > first) memcpy(&mBuf[0], s + first, (count - first) * sizeof(int16_t));
        mHead.store(head + count, std::memory_order_release);
        return count;
    }

    // Takes `n` samples (at most readable()) into `dst`, times `vol` (0 to 1).
    void read(int16_t* dst, size_t n, float vol) {
        if (n == 0) return;
        const size_t cap = mBuf.size();
        const size_t tail = mTail.load(std::memory_order_relaxed);
        size_t at = tail % cap;
        for (size_t i = 0; i < n; i++) {
            const int v = (int)((float)mBuf[at] * vol);
            dst[i] = (int16_t)std::min(32767, std::max(-32768, v));
            if (++at >= cap) at = 0;
        }
        mTail.store(tail + n, std::memory_order_release);
    }
    // Drops `n` samples (at most readable()).
    void skip(size_t n) { mTail.store(mTail.load(std::memory_order_relaxed) + n, std::memory_order_release); }

 private:
    std::vector<int16_t> mBuf;
    std::atomic<size_t> mHead{0};   // samples written since clear()
    std::atomic<size_t> mTail{0};   // samples read since clear()
};

// ---- the position ----

// Where playback is: the place of the last seek plus the frames played since. The place is kept in
// seconds, so a new output rate leaves the position alone. add() is the callback's; the rest is for when
// no callback counts.
class PlayClock {
 public:
    void reset(double sec) {
        mFrames.store(0);
        mBaseSec.store(sec);
    }
    // 0: no output, and nothing is counted.
    void setRate(int rate) {
        if (rate == mRate.load()) return;
        reset(seconds());
        mRate.store(rate);
    }
    int rate() const { return mRate.load(std::memory_order_relaxed); }
    void add(int64_t frames) { mFrames.fetch_add(frames, std::memory_order_relaxed); }
    double seconds() const {
        const int r = mRate.load();
        return mBaseSec.load() + (r > 0 ? (double)mFrames.load() / (double)r : 0.0);
    }

 private:
    std::atomic<double> mBaseSec{0.0};
    std::atomic<int64_t> mFrames{0};
    std::atomic<int> mRate{0};
};

// ---- the wait for a video's first picture ----

// A video's sound is silent until its first picture. It waits in the ring, so both start at the same place;
// where the pictures can only come after sound that has no room any more, drain() lets some of it go. What
// went is counted: the sound that plays first lies that much later in the title, and its clock must say so.
class Preroll {
 public:
    void mute() {
        mDrain.store(false);
        mMuted.store(true);
    }
    void unmute() { mMuted.store(false); }
    // Once: what the callback would play next goes. Sound that goes after its picture is on the way would be
    // missing behind it.
    void drain() { mDrain.store(true); }
    bool muted() const { return mMuted.load(std::memory_order_relaxed); }

    // The callback's, while muted: `samples` would have been played (whole frames of `channels`, at most
    // readable()).
    void pass(PcmRing& ring, size_t samples, int channels) {
        if (channels <= 0 || !mDrain.exchange(false)) return;
        ring.skip(samples);
        mGone.fetch_add((int64_t)(samples / (size_t)channels), std::memory_order_relaxed);
    }

    // Ends the wait. SOUND: the time of the first sound there was; PICTURE: of the first picture. Sound from
    // before the picture is not played, whether it is in the ring already or still to come: a recording can
    // start seconds before its first key picture. Returns the time of the first sound that is heard. For when
    // no callback counts, as forget().
    double arm(double sound, double picture, int rate) {
        const int64_t gone = mGone.exchange(0);
        int64_t early = 0;
        if (rate > 0) {
            sound += (double)gone / (double)rate;
            if (picture > sound) early = (int64_t)((picture - sound) * (double)rate);
            sound += (double)early / (double)rate;
        }
        mEarly.store(early);
        mMuted.store(false);
        return sound;
    }
    void forget() {
        mGone.store(0);
        mEarly.store(0);
    }

    // The callback's, once armed: takes the sound from before the picture out of the ring. False while there
    // is more of it to come; nothing may be played then.
    bool skipEarly(PcmRing& ring, int channels) {
        const int64_t early = mEarly.load(std::memory_order_relaxed);
        if (early <= 0 || channels <= 0) return true;
        const int64_t frames = std::min(early, (int64_t)(ring.readable() / (size_t)channels));
        ring.skip((size_t)frames * (size_t)channels);
        mEarly.store(early - frames, std::memory_order_relaxed);
        return frames == early;
    }

 private:
    std::atomic<bool> mMuted{false};
    std::atomic<bool> mDrain{false};
    std::atomic<int64_t> mGone{0};    // frames that went during the wait
    std::atomic<int64_t> mEarly{0};   // frames still to go before the first that is heard
};

// ---- the menu sounds' voices ----

// Up to kVoices plays of one stereo clip at once. start() may come from any thread at any time.
class SfxVoices {
 public:
    static constexpr int kVoices = 8;

    SfxVoices() { stopAll(); }

    // One more play of the clip from its start; nothing when all voices are busy.
    void start() {
        for (std::atomic<int>& pos : mPos) {
            int off = kOff;
            if (pos.compare_exchange_strong(off, 0)) return;
        }
    }
    void stopAll() {
        for (std::atomic<int>& pos : mPos) pos.store(kOff);
    }
    bool active() const {
        for (const std::atomic<int>& pos : mPos)
            if (pos.load() != kOff) return true;
        return false;
    }

    // Writes `frames` stereo frames of what plays (silence when nothing does) from the clip's `len`
    // samples. True when a voice sounded.
    bool mix(int16_t* out, int frames, const int16_t* pcm, size_t len) {
        bool any = false;
        for (int i = 0; i < frames; i++) {
            int l = 0, r = 0;
            for (std::atomic<int>& pos : mPos) {
                const int p = pos.load(std::memory_order_relaxed);
                if (p == kOff) continue;
                if ((size_t)p + 1 < len) {
                    l += pcm[p];
                    r += pcm[p + 1];
                    pos.store(p + 2, std::memory_order_relaxed);
                    any = true;
                } else {
                    pos.store(kOff, std::memory_order_relaxed);
                }
            }
            out[i * 2] = (int16_t)std::min(32767, std::max(-32768, l));
            out[i * 2 + 1] = (int16_t)std::min(32767, std::max(-32768, r));
        }
        return any;
    }

 private:
    static constexpr int kOff = -1;
    // The next sample of each voice, or kOff. One value: a voice that is on always has its place.
    std::atomic<int> mPos[kVoices];
};

// ---- WAV files ----

// What is read of a WAV file at most: over 40 s of 48 kHz stereo float, and a menu sound is short.
constexpr size_t kMaxWavBytes = 16u * 1024 * 1024;

struct WavClip {
    int rate = 0;
    int channels = 0;           // the file's
    std::vector<int16_t> pcm;   // stereo, interleaved
};

// A WAV file's bytes (possibly cut short) as a stereo clip, times `gain` (0 to 1): whole numbers of 16,
// 24 or 32 bits and 32-bit float. Mono goes to both sides; of more than two channels the first two are
// kept. The data chunk may claim more than there is: a writer that could not go back leaves 0xFFFFFFFF.
inline bool wavToStereo(const uint8_t* d, size_t n, float gain, WavClip& out) {
    auto le16 = [d](size_t at) { return (int)d[at] | ((int)d[at + 1] << 8); };
    auto le32 = [d](size_t at) {
        return (uint32_t)d[at] | ((uint32_t)d[at + 1] << 8) | ((uint32_t)d[at + 2] << 16) | ((uint32_t)d[at + 3] << 24);
    };
    if (n < 12 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "WAVE", 4) != 0) return false;
    int tag = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    size_t data = 0, dataLen = 0;
    for (size_t pos = 12; n - pos >= 8;) {
        const uint32_t size = le32(pos + 4);
        const size_t body = pos + 8, left = n - body;
        if (memcmp(d + pos, "fmt ", 4) == 0) {
            if (size < 16 || left < 16) return false;
            tag = le16(body);
            channels = le16(body + 2);
            rate = le32(body + 4);
            bits = le16(body + 14);
            if (tag == 0xFFFE && size >= 26 && left >= 26) tag = le16(body + 24);   // extensible: the real one
        } else if (memcmp(d + pos, "data", 4) == 0) {
            data = body;
            dataLen = std::min((size_t)size, left);
            break;
        }
        const uint64_t step = (uint64_t)size + (size & 1);   // chunks start on even places
        if (step >= left) break;
        pos = body + (size_t)step;
    }
    const bool isFloat = tag == 3 && bits == 32;
    if (!isFloat && !(tag == 1 && (bits == 16 || bits == 24 || bits == 32))) return false;
    if (rate > (uint32_t)kMaxRate || !formatOk((int)rate, channels)) return false;
    const size_t sample = (size_t)bits / 8, frame = sample * (size_t)channels, frames = dataLen / frame;
    if (frames == 0) return false;
    const int g = std::min(32768, std::max(0, (int)(gain * 32768.0f + 0.5f)));
    out.rate = (int)rate;
    out.channels = channels;
    out.pcm.resize(frames * 2);
    for (size_t i = 0; i < frames; i++) {
        const uint8_t* p = d + data + i * frame;
        const int l = pcmFromBytes(p, bits, isFloat);
        const int r = channels > 1 ? pcmFromBytes(p + sample, bits, isFloat) : l;
        out.pcm[i * 2] = (int16_t)((l * g) >> 15);
        out.pcm[i * 2 + 1] = (int16_t)((r * g) >> 15);
    }
    return true;
}

}  // namespace nanoaudio
