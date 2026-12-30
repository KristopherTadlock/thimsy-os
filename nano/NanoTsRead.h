// NanoTsRead: how a broadcast recording or a live channel (MPEG-TS) is read. Without a decoder or a
// player, so the host tests build it (test/unit/NanoTsRead_test.cpp). NanoTsDemux plays with it,
// NanoTsDescramble shares the packets and the tables. The code is Rust, but for the packets' own
// fields (NanoTsPacket.h): rust/crates/nano-core/src/ts_read.rs, which NanoDvbSub's uses too.
//
// The bytes come from outside: no length in them is believed before it is checked against what is there.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "NanoFfiCall.h"
#include "NanoTsPacket.h"

namespace nanots {

namespace nanoffi = android::nanoffi;

// ---- times ----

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
    void seek(int64_t ticks) { *this = nanoffi::call<TsClock>(nano_ffi_ts_clock_seek, *this, ticks); }

    int64_t at(Stream which, int64_t pts) {
        return after(nanoffi::call<std::pair<TsClock, int64_t>>(nano_ffi_ts_clock_at, *this, which, pts));
    }

    // The time of a picture that came without one.
    int64_t next(Stream which) {
        return after(nanoffi::call<std::pair<TsClock, int64_t>>(nano_ffi_ts_clock_next, *this, which));
    }

private:
    struct Seen { int64_t pts = 0, t = 0; };
    template <class W>
    friend void wire(W& w, Seen& s) { w(s.pts, s.t); }
    template <class W>
    friend void wire(W& w, TsClock& c) { w(c.mPicture, c.mSound, c.mZero, c.mAim); }

    int64_t after(const std::pair<TsClock, int64_t>& answer) {
        *this = answer.first;
        return answer.second;
    }

    std::optional<Seen> mPicture, mSound;                  // the last time of each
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
    void startAt(int64_t t) { *this = nanoffi::call<TsSoundLine>(nano_ffi_ts_sound_start, *this, t); }

    // For the piece that starts at `t`. `held`: the end of the last piece's last frame is in it.
    Do next(int64_t t, bool held) {
        const auto answer = nanoffi::call<std::pair<TsSoundLine, Do>>(nano_ffi_ts_sound_next, *this, t, held);
        *this = answer.first;
        return answer.second;
    }
    // In sample frames.
    int64_t silence() const { return nanoffi::call<int64_t>(nano_ffi_ts_sound_silence, *this); }
    int rate() const { return mRate; }

    void played(int64_t frames, int rate) {
        *this = nanoffi::call<TsSoundLine>(nano_ffi_ts_sound_played, *this, frames, rate);
    }

private:
    template <class W>
    friend void wire(W& w, TsSoundLine& l) { w(l.mOn, l.mFrom, l.mFrames, l.mMissing, l.mRate); }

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
        given(mParts.call<std::optional<Piece>>(nano_ffi_ts_pieces_feed, p.start, p.cc,
                                                nanoffi::bytes(p.payload, (size_t)p.len), cap, cutAtGap), whole);
    }

    template <typename Fn>
    void end(bool cut, Fn&& whole) {
        given(mParts.call<std::optional<Piece>>(nano_ffi_ts_pieces_end, cut), whole);
    }

    // The one that whole() is called for; else what has come of the next.
    const std::vector<uint8_t>& bytes() const {
        if (!mGiven) mBytes = mParts.call<std::vector<uint8_t>>(nano_ffi_ts_pieces_bytes);
        return mBytes;
    }

    // Reading goes on somewhere else.
    void reset() { mParts = made(); }
    void free() {
        reset();
        std::vector<uint8_t>().swap(mBytes);
    }

private:
    struct Piece {
        std::vector<uint8_t> bytes;
        bool cut = false;
    };
    template <class W>
    friend void wire(W& w, Piece& p) { w(p.bytes, p.cut); }

    static nanoffi::Object made() { return {nano_ffi_ts_pieces_new, nano_ffi_ts_pieces_free, nullptr}; }

    template <typename Fn>
    void given(std::optional<Piece> piece, Fn&& whole) {
        if (!piece) return;
        mBytes = std::move(piece->bytes);
        mGiven = true;
        whole(piece->cut);
        mGiven = false;
    }

    nanoffi::Object mParts = made();
    mutable std::vector<uint8_t> mBytes;
    bool mGiven = false;
};

