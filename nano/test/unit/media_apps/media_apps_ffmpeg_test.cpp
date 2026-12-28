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

// The media apps on the Linux media back end, on the host (CU-MEDIA-APPS): the NDK calls Nano's music,
// video, IPTV and radio players make (compat/src/ndk_media_ffmpeg.cpp), on fixtures this test writes
// with the host FFmpeg's encoders:
//
//   - the file format's tags as the music scanner and Android's NDK give them (title, artist, album,
//     track, year, album artist, composer, disc, date, compilation) and the embedded cover as the
//     "albumart" buffer;
//   - an audio seek as NanoAudio makes it (seekTo PREVIOUS_SYNC on its cached extractor, a new
//     codec, flush): the first sample holds the target and the sound from there is what is left;
//   - the DSi Menu Music's WAV (16-bit PCM, "audio/raw", the raw-PCM codec) and its loop by seek(0);
//   - a streaming custom data source as NanoHls is to the extractor (no size, short reads, reads
//     with nothing yet): AAC in MPEG-TS (IPTV's audio), MP3 (a radio station), H.264 in MPEG-TS;
//   - NanoHls itself (nano/NanoHls.cpp over Linux's Http) feeding the extractor: an HLS list of
//     MPEG-TS segments, and a Shoutcast MP3 station, from a loopback server;
//   - NanoAacDec (a .ts track's AAC) across a change of the sound's format.
//
// A case whose encoder or muxer the host FFmpeg lacks is skipped, or fails with THIMSY_NEED_FFMPEG=1
// (as on GitHub). Hardware decoding is off. Built by media_apps.mk only when pkg-config finds FFmpeg
// 6.1 or later, with NANO_MEDIA_FFMPEG.

#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/frame.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
}

#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaDataSource.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>

#include "NanoAacDec.h"
#include "NanoHls.h"
#include "NanoMediaFetch.h"
#include "compat_test_util.h"
#include "media/HwDecode.h"
#include "route_server.h"

// The NDK's buffer getter: the back end defines it (the stub header does not declare it).
extern "C" bool AMediaFormat_getBuffer(AMediaFormat* format, const char* name, void** data, size_t* size);

using media_apps_test::Reply;
using media_apps_test::RouteServer;

