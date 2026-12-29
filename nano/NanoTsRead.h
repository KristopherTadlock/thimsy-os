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

// NanoTsRead: how a broadcast recording or a live channel (MPEG-TS) is read. Plain C++ without a decoder
// or a player, so the host tests build it (test/unit/NanoTsRead_test.cpp). NanoTsDemux plays with it;
// NanoDvbSub shares the packets, the tables' sections and the clock's arithmetic, NanoTsDescramble the
// packets and the tables.
//
// The bytes come from outside: no length in them is believed before it is checked against what is there.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace nanots {

constexpr int kPacket = 188;
constexpr int64_t kSecond = 90000;                  // the clock's ticks
constexpr int64_t kPtsWrap = int64_t(1) << 33;      // a time has 33 bits: it starts again after 26.5 hours

// ---- packets ----

struct TsPacket {
    int pid = 0;
    bool start = false;               // a section or PES begins in it
    int cc = 0;                       // continuity counter
    const uint8_t* payload = nullptr;
    int len = 0;                      // 1 to 184
};

// The packet at `p` (188 bytes). False when it is out of step, was received with errors, or carries nothing.
inline bool readPacket(const uint8_t* p, TsPacket& out) {
    if (p[0] != 0x47 || (p[1] & 0x80)) return false;
    const int afc = (p[3] >> 4) & 0x03;
    if (!(afc & 0x01)) return false;
    const int off = afc == 0x03 ? 5 + p[4] : 4;     // p[4] may say up to 255
    if (off >= kPacket) return false;
    out.pid = ((p[1] & 0x1f) << 8) | p[2];
    out.start = (p[1] & 0x40) != 0;
    out.cc = p[3] & 0x0f;
    out.payload = p + off;
    out.len = kPacket - off;
    return true;
}

// The program clock (PCR, 90 kHz) in the packet at `p` when it is on `pid`, or -1.
inline int64_t packetPcr(const uint8_t* p, int pid) {
    if (p[0] != 0x47 || (p[1] & 0x80) || (((p[1] & 0x1f) << 8) | p[2]) != pid) return -1;
    if (!(p[3] & 0x20) || p[4] < 7 || !(p[5] & 0x10)) return -1;
    return ((int64_t)p[6] << 25) | ((int64_t)p[7] << 17) | ((int64_t)p[8] << 9) | ((int64_t)p[9] << 1) | (p[10] >> 7);
}

// ---- times ----

// a - b for two times less than 13 hours apart, whichever side of the counter's wrap each is on.
inline int64_t ptsDiff(int64_t a, int64_t b) {
    const int64_t d = (a - b) & (kPtsWrap - 1);
    return d >= kPtsWrap / 2 ? d - kPtsWrap : d;
}

inline int64_t apart(int64_t a, int64_t b) {
    const int64_t d = ptsDiff(a, b);
    return d < 0 ? -d : d;
}

// The PTS (90 kHz) of the PES that begins at `pes`; false when it is not one or has none.
inline bool pesPts(const uint8_t* pes, size_t len, int64_t& pts) {
    if (len < 14 || pes[0] != 0x00 || pes[1] != 0x00 || pes[2] != 0x01) return false;
    if ((pes[6] & 0xc0) != 0x80 || !(pes[7] & 0x80) || pes[8] < 5) return false;
    const uint8_t* p = pes + 9;
    pts = ((int64_t)(p[0] & 0x0e) << 29) | ((int64_t)p[1] << 22) | ((int64_t)(p[2] & 0xfe) << 14) |
          ((int64_t)p[3] << 7) | (int64_t)(p[4] >> 1);
    return true;
}

// What a PES carries, behind its header. False when it is not one.
inline bool pesPayload(const uint8_t* pes, size_t len, const uint8_t** es, size_t* esLen) {
    if (len < 9 || pes[0] != 0 || pes[1] != 0 || pes[2] != 1) return false;
    const size_t off = 9 + (size_t)pes[8];
    if (off > len) return false;
    *es = pes + off;
    *esLen = len - off;
    return true;
}

// The player's time of each picture and of each piece of sound, in ticks from the first picture, whatever
// the broadcast's clock does. The clock starts anywhere, starts again every 26.5 hours, and jumps where a
// recording was cut, where the reception failed, and where a channel puts in an advertisement.
//
// A jump is not played as waiting: the time goes on. Picture and sound jump one after the other, as the
// picture is sent ahead of its sound; the second one follows the first, so they stay together. A stream
// that was only away for a while comes back at the other one's time.
class TsClock {
public:
    enum Stream { kVideo = 0, kAudio = 1 };

    // `zero`: the first picture's PTS, or -1 when it is not known (the first time asked for is 0 then).
    void start(int64_t zero) {
        *this = TsClock();
        mZero = zero;
    }

    // Reading goes on somewhere else, at about `ticks`.
    void seek(int64_t ticks) {
        mSeen[0] = mSeen[1] = Seen();
        mAim = ticks;
    }

