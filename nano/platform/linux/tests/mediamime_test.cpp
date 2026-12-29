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

// The media back end's names (media/MediaMime.cpp; CU-MEDIA-CORE): Android's MIME types for FFmpeg's
// codecs and back, the software codec names Nano asks for, pcm-encoding, the container types and how a
// track's picture is turned.
// Written, not compiled yet (decision OA-36).

#include <stdint.h>

#include <string>

#include <gtest/gtest.h>

#include "media/MediaMime.h"

namespace media = nanolinux::media;

namespace {

std::string str(const char* s) {
    return s ? s : "(null)";
}

}  // namespace

TEST(MediaMimeTest, NanosMimeTypesDecodeWithFfmpegsCodecs) {
    // Every MIME type Nano creates a decoder for (NanoVideo, NanoAudio, NanoAacDec, NanoIcyDemux,
    // NanoAviDemux, NanoTsDemux's video types).
    EXPECT_EQ(str(media::codecForMime("video/avc")), "h264");
    EXPECT_EQ(str(media::codecForMime("video/hevc")), "hevc");
    EXPECT_EQ(str(media::codecForMime("video/mpeg2")), "mpeg2video");
    EXPECT_EQ(str(media::codecForMime("video/mp4v-es")), "mpeg4");
    EXPECT_EQ(str(media::codecForMime("video/x-vnd.on2.vp8")), "vp8");
    EXPECT_EQ(str(media::codecForMime("video/x-vnd.on2.vp9")), "vp9");
    EXPECT_EQ(str(media::codecForMime("audio/mp4a-latm")), "aac");
    EXPECT_EQ(str(media::codecForMime("audio/mpeg")), "mp3");
    EXPECT_EQ(str(media::codecForMime("audio/flac")), "flac");
    EXPECT_EQ(str(media::codecForMime("audio/vorbis")), "vorbis");
    EXPECT_EQ(str(media::codecForMime("audio/opus")), "opus");
    EXPECT_EQ(str(media::codecForMime("audio/ac3")), "ac3");
    EXPECT_EQ(str(media::codecForMime("audio/eac3")), "eac3");
    EXPECT_EQ(str(media::codecForMime("audio/raw")), "pcm_s16le");
    EXPECT_TRUE(media::codecForMime("video/unknown") == nullptr);
    EXPECT_TRUE(media::codecForMime(nullptr) == nullptr);
}

TEST(MediaMimeTest, ExtractorsMimeTypesAreAndroids) {
    EXPECT_EQ(media::mimeForCodec("h264", "video"), "video/avc");
    EXPECT_EQ(media::mimeForCodec("mpeg1video", "video"), "video/mpeg2");
    EXPECT_EQ(media::mimeForCodec("aac", "audio"), "audio/mp4a-latm");
    EXPECT_EQ(media::mimeForCodec("pcm_s24le", "audio"), "audio/raw");
    // The subtitle types NanoMenuVideo's vidIsTextSubMime reads.
    EXPECT_EQ(media::mimeForCodec("mov_text", "text"), "text/3gpp-tt");
    EXPECT_EQ(media::mimeForCodec("subrip", "text"), "application/x-subrip");
    EXPECT_EQ(media::mimeForCodec("webvtt", "text"), "text/vtt");
}

TEST(MediaMimeTest, CodecsAndroidLacksKeepAnFfmpegType) {
    EXPECT_EQ(media::mimeForCodec("msmpeg4v3", "video"), "video/x-ffmpeg-msmpeg4v3");
    EXPECT_EQ(str(media::codecForMime("video/x-ffmpeg-msmpeg4v3")), "msmpeg4v3");
    EXPECT_EQ(media::mimeForCodec("pcm_s16be", "audio"), "audio/x-ffmpeg-pcm_s16be");
    EXPECT_EQ(str(media::codecForMime("audio/x-ffmpeg-pcm_s16be")), "pcm_s16be");
    // A subtitle or data stream Android does not name gets no type here (the extractor's
    // application/octet-stream), and an unknown FFmpeg name decodes nothing.
    EXPECT_EQ(media::mimeForCodec("dvb_subtitle", "text"), "");
    EXPECT_TRUE(media::codecForMime("video/x-ffmpeg-nosuchcodec") == nullptr);
    EXPECT_TRUE(media::codecForMime("text/x-ffmpeg-h264") == nullptr);
}

