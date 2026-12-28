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

// NanoAacDec over a codec that fails as Android's can: configure and start succeed, and it refuses the
// format only afterwards, so that every call on it is an error from then on. FFmpeg's back end refuses at
// start, so media_apps_ffmpeg_test cannot show this. The codec here takes frames and gives no sound.

#include "NanoAacDec.h"

#include <stdint.h>
#include <string.h>
#include <sys/types.h>

#include <vector>

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

#include <gtest/gtest.h>

struct AMediaFormat {
    int configuration = -1;   // the channel configuration in its AudioSpecificConfig
};

struct AMediaCodec {
    bool dead = false;
    uint8_t in[256] = {};
};

namespace {

int gMade = 0;          // codecs, since the test began
int gTaken = 0;         // frames they took
bool gBusy = false;     // no input slot is free

using Bytes = std::vector<uint8_t>;

// `count` ADTS frames of AAC LC at 48 kHz, 50 bytes each. 0 channels: listed inside the frame, as in
// bilingual sound.
constexpr int kFrame = 50;
Bytes frames(int count, int channels) {
    Bytes f((size_t)kFrame, 0x21);
    f[0] = 0xFF;
    f[1] = 0xF1;
    f[2] = (uint8_t)(0x40 | (3 << 2) | (channels >> 2));
    f[3] = (uint8_t)((channels & 3) << 6);
    f[4] = (uint8_t)(kFrame >> 3);
    f[5] = (uint8_t)(((kFrame & 7) << 5) | 0x1F);
    f[6] = 0xFC;
    Bytes all;
    for (int i = 0; i < count; i++) all.insert(all.end(), f.begin(), f.end());
    return all;
}

int decode(android::NanoAacDec& dec, const Bytes& es, int from = 0) {
    std::vector<int16_t> pcm;
    int rate = 0, channels = 2;
    return dec.decode(es.data() + from, (int)es.size() - from, pcm, rate, channels);
}

}  // namespace

const char* AMEDIAFORMAT_KEY_MIME = "mime";
const char* AMEDIAFORMAT_KEY_SAMPLE_RATE = "sample-rate";
const char* AMEDIAFORMAT_KEY_CHANNEL_COUNT = "channel-count";
const char* AMEDIAFORMAT_KEY_CSD_0 = "csd-0";
const char* AMEDIAFORMAT_KEY_PCM_ENCODING = "pcm-encoding";

AMediaFormat* AMediaFormat_new(void) { return new AMediaFormat; }
media_status_t AMediaFormat_delete(AMediaFormat* f) {
    delete f;
    return AMEDIA_OK;
}
bool AMediaFormat_getInt32(AMediaFormat*, const char*, int32_t*) { return false; }
void AMediaFormat_setInt32(AMediaFormat*, const char*, int32_t) {}
void AMediaFormat_setString(AMediaFormat*, const char*, const char*) {}
void AMediaFormat_setBuffer(AMediaFormat* f, const char* name, const void* data, size_t size) {
    if (strcmp(name, AMEDIAFORMAT_KEY_CSD_0) != 0 || size < 2) return;
    f->configuration = (static_cast<const uint8_t*>(data)[1] >> 3) & 0xF;
}

AMediaCodec* AMediaCodec_createDecoderByType(const char*) {
    gMade++;
    return new AMediaCodec;
}
media_status_t AMediaCodec_delete(AMediaCodec* c) {
    delete c;
    return AMEDIA_OK;
}
media_status_t AMediaCodec_configure(AMediaCodec* c, const AMediaFormat* f, ANativeWindow*, AMediaCrypto*, uint32_t) {
    c->dead = f->configuration <= 0;
    return AMEDIA_OK;
}
media_status_t AMediaCodec_start(AMediaCodec*) { return AMEDIA_OK; }
media_status_t AMediaCodec_stop(AMediaCodec*) { return AMEDIA_OK; }
media_status_t AMediaCodec_flush(AMediaCodec*) { return AMEDIA_OK; }
ssize_t AMediaCodec_dequeueInputBuffer(AMediaCodec* c, int64_t) {
    if (c->dead) return AMEDIA_ERROR_UNKNOWN;
    if (gBusy) return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
    return 0;
}
uint8_t* AMediaCodec_getInputBuffer(AMediaCodec* c, size_t, size_t* size) {
    *size = sizeof c->in;
    return c->in;
}
media_status_t AMediaCodec_queueInputBuffer(AMediaCodec*, size_t, off_t, size_t size, uint64_t, uint32_t) {
    if (size > 0) gTaken++;
    return AMEDIA_OK;
}
ssize_t AMediaCodec_dequeueOutputBuffer(AMediaCodec* c, AMediaCodecBufferInfo*, int64_t) {
    if (c->dead) return AMEDIA_ERROR_UNKNOWN;
    return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
}
uint8_t* AMediaCodec_getOutputBuffer(AMediaCodec*, size_t, size_t*) { return nullptr; }
AMediaFormat* AMediaCodec_getOutputFormat(AMediaCodec*) { return nullptr; }
media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec*, size_t, bool) { return AMEDIA_OK; }

TEST(AacDec, ARefusedFormatDoesNotHoldUpTheNextProgramme) {
    // A recording that begins in a bilingual programme and goes on into a stereo one.
    gMade = gTaken = 0;
    gBusy = false;
    Bytes es = frames(20, 0);
    const Bytes stereo = frames(3, 2);
    es.insert(es.end(), stereo.begin(), stereo.end());
    android::NanoAacDec dec;
    const int used = decode(dec, es);
    EXPECT_EQ(used, 20 * kFrame);   // up to the stereo programme, whose sound is the next call's
    EXPECT_EQ(gMade, 1);            // not one codec for each frame it does not take
    EXPECT_EQ(gTaken, 0);
    EXPECT_EQ(decode(dec, es, used), 3 * kFrame);
    EXPECT_EQ(gMade, 2);
    EXPECT_EQ(gTaken, 3);
}

TEST(AacDec, ABusyCodecGetsTheSameFrameLater) {
    gMade = gTaken = 0;
    gBusy = true;
    const Bytes es = frames(3, 2);
    android::NanoAacDec dec;
    EXPECT_EQ(decode(dec, es), 0);
    gBusy = false;
    EXPECT_EQ(decode(dec, es), 3 * kFrame);
    EXPECT_EQ(gMade, 1);
    EXPECT_EQ(gTaken, 3);
}