    int64_t at(Stream which, int64_t pts) {
        Seen& me = mSeen[which];
        const Seen& other = mSeen[1 - which];
        int64_t t;
        if (me.on && apart(pts, me.pts) < kJump) {
            t = me.t + ptsDiff(pts, me.pts);
        } else if (other.on && apart(pts, other.pts) <= kTogether) {
            t = other.t + ptsDiff(pts, other.pts);
        } else if (me.on) {
            t = me.t + kPicture;
        } else if (other.on) {
            t = other.t;
        } else {
            if (mZero < 0) mZero = pts;
            t = ptsDiff(pts, mZero);
            // Behind a jump the broadcast's time says nothing of the place in the file.
            if (t - mAim > kFar || mAim - t > kFar) t = mAim;
        }
        me.on = true;
        me.pts = pts;
        me.t = t;
        return t;
    }

    // The time of a picture that came without one.
    int64_t next(Stream which) {
        Seen& me = mSeen[which];
        if (!me.on) return mAim;
        me.t += kPicture;
        me.pts = (me.pts + kPicture) & (kPtsWrap - 1);
        return me.t;
    }

private:
    static constexpr int64_t kPicture = 3003;              // 1/29.97 s
    static constexpr int64_t kJump = kSecond * 3 / 2;      // pictures come out of order, but by less than this
    static constexpr int64_t kTogether = 2 * kSecond;      // the picture is sent up to about a second ahead
    static constexpr int64_t kFar = 30 * kSecond;

    struct Seen {
        bool on = false;
        int64_t pts = 0, t = 0;
    };
    Seen mSeen[2];
    int64_t mZero = -1;
    int64_t mAim = 0;
};

// Whether the sound still is where the clock says. The player's clock is the sound it has played, so sound
// that is missing in the recording puts everything behind it out of step with the picture, for good.
class TsSoundLine {
public:
    enum class Do {
        Play,
        Skip,       // it was heard already
        Fill,       // silence() is missing before it
        Move,       // the sound was away for long: the player's clock is set to this piece's time
    };

    void forget() { *this = TsSoundLine(); }
    void startAt(int64_t t) {
        mOn = true;
        mFrom = t;
        mFrames = 0;
    }

    // For the piece that starts at `t`. `held`: the end of the last piece's last frame is in it.
    Do next(int64_t t, bool held) {
        if (!mOn || mRate == 0) startAt(t);                // nothing was decoded yet
        mMissing = t - end() - (held ? kFrame : 0);
        if (mMissing < -kSlack) return Do::Skip;
        if (mMissing <= kSlack) return Do::Play;
        return mMissing <= kAway ? Do::Fill : Do::Move;
    }
    // In sample frames.
    int64_t silence() const { return mMissing * mRate / kSecond; }
    int rate() const { return mRate; }

    void played(int64_t frames, int rate) {
        if (rate > 0 && rate != mRate) {
            mFrom = end();
            mFrames = 0;
            mRate = rate;
        }
        mFrames += frames;
    }

private:
    static constexpr int64_t kFrame = 2880;                // AC-3: 1536 samples at 48 kHz
    static constexpr int64_t kSlack = kSecond / 10;
    static constexpr int64_t kAway = 8 * kSecond;          // less than the pictures that wait meanwhile

    // Counted from the start, as a frame at 44.1 kHz is no whole number of ticks.
    int64_t end() const { return mRate > 0 ? mFrom + mFrames * kSecond / mRate : mFrom; }

    bool mOn = false;
    int64_t mFrom = 0, mFrames = 0, mMissing = 0;
    int mRate = 0;
};

// ---- a stream's pieces ----

// Puts the packets of one stream together to its PES: a picture, or some frames of sound.
class TsPes {
public:
    // Calls whole(cut) for the PES that ends before this packet. With `cutAtGap` a missing packet ends it
    // too, and cut is true then; what follows is left out up to the next PES. One of more than `cap` bytes
    // is no PES: it is left out.
    template <typename Fn>
    void feed(const TsPacket& p, size_t cap, bool cutAtGap, Fn&& whole) {
        if (mCc >= 0) {
            if (p.cc == mCc && repeats(p)) return;         // a packet may be sent twice
            if (cutAtGap && p.cc != ((mCc + 1) & 0x0f)) end(true, whole);
        }
        mCc = p.cc;
        if (p.start) {
            end(false, whole);
            mStarted = true;
        }
        if (!mStarted) return;
        if (mBuf.size() + (size_t)p.len > cap) {
            clear();
            return;
        }
        mBuf.insert(mBuf.end(), p.payload, p.payload + p.len);
    }

    template <typename Fn>
    void end(bool cut, Fn&& whole) {
        if (mStarted && !mBuf.empty()) whole(cut);
        clear();
    }

    const std::vector<uint8_t>& bytes() const { return mBuf; }

    // Reading goes on somewhere else.
    void reset() {
        clear();
        mCc = -1;
    }
    void free() {
        reset();
        std::vector<uint8_t>().swap(mBuf);
    }

private:
    void clear() {
        mBuf.clear();
        mStarted = false;
    }
    bool repeats(const TsPacket& p) const {
        const size_t n = (size_t)p.len;
        return mStarted && mBuf.size() >= n && memcmp(mBuf.data() + mBuf.size() - n, p.payload, n) == 0;
    }

