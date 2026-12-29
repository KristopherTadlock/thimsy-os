// NanoAviDemux - plays an .avi file: see NanoAviDemux.h. NanoAviFile reads the container.
#include "NanoAviDemux.h"

#include "NanoVideo.h"
#include "NanoAudio.h"
#include "NanoAc3.h"
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstring>

void NanoAviDemux::stop() {
    mStop = true;
    if (mWorker.joinable()) mWorker.join();
    audioCloseDecoder();
    mVideoSink = nullptr; mAudioSink = nullptr;
    mStop = false;
}
void NanoAviDemux::seekWorker(double sec) {
    if (mVideoSink) mVideoSink->flushFed(sec);   // first: once the worker has seen the seek it feeds the new place
    mPendSeek.store(sec);
}
void NanoAviDemux::selectAudio(int track) {
    if (track >= 0 && track < audioTrackCount()) mPendTrack.store(track);
}

bool NanoAviDemux::start(NanoVideo* video, android::NanoAudioPlayer* audio, double startSec) {
    if (!isOpen() || !video) return false;
    stop();
    mStop = false; mPendSeek = -1.0; mPendTrack = -1; mTrack = 0;
    mVideoSink = video; mAudioSink = audioTrackCount() > 0 ? audio : nullptr;
    if (mAudioSink) audioOpenDecoder();
    mWorker = std::thread([this, startSec]{ workerFunc(startSec); });
    return true;
}

void NanoAviDemux::audioOpenDecoder() {
    const AudioInfo& a = audioTrack(mTrack);
    mMp3Ch = a.channels > 0 ? a.channels : 2;
    if (a.formatTag == 0x0055) {                 // MP3 -> NDK audio/mpeg decoder
        mMp3Codec = AMediaCodec_createDecoderByType("audio/mpeg");
        if (mMp3Codec) {
            AMediaFormat* f = AMediaFormat_new();
            AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, "audio/mpeg");
            AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, a.sampleRate > 0 ? a.sampleRate : 44100);
            AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, mMp3Ch);
            if (AMediaCodec_configure(mMp3Codec, f, nullptr, nullptr, 0) != AMEDIA_OK ||
                AMediaCodec_start(mMp3Codec) != AMEDIA_OK) {
                AMediaCodec_delete(mMp3Codec); mMp3Codec = nullptr;
            }
            AMediaFormat_delete(f);
        }
    } else if (a.formatTag == 0x2000) {          // AC-3 -> liba52
        mAc3 = new android::NanoAc3();
        if (!mAc3->init()) { delete mAc3; mAc3 = nullptr; }
    }
    // PCM (0x0001): no decoder state needed.
}

void NanoAviDemux::audioCloseDecoder() {
    if (mMp3Codec) { AMediaCodec_stop(mMp3Codec); AMediaCodec_delete(mMp3Codec); mMp3Codec = nullptr; }
    if (mAc3) { delete mAc3; mAc3 = nullptr; }
    mAc3Buf.clear();
}

// The MP3 decoder died, mostly of a damaged piece, and nothing brings it back: a new one goes on with sample
// `from`. What was lost is silence, so that the rest keeps its time. When one after the other dies the sound is
// over, until a seek or another track.
void NanoAviDemux::audioNewDecoder(int from) {
    constexpr int kDeadInARow = 20;
    const double sec = audioFedTo();
    audioCloseDecoder();
    if (++mDeadDecoders < kDeadInARow) audioOpenDecoder();
    audioBegin(sec, from);
}

void NanoAviDemux::feedPcmBlocking(const int16_t* pcm, size_t nSamples) {
    if (!mAudioSink) return;
    size_t off = 0;
    if (mSkipFrames > 0) {
        const size_t frames = (size_t) std::min<int64_t>(mSkipFrames, (int64_t) (nSamples / 2));
        mSkipFrames -= (int64_t) frames;
        off = frames * 2;
    }
    while (off < nSamples && !mStop.load() && mPendSeek.load() < 0.0) {
        size_t w = mAudioSink->feedPcm(pcm + off, nSamples - off);
        off += w;
        mFedSamples += (int64_t) w;
        if (w != 0) continue;
        // Ring full: let the AAudio callback drain. It is held until the first picture, and for that one
        // the decoder may need pictures that come after these seconds of audio.
        feedPictures();
        usleep(2000);
    }
}

void NanoAviDemux::feedSilence(int64_t frames) {
    static const int16_t kZero[2048] = {0};
    while (frames > 0 && !mStop.load() && mPendSeek.load() < 0.0) {
        const int64_t n = std::min<int64_t>(frames, 1024);
        feedPcmBlocking(kZero, (size_t) n * 2);
        frames -= n;
    }
}

