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

// The Linux media back end on the host, in software (decision OA-24; CU-MEDIA-CORE): the NDK calls
// Nano makes (compat/src/ndk_media_ffmpeg.cpp, compat/src/imagereader_linux.cpp) and the Linux
// NanoAc3 (media/NanoAc3Ffmpeg.cpp), on small fixtures this test writes with the host FFmpeg's
// encoders into a scratch folder: H.264 in MP4, AAC in M4A, FLAC, MP3, Opus in Ogg, and AC-3 (stereo
// and 5.1). A case whose encoder or muxer the host FFmpeg lacks is skipped, or fails with
// THIMSY_NEED_FFMPEG=1 (as on GitHub; HE-AAC's stays a skip). Hardware decoding is off
// (persist.thimsy.video.hwdec=off): hwdecode_test covers the policy, a device the rest.
//
// Built by mk.d/media.mk only when pkg-config finds FFmpeg 6.1 or later (libavcodec 60.31) on the
// host, with NANO_MEDIA_FFMPEG defined.

#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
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
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaDataSource.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>

#include "NanoAc3.h"
#include "compat_test_util.h"
#include "media/Ac3Frame.h"
#include "media/HwDecode.h"
#include "media/HwDecodeFfmpeg.h"
#include "media/MediaCsd.h"
#include "media/MediaSink.h"

namespace {

constexpr double kSeconds = 1.0;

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
        // One frame. An MP4's edit list ends before a last sample without a length: the demuxer drops it.
        if (enc->codec_type == AVMEDIA_TYPE_VIDEO && pkt->duration <= 0) pkt->duration = 1;
        av_packet_rescale_ts(pkt, enc->time_base, st->time_base);
        pkt->stream_index = st->index;
        if (av_interleaved_write_frame(oc, pkt) < 0) ok = false;
    }
    av_packet_free(&pkt);
    return ok;
}

struct Muxer {
    AVFormatContext* oc = nullptr;
    AVCodecContext* enc = nullptr;
    AVStream* st = nullptr;
    enum AVCodecID subtitle = AV_CODEC_ID_NONE;   // when set, a subtitle stream ahead of the encoded one
    AVStream* text = nullptr;
    int fromSec = 0;                              // the file's own time of its first sample

    ~Muxer() {
        avcodec_free_context(&enc);
        if (oc) {
            if (oc->pb) avio_closep(&oc->pb);
            avformat_free_context(oc);
        }
    }

    // The output file and one stream encoded with the first of the encoders this FFmpeg has. Without an
    // encoder or a muxer, `oc` stays null.
    bool open(const std::string& path, const std::vector<const char*>& encoders, const char* title) {
        const AVCodec* codec = nullptr;
        for (const char* e : encoders) {
            codec = avcodec_find_encoder_by_name(e);
            if (codec) break;
        }
        if (!codec) return false;
        if (avformat_alloc_output_context2(&oc, nullptr, nullptr, path.c_str()) < 0 || !oc) return false;
        if (title) {
            av_dict_set(&oc->metadata, "title", title, 0);
            av_dict_set(&oc->metadata, "artist", "Thimsy", 0);
        }
        if (subtitle != AV_CODEC_ID_NONE) {
            text = avformat_new_stream(oc, nullptr);
            if (!text) return false;
            text->codecpar->codec_type = AVMEDIA_TYPE_SUBTITLE;
            text->codecpar->codec_id = subtitle;
            text->time_base = AVRational{1, 1000};
        }
        st = avformat_new_stream(oc, nullptr);
        enc = avcodec_alloc_context3(codec);
        if (!st || !enc) return false;
        enc->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
        if (oc->oformat->flags & AVFMT_GLOBALHEADER) enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        return true;
    }

    bool start(bool turned = false) {
        if (avcodec_open2(enc, enc->codec, nullptr) < 0) return false;
        if (avcodec_parameters_from_context(st->codecpar, enc) < 0) return false;
        if (turned) {
            const int32_t matrix[9] = {0, 1 << 16, 0, -(1 << 16), 0, 0, 0, 0, 1 << 30};
            AVPacketSideData* sd = av_packet_side_data_new(&st->codecpar->coded_side_data,
                                                           &st->codecpar->nb_coded_side_data,
                                                           AV_PKT_DATA_DISPLAYMATRIX, sizeof(matrix), 0);
            if (!sd) return false;
            memcpy(sd->data, matrix, sizeof(matrix));
        }
        st->time_base = enc->time_base;
        if (avio_open(&oc->pb, oc->url, AVIO_FLAG_WRITE) < 0) return false;
        return avformat_write_header(oc, nullptr) >= 0 && (!text || writeCue("Hello"));
    }

    // A cue in the file's first half second.
    bool writeCue(const std::string& line) {
        AVPacket* pkt = av_packet_alloc();
        bool ok = pkt && av_new_packet(pkt, (int)line.size()) >= 0;
        if (ok) {
            memcpy(pkt->data, line.data(), line.size());
            pkt->pts = pkt->dts = av_rescale_q(fromSec, AVRational{1, 1}, text->time_base);
            pkt->duration = av_rescale_q(500, AVRational{1, 1000}, text->time_base);
            pkt->stream_index = text->index;
            pkt->flags |= AV_PKT_FLAG_KEY;
            ok = av_interleaved_write_frame(oc, pkt) >= 0;
        }
        av_packet_free(&pkt);
        return ok;
    }

    bool finish() {
        if (!encodeAndWrite(enc, oc, st, nullptr)) return false;
        return av_write_trailer(oc) == 0;
    }
};

// The sample format each encoder takes (so no version-specific capability query is needed).
enum AVSampleFormat sampleFormatFor(const char* name) {
    const std::string n = name;
    if (n == "flac" || n == "mp2" || n == "libfdk_aac") return AV_SAMPLE_FMT_S16;
    if (n == "libopus") return AV_SAMPLE_FMT_FLT;
    return AV_SAMPLE_FMT_FLTP;   // aac, ac3, libmp3lame, opus
}

// What writeTone and writeVideo return. A missing encoder or muxer is a reason to skip
// (compat_test::cannotEncode); any other failure fails the test.
bool made(const Muxer& m, bool ok, const std::string& path) {
    if (!m.oc) {
        compat_test::cannotEncode(path);
        return false;
    }
    if (!ok) ADD_FAILURE() << "cannot make " << path;
    return ok;
}