    std::vector<uint8_t> mBuf;
    bool mStarted = false;
    int mCc = -1;
};

// ---- the tables: which streams there are ----

// Section reassembler for PSI (PAT/PMT). Collects payload across TS packets
// using payload_unit_start_indicator and the pointer_field.
struct SectionAssembler {
    std::vector<uint8_t> buf;
    int expectLen = -1;  // total section length (incl. header) or -1

    // Feed a TS payload. Returns a complete section in 'section' if one is ready.
    bool feed(const uint8_t* payload, int len, bool pusi, std::vector<uint8_t>& section) {
        const uint8_t* p = payload;
        int remaining = len;
        if (pusi) {
            if (remaining < 1) return false;
            int ptr = p[0];
            p += 1; remaining -= 1;
            if (ptr > remaining) ptr = remaining;
            // Bytes before the pointer belong to a previous section; ignore for
            // simplicity (PAT/PMT here start fresh at the pointer).
            p += ptr; remaining -= ptr;
            buf.clear();
            expectLen = -1;
        }
        if (buf.empty() && !pusi) return false;  // waiting for a start
        buf.insert(buf.end(), p, p + remaining);
        if (expectLen < 0 && buf.size() >= 3) {
            int sectionLen = ((buf[1] & 0x0f) << 8) | buf[2];
            expectLen = sectionLen + 3;  // 3-byte prefix before section_length field count
        }
        if (expectLen > 0 && (int)buf.size() >= expectLen) {
            section.assign(buf.begin(), buf.begin() + expectLen);
            buf.clear();
            expectLen = -1;
            return true;
        }
        return false;
    }
};

inline uint32_t sectionCrc(const uint8_t* s, size_t n) {
    uint32_t crc = 0xffffffffu;
    for (size_t k = 0; k < n; k++) {
        crc ^= (uint32_t)s[k] << 24;
        for (int i = 0; i < 8; i++) crc = (crc << 1) ^ ((crc & 0x80000000u) ? 0x04c11db7u : 0u);
    }
    return crc;
}

// Whether a section arrived whole: the CRC over all of it, its own CRC included, is 0.
inline bool sectionIntact(const std::vector<uint8_t>& s) { return sectionCrc(s.data(), s.size()) == 0; }

// The PMT PIDs a PAT section lists, in its order.
inline std::vector<int> patPrograms(const std::vector<uint8_t>& s) {
    std::vector<int> pids;
    if (s.size() < 8 || s[0] != 0x00 || !(s[5] & 0x01)) return pids;   // table_id, current_next
    const int end = std::min(3 + (((s[1] & 0x0f) << 8) | s[2]) - 4, (int)s.size());   // without the CRC
    for (int i = 8; i + 4 <= end; i += 4) {
        const int number = (s[(size_t)i] << 8) | s[(size_t)i + 1];
        if (number != 0) pids.push_back(((s[(size_t)i + 2] & 0x1f) << 8) | s[(size_t)i + 3]);   // 0: the network's
    }
    return pids;
}

struct TsStream {
    int pid = -1;
    int type = 0;          // as in the PMT; AC-3 is 0x81 however the PMT says it
    std::string lang;      // "eng", or empty
};

struct TsProgram {
    int number = -1;
    int pcrPid = -1;
    TsStream video;                  // the first one
    std::vector<TsStream> audio;     // AC-3 and AAC: what NanoTsDemux decodes
};

// Parse a PMT section. False when it is none or names nothing to play.
inline bool parseProgram(const std::vector<uint8_t>& s, TsProgram& out) {
    if (s.size() < 12 || s[0] != 0x02 || !(s[5] & 0x01)) return false;   // table_id, current_next
    const uint8_t* p = s.data();
    const int end = std::min(3 + (((p[1] & 0x0f) << 8) | p[2]) - 4, (int)s.size());   // without the CRC
    out = TsProgram();
    out.number = (p[3] << 8) | p[4];
    out.pcrPid = ((p[8] & 0x1f) << 8) | p[9];
    int i = 12 + (((p[10] & 0x0f) << 8) | p[11]);
    while (i + 5 <= end) {
        TsStream st;
        st.type = p[i];
        st.pid = ((p[i + 1] & 0x1f) << 8) | p[i + 2];
        const int descEnd = i + 5 + (((p[i + 3] & 0x0f) << 8) | p[i + 4]);
        if (descEnd > end) break;
        bool ac3 = st.type == 0x81;                                      // ATSC
        for (int d = i + 5; d + 2 <= descEnd; d += 2 + p[d + 1]) {
            const int tag = p[d], len = p[d + 1];
            if (d + 2 + len > descEnd) break;
            if (tag == 0x0a && len >= 3) {                               // ISO_639_language
                bool letters = true;
                for (int k = 0; k < 3; k++) {
                    const int c = p[d + 2 + k] | 0x20;
                    if (c < 'a' || c > 'z') letters = false;
                }
                if (letters) st.lang.assign((const char*)p + d + 2, 3);
            }
            if (tag == 0x6a || tag == 0x7a) ac3 = true;                  // DVB: AC-3, E-AC-3
        }
        i = descEnd;
        if (st.type == 0x01 || st.type == 0x02 || st.type == 0x1b || st.type == 0x24) {
            if (out.video.pid < 0) out.video = st;
        } else if (ac3 || st.type == 0x0f) {
            if (ac3) st.type = 0x81;
            bool listed = false;
            for (const TsStream& a : out.audio) listed = listed || a.pid == st.pid;
            if (!listed) out.audio.push_back(st);
        }
    }
    return out.video.pid >= 0 || !out.audio.empty();
}

