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

// NanoVideoGuard: what NanoVideo decides about a decoder without touching it: how often a clip's
// decoder may be built again, when a silent decoder counts as stalled, whether the sound's clock can be
// followed, whether a picture waits for its time, when a film is over, whether broken sound is fetched
// again, when the next video may take the decoder, how much of a decoded picture its memory really
// holds, and how its samples become colours. And the codec names the library shows. Header only, host-tested
// (test/unit/NanoVideoGuard_test.cpp).
#pragma once

#include <stdint.h>

#include <algorithm>
#include <string>

namespace nanovideo {

constexpr int64_t kSecNs = 1000000000LL;

// How often one clip's decoder may be built again. Each rebuild can cost a whole output pool until the
// clip is closed (Rockchip's codec2 service keeps the old one), so there are two limits:
//  - in a row, given back once pictures have come for kHealthyNs without a gap: one for a picture above
//    720p from the extractor, else four (the third and later try the software decoder);
//  - for the whole clip, never given back: the pools of three 1080p rebuilds, counted in pixels.
class RebuildBudget {
public:
    static constexpr int kInARow = 4;
    static constexpr int kHiResInARow = 1;
    static constexpr int64_t kMaxLostPixels = 3LL * 1920 * 1088;
    static constexpr int64_t kHealthyNs = 3 * kSecNs;
    static constexpr int64_t kGapNs = kSecNs;

    // Takes one rebuild: its number in the row (from 1), or 0 when none is left.
    int take(bool fed, int width, int height) {
        const int64_t px = (int64_t)std::max(width, 1) * std::max(height, 1);
        const int inARow = (!fed && px > 1280 * 720) ? kHiResInARow : kInARow;
        if (inARow_ >= inARow) return 0;
        if (lostPixels_ > 0 && lostPixels_ + px > kMaxLostPixels) return 0;
        lostPixels_ += px;
        lastNs_ = -1;
        return ++inARow_;
    }

    // A picture came out of the decoder.
    void picture(int64_t nowNs) {
        if (inARow_ == 0) return;
        if (lastNs_ < 0 || nowNs - lastNs_ >= kGapNs) runNs_ = nowNs;
        lastNs_ = nowNs;
        if (nowNs - runNs_ >= kHealthyNs) inARow_ = 0;
    }

private:
    int inARow_ = 0;
    int64_t lostPixels_ = 0;
    int64_t lastNs_ = -1;   // the last picture since the rebuild; -1: none yet
    int64_t runNs_ = 0;     // where the pictures without a gap began
};

// How long the decoder has been silent although it had work. Pauses, reads that wait for the network and
// a demuxer with nothing to give are not the decoder's fault and do not count.
class StallClock {
public:
    static constexpr int64_t kFedNs = 4 * kSecNs;
    static constexpr int64_t kExtractorNs = 7 * kSecNs;   // 1080p AVC can be slow to start after a boot
    static constexpr int64_t kDryNs = kSecNs;             // no input for this long: the demuxer has none
    static constexpr int64_t kSlowReadNs = kSecNs / 2;

    explicit StallClock(int64_t nowNs) { emptied(nowNs); }

    // A new or flushed decoder: it has the whole window for its first picture.
    void emptied(int64_t nowNs) { sinceNs_ = inputNs_ = nowNs; gave_ = false; }
    // Playback was paused until now.
    void paused(int64_t nowNs) { sinceNs_ = inputNs_ = nowNs; }
    // The decoder gave something.
    void output(int64_t nowNs) { sinceNs_ = nowNs; gave_ = true; }
    // It told its format.
    void alive(int64_t nowNs) { sinceNs_ = nowNs; }
    // Fed mode, once per round: whether there was input for it. Only a decoder that has given pictures is
    // excused when the input dries up; one that never gave any keeps its window.
    void input(bool have, int64_t nowNs) {
        if (have) inputNs_ = nowNs;
        else if (gave_ && nowNs - inputNs_ > kDryNs) sinceNs_ = nowNs;
    }
    // Reading one sample took this long.
    void read(int64_t tookNs) {
        if (tookNs > kSlowReadNs) sinceNs_ += tookNs;
    }

