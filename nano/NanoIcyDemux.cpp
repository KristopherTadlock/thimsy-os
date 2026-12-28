/*
 * Copyright (C) 2026 GammaOS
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

#include "NanoIcyDemux.h"
#include "NanoHls.h"
#include "NanoAudio.h"
#include "NanoAudioCore.h"    // float samples as 16-bit
#include "NanoMediaFetch.h"   // the probe's request and sniff, a station's pages and frames (CU-MEDIA-APPS)

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

#include <android/log.h>
#define DLOGI(...) __android_log_print(ANDROID_LOG_INFO, "GammaOSNano", __VA_ARGS__)
#define DLOGW(...) __android_log_print(ANDROID_LOG_WARN, "GammaOSNano", __VA_ARGS__)

namespace android {

// ---- probe -----------------------------------------------------------------
NanoIcyDemux::Codec NanoIcyDemux::probe(const std::string& url, const std::function<bool()>& cancel,
                                        std::string* playUrl) {
    const mediafetch::Station s = mediafetch::askStation(url, cancel);
    *playUrl = s.url;
    if (s.hls) return kHls;
    switch (s.sniff) {
        case mediafetch::IcySniff::kOgg: return kOgg;
        case mediafetch::IcySniff::kAac: return kAac;
        default: return kUnknown;   // MP3 / unknown -> stays on the AMediaExtractor path, as HLS does
    }
}

// ---------------------------------------------------------------------------
NanoIcyDemux::NanoIcyDemux(const std::string& url, NanoAudioPlayer* sink, Codec codec)
    : mUrl(url), mSink(sink), mCodec(codec) {}

NanoIcyDemux::~NanoIcyDemux() {
    requestStop();
    if (mHls) mHls->requestStop();   // unblock a worker parked in readBytes
    if (mThread.joinable()) mThread.join();
    if (mHls) { delete mHls; mHls = nullptr; }
}

bool NanoIcyDemux::start() {
    mHls = new NanoHls(mUrl, /*directHint=*/true);
    if (!mHls->start()) { delete mHls; mHls = nullptr; return false; }
    mThread = std::thread(&NanoIcyDemux::workerFunc, this);
    return true;
}

void NanoIcyDemux::requestStop() { mStop.store(true); if (mHls) mHls->requestStop(); }

void NanoIcyDemux::workerFunc() {
    if (mCodec == kOgg) runOgg();
    else if (mCodec == kAac) runAac();
    // Never produced audio (codec unsupported / stream died before the first frame) and not a
    // user teardown: surface the failure so the UI shows "Could not open this station."
    if (mStop.load() || !mSink) return;
    if (!mFedOpen) mSink->markOpenFailed();
    else mSink->endFed();   // the station ended: the player connects again or stops, not silence for good
}

// ---- byte reader over the NanoHls stream -----------------------------------
bool NanoIcyDemux::readBytes(uint8_t* dst, size_t n) {
    size_t got = 0;
    while (got < n) {
        if (mStop.load()) return false;
        ssize_t r = mHls->readAt((off64_t)(mReadOff + got), dst + got, n - got);
        if (r <= 0) return false;   // EOS / stop
        got += (size_t)r;
    }
    mReadOff += (int64_t)n;
    return true;
}

bool NanoIcyDemux::nextFramed(mediafetch::Framed (*find)(const uint8_t*, size_t), std::vector<uint8_t>& out) {
    size_t skipped = 0;
    for (;;) {
        const mediafetch::Framed f = find(mHeld.data(), mHeld.size());
        if (f.size > 0) out.assign(mHeld.begin() + f.skip, mHeld.begin() + f.skip + f.size);
        mHeld.erase(mHeld.begin(), mHeld.begin() + f.skip + f.size);
        if (f.size > 0) return true;
        skipped += f.skip;
        if (skipped > 1 << 20) return false;   // ~1MB of garbage: give up
        const size_t had = mHeld.size();
        mHeld.resize(f.want);
        if (!readBytes(mHeld.data() + had, f.want - had)) return false;
    }
}