TEST(MediaMimeTest, AndroidSoftwareNames) {
    // NanoVideo's forced software decoders (createFedDecoder, recreateFedCodec).
    EXPECT_EQ(str(media::codecForAndroidName("c2.android.avc.decoder")), "h264");
    EXPECT_EQ(str(media::codecForAndroidName("c2.android.hevc.decoder")), "hevc");
    EXPECT_EQ(str(media::codecForAndroidName("c2.android.mpeg2.decoder")), "mpeg2video");
    EXPECT_EQ(str(media::codecForAndroidName("c2.android.mpeg4.decoder")), "mpeg4");
    EXPECT_EQ(str(media::codecForAndroidName("OMX.google.h264.decoder")), "h264");
    EXPECT_EQ(str(media::codecForAndroidName("h264")), "h264");
    EXPECT_TRUE(media::codecForAndroidName("c2.vendor.avc.decoder") == nullptr);
    EXPECT_TRUE(media::codecForAndroidName(nullptr) == nullptr);
}

TEST(MediaMimeTest, PcmEncodings) {
    EXPECT_EQ(str(media::pcmCodecName(media::kPcm16)), "pcm_s16le");
    EXPECT_EQ(str(media::pcmCodecName(media::kPcmFloat)), "pcm_f32le");
    EXPECT_EQ(str(media::pcmCodecName(media::kPcm24Packed)), "pcm_s24le");
    EXPECT_TRUE(media::pcmCodecName(99) == nullptr);
    EXPECT_EQ(media::pcmEncodingOf("pcm_u8"), media::kPcm8);
    EXPECT_EQ(media::pcmEncodingOf("pcm_s32le"), media::kPcm32);
    EXPECT_EQ(media::pcmEncodingOf("pcm_alaw"), 0);
    EXPECT_EQ(media::pcmEncodingOf("aac"), 0);
}

TEST(MediaMimeTest, ContainerTypes) {
    EXPECT_EQ(str(media::containerMime("mov,mp4,m4a,3gp,3g2,mj2")), "video/mp4");
    EXPECT_EQ(str(media::containerMime("matroska,webm")), "video/x-matroska");
    EXPECT_EQ(str(media::containerMime("mp3")), "audio/mpeg");
    EXPECT_EQ(str(media::containerMime("mpeg")), "video/mp2p");
    EXPECT_EQ(str(media::containerMime("mpegts")), "video/mp2ts");
    EXPECT_EQ(str(media::containerMime("nosuch")), "");
    EXPECT_EQ(str(media::containerMime(nullptr)), "");
}

// Nano reads a Matroska file's subtitles itself; an MP4's come from the extractor.
TEST(MediaMimeTest, AnMkvsSubtitlesAreNotListed) {
    EXPECT_FALSE(media::listsSubtitles("matroska,webm"));
    EXPECT_TRUE(media::listsSubtitles("mov,mp4,m4a,3gp,3g2,mj2"));
    EXPECT_TRUE(media::listsSubtitles("mpegts"));
    EXPECT_TRUE(media::listsSubtitles(nullptr));
}

// The matrices phones write into an MP4's track header, 16.16 fixed point with the last column 2.30.
TEST(MediaMimeTest, RotationOfAPhonesVideo) {
    const int32_t one = 1 << 16, w = 1 << 30;
    const int32_t level[9] = {one, 0, 0, 0, one, 0, 0, 0, w};
    const int32_t upright[9] = {0, one, 0, -one, 0, 0, 1080 * one, 0, w};
    const int32_t over[9] = {-one, 0, 0, 0, -one, 0, 1920 * one, 1080 * one, w};
    const int32_t upsideDown[9] = {0, -one, 0, one, 0, 0, 0, 1920 * one, w};
    EXPECT_EQ(media::rotationOfMatrix(level), 0);
    EXPECT_EQ(media::rotationOfMatrix(upright), 90);
    EXPECT_EQ(media::rotationOfMatrix(over), 180);
    EXPECT_EQ(media::rotationOfMatrix(upsideDown), 270);
    // A selfie camera's mirrored picture, and an empty matrix.
    const int32_t mirrored[9] = {-one, 0, 0, 0, one, 0, 0, 0, w};
    const int32_t nothing[9] = {};
    EXPECT_EQ(media::rotationOfMatrix(mirrored), 0);
    EXPECT_EQ(media::rotationOfMatrix(nothing), 0);
}

TEST(MediaMimeTest, Kinds) {
    EXPECT_TRUE(media::isVideoMime("video/avc"));
    EXPECT_FALSE(media::isVideoMime("audio/raw"));
    EXPECT_TRUE(media::isAudioMime("audio/raw"));
    EXPECT_FALSE(media::isAudioMime(nullptr));
}