namespace {

// A 1x1 PNG, the cover written into the fixtures.
const uint8_t kCover[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00,
        0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x04, 0x00, 0x00, 0x00, 0xb5, 0x1c, 0x0c, 0x02, 0x00,
        0x00, 0x00, 0x0b, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0x64, 0x60, 0x00, 0x00, 0x00, 0x06, 0x00,
        0x02, 0x30, 0x81, 0xd0, 0x2f, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

// The extractor's seek modes: NanoAudio passes PREVIOUS_SYNC; NEXT_SYNC is the NDK's 1, which the
// stub header does not name (Nano never passes it).
constexpr SeekMode kPreviousSync = AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC;
constexpr SeekMode kNextSync = static_cast<SeekMode>(1);

// --- fixtures ----------------------------------------------------------------------------------

bool encodeAndWrite(AVCodecContext* enc, AVFormatContext* oc, AVStream* st, AVFrame* frame) {
    if (avcodec_send_frame(enc, frame) < 0) return false;
    AVPacket* pkt = av_packet_alloc();
    bool ok = pkt != nullptr;
    while (ok) {
        const int r = avcodec_receive_packet(enc, pkt);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
        if (r < 0) {
            ok = false;
            break;
        }
        av_packet_rescale_ts(pkt, enc->time_base, st->time_base);
        pkt->stream_index = st->index;
        if (av_interleaved_write_frame(oc, pkt) < 0) ok = false;
    }
    av_packet_free(&pkt);
    return ok;
}

enum AVSampleFormat sampleFormatFor(const char* name) {
    const std::string n = name;
    if (n == "flac" || n == "mp2" || n == "pcm_s16le") return AV_SAMPLE_FMT_S16;
    return AV_SAMPLE_FMT_FLTP;   // aac, libmp3lame
}

struct Tone {
    std::vector<const char*> encoders;
    const char* format = nullptr;   // the muxer, or null for the path's extension
    int rate = 48000;
    int channels = 2;
    double seconds = 1.0;
    std::map<std::string, std::string> tags;
    bool cover = false;             // an attached PNG (ID3 APIC, FLAC PICTURE)
};

// A 440 Hz tone, with the first encoder this FFmpeg has; false when it has none. Any later error fails
// the test.
bool writeTone(const std::string& path, const Tone& t) {
    const AVCodec* codec = nullptr;
    for (const char* e : t.encoders) {
        codec = avcodec_find_encoder_by_name(e);
        if (codec) break;
    }
    AVFormatContext* oc = nullptr;
    if (!codec || avformat_alloc_output_context2(&oc, nullptr, t.format, path.c_str()) < 0 || !oc) {
        compat_test::cannotEncode(path);
        return false;
    }
    for (const auto& kv : t.tags) av_dict_set(&oc->metadata, kv.first.c_str(), kv.second.c_str(), 0);
    AVStream* st = avformat_new_stream(oc, nullptr);
    AVCodecContext* enc = avcodec_alloc_context3(codec);
    AVStream* pic = nullptr;
    if (t.cover && st) {
        pic = avformat_new_stream(oc, nullptr);
        if (pic) {
            pic->disposition = AV_DISPOSITION_ATTACHED_PIC;
            pic->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
            pic->codecpar->codec_id = AV_CODEC_ID_PNG;
            pic->codecpar->width = 1;
            pic->codecpar->height = 1;
            pic->time_base = AVRational{1, 90000};
        }
    }
    AVFrame* f = av_frame_alloc();
    bool ok = st && enc && f && (!t.cover || pic);
    if (ok) {
        enc->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
        if (oc->oformat->flags & AVFMT_GLOBALHEADER) enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        enc->sample_fmt = sampleFormatFor(codec->name);
        enc->sample_rate = t.rate;
        av_channel_layout_default(&enc->ch_layout, t.channels);
        enc->bit_rate = 128000;
        enc->time_base = AVRational{1, t.rate};
        ok = avcodec_open2(enc, codec, nullptr) >= 0 && avcodec_parameters_from_context(st->codecpar, enc) >= 0;
    }
    if (ok) {
        st->time_base = enc->time_base;
        ok = avio_open(&oc->pb, path.c_str(), AVIO_FLAG_WRITE) >= 0 && avformat_write_header(oc, nullptr) >= 0;
    }
    if (ok && pic) {
        // The picture first: the MP3 and FLAC muxers hold the audio until it is written.
        AVPacket* p = av_packet_alloc();
        ok = p && av_new_packet(p, (int)sizeof(kCover)) >= 0;
        if (ok) {
            memcpy(p->data, kCover, sizeof(kCover));
            p->stream_index = pic->index;
            p->flags |= AV_PKT_FLAG_KEY;
            ok = av_interleaved_write_frame(oc, p) >= 0;
        }
        av_packet_free(&p);
    }
    if (ok) {
        const int frameSize = enc->frame_size > 0 ? enc->frame_size : 1024;
        f->nb_samples = frameSize;
        f->format = enc->sample_fmt;
        f->sample_rate = t.rate;
        av_channel_layout_copy(&f->ch_layout, &enc->ch_layout);
        ok = av_frame_get_buffer(f, 0) >= 0;
        const int64_t total = (int64_t)(t.rate * t.seconds);
        for (int64_t pos = 0; ok && pos < total; pos += frameSize) {
            ok = av_frame_make_writable(f) >= 0;
            for (int i = 0; ok && i < frameSize; i++) {
                const float v = 0.4f * (float)sin(2.0 * M_PI * 440.0 * (double)(pos + i) / t.rate);
                for (int c = 0; c < t.channels; c++) {
                    if (f->format == AV_SAMPLE_FMT_S16) {
                        reinterpret_cast<int16_t*>(f->data[0])[i * t.channels + c] = (int16_t)(v * 32767.0f);
                    } else {
                        reinterpret_cast<float*>(f->extended_data[c])[i] = v;
                    }
                }
            }
            f->pts = pos;
            if (ok) ok = encodeAndWrite(enc, oc, st, f);
        }
        if (ok) ok = encodeAndWrite(enc, oc, st, nullptr) && av_write_trailer(oc) == 0;
    }
    av_frame_free(&f);
    avcodec_free_context(&enc);
    if (oc->pb) avio_closep(&oc->pb);
    avformat_free_context(oc);
    if (!ok) ADD_FAILURE() << "cannot make " << path;   // the encoder is there: no reason to skip
    return ok;
}

// frames frames of a moving 64x48 gradient in H.264, in the path's container; false without libx264.
// Any later error fails the test.
bool writeVideo(const std::string& path, int frames) {
    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    AVFormatContext* oc = nullptr;
    if (!codec || avformat_alloc_output_context2(&oc, nullptr, nullptr, path.c_str()) < 0 || !oc) {
        compat_test::cannotEncode(path);
        return false;
    }
    AVStream* st = avformat_new_stream(oc, nullptr);
    AVCodecContext* enc = avcodec_alloc_context3(codec);
    AVFrame* f = av_frame_alloc();
    bool ok = st && enc && f;
    if (ok) {
        enc->width = 64;
        enc->height = 48;
        enc->pix_fmt = AV_PIX_FMT_YUV420P;
        enc->time_base = AVRational{1, 25};
        enc->framerate = AVRational{25, 1};
        enc->gop_size = 5;
        enc->max_b_frames = 0;
        av_opt_set(enc->priv_data, "x264-params", "scenecut=0", 0);   // key frames at every fifth only
        if (oc->oformat->flags & AVFMT_GLOBALHEADER) enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        ok = avcodec_open2(enc, codec, nullptr) >= 0 && avcodec_parameters_from_context(st->codecpar, enc) >= 0;
    }
    if (ok) {
        st->time_base = enc->time_base;
        ok = avio_open(&oc->pb, path.c_str(), AVIO_FLAG_WRITE) >= 0 && avformat_write_header(oc, nullptr) >= 0;
    }
    if (ok) {
        f->format = AV_PIX_FMT_YUV420P;
        f->width = 64;
        f->height = 48;
        ok = av_frame_get_buffer(f, 0) >= 0;
    }
    for (int n = 0; ok && n < frames; n++) {
        ok = av_frame_make_writable(f) >= 0;
        for (int y = 0; ok && y < 48; y++)
            for (int x = 0; x < 64; x++) f->data[0][y * f->linesize[0] + x] = (uint8_t)(x * 3 + y + n * 4);
        for (int y = 0; ok && y < 24; y++) {
            for (int x = 0; x < 32; x++) {
                f->data[1][y * f->linesize[1] + x] = 128;
                f->data[2][y * f->linesize[2] + x] = 128;
            }
        }
        f->pts = n;
        if (ok) ok = encodeAndWrite(enc, oc, st, f);
    }
    if (ok) ok = encodeAndWrite(enc, oc, st, nullptr) && av_write_trailer(oc) == 0;
    av_frame_free(&f);
    avcodec_free_context(&enc);
    if (oc->pb) avio_closep(&oc->pb);
    avformat_free_context(oc);
    if (!ok) ADD_FAILURE() << "cannot make " << path;   // the encoder is there: no reason to skip
    return ok;
}

// --- the NDK calls, as Nano makes them ----------------------------------------------------------

AMediaExtractor* openFile(const std::string& path) {
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return nullptr;
    struct stat st;
    fstat(fd, &st);
    AMediaExtractor* ex = AMediaExtractor_new();
    const media_status_t r = AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size);
    close(fd);
    if (r != AMEDIA_OK) {
        AMediaExtractor_delete(ex);
        return nullptr;
    }
    return ex;
}

int findTrack(AMediaExtractor* ex, const char* prefix, std::string* mime) {
    for (size_t i = 0; i < AMediaExtractor_getTrackCount(ex); i++) {
        AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, i);
        const char* m = nullptr;
        const bool hit = AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &m) && m && strncmp(m, prefix, strlen(prefix)) == 0;
        if (hit && mime) *mime = m;
        AMediaFormat_delete(f);
        if (hit) return (int)i;
    }
    return -1;
}