// Follows the tables through a stream.
class TsTables {
public:
    // `which`: the program to take, in the PAT's order.
    void start(size_t which) {
        *this = TsTables();
        mWhich = which;
    }

    // True when the program names its streams for the first time, or other ones than before. `checked`: a
    // table with a wrong CRC is left out. While a recording plays, a damaged one must not change anything;
    // at its start there may be no better one.
    bool feed(const TsPacket& p, bool checked) {
        if (p.pid == 0) {
            if (mPatParts.feed(p.payload, p.len, p.start, mSection)) readPat(checked);
            return false;
        }
        if (p.pid != mPmtPid || !mPmtParts.feed(p.payload, p.len, p.start, mSection)) return false;
        if (mSection == mPmt || (checked && !sectionIntact(mSection))) return false;
        TsProgram now;
        if (!parseProgram(mSection, now)) return false;
        if (mNumber >= 0 && now.number != mNumber) return false;         // two programs' tables on one PID
        mNumber = now.number;
        mPmt = mSection;
        mProgram = now;
        mKnown = true;
        return true;
    }

    bool known() const { return mKnown; }
    const TsProgram& program() const { return mProgram; }
    int pmtPid() const { return mPmtPid; }
    size_t programs() const { return mPrograms; }

private:
    void readPat(bool checked) {
        if (mSection == mPat || mSection.size() < 8 || mSection[6] != 0) return;   // a long PAT's first part
        if (checked && !sectionIntact(mSection)) return;
        const std::vector<int> pids = patPrograms(mSection);
        if (pids.empty()) return;
        mPat = mSection;
        mPrograms = pids.size();
        mNumber = -1;
        if (std::find(pids.begin(), pids.end(), mPmtPid) != pids.end()) return;
        mPmtPid = pids[std::min(mWhich, pids.size() - 1)];
        mPmtParts = SectionAssembler();
        mPmt.clear();
    }

    size_t mWhich = 0, mPrograms = 0;
    int mPmtPid = -1, mNumber = -1;
    bool mKnown = false;
    SectionAssembler mPatParts, mPmtParts;
    std::vector<uint8_t> mSection, mPat, mPmt;
    TsProgram mProgram;
};

// The player's tracks keep their number and language while the program changes under them: each goes on with
// its own PID and language, else with the stream of its language, else with its PID, else with one that is
// left, else with the first.
inline void followTracks(std::vector<TsStream>& tracks, const TsProgram& now) {
    if (now.audio.empty()) return;
    std::vector<const TsStream*> to(tracks.size(), nullptr);
    std::vector<bool> taken(now.audio.size(), false);
    for (int rule = 0; rule < 4; rule++) {
        for (size_t t = 0; t < tracks.size(); t++) {
            for (size_t a = 0; a < now.audio.size() && !to[t]; a++) {
                const TsStream& s = now.audio[a];
                const bool pid = s.pid == tracks[t].pid, lang = s.lang == tracks[t].lang;
                const bool fits = rule == 0 ? pid && lang : rule == 1 ? lang && !s.lang.empty() : rule == 2 ? pid : true;
                if (taken[a] || !fits) continue;
                to[t] = &s;
                taken[a] = true;
            }
        }
    }
    for (size_t t = 0; t < tracks.size(); t++) {
        const TsStream& s = to[t] ? *to[t] : now.audio[0];
        tracks[t].pid = s.pid;
        tracks[t].type = s.type;
    }
}

// ---- a clear recording whose table says it is protected ----
//
// A tuner or a set-top box takes a channel's protection off and often leaves the CA descriptors in the
// program's table (PMT). Android's extractor then takes the streams for scrambled ones and nothing plays, so
// it is given the file with those descriptors gone. The pictures and the sound are never changed, and a
// recording that really is scrambled is left as it is.

constexpr int kLeastPmt = 16;                       // a PMT section without a stream

inline int length12(const uint8_t* p) { return ((p[0] & 0x0f) << 8) | p[1]; }
inline int pidAt(const uint8_t* p) { return ((p[0] & 0x1f) << 8) | p[1]; }

// Calls fn(at, end) for each stream a PMT section of `size` bytes (its CRC included) lists.
template <typename Fn>
void eachStream(const uint8_t* s, int size, Fn&& fn) {
    const int last = size - 4;
    int at = 12 + length12(s + 10);
    while (at + 5 <= last) {
        const int end = at + 5 + length12(s + at + 3);
        if (end > last) return;
        fn(at, end);
        at = end;
    }
}