bool encodeTone(Muxer& m, const std::string& path, const std::vector<const char*>& encoders, int rate, int channels,
                const char* title, int profile) {
    if (!m.open(path, encoders, title)) return false;
    if (profile != AV_PROFILE_UNKNOWN) m.enc->profile = profile;
    m.enc->sample_fmt = sampleFormatFor(m.enc->codec->name);
    m.enc->sample_rate = rate;
    av_channel_layout_default(&m.enc->ch_layout, channels);
    m.enc->bit_rate = channels > 2 ? 384000 : 128000;
    m.enc->time_base = AVRational{1, rate};
    if (!m.start()) return false;
    const int frameSize = m.enc->frame_size > 0 ? m.enc->frame_size : 1024;
    AVFrame* f = av_frame_alloc();
    f->nb_samples = frameSize;
    f->format = m.enc->sample_fmt;
    f->sample_rate = rate;
    av_channel_layout_copy(&f->ch_layout, &m.enc->ch_layout);
    bool ok = av_frame_get_buffer(f, 0) >= 0;
    const int64_t total = (int64_t)(rate * kSeconds);
    for (int64_t pos = 0; ok && pos < total; pos += frameSize) {
        ok = av_frame_make_writable(f) >= 0;
        for (int i = 0; ok && i < frameSize; i++) {
            const float v = 0.4f * (float)sin(2.0 * M_PI * 440.0 * (double)(pos + i) / rate);
            for (int c = 0; c < channels; c++) {
                switch (f->format) {
                    case AV_SAMPLE_FMT_S16:
                        reinterpret_cast<int16_t*>(f->data[0])[i * channels + c] = (int16_t)(v * 32767.0f);
                        break;
                    case AV_SAMPLE_FMT_FLT:
                        reinterpret_cast<float*>(f->data[0])[i * channels + c] = v;
                        break;
                    default:   // FLTP
                        reinterpret_cast<float*>(f->extended_data[c])[i] = v;
                        break;
                }
            }
        }
        f->pts = (int64_t)m.fromSec * rate + pos;
        if (ok) ok = encodeAndWrite(m.enc, m.oc, m.st, f);
    }
    av_frame_free(&f);
    return ok && m.finish();
}

// One second of a 440 Hz tone, written with the first encoder available (in profile when one is
// given); false when there is none.
bool writeTone(const std::string& path, const std::vector<const char*>& encoders, int rate, int channels,
               const char* title = nullptr, int profile = AV_PROFILE_UNKNOWN) {
    Muxer m;
    const bool ok = encodeTone(m, path, encoders, rate, channels, title, profile);
    return made(m, ok, path);
}

// turned: with the track header a phone held upright writes, a quarter turn clockwise.
bool encodeVideo(Muxer& m, const std::string& path, int frames, bool turned) {
    if (!m.open(path, {"libx264", "libopenh264"}, nullptr)) return false;
    m.enc->width = 64;
    m.enc->height = 48;
    m.enc->pix_fmt = AV_PIX_FMT_YUV420P;
    m.enc->time_base = AVRational{1, 25};
    m.enc->framerate = AVRational{25, 1};
    m.enc->gop_size = 5;
    m.enc->max_b_frames = 0;
    // libx264: key frames at every fifth only, none at a scene change (libopenh264 has no such option).
    av_opt_set(m.enc->priv_data, "x264-params", "scenecut=0", 0);
    if (!m.start(turned)) return false;
    AVFrame* f = av_frame_alloc();
    f->format = AV_PIX_FMT_YUV420P;
    f->width = 64;
    f->height = 48;
    bool ok = av_frame_get_buffer(f, 0) >= 0;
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
        if (ok) ok = encodeAndWrite(m.enc, m.oc, m.st, f);
    }
    av_frame_free(&f);
    return ok && m.finish();
}

// frames frames of a moving 64x48 gradient in H.264 (MP4), a key frame at every fifth; false when
// there is no encoder.
bool writeVideo(const std::string& path, int frames, bool turned = false) {
    Muxer m;
    const bool ok = encodeVideo(m, path, frames, turned);
    return made(m, ok, path);
}

std::vector<uint8_t> readAll(const std::string& path) {
    const std::string s = compat_test::readFile(path);
    return std::vector<uint8_t>(s.begin(), s.end());
}

// --- the NDK calls, as Nano makes them ----------------------------------------------------------

AMediaExtractor* openExtractor(const std::string& path) {
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return nullptr;
    struct stat st;
    fstat(fd, &st);
    AMediaExtractor* ex = AMediaExtractor_new();
    const media_status_t r = AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size);
    close(fd);   // as NanoVideo: the extractor keeps its own
    if (r != AMEDIA_OK) {
        AMediaExtractor_delete(ex);
        return nullptr;
    }
    return ex;
}

// The first track whose MIME type starts with prefix ("audio/", "video/"); -1 when none.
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
    bool formatFirst = false;   // the first output was INFO_OUTPUT_FORMAT_CHANGED (NanoSfxPlayer needs it)
    int rate = 0, channels = 0, encoding = 0, width = 0, height = 0;
    int64_t samples = 0;        // audio frames (per channel)
    int pictures = 0;
    bool eos = false;
};

// Feeds every sample of the selected track and drains the codec, as NanoAudio's decode thread does.
Decoded runCodec(AMediaExtractor* ex, AMediaCodec* codec, bool render) {
    Decoded d;
    bool inputDone = false, sawOutput = false;
    for (int guard = 0; guard < 20000 && !d.eos; guard++) {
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
            if (!sawOutput) d.formatFirst = true;
            sawOutput = true;
            AMediaFormat* of = AMediaCodec_getOutputFormat(codec);
            int32_t v = 0;
            if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_SAMPLE_RATE, &v)) d.rate = v;
            if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &v)) d.channels = v;
            if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_PCM_ENCODING, &v)) d.encoding = v;
            if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_WIDTH, &v)) d.width = v;
            if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_HEIGHT, &v)) d.height = v;
            AMediaFormat_delete(of);
        } else if (ob >= 0) {
            sawOutput = true;
            if (info.size > 0) {
                if (d.channels > 0 && d.width == 0) d.samples += info.size / 2 / d.channels;
                if (d.width > 0) d.pictures++;
            }
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) d.eos = true;
            AMediaCodec_releaseOutputBuffer(codec, (size_t)ob, render);
        } else if (ob != AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            break;
        }
    }
    return d;
}

// Decodes the file's first audio track through AMediaExtractor and AMediaCodec.
Decoded decodeAudio(const std::string& path, std::string* mime) {
    Decoded d;
    AMediaExtractor* ex = openExtractor(path);
    if (!ex) return d;
    const int t = findTrack(ex, "audio/", mime);
    if (t >= 0) {
        AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, (size_t)t);
        AMediaExtractor_selectTrack(ex, (size_t)t);
        AMediaCodec* c = AMediaCodec_createDecoderByType(mime->c_str());
        if (c && AMediaCodec_configure(c, f, nullptr, nullptr, 0) == AMEDIA_OK && AMediaCodec_start(c) == AMEDIA_OK)
            d = runCodec(ex, c, false);
        if (c) {
            AMediaCodec_stop(c);
            AMediaCodec_delete(c);
        }
        AMediaFormat_delete(f);
    }
    AMediaExtractor_delete(ex);
    return d;
}

class MediaTest : public compat_test::StoreTest {
 protected:
    void SetUp() override {
        compat_test::StoreTest::SetUp();
        ASSERT_EQ(property_set(nanolinux::media::kHwdecKey, "off"), 0);
    }

    // Decodes a tone file and checks what Nano's players rely on.
    void checkTone(const std::string& path, const char* wantMime, int rate, int outChannels) {
        std::string mime;
        const Decoded d = decodeAudio(path, &mime);
        EXPECT_EQ(mime, wantMime);
        EXPECT_TRUE(d.formatFirst);
        EXPECT_TRUE(d.eos);
        EXPECT_EQ(d.rate, rate);
        EXPECT_EQ(d.channels, outChannels);
        EXPECT_EQ(d.encoding, 2);   // 16-bit PCM
        // A second of sound, give or take the encoder's priming and padding.
        EXPECT_GE(d.samples, (int64_t)(rate * kSeconds * 0.9));
        EXPECT_LE(d.samples, (int64_t)(rate * kSeconds * 1.2));
    }
};

}  // namespace