struct Decoded {
    int rate = 0, channels = 0;
    int64_t samples = 0;   // audio frames (per channel)
    int pictures = 0;
    bool eos = false;
};

// Feeds every sample of the selected track and drains the codec, as NanoAudio's decode thread does.
Decoded runCodec(AMediaExtractor* ex, AMediaCodec* codec) {
    Decoded d;
    bool inputDone = false;
    for (int guard = 0; guard < 40000 && !d.eos; guard++) {
        if (!inputDone) {
            const ssize_t ib = AMediaCodec_dequeueInputBuffer(codec, 2000);
            if (ib >= 0) {
                size_t cap = 0;
                uint8_t* in = AMediaCodec_getInputBuffer(codec, (size_t)ib, &cap);
                const ssize_t n = in ? AMediaExtractor_readSampleData(ex, in, cap) : -1;
                if (n < 0) {
                    AMediaCodec_queueInputBuffer(codec, (size_t)ib, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                    inputDone = true;
                } else {
                    const int64_t t = AMediaExtractor_getSampleTime(ex);
                    AMediaCodec_queueInputBuffer(codec, (size_t)ib, 0, (size_t)n, t < 0 ? 0 : (uint64_t)t, 0);
                    AMediaExtractor_advance(ex);
                }
            }
        }
        AMediaCodecBufferInfo info;
        const ssize_t ob = AMediaCodec_dequeueOutputBuffer(codec, &info, 2000);
        if (ob == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat* of = AMediaCodec_getOutputFormat(codec);
            int32_t v = 0;
            if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_SAMPLE_RATE, &v)) d.rate = v;
            if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &v)) d.channels = v;
            AMediaFormat_delete(of);
        } else if (ob >= 0) {
            if (info.size > 0) {
                if (d.channels > 0) d.samples += info.size / 2 / d.channels;
                else d.pictures++;
            }
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) d.eos = true;
            AMediaCodec_releaseOutputBuffer(codec, (size_t)ob, false);
        } else if (ob != AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            break;
        }
    }
    return d;
}

