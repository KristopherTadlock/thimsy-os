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

// NanoAc3 (nano/NanoAc3.h) on Linux: AC-3 and E-AC-3 on libavcodec's LGPL decoder, instead of the
// vendored liba52 (GPL-2.0) that nano/NanoAc3.cpp wraps on Android (CU-MEDIA-CORE; FEATURE-GAPS
// M-3). NanoAudio (audio/ac3 tracks), NanoAviDemux (AVI's 0x2000 audio) and NanoTsDemux's callers
// use it unchanged: whole sync frames in, interleaved 16-bit stereo out, a partial frame left for
// the next call. The frame lengths come from Ac3Frame.h, as liba52's a52_syncinfo gives them; an
// E-AC-3 frame goes to the decoder with the dependent substreams that follow it.
//
// NanoAc3.h names its state struct a52_state_s (liba52's); liba52 is never linked on Linux
// (NANO_WITH_AC3 stays OFF: cmake/features.d/ac3.cmake refuses it with NANO_WITH_MEDIA), so this
// file defines that struct as its own FFmpeg state. Android keeps NanoAc3.cpp and liba52.
//
// Built with NANO_MEDIA_FFMPEG only; without it NanoAc3.cpp's definitions are the generated inert
// stubs, as before. Written, not compiled yet (decision OA-36).

#ifdef NANO_MEDIA_FFMPEG

#define LOG_TAG "ThimsyMedia"

#include "NanoAc3.h"

#include <stdint.h>
#include <string.h>

#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}

#include <log/log.h>

#include "Ac3Frame.h"

// NanoAc3.h's opaque state, here libavcodec's.
struct a52_state_s {
    AVCodecContext* ctx = nullptr;
    AVPacket* packet = nullptr;
    AVFrame* frame = nullptr;
    SwrContext* swr = nullptr;
    AVChannelLayout swrIn{};
    int swrRate = 0;
    int swrFormat = -1;
    bool loggedError = false;
};

namespace {

void freeState(a52_state_s* s) {
    if (!s) return;
    avcodec_free_context(&s->ctx);
    av_packet_free(&s->packet);
    av_frame_free(&s->frame);
    swr_free(&s->swr);
    av_channel_layout_uninit(&s->swrIn);
    delete s;
}

// One decoded frame as interleaved 16-bit stereo, appended to out.
void appendStereo(a52_state_s* s, const AVFrame* f, std::vector<int16_t>& out) {
    const int inCh = f->ch_layout.nb_channels;
    if (inCh <= 0 || f->sample_rate <= 0 || f->nb_samples <= 0) return;
    AVChannelLayout in{};
    if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
        av_channel_layout_default(&in, inCh);
    } else if (av_channel_layout_copy(&in, &f->ch_layout) < 0) {
        return;
    }
    if (!s->swr || s->swrRate != f->sample_rate || s->swrFormat != f->format ||
        av_channel_layout_compare(&in, &s->swrIn) != 0) {
        swr_free(&s->swr);
        AVChannelLayout stereo{};
        av_channel_layout_default(&stereo, 2);
        int r = swr_alloc_set_opts2(&s->swr, &stereo, AV_SAMPLE_FMT_S16, f->sample_rate, &in,
                                    (enum AVSampleFormat)f->format, f->sample_rate, 0, nullptr);
        av_channel_layout_uninit(&stereo);
        if (r >= 0) r = swr_init(s->swr);
        if (r < 0) {
            swr_free(&s->swr);
            av_channel_layout_uninit(&in);
            return;
        }
        av_channel_layout_uninit(&s->swrIn);
        av_channel_layout_copy(&s->swrIn, &in);
        s->swrRate = f->sample_rate;
        s->swrFormat = f->format;
    }
    av_channel_layout_uninit(&in);
    const int maxOut = swr_get_out_samples(s->swr, f->nb_samples);
    if (maxOut <= 0) return;
    const size_t base = out.size();
    out.resize(base + (size_t)maxOut * 2);
    uint8_t* planes[1] = {reinterpret_cast<uint8_t*>(out.data() + base)};
    const int n = swr_convert(s->swr, planes, maxOut, (const uint8_t**)f->extended_data, f->nb_samples);
    out.resize(base + (size_t)(n > 0 ? n : 0) * 2);
}