TEST_F(MediaTest, AacInM4a) {
    const std::string path = dir_ / "tone.m4a";
    if (!writeTone(path, {"aac"}, 44100, 2)) GTEST_SKIP();
    checkTone(path, "audio/mp4a-latm", 44100, 2);
    // The track's duration, as NanoAudio's music scanner reads it.
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int t = findTrack(ex, "audio/", &mime);
    ASSERT_GE(t, 0);
    AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, (size_t)t);
    int64_t dur = 0;
    EXPECT_TRUE(AMediaFormat_getInt64(f, AMEDIAFORMAT_KEY_DURATION, &dur));
    EXPECT_NEAR((double)dur, 1e6, 1e5);
    AMediaFormat_delete(f);
    AMediaExtractor_delete(ex);
}

TEST_F(MediaTest, AacInAdts) {
    // A .aac file (FFmpeg's "adts" muxer): the samples reach the decoder without their ADTS headers,
    // so the track's parameters carry an AudioSpecificConfig built for it (MediaCsd.h adtsConfig).
    const std::string path = dir_ / "tone.aac";
    if (!writeTone(path, {"aac"}, 44100, 2)) GTEST_SKIP();
    checkTone(path, "audio/mp4a-latm", 44100, 2);
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int t = findTrack(ex, "audio/", &mime);
    ASSERT_GE(t, 0);
    ASSERT_TRUE(AMediaExtractor_selectTrack(ex, (size_t)t) == AMEDIA_OK);
    uint8_t buf[8192];
    const ssize_t n = AMediaExtractor_readSampleData(ex, buf, sizeof(buf));
    ASSERT_GE(n, 2);
    EXPECT_FALSE(buf[0] == 0xFF && (buf[1] & 0xF6) == 0xF0);   // no ADTS sync word left
    AMediaExtractor_delete(ex);
}

// A film's .mkv with SubRip subtitles: they are Nano's own reader's. Each came twice, and the film opened only
// once all of it was read. The sound behind the subtitle stream still plays by its track number.
TEST_F(MediaTest, AnMkvsSubtitlesAreNoTracks) {
    const std::string path = dir_ / "film.mkv";
    Muxer m;
    m.subtitle = AV_CODEC_ID_SUBRIP;
    const bool ok = encodeTone(m, path, {"aac"}, 44100, 2, nullptr, AV_PROFILE_UNKNOWN);
    if (!made(m, ok, path)) GTEST_SKIP();
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    EXPECT_EQ(AMediaExtractor_getTrackCount(ex), 1u);
    std::string mime;
    EXPECT_EQ(findTrack(ex, "audio/", &mime), 0);
    EXPECT_EQ(findTrack(ex, "application/", nullptr), -1);
    AMediaExtractor_delete(ex);
    checkTone(path, "audio/mp4a-latm", 44100, 2);
}

// A later part of a split film, whose own times go on from the part before. The samples count from 0, so Nano,
// which reads the subtitles' and chapters' own times, is told where the file begins.
TEST_F(MediaTest, AnMkvThatStartsLateSaysWhere) {
    const std::string path = dir_ / "part2.mkv";
    Muxer m;
    m.subtitle = AV_CODEC_ID_SUBRIP;
    m.fromSec = 5;
    const bool ok = encodeTone(m, path, {"aac"}, 44100, 2, nullptr, AV_PROFILE_UNKNOWN);
    if (!made(m, ok, path)) GTEST_SKIP();
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    AMediaFormat* file = AMediaExtractor_getFileFormat(ex);
    ASSERT_TRUE(file != nullptr);
    int64_t start = 0;
    EXPECT_TRUE(AMediaFormat_getInt64(file, "thimsy-start-us", &start));   // as vidBuildTracks reads it
    EXPECT_NEAR((double)start, 5e6, 1e5);
    AMediaFormat_delete(file);
    ASSERT_TRUE(AMediaExtractor_selectTrack(ex, 0) == AMEDIA_OK);
    EXPECT_NEAR((double)AMediaExtractor_getSampleTime(ex), 0.0, 1e5);
    AMediaExtractor_delete(ex);
}

// The names thimsy-ffmpeg.mk enables for an old phone's .3gp: FFmpeg's configure only warns of a wrong one.
TEST(MediaDecoderNames, AmrIsBuiltByTheseNames) {
    const AVCodec* nb = avcodec_find_decoder_by_name("amrnb");
    const AVCodec* wb = avcodec_find_decoder_by_name("amrwb");
    ASSERT_TRUE(nb != nullptr);
    ASSERT_TRUE(wb != nullptr);
    EXPECT_EQ(nb->id, AV_CODEC_ID_AMR_NB);
    EXPECT_EQ(wb->id, AV_CODEC_ID_AMR_WB);
}

TEST_F(MediaTest, HeAacInAdts) {
    // HE-AAC in ADTS: the config names the 22.05 kHz core and leaves SBR implicit, so the decoder
    // gives 44.1 kHz (with the output rate taken as the core rate it would give 88.2 kHz).
    // Needs libfdk_aac, which FFmpeg builds rarely have (GitHub's has not), so this one may always skip.
    if (!avcodec_find_encoder_by_name("libfdk_aac")) GTEST_SKIP();
    const std::string path = dir_ / "he.aac";
    if (!writeTone(path, {"libfdk_aac"}, 44100, 2, nullptr, AV_PROFILE_AAC_HE)) GTEST_SKIP();
    checkTone(path, "audio/mp4a-latm", 44100, 2);
}

TEST_F(MediaTest, Flac) {
    const std::string path = dir_ / "tone.flac";
    if (!writeTone(path, {"flac"}, 48000, 2, "Thimsy Tone")) GTEST_SKIP();
    checkTone(path, "audio/flac", 48000, 2);
    // Vorbis comments as the music scanner reads them (NanoAudio's readMetaFromExtractor).
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    AMediaFormat* file = AMediaExtractor_getFileFormat(ex);
    ASSERT_TRUE(file != nullptr);
    const char* s = nullptr;
    EXPECT_TRUE(AMediaFormat_getString(file, AMEDIAFORMAT_KEY_TITLE, &s));
    EXPECT_STREQ(s, "Thimsy Tone");
    EXPECT_TRUE(AMediaFormat_getString(file, AMEDIAFORMAT_KEY_ARTIST, &s));
    EXPECT_STREQ(s, "Thimsy");
    EXPECT_TRUE(AMediaFormat_getString(file, AMEDIAFORMAT_KEY_MIME, &s));
    EXPECT_STREQ(s, "audio/flac");
    AMediaFormat_delete(file);
    AMediaExtractor_delete(ex);
}

TEST_F(MediaTest, Mp3) {
    const std::string path = dir_ / "tone.mp3";
    if (!writeTone(path, {"libmp3lame"}, 44100, 2, "Thimsy Tone")) GTEST_SKIP();
    checkTone(path, "audio/mpeg", 44100, 2);
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    AMediaFormat* file = AMediaExtractor_getFileFormat(ex);
    const char* s = nullptr;
    EXPECT_TRUE(AMediaFormat_getString(file, AMEDIAFORMAT_KEY_TITLE, &s));
    EXPECT_STREQ(s, "Thimsy Tone");
    AMediaFormat_delete(file);
    AMediaExtractor_delete(ex);
}