// Calls fn(at, len, lengthAt) for each CA descriptor in it, in their order: `lengthAt` is where the length
// of the list it stands in is written.
template <typename Fn>
void eachCa(const uint8_t* s, int size, Fn&& fn) {
    const auto list = [&](int from, int end, int lengthAt) {
        for (int d = from; d + 2 <= end;) {
            const int len = std::min(2 + (int)s[d + 1], end - d);
            if (s[d] == 0x09) fn(d, len, lengthAt);
            d += len;
        }
    };
    const int streams = 12 + length12(s + 10);
    if (streams > size - 4) return;
    list(12, streams, 10);
    eachStream(s, size, [&](int at, int end) { list(at + 5, end, at + 3); });
}

inline void putCrc(uint8_t* s, size_t size) {
    const uint32_t crc = sectionCrc(s, size - 4);
    for (size_t i = 0; i < 4; i++) s[size - 4 + i] = (uint8_t)(crc >> (24 - 8 * i));
}

// The PMT section without its CA descriptors, or nothing when it has none.
inline std::vector<uint8_t> withoutCa(const std::vector<uint8_t>& table) {
    struct Cut { int at, len, lengthAt; };
    std::vector<Cut> cuts;
    eachCa(table.data(), (int)table.size(),
           [&](int at, int len, int lengthAt) { cuts.push_back({at, len, lengthAt}); });
    if (cuts.empty()) return {};
    std::vector<uint8_t> out = table;
    const auto shorten = [&](int lengthAt, int by) {
        uint8_t* const p = out.data() + lengthAt;
        const int len = length12(p) - by;
        p[0] = (uint8_t)((p[0] & 0xf0) | (len >> 8));
        p[1] = (uint8_t)len;
    };
    for (auto c = cuts.rbegin(); c != cuts.rend(); ++c) {    // from the end: what is before stays where it is
        out.erase(out.begin() + c->at, out.begin() + c->at + c->len);
        shorten(c->lengthAt, c->len);
        shorten(1, c->len);
    }
    putCrc(out.data(), out.size());
    return out;
}

// What is needed to give such a recording as the clear one it is.
struct MarkedProgram {
    int pmtPid = -1;
    std::vector<int> sound;          // the PIDs of its sound
    std::vector<int> judged;         // those that tell whether it is scrambled: the picture, else every stream
    // A table that goes on in further packets: as it is sent, where in it each packet's part begins, and
    // without its CA descriptors.
    std::vector<uint8_t> table, clean;
    std::vector<size_t> parts;
};

// Of the pieces (PES) of `pids` that begin in these packets: how many more are clear than scrambled.
inline int clearPieces(const uint8_t* d, size_t n, const std::vector<int>& pids) {
    int more = 0;
    TsPacket p;
    for (size_t i = 0; i + kPacket <= n; i += kPacket) {
        if (!readPacket(d + i, p) || !p.start) continue;
        if (std::find(pids.begin(), pids.end(), p.pid) == pids.end()) continue;
        const uint8_t* const b = p.payload;
        if (p.len >= 3 && b[0] == 0 && b[1] == 0 && b[2] == 1) {
            // Its header can be read, so the packet is clear, whatever its flags say; the rest may not be.
            more += p.len >= 7 && (b[6] & 0xe0) == 0xa0 ? -1 : 1;
        } else if (d[i + 3] & 0x80) {
            more--;
        }
    }
    return more;
}

enum class TableSays {
    Nothing,         // no program's table is in there
    Clear,
    Marked,          // protected, and it is not scrambled
    Scrambled,
};