// ---- Ogg packets -----------------------------------------------------------
bool NanoIcyDemux::oggNextPacket(std::vector<uint8_t>& out) {
    using Page = mediafetch::OggPages::Page;
    std::vector<uint8_t> page;
    for (;;) {
        if (!mOggPkts.empty()) { out = std::move(mOggPkts.front()); mOggPkts.pop_front(); return true; }
        if (mStop.load() || !nextFramed(mediafetch::nextOggPage, page)) return false;
        const Page of = mOggPages.next((page[5] & 0x02) != 0, mediafetch::le32(&page[14]));
        if (of == Page::kLost) return false;
        if (of == Page::kOther) continue;
        mOggNewSong = of == Page::kNewSong;
        if (mOggNewSong) mOggAccum.clear();   // what the last song's last page left open
        if (!mediafetch::addOggPackets(page.data(), &mOggAccum, &mOggPkts)) return false;
        if (mOggNewSong) return false;   // its first header waits in the queue for runOggSong
    }
}

// ---- AMediaCodec helpers ---------------------------------------------------
void* NanoIcyDemux::openCodec(const char* mime, int sampleRate, int channels,
                              const uint8_t* csd0, size_t csd0n,
                              const uint8_t* csd1, size_t csd1n,
                              const uint8_t* csd2, size_t csd2n) {
    AMediaFormat* fmt = AMediaFormat_new();
    AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, sampleRate > 0 ? sampleRate : 48000);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, channels > 0 ? channels : 2);
    if (csd0 && csd0n) AMediaFormat_setBuffer(fmt, AMEDIAFORMAT_KEY_CSD_0, csd0, csd0n);
    if (csd1 && csd1n) AMediaFormat_setBuffer(fmt, AMEDIAFORMAT_KEY_CSD_1, csd1, csd1n);
    if (csd2 && csd2n) AMediaFormat_setBuffer(fmt, AMEDIAFORMAT_KEY_CSD_2, csd2, csd2n);
    AMediaCodec* c = AMediaCodec_createDecoderByType(mime);
    if (!c) { DLOGW("NanoIcy: no decoder for %s", mime); AMediaFormat_delete(fmt); return nullptr; }
    media_status_t st = AMediaCodec_configure(c, fmt, nullptr, nullptr, 0);
    AMediaFormat_delete(fmt);
    if (st != AMEDIA_OK) { DLOGW("NanoIcy: configure %s failed (%d)", mime, (int)st); AMediaCodec_delete(c); return nullptr; }
    if (AMediaCodec_start(c) != AMEDIA_OK) { DLOGW("NanoIcy: start %s failed", mime); AMediaCodec_delete(c); return nullptr; }
    mPcmEnc = 2;   // until this decoder says otherwise
    DLOGI("NanoIcy: codec %s started (%dHz x%d)", mime, sampleRate, channels);
    return c;
}

void NanoIcyDemux::pcmToSink(const uint8_t* data, size_t bytes, int pcmEncoding) {
    if (!mFedOpen || bytes == 0) return;
    const int16_t* s;
    size_t nSamples;
    if (pcmEncoding == 4) {   // PCM_FLOAT -> int16
        size_t nf = bytes / sizeof(float);
        mConv.resize(nf);
        const float* fp = reinterpret_cast<const float*>(data);
        for (size_t i = 0; i < nf; i++) mConv[i] = nanoaudio::pcmFromFloat(fp[i]);
        s = mConv.data(); nSamples = nf;
    } else {
        s = reinterpret_cast<const int16_t*>(data); nSamples = bytes / sizeof(int16_t);
    }
    size_t off = 0;
    while (off < nSamples && !mStop.load()) {
        size_t w = mSink->feedPcm(s + off, nSamples - off);
        off += w;
        if (w == 0) usleep(5000);   // ring full: pace
    }
    if (mOutChans > 0) mFramesFed += (int64_t)(nSamples / (size_t)mOutChans);
}