// ---- the tables: which streams there are ----

// Section reassembler for PSI (PAT/PMT). Collects payload across TS packets
// using payload_unit_start_indicator and the pointer_field.
struct SectionAssembler {
    std::vector<uint8_t> buf;
    int expectLen = -1;  // total section length (incl. header) or -1

    // Feed a TS payload. Returns a complete section in 'section' if one is ready.
    bool feed(const uint8_t* payload, int len, bool pusi, std::vector<uint8_t>& section) {
        auto [now, whole] = nanoffi::call<std::pair<SectionAssembler, std::optional<std::vector<uint8_t>>>>(
                nano_ffi_ts_section_feed, *this, nanoffi::bytes(payload, (size_t)len), pusi);
        *this = std::move(now);
        if (whole) section = std::move(*whole);
        return whole.has_value();
    }
};
template <class W>
void wire(W& w, SectionAssembler& a) { w(a.buf, a.expectLen); }

// Whether a section arrived whole: the CRC over all of it, its own CRC included, is 0.
inline bool sectionIntact(const std::vector<uint8_t>& s) {
    return nanoffi::call<bool>(nano_ffi_ts_section_intact, s);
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

template <class W>
void wire(W& w, TsStream& s) { w(s.pid, s.type, s.lang); }
template <class W>
void wire(W& w, TsProgram& p) { w(p.number, p.pcrPid, p.video, p.audio); }

// Parse a PMT section. False when it is none or names nothing to play.
inline bool parseProgram(const std::vector<uint8_t>& s, TsProgram& out) {
    auto program = nanoffi::call<std::optional<TsProgram>>(nano_ffi_ts_program, s);
    if (program) out = std::move(*program);
    return program.has_value();
}

// Follows the tables through a stream.
class TsTables {
public:
    // `which`: the program to take, in the PAT's order.
    void start(size_t which) {
        *this = TsTables();
        mRust = made(which);
    }

    // True when the program names its streams for the first time, or other ones than before. `checked`: a
    // table with a wrong CRC is left out. While a recording plays, a damaged one must not change anything;
    // at its start there may be no better one.
    bool feed(const TsPacket& p, bool checked) {
        if (p.pid != 0 && p.pid != mPmtPid) return false;                // no table: most packets are none
        auto [pmtPid, programs, now] = mRust.call<std::tuple<int, size_t, std::optional<TsProgram>>>(
                nano_ffi_ts_tables_feed, p.pid, p.start, nanoffi::bytes(p.payload, (size_t)p.len), checked);
        mPmtPid = pmtPid;
        mPrograms = programs;
        if (!now) return false;
        mProgram = std::move(*now);
        mKnown = true;
        return true;
    }

    bool known() const { return mKnown; }
    const TsProgram& program() const { return mProgram; }
    int pmtPid() const { return mPmtPid; }
    size_t programs() const { return mPrograms; }

private:
    static nanoffi::Object made(size_t which) { return {nano_ffi_ts_tables_new, nano_ffi_ts_tables_free, nullptr, which}; }

    nanoffi::Object mRust = made(0);
    size_t mPrograms = 0;
    int mPmtPid = -1;
    bool mKnown = false;
    TsProgram mProgram;
};

// The player's tracks keep their number and language while the program changes under them: each goes on with
// its own PID and language, else with the stream of its language, else with its PID, else with one that is
// left, else with the first.
inline void followTracks(std::vector<TsStream>& tracks, const TsProgram& now) {
    tracks = nanoffi::call<std::vector<TsStream>>(nano_ffi_ts_follow_tracks, tracks, now);
}

// ---- a clear recording whose table says it is protected ----
//
// A tuner or a set-top box takes a channel's protection off and often leaves the CA descriptors in the
// program's table (PMT). Android's extractor then takes the streams for scrambled ones and nothing plays, so
// it is given the file with those descriptors gone. The pictures and the sound are never changed, and a
// recording that really is scrambled is left as it is.

// The PMT section without its CA descriptors, or nothing when it has none.
inline std::vector<uint8_t> withoutCa(const std::vector<uint8_t>& table) {
    return nanoffi::call<std::vector<uint8_t>>(nano_ffi_ts_without_ca, table);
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

template <class W>
void wire(W& w, MarkedProgram& m) { w(m.pmtPid, m.sound, m.judged, m.table, m.clean, m.parts); }

// Rust reads through a function here: read(to, bytes, at) is pread.
template <typename Read>
nanoffi::Ask askedBy(Read& read) {
    return [&read](uint32_t, nanoffi::In& in, nanoffi::Out& out) {
        const size_t bytes = in.take<size_t>();
        std::vector<uint8_t> some(bytes);
        const int64_t got = read(some.data(), bytes, in.take<int64_t>());
        some.resize(got > 0 ? (size_t)got : 0);
        out(got, some);
    };
}

// Whether the file is such a recording. read(to, bytes, at) is pread. A full channel may send more than the
// first look reads before its table comes: with `longLook` a second one reads four times as much, when the
// first found no table. Where the recording starts scrambled, as before a card is ready, it also looks at
// three places further on. Off the render thread only.
// (NanoTsDescramble.h's tsNeedsDescramble() for an open file, which Rust reads itself.)
template <typename Read>
bool findMarked(Read&& read, int64_t fileSize, bool longLook, MarkedProgram& out) {
    const nanoffi::Host host(askedBy(read));
    auto [found, program] = nanoffi::call<std::pair<bool, MarkedProgram>>(nano_ffi_ts_find_marked_with, host,
                                                                          fileSize, longLook);
    out = std::move(program);
    return found;
}

// The file as the extractor may see it: like pread, from any place, -1 at the end. With `noSound` the sound's
// packets are null packets too. (NanoTsDescramble.h's data source for an open file, into whose reads the bytes
// go at once.)
template <typename Read>
int64_t readCleaned(Read&& read, int64_t fileSize, const MarkedProgram& m, bool noSound, int64_t offset,
                    uint8_t* to, size_t bytes) {
    const nanoffi::Host host(askedBy(read));
    const auto [got, some] = nanoffi::call<std::pair<int64_t, std::vector<uint8_t>>>(
            nano_ffi_ts_read_cleaned_with, host, fileSize, m, noSound, offset, bytes);
    std::copy(some.begin(), some.end(), to);
    return got;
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
    void add(int64_t byte, int64_t pcr) { *this = nanoffi::call<TsMap>(nano_ffi_ts_map_add, *this, byte, pcr); }

    // After the last point. Without two points that belong together there is no map.
    void finish(int64_t fileSize) { *this = nanoffi::call<TsMap>(nano_ffi_ts_map_finish, *this, fileSize); }

    bool empty() const { return mPoints.size() < 2; }
    int64_t length() const { return mLength; }              // ticks
    int64_t lastByte() const { return mPoints.empty() ? -1 : mPoints.back().byte; }

    // Where time t is: between lo and hi, probably at `guess`; there the clock says `pcr`, or -1 when it
    // jumps somewhere in between.
    struct Place { int64_t lo = 0, hi = 0, guess = 0, pcr = -1; };
    Place find(int64_t t) const { return nanoffi::call<Place>(nano_ffi_ts_map_find, *this, t); }

private:
    template <class W>
    friend void wire(W& w, Point& p) { w(p.byte, p.pcr, p.t, p.runsOn); }
    template <class W>
    friend void wire(W& w, Place& p) { w(p.lo, p.hi, p.guess, p.pcr); }
    template <class W>
    friend void wire(W& w, TsMap& m) { w(m.mPoints, m.mRate, m.mSize, m.mLength); }

    std::vector<Point> mPoints;
    double mRate = 0;
    int64_t mSize = 0, mLength = 0;
};

// ---- the size of an H.264 picture ----

// The picture's size from an SPS (from its NAL header on, without a start code). False when it says none.
inline bool spsSize(const uint8_t* sps, size_t len, int& w, int& h) {
    const auto size = nanoffi::call<std::optional<std::pair<int, int>>>(nano_ffi_ts_sps_size, nanoffi::bytes(sps, len));
    if (size) std::tie(w, h) = *size;
    return size.has_value();
}

}  // namespace nanots