void decodeFrames(a52_state_s* s, const uint8_t* data, int size, std::vector<int16_t>& out) {
    av_packet_unref(s->packet);
    if (av_new_packet(s->packet, size) < 0) return;
    memcpy(s->packet->data, data, (size_t)size);
    int r = avcodec_send_packet(s->ctx, s->packet);
    av_packet_unref(s->packet);
    if (r < 0) {
        // A corrupt frame is skipped, as liba52's path skips one a52_frame refuses.
        if (!s->loggedError) ALOGW("NanoAc3: a frame did not decode (%d)", r);
        s->loggedError = true;
        return;
    }
    while (avcodec_receive_frame(s->ctx, s->frame) == 0) {
        appendStereo(s, s->frame, out);
        av_frame_unref(s->frame);
    }
}

}  // namespace

namespace android {

NanoAc3::~NanoAc3() {
    free();
}

bool NanoAc3::init() {
    if (mState) return true;
    // FFmpeg's E-AC-3 decoder takes AC-3 too; the AC-3 one alone if a build lacks it.
    const AVCodec* dec = avcodec_find_decoder(AV_CODEC_ID_EAC3);
    if (!dec) dec = avcodec_find_decoder(AV_CODEC_ID_AC3);
    if (!dec) {
        ALOGW("NanoAc3: this FFmpeg has no AC-3 decoder");
        return false;
    }
    a52_state_s* s = new a52_state_s();
    s->ctx = avcodec_alloc_context3(dec);
    s->packet = av_packet_alloc();
    s->frame = av_frame_alloc();
    if (!s->ctx || !s->packet || !s->frame) {
        freeState(s);
        return false;
    }
    // A/52's own stereo downmix in the decoder, as liba52's A52_STEREO (libswresample downmixes
    // whatever still has more channels).
    AVChannelLayout stereo{};
    av_channel_layout_default(&stereo, 2);
    av_opt_set_chlayout(s->ctx, "downmix", &stereo, AV_OPT_SEARCH_CHILDREN);
    av_channel_layout_uninit(&stereo);
    if (avcodec_open2(s->ctx, dec, nullptr) < 0) {
        ALOGW("NanoAc3: the AC-3 decoder did not open");
        freeState(s);
        return false;
    }
    mState = s;
    return true;
}

void NanoAc3::free() {
    freeState(mState);
    mState = nullptr;
}

int NanoAc3::decode(const uint8_t* data, int len, std::vector<int16_t>& out, int& outRate) {
    mGaps.clear();
    if (!mState || !data || len < 7) return 0;
    if (mResetWanted.exchange(false)) avcodec_flush_buffers(mState->ctx);
    int consumed = 0;
    while (len - consumed >= 7) {
        const uint8_t* buf = data + consumed;
        const int left = len - consumed;
        nanolinux::media::Ac3Header h;
        if (!nanolinux::media::parseAc3Header(buf, left, &h) || h.dependent) {
            addGap(out.size(), 1);
            consumed++;   // not a frame boundary: resync one byte on, as the liba52 one does
            continue;
        }
        if (left < h.frameBytes) break;   // a partial frame: left for the next call
        // An E-AC-3 independent frame goes in with the dependent substreams after it (7.1). A group
        // the buffer cuts short, in a dependent frame or in the header after the last whole frame,
        // stays whole for the next call, as a partial plain frame does. A buffer that ends just
        // after a frame ends the group (TS and Matroska carry whole groups).
        int total = h.frameBytes;
        bool partial = false;
        for (;;) {
            const int rest = left - total;
            if (rest <= 0) break;
            if (h.eac3 && rest < nanolinux::media::kAc3HeaderBytes) {
                partial = true;   // perhaps a dependent frame's first bytes
                break;
            }
            nanolinux::media::Ac3Header d;
            if (!nanolinux::media::parseAc3Header(buf + total, rest, &d) || !d.dependent) break;
            if (rest < d.frameBytes) {
                partial = true;
                break;
            }
            total += d.frameBytes;
        }
        if (partial) break;
        mRate = h.sampleRate;
        outRate = h.sampleRate;
        const size_t before = out.size();
        decodeFrames(mState, buf, total, out);
        if (out.size() == before) addGap(before, total);
        else mFrameBytes = total;
        consumed += total;
    }
    return consumed;
}

}  // namespace android

#endif  // NANO_MEDIA_FFMPEG
