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
    if (mVideoSink) mVideoSink->flushFed(0.0);   // while paused the queue stays full and the join would never end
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

void NanoAviDemux::feedPcmBlocking(const int16_t* pcm, size_t nSamples) {
    if (!mAudioSink) return;
    size_t off = 0;
    if (mSkipFrames > 0) {
        const size_t frames = (size_t) std::min<int64_t>(mSkipFrames, (int64_t) (nSamples / 2));
        mSkipFrames -= (int64_t) frames;
        off = frames * 2;
    }
    int full = 0;
    while (off < nSamples && !mStop.load() && mPendSeek.load() < 0.0) {
        size_t w = mAudioSink->feedPcm(pcm + off, nSamples - off);
        off += w;
        mFedSamples += (int64_t) w;
        if (w != 0) { full = 0; continue; }
        usleep(2000);                      // ring full: let the AAudio callback drain
        // The ring is held until the first picture. A file with seconds of audio before the pictures
        // the decoder still needs for it would wait here for ever.
        if (++full == 1000) mAudioSink->drainPreroll();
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
        if (!pcm.empty()) audioFeedStereo(pcm.data(), pcm.size(), 2);  // liba52 emits interleaved stereo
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
            }
            AMediaCodecBufferInfo info; ssize_t oi;
            while ((oi = AMediaCodec_dequeueOutputBuffer(mMp3Codec, &info, 0)) >= 0) {
                if (info.size > 0) {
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

void NanoAviDemux::audioBegin(double sec, int from) {
    const SoundStart s = soundStart(mTrack, sec, from);
    mAudioFirst = s.first;
    mAudioLast = s.first < 0 ? -1 : audioLast(mTrack);
    mAudioEnded = false;
    mSkipFrames = s.skipFrames;
    mSilenceAt = sec; mSilenceTo = sec + s.silenceSec;
    mFedAt = sec; mFedSamples = 0;
}

void NanoAviDemux::audioSilence(double until) {
    until = std::min(until, mSilenceTo);
    if (!mAudioSink || until <= mSilenceAt) return;
    const int rate = audioFedRate();
    int64_t frames = (int64_t) std::llround((until - mSilenceAt) * rate);
    mSilenceAt = until;
    static const int16_t kZero[2048] = {0};
    while (frames > 0 && !mStop.load() && mPendSeek.load() < 0.0) {
        const int64_t n = std::min<int64_t>(frames, 1024);
        feedPcmBlocking(kZero, (size_t) n * 2);
        frames -= n;
    }
}

// The new track goes on where the last one was fed to, so the picture is not touched; what the ring still
// holds of the last one plays first. Counted in what the sink got: the last track's decoder can still hold
// its newest chunk, which goes with it, and the sound's clock counts the same way.
void NanoAviDemux::audioSwitch(int track, int next) {
    if (!mAudioSink || track == mTrack) return;
    double sec = mFedAt + (double) (mFedSamples / 2) / audioFedRate();
    if (mAudioSink->ended()) {                                // silent since then: from the picture on
        if (mVideoSink) sec = std::max(sec, mVideoSink->position());
        mAudioSink->seekFed(sec);
    } else {
        mAudioSink->moreFed();
    }
    audioCloseDecoder();
    mTrack = track;
    audioOpenDecoder();
    audioBegin(sec, next);
}

void NanoAviDemux::workerFunc(double startSec) {
    Place at;
    int i = 0, lead = 0;
    bool held = false;
    double from = 0.0;
    // The picture starts at the key picture before `sec`, the audio at `sec` itself.
    auto go = [&](double sec) {
        from = sec;
        at = seekPlace(sec, mAudioSink ? mTrack : -1, &mStop);
        lead = at.lead;
        held = at.held;
        audioBegin(sec, at.audio);
        i = at.video < 0 ? 0 : at.audio < 0 ? at.video : std::min(at.video, at.audio);
    };
    go(startSec);
    std::vector<uint8_t> buf;
    while (!mStop.load()) {
        const int track = mPendTrack.exchange(-1);
        if (track >= 0) audioSwitch(track, i);
        double sk = mPendSeek.exchange(-1.0);
        if (sk >= 0.0) {
            go(sk);
            if (mVideoSink) mVideoSink->flushFed(sk);
            if (mAudioSink) { mAudioSink->seekFed(sk); mAc3Buf.clear(); if (mAc3) mAc3->reset(); if (mMp3Codec) AMediaCodec_flush(mMp3Codec); }
        }
        // The sound can end long before the picture, which then goes by itself.
        if (mAudioSink && !mAudioEnded && i > mAudioLast) { mAudioSink->endFed(); mAudioEnded = true; }
        if (i >= sampleCount()) {
            // The end: stay for a repeat or a seek back, as the .ts demuxer does.
            if (mVideoSink) mVideoSink->feedVideoEos();
            while (!mStop.load() && mPendSeek.load() < 0.0) usleep(10000);
            continue;
        }
        const Sample& s = sample(i);
        if (s.track == kVideo) {
            if (i >= at.video) {
                const double pts = lead > 0 ? leadPts(from, lead) : held ? from : s.ptsSec;
                if (lead > 0) { lead--; }
                else { held = false; audioSilence(pts); }
                if (readSample(i, buf) && !buf.empty()) {
                    // Blocks while the sink's bounded queue is full (back-pressure); false = teardown.
                    if (!mVideoSink->feedVideo(buf.data(), buf.size(), (int64_t)(pts * 1e6))) break;
                }
            }
        } else if (mAudioSink && s.track == mTrack && mAudioFirst >= 0 && i >= mAudioFirst) {
            audioSilence(mSilenceTo);
            if (readSample(i, buf) && !buf.empty()) audioDecodeSample(buf.data(), buf.size());
        }
        i++;
    }
}