// Decodes the selected track from where the extractor stands, with a new codec flushed first, as
// NanoAudio's decode thread starts after a seek.
Decoded decodeFromHere(AMediaExtractor* ex, int track, const std::string& mime) {
    Decoded d;
    AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, (size_t)track);
    AMediaCodec* c = AMediaCodec_createDecoderByType(mime.c_str());
    if (c && AMediaCodec_configure(c, f, nullptr, nullptr, 0) == AMEDIA_OK && AMediaCodec_start(c) == AMEDIA_OK) {
        AMediaCodec_flush(c);
        d = runCodec(ex, c);
    }
    if (c) {
        AMediaCodec_stop(c);
        AMediaCodec_delete(c);
    }
    AMediaFormat_delete(f);
    return d;
}

// A live source as NanoHls is to the extractor: no size, at most 1316 bytes a read (seven TS
// packets), and every third read finds nothing yet.
struct Feed {
    std::vector<uint8_t> data;
    int calls = 0;
};

ssize_t feedReadAt(void* user, off64_t offset, void* buffer, size_t size) {
    Feed* f = static_cast<Feed*>(user);
    if (offset < 0 || (size_t)offset >= f->data.size()) return -1;   // the end
    if (++f->calls % 3 == 0) return 0;
    const size_t n = std::min(std::min(size, (size_t)1316), f->data.size() - (size_t)offset);
    memcpy(buffer, f->data.data() + offset, n);
    return (ssize_t)n;
}
ssize_t feedSize(void*) { return -1; }
void feedClose(void*) {}

std::vector<uint8_t> readBytes(const std::string& path) {
    const std::string s = compat_test::readFile(path);
    return std::vector<uint8_t>(s.begin(), s.end());
}

class MediaAppsTest : public compat_test::StoreTest {
 protected:
    void SetUp() override {
        compat_test::StoreTest::SetUp();
        ASSERT_EQ(property_set(nanolinux::media::kHwdecKey, "off"), 0);
        android::NanoHls::setTempDir(dir_.path());
    }

    // Opens `data` through a streaming custom source and returns the extractor (null on failure).
    AMediaExtractor* openStreaming(Feed* feed) {
        source_ = AMediaDataSource_new();
        AMediaDataSource_setUserdata(source_, feed);
        AMediaDataSource_setReadAt(source_, feedReadAt);
        AMediaDataSource_setGetSize(source_, feedSize);
        AMediaDataSource_setClose(source_, feedClose);
        AMediaExtractor* ex = AMediaExtractor_new();
        if (AMediaExtractor_setDataSourceCustom(ex, source_) != AMEDIA_OK) {
            AMediaExtractor_delete(ex);
            return nullptr;
        }
        return ex;
    }

    void TearDown() override {
        if (source_) AMediaDataSource_delete(source_);
        source_ = nullptr;
    }

    AMediaDataSource* source_ = nullptr;
};

}  // namespace