// The fed ring is always opened stereo (matching the .ts path); up-mix mono here.
void NanoAviDemux::audioFeedStereo(const int16_t* pcm, size_t nSamples, int chIn) {
    if (nSamples == 0) return;
    if (chIn == 2) { feedPcmBlocking(pcm, nSamples); return; }
    if (chIn == 1) {
        std::vector<int16_t> st(nSamples * 2);
        for (size_t i = 0; i < nSamples; i++) { st[2*i] = pcm[i]; st[2*i+1] = pcm[i]; }
        feedPcmBlocking(st.data(), st.size());
        return;
    }
    // >2ch: take the first two channels.
    size_t frames = nSamples / chIn;
    std::vector<int16_t> st(frames * 2);
    for (size_t f = 0; f < frames; f++) { st[2*f] = pcm[f*chIn]; st[2*f+1] = pcm[f*chIn + 1]; }
    feedPcmBlocking(st.data(), st.size());
}

void NanoAviDemux::audioDecodeSample(const uint8_t* data, size_t len) {
    if (!mAudioSink || len == 0) return;
    const AudioInfo& a = audioTrack(mTrack);
    int tag = a.formatTag;
    if (tag == 0x0001) {                              // PCM
        const int ch = a.channels > 0 ? a.channels : 1;
        if (a.bitsPerSample == 0 || a.bitsPerSample == 16) {
            audioFeedStereo((const int16_t*)data, len / 2, ch);
        } else {
            std::vector<int16_t> pcm;
            pcmTo16(data, len, a.bitsPerSample, pcm);
            audioFeedStereo(pcm.data(), pcm.size(), ch);
        }
    } else if (tag == 0x2000) {                       // AC-3 via liba52
        if (!mAc3) return;
        mAc3Buf.insert(mAc3Buf.end(), data, data + len);
        std::vector<int16_t> pcm; int rate = 48000;
        int consumed = mAc3->decode(mAc3Buf.data(), (int)mAc3Buf.size(), pcm, rate);
        if (consumed > 0) mAc3Buf.erase(mAc3Buf.begin(), mAc3Buf.begin() + consumed);
        const int piece = mSound - 1;                 // mSound is already the one after it
        const double guess = mAc3->gaps().empty() ? 0.0 : soundSec(piece) * audioFedRate() / sample(piece).size;
        for (const NanoAviSoundGaps::Part& p :
             mAc3Gaps.place(mAc3->gaps(), pcm.size(), mAc3->frameBytes(), guess)) {
            feedSilence(p.silence);
            audioFeedStereo(pcm.data() + p.from, p.to - p.from, 2);    // liba52 emits interleaved stereo
        }
    } else if (tag == 0x0055) {                       // MP3 via AMediaCodec
        if (!mMp3Codec) return;
        size_t inOff = 0;
        // Feed this chunk (it may exceed one input buffer) and drain whatever PCM is ready.
        while (inOff < len && !mStop.load() && mPendSeek.load() < 0.0) {
            ssize_t ii = AMediaCodec_dequeueInputBuffer(mMp3Codec, 5000);
            if (ii >= 0) {
                size_t cap = 0; uint8_t* ib = AMediaCodec_getInputBuffer(mMp3Codec, ii, &cap);
                size_t put = (cap && len - inOff > cap) ? cap : (len - inOff);
                if (ib && put) memcpy(ib, data + inOff, put);
                inOff += put;
                AMediaCodec_queueInputBuffer(mMp3Codec, ii, 0, put, 0, 0);
            } else if (ii != AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
                audioNewDecoder(inOff == 0 ? mSound - 1 : mSound);   // mSound is already the one after this
                return;
            } else {
                feedPictures();
            }
            AMediaCodecBufferInfo info; ssize_t oi;
            while ((oi = AMediaCodec_dequeueOutputBuffer(mMp3Codec, &info, 0)) >= 0) {
                if (info.size > 0) {
                    mDeadDecoders = 0;
                    size_t osz = 0; uint8_t* ob = AMediaCodec_getOutputBuffer(mMp3Codec, oi, &osz);
                    if (ob) audioFeedStereo((const int16_t*)(ob + info.offset), info.size / 2, mMp3Ch);
                }
                AMediaCodec_releaseOutputBuffer(mMp3Codec, oi, false);
            }
            if (oi == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                AMediaFormat* of = AMediaCodec_getOutputFormat(mMp3Codec);
                int32_t c = 0; if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &c) && c > 0) mMp3Ch = c;
                AMediaFormat_delete(of);
            }
        }
    }
}

double NanoAviDemux::audioFedTo() const {
    return mFedAt + (double) (mFedSamples / 2) / audioFedRate();
}

void NanoAviDemux::audioBegin(double sec, int from) {
    const SoundStart s = soundStart(mTrack, sec, from);
    // Without a decoder it counts as over: nothing would hold back the reading of all of it.
    const int tag = mAudioSink ? audioTrack(mTrack).formatTag : 0;
    const bool decodes = tag == 0x0055 ? mMp3Codec != nullptr : tag == 0x2000 ? mAc3 != nullptr : true;
    mSound = s.first < 0 || !decodes ? sampleCount() : s.first;
    mAudioEnded = false;
    mSkipFrames = s.skipFrames;
    mSilenceFrames = (int64_t) std::llround(s.silenceSec * audioFedRate());
    mFedAt = sec; mFedSamples = 0;
    mAc3Gaps.begin();
}