// What the program's table in a file's first bytes says. The first program of the PAT whose table is there
// counts: a recording may hold one program while its PAT still lists the channel's others.
inline TableSays readMarks(const uint8_t* head, size_t n, MarkedProgram& out) {
    std::vector<uint8_t> section;
    std::vector<int> programs;
    SectionAssembler parts;
    TsPacket p;
    for (size_t i = 0; i + kPacket <= n && programs.empty(); i += kPacket) {
        if (readPacket(head + i, p) && p.pid == 0 && parts.feed(p.payload, p.len, p.start, section))
            programs = patPrograms(section);
    }
    if (programs.size() > 64) programs.resize(64);
    for (int pid : programs) {
        out = MarkedProgram();
        out.pmtPid = pid;
        parts = SectionAssembler();
        std::vector<size_t> begins;
        bool there = false, marked = false;
        for (size_t i = 0; i + kPacket <= n; i += kPacket) {
            if (!readPacket(head + i, p) || p.pid != pid) continue;
            if (p.start) begins.clear();
            else if (parts.buf.empty()) continue;
            begins.push_back(p.start ? 0 : parts.buf.size());
            if (!parts.feed(p.payload, p.len, p.start, section)) continue;
            if (section.size() < (size_t)kLeastPmt || section[0] != 0x02) continue;   // another table
            const bool goesOn = begins.size() > 1;
            if (goesOn && !sectionIntact(section)) continue;                          // a packet is missing
            there = true;
            eachStream(section.data(), (int)section.size(), [&](int at, int) {
                switch (section[(size_t)at]) {
                    case 0x03: case 0x04: case 0x0f: case 0x11:      // MP1, MP2, AAC (ADTS, LATM)
                    case 0x81: case 0x87: case 0x8a: {               // AC-3, E-AC-3, DTS
                        const int es = pidAt(&section[(size_t)at + 1]);
                        if (std::find(out.sound.begin(), out.sound.end(), es) == out.sound.end()) out.sound.push_back(es);
                        break;
                    }
                    default: break;
                }
            });
            std::vector<uint8_t> clean = withoutCa(section);
            if (clean.empty()) continue;
            if (!marked) {
                marked = true;
                TsProgram named;
                if (parseProgram(section, named) && named.video.pid >= 0) {
                    out.judged.push_back(named.video.pid);
                } else {
                    eachStream(section.data(), (int)section.size(), [&](int at, int) {
                        out.judged.push_back(pidAt(&section[(size_t)at + 1]));
                    });
                }
            }
            if (goesOn && out.table.empty()) {
                out.table = section;
                out.clean = std::move(clean);
                out.parts = begins;
            }
        }
        if (!there) continue;
        if (!marked) return TableSays::Clear;
        return clearPieces(head, n, out.judged) < 0 ? TableSays::Scrambled : TableSays::Marked;
    }
    return TableSays::Nothing;
}

// Whether the file is such a recording. read(to, bytes, at) is pread. A full channel may send more than the
// first look reads before its table comes: with `longLook` a second one reads four times as much, when the
// first found no table. Where the recording starts scrambled, as before a card is ready, it also looks at
// three places further on. Off the render thread only.
template <typename Read>
bool findMarked(Read&& read, int64_t fileSize, bool longLook, MarkedProgram& out) {
    std::vector<uint8_t> buf;
    for (size_t packets : {4000, 16000}) {
        buf.resize(packets * kPacket);
        const int64_t n = read(buf.data(), buf.size(), (int64_t)0);
        if (n < 8 * kPacket || buf[0] != 0x47 || buf[kPacket] != 0x47 || buf[2 * kPacket] != 0x47) return false;
        const TableSays says = readMarks(buf.data(), (size_t)n, out);
        if (says == TableSays::Marked) return true;
        if (says == TableSays::Clear || !longLook) return false;
        if (says == TableSays::Scrambled) {
            for (int quarter = 1; quarter < 4; quarter++) {
                const int64_t at = fileSize / 4 * quarter / kPacket * kPacket;
                const int64_t got = read(buf.data(), (size_t)kPacket * 1000, at);
                if (got > 0 && clearPieces(buf.data(), (size_t)got, out.judged) > 0) return true;
            }
            return false;
        }
        if (n < (int64_t)buf.size()) return false;           // that was all of it
    }
    return false;
}

// A null packet: every reader leaves it out.
inline void nullPacket(uint8_t* p) {
    p[1] = (uint8_t)((p[1] & 0xe0) | 0x1f);
    p[2] = 0xff;
}

// Writes the clean table over the part of the marked one that begins at `from`, when that is what the `room`
// bytes at `s` are. False too when nothing of the clean one is left for this packet.
inline bool putClean(const MarkedProgram& m, size_t from, uint8_t* s, size_t room) {
    if (from >= m.clean.size()) return false;                // it is shorter than the marked one
    const size_t there = std::min(room, m.table.size() - from);
    if (memcmp(s, m.table.data() + from, there) != 0) return false;
    const size_t n = std::min(there, m.clean.size() - from);
    memcpy(s, m.clean.data() + from, n);
    memset(s + n, 0xff, room - n);
    return true;
}

// One packet as the extractor may see it. A table that is whole in its packet stays where it is, its CA
// descriptors get a tag nobody knows. Of a longer one the clean copy is given. Anything else on the table's
// PID becomes a null packet: Android's parser gives up at another table there (HDHomeRun sends its own, 0xc0),
// and at the rest of a table whose start it did not get.
inline void cleanPacket(const MarkedProgram& m, uint8_t* p) {
    if (p[0] != 0x47 || pidAt(p + 1) != m.pmtPid) return;
    TsPacket t;
    if (readPacket(p, t)) {
        uint8_t* const payload = p + (kPacket - t.len);
        if (t.start) {
            const int skip = 1 + payload[0], room = t.len - skip;     // the pointer_field, and what is behind it
            if (room >= 3 && payload[skip] == 0x02) {
                uint8_t* const s = payload + skip;
                const int size = 3 + length12(s + 1);
                if (size >= kLeastPmt && size <= room) {
                    bool changed = false;
                    eachCa(s, size, [&](int at, int, int) {
                        s[at] = 0xff;
                        changed = true;
                    });
                    if (changed) putCrc(s, (size_t)size);
                    return;
                }
                if (size > room && putClean(m, 0, s, (size_t)room)) return;
            }
        } else {
            for (size_t k = 1; k < m.parts.size(); k++)
                if (putClean(m, m.parts[k], payload, (size_t)t.len)) return;
        }
    }
    nullPacket(p);
}