TEST_F(MediaAppsTest, FileFormatTagsAndCover) {
    const std::string path = dir_ / "tagged.mp3";
    Tone t;
    t.encoders = {"libmp3lame"};
    t.rate = 44100;
    t.cover = true;
    t.tags = {{"title", "Thimsy Tone"}, {"artist", "Thimsy"}, {"album", "Tones"}, {"album_artist", "Various"},
              {"composer", "Nano"}, {"disc", "2/3"}, {"track", "5/12"}, {"date", "2004-05-06"},
              {"compilation", "1"}, {"genre", "Game"}};
    if (!writeTone(path, t)) GTEST_SKIP();
    AMediaExtractor* ex = openFile(path);
    ASSERT_TRUE(ex != nullptr);
    // The cover is no track (as on Android): one audio track only.
    EXPECT_EQ(AMediaExtractor_getTrackCount(ex), 1u);
    AMediaFormat* file = AMediaExtractor_getFileFormat(ex);
    ASSERT_TRUE(file != nullptr);
    const char* s = nullptr;
    // What NanoAudio's readMetaFromExtractor reads.
    EXPECT_TRUE(AMediaFormat_getString(file, AMEDIAFORMAT_KEY_TITLE, &s));
    EXPECT_STREQ(s, "Thimsy Tone");
    EXPECT_TRUE(AMediaFormat_getString(file, AMEDIAFORMAT_KEY_ARTIST, &s));
    EXPECT_STREQ(s, "Thimsy");
    EXPECT_TRUE(AMediaFormat_getString(file, AMEDIAFORMAT_KEY_ALBUM, &s));
    EXPECT_STREQ(s, "Tones");
    EXPECT_TRUE(AMediaFormat_getString(file, AMEDIAFORMAT_KEY_CDTRACKNUMBER, &s));
    EXPECT_STREQ(s, "5/12");
    EXPECT_TRUE(AMediaFormat_getString(file, AMEDIAFORMAT_KEY_YEAR, &s));
    EXPECT_STREQ(s, "2004");
    EXPECT_TRUE(AMediaFormat_getString(file, AMEDIAFORMAT_KEY_GENRE, &s));
    EXPECT_STREQ(s, "Game");
    // Android's other file keys.
    EXPECT_TRUE(AMediaFormat_getString(file, "albumartist", &s));
    EXPECT_STREQ(s, "Various");
    EXPECT_TRUE(AMediaFormat_getString(file, "composer", &s));
    EXPECT_STREQ(s, "Nano");
    EXPECT_TRUE(AMediaFormat_getString(file, "discnum", &s));
    EXPECT_STREQ(s, "2/3");
    EXPECT_TRUE(AMediaFormat_getString(file, "date", &s));
    EXPECT_STREQ(s, "2004-05-06");
    EXPECT_TRUE(AMediaFormat_getString(file, "compilation", &s));
    EXPECT_STREQ(s, "1");
    void* art = nullptr;
    size_t artSize = 0;
    ASSERT_TRUE(AMediaFormat_getBuffer(file, "albumart", &art, &artSize));
    ASSERT_EQ(artSize, sizeof(kCover));
    EXPECT_EQ(memcmp(art, kCover, sizeof(kCover)), 0);
    AMediaFormat_delete(file);
    // The track's duration (the music scanner's), about a second.
    std::string mime;
    const int tr = findTrack(ex, "audio/", &mime);
    ASSERT_GE(tr, 0);
    AMediaFormat* tf = AMediaExtractor_getTrackFormat(ex, (size_t)tr);
    int64_t dur = 0;
    EXPECT_TRUE(AMediaFormat_getInt64(tf, AMEDIAFORMAT_KEY_DURATION, &dur));
    EXPECT_NEAR((double)dur, 1e6, 1e5);
    AMediaFormat_delete(tf);
    AMediaExtractor_delete(ex);
}

TEST_F(MediaAppsTest, NoCoverNoAlbumArt) {
    const std::string path = dir_ / "plain.flac";
    Tone t;
    t.encoders = {"flac"};
    if (!writeTone(path, t)) GTEST_SKIP();
    AMediaExtractor* ex = openFile(path);
    ASSERT_TRUE(ex != nullptr);
    AMediaFormat* file = AMediaExtractor_getFileFormat(ex);
    ASSERT_TRUE(file != nullptr);
    EXPECT_FALSE(AMediaFormat_getBuffer(file, "albumart", nullptr, nullptr));
    AMediaFormat_delete(file);
    AMediaExtractor_delete(ex);
}

// NanoAudio's seek: seekTo(PREVIOUS_SYNC) on the extractor it keeps, then a new codec, flushed. The
// first sample holds the target, so NanoAudio's position (the target plus what it played) is right.
static void checkAudioSeek(AMediaExtractor* ex, int rate, double seconds) {
    std::string mime;
    const int tr = findTrack(ex, "audio/", &mime);
    ASSERT_GE(tr, 0);
    ASSERT_EQ(AMediaExtractor_selectTrack(ex, (size_t)tr), AMEDIA_OK);
    const int64_t target = 2500000;
    // At most one frame of these codecs before the target (AAC 1024, FLAC 4608 samples) and a
    // millisecond of container rounding.
    const int64_t frameUs = 4608LL * 1000000 / rate + 1000;
    ASSERT_EQ(AMediaExtractor_seekTo(ex, target, kPreviousSync), AMEDIA_OK);
    int64_t t = AMediaExtractor_getSampleTime(ex);
    EXPECT_LE(t, target);
    EXPECT_GT(t, target - frameUs);
    // From there, the sound that is left: the rest of the file, give or take the frame the landing
    // starts in, the encoder's last frame and its priming.
    const Decoded d = decodeFromHere(ex, tr, mime);
    EXPECT_TRUE(d.eos);
    const double left = (seconds - 2.5) * rate;
    EXPECT_NEAR((double)d.samples, left, 2 * 4608 + 0.05 * rate);
    // Not the whole file, which a landing at the index entry before the target could give.
    EXPECT_LT((double)d.samples, left + 0.5 * rate);
    // NEXT_SYNC: the first sample at or after the target.
    ASSERT_EQ(AMediaExtractor_seekTo(ex, target, kNextSync), AMEDIA_OK);
    t = AMediaExtractor_getSampleTime(ex);
    EXPECT_GE(t, target);
    EXPECT_LT(t, target + frameUs);
    // Back to the start (the DSi Menu Music's loop, the player's restart).
    ASSERT_EQ(AMediaExtractor_seekTo(ex, 0, kPreviousSync), AMEDIA_OK);
    EXPECT_LE(AMediaExtractor_getSampleTime(ex), frameUs);
}