    static constexpr int64_t windowNs(bool fed) { return fed ? kFedNs : kExtractorNs; }
    bool stalled(int64_t nowNs, bool fed) const { return nowNs - sinceNs_ > windowNs(fed); }

private:
    int64_t sinceNs_ = 0;
    int64_t inputNs_ = 0;
    bool gave_ = false;
};

// Whether the sound's clock can be followed: how far it came over about a second. One that stands or crawls
// belongs to sound that is starved, often because the picture holds up the thread that feeds both.
class SoundClock {
public:
    static constexpr int64_t kLookNs = kSecNs;
    static constexpr double kSlowest = 0.25;   // of the wall clock's speed

    // A seek or a pause: the clock stood because it was told to.
    void restart() { at_ = -1.0; stalled_ = false; }
    // The clock says SEC now.
    bool stalled(double sec, int64_t nowNs) {
        if (at_ < 0.0) {
            at_ = sec; atNs_ = nowNs;
        } else if (nowNs - atNs_ > kLookNs) {
            stalled_ = (sec - at_) / ((double)(nowNs - atNs_) / 1e9) < kSlowest;
            at_ = sec; atNs_ = nowNs;
        }
        return stalled_;
    }

private:
    double at_ = -1.0;   // the last look; below zero: none yet
    int64_t atNs_ = 0;
    bool stalled_ = false;
};

// Whether a picture waits for its time or is shown at once. A broadcast's times can jump, and a clock can be
// the wrong one, so a jump and a long wait are not believed. In a file whose times are the film's own (.avi)
// a jump ahead is a still scene, stored as pictures that were left out: the next picture waits for the sound.
class PicturePace {
public:
    static constexpr double kJumpSec = 0.5;                  // from one picture to the next
    static constexpr int64_t kLateNs = kSecNs / 2;
    static constexpr int64_t kLongestWaitNs = 3 * kSecNs / 2;   // the decoder's few pictures are far less
    static constexpr int64_t kHeldSlackNs = kSecNs / 10;     // a shorter wait is not asked about again

    enum Verdict { kWait = 0, kJump = 2, kLate = 3, kWildAhead = 4 };   // all but kWait: now
    enum Sound { kNoClock, kRuns, kStalled };

    explicit PicturePace(bool filmTime) : filmTime_(filmTime), last_(filmTime ? 0.0 : -1.0) {}

    // The next picture is the one for SEC.
    void seek(double sec) {
        if (filmTime_) { last_ = sec; gapSec_ = 0.0; shown_ = false; }
    }
    // A picture on the way of a paused seek, or its last one.
    void passed(double pts) { step(pts); }
    // A picture that is due in WAITNS. PATIENT: just after a seek the sound may take long to come.
    Verdict next(double pts, int64_t waitNs, Sound sound, bool patient) {
        const double by = step(pts);
        const bool gap = filmTime_ && by > kJumpSec;
        if (sound == kStalled) gapSec_ = 0.0;
        const int64_t longest = kLongestWaitNs + (int64_t)(gapSec_ * 1e9);
        // The picture after a gap can be shown before there is a clock (the film's first one): then the gap
        // is waited out by the first one that has a clock.
        if (!gap && sound == kRuns) gapSec_ = 0.0;
        if (by < -kJumpSec || (by > kJumpSec && !filmTime_)) return kJump;
        if (waitNs < -kLateNs) return kLate;
        if (waitNs > longest && !patient) return kWildAhead;
        return kWait;
    }
    // What is left of the wait for the picture for PTS, REMAINING until now, when the sound's clock says CLOCK
    // (below zero: there is none). A seek moves the picture first, so the wait may have been worked out with
    // the clock of the old place: a jump of a minute ahead held one picture for that minute. Only ever
    // shorter: a clock that stands would hold the picture for good.
    int64_t heldFor(double pts, int64_t remaining, double clock, bool justSought) const {
        if (clock < 0.0)
            return justSought && gapSec_ <= 0.0 && remaining > (int64_t)(kJumpSec * 1e9) ? 0 : remaining;
        const double bySound = (pts - clock) * 1e9;
        if ((double)remaining - bySound <= (double)kHeldSlackNs) return remaining;
        return bySound > 0.0 ? (int64_t)bySound : 0;
    }
    // A wait this long is a still scene: the film goes on in it, and it can be paused.
    bool still(int64_t waitNs) const { return filmTime_ && waitNs > (int64_t)(kJumpSec * 1e9); }
    // The film's time at the moment the picture for PTS is the first one to be paced again (after a pause, a
    // seek or a new decoder). POS: the film's place. In a still scene that was paused, or sought while paused,
    // the picture is far ahead of it. Ask before next(). The first one after a seek is shown at once.
    double anchor(double pts, double pos) const { return filmTime_ && shown_ ? std::min(pts, pos) : pts; }
    double last() const { return last_; }   // the last picture's time; below zero: none yet

private:
    double step(double pts) {
        const double by = last_ < 0.0 ? 0.0 : pts - last_;
        last_ = pts;
        shown_ = true;
        if (filmTime_ && by > kJumpSec) gapSec_ = by;
        return by;
    }