TEST_F(MediaTest, OpusInOgg) {
    const std::string path = dir_ / "tone.ogg";
    if (!writeTone(path, {"libopus", "opus"}, 48000, 2)) GTEST_SKIP();
    checkTone(path, "audio/opus", 48000, 2);
}

TEST_F(MediaTest, Ac3StereoAndDownmix) {
    const std::string stereo = dir_ / "tone.ac3";
    if (!writeTone(stereo, {"ac3"}, 48000, 2)) GTEST_SKIP();
    checkTone(stereo, "audio/ac3", 48000, 2);
    // 5.1 comes out as stereo (the image's audio path is stereo).
    const std::string surround = dir_ / "surround.ac3";
    ASSERT_TRUE(writeTone(surround, {"ac3"}, 48000, 6));
    checkTone(surround, "audio/ac3", 48000, 2);
}

TEST_F(MediaTest, NanoAc3DecodesWholeFrames) {
    const std::string path = dir_ / "surround.ac3";
    if (!writeTone(path, {"ac3"}, 48000, 6)) GTEST_SKIP();
    const std::vector<uint8_t> data = readAll(path);
    ASSERT_GT(data.size(), 2000u);
    android::NanoAc3 ac3;
    ASSERT_TRUE(ac3.init());
    std::vector<int16_t> pcm;
    int rate = 0;
    // A partial frame is left for the next call, as liba52's NanoAc3 does.
    EXPECT_EQ(ac3.decode(data.data(), 100, pcm, rate), 0);
    EXPECT_TRUE(pcm.empty());
    const int used = ac3.decode(data.data(), (int)data.size(), pcm, rate);
    EXPECT_EQ(used, (int)data.size());   // the raw .ac3 file is whole frames
    EXPECT_EQ(rate, 48000);
    // Interleaved stereo, about a second of it.
    EXPECT_EQ(pcm.size() % 2, 0u);
    EXPECT_GE((double)pcm.size() / 2, 48000 * kSeconds * 0.9);
    EXPECT_LE((double)pcm.size() / 2, 48000 * kSeconds * 1.2);
    ac3.reset();
    ac3.free();
    EXPECT_FALSE(ac3.ready());
}

TEST_F(MediaTest, NanoAc3TakesATvStreamInPieces) {
    // NanoTsDemux gives decode() what has arrived and keeps what it left for the next call. Frames cut
    // anywhere sound as they do whole, in AC-3 and in E-AC-3 (DVB has both).
    for (const char* name : {"ac3", "eac3"}) {
        const std::string path = dir_ / (std::string("tv.") + name);
        if (!writeTone(path, {name}, 48000, 6)) GTEST_SKIP();
        const std::vector<uint8_t> data = readAll(path);
        android::NanoAc3 whole, live;
        ASSERT_TRUE(whole.init());
        ASSERT_TRUE(live.init());
        std::vector<int16_t> atOnce, inPieces;
        int rate = 0;
        EXPECT_EQ(whole.decode(data.data(), (int)data.size(), atOnce, rate), (int)data.size());
        rate = 0;
        std::vector<uint8_t> rest;
        for (size_t at = 0; at < data.size(); at += 1000) {
            const size_t end = std::min(at + 1000, data.size());
            rest.insert(rest.end(), data.data() + at, data.data() + end);
            const int used = live.decode(rest.data(), (int)rest.size(), inPieces, rate);
            rest.erase(rest.begin(), rest.begin() + used);
        }
        EXPECT_TRUE(rest.empty()) << name;
        EXPECT_EQ(rate, 48000) << name;
        ASSERT_GE((double)inPieces.size() / 2, 48000 * kSeconds * 0.9) << name;
        EXPECT_GT(*std::max_element(inPieces.begin(), inPieces.end()), 3000) << name;   // the tone, not silence
        EXPECT_TRUE(inPieces == atOnce) << name;
    }
}

TEST_F(MediaTest, NanoAc3SaysWhatGaveNoSound) {
    // An .avi film's sound stays with the picture by it: each frame of a damaged stretch is sound (what FFmpeg
    // conceals) or a gap.
    const std::string path = dir_ / "hole.ac3";
    if (!writeTone(path, {"ac3"}, 48000, 2)) GTEST_SKIP();
    std::vector<uint8_t> data = readAll(path);
    nanolinux::media::Ac3Header h;
    ASSERT_TRUE(nanolinux::media::parseAc3Header(data.data(), (int)data.size(), &h));
    const size_t frame = (size_t)h.frameBytes;
    ASSERT_GT(data.size(), 12 * frame);
    const auto bytesOf = [&](size_t* gapBytes) {
        android::NanoAc3 ac3;
        EXPECT_TRUE(ac3.init());
        std::vector<int16_t> pcm;
        int rate = 0;
        EXPECT_GT(ac3.decode(data.data(), (int)data.size(), pcm, rate), 0);
        EXPECT_EQ(ac3.frameBytes(), h.frameBytes);
        *gapBytes = 0;
        for (const android::NanoAc3::Gap& g : ac3.gaps()) *gapBytes += (size_t)g.bytes;
        return pcm.size() / 2 / 1536 * frame + *gapBytes;
    };
    size_t gapBytes = 0;
    EXPECT_EQ(bytesOf(&gapBytes), data.size());
    EXPECT_EQ(gapBytes, 0u);
    std::fill_n(data.begin() + (std::ptrdiff_t)(3 * frame + frame / 2), 4 * frame, (uint8_t)0);
    EXPECT_EQ(bytesOf(&gapBytes), data.size());
    EXPECT_GE(gapBytes, 4 * frame);                               // these have no header left
}

TEST_F(MediaTest, NanoAc3TakesNoLengthFromAChanceFrame) {
    // One frame of another length in the middle of damaged bytes sounds, but says nothing about the film's.
    const std::string filmPath = dir_ / "film.ac3", otherPath = dir_ / "other.ac3";
    if (!writeTone(filmPath, {"ac3"}, 48000, 6) || !writeTone(otherPath, {"ac3"}, 48000, 2)) GTEST_SKIP();
    std::vector<uint8_t> film = readAll(filmPath);
    const std::vector<uint8_t> other = readAll(otherPath);
    nanolinux::media::Ac3Header h, o;
    ASSERT_TRUE(nanolinux::media::parseAc3Header(film.data(), (int)film.size(), &h));
    ASSERT_TRUE(nanolinux::media::parseAc3Header(other.data(), (int)other.size(), &o));
    ASSERT_LT(o.frameBytes, h.frameBytes);                         // 128 and 384 kbit/s
    const size_t frame = (size_t)h.frameBytes, hole = 4 * frame, end = 12 * frame;
    ASSERT_GE(film.size(), end);
    std::fill(film.begin() + (std::ptrdiff_t)hole, film.begin() + (std::ptrdiff_t)end, (uint8_t)0x55);
    std::copy_n(other.begin(), o.frameBytes, film.begin() + (std::ptrdiff_t)(hole + frame));
    // From the film's beginning, and from the hole's (Resume).
    for (size_t from : {(size_t)0, hole}) {
        android::NanoAc3 ac3;
        ASSERT_TRUE(ac3.init());
        std::vector<int16_t> pcm;
        int rate = 0;
        ac3.decode(film.data() + from, (int)(end - from), pcm, rate);
        EXPECT_FALSE(pcm.empty()) << from;
        EXPECT_EQ(ac3.frameBytes(), from == 0 ? h.frameBytes : 0) << from;
    }
}