// The new track goes on where the last one was fed to, so the picture is not touched; what the ring still
// holds of the last one plays first. Counted in what the sink got: the last track's decoder can still hold
// its newest chunk, which goes with it, and the sound's clock counts the same way.
void NanoAviDemux::audioSwitch(int track) {
    if (!mAudioSink || track == mTrack) return;
    double sec = audioFedTo();
    if (mAudioSink->ended()) {                                // silent since then: from the picture on
        if (mVideoSink) sec = std::max(sec, mVideoSink->position());
        mAudioSink->seekFed(sec);
    } else {
        mAudioSink->moreFed();
    }
    audioCloseDecoder();
    mTrack = track;
    mDeadDecoders = 0;
    audioOpenDecoder();
    audioBegin(sec, 0);
}

bool NanoAviDemux::feedSound() {
    if (!mAudioSink || mAudioEnded) return false;
    if (mSilenceFrames > 0) {
        const int64_t n = std::min<int64_t>(mSilenceFrames, 1024);
        feedSilence(n);
        mSilenceFrames -= n;
        return true;
    }
    while (mSound < sampleCount() && sample(mSound).track != mTrack) mSound++;
    if (mSound >= sampleCount()) {                            // it can end long before the picture
        mAudioSink->endFed();
        mAudioEnded = true;
        return false;
    }
    const int i = mSound++;
    if (!readSample(i, mSoundData)) audioLost(i);
    else if (!mSoundData.empty()) audioDecodeSample(mSoundData.data(), mSoundData.size());
    return true;
}

// A bad spot on the card or the disc. Without the silence the rest of the sound would run ahead of the picture.
void NanoAviDemux::audioLost(int i) {
    const uint32_t size = sample(i).size;
    if (size > kMaxSampleBytes) return;                       // its length is not true either
    const AudioInfo& a = audioTrack(mTrack);
    if (a.formatTag == 0x0055) {
        feedSilence((int64_t) std::llround(soundSec(i) * audioFedRate()));
        return;
    }
    mSoundData.assign(size, a.formatTag == 0x0001 && a.bitsPerSample == 8 ? 0x80 : 0);   // 8 bits have no sign
    audioDecodeSample(mSoundData.data(), mSoundData.size());
}

void NanoAviDemux::feedPictures() {
    // A few at a time: on the way from a key picture the decoder takes them as fast as they come, and the
    // audio must not wait for all of them.
    for (int n = 0; n < 8 && !mStop.load() && mPendSeek.load() < 0.0; n++) {
        if (mPictureData.empty()) {
            while (mPicture < sampleCount() && sample(mPicture).track != kVideo) mPicture++;
            if (mPicture >= sampleCount()) {
                // Told at once, or the decoder would keep the last pictures it holds back.
                if (!mPicturesEnded) mVideoSink->feedVideoEos();
                mPicturesEnded = true;
                return;
            }
            const double pts = mLead > 0 ? leadPts(mFrom, mLead) : mHeld ? mFrom : sample(mPicture).ptsSec;
            if (mLead > 0) mLead--;
            else mHeld = false;
            mPicturePtsUs = (int64_t) (pts * 1e6);
            if (!readSample(mPicture++, mPictureData)) mPictureData.clear();
            if (mPictureData.empty()) continue;
        }
        if (!mVideoSink->tryFeedVideo(mPictureData.data(), mPictureData.size(), mPicturePtsUs)) return;
        mPictureData.clear();
    }
}

void NanoAviDemux::go(double sec) {
    const Place at = seekPlace(sec, mAudioSink ? mTrack : -1, &mStop);
    mPicture = at.video < 0 ? sampleCount() : at.video;
    mLead = at.lead;
    mHeld = at.held;
    mFrom = sec;
    mPictureData.clear();
    mPicturesEnded = false;
    mDeadDecoders = 0;
    if (mAudioSink && !mMp3Codec && !mAc3) audioOpenDecoder();   // it was given up before this place
    audioBegin(sec, at.audio);
}

void NanoAviDemux::workerFunc(double startSec) {
    go(startSec);
    while (!mStop.load()) {
        const int track = mPendTrack.exchange(-1);
        if (track >= 0) audioSwitch(track);
        double sk = mPendSeek.exchange(-1.0);
        if (sk >= 0.0) {
            go(sk);
            mVideoSink->flushFed(sk);
            if (mAudioSink) { mAudioSink->seekFed(sk); mAc3Buf.clear(); if (mAc3) mAc3->reset(); if (mMp3Codec) AMediaCodec_flush(mMp3Codec); }
        }
        feedPictures();
        // Without sound, or after it, the pictures go by themselves. At the end this stays for a repeat or a
        // seek back, as the .ts demuxer does.
        if (!feedSound()) usleep(10000);
    }
}