bool NanoIcyDemux::codecFeed(void* codecV, const uint8_t* au, size_t n, bool eos) {
    AMediaCodec* codec = static_cast<AMediaCodec*>(codecV);
    if (n == 0 && !eos) return true;
    // Errors in a row. A decoder that has died answers every call with one: the station ends there, and
    // the player connects again.
    for (int errors = 0; errors <= 20 && !mStop.load();) {
        const ssize_t ib = AMediaCodec_dequeueInputBuffer(codec, 5000);
        if (ib >= 0) {
            size_t cap = 0;
            uint8_t* in = AMediaCodec_getInputBuffer(codec, (size_t)ib, &cap);
            const bool fits = in && n <= cap;
            if (fits && n > 0) memcpy(in, au, n);
            // One that is too large is left out: a part of one can stop a decoder for good.
            if (!fits && !eos) DLOGW("NanoIcy: %zu bytes do not fit the decoder's %zu", n, cap);
            const int64_t pts = mOutRate > 0 ? (mFramesFed * 1000000LL / mOutRate) : 0;
            if (AMediaCodec_queueInputBuffer(codec, (size_t)ib, 0, fits ? n : 0, (uint64_t)pts,
                                             eos ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0) == AMEDIA_OK) {
                drainCodec(codec, false);
                return !mStop.load();
            }
        }
        if (ib != AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            errors++;
            usleep(5000);
        }
        drainCodec(codec, false);
    }
    if (!mStop.load()) DLOGW("NanoIcy: the decoder no longer answers");
    return false;
}

void NanoIcyDemux::closeCodec(void* codecV, bool playOut) {
    AMediaCodec* codec = static_cast<AMediaCodec*>(codecV);
    if (playOut && codecFeed(codec, nullptr, 0, true)) drainCodec(codec, true);
    AMediaCodec_stop(codec);
    AMediaCodec_delete(codec);
}

void NanoIcyDemux::drainCodec(void* codecV, bool toEos) {
    AMediaCodec* codec = static_cast<AMediaCodec*>(codecV);
    int waits = 0;   // in a row
    for (;;) {
        if (mStop.load()) return;
        AMediaCodecBufferInfo info;
        ssize_t ob = AMediaCodec_dequeueOutputBuffer(codec, &info, toEos ? 5000 : 0);
        if (ob >= 0) {
            waits = 0;
            if (info.size > 0) {
                size_t osz = 0;
                uint8_t* out = AMediaCodec_getOutputBuffer(codec, (size_t)ob, &osz);
                if (out) pcmToSink(out + info.offset, (size_t)info.size, mPcmEnc);
            }
            bool eos = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
            AMediaCodec_releaseOutputBuffer(codec, (size_t)ob, false);
            if (eos) return;
        } else if (ob == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat* of = AMediaCodec_getOutputFormat(codec);
            if (of) {
                int32_t r = 0, c = 0, enc = 0;
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_SAMPLE_RATE, &r);
                AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &c);
                if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_PCM_ENCODING, &enc)) mPcmEnc = enc;
                AMediaFormat_delete(of);
                if (r > 0 && c > 0 && (r != mOutRate || c != mOutChans || !mFedOpen)) {
                    mOutRate = r; mOutChans = c;
                    DLOGI("NanoIcy: output format %dHz x%d (enc %d)", r, c, mPcmEnc);
                    if (!mSink->openFed(r, c)) {   // nothing to play it on
                        mSink->markOpenFailed();
                        requestStop();
                        return;
                    }
                    if (mCodecLabel[0]) mSink->setCodecLabel(mCodecLabel);   // badge (openFed cleared meta)
                    mFedOpen = true;   // and it plays, when play() was asked for (not when paused meanwhile)
                }
            }
        } else if (ob == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            continue;
        } else if (!toEos || ob != AMEDIACODEC_INFO_TRY_AGAIN_LATER || ++waits >= 100) {
            return;   // nothing ready; at the end: an error, or half a second without the rest
        }
    }
}

// ---- Ogg pipeline (Vorbis / Opus / FLAC-in-Ogg) ----------------------------
void NanoIcyDemux::runOgg() {
    do runOggSong(); while (mOggNewSong && !mStop.load());
}

