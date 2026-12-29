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

// NanoAviFile: how an .avi file is read: its streams, where each picture and piece of sound lies, when it is
// shown, and where a seek starts. Plain C++ without a decoder or a player, so the host tests build it
// (test/unit/NanoAviFile_test.cpp). NanoAviDemux plays with it; the video library takes a film's length and
// size from it.
//
// The file comes from outside, and the library reads every one it finds: no size in it is believed before it
// is held against the file, and what is kept in memory has a limit.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <atomic>
#include <string>
#include <vector>

#include "NanoAc3.h"

class NanoAviFile {
public:
    static constexpr int kVideo = -1;                          // Sample::track of a picture
    static constexpr uint32_t kMaxSampleBytes = 16u << 20;     // a larger picture or piece of sound is damage
    static constexpr size_t kMaxSamples = 2000000;             // about 8 hours; 48 MB

    struct VideoInfo {
        bool present = false;
        int streamIndex = -1;        // AVI stream number (the NN in 'NNdc')
        char fourcc[5] = {0};        // biCompression / fccHandler, lowercased (e.g. "xvid")
        int width = 0, height = 0;
        double fps = 0.0;
        std::vector<uint8_t> csd;    // what follows the BITMAPINFOHEADER (the MPEG-4 VOL, or nothing)
    };
    struct AudioInfo {
        bool present = false;
        int streamIndex = -1;
        int formatTag = 0;           // 1 PCM, 0x55 MP3, 0x2000 AC-3; an extensible header gives what is in it
        int channels = 0;
        int sampleRate = 0;
        int bitsPerSample = 0;
        int blockAlign = 0;
        int avgBytesPerSec = 0;
    };

    enum Key : uint8_t { kKeyNo = 0, kKeyYes, kKeyUnknown };

    // One picture or piece of sound, in the order of the file.
    struct Sample {
        int64_t offset;              // in the file
        double ptsSec;
        uint32_t size;
        int16_t track;               // kVideo, or the sound track (0 to audioTrackCount() - 1)
        uint8_t key;                 // Key; pictures only
    };

    NanoAviFile() = default;
    ~NanoAviFile() { close(); }
    NanoAviFile(const NanoAviFile&) = delete;
    NanoAviFile& operator=(const NanoAviFile&) = delete;

    // Reads the headers and the index (without one, every chunk's header). False when it is no AVI with
    // anything in it. A long film without an index takes minutes on a slow card: once `cancel` is set the
    // reading stops and the answer is false.
    bool open(const std::string& path, const std::atomic<bool>* cancel = nullptr);
    void close();
    bool isOpen() const { return mFd >= 0; }

    const VideoInfo& video() const { return mVideo; }          // the first picture stream
    const AudioInfo& audio() const;                            // the first sound that can be played, else the first
    double durationSec() const { return mDurationSec; }

    // The sound tracks that can be played (PCM, MP3, AC-3). All have the output rate of the first one: the
    // output is opened once for a film, so a track of another rate is left out.
    int audioTrackCount() const { return (int) mPlayable.size(); }
    const AudioInfo& audioTrack(int track) const { return mAudio[mPlayable[track]]; }
    int audioFedRate() const { return fedRate(audio()); }      // AC-3 always decodes to 48 kHz

    int sampleCount() const { return (int) mSamples.size(); }
    const Sample& sample(int i) const { return mSamples[i]; }
    bool readSample(int i, std::vector<uint8_t>& out) const;   // false: not there, or too large to be true

    // Where playing from `sec` starts.
    struct Place {
        int video = -1;              // the key picture to decode from; -1: no pictures
        int lead = 0;                // so many pictures from there on are only decoded for the one at `sec`
        bool held = false;           // that one is from before `sec` and still on screen then: it gets the time `sec`
        int audio = -1;              // the piece of `track` with `sec` in it, else its first; -1: it has none
    };
    // `cancel`: ends the look for a key picture early.
    Place seekPlace(double sec, int track, const std::atomic<bool>* cancel = nullptr);
    // The last piece of `track` from sample `from` on that begins by `sec`, else the first one from there; -1.
    int audioPlace(int track, double sec, int from) const;
    // How the sound of `track` starts at `sec`; its pieces before sample `from` are not looked at.
    struct SoundStart {
        int first = -1;              // the first piece to decode; -1: none is left
        int64_t skipFrames = 0;      // of what it decodes to, from before `sec`
        double silenceSec = 0.0;     // it begins so much later
    };
    SoundStart soundStart(int track, double sec, int from) const;
    // How long sample `i`, a piece of sound, is: up to the next of its track. 0 for the last one.
    double soundSec(int i) const;
    // The time a lead-in picture is given, `left` of them to come, this one included: just before `sec`, a
    // millisecond apart, so that they pass as fast as they decode and a paused seek does not stop at one.
    static double leadPts(double sec, int left);