TEST_F(MediaAppsTest, AudioSeekLandsOnTheTargetAacInMatroska) {
    // Matroska's cues are sparse for audio (a cluster every few seconds): FFmpeg alone lands on the
    // cluster before the target.
    const std::string path = dir_ / "tone.mka";
    Tone t;
    t.encoders = {"aac"};
    t.seconds = 4.0;
    if (!writeTone(path, t)) GTEST_SKIP();
    AMediaExtractor* ex = openFile(path);
    ASSERT_TRUE(ex != nullptr);
    checkAudioSeek(ex, 48000, 4.0);
    AMediaExtractor_delete(ex);
}

TEST_F(MediaAppsTest, AudioSeekLandsOnTheTargetFlac) {
    const std::string path = dir_ / "tone4.flac";
    Tone t;
    t.encoders = {"flac"};
    t.seconds = 4.0;
    if (!writeTone(path, t)) GTEST_SKIP();
    AMediaExtractor* ex = openFile(path);
    ASSERT_TRUE(ex != nullptr);
    checkAudioSeek(ex, 48000, 4.0);
    AMediaExtractor_delete(ex);
}

TEST_F(MediaAppsTest, VideoSeekKeepsTheKeyFrame) {
    // With a video track selected (NanoVideo) nothing is dropped: its decoder needs the key frame.
    const std::string path = dir_ / "clip.mp4";
    if (!writeVideo(path, 50)) GTEST_SKIP();   // 2 s, a key frame every 0.2 s
    AMediaExtractor* ex = openFile(path);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int tr = findTrack(ex, "video/", &mime);
    ASSERT_GE(tr, 0);
    ASSERT_EQ(AMediaExtractor_selectTrack(ex, (size_t)tr), AMEDIA_OK);
    ASSERT_EQ(AMediaExtractor_seekTo(ex, 1100000, kPreviousSync), AMEDIA_OK);
    // The key frame at 1.0 s, not the picture at 1.08.
    EXPECT_NEAR((double)AMediaExtractor_getSampleTime(ex), 1e6, 1000);
    // The nearest key frame, as NanoVideo resumes a video and seeks in it: before the target or after.
    ASSERT_EQ(AMediaExtractor_seekTo(ex, 1060000, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC), AMEDIA_OK);
    EXPECT_NEAR((double)AMediaExtractor_getSampleTime(ex), 1e6, 1000);
    ASSERT_EQ(AMediaExtractor_seekTo(ex, 1140000, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC), AMEDIA_OK);
    EXPECT_NEAR((double)AMediaExtractor_getSampleTime(ex), 1.2e6, 1000);
    AMediaExtractor_delete(ex);
}

TEST_F(MediaAppsTest, StreamingSourceAacInTransportStream) {
    // IPTV's audio: AAC (ADTS) in MPEG-TS, read as NanoHls serves it.
    const std::string path = dir_ / "tone.ts";
    Tone t;
    t.encoders = {"aac"};
    if (!writeTone(path, t)) GTEST_SKIP();
    Feed feed;
    feed.data = readBytes(path);
    ASSERT_FALSE(feed.data.empty());
    AMediaExtractor* ex = openStreaming(&feed);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int tr = findTrack(ex, "audio/", &mime);
    ASSERT_GE(tr, 0);
    EXPECT_EQ(mime, "audio/mp4a-latm");
    ASSERT_EQ(AMediaExtractor_selectTrack(ex, (size_t)tr), AMEDIA_OK);
    const Decoded d = decodeFromHere(ex, tr, mime);
    EXPECT_TRUE(d.eos);
    EXPECT_EQ(d.rate, 48000);
    EXPECT_NEAR((double)d.samples, 48000.0, 48000.0 * 0.15);
    AMediaExtractor_delete(ex);
}

// The samples of an ADTS file, by its frames.
int64_t adtsSamples(const std::vector<uint8_t>& es) {
    int64_t n = 0;
    android::mediafetch::AdtsFrame f;
    for (size_t at = 0; at + 7 <= es.size() && android::mediafetch::readAdts(es.data() + at, &f); at += f.size) n += 1024;
    return n;
}