// The file as the extractor may see it: like pread, from any place, -1 at the end. With `noSound` the sound's
// packets are null packets too. Several threads may read at once, and nothing is allocated.
template <typename Read>
int64_t readCleaned(Read&& read, int64_t fileSize, const MarkedProgram& m, bool noSound, int64_t offset,
                    uint8_t* to, size_t bytes) {
    if (bytes == 0) return 0;
    if (offset < 0 || offset >= fileSize) return -1;
    const auto clean = [&](uint8_t* p) {
        cleanPacket(m, p);
        if (noSound && p[0] == 0x47 && std::find(m.sound.begin(), m.sound.end(), pidAt(p + 1)) != m.sound.end())
            nullPacket(p);
    };
    bytes = (size_t)std::min<int64_t>((int64_t)bytes, fileSize - offset);
    size_t done = 0;
    while (done < bytes) {
        const int64_t at = offset + (int64_t)done;
        const size_t into = (size_t)(at % kPacket), left = bytes - done;
        if (into == 0 && left >= (size_t)kPacket) {
            const int64_t got = read(to + done, left / kPacket * kPacket, at);
            if (got <= 0) break;
            const size_t whole = (size_t)got / kPacket * kPacket;
            for (size_t i = 0; i < whole; i += kPacket) clean(to + done + i);
            done += whole > 0 ? whole : (size_t)got;
            if (whole == 0) break;                           // the file ends within a packet
        } else {
            uint8_t one[kPacket] = {};                       // the read begins or ends within a packet
            const int64_t got = read(one, sizeof(one), at - (int64_t)into);
            if (got <= (int64_t)into) break;
            if (got == kPacket) clean(one);
            const size_t n = std::min((size_t)got - into, left);
            memcpy(to + done, one + into, n);
            done += n;
            if (got < kPacket) break;
        }
    }
    return done > 0 ? (int64_t)done : -1;
}

// ---- where a time is in the file ----

// A recording's length and places, from the program clock at some points of it. The amount of data in a
// second changes all the time, and where the clock jumps the time between two points is worked out from it.
class TsMap {
public:
    struct Point {
        int64_t byte = 0;
        int64_t pcr = 0;
        int64_t t = 0;          // ticks from the first point
        bool runsOn = false;    // the clock runs without a jump to the next point
    };

    void clear() { *this = TsMap(); }

    // Points in the file's order.
    void add(int64_t byte, int64_t pcr) {
        if (!mPoints.empty() && byte <= mPoints.back().byte) return;
        Point p;
        p.byte = byte;
        p.pcr = pcr;
        mPoints.push_back(p);
    }

    // After the last point. Without two points that belong together there is no map.
    void finish(int64_t fileSize) {
        std::vector<double> rates;                          // ticks a byte
        for (size_t i = 0; i + 1 < mPoints.size(); i++) {
            const int64_t dt = ptsDiff(mPoints[i + 1].pcr, mPoints[i].pcr);
            if (dt > 0) rates.push_back((double)dt / (double)(mPoints[i + 1].byte - mPoints[i].byte));
        }
        if (rates.empty()) {
            clear();
            return;
        }
        std::nth_element(rates.begin(), rates.begin() + (long)(rates.size() / 2), rates.end());
        mRate = rates[rates.size() / 2];
        for (size_t i = 0; i + 1 < mPoints.size(); i++) {
            Point& p = mPoints[i];
            const int64_t dt = ptsDiff(mPoints[i + 1].pcr, p.pcr);
            const double bytes = (double)(mPoints[i + 1].byte - p.byte);
            const double rate = (double)dt / bytes;
            p.runsOn = dt > 0 && rate < mRate * 3 && rate > mRate / 3;
            mPoints[i + 1].t = p.t + (p.runsOn ? dt : (int64_t)(bytes * mRate));
        }
        mPoints.back().runsOn = true;                       // as far as is known
        mSize = fileSize;
        mLength = mPoints.back().t + (int64_t)((double)(fileSize - mPoints.back().byte) * mRate);
    }

    bool empty() const { return mPoints.size() < 2; }
    int64_t length() const { return mLength; }              // ticks
    int64_t lastByte() const { return mPoints.empty() ? -1 : mPoints.back().byte; }

    // Where time t is: between lo and hi, probably at `guess`; there the clock says `pcr`, or -1 when it
    // jumps somewhere in between.
    struct Place { int64_t lo = 0, hi = 0, guess = 0, pcr = -1; };
    Place find(int64_t t) const {
        Place out;
        if (empty()) return out;
        t = std::max<int64_t>(0, std::min(t, mLength));
        size_t i = mPoints.size() - 1;
        while (i > 0 && mPoints[i].t > t) i--;
        const Point& p = mPoints[i];
        const bool last = i + 1 == mPoints.size();
        out.lo = p.byte;
        out.hi = last ? mSize : mPoints[i + 1].byte;
        const int64_t span = (last ? mLength : mPoints[i + 1].t) - p.t;
        out.guess = span > 0 ? p.byte + (int64_t)((double)(out.hi - out.lo) * (double)(t - p.t) / (double)span) : p.byte;
        if (p.runsOn) out.pcr = (p.pcr + (t - p.t)) & (kPtsWrap - 1);
        return out;
    }

private:
    std::vector<Point> mPoints;
    double mRate = 0;
    int64_t mSize = 0, mLength = 0;
};