TEST_F(MediaTest, NanoAc3KeepsEac3GroupsWhole) {
    // An E-AC-3 independent frame and the dependent substreams after it (7.1) are one group: a
    // buffer that cuts the group short decodes nothing and is left whole for the next call.
    const std::string path = dir_ / "tone.eac3";
    if (!writeTone(path, {"eac3"}, 48000, 2)) GTEST_SKIP();
    const std::vector<uint8_t> data = readAll(path);
    nanolinux::media::Ac3Header h;
    ASSERT_TRUE(nanolinux::media::parseAc3Header(data.data(), (int)data.size(), &h));
    ASSERT_TRUE(h.eac3);
    ASSERT_FALSE(h.dependent);
    ASSERT_GE((int)data.size(), h.frameBytes);
    const std::vector<uint8_t> frame(data.begin(), data.begin() + h.frameBytes);
    // A dependent frame's header (strmtyp 1, frmsiz 63: 128 bytes, 48 kHz, bsid 16) and the rest of
    // its 128 bytes as zeros.
    std::vector<uint8_t> dependent(128, 0);
    dependent[0] = 0x0B;
    dependent[1] = 0x77;
    dependent[2] = 0x40;   // strmtyp 1, substreamid 0, frmsiz bits 10..8 = 0
    dependent[3] = 63;
    dependent[4] = 0x00;   // fscod 0 (48 kHz)
    dependent[5] = 16 << 3;
    nanolinux::media::Ac3Header d;
    ASSERT_TRUE(nanolinux::media::parseAc3Header(dependent.data(), (int)dependent.size(), &d));
    ASSERT_TRUE(d.dependent);
    ASSERT_EQ(d.frameBytes, 128);

    android::NanoAc3 ac3;
    ASSERT_TRUE(ac3.init());
    std::vector<int16_t> pcm;
    int rate = 0;
    // Cut in the dependent frame's header, and in its body: nothing is used.
    std::vector<uint8_t> buf = frame;
    buf.insert(buf.end(), dependent.begin(), dependent.begin() + 3);
    EXPECT_EQ(ac3.decode(buf.data(), (int)buf.size(), pcm, rate), 0);
    buf = frame;
    buf.insert(buf.end(), dependent.begin(), dependent.begin() + 64);
    EXPECT_EQ(ac3.decode(buf.data(), (int)buf.size(), pcm, rate), 0);
    EXPECT_TRUE(pcm.empty());
    // The whole group is used at once.
    buf = frame;
    buf.insert(buf.end(), dependent.begin(), dependent.end());
    EXPECT_EQ(ac3.decode(buf.data(), (int)buf.size(), pcm, rate), (int)buf.size());
    // A buffer that ends just after a frame ends its group.
    EXPECT_EQ(ac3.decode(frame.data(), (int)frame.size(), pcm, rate), (int)frame.size());
    EXPECT_EQ(rate, 48000);
    ac3.free();
}

TEST_F(MediaTest, H264SamplesAreAnnexB) {
    const std::string path = dir_ / "clip.mp4";
    if (!writeVideo(path, 10)) GTEST_SKIP();
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int t = findTrack(ex, "video/", &mime);
    ASSERT_GE(t, 0);
    EXPECT_EQ(mime, "video/avc");
    AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, (size_t)t);
    int32_t w = 0, h = 0;
    EXPECT_TRUE(AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &w));
    EXPECT_TRUE(AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &h));
    EXPECT_EQ(w, 64);
    EXPECT_EQ(h, 48);
    AMediaFormat_delete(f);
    AMediaExtractor_selectTrack(ex, (size_t)t);
    std::vector<uint8_t> buf(1 << 20);
    const ssize_t n = AMediaExtractor_readSampleData(ex, buf.data(), buf.size());
    ASSERT_GT(n, 4);
    EXPECT_EQ(buf[0], 0);
    EXPECT_EQ(buf[1], 0);
    EXPECT_TRUE(buf[2] == 1 || (buf[2] == 0 && buf[3] == 1));   // a start code, as Android's extractor gives
    EXPECT_EQ(AMediaExtractor_getSampleTime(ex), 0);
    // A seek lands on the last key frame at or before the target: picture 5, at 200 ms.
    EXPECT_EQ(AMediaExtractor_seekTo(ex, 300000, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC), AMEDIA_OK);
    EXPECT_NEAR((double)AMediaExtractor_getSampleTime(ex), 200000, 1000);
    AMediaExtractor_delete(ex);
}

// A phone's upright video is stored on its side and says so: NanoVideo learns it as on Android, and the size
// stays the stored picture's.
TEST_F(MediaTest, AnUprightPhoneVideoSaysHowItIsTurned) {
    const std::string turned = dir_ / "turned.mp4", level = dir_ / "level.mp4";
    if (!writeVideo(turned, 5, true) || !writeVideo(level, 5)) GTEST_SKIP();
    const auto rotationOf = [](const std::string& path, int32_t* width) {
        AMediaExtractor* ex = openExtractor(path);
        if (!ex) return -1;
        int32_t degrees = 0;
        const int t = findTrack(ex, "video/", nullptr);
        if (t >= 0) {
            AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, (size_t)t);
            AMediaFormat_getInt32(f, "rotation-degrees", &degrees);
            AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, width);
            AMediaFormat_delete(f);
        }
        AMediaExtractor_delete(ex);
        return (int)degrees;
    };
    int32_t width = 0;
    EXPECT_EQ(rotationOf(turned, &width), 90);
    EXPECT_EQ(width, 64);
    EXPECT_EQ(rotationOf(level, &width), 0);
}

TEST_F(MediaTest, H264IntoAnImageReader) {
    // NanoVideo's YUV path: the codec renders into an AImageReader's window.
    const std::string path = dir_ / "clip.mp4";
    if (!writeVideo(path, 10)) GTEST_SKIP();
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int t = findTrack(ex, "video/", &mime);
    ASSERT_GE(t, 0);
    AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, (size_t)t);
    AMediaExtractor_selectTrack(ex, (size_t)t);
    AImageReader* reader = nullptr;
    ASSERT_EQ(AImageReader_new(64, 48, AIMAGE_FORMAT_YUV_420_888, 8, &reader), AMEDIA_OK);
    ANativeWindow* window = nullptr;
    ASSERT_EQ(AImageReader_getWindow(reader, &window), AMEDIA_OK);
    AMediaCodec* c = AMediaCodec_createDecoderByType(mime.c_str());
    ASSERT_TRUE(c != nullptr);
    ASSERT_EQ(AMediaCodec_configure(c, f, window, nullptr, 0), AMEDIA_OK);
    ASSERT_EQ(AMediaCodec_start(c), AMEDIA_OK);
    const Decoded d = runCodec(ex, c, true);
    EXPECT_TRUE(d.formatFirst);
    EXPECT_EQ(d.width, 64);
    EXPECT_EQ(d.height, 48);
    EXPECT_EQ(d.pictures, 10);
    AImage* img = nullptr;
    ASSERT_EQ(AImageReader_acquireLatestImage(reader, &img), AMEDIA_OK);
    int32_t iw = 0, ih = 0, rs = 0, ps = 0;
    EXPECT_EQ(AImage_getWidth(img, &iw), AMEDIA_OK);
    EXPECT_EQ(AImage_getHeight(img, &ih), AMEDIA_OK);
    EXPECT_EQ(iw, 64);
    EXPECT_EQ(ih, 48);
    for (int p = 0; p < 3; p++) {
        uint8_t* data = nullptr;
        int len = 0;
        EXPECT_EQ(AImage_getPlaneData(img, p, &data, &len), AMEDIA_OK);
        EXPECT_TRUE(data != nullptr);
        EXPECT_EQ(AImage_getPlaneRowStride(img, p, &rs), AMEDIA_OK);
        EXPECT_EQ(AImage_getPlanePixelStride(img, p, &ps), AMEDIA_OK);
        EXPECT_GE(rs, p == 0 ? 64 : 32);
        EXPECT_GE(len, rs * (p == 0 ? 47 : 23));
    }
    // The older frames went with the newest one: nothing is left to acquire.
    AImage* none = nullptr;
    EXPECT_NE(AImageReader_acquireLatestImage(reader, &none), AMEDIA_OK);
    AImage_delete(img);
    AMediaCodec_stop(c);
    AMediaCodec_delete(c);
    AImageReader_delete(reader);
    AMediaFormat_delete(f);
    AMediaExtractor_delete(ex);
}