    bool filmTime_;
    double last_;
    bool shown_ = false;    // a picture came since the start or the last seek
    double gapSec_ = 0.0;   // left out before a picture, and not waited out yet
};

// A video file can ask for its picture to be turned when it is shown: a phone held upright films on its side
// and says so in the track ("rotation-degrees", clockwise). A size and a corner below are the stored
// picture's; corners count clockwise from the top left.

// The quarter turns clockwise for that number, 0 to 3. Other angles are not shown, as on Android.
inline int quarterTurns(int degrees) {
    return degrees % 90 == 0 ? ((degrees / 90) % 4 + 4) % 4 : 0;
}

struct ShownSize {
    float w, h;
};
// What a stored picture of W x H takes up on the screen before it is scaled. DAR: its shape when its pixels
// are not square, else 0.
inline ShownSize shownSize(float w, float h, float dar, int turns) {
    if (dar > 0.0f) w = h * dar;
    return turns % 2 != 0 ? ShownSize{h, w} : ShownSize{w, h};
}

// The stored picture's corner that is shown at CORNER.
inline int storedCorner(int corner, int turns) { return (corner + 4 - turns) % 4; }

// A film (.avi) after its last picture: that one stays for its own time, a slide for as long as the others,
// and sound that is longer than the picture plays to its end.
class FilmEnd {
public:
    // POS: the film's place at the last picture. ENDSEC: the film's length.
    FilmEnd(double pos, double endSec) : place_(pos), endSec_(endSec) {}

