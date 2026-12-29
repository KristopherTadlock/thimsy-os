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

// The names the Linux media back end (OA-24; compat/src/ndk_media_ffmpeg.cpp) translates between:
// Android's MIME types (what Nano's AMediaExtractor and AMediaCodec calls use), FFmpeg's codec names
// (avcodec_get_name()), Android's software codec names (what Nano passes to
// AMediaCodec_createCodecByName for a forced software decoder), the pcm-encoding values of
// "audio/raw", the container MIME types of AMediaExtractor_getFileFormat, and how a track's picture is
// turned.
//
// No FFmpeg header here: the host tests build this file alone (tests/mediamime_test.cpp), and the
// back end turns a name into an AVCodecID with avcodec_descriptor_get_by_name().
#pragma once

#include <stdint.h>

#include <string>

namespace nanolinux {
namespace media {

// A stream FFmpeg decodes but Android has no MIME type for gets "<kind>/x-ffmpeg-<codec name>"
// ("video/x-ffmpeg-msmpeg4v3"), so Nano still sees an audio or video track and the codec still
// decodes it.
constexpr const char* kFfmpegMimeInfix = "/x-ffmpeg-";

// Android's MIME type for the FFmpeg codec name; nullptr when Android has none. "mpeg1video" and
// "mpeg2video" are both "video/mpeg2", as Android's MPEG-2 TS and PS extractors name them.
const char* androidMimeForCodec(const char* ffName);

// The MIME type an extractor reports: Android's, else "<kind>/x-ffmpeg-<name>" for kind "audio"
// or "video", else "" (a subtitle or data stream Android does not name: the extractor then says
// "application/octet-stream").
std::string mimeForCodec(const char* ffName, const char* kind);

// The FFmpeg codec name that decodes the MIME type (Android's or an x-ffmpeg one); nullptr when
// none. "audio/raw" is "pcm_s16le" here; the pcm-encoding key refines it (pcmCodecName).
const char* codecForMime(const char* mime);

// The FFmpeg codec name behind an Android software codec name ("c2.android.avc.decoder",
// "OMX.google.h264.decoder"), or an FFmpeg decoder name itself ("h264"); nullptr otherwise.
const char* codecForAndroidName(const char* name);

// Android's AudioFormat encodings (pcm-encoding) and the FFmpeg PCM codec each one is.
constexpr int kPcm16 = 2;
constexpr int kPcm8 = 3;
constexpr int kPcmFloat = 4;
constexpr int kPcm24Packed = 21;
constexpr int kPcm32 = 22;

// "pcm_s16le" for kPcm16, and so on; nullptr for an encoding Android's raw decoder does not take.
const char* pcmCodecName(int encoding);

// The pcm-encoding of an FFmpeg PCM codec Android's "audio/raw" can carry; 0 for any other codec
// (big-endian and companded PCM have no encoding: they keep an x-ffmpeg or G.711 MIME type).
int pcmEncodingOf(const char* ffName);

// The MIME type of AMediaExtractor_getFileFormat for an AVInputFormat name ("mov,mp4,m4a,3gp,3g2,mj2"
// is "video/mp4"); "" when unknown.
const char* containerMime(const char* inputFormatName);

// Whether the extractor lists the subtitle streams of such a file. Not Matroska's and WebM's: Android's does
// not, and Nano reads those itself, a track's text only once it is chosen (NanoMenuVideo.cpp). Listed here
// they came twice, and each was read through the whole film before it opened.
bool listsSubtitles(const char* inputFormatName);

// Android's "rotation-degrees" (clockwise: 0, 90, 180 or 270) for a track's 3x3 display matrix, as FFmpeg
// gives it (AV_PKT_DATA_DISPLAYMATRIX, the MP4 track header's). A mirrored picture is not turned: Android has
// no number for one. An angle in between goes to the nearest of the four.
int rotationOfMatrix(const int32_t matrix[9]);

// True for "video/..." and "audio/..." MIME types; false for anything else.
bool isVideoMime(const char* mime);
bool isAudioMime(const char* mime);

}  // namespace media
}  // namespace nanolinux