TEST_F(MediaTest, FedH264FromCsdKeys) {
    // NanoVideo's fed path (NanoTsDemux, NanoAviDemux): a format Nano builds from the MIME type, the
    // size and csd-0/csd-1 (SPS and PPS with start codes), not the extractor's own, then Annex B
    // samples queued by hand, into the software decoder Nano asks for by name.
    const std::string path = dir_ / "clip.mp4";
    if (!writeVideo(path, 10)) GTEST_SKIP();
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int t = findTrack(ex, "video/", &mime);
    ASSERT_GE(t, 0);
    AMediaExtractor_selectTrack(ex, (size_t)t);
    // The first sample carries the parameter sets in band (h264_mp4toannexb puts them before key
    // frames); split them out as NanoTsDemux does.
    std::vector<uint8_t> first(1 << 20);
    const ssize_t n = AMediaExtractor_readSampleData(ex, first.data(), first.size());
    ASSERT_GT(n, 0);
    nanolinux::media::Bytes sps, pps;
    ASSERT_TRUE(nanolinux::media::h264Csd(first.data(), (size_t)n, &sps, &pps));
    AMediaFormat* fmt = AMediaFormat_new();
    AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, "video/avc");
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, 64);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, 48);
    AMediaFormat_setBuffer(fmt, AMEDIAFORMAT_KEY_CSD_0, sps.data(), sps.size());
    AMediaFormat_setBuffer(fmt, AMEDIAFORMAT_KEY_CSD_1, pps.data(), pps.size());
    ASSERT_EQ(AMediaExtractor_seekTo(ex, 0, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC), AMEDIA_OK);
    AMediaCodec* c = AMediaCodec_createCodecByName("c2.android.avc.decoder");
    ASSERT_TRUE(c != nullptr);
    ASSERT_EQ(AMediaCodec_configure(c, fmt, nullptr, nullptr, 0), AMEDIA_OK);
    ASSERT_EQ(AMediaCodec_start(c), AMEDIA_OK);
    const Decoded d = runCodec(ex, c, false);
    EXPECT_TRUE(d.formatFirst);
    EXPECT_EQ(d.width, 64);
    EXPECT_EQ(d.height, 48);
    EXPECT_EQ(d.pictures, 10);
    // Without a window the pictures are I420 bytes, as Android's YUV420Planar.
    AMediaFormat* of = AMediaCodec_getOutputFormat(c);
    int32_t colour = 0;
    EXPECT_TRUE(AMediaFormat_getInt32(of, "color-format", &colour));
    EXPECT_EQ(colour, 19);
    AMediaFormat_delete(of);
    AMediaCodec_stop(c);
    AMediaCodec_delete(c);
    AMediaFormat_delete(fmt);
    AMediaExtractor_delete(ex);
}

namespace {

struct Memory {
    std::vector<uint8_t> bytes;
    int closes = 0;
};

ssize_t memReadAt(void* u, off64_t offset, void* buffer, size_t size) {
    Memory* m = static_cast<Memory*>(u);
    if (offset < 0 || (size_t)offset >= m->bytes.size()) return -1;
    const size_t n = std::min(size, m->bytes.size() - (size_t)offset);
    memcpy(buffer, m->bytes.data() + offset, n);
    return (ssize_t)n;
}

ssize_t memSize(void* u) {
    return (ssize_t) static_cast<Memory*>(u)->bytes.size();
}

void memClose(void* u) {
    static_cast<Memory*>(u)->closes++;
}

}  // namespace

TEST_F(MediaTest, CustomDataSource) {
    // NanoTsDescramble's and NanoHls's way in: an AMediaDataSource over Nano's own reader.
    const std::string path = dir_ / "tone.flac";
    if (!writeTone(path, {"flac"}, 44100, 1)) GTEST_SKIP();
    Memory mem;
    mem.bytes = readAll(path);
    AMediaDataSource* src = AMediaDataSource_new();
    AMediaDataSource_setUserdata(src, &mem);
    AMediaDataSource_setReadAt(src, memReadAt);
    AMediaDataSource_setGetSize(src, memSize);
    AMediaDataSource_setClose(src, memClose);
    AMediaExtractor* ex = AMediaExtractor_new();
    ASSERT_EQ(AMediaExtractor_setDataSourceCustom(ex, src), AMEDIA_OK);
    std::string mime;
    EXPECT_GE(findTrack(ex, "audio/", &mime), 0);
    EXPECT_EQ(mime, "audio/flac");
    AMediaExtractor_delete(ex);
    EXPECT_EQ(mem.closes, 1);   // the extractor closes the source it is done with
    AMediaDataSource_delete(src);
}

TEST_F(MediaTest, UnknownTypesAndNames) {
    EXPECT_TRUE(AMediaCodec_createDecoderByType("video/unknown") == nullptr);
    EXPECT_TRUE(AMediaCodec_createCodecByName("c2.vendor.unknown.decoder") == nullptr);
    AMediaExtractor* ex = AMediaExtractor_new();
    EXPECT_NE(AMediaExtractor_setDataSource(ex, "http://example.invalid/stream"), AMEDIA_OK);
    EXPECT_EQ(AMediaExtractor_getTrackCount(ex), 0u);
    EXPECT_EQ(AMediaExtractor_getSampleTime(ex), -1);
    AMediaExtractor_delete(ex);
}

namespace {

// A tenth of a second of silence as a WAV file whose header says what it is told to.
bool writeWav(const std::string& path, uint32_t formatTag, uint32_t rate, uint32_t channels) {
    std::vector<uint8_t> v;
    auto text = [&](const char* s) { v.insert(v.end(), s, s + 4); };
    auto le = [&](uint32_t x, int count) {
        for (int i = 0; i < count; i++) v.push_back((uint8_t)(x >> (8 * i)));
    };
    const uint32_t dataBytes = 4096;
    text("RIFF");
    le(36 + dataBytes, 4);
    text("WAVE");
    text("fmt ");
    le(16, 4);
    le(formatTag, 2);
    le(channels, 2);
    le(rate, 4);
    le(rate * channels * 2, 4);
    le(channels * 2, 2);
    le(16, 2);
    text("data");
    le(dataBytes, 4);
    v.resize(v.size() + dataBytes, 0);
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(v.data(), 1, v.size(), f) == v.size();
    return fclose(f) == 0 && ok;
}

size_t trackCount(const std::string& path) {
    AMediaExtractor* ex = openExtractor(path);
    if (!ex) return 0;
    const size_t n = AMediaExtractor_getTrackCount(ex);
    AMediaExtractor_delete(ex);
    return n;
}

}  // namespace

