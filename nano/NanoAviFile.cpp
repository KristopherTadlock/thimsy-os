// NanoAviFile.h's functions, which are Rust: rust/crates/nano-core/src/avi_file.rs.

#include "NanoAviFile.h"

#include <optional>
#include <string>
#include <tuple>

using android::nanoffi::Host;

// Their fields, in the order that Rust has them.
template <class W>
static void wire(W& w, NanoAviFile::AudioInfo& a) {
    w(a.streamIndex, a.formatTag, a.channels, a.sampleRate, a.bitsPerSample, a.blockAlign, a.avgBytesPerSec);
}
template <class W>
static void wire(W& w, NanoAviFile::Sample& s) {
    int key = s.key;
    w(s.offset, s.ptsSec, s.size, s.track, key);
    s.key = (uint8_t)key;
}
template <class W>
static void wire(W& w, NanoAviFile::Place& p) { w(p.video, p.lead, p.held, p.audio); }
template <class W>
static void wire(W& w, NanoAviFile::SoundStart& s) { w(s.first, s.skipFrames, s.silenceSec); }
template <class W>
static void wire(W& w, NanoAviSoundGaps::Part& p) { w(p.silence, p.from, p.to); }
static void wire(android::nanoffi::In& in, NanoAviFile::VideoInfo& v) {
    const std::string fourcc = in.take<std::string>();
    in(v.streamIndex, v.width, v.height, v.fps, v.csd);
    fourcc.copy(v.fourcc, sizeof(v.fourcc) - 1);
}
namespace android {
template <class W>
static void wire(W& w, NanoAc3::Gap& g) { w(g.at, g.bytes); }
}  // namespace android

bool NanoAviFile::open(const std::string& path, const std::atomic<bool>* cancel) {
    close();
    using Opened = std::tuple<std::optional<VideoInfo>, std::vector<AudioInfo>, std::vector<int>, double, int, bool>;
    android::nanoffi::Object file(nano_ffi_avi_new, nano_ffi_avi_free, nullptr);
    const Host host(cancel);
    auto opened = file.call<std::optional<Opened>>(nano_ffi_avi_open, host, path);
    if (!opened) return false;
    std::optional<VideoInfo> video;
    std::tie(video, mAudio, mPlayable, mDurationSec, mSampleCount, mMpeg4) = std::move(*opened);
    if (video) {
        mVideo = std::move(*video);
        mVideo.present = true;
    }
    for (AudioInfo& a : mAudio) a.present = true;
    mFile = std::move(file);
    return true;
}

void NanoAviFile::close() {
    mFile = android::nanoffi::Object();
    mVideo = VideoInfo();
    mAudio.clear();
    mPlayable.clear();
    mDurationSec = 0.0;
    mMpeg4 = false;
    mSampleCount = 0;
    std::vector<Sample>().swap(mSome);
}

int NanoAviFile::fedRate(const AudioInfo& a) {
    if (a.formatTag == 0x2000) return 48000;
    return a.sampleRate > 0 ? a.sampleRate : 48000;
}

const NanoAviFile::AudioInfo& NanoAviFile::audio() const {
    if (!mPlayable.empty()) return mAudio[mPlayable[0]];
    return mAudio.empty() ? mNoAudio : mAudio[0];
}

NanoAviFile::Sample NanoAviFile::sample(int i) const {
    constexpr int kSome = 256;
    if (i < mSomeFrom || i >= mSomeFrom + (int)mSome.size()) {
        mSomeFrom = i - i % kSome;
        mSome = mFile.call<std::vector<Sample>>(nano_ffi_avi_samples, mSomeFrom, kSome);
    }
    return mSome[i - mSomeFrom];
}

bool NanoAviFile::readSample(int i, std::vector<uint8_t>& out) const {
    if (i < 0 || i >= mSampleCount) return false;
    const uint32_t size = sample(i).size;
    if (size > kMaxSampleBytes) return false;
    out.resize(size);
    return mFile.fill(nano_ffi_avi_read, out.data(), out.size(), i) != 0;
}

int NanoAviFile::audioPlace(int track, double sec, int from) const {
    if (!mFile) return -1;
    return mFile.call<int>(nano_ffi_avi_audio_place, track, sec, from);
}

NanoAviFile::SoundStart NanoAviFile::soundStart(int track, double sec, int from) const {
    if (!mFile) return SoundStart();
    return mFile.call<SoundStart>(nano_ffi_avi_sound_start, track, sec, from);
}

double NanoAviFile::soundSec(int i) const { return mFile.call<double>(nano_ffi_avi_sound_seconds, i); }

NanoAviFile::Place NanoAviFile::seekPlace(double sec, int track, const std::atomic<bool>* cancel) {
    if (!mFile) return Place();
    mSome.clear();                   // it may find out which pictures are key pictures
    const Host host(cancel);
    return mFile.call<Place>(nano_ffi_avi_seek_place, host, sec, track);
}

double NanoAviFile::leadPts(double sec, int left) {
    return android::nanoffi::call<double>(nano_ffi_avi_lead_time, sec, left);
}

const char* NanoAviFile::videoMime() const { return mMpeg4 ? "video/mp4v-es" : nullptr; }

bool NanoAviFile::videoCsd(std::vector<uint8_t>& out) const {
    out.clear();
    if (!mFile) return false;
    auto csd = mFile.call<std::optional<std::vector<uint8_t>>>(nano_ffi_avi_video_csd);
    if (csd) out = std::move(*csd);
    return csd.has_value();
}

void NanoAviFile::pcmTo16(const uint8_t* data, size_t len, int bits, std::vector<int16_t>& out) {
    out.resize(len / (bits == 8 ? 1 : bits == 24 ? 3 : bits == 32 ? 4 : 2));
    android::nanoffi::fill(nano_ffi_avi_pcm_to_16, out.data(), out.size() * sizeof(out[0]),
                           android::nanoffi::bytes(data, len), bits);
}

std::vector<NanoAviSoundGaps::Part> NanoAviSoundGaps::place(const std::vector<android::NanoAc3::Gap>& gaps,
                                                            size_t samples, int frameBytes, double guess) {
    auto [now, parts] = android::nanoffi::call<std::pair<NanoAviSoundGaps, std::vector<Part>>>(
            nano_ffi_avi_place_gaps, *this, gaps, samples, frameBytes, guess);
    *this = now;
    return std::move(parts);
}