// One song: its headers, a decoder for them, and its packets, to the end of the stream or the next song's
// first page (mOggNewSong). The sound goes on in the same output unless the rate or the channels change.
void NanoIcyDemux::runOggSong() {
    mOggNewSong = false;
    std::vector<uint8_t> p0;
    if (!oggNextPacket(p0)) return;

    const char* mime = nullptr;
    std::vector<uint8_t> csd0, csd1, csd2;
    int rate = 48000, ch = 2;
    bool flac = false;

    if (p0.size() >= 16 && p0[0] == 0x01 && memcmp(&p0[1], "vorbis", 6) == 0) {
        mime = "audio/vorbis"; mCodecLabel = "OGG";
        ch = p0[11];
        rate = (int)mediafetch::le32(&p0[12]);
        csd0 = p0;                                   // identification header
        std::vector<uint8_t> p1, p2;
        if (!oggNextPacket(p1)) return;              // comment header (skipped)
        if (!oggNextPacket(p2)) return;              // setup header
        csd1 = p2;
    } else if (p0.size() >= 19 && memcmp(&p0[0], "OpusHead", 8) == 0) {
        mime = "audio/opus"; mCodecLabel = "OPUS";
        ch = p0[9];
        rate = 48000;                                // Opus always decodes at 48k
        int preskip = (int)p0[10] | ((int)p0[11] << 8);
        csd0 = p0;
        int64_t delayNs = (int64_t)preskip * 1000000000LL / 48000;
        int64_t prerollNs = 80000000LL;             // 80 ms
        csd1.assign((uint8_t*)&delayNs, (uint8_t*)&delayNs + 8);
        csd2.assign((uint8_t*)&prerollNs, (uint8_t*)&prerollNs + 8);
        std::vector<uint8_t> tags;
        if (!oggNextPacket(tags)) return;            // OpusTags (skipped)
    } else if (p0.size() >= 51 && p0[0] == 0x7F && memcmp(&p0[1], "FLAC", 4) == 0) {
        flac = true;
        mime = "audio/flac"; mCodecLabel = "FLAC";   // device decoder = c2.android.flac.decoder (audio/flac)
        csd0.assign(p0.begin() + 9, p0.begin() + 51);   // "fLaC" + STREAMINFO metadata block (4 + 34)
        csd0[4] |= 0x80;                             // the only block the decoder is given: the last one
        const uint8_t* si = &csd0[8];                // STREAMINFO payload
        rate = ((int)si[10] << 12) | ((int)si[11] << 4) | ((int)si[12] >> 4);
        ch = (((int)si[12] >> 1) & 0x7) + 1;
    } else {
        DLOGW("NanoIcy: unrecognized Ogg codec");
        return;
    }

    // The first sound; FLAC's other headers (comments, a cover) stand before it.
    std::vector<uint8_t> pkt;
    do {
        if (!oggNextPacket(pkt)) return;
    } while (flac && !mediafetch::isFlacFrame(pkt));

    void* codec = openCodec(mime, rate, ch,
                            csd0.empty() ? nullptr : csd0.data(), csd0.size(),
                            csd1.empty() ? nullptr : csd1.data(), csd1.size(),
                            csd2.empty() ? nullptr : csd2.data(), csd2.size());
    if (!codec) return;

    const bool vorbis = !strcmp(mime, "audio/vorbis");
    bool alive;
    do {
        // Android's Vorbis decoder takes a packet's last 4 bytes for the number of samples left on its page,
        // which the platform's extractor puts there: -1, not known. Without them it cuts the sound short, and
        // a packet of silence, smaller than that, stops it.
        if (vorbis && !pkt.empty()) pkt.insert(pkt.end(), 4, 0xFF);
        alive = codecFeed(codec, pkt.data(), pkt.size(), false);
    } while (alive && oggNextPacket(pkt));
    closeCodec(codec, alive);
}

// ---- ADTS AAC pipeline -----------------------------------------------------
void NanoIcyDemux::runAac() {
    static const int kRates[] = {96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000};
    mCodecLabel = "AAC";
    void* codec = nullptr;
    mediafetch::AdtsFrame opened;   // what the decoder was opened for
    std::vector<uint8_t> frame;
    bool alive = true;
    while (alive && nextFramed(mediafetch::nextAdtsFrame, frame)) {
        mediafetch::AdtsFrame f;
        mediafetch::readAdts(frame.data(), &f);
        if (codec && !mediafetch::sameAdts(f, opened)) {   // another source took the station over
            closeCodec(codec, true);
            codec = nullptr;
        }
        if (!codec) {
            uint8_t asc[2];
            asc[0] = (uint8_t)(((f.profile + 1) << 3) | (f.rateIndex >> 1));
            asc[1] = (uint8_t)(((f.rateIndex & 1) << 7) | (f.channels << 3));
            codec = openCodec("audio/mp4a-latm", kRates[f.rateIndex], f.channels ? f.channels : 2, asc, 2,
                              nullptr, 0, nullptr, 0);
            if (!codec) return;
            opened = f;
        }
        alive = codecFeed(codec, frame.data() + f.head, frame.size() - f.head, false);
    }
    if (codec) closeCodec(codec, alive);
}

} // namespace android