// NanoAudio plays a track with no decoder as plain samples, so audio Nano cannot decode is not
// listed (Microsoft ADPCM here; DTS and ALAC on the device), and a damaged header is not either.
TEST_F(MediaTest, AudioThatCannotPlayIsNoTrack) {
    const std::string path = dir_ / "a.wav";
    ASSERT_TRUE(writeWav(path, 1, 8000, 1));
    EXPECT_EQ(trackCount(path), 1u);
    ASSERT_TRUE(writeWav(path, 2, 8000, 1));
    EXPECT_EQ(trackCount(path), 0u);
    ASSERT_TRUE(writeWav(path, 1, 1000000000, 1));
    EXPECT_EQ(trackCount(path), 0u);
    ASSERT_TRUE(writeWav(path, 1, 48000, 200));
    EXPECT_EQ(trackCount(path), 0u);
}

// A half-copied file: one without its index is refused, and one cut in the middle of a frame plays up
// to the cut and ends. An empty one is refused.
TEST_F(MediaTest, CutOffFilesEndOrAreRefused) {
    const auto cut = [](const std::string& path, double part) {
        struct stat st;
        return stat(path.c_str(), &st) == 0 && truncate(path.c_str(), (off_t)((double)st.st_size * part)) == 0;
    };
    const std::string song = dir_ / "song.mp3";
    if (!writeTone(song, {"libmp3lame"}, 44100, 2)) GTEST_SKIP();
    ASSERT_TRUE(cut(song, 0.5));
    std::string mime;
    const Decoded d = decodeAudio(song, &mime);
    EXPECT_EQ(mime, "audio/mpeg");
    EXPECT_TRUE(d.eos);
    EXPECT_GT(d.samples, 44100 * 3 / 10);
    EXPECT_LT(d.samples, 44100 * 7 / 10);
    ASSERT_TRUE(cut(song, 0));
    EXPECT_TRUE(openExtractor(song) == nullptr);
    // MP4 keeps its index at the end of the file.
    const std::string clip = dir_ / "cut.mp4";
    if (!writeVideo(clip, 50)) GTEST_SKIP();
    ASSERT_TRUE(cut(clip, 0.3));
    EXPECT_TRUE(openExtractor(clip) == nullptr);
}

// Closing a video stops the codec from another thread while the worker still fills the input buffer
// it took: the buffer's memory lives until the codec is deleted (ASan tells).
TEST_F(MediaTest, StopLeavesTheInputBuffersMemory) {
    const std::string path = dir_ / "b.wav";
    ASSERT_TRUE(writeWav(path, 1, 8000, 1));
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    std::string mime;
    const int t = findTrack(ex, "audio/", &mime);
    ASSERT_GE(t, 0);
    AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, (size_t)t);
    AMediaCodec* c = AMediaCodec_createDecoderByType(mime.c_str());
    ASSERT_TRUE(c != nullptr);
    ASSERT_EQ(AMediaCodec_configure(c, f, nullptr, nullptr, 0), AMEDIA_OK);
    ASSERT_EQ(AMediaCodec_start(c), AMEDIA_OK);
    const ssize_t ib = AMediaCodec_dequeueInputBuffer(c, 2000);
    ASSERT_GE(ib, 0);
    size_t cap = 0;
    uint8_t* in = AMediaCodec_getInputBuffer(c, (size_t)ib, &cap);
    ASSERT_TRUE(in != nullptr);
    // A range that is not in the buffer is refused, however large the numbers.
    EXPECT_NE(AMediaCodec_queueInputBuffer(c, (size_t)ib, 0, cap + 1, 0, 0), AMEDIA_OK);
    EXPECT_NE(AMediaCodec_queueInputBuffer(c, (size_t)ib, 16, (size_t)-8, 0, 0), AMEDIA_OK);
    EXPECT_EQ(AMediaCodec_stop(c), AMEDIA_OK);
    memset(in, 1, cap);
    EXPECT_NE(AMediaCodec_queueInputBuffer(c, (size_t)ib, 0, cap, 0, 0), AMEDIA_OK);   // stopped
    AMediaCodec_delete(c);
    AMediaFormat_delete(f);
    AMediaExtractor_delete(ex);
}

// A camera's Motion JPEG is full range 4:2:2, which the copy path has no shader for: its conversion writes
// limited range, and the frame must say so, or black is drawn as grey. Other pictures keep their range.
TEST_F(MediaTest, AConvertedPictureSaysWhichRangeItHas) {
    struct Case {
        enum AVPixelFormat format;
        enum AVColorRange range;
        int white, converted;
    };
    const Case cases[] = {{AV_PIX_FMT_YUVJ422P, AVCOL_RANGE_JPEG, 255, 235},
                          {AV_PIX_FMT_YUV422P, AVCOL_RANGE_MPEG, 235, 235}};
    for (const Case& c : cases) {
        AVFrame* in = av_frame_alloc();
        ASSERT_TRUE(in != nullptr);
        in->format = c.format;
        in->width = 64;
        in->height = 48;
        in->color_range = c.range;
        ASSERT_GE(av_frame_get_buffer(in, 0), 0);
        memset(in->data[0], c.white, (size_t)in->linesize[0] * 48);
        memset(in->data[1], 128, (size_t)in->linesize[1] * 48);
        memset(in->data[2], 128, (size_t)in->linesize[2] * 48);
        const enum AVPixelFormat i420 = AV_PIX_FMT_YUV420P;
        nanolinux::media::SwsCache sws;
        AVFrame* out = nanolinux::media::memoryFrame(in, &i420, 1, i420, &sws);
        av_frame_free(&in);
        ASSERT_TRUE(out != nullptr);
        EXPECT_EQ(out->format, (int)AV_PIX_FMT_YUV420P);
        EXPECT_NEAR((double)out->data[0][0], (double)c.converted, 1.0);
        EXPECT_EQ((int)out->color_range, (int)AVCOL_RANGE_MPEG);
        av_frame_free(&out);
    }
}

// Black-and-white video (HEVC 4:0:0, a grey camera's Motion JPEG): swscale takes every grey picture as full
// range, so a limited one came out paler, and a full one was still called full.
TEST_F(MediaTest, AConvertedGreyPictureKeepsItsContrast) {
    struct Case {
        enum AVColorRange range;
        int grey, converted;
    };
    const Case cases[] = {{AVCOL_RANGE_MPEG, 16, 16},
                          {AVCOL_RANGE_MPEG, 235, 235},
                          {AVCOL_RANGE_JPEG, 0, 16},
                          {AVCOL_RANGE_JPEG, 255, 235}};
    nanolinux::media::SwsCache sws;   // one for all: the range alone changes between them
    for (const Case& c : cases) {
        AVFrame* in = av_frame_alloc();
        ASSERT_TRUE(in != nullptr);
        in->format = AV_PIX_FMT_GRAY8;
        in->width = 64;
        in->height = 48;
        in->color_range = c.range;
        ASSERT_GE(av_frame_get_buffer(in, 0), 0);
        memset(in->data[0], c.grey, (size_t)in->linesize[0] * 48);
        const enum AVPixelFormat i420 = AV_PIX_FMT_YUV420P;
        AVFrame* out = nanolinux::media::memoryFrame(in, &i420, 1, i420, &sws);
        av_frame_free(&in);
        ASSERT_TRUE(out != nullptr);
        EXPECT_NEAR((double)out->data[0][0], (double)c.converted, 1.0);
        EXPECT_NEAR((double)out->data[1][0], 128.0, 1.0);
        EXPECT_EQ((int)out->color_range, (int)AVCOL_RANGE_MPEG);
        av_frame_free(&out);
    }
}