TEST_F(MediaAppsTest, AacTrackThatChangesItsFormat) {
    // One track of a recording: a stereo programme, then one in mono at another rate. Each is given at its
    // own rate and whole, in the two channels asked for.
    Tone stereo, mono;
    stereo.encoders = mono.encoders = {"aac"};
    stereo.format = mono.format = "adts";
    mono.rate = 44100;
    mono.channels = 1;
    if (!writeTone(dir_ / "stereo.aac", stereo) || !writeTone(dir_ / "mono.aac", mono)) GTEST_SKIP();
    std::vector<uint8_t> es = readBytes(dir_ / "stereo.aac");
    const std::vector<uint8_t> second = readBytes(dir_ / "mono.aac");
    const int64_t before = adtsSamples(es), after = adtsSamples(second);
    ASSERT_GT(before, 40000);
    ASSERT_GT(after, 40000);
    es.insert(es.end(), second.begin(), second.end());

    android::NanoAacDec dec;
    std::vector<uint8_t> rest;
    std::vector<int16_t> pcm;
    std::map<int, int64_t> frames;   // by rate
    for (size_t at = 0; at < es.size(); at += 700) {
        rest.insert(rest.end(), es.begin() + (ptrdiff_t)at, es.begin() + (ptrdiff_t)std::min(es.size(), at + 700));
        pcm.clear();
        int rate = 0, channels = 2;
        const int used = dec.decode(rest.data(), (int)rest.size(), pcm, rate, channels);
        ASSERT_GE(used, 0);
        rest.erase(rest.begin(), rest.begin() + used);
        EXPECT_EQ(channels, 2);
        if (!pcm.empty()) frames[rate] += (int64_t)(pcm.size() / 2);
    }
    EXPECT_EQ(frames.size(), 2u);
    EXPECT_NEAR((double)frames[48000], (double)before, 1024);
    EXPECT_NEAR((double)frames[44100], (double)after, 1024);
}

TEST_F(MediaAppsTest, StreamingSourceMp3Station) {
    // A radio station's MP3 (NanoIcyDemux's probe sends it to the extractor).
    const std::string path = dir_ / "station.mp3";
    Tone t;
    t.encoders = {"libmp3lame"};
    t.rate = 44100;
    if (!writeTone(path, t)) GTEST_SKIP();
    Feed feed;
    feed.data = readBytes(path);
    AMediaExtractor* ex = openStreaming(&feed);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int tr = findTrack(ex, "audio/", &mime);
    ASSERT_GE(tr, 0);
    EXPECT_EQ(mime, "audio/mpeg");
    ASSERT_EQ(AMediaExtractor_selectTrack(ex, (size_t)tr), AMEDIA_OK);
    const Decoded d = decodeFromHere(ex, tr, mime);
    EXPECT_TRUE(d.eos);
    EXPECT_NEAR((double)d.samples, 44100.0, 44100.0 * 0.15);
    AMediaExtractor_delete(ex);
}

TEST_F(MediaAppsTest, StreamingSourceH264InTransportStream) {
    // An IPTV channel's picture: the video track and its size, from a source with no size.
    const std::string path = dir_ / "clip.ts";
    if (!writeVideo(path, 25)) GTEST_SKIP();
    Feed feed;
    feed.data = readBytes(path);
    AMediaExtractor* ex = openStreaming(&feed);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int tr = findTrack(ex, "video/", &mime);
    ASSERT_GE(tr, 0);
    EXPECT_EQ(mime, "video/avc");
    AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, (size_t)tr);
    int32_t w = 0, h = 0;
    EXPECT_TRUE(AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &w));
    EXPECT_TRUE(AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &h));
    EXPECT_EQ(w, 64);
    EXPECT_EQ(h, 48);
    AMediaFormat_delete(f);
    ASSERT_EQ(AMediaExtractor_selectTrack(ex, (size_t)tr), AMEDIA_OK);
    const Decoded d = decodeFromHere(ex, tr, mime);
    EXPECT_TRUE(d.eos);
    EXPECT_GE(d.pictures, 20);
    AMediaExtractor_delete(ex);
}