    // The AMediaCodec mime for the pictures, or nullptr when there is no decoder for them here.
    const char* videoMime() const;
    // The MPEG-4 headers for the decoder: from the stream's format, else from the first picture.
    bool videoCsd(std::vector<uint8_t>& out) const;

    // PCM of 8, 16, 24 or 32 bits as 16-bit.
    static void pcmTo16(const uint8_t* data, size_t len, int bits, std::vector<int16_t>& out);

private:
    static constexpr int kNoTrack = -2;                        // a stream that is not played

    enum StreamKind : uint8_t { STREAM_NONE = 0, STREAM_VIDEO, STREAM_AUDIO };
    struct Stream {
        StreamKind kind = STREAM_NONE;
        int track = kNoTrack;
        uint32_t scale = 0, rate = 0, start = 0, sampleSize = 0;   // from strh
        int blockAlign = 0, avgBytesPerSec = 0;                    // sound
        std::vector<int64_t> indexes;                              // OpenDML: where its ix## chunks are
        int64_t units = 0, bytes = 0;                              // counted so far
    };
    // One 'movi' list. A film over 1 GB has several, each in a RIFF of its own.
    struct Segment {
        int64_t begin = 0, end = 0;                                // its chunks
        int64_t idx1 = 0, idx1Size = 0;
    };
    struct Chunk {
        uint8_t id[4] = {0};
        uint32_t size = 0;
        int64_t data = 0, next = 0;
    };
    struct ChunkIndex {                                            // an ix## chunk
        uint8_t id[4] = {0};                                       // of the chunks in it
        int64_t base = 0, entries = 0, count = 0;
        size_t entrySize = 0;
    };

    bool readAt(int64_t off, void* buf, size_t n) const;
    bool idAt(int64_t off, const uint8_t* id) const;
    bool chunkAt(int64_t pos, int64_t end, Chunk& out) const;
    void parseHdrl(int64_t pos, int64_t end);
    void parseStrl(int64_t pos, int64_t end);
    void choosePlayable();
    void indexSegment(const Segment& seg);
    bool indexFromIdx1(const Segment& seg, int64_t& done);
    bool indexFromIx(const Segment& seg, int64_t& done);
    bool readChunkIndex(int64_t pos, ChunkIndex& out);
    void scan(int64_t pos, int64_t end);
    Stream* streamOf(const uint8_t* id);
    void addChunk(const uint8_t* id, int64_t data, uint32_t size, uint8_t key, int64_t& done);
    void forgetUselessKeys();
    void setTimes();
    bool startsWithKey(const Sample& s) const;
    bool cancelled() const { return mCancel && mCancel->load(std::memory_order_relaxed); }
    static bool playable(const AudioInfo& a);
    static int fedRate(const AudioInfo& a);

    int mFd = -1;
    const std::atomic<bool>* mCancel = nullptr;                    // open()'s, while it runs
    int64_t mFileSize = 0;
    double mHeaderFps = 0.0;                                       // avih
    std::vector<Stream> mStreams;
    std::vector<Segment> mSegments;
    VideoInfo mVideo;
    std::vector<AudioInfo> mAudio;                                 // every sound stream
    std::vector<int> mPlayable;                                    // the ones that are tracks
    AudioInfo mNoAudio;
    double mDurationSec = 0.0;
    std::vector<Sample> mSamples;
};

// AC-3 sound that is damaged in the file: the bytes no frame was found in become silence of their length, or
// all sound after them would run ahead of the picture. Counted in the bytes the decoder reports (NanoAc3::gaps)
// and not in the file's times, which in some films are only an average. What the decoder itself made silent is
// in its PCM and is not counted again.
//
// Less than a frame before the next good one is no damage: a seek and a cut in the film land inside a frame.
class NanoAviSoundGaps {
public:
    // What to play: `silence` frames, then the samples [from, to) of the PCM.
    struct Part {
        int64_t silence;
        size_t from, to;
    };
    // The sound starts anew somewhere in the same track.
    void begin() { mWaiting = 0; mInGap = false; }
    // One decode(): its gaps, the samples it gave (two to a frame of sound) and NanoAc3::frameBytes() after it.
    // `guess`: frames of sound to a byte by the file's times, for a gap before the first good AC-3 frame.
    std::vector<Part> place(const std::vector<android::NanoAc3::Gap>& gaps, size_t samples, int frameBytes,
                            double guess);

private:
    int64_t silenceFor(int64_t bytes, int frameBytes, double guess);

    int64_t mWaiting = 0;            // bytes of a gap that is not a frame long so far
    bool mInGap = false;             // it was, and no frame has come since
};
