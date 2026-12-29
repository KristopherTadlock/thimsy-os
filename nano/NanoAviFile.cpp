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

// How an .avi file is read (see NanoAviFile.h).

#include "NanoAviFile.h"

#include <ctype.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>

namespace {

constexpr size_t kMaxHeader = 64 * 1024;       // of a stream's format, and of its list of indexes
constexpr size_t kMaxStreams = 64;
constexpr int64_t kIndexPiece = 4096;          // index entries read at once
constexpr double kMaxStartSec = 3600.0;        // a stream that starts later has a damaged header
constexpr int kMaxKeyReads = 3000;             // pictures looked at for a key picture: two minutes of film
constexpr double kSlowestFps = 1.0 / 3600;     // a slide show can have a picture every 15 s; less is damage
constexpr double kFastestFps = 1000.0;
constexpr double kShownEarly = 0.02;           // NanoVideo's paused seek shows a picture this much before the place
constexpr double kStillSec = 0.5;              // a longer gap between two pictures is a still scene (PicturePace)

inline uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
inline uint32_t rd32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
inline int64_t rd64(const uint8_t* p) { return (int64_t)((uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32)); }
inline bool tag4(const uint8_t* p, const char* s) { return memcmp(p, s, 4) == 0; }

// A chunk's id begins with its stream's number as two digits: '00', '01', .. '0a'.
int streamNumOf(const uint8_t* id) {
    auto hex = [](uint8_t c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    const int hi = hex(id[0]), lo = hex(id[1]);
    return hi < 0 || lo < 0 ? -1 : hi * 16 + lo;
}

} // namespace

bool NanoAviFile::readAt(int64_t off, void* buf, size_t n) const {
    if (mFd < 0 || off < 0) return false;
    uint8_t* d = (uint8_t*)buf;
    size_t got = 0;
    while (got < n) {
        const ssize_t r = pread(mFd, d + got, n - got, off + (int64_t)got);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

bool NanoAviFile::idAt(int64_t off, const uint8_t* id) const {
    uint8_t got[4];
    return readAt(off, got, 4) && memcmp(got, id, 4) == 0;
}

// The chunk at `pos`. False at the end, and where there is no chunk: the rest of a download that stopped is
// often gigabytes of zeros.
bool NanoAviFile::chunkAt(int64_t pos, int64_t end, Chunk& out) const {
    uint8_t h[8];
    if (pos + 8 > end || !readAt(pos, h, 8)) return false;
    for (int i = 0; i < 4; i++)
        if (h[i] < 0x20 || h[i] > 0x7e) return false;
    memcpy(out.id, h, 4);
    out.size = rd32(h + 4);
    out.data = pos + 8;
    out.next = out.data + (int64_t)out.size + (out.size & 1);    // chunks are word-aligned
    return true;
}

bool NanoAviFile::open(const std::string& path, const std::atomic<bool>* cancel) {
    close();
    mFd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (mFd < 0) return false;
    mCancel = cancel;
    mFileSize = (int64_t)lseek(mFd, 0, SEEK_END);

    uint8_t hdr[12];
    if (!readAt(0, hdr, 12) || !tag4(hdr, "RIFF") || !tag4(hdr + 8, "AVI ")) { close(); return false; }

    // The chunks of the first RIFF, and of the 'AVIX' ones after it.
    int64_t pos = 12;
    Chunk c;
    while (chunkAt(pos, mFileSize, c)) {
        uint8_t type[4];
        if (tag4(c.id, "RIFF")) { pos += 12; continue; }
        if (tag4(c.id, "LIST") && readAt(c.data, type, 4)) {
            if (tag4(type, "hdrl") && mStreams.empty()) {
                parseHdrl(c.data + 4, std::min(c.next, mFileSize));
            } else if (tag4(type, "movi")) {
                Segment seg;
                seg.begin = c.data + 4;
                // A recording that was cut off never got its size.
                const bool openEnd = c.size <= 4 || c.next > mFileSize;
                seg.end = openEnd ? mFileSize : c.data + (int64_t)c.size;
                mSegments.push_back(seg);
                if (openEnd) break;
            }
        } else if (tag4(c.id, "idx1") && !mSegments.empty() && mSegments.back().idx1 == 0) {
            mSegments.back().idx1 = c.data;
            mSegments.back().idx1Size = std::min<int64_t>(c.size, mFileSize - c.data);
        }
        pos = c.next;
    }

    choosePlayable();
    for (const Segment& seg : mSegments) indexSegment(seg);
    if (cancelled()) { close(); return false; }
    bool any = false;
    if (mVideo.present) {
        for (const Sample& s : mSamples) any = any || s.track == kVideo;
    } else {
        for (const Stream& st : mStreams) any = any || st.units > 0;
    }
    if (!any) { close(); return false; }

    // The film in the order of the file. Two entries of an index for one picture: it is shown for both.
    const auto before = [](const Sample& a, const Sample& b) {
        return a.offset != b.offset ? a.offset < b.offset : a.ptsSec < b.ptsSec;
    };
    if (!std::is_sorted(mSamples.begin(), mSamples.end(), before)) std::sort(mSamples.begin(), mSamples.end(), before);
    mSamples.erase(std::unique(mSamples.begin(), mSamples.end(),
                               [](const Sample& a, const Sample& b) { return a.offset == b.offset; }),
                   mSamples.end());
    forgetUselessKeys();
    setTimes();
    mCancel = nullptr;
    return true;
}

void NanoAviFile::close() {
    if (mFd >= 0) ::close(mFd);
    mFd = -1;
    mCancel = nullptr;
    mFileSize = 0;
    mHeaderFps = 0.0;
    mStreams.clear();
    mSegments.clear();
    mVideo = VideoInfo();
    mAudio.clear();
    mPlayable.clear();
    mDurationSec = 0.0;
    std::vector<Sample>().swap(mSamples);
}

// ---- the headers ----

void NanoAviFile::parseHdrl(int64_t pos, int64_t end) {
    Chunk c;
    for (; chunkAt(pos, end, c) && mStreams.size() < kMaxStreams; pos = c.next) {
        uint8_t b[4];
        if (tag4(c.id, "avih")) {
            if (c.size >= 4 && readAt(c.data, b, 4) && rd32(b) > 0) mHeaderFps = 1e6 / rd32(b);
        } else if (tag4(c.id, "LIST") && readAt(c.data, b, 4) && tag4(b, "strl")) {
            parseStrl(c.data + 4, std::min(c.next, end));
        }
    }
}

void NanoAviFile::parseStrl(int64_t pos, int64_t end) {
    uint8_t h[48] = {0};
    std::vector<uint8_t> f;
    Stream st;
    Chunk c;
    for (; chunkAt(pos, end, c); pos = c.next) {
        const size_t have = (size_t)std::min<int64_t>({(int64_t)c.size, (int64_t)kMaxHeader, mFileSize - c.data});
        if (tag4(c.id, "strh")) {
            if (have < 40 || !readAt(c.data, h, std::min(have, sizeof(h)))) memset(h, 0, sizeof(h));
        } else if (tag4(c.id, "strf")) {
            f.resize(have);
            if (!readAt(c.data, f.data(), have)) f.clear();
        } else if (tag4(c.id, "indx") && have >= 24) {
            std::vector<uint8_t> x(have);
            // An index of indexes: entries of 16 bytes, each the place and size of an ix## chunk.
            if (!readAt(c.data, x.data(), have) || x[3] != 0 || rd16(x.data()) != 4) continue;
            const size_t n = std::min<size_t>(rd32(&x[4]), (have - 24) / 16);
            for (size_t i = 0; i < n; i++) st.indexes.push_back(rd64(&x[24 + i * 16]));
        }
    }

    const int number = (int)mStreams.size();
    st.scale = rd32(h + 20);
    st.rate = rd32(h + 24);
    st.start = rd32(h + 28);
    st.sampleSize = rd32(h + 44);
    if (tag4(h, "vids")) {
        st.kind = STREAM_VIDEO;
        if (!mVideo.present && f.size() >= 40) {                       // BITMAPINFOHEADER
            st.track = kVideo;
            mVideo.present = true;
            mVideo.streamIndex = number;
            mVideo.width = (int)rd32(&f[4]);
            const int32_t height = (int32_t)rd32(&f[8]);               // below zero: stored from the top down
            mVideo.height = height < 0 && height > INT32_MIN ? -height : height;
            // Some writers leave the compression empty and name the codec in the stream header only.
            const uint8_t* cc = rd32(&f[16]) != 0 ? &f[16] : h + 4;
            for (int i = 0; i < 4 && cc[i]; i++) mVideo.fourcc[i] = (char)tolower(cc[i]);
            mVideo.csd.assign(f.begin() + 40, f.end());
        }
    } else if (tag4(h, "auds")) {
        st.kind = STREAM_AUDIO;
        if (f.size() >= 16) {                                          // WAVEFORMATEX
            AudioInfo a;
            a.present = true;
            a.streamIndex = number;
            a.formatTag = rd16(&f[0]);
            a.channels = rd16(&f[2]);
            a.sampleRate = (int)rd32(&f[4]);
            a.avgBytesPerSec = (int)rd32(&f[8]);
            a.blockAlign = rd16(&f[12]);
            a.bitsPerSample = rd16(&f[14]);
            if (a.formatTag == 0xFFFE && f.size() >= 26) a.formatTag = rd16(&f[24]);   // WAVEFORMATEXTENSIBLE
            st.blockAlign = a.blockAlign;
            st.avgBytesPerSec = a.avgBytesPerSec;
            mAudio.push_back(a);
        }
    }
    mStreams.push_back(std::move(st));
}

bool NanoAviFile::playable(const AudioInfo& a) {
    if (a.formatTag == 0x0055 || a.formatTag == 0x2000) return true;
    const int bits = a.bitsPerSample;
    return a.formatTag == 0x0001 && (bits == 0 || bits == 8 || bits == 16 || bits == 24 || bits == 32);
}

int NanoAviFile::fedRate(const AudioInfo& a) {
    if (a.formatTag == 0x2000) return 48000;
    return a.sampleRate > 0 ? a.sampleRate : 48000;
}

void NanoAviFile::choosePlayable() {
    for (size_t i = 0; i < mAudio.size(); i++) {
        if (!playable(mAudio[i])) continue;
        if (!mPlayable.empty() && fedRate(mAudio[i]) != fedRate(mAudio[mPlayable[0]])) continue;
        mStreams[mAudio[i].streamIndex].track = (int)mPlayable.size();
        mPlayable.push_back((int)i);
    }
}

const NanoAviFile::AudioInfo& NanoAviFile::audio() const {
    if (!mPlayable.empty()) return mAudio[mPlayable[0]];
    return mAudio.empty() ? mNoAudio : mAudio[0];
}

// ---- where the pictures and the sound are ----

// The stream a chunk belongs to, or nullptr for what is not one ('rec ', a palette, an index: 'ix00',
// or '00ix' from some writers).
NanoAviFile::Stream* NanoAviFile::streamOf(const uint8_t* id) {
    const int n = streamNumOf(id);
    if (n < 0 || (id[2] == 'p' && id[3] == 'c') || (id[2] == 'i' && id[3] == 'x')) return nullptr;
    if ((size_t)n < mStreams.size() && mStreams[n].kind != STREAM_NONE) return &mStreams[n];
    // A number the headers do not know: by its letters.
    if (id[2] == 'd' && (id[3] == 'c' || id[3] == 'b') && mVideo.present) return &mStreams[mVideo.streamIndex];
    if (id[2] == 'w' && id[3] == 'b' && !mPlayable.empty()) return &mStreams[audio().streamIndex];
    return nullptr;
}

// Counts the chunk's time, and keeps where it is when it is played. An empty one is a picture that was
// dropped: the one before it stays for that long. `done`: the end of what is known so far.
void NanoAviFile::addChunk(const uint8_t* id, int64_t data, uint32_t size, uint8_t key, int64_t& done) {
    Stream* st = streamOf(id);
    if (!st || mSamples.size() >= kMaxSamples) return;
    if (data < 0 || data > mFileSize || (int64_t)size > mFileSize - data) return;
    done = std::max(done, data + (int64_t)size + (size & 1));
    const bool byBytes = st->kind == STREAM_AUDIO && st->sampleSize > 0;
    const int64_t at = byBytes ? st->bytes : st->units;
    // Sound with pieces of changing length counts in blocks, one or more to a piece.
    if (st->kind == STREAM_AUDIO && st->blockAlign > 0)
        st->units += ((int64_t)size + st->blockAlign - 1) / st->blockAlign;
    else
        st->units++;
    st->bytes += size;
    if (st->track == kNoTrack || size == 0) return;
    Sample s;
    s.offset = data;
    s.ptsSec = (double)at;           // made seconds by setTimes()
    s.size = size;
    s.track = (int16_t)st->track;
    s.key = key;
    mSamples.push_back(s);
}

void NanoAviFile::indexSegment(const Segment& seg) {
    int64_t done = seg.begin;
    if (!indexFromIdx1(seg, done) && !indexFromIx(seg, done)) done = seg.begin;
    scan(done, seg.end);             // what the index does not have; nothing after a whole one
}

bool NanoAviFile::indexFromIdx1(const Segment& seg, int64_t& done) {
    const int64_t n = seg.idx1Size / 16;
    std::vector<uint8_t> buf;
    int64_t base = -1;
    for (int64_t at = 0; at < n && !cancelled(); at += kIndexPiece) {
        buf.resize((size_t)std::min(kIndexPiece, n - at) * 16);
        if (!readAt(seg.idx1 + at * 16, buf.data(), buf.size())) break;
        for (size_t i = 0; i < buf.size(); i += 16) {
            const uint8_t* e = &buf[i];
            if (!streamOf(e)) continue;
            const int64_t off = rd32(e + 8);
            if (base < 0) {
                // Places count from the 'movi' name, or in some files from the start of the file.
                if (idAt(seg.begin - 4 + off, e)) base = seg.begin - 4;
                else if (idAt(off, e)) base = 0;
                else return false;
            }
            addChunk(e, base + off + 8, rd32(e + 12), (rd32(e + 4) & 0x10) ? kKeyYes : kKeyNo, done);
        }
    }
    return base >= 0;
}

// An OpenDML index chunk, checked against the first chunk it names.
bool NanoAviFile::readChunkIndex(int64_t pos, ChunkIndex& out) {
    Chunk c;
    uint8_t h[24];
    if (pos < 0 || !chunkAt(pos, mFileSize, c) || c.size < sizeof(h) || !readAt(c.data, h, sizeof(h))) return false;
    const int longs = rd16(h);
    if (h[3] != 1 || longs < 2 || longs > 8 || !streamOf(h + 8)) return false;
    memcpy(out.id, h + 8, 4);
    out.base = rd64(h + 12);
    out.entries = c.data + (int64_t)sizeof(h);
    out.entrySize = (size_t)longs * 4;
    const int64_t room = std::min<int64_t>((int64_t)c.size - (int64_t)sizeof(h), mFileSize - out.entries);
    out.count = std::min<int64_t>(rd32(h + 4), room / (int64_t)out.entrySize);
    if (out.count <= 0) return true;
    uint8_t first[4];
    if (out.base < 0 || out.base > mFileSize || !readAt(out.entries, first, 4)) return false;
    return idAt(out.base + rd32(first) - 8, out.id);
}

bool NanoAviFile::indexFromIx(const Segment& seg, int64_t& done) {
    std::vector<ChunkIndex> use;
    for (const Stream& st : mStreams) {
        if (st.track == kNoTrack) continue;
        bool found = false;
        for (int64_t at : st.indexes) {
            if (at < seg.begin || at >= seg.end) continue;
            ChunkIndex x;
            if (!readChunkIndex(at, x)) return false;
            use.push_back(x);
            found = true;
        }
        if (!found) return false;
    }
    std::vector<uint8_t> buf;
    for (const ChunkIndex& x : use) {
        for (int64_t at = 0; at < x.count && !cancelled(); at += kIndexPiece) {
            buf.resize((size_t)std::min(kIndexPiece, x.count - at) * x.entrySize);
            if (!readAt(x.entries + at * (int64_t)x.entrySize, buf.data(), buf.size())) break;
            for (size_t i = 0; i < buf.size(); i += x.entrySize) {
                const uint32_t size = rd32(&buf[i + 4]);
                addChunk(x.id, x.base + rd32(&buf[i]), size & 0x7fffffffu,
                         (size & 0x80000000u) ? kKeyNo : kKeyYes, done);
            }
        }
    }
    return !use.empty();
}

// Without an index: chunk by chunk.
void NanoAviFile::scan(int64_t pos, int64_t end) {
    Chunk c;
    int64_t done = 0;
    while (mSamples.size() < kMaxSamples && !cancelled() && chunkAt(pos, end, c)) {
        if (tag4(c.id, "LIST") || tag4(c.id, "RIFF")) { pos += 12; continue; }    // 'rec ' groups
        addChunk(c.id, c.data, c.size, kKeyUnknown, done);
        pos = c.next;
    }
}

// An index that calls no picture a key picture, or every one, says nothing: they are looked at when needed.
void NanoAviFile::forgetUselessKeys() {
    size_t yes = 0, no = 0;
    for (const Sample& s : mSamples) {
        if (s.track != kVideo) continue;
        if (s.key == kKeyYes) yes++;
        else if (s.key == kKeyNo) no++;
    }
    if (yes > 0 && no > 0) return;
    for (Sample& s : mSamples)
        if (s.track == kVideo) s.key = kKeyUnknown;
}

// ---- when they are shown ----

void NanoAviFile::setTimes() {
    double videoLen = 0.0, videoStart = 0.0;
    if (mVideo.present) {
        const Stream& st = mStreams[mVideo.streamIndex];
        double fps = st.scale > 0 ? (double)st.rate / st.scale : 0.0;
        if (fps < kSlowestFps || fps > kFastestFps) fps = mHeaderFps;
        if (fps < kSlowestFps || fps > kFastestFps) fps = 25.0;
        mVideo.fps = fps;
        videoStart = st.start / fps;
        if (videoStart > kMaxStartSec) videoStart = 0.0;
        if (st.units > 0) videoLen = videoStart + (double)st.units / fps;
    }

    // Sound: as its stream header counts, which holds for a changing bit rate too. A header that is far from
    // the pictures' length is wrong when the average bit rate fits it clearly better. Only a little better says
    // nothing: a sound track may end early, and the rate is an average, minutes off in the middle of some films.
    struct Timing { double unit = 0.0, start = 0.0, perByte = 0.0, bytes = 0.0; };
    std::vector<Timing> timing(mPlayable.size());
    double audioLen = 0.0;
    for (const AudioInfo& a : mAudio) {
        const Stream& st = mStreams[a.streamIndex];
        const double tick = st.rate > 0 ? (double)st.scale / st.rate : 0.0;
        const bool sized = st.sampleSize > 0;
        Timing t;
        t.unit = sized ? tick / st.sampleSize : tick;
        t.start = st.start * tick <= kMaxStartSec ? st.start * tick : 0.0;
        double perByte = st.avgBytesPerSec > 0 ? 1.0 / st.avgBytesPerSec : 0.0;
        const double byHeader = (double)(sized ? st.bytes : st.units) * t.unit;
        const double off = fabs(byHeader - videoLen);
        // Neither says anything: PCM's own rate, else the pieces are spread over the pictures' length. With
        // one time for all of them no place in the film could be found.
        if (t.unit <= 0.0 && perByte <= 0.0) {
            if (a.formatTag == 0x0001 && a.sampleRate > 0 && a.blockAlign > 0)
                perByte = 1.0 / ((double)a.sampleRate * a.blockAlign);
            else if (st.bytes > 0)
                perByte = videoLen / (double)st.bytes;
        }
        const double byRate = (double)st.bytes * perByte;
        if (perByte > 0.0 && (t.unit <= 0.0 ||
                              (videoLen > 0.0 && off > videoLen * 0.05 && fabs(byRate - videoLen) < off / 4)))
            t.perByte = perByte;
        if (audioLen <= 0.0) audioLen = t.start + (t.perByte > 0.0 ? byRate : byHeader);
        if (st.track >= 0) timing[st.track] = t;
    }

    for (Sample& s : mSamples) {
        if (s.track == kVideo) {
            s.ptsSec = videoStart + s.ptsSec / mVideo.fps;
            continue;
        }
        Timing& t = timing[s.track];
        s.ptsSec = t.start + (t.perByte > 0.0 ? t.bytes * t.perByte : s.ptsSec * t.unit);
        t.bytes += s.size;
    }
    mDurationSec = videoLen > 0.0 ? videoLen : audioLen;
}

// ---- reading and seeking ----

bool NanoAviFile::readSample(int i, std::vector<uint8_t>& out) const {
    if (i < 0 || i >= (int)mSamples.size() || mSamples[i].size > kMaxSampleBytes) return false;
    out.resize(mSamples[i].size);
    return readAt(mSamples[i].offset, out.data(), out.size());
}

// Whether an MPEG-4 picture can be decoded by itself: its headers come first, or it is an I picture.
bool NanoAviFile::startsWithKey(const Sample& s) const {
    if (!videoMime()) return true;
    uint8_t b[64];
    const size_t n = std::min<size_t>(s.size, sizeof(b));
    if (!readAt(s.offset, b, n)) return false;
    for (size_t p = 0; p + 4 < n; p++) {
        if (b[p] != 0 || b[p + 1] != 0 || b[p + 2] != 1) continue;
        const uint8_t code = b[p + 3];
        if (code == 0xB6) return (b[p + 4] >> 6) == 0;
        if (code <= 0x2F || code == 0xB0 || code == 0xB3) return true;
    }
    return false;
}

int NanoAviFile::audioPlace(int track, double sec, int from) const {
    int best = -1;
    for (int i = std::max(from, 0); i < (int)mSamples.size(); i++) {
        if (mSamples[i].track != track) continue;
        if (best >= 0 && mSamples[i].ptsSec > sec) break;
        best = i;
    }
    return best;
}

NanoAviFile::SoundStart NanoAviFile::soundStart(int track, double sec, int from) const {
    SoundStart s;
    s.first = audioPlace(track, sec, from);
    if (s.first < 0) return s;
    const double at = mSamples[s.first].ptsSec;
    if (at < sec) s.skipFrames = (int64_t)llround((sec - at) * audioFedRate());
    else s.silenceSec = at - sec;
    return s;
}

double NanoAviFile::soundSec(int i) const {
    const Sample& s = mSamples[i];
    for (size_t n = (size_t)i + 1; n < mSamples.size(); n++)
        if (mSamples[n].track == s.track) return std::max(0.0, mSamples[n].ptsSec - s.ptsSec);
    return 0.0;
}

int64_t NanoAviSoundGaps::silenceFor(int64_t bytes, int frameBytes, double guess) {
    constexpr double kFrame = 1536.0;              // what an AC-3 frame decodes to
    constexpr int kLongestFrame = 3840;            // in bytes
    mWaiting += bytes;
    if (!mInGap && mWaiting < (frameBytes > 0 ? frameBytes : kLongestFrame)) return 0;
    const double perByte = frameBytes > 0 ? kFrame / frameBytes : guess;
    const int64_t frames = (int64_t)llround((double)mWaiting * perByte);
    mInGap = true;
    mWaiting = 0;
    return frames;
}

std::vector<NanoAviSoundGaps::Part> NanoAviSoundGaps::place(const std::vector<android::NanoAc3::Gap>& gaps,
                                                            size_t samples, int frameBytes, double guess) {
    std::vector<Part> parts;
    size_t done = 0;
    int64_t silence = 0;
    const auto soundUpTo = [&](size_t to) {
        if (to <= done) return;
        parts.push_back({silence, done, to});
        silence = 0;
        done = to;
        begin();
    };
    for (const android::NanoAc3::Gap& g : gaps) {
        soundUpTo(std::min(g.at, samples));
        silence += silenceFor(g.bytes, frameBytes, guess);
    }
    soundUpTo(samples);
    if (silence > 0) parts.push_back({silence, done, done});
    return parts;
}

NanoAviFile::Place NanoAviFile::seekPlace(double sec, int track, const std::atomic<bool>* cancel) {
    Place at;
    int before = -1;                                                   // the last picture that comes too early
    for (int i = 0; i < (int)mSamples.size() && at.video < 0; i++) {
        if (mSamples[i].track != kVideo) continue;
        if (mSamples[i].ptsSec >= sec - kShownEarly) at.video = i;
        else before = i;
    }
    // In a still scene, and past the last picture, the one on screen is the one before.
    if (before >= 0 && (at.video < 0 || mSamples[at.video].ptsSec > sec + kStillSec)) {
        at.video = before;
        at.held = true;
    }
    int lead = 0, reads = 0;
    for (int i = at.video; i >= 0; i--) {
        Sample& s = mSamples[i];
        if (s.track != kVideo) continue;
        if (s.key == kKeyUnknown) {
            if (++reads > kMaxKeyReads || (cancel && cancel->load())) break;   // from the picture itself
            s.key = startsWithKey(s) ? kKeyYes : kKeyNo;
        }
        if (s.key == kKeyYes) {
            at.video = i;
            at.lead = lead;
            break;
        }
        lead++;
    }
    if (track >= 0) at.audio = audioPlace(track, sec, 0);
    return at;
}

double NanoAviFile::leadPts(double sec, int left) {
    return std::max(0.0, sec - kShownEarly - 0.001 * (left + 1));
}

// ---- the formats ----

const char* NanoAviFile::videoMime() const {
    if (!mVideo.present) return nullptr;
    // The MPEG-4 ASP family.
    static const char* const kMpeg4[] = {"xvid", "divx", "dx50", "dx40", "mp4v", "fmp4", "3iv2", "m4s2", "mp4s",
                                         "blz0", "xvix", "div5", "divf", "rmp4", "sedg", "geox", "mvxm"};
    for (const char* cc : kMpeg4)
        if (!strcmp(mVideo.fourcc, cc)) return "video/mp4v-es";
    // Motion-JPEG (mjpg/jpeg/dmb1) is intentionally left unsupported: this SoC has no runtime
    // MJPEG video MediaCodec. The vendor media_codecs.xml lists OMX.allwinner.video.decoder.mjpeg
    // (mime "video/jpeg") but it is not registered at runtime (createDecoderByType and
    // createCodecByName both fail), so we return nullptr and the caller falls back cleanly
    // rather than spinning up a decoder that cannot exist.
    return nullptr;    // nor DivX 3 (MS-MPEG4) and H.264 in an AVI: the caller falls back
}

bool NanoAviFile::videoCsd(std::vector<uint8_t>& out) const {
    out.clear();
    const std::vector<uint8_t>& csd = mVideo.csd;
    for (size_t p = 0; p + 4 <= csd.size(); p++) {
        if (csd[p] == 0 && csd[p + 1] == 0 && csd[p + 2] == 1) { out = csd; return true; }
    }
    // Most files have the headers only in the first picture, before the picture itself (00 00 01 B6).
    for (int i = 0; i < (int)mSamples.size(); i++) {
        if (mSamples[i].track != kVideo) continue;
        std::vector<uint8_t> f;
        if (!readSample(i, f)) return false;
        for (size_t p = 0; p + 4 <= f.size(); p++) {
            if (f[p] != 0 || f[p + 1] != 0 || f[p + 2] != 1 || f[p + 3] != 0xB6) continue;
            out.assign(f.begin(), f.begin() + (ptrdiff_t)p);
            return p > 0;
        }
        return false;
    }
    return false;
}

void NanoAviFile::pcmTo16(const uint8_t* data, size_t len, int bits, std::vector<int16_t>& out) {
    const size_t width = bits == 8 ? 1 : bits == 24 ? 3 : bits == 32 ? 4 : 2;
    out.resize(len / width);
    for (size_t i = 0; i < out.size(); i++) {
        if (width == 1) out[i] = (int16_t)((data[i] - 128) * 256);                    // the only one without a sign
        else out[i] = (int16_t)rd16(data + i * width + (width - 2));                  // the upper two bytes
    }
}