// A screen recording stored as RGB: its conversion writes limited range with BT.601's matrix, and the frame
// must say both, or black is drawn as grey and a 720-line picture in BT.709's colours.
TEST_F(MediaTest, AConvertedRgbPictureSaysItsRangeAndColours) {
    AVFrame* in = av_frame_alloc();
    ASSERT_TRUE(in != nullptr);
    in->format = AV_PIX_FMT_GBRP;
    in->width = 64;
    in->height = 48;
    in->color_range = AVCOL_RANGE_JPEG;
    in->colorspace = AVCOL_SPC_RGB;
    ASSERT_GE(av_frame_get_buffer(in, 0), 0);
    memset(in->data[0], 0, (size_t)in->linesize[0] * 48);
    memset(in->data[1], 0, (size_t)in->linesize[1] * 48);
    memset(in->data[2], 255, (size_t)in->linesize[2] * 48);   // red
    const enum AVPixelFormat i420 = AV_PIX_FMT_YUV420P;
    nanolinux::media::SwsCache sws;
    AVFrame* out = nanolinux::media::memoryFrame(in, &i420, 1, i420, &sws);
    av_frame_free(&in);
    ASSERT_TRUE(out != nullptr);
    EXPECT_NEAR((double)out->data[0][0], 81.0, 1.0);   // BT.601's red; BT.709's is 63, 102, 240
    EXPECT_NEAR((double)out->data[1][0], 90.0, 1.0);
    EXPECT_NEAR((double)out->data[2][0], 240.0, 1.0);
    EXPECT_EQ((int)out->color_range, (int)AVCOL_RANGE_MPEG);
    EXPECT_EQ((int)out->colorspace, (int)AVCOL_SPC_SMPTE170M);
    av_frame_free(&out);
}

// What the hardware policy is told of a file: the chroma as well as the depth, since Hantro takes
// 8-bit 4:2:0 only while x264 makes 4:4:4 from a PC's RGB frames.
TEST_F(MediaTest, TheHardwarePolicySeesDepthAndChroma) {
    struct Case {
        enum AVPixelFormat format;
        int depth;
        bool chroma420;
    };
    const Case cases[] = {{AV_PIX_FMT_YUV420P, 8, true},   {AV_PIX_FMT_YUVJ420P, 8, true},
                          {AV_PIX_FMT_GRAY8, 8, true},     {AV_PIX_FMT_YUV420P10LE, 10, true},
                          {AV_PIX_FMT_YUV422P, 8, false},  {AV_PIX_FMT_YUV444P, 8, false},
                          {AV_PIX_FMT_GBRP, 8, false},     {AV_PIX_FMT_NONE, 8, true}};
    AVCodecParameters* par = avcodec_parameters_alloc();
    AVFrame* frame = av_frame_alloc();
    ASSERT_TRUE(par != nullptr && frame != nullptr);
    par->codec_type = AVMEDIA_TYPE_VIDEO;
    par->codec_id = AV_CODEC_ID_H264;
    par->width = frame->width = 640;
    par->height = frame->height = 480;
    for (const Case& c : cases) {
        par->format = c.format;
        frame->format = c.format;
        const nanolinux::media::Stream file = nanolinux::media::ff::streamOf(par);
        const nanolinux::media::Stream shown = nanolinux::media::ff::streamOf(nanolinux::media::Codec::kH264, frame);
        for (const nanolinux::media::Stream& s : {file, shown}) {
            EXPECT_EQ((int)s.codec, (int)nanolinux::media::Codec::kH264);
            EXPECT_EQ(s.width, 640);
            EXPECT_EQ(s.height, 480);
            EXPECT_EQ(s.bitDepth, c.depth) << (int)c.format;
            EXPECT_EQ(s.chroma420, c.chroma420) << (int)c.format;
        }
    }
    av_frame_free(&frame);
    avcodec_parameters_free(&par);
}

// A recording with a lost piece: the software decoder, frame threads and all, refuses the damaged
// packet before it gives a later picture, so the policy does not hold the packet against hardware.
TEST_F(MediaTest, SoftwareRefusesADamagedPacketBeforeLaterPictures) {
    const std::string path = dir_ / "clip.mp4";
    if (!writeVideo(path, 40)) GTEST_SKIP();
    AMediaExtractor* ex = openExtractor(path);
    ASSERT_TRUE(ex != nullptr);
    const int t = findTrack(ex, "video/", nullptr);
    ASSERT_GE(t, 0);
    AMediaExtractor_selectTrack(ex, (size_t)t);
    const AVCodec* dec = avcodec_find_decoder(AV_CODEC_ID_H264);
    ASSERT_TRUE(dec != nullptr);
    AVCodecContext* ctx = avcodec_alloc_context3(dec);
    ASSERT_TRUE(ctx != nullptr);
    nanolinux::media::ff::prepareSoftware(ctx);
    ASSERT_EQ(avcodec_open2(ctx, dec, nullptr), 0);
    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    ASSERT_TRUE(pkt != nullptr && frame != nullptr);

    const int64_t damagedUs = 7 * 40000;
    nanolinux::media::HwTrial trial;
    trial.failed(damagedUs);
    bool refused = false, blamed = false;
    int pictures = 0;
    // As pump(): the pictures there are, up to an error or until it wants input. False at the end.
    auto drain = [&]() -> bool {
        for (;;) {
            const int r = avcodec_receive_frame(ctx, frame);
            if (r == 0) {
                pictures++;
                if (trial.softwareFrame(frame->pts)) blamed = true;
                av_frame_unref(frame);
                continue;
            }
            if (r == AVERROR_EOF) return false;
            if (r != AVERROR(EAGAIN) && trial.softwareError()) refused = true;
            return true;
        }
    };
    std::vector<uint8_t> buf(1 << 20);
    for (int i = 0;; i++) {
        const ssize_t n = AMediaExtractor_readSampleData(ex, buf.data(), buf.size());
        if (n < 0) break;
        ASSERT_EQ(av_new_packet(pkt, (int)n), 0);
        memcpy(pkt->data, buf.data(), (size_t)n);
        pkt->pts = i * (int64_t)40000;
        if (pkt->pts == damagedUs) memset(pkt->data, 0x55, (size_t)n);   // no slice left in it
        for (int tries = 0; tries < 8; tries++) {
            const int r = avcodec_send_packet(ctx, pkt);
            if (r < 0 && r != AVERROR(EAGAIN) && trial.softwareError()) refused = true;
            drain();
            if (r != AVERROR(EAGAIN)) break;
        }
        av_packet_unref(pkt);
        AMediaExtractor_advance(ex);
    }
    avcodec_send_packet(ctx, nullptr);
    for (int i = 0; i < 64 && drain(); i++) {
    }
    EXPECT_TRUE(refused);
    EXPECT_FALSE(blamed);
    EXPECT_GT(pictures, 20);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    AMediaExtractor_delete(ex);
}