// ---- the size of an H.264 picture ----

// The bits of a sequence parameter set, most significant first. Past the end, or at a number that cannot
// be one, ok() is false and every bit is 0.
class SpsBits {
public:
    SpsBits(const uint8_t* p, size_t n) : mP(p), mBits(n * 8) {}
    bool ok() const { return mOk; }
    uint32_t bit() {
        if (mAt >= mBits) mOk = false;
        if (!mOk) return 0;
        const uint32_t b = (mP[mAt >> 3] >> (7 - (mAt & 7))) & 1u;
        mAt++;
        return b;
    }
    uint32_t bits(int n) {
        uint32_t v = 0;
        while (n-- > 0) v = (v << 1) | bit();
        return v;
    }
    uint32_t ue() {                                         // exp-Golomb
        int zeros = 0;
        while (mOk && bit() == 0) {
            if (++zeros > 31) mOk = false;
        }
        return mOk ? (1u << zeros) - 1 + bits(zeros) : 0;
    }
    int64_t se() {
        const int64_t k = ue();
        return (k & 1) ? (k + 1) / 2 : -(k / 2);
    }

private:
    const uint8_t* mP;
    size_t mBits, mAt = 0;
    bool mOk = true;
};

// The picture's size from an SPS (from its NAL header on, without a start code). False when it says none.
inline bool spsSize(const uint8_t* sps, size_t len, int& w, int& h) {
    if (len < 4) return false;
    std::vector<uint8_t> rb;                                // without the emulation prevention bytes
    rb.reserve(len);
    for (size_t i = 1; i < len; i++) {
        if (i + 2 < len && sps[i] == 0 && sps[i + 1] == 0 && sps[i + 2] == 3) {
            rb.push_back(0);
            rb.push_back(0);
            i += 2;
        } else {
            rb.push_back(sps[i]);
        }
    }
    SpsBits r(rb.data(), rb.size());
    const uint32_t profile = r.bits(8);
    r.bits(16);                                             // constraints, level
    r.ue();                                                 // seq_parameter_set_id
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 ||
        profile == 83 || profile == 86 || profile == 118 || profile == 128 || profile == 138 ||
        profile == 139 || profile == 134 || profile == 135) {
        const uint32_t chroma = r.ue();
        if (chroma == 3) r.bit();                           // separate_colour_plane_flag
        r.ue(); r.ue();                                     // bit_depth_luma/chroma minus8
        r.bit();                                            // qpprime_y_zero_transform_bypass
        if (r.bit()) {                                      // seq_scaling_matrix_present
            const int lists = chroma != 3 ? 8 : 12;
            for (int i = 0; i < lists; i++) {
                if (!r.bit()) continue;                     // scaling_list_present
                const int size = i < 6 ? 16 : 64;
                int64_t last = 8, next = 8;
                for (int j = 0; j < size; j++) {
                    if (next != 0) next = (last + r.se()) & 0xff;
                    if (next != 0) last = next;
                }
            }
        }
    }
    r.ue();                                                 // log2_max_frame_num_minus4
    const uint32_t poc = r.ue();
    if (poc == 0) {
        r.ue();                                             // log2_max_pic_order_cnt_lsb_minus4
    } else if (poc == 1) {
        r.bit(); r.se(); r.se();
        const uint32_t n = r.ue();
        if (n > 255) return false;
        for (uint32_t i = 0; i < n; i++) r.se();
    }
    r.ue();                                                 // max_num_ref_frames
    r.bit();                                                // gaps_in_frame_num_value_allowed
    const int64_t mbsWide = (int64_t)r.ue() + 1;
    const int64_t unitsHigh = (int64_t)r.ue() + 1;
    const int64_t fields = r.bit() ? 1 : 2;                 // frame_mbs_only
    if (fields == 2) r.bit();                               // mb_adaptive_frame_field
    r.bit();                                                // direct_8x8_inference
    int64_t cropX = 0, cropY = 0;
    if (r.bit()) {                                          // left, right, top, bottom
        cropX = (int64_t)r.ue() + r.ue();
        cropY = (int64_t)r.ue() + r.ue();
    }
    if (!r.ok()) return false;
    // 4:2:0, the common case: two pixels a unit across, and down two for a frame, four for fields.
    const int64_t width = mbsWide * 16 - cropX * 2;
    const int64_t height = unitsHigh * 16 * fields - cropY * 2 * fields;
    if (width <= 0 || width > 8192 || height <= 0 || height > 8192) return false;
    w = (int)width;
    h = (int)height;
    return true;
}

}  // namespace nanots