    // Whether the film is over. CLOCK: the sound's, below zero when there is none to follow (any longer);
    // then PASSEDSEC, the time since the last call, counts.
    bool over(double clock, double passedSec) {
        if (clock >= 0.0) {
            place_ = std::max(place_, clock);
            return false;
        }
        if (place_ < endSec_) place_ += passedSec;
        return place_ >= endSec_;
    }
    double place() const { return place_; }

private:
    double place_;
    double endSec_;
};

// Whether sound with a reader of its own (.mp4, .mkv) is fetched to the picture's place: it fell seconds
// behind after a slow seek, or it broke off in the middle, at a damaged part. PICTURE, SOUND: their places.
// LENGTH: the sound's own length, needed only once it ENDED. BROKEOFF: how often that was tried for this
// title; the file may have no more sound after all.
constexpr int kBrokenSoundTries = 3;
inline bool soundRejoins(double picture, double sound, bool ended, double length, int brokeOff) {
    constexpr double kApartSec = 3.0;
    if (sound <= 0.5 || picture - sound <= kApartSec) return false;
    return !ended || (brokeOff < kBrokenSoundTries && picture < length && sound + kApartSec < length);
}

// Whether the next video may make its decoder. Some devices have one at a time: a decoder made while the
// last one still closes hangs or fails there. FREE: no other is open or closing. SINCE (0: not waiting) is
// the caller's, and is set back when the video may start. A decoder that never finishes closing holds the
// next one up for kDecoderWaitMs only.
constexpr int64_t kDecoderWaitMs = 6000;
inline bool decoderTurn(bool free, int64_t nowMs, int64_t* sinceMs) {
    if (!free) {
        if (*sinceMs == 0) *sinceMs = nowMs;
        if (nowMs - *sinceMs < kDecoderWaitMs) return false;
    }
    *sinceMs = 0;
    return true;
}

// The part of a picture's plane that its memory holds: of COLS x ROWS samples from (OX, OY), in a plane
// of LEN bytes. 0 x 0 when it holds none, or when a value makes no sense. A healthy frame gets all it
// asks for; a crop or stride that a damaged stream made up can never lead past the memory.
struct PlaneFit {
    int cols = 0;
    int rows = 0;
};

inline PlaneFit planeFit(int64_t len, int64_t rowStride, int64_t pixelStride, int64_t ox, int64_t oy,
                         int64_t cols, int64_t rows) {
    PlaneFit fit;
    if (len <= 0 || rowStride <= 0 || pixelStride <= 0 || ox < 0 || oy < 0 || cols <= 0 || rows <= 0) return fit;
    const int64_t first = ox * pixelStride;
    if (first >= rowStride) return fit;
    cols = std::min(cols, (rowStride - 1 - first) / pixelStride + 1);
    const int64_t last = first + (cols - 1) * pixelStride;   // the row's last sample
    if (last >= len) return fit;
    rows = std::min(rows, (len - 1 - last) / rowStride + 1 - oy);
    if (rows <= 0) return fit;
    fit.cols = (int)cols;
    fit.rows = (int)rows;
    return fit;
}

// Whether a video's samples use all of 0 to 255, as some phones and cameras record, and not 16 to 235 (240
// for colour). TOLD: "color-range" in a track's or a decoder's format, 1 full or 2 limited; any other number
// says nothing, and OTHERWISE holds.
inline bool fullRange(int32_t told, bool otherwise) { return told == 1 || (told != 2 && otherwise); }

// RGB = mat * (YCbCr - off), all from 0 to 1. The matrix is stored by columns, as GL takes it.
struct YuvToRgb {
    float mat[9];
    float off[3];
};
// HD: BT.709's colours, else BT.601's.
inline YuvToRgb yuvToRgb(bool full, bool hd) {
    const float y = full ? 1.0f : 255.0f / 219.0f;
    const float c = full ? 1.0f : 255.0f / 224.0f;
    const float ug = hd ? -0.1873f : -0.344136f;
    const float ub = hd ? 1.8556f : 1.772f;
    const float vr = hd ? 1.5748f : 1.402f;
    const float vg = hd ? -0.4681f : -0.714136f;
    return {{y, y, y, 0.0f, ug * c, ub * c, vr * c, vg * c, 0.0f},
            {full ? 0.0f : 16.0f / 255.0f, 128.0f / 255.0f, 128.0f / 255.0f}};
}

// A codec's name as a scan before kVideoMetaVersion 8 kept it when FFmpeg had it and Android no MIME type for
// it ("X-FFMPEG-MJPEG").
inline bool innerCodecName(const std::string& name) { return name.compare(0, 9, "X-FFMPEG-") == 0; }

// Whether a film in the library of a version before 8 is read again: for such a name, or because it has a
// picture and no sound (Linux could not play AMR, an old phone's, and found no sound track).
inline bool codecsStale(const std::string& vcodec, const std::string& acodec) {
    return innerCodecName(vcodec) || innerCodecName(acodec) || (!vcodec.empty() && acodec.empty());
}

// The name the library shows for a track's MIME type.
inline std::string codecShortName(const char* mime) {
    if (!mime) return "";
    std::string m = mime;
    if (m == "video/avc")        return "AVC";
    if (m == "video/hevc")       return "HEVC";
    if (m == "video/x-vnd.on2.vp8") return "VP8";
    if (m == "video/x-vnd.on2.vp9") return "VP9";
    if (m == "video/av01")       return "AV1";
    if (m == "video/mp4v-es")    return "MPEG4";
    if (m == "audio/mp4a-latm")  return "AAC";
    if (m == "audio/mpeg")       return "MP3";
    if (m == "audio/ac3")        return "AC3";
    if (m == "audio/raw")        return "PCM";
    size_t sl = m.find('/');
    std::string s = (sl != std::string::npos) ? m.substr(sl + 1) : m;
    for (auto& c : s) if (c >= 'a' && c <= 'z') c -= 32;
    if (innerCodecName(s)) s.erase(0, 9);
    if (s.compare(0, 4, "PCM_") == 0) return "PCM";   // a camera's, big-endian
    return s;
}

}  // namespace nanovideo