TEST_F(MediaAppsTest, IptvHlsThroughNanoHls) {
    // NanoHls fetching an HLS list of two MPEG-TS segments from a loopback server, the extractor
    // reading its data source: the IPTV path end to end, minus the screen.
    const std::string path = dir_ / "seg.ts";
    Tone t;
    t.encoders = {"aac"};
    if (!writeTone(path, t)) GTEST_SKIP();
    const std::string ts = compat_test::readFile(path);
    ASSERT_GT(ts.size(), (size_t)188 * 4);
    const size_t cut = (ts.size() / 2 / 188) * 188;   // at a packet boundary, as segmenters cut
    RouteServer s([&](const std::string& p, const std::string&) {
        Reply r;
        if (p == "/ch/index.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:0.5,\na.ts\n"
                     "#EXTINF:0.5,\nb.ts\n#EXT-X-ENDLIST\n";
        } else if (p == "/ch/a.ts") {
            r.body = ts.substr(0, cut);
        } else if (p == "/ch/b.ts") {
            r.body = ts.substr(cut);
        } else {
            r.code = 404;
            r.reason = "Not Found";
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    android::NanoHls hls(s.url("/ch/index.m3u8"));
    ASSERT_TRUE(hls.start());
    AMediaExtractor* ex = AMediaExtractor_new();
    ASSERT_EQ(AMediaExtractor_setDataSourceCustom(ex, hls.dataSource()), AMEDIA_OK);
    std::string mime;
    const int tr = findTrack(ex, "audio/", &mime);
    ASSERT_GE(tr, 0);
    ASSERT_EQ(AMediaExtractor_selectTrack(ex, (size_t)tr), AMEDIA_OK);
    const Decoded d = decodeFromHere(ex, tr, mime);
    EXPECT_TRUE(d.eos);
    EXPECT_NEAR((double)d.samples, 48000.0, 48000.0 * 0.15);
    AMediaExtractor_delete(ex);   // before the NanoHls whose source it reads
    hls.requestStop();
}

TEST_F(MediaAppsTest, RadioStationThroughNanoHls) {
    // An Icecast MP3 station (directHint): NanoHls streams it, the extractor reads it. The extractor
    // sees the ICY head first (the status line and headers, read as body by curl --http0.9 on both
    // builds) and finds the MP3 after it.
    const std::string path = dir_ / "radio.mp3";
    Tone t;
    t.encoders = {"libmp3lame"};
    t.rate = 44100;
    t.seconds = 2.0;
    if (!writeTone(path, t)) GTEST_SKIP();
    const std::string mp3 = compat_test::readFile(path);
    RouteServer s([&](const std::string&, const std::string&) {
        Reply r;
        r.statusLine = "ICY 200 OK";
        r.headers = "icy-name: Thimsy Radio\r\ncontent-type: audio/mpeg\r\n";
        r.body = mp3;
        r.streamBytes = 0;   // then the station closes (a clean end)
        return r;
    });
    ASSERT_TRUE(s.ok());
    android::NanoHls hls(s.url("/live"), /*directHint=*/true);
    ASSERT_TRUE(hls.start());
    AMediaExtractor* ex = AMediaExtractor_new();
    ASSERT_EQ(AMediaExtractor_setDataSourceCustom(ex, hls.dataSource()), AMEDIA_OK);
    std::string mime;
    const int tr = findTrack(ex, "audio/", &mime);
    ASSERT_GE(tr, 0);
    EXPECT_EQ(mime, "audio/mpeg");
    ASSERT_EQ(AMediaExtractor_selectTrack(ex, (size_t)tr), AMEDIA_OK);
    const Decoded d = decodeFromHere(ex, tr, mime);
    EXPECT_TRUE(d.eos);
    EXPECT_NEAR((double)d.samples, 88200.0, 44100.0 * 0.15);
    AMediaExtractor_delete(ex);
    hls.requestStop();
}

TEST_F(MediaAppsTest, MenuAmbianceWavLoops) {
    // The DSi Menu Music on Linux (CU-MEDIA-APPS-8): NanoAudioPlayer::open on menu_ambiance.wav,
    // 16-bit PCM in WAV, the back end's raw-PCM codec, looped by seek(0).
    const std::string path = dir_ / "ambiance.wav";
    Tone t;
    t.encoders = {"pcm_s16le"};
    if (!writeTone(path, t)) GTEST_SKIP();
    AMediaExtractor* ex = openFile(path);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int tr = findTrack(ex, "audio/", &mime);
    ASSERT_GE(tr, 0);
    EXPECT_EQ(mime, "audio/raw");
    ASSERT_EQ(AMediaExtractor_selectTrack(ex, (size_t)tr), AMEDIA_OK);
    const Decoded d = decodeFromHere(ex, tr, mime);
    EXPECT_TRUE(d.eos);
    EXPECT_EQ(d.rate, 48000);
    EXPECT_EQ(d.channels, 2);
    // A second, rounded up to whole 1024-sample frames by the writer.
    EXPECT_NEAR((double)d.samples, 48000.0, 48000.0 * 0.05);
    // The loop: back to the start, and the same sound again.
    ASSERT_EQ(AMediaExtractor_seekTo(ex, 0, kPreviousSync), AMEDIA_OK);
    EXPECT_EQ(AMediaExtractor_getSampleTime(ex), 0);
    const Decoded again = decodeFromHere(ex, tr, mime);
    EXPECT_TRUE(again.eos);
    EXPECT_EQ(again.samples, d.samples);
    AMediaExtractor_delete(ex);
}
